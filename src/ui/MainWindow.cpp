#include "MainWindow.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QGroupBox>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableView>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

static const Crs kCrs[] = {Crs::S5, Crs::S6, Crs::S7, Crs::S8, Crs::Pl1992, Crs::Local};

static QString writeFile(const QString &path, const QByteArray &data)
{
    QSaveFile f(path); // the file appears only once fully written
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        return QStringLiteral("Nie udało się zapisać pliku: %1").arg(f.errorString());
    return {};
}

// Draws a black toolbar picture in the given color
static QPixmap tinted(const QString &file, const QColor &color)
{
    QPixmap p(file);
    QPainter g(&p);
    g.setCompositionMode(QPainter::CompositionMode_SourceIn);
    g.fillRect(p.rect(), color);
    return p;
}

MainWindow::MainWindow()
{
    setWindowTitle(QStringLiteral("geoTools"));
    setAcceptDrops(true);
    resize(QSize(1320, 900).boundedTo(screen()->availableSize() - QSize(40, 60)));
    map_ = new MapView(&session);
    auto *split = new QSplitter;
    split->addWidget(buildLayers());
    split->addWidget(map_);
    side_ = buildPoints();
    split->addWidget(side_);
    split->setStretchFactor(1, 1);
    split->setSizes({250, 560, 430});
    setCentralWidget(split);
    buildToolbar();
    buildStatus();

    connect(map_, &MapView::vertexClicked, this, [this](const Vertex &v) {
        if (!pointLayerOk())
            return;
        Session::State s = session.state();
        int n = 0;
        addPoints(s.points, {v}, prefix_->text(), start_->value(), &n);
        if (!n)
            return say(QStringLiteral("W tym miejscu jest już punkt."));
        s.points.last().layer = pointLayer();
        const QString nr = s.points.last().nr;
        session.apply(std::move(s));
        showLayer(pointLayer());
        table_->scrollToBottom();
        say(QStringLiteral("Dodano punkt %1 na warstwie „%2”").arg(nr, pointLayer()));
    });
    connect(map_, &MapView::labelDropped, this, [this](int i, QPointF off) {
        Session::State s = session.state();
        s.points[i].moved = true;
        s.points[i].label = off;
        const QPointF want = session.toWorld(s.points[i].v.p()) + session.toWorld(off);
        session.apply(std::move(s));
        const PlacedLabel &l = map_->labels()[i];
        const QPointF d = l.box.center() - want;
        if (!l.ok)
            say(QStringLiteral("W pobliżu nie ma wolnego miejsca na ten numer."));
        else if (std::hypot(d.x(), d.y()) > 1e-6)
            say(QStringLiteral("Tam numer wchodziłby na linię, punkt lub inny numer. Ustawiono go w najbliższym wolnym miejscu."));
    });
    connect(map_, &MapView::labelReset, this, [this](int i) {
        Session::State s = session.state();
        s.points[i].moved = false;
        session.apply(std::move(s));
    });
    connect(map_, &MapView::missed, this, [this] { say(QStringLiteral("Kliknij bliżej załamania linii. Niebieski kwadrat pokazuje, co zostanie wybrane.")); });
    connect(map_, &MapView::cursorAt, this, [this](QPointF w, bool ok) {
        cursor_->setText(ok ? QStringLiteral("X: %1   Y: %2").arg(w.y(), 0, 'f', 2).arg(w.x(), 0, 'f', 2) : QString());
    });
    connect(&session, &Session::loaded, this, [this] {
        pointLayer_->setEditText(freeLayerName(session.drawing(), {}, QStringLiteral("PUNKTY")));
        printSettings = {};
        printSettings.title = QFileInfo(session.path()).completeBaseName();
        const QRectF b = session.visibleBox();
        printSettings.landscape = b.width() > b.height() * 1.1;
    });
    connect(&session, &Session::changed, this, [this] {
        fillLayers();
        sync();
        autosave_.start();
    });
    connect(&session, &Session::viewChanged, this, &MainWindow::sync);
    connect(&points, &PointModel::rejected, this, &MainWindow::say);
    autosave_.setSingleShot(true);
    autosave_.setInterval(1000);
    connect(&autosave_, &QTimer::timeout, this, &MainWindow::writeRecovery);
    sync();
}

MainWindow::~MainWindow()
{
    // Normal exit: the recovery copy is no longer needed
    QFile::remove(recoveryPath());
}

void MainWindow::buildToolbar()
{
    auto *bar = addToolBar(QStringLiteral("Narzędzia"));
    bar->setMovable(false);
    bar->setContextMenuPolicy(Qt::PreventContextMenu);
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    bar->setIconSize(QSize(24, 24));
    const auto add = [&](const char *icon, const QString &t, const QString &tip, const QKeySequence &key, auto fn, bool need = true) {
        auto *a = bar->addAction(t);
        // The button shows only a picture, so the tooltip starts with the name
        QString name = QStringLiteral("<b>%1</b>").arg(t.toHtmlEscaped());
        if (!key.isEmpty())
            name += QStringLiteral(" (%1)").arg(key.toString(QKeySequence::NativeText).toHtmlEscaped());
        a->setToolTip(name + QStringLiteral("<br>") + tip.toHtmlEscaped());
        a->setShortcut(key);
        a->setIconVisibleInMenu(false);
        toolIcons_.append({a, QStringLiteral(":/icons/%1.png").arg(QLatin1String(icon))});
        connect(a, &QAction::triggered, this, fn);
        if (need)
            needDrawing_ << a;
        return a;
    };
    auto *open = add("open", QStringLiteral("Otwórz DXF"), QStringLiteral("Wczytaj rysunek DXF"), QKeySequence::Open, [this] { askOpen(); }, false);
    auto *save = add("save", QStringLiteral("Zapisz DXF"), QStringLiteral("Zapisz nowy plik: oryginał plus dodane linie i punkty"), QKeySequence::Save, [this] { askSaveDxf(); });
    bar->addSeparator();
    actSelect_ = add("select", QStringLiteral("Zaznaczanie"), QStringLiteral("Kliknij linię lub poligon, aby zobaczyć długość. Przeciągnij numer, aby go przestawić, albo tło, aby przesunąć widok."), QKeySequence(Qt::Key_Escape),
                     [this] {
                         map_->setMode(MapView::Select);
                         statusBar()->clearMessage();
                     });
    actPoints_ = add("points", QStringLiteral("Dodawanie punktów"), QStringLiteral("Klikaj załamania linii, aby dodać punkty"), QKeySequence(Qt::Key_P),
                     [this] { map_->setMode(MapView::Points); });
    auto *measure = add("lengths", QStringLiteral("Pomiar po linii"),
                        QStringLiteral("Klikaj kolejne punkty A, B, C… na linii, a program zsumuje długość. Prawy przycisk cofa ostatni punkt."),
                        QKeySequence(Qt::Key_D), [this] {
                            map_->setMode(MapView::Measure);
                            statusBar()->showMessage(QStringLiteral("Kliknij linię w punkcie A."));
                        });
    connect(map_, &MapView::selectionInfo, this, [this](const QString &t, const QString &details) {
        const bool shown = statusBar()->currentMessage() == selectionText_;
        selectionText_ = t;
        statusBar()->setToolTip(details.isEmpty() ? t : t + u'\n' + details); // the whole text, also when it is cut
        if (!t.isEmpty())
            statusBar()->showMessage(t);
        else if (shown)
            statusBar()->clearMessage();
    });
    // The length comes back after a temporary message, for as long as the lines are selected
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString &t) {
        if (t.isEmpty() && !selectionText_.isEmpty() && map_->mode() != MapView::Measure)
            statusBar()->showMessage(selectionText_);
    });
    connect(map_, &MapView::measureInfo, this, [this](const QString &t) { statusBar()->showMessage(t); });
    auto *g = new QActionGroup(this);
    for (QAction *a : {actSelect_, actPoints_, measure}) {
        a->setCheckable(true);
        g->addAction(a);
    }
    actSelect_->setChecked(true);
    bar->addSeparator();
    auto *lines = add("lines", QStringLiteral("Poligony → linie"), QStringLiteral("Rozbij obrysy na linie na nowej warstwie"), {}, [this] { askLines(); });
    bar->addSeparator();
    auto *fit = add("fit", QStringLiteral("Cały rysunek"), QStringLiteral("Pokaż cały rysunek"), QKeySequence(Qt::Key_Home), [this] { map_->fit(); });
    actUndo_ = add("undo", QStringLiteral("Cofnij"), QStringLiteral("Cofnij ostatnią zmianę"), QKeySequence::Undo, [this] { session.undo(); }, false);
    actRedo_ = add("redo", QStringLiteral("Ponów"), QStringLiteral("Przywróć cofniętą zmianę"), QKeySequence::Redo, [this] { session.redo(); }, false);
    bar->addSeparator();
    auto *print = add("print", QStringLiteral("Drukuj / PDF"), QStringLiteral("Wydruk w skali"), QKeySequence::Print, [this] {
        PrintDialog(session, points, printSettings, map_->box().center, this).exec();
    });

    auto *imp = new QAction(QStringLiteral("Wczytaj punkty…"), this);
    connect(imp, &QAction::triggered, this, [this] { askImport(); });
    auto *exp = new QAction(QStringLiteral("Zapisz punkty…"), this);
    connect(exp, &QAction::triggered, this, &MainWindow::askExport);
    needDrawing_ << imp << exp;
    auto *file = menuBar()->addMenu(QStringLiteral("Plik"));
    file->addActions({open, save, imp, exp, print});
    auto *edit = menuBar()->addMenu(QStringLiteral("Edycja"));
    edit->addActions({actUndo_, actRedo_});
    auto *tools = menuBar()->addMenu(QStringLiteral("Narzędzia"));
    tools->addActions({actSelect_, actPoints_, measure, lines});
    menuBar()->addMenu(QStringLiteral("Widok"))->addAction(fit);
    paintIcons();
}

void MainWindow::paintIcons()
{
    const QColor on = palette().color(QPalette::Active, QPalette::WindowText);
    QColor off = on;
    off.setAlphaF(0.35f);
    for (const auto &[action, file] : toolIcons_) {
        QIcon icon(tinted(file, on));
        icon.addPixmap(tinted(file, off), QIcon::Disabled);
        action->setIcon(icon);
    }
}

void MainWindow::changeEvent(QEvent *e)
{
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::PaletteChange) // the system switched between light and dark
        paintIcons();
}

QWidget *MainWindow::buildLayers()
{
    auto *w = new QWidget;
    auto *l = new QVBoxLayout(w);
    l->addWidget(new QLabel(QStringLiteral("Warstwy")));
    layers_ = new QListWidget;
    l->addWidget(layers_, 1);
    auto *row = new QHBoxLayout;
    auto *all = new QPushButton(QStringLiteral("Pokaż wszystkie"));
    auto *none = new QPushButton(QStringLiteral("Ukryj wszystkie"));
    row->addWidget(all);
    row->addWidget(none);
    l->addLayout(row);
    layers_->setToolTip(QStringLiteral("Kliknij warstwę prawym przyciskiem, aby zobaczyć jej całkowitą długość, wyeksportować ją lub usunąć"));
    layers_->setContextMenuPolicy(Qt::CustomContextMenu);
    const auto setAll = [this](bool on) {
        session.setAllVisible(on);
        fillLayers();
    };
    connect(all, &QPushButton::clicked, this, [setAll] { setAll(true); });
    connect(none, &QPushButton::clicked, this, [setAll] { setAll(false); });
    connect(layers_, &QListWidget::itemChanged, this, [this](QListWidgetItem *i) {
        if (!filling_)
            session.setLayerVisible(i->data(Qt::UserRole).toString(), i->checkState() == Qt::Checked);
    });
    connect(layers_, &QListWidget::customContextMenuRequested, this, &MainWindow::layerMenu);
    return w;
}

void MainWindow::selectLayer(const QString &name)
{
    actSelect_->trigger();
    if (const QString e = map_->selectLayer(name); !e.isEmpty())
        return say(e);
    fillLayers(); // a hidden layer has just been shown
}

void MainWindow::layerMenu(const QPoint &at)
{
    const QListWidgetItem *i = layers_->itemAt(at);
    if (!i)
        return;
    const QString name = i->data(Qt::UserRole).toString();
    QMenu m(this);
    connect(m.addAction(QStringLiteral("Zaznacz całą warstwę")), &QAction::triggered, this, [this, name] { selectLayer(name); });
    m.addSeparator();
    connect(m.addAction(QStringLiteral("Eksportuj warstwę „%1”…").arg(name)), &QAction::triggered, this, [this, name] { askExportLayer(name); });
    m.addSeparator();
    connect(m.addAction(QStringLiteral("Usuń warstwę „%1”").arg(name)), &QAction::triggered, this, [this, name] { deleteLayer(name); });
    m.exec(layers_->viewport()->mapToGlobal(at));
}

void MainWindow::deleteLayer(const QString &name)
{
    session.deleteLayer(name);
    say(QStringLiteral("Usunięto warstwę „%1”. Oryginalny plik się nie zmienił. „Cofnij” przywraca warstwę.").arg(name));
}

QWidget *MainWindow::buildPoints()
{
    auto *w = new QWidget;
    w->setMinimumWidth(390);
    auto *l = new QVBoxLayout(w);
    auto *title = new QLabel(QStringLiteral("Ustawienia punktów szkicu"));
    QFont big = title->font();
    big.setBold(true);
    big.setPointSizeF(big.pointSizeF() + 2);
    title->setFont(big);
    l->addWidget(title);
    pointInfo_ = new QLabel;
    l->addWidget(pointInfo_);
    crowdInfo_ = new QLabel;
    crowdInfo_->setWordWrap(true);
    crowdInfo_->setStyleSheet(QStringLiteral("color: #c4182e"));
    crowdInfo_->hide();
    l->addWidget(crowdInfo_);
    auto *all = new QPushButton(QStringLiteral("Dodaj wszystkie załamania"));
    all->setToolTip(QStringLiteral("Z zaznaczonych poligonów, a bez zaznaczenia ze wszystkich widocznych warstw"));

    prefix_ = new QLineEdit;
    prefix_->setPlaceholderText(QStringLiteral("brak"));
    prefix_->setMaxLength(12);
    start_ = new QSpinBox;
    start_->setRange(0, 9'999'999);
    start_->setValue(1);
    outCrs_ = new QComboBox;
    decimals_ = new QComboBox;
    decimals_->addItem(QStringLiteral("0,01 m"), 2);
    decimals_->addItem(QStringLiteral("0,001 m"), 3);
    scale_ = new QComboBox;
    scale_->setToolTip(QStringLiteral("Numery na ekranie mają taki rozmiar i położenie jak na wydruku w tej skali"));
    labelMm_ = new QDoubleSpinBox;
    labelMm_->setRange(0.8, 10);
    labelMm_->setDecimals(1);
    labelMm_->setSingleStep(0.2);
    labelMm_->setSuffix(QStringLiteral(" mm"));
    labelMm_->setToolTip(QStringLiteral("Wysokość numerów na papierze"));
    const auto group = [l](const QString &name) {
        auto *g = new QGroupBox(name);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        f->setContentsMargins(8, 6, 8, 6);
        f->setVerticalSpacing(5);
        l->addWidget(g);
        return f;
    };
    outCrs_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    pointLayer_ = new QComboBox;
    pointLayer_->setEditable(true);
    pointLayer_->setInsertPolicy(QComboBox::NoInsert);
    pointLayer_->setToolTip(QStringLiteral("Na tej warstwie powstaną nowe punkty. Wybierz istniejącą albo wpisz nazwę nowej."));
    QFormLayout *form = group(QStringLiteral("Nowe punkty"));
    form->addRow(QStringLiteral("Warstwa punktów"), pointLayer_);
    form->addRow(QStringLiteral("Przedrostek numeru"), prefix_);
    form->addRow(QStringLiteral("Numeruj od"), start_);
    form->addRow(all);
    form = group(QStringLiteral("Wygląd numerów punktów"));
    form->addRow(QStringLiteral("Skala szkicu"), scale_);
    form->addRow(QStringLiteral("Wysokość numerów"), labelMm_);
    auto *hint = new QLabel(QStringLiteral("Ustawienia zmieniają tylko punkty i ich numery, nie sam rysunek. W tej skali szkic się wydrukuje."));
    hint->setWordWrap(true);
    form->addRow(hint);
    form = group(QStringLiteral("Współrzędne w tabeli"));
    form->addRow(QStringLiteral("Układ"), outCrs_);
    form->addRow(QStringLiteral("Dokładność"), decimals_);

    table_ = new QTableView;
    table_->setModel(&points);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i < 4; ++i)
        table_->setColumnWidth(i, table_->fontMetrics().horizontalAdvance(i == 0 ? QStringLiteral("88888") : i == 3 ? QStringLiteral("888.888") : QStringLiteral("8888888.888")) + 18);
    table_->setMinimumHeight(130);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setAlternatingRowColors(true);
    l->addWidget(table_, 1);

    auto *copy = new QPushButton(QStringLiteral("Kopiuj"));
    copy->setToolTip(QStringLiteral("Skopiuj wykaz do schowka, np. do Excela"));
    auto *imp = new QPushButton(QStringLiteral("Wczytaj TXT / CSV"));
    imp->setToolTip(QStringLiteral("Dograj punkty z pliku tekstowego: nr X Y (H)"));
    auto *txt = new QPushButton(QStringLiteral("Zapisz TXT / CSV"));
    auto *lay = new QPushButton(QStringLiteral("Ułóż numery"));
    lay->setToolTip(QStringLiteral("Cofnij ręczne przesunięcia i ułóż wszystkie numery automatycznie"));
    auto *del = new QPushButton(QStringLiteral("Usuń zaznaczone"));
    auto *ren = new QPushButton(QStringLiteral("Numeruj od nowa"));
    auto *grid = new QGridLayout;
    grid->addWidget(imp, 0, 0);
    grid->addWidget(txt, 0, 1);
    grid->addWidget(copy, 1, 0);
    grid->addWidget(del, 1, 1);
    grid->addWidget(ren, 2, 0);
    grid->addWidget(lay, 2, 1);
    auto *mv = new QPushButton(QStringLiteral("Przenieś zaznaczone na wybraną warstwę"));
    mv->setToolTip(QStringLiteral("Przenosi punkty zaznaczone w tabeli na warstwę z pola „Warstwa punktów”"));
    grid->addWidget(mv, 3, 0, 1, 2);
    connect(mv, &QPushButton::clicked, this, [this] {
        const QVector<int> rows = selectedRows();
        if (rows.isEmpty())
            return say(QStringLiteral("Zaznacz w tabeli punkty do przeniesienia."));
        const QString e = movePoints(rows, pointLayer());
        say(e.isEmpty() ? QStringLiteral("Przeniesiono punkty: %1").arg(rows.size()) : e);
    });
    l->addLayout(grid);

    connect(all, &QPushButton::clicked, this, &MainWindow::addAllVertices);
    connect(copy, &QPushButton::clicked, this, &MainWindow::copyPoints);
    connect(imp, &QPushButton::clicked, this, [this] { askImport(); });
    connect(lay, &QPushButton::clicked, this, &MainWindow::resetLabels);
    const auto sketch = [this] {
        if (!filling_)
            session.setSketch(scale_->currentData().toInt(), labelMm_->value());
    };
    connect(scale_, &QComboBox::activated, this, sketch);
    connect(labelMm_, &QDoubleSpinBox::valueChanged, this, sketch);
    connect(txt, &QPushButton::clicked, this, &MainWindow::askExport);
    connect(del, &QPushButton::clicked, this, &MainWindow::removeSelectedPoints);
    connect(ren, &QPushButton::clicked, this, &MainWindow::renumber);
    connect(decimals_, &QComboBox::currentIndexChanged, this, [this] { points.setDecimals(decimals_->currentData().toInt()); });
    connect(outCrs_, &QComboBox::activated, this, [this] { session.setOutCrs(Crs(outCrs_->currentData().toInt())); });
    return w;
}

void MainWindow::buildStatus()
{
    cursor_ = new QLabel;
    cursor_->setMinimumWidth(230);
    crs_ = new QComboBox;
    for (const Crs c : kCrs)
        crs_->addItem(crsName(c), int(c));
    swap_ = new QCheckBox(QStringLiteral("Zamień osie X/Y"));
    swap_->setToolTip(QStringLiteral("Włącz, gdy rysunek jest obrócony, bo w pliku oś X wskazuje północ"));
    statusBar()->addPermanentWidget(cursor_);
    statusBar()->addPermanentWidget(new QLabel(QStringLiteral("Układ rysunku:")));
    statusBar()->addPermanentWidget(crs_);
    statusBar()->addPermanentWidget(swap_);
    statusBar()->setContentsMargins(0, 0, 14, 0);
    const auto change = [this] {
        const bool flip = swap_->isChecked() != session.swapped();
        session.setCrs(Crs(crs_->currentData().toInt()), swap_->isChecked());
        if (flip)
            map_->fit();
    };
    connect(crs_, &QComboBox::activated, this, change);
    connect(swap_, &QCheckBox::clicked, this, change);
}

void MainWindow::fillLayers()
{
    filling_ = true;
    const QString current = layers_->currentItem() ? layers_->currentItem()->data(Qt::UserRole).toString() : QString();
    layers_->clear();
    QHash<QString, int> count; // points per layer
    QStringList pointNames;
    for (const SurveyPoint &p : session.state().points)
        if (++count[p.layer.toUpper()] == 1)
            pointNames << p.layer;
    QSet<QString> listed;
    const auto add = [&](const QString &name, QRgb color, QStringList info) {
        const QString key = name.toUpper();
        if (listed.contains(key))
            return;
        listed.insert(key);
        if (const int n = count.value(key))
            info << QStringLiteral("punkty: %1").arg(n);
        QPixmap px(12, 12);
        px.fill(Qt::gray); // the border keeps black visible on a dark background
        QPainter(&px).fillRect(1, 1, 10, 10, QColor(color));
        auto *i = new QListWidgetItem(QIcon(px), QStringLiteral("%1 (%2)").arg(name, info.join(QStringLiteral(", "))), layers_);
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        i->setCheckState(session.layerVisible(name) ? Qt::Checked : Qt::Unchecked);
        i->setData(Qt::UserRole, name);
        if (name == current)
            layers_->setCurrentItem(i);
    };
    const auto &layers = session.drawing().layers;
    for (const AddedLayer &l : session.state().added)
        add(l.name, l.color, {QStringLiteral("nowa"), QString::number(l.segs.size())});
    for (const QString &n : std::as_const(pointNames))
        if (const int i = session.drawing().findLayer(n); i < 0 || layers[i].removed)
            add(n, qRgb(196, 24, 46), {QStringLiteral("nowa")});
    for (const Layer &l : layers)
        if (!l.removed && (l.count || count.contains(l.name.toUpper())))
            add(l.name, l.color, {QString::number(l.count)});
    filling_ = false;
    fillPointLayers();
}

// New points must not disappear on a hidden layer
void MainWindow::showLayer(const QString &name)
{
    if (session.layerVisible(name))
        return;
    session.setLayerVisible(name, true);
    fillLayers();
}

void MainWindow::fillPointLayers()
{
    const QString current = pointLayer_->currentText();
    QStringList names;
    const auto add = [&](const QString &n) {
        if (!n.isEmpty() && !names.contains(n, Qt::CaseInsensitive))
            names << n;
    };
    for (const SurveyPoint &p : session.state().points)
        add(p.layer);
    for (const AddedLayer &l : session.state().added)
        add(l.name);
    for (const Layer &l : session.drawing().layers)
        if (!l.removed)
            add(l.name);
    pointLayer_->clear();
    pointLayer_->addItems(names);
    pointLayer_->setEditText(current);
}

QString MainWindow::pointLayer() const { return pointLayer_->currentText().trimmed(); }

QString MainWindow::setPointLayer(const QString &name)
{
    if (const QString e = targetLayerError(session.drawing(), name); !e.isEmpty())
        return e;
    pointLayer_->setEditText(name);
    return {};
}

bool MainWindow::pointLayerOk()
{
    const QString e = targetLayerError(session.drawing(), pointLayer());
    if (e.isEmpty())
        return true;
    say(QStringLiteral("Warstwa punktów: %1").arg(e));
    pointLayer_->setFocus();
    return false;
}

QVector<int> MainWindow::selectedRows() const
{
    QVector<int> rows;
    for (const QModelIndex &i : table_->selectionModel()->selectedRows())
        rows << i.row();
    return rows;
}

QString MainWindow::movePoints(const QVector<int> &rows, const QString &layer)
{
    if (const QString e = targetLayerError(session.drawing(), layer); !e.isEmpty())
        return e;
    Session::State s = session.state();
    for (const int r : rows)
        s.points[r].layer = layer;
    session.apply(std::move(s));
    return {};
}

void MainWindow::sync()
{
    const bool on = session.hasDrawing();
    for (QAction *a : std::as_const(needDrawing_))
        a->setEnabled(on);
    actUndo_->setEnabled(session.canUndo());
    actRedo_->setEnabled(session.canRedo());
    side_->setEnabled(on);
    crs_->setEnabled(on);
    swap_->setEnabled(on);
    crs_->setCurrentIndex(crs_->findData(int(session.crs())));
    swap_->setChecked(session.swapped());
    outCrs_->clear();
    for (const Crs c : kCrs)
        if ((c == Crs::Local) == (session.crs() == Crs::Local))
            outCrs_->addItem(crsName(c), int(c));
    outCrs_->setCurrentIndex(outCrs_->findData(int(session.outCrs())));
    filling_ = true;
    scale_->clear();
    for (const int v : kScales)
        scale_->addItem(QStringLiteral("1:%1").arg(v), v);
    if (scale_->findData(session.sketchScale()) < 0)
        scale_->addItem(QStringLiteral("1:%1").arg(session.sketchScale()), session.sketchScale());
    scale_->setCurrentIndex(scale_->findData(session.sketchScale()));
    labelMm_->setValue(session.labelMm());
    filling_ = false;
    const int sel = int(session.selected().size());
    pointInfo_->setText(QStringLiteral("Punkty: %1%2").arg(session.state().points.size()).arg(sel ? QStringLiteral("   Zaznaczone linie: %1").arg(sel) : QString()));
    const auto &lab = map_->labels();
    const auto crowded = std::count_if(lab.cbegin(), lab.cend(), [](const PlacedLabel &l) { return !l.ok; });
    crowdInfo_->setVisible(crowded > 0);
    crowdInfo_->setText(QStringLiteral("Brak miejsca na numery: %1. Są ukryte. Wybierz większą skalę szkicu lub mniejsze numery.").arg(crowded));
    if (on)
        setWindowTitle(QStringLiteral("%1%2 – geoTools").arg(QFileInfo(session.path()).fileName(), session.modified() ? QStringLiteral(" •") : QString()));
}

void MainWindow::say(const QString &t) { statusBar()->showMessage(t, 6000); }

void MainWindow::warn(const QString &title, const QString &t) { QMessageBox::warning(this, title, t); }

// ---- Operations ----

QString MainWindow::openFile(const QString &path)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString err;
    try {
        session.load(QFileInfo(path).absoluteFilePath());
    } catch (const std::exception &e) {
        err = QString::fromUtf8(e.what());
    }
    QApplication::restoreOverrideCursor();
    if (!err.isEmpty())
        return err;
    QString t = QStringLiteral("Wczytano %1 obiektów.").arg(session.drawing().prims.size());
    if (const auto &s = session.drawing().skipped; !s.isEmpty()) {
        QStringList l;
        for (auto it = s.cbegin(); it != s.cend(); ++it)
            l << QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value());
        t += QStringLiteral(" Niewidoczne w podglądzie: %1.").arg(l.join(QStringLiteral(", ")));
    }
    statusBar()->showMessage(t, 15000);
    return {};
}

QString MainWindow::makeLines(const QString &layer, const LinesOptions &o)
{
    if (const QString e = layerNameError(session.drawing(), layer); !e.isEmpty())
        return e;
    Session::State s = session.state();
    for (const AddedLayer &l : s.added)
        if (l.name.compare(layer, Qt::CaseInsensitive) == 0)
            return QStringLiteral("Warstwa „%1” już istnieje.").arg(layer);
    const LinesResult r = polygonsToLines(session.drawing(), session.targets(), o);
    if (r.segs.isEmpty())
        return QStringLiteral("%1 nie ma zamkniętych poligonów.%2")
            .arg(session.selected().isEmpty() ? QStringLiteral("Na widocznych warstwach") : QStringLiteral("W zaznaczeniu"))
            .arg(r.openSkipped ? QStringLiteral(" Są otwarte polilinie (%1). Aby je rozbić, zaznacz odpowiednią opcję.").arg(r.openSkipped) : QString());
    static const QRgb colors[] = {qRgb(214, 51, 74), qRgb(0, 110, 200), qRgb(20, 140, 70), qRgb(150, 60, 190)};
    AddedLayer l;
    l.name = layer;
    l.color = colors[s.added.size() % 4];
    l.segs = r.segs;
    s.added.push_back(l);
    session.apply(std::move(s));
    say(QStringLiteral("Poligony: %1, linie: %2 na warstwie „%3”. Pominięte powtórzone boki: %4.").arg(r.polygons).arg(r.segs.size()).arg(layer).arg(r.duplicates));
    return {};
}

void MainWindow::addAllVertices()
{
    if (!pointLayerOk())
        return;
    Session::State s = session.state();
    const auto before = s.points.size();
    int n = 0;
    addPoints(s.points, session.targetVertices(), prefix_->text(), start_->value(), &n);
    if (!n)
        return say(QStringLiteral("Nie ma nowych załamań do dodania."));
    for (auto i = before; i < s.points.size(); ++i)
        s.points[i].layer = pointLayer();
    session.apply(std::move(s));
    showLayer(pointLayer());
    say(QStringLiteral("Dodano punkty: %1").arg(n));
}

ExportOptions MainWindow::exportOptions(int *crowded) const
{
    ExportOptions o;
    o.lines = session.state().added;
    o.points = session.state().points;
    o.removeLayers = QStringList(session.state().removed.cbegin(), session.state().removed.cend());
    o.textHeight = labelSize(session.sketchScale(), session.labelMm()).height;
    *crowded = 0;
    for (const PlacedLabel &l : layoutLabels(session, session.sketchScale(), session.labelMm(), true)) {
        *crowded += !l.ok;
        o.labels.push_back({{l.box.left(), l.box.top() + l.descent}, l.box.width(), l.leader, l.from, l.to});
    }
    return o;
}

QString MainWindow::exportLayer(const QString &layer, const QString &path, QString *note)
{
    const QFileInfo src(session.path()), dst(path);
    if (dst.exists() && src.canonicalFilePath() == dst.canonicalFilePath())
        return QStringLiteral("To jest oryginalny rysunek. Wybierz inną nazwę, żeby go nie nadpisać.");
    const auto same = [&](const QString &n) { return n.compare(layer, Qt::CaseInsensitive) == 0; };
    int crowded = 0;
    ExportOptions all = exportOptions(&crowded), o = all;
    o.onlyLayer = layer;
    o.lines.removeIf([&](const AddedLayer &l) { return !same(l.name); });
    o.points.clear();
    o.labels.clear();
    for (qsizetype i = 0; i < all.points.size(); ++i)
        if (same(all.points[i].layer)) {
            o.points.push_back(all.points[i]);
            o.labels.push_back(all.labels[i]);
        }
    // Objects of this layer inside blocks placed on other layers stay behind
    const Drawing &d = session.drawing();
    const int id = d.findLayer(layer);
    int kept = 0, inBlocks = 0;
    for (const Prim &p : d.prims) {
        if (d.isRemoved(p))
            continue;
        int root = p.via;
        while (root >= 0 && d.inserts[root].parent >= 0)
            root = d.inserts[root].parent;
        if (root < 0 ? p.layer == id : d.inserts[root].layer == id)
            ++kept;
        else if (p.layer == id)
            ++inBlocks;
    }
    if (!kept && o.points.isEmpty() && o.lines.isEmpty())
        return QStringLiteral("Obiekty tej warstwy są tylko wewnątrz bloków z innych warstw, więc nie da się jej wyeksportować osobno.");
    try {
        if (const QString e = writeFile(path, appendToDxf(d, o)); !e.isEmpty())
            return e;
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    if (note && inBlocks)
        *note = QStringLiteral("Pominięto obiekty będące częścią bloków z innych warstw: %1.").arg(inBlocks);
    return {};
}

void MainWindow::askExportLayer(const QString &layer)
{
    const QFileInfo src(session.path());
    QString safe = layer;
    for (QChar &c : safe)
        if (QStringLiteral("<>/\\\":;?*|").contains(c))
            c = u'_';
    const QString title = QStringLiteral("Eksportuj warstwę");
    const QString p = QFileDialog::getSaveFileName(this, title, src.absolutePath() + u'/' + src.completeBaseName() + u'_' + safe + QStringLiteral(".dxf"),
                                                   QStringLiteral("Rysunek DXF (*.dxf)"));
    if (p.isEmpty())
        return;
    QString note;
    if (const QString e = exportLayer(layer, p, &note); !e.isEmpty())
        return warn(title, e);
    say(QStringLiteral("Zapisano warstwę „%1” w pliku %2. %3").arg(layer, QFileInfo(p).fileName(), note));
}

QString MainWindow::saveDxf(const QString &path)
{
    const QFileInfo src(session.path()), dst(path);
    if (dst.exists() && src.canonicalFilePath() == dst.canonicalFilePath())
        return QStringLiteral("To jest oryginalny rysunek. Wybierz inną nazwę, żeby go nie nadpisać.");
    int crowded = 0;
    const ExportOptions o = exportOptions(&crowded);
    try {
        if (const QString e = writeFile(path, appendToDxf(session.drawing(), o)); !e.isEmpty())
            return e;
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    session.markSaved();
    say(QStringLiteral("Zapisano %1").arg(dst.fileName())
        + (crowded ? QStringLiteral(". Uwaga: %1 numerów nie miało wolnego miejsca i w tym pliku może leżeć na liniach.").arg(crowded) : QString()));
    return {};
}

QString MainWindow::exportPoints(const QString &path) const
{
    const bool csv = path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive);
    QByteArray out;
    if (csv) // Polish Excel: semicolons and decimal commas
        out = "\xEF\xBB\xBF" + points.header().join(u';').toUtf8() + "\r\n";
    for (int i = 0; i < points.rowCount(); ++i) {
        QStringList r = points.row(i);
        if (csv)
            for (int k = 1; k < r.size(); ++k)
                r[k].replace(u'.', u',');
        out += r.join(csv ? u';' : u' ').toUtf8() + "\r\n";
    }
    return writeFile(path, out);
}

void MainWindow::copyPoints()
{
    if (!points.rowCount())
        return say(QStringLiteral("Najpierw dodaj punkty."));
    QStringList l{points.header().join(u'\t')};
    for (int i = 0; i < points.rowCount(); ++i) {
        QStringList r = points.row(i);
        for (int k = 1; k < r.size(); ++k)
            r[k].replace(u'.', u',');
        l << r.join(u'\t');
    }
    QApplication::clipboard()->setText(l.join(u'\n'));
    say(QStringLiteral("Skopiowano punkty: %1").arg(points.rowCount()));
}

void MainWindow::removeSelectedPoints()
{
    QVector<int> rows = selectedRows();
    if (rows.isEmpty())
        return say(QStringLiteral("Zaznacz w tabeli punkty do usunięcia."));
    std::sort(rows.begin(), rows.end(), std::greater<>());
    Session::State s = session.state();
    for (const int r : rows)
        s.points.removeAt(r);
    session.apply(std::move(s));
}

void MainWindow::resetLabels()
{
    Session::State s = session.state();
    int n = 0;
    for (SurveyPoint &p : s.points) {
        n += p.moved;
        p.moved = false;
    }
    if (!n)
        return say(QStringLiteral("Żaden numer nie był przesunięty ręcznie."));
    session.apply(std::move(s));
    say(QStringLiteral("Ułożono automatycznie numery przesunięte ręcznie: %1").arg(n));
}

QStringList MainWindow::importPoints(const TextPoints &t, const ImportOptions &o, int *added)
{
    Session::State s = session.state();
    if (o.replace)
        s.points.clear();
    QHash<QString, QPointF> have;
    for (const SurveyPoint &p : std::as_const(s.points))
        have.insert(p.nr, p.v.p());
    QStringList clash;
    int n = 0;
    for (const TextPoint &p : t.pts) {
        const QPointF q = session.toFile(importedPosition(p, o.crs, o.eastFirst, session.crs()));
        if (const auto it = have.constFind(p.nr); it != have.cend()) {
            if (std::hypot(it->x() - q.x(), it->y() - q.y()) > 0.01)
                clash << p.nr;
            continue;
        }
        have.insert(p.nr, q);
        s.points.push_back({p.nr, {q.x(), q.y(), p.h}, false, {}, o.layer.isEmpty() ? pointLayer() : o.layer});
        ++n;
    }
    if (added)
        *added = n;
    if (n || o.replace)
        session.apply(std::move(s));
    if (n)
        showLayer(o.layer.isEmpty() ? pointLayer() : o.layer);
    return clash;
}

void MainWindow::renumber()
{
    Session::State s = session.state();
    if (s.points.isEmpty())
        return;
    int n = start_->value();
    for (SurveyPoint &p : s.points)
        p.nr = prefix_->text() + QString::number(n++);
    session.apply(std::move(s));
}

// ---- Dialogs ----

bool MainWindow::confirmDiscard()
{
    if (!session.modified() || (session.state().points.isEmpty() && session.state().added.isEmpty() && session.state().removed.isEmpty()))
        return true;
    QMessageBox m(QMessageBox::Question, QStringLiteral("Niezapisane zmiany"), QStringLiteral("Zmiany w rysunku (punkty, linie, usunięte warstwy) nie są zapisane w pliku DXF. Zapisać je?"), QMessageBox::NoButton, this);
    auto *save = m.addButton(QStringLiteral("Zapisz…"), QMessageBox::AcceptRole);
    auto *drop = m.addButton(QStringLiteral("Nie zapisuj"), QMessageBox::DestructiveRole);
    m.addButton(QStringLiteral("Anuluj"), QMessageBox::RejectRole);
    m.setDefaultButton(save);
    m.exec();
    return m.clickedButton() == drop || (m.clickedButton() == save && askSaveDxf());
}

void MainWindow::openWithPrompt(const QString &path)
{
    if (!confirmDiscard())
        return;
    if (const QString e = openFile(path); !e.isEmpty())
        warn(QStringLiteral("Nie udało się otworzyć pliku"), e);
    else
        QSettings().setValue(QStringLiteral("dir"), QFileInfo(path).absolutePath());
}

void MainWindow::askOpen()
{
    const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Otwórz rysunek"), QSettings().value(QStringLiteral("dir")).toString(), QStringLiteral("Rysunek DXF (*.dxf *.DXF)"));
    if (!p.isEmpty())
        openWithPrompt(p);
}

bool MainWindow::askSaveDxf()
{
    const QFileInfo src(session.path());
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Zapisz jako nowy DXF"), src.absolutePath() + u'/' + src.completeBaseName() + QStringLiteral("_geoTools.dxf"),
                                                   QStringLiteral("Rysunek DXF (*.dxf)"));
    if (p.isEmpty())
        return false;
    const QString e = saveDxf(p);
    if (!e.isEmpty())
        warn(QStringLiteral("Nie zapisano pliku"), e);
    return e.isEmpty();
}

void MainWindow::askLines()
{
    QDialog d(this);
    d.setWindowTitle(QStringLiteral("Poligony → linie"));
    auto *l = new QVBoxLayout(&d);
    const int sel = int(session.selected().size());
    auto *what = new QLabel(sel ? QStringLiteral("Tylko z zaznaczonych linii: %1").arg(sel) : QStringLiteral("Wszystkie poligony na widocznych warstwach"));
    l->addWidget(what);
    auto *name = new QLineEdit(freeLayerName(session.drawing(), session.state().added, QStringLiteral("LINIE")));
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Nazwa nowej warstwy"), name);
    l->addLayout(form);
    auto *dedupe = new QCheckBox(QStringLiteral("Wspólny bok sąsiednich poligonów zapisz tylko raz"));
    dedupe->setChecked(true);
    auto *open = new QCheckBox(QStringLiteral("Rozbij też otwarte polilinie"));
    l->addWidget(dedupe);
    l->addWidget(open);
    auto *count = new QLabel;
    l->addWidget(count);
    auto *err = new QLabel;
    err->setWordWrap(true);
    err->setStyleSheet(QStringLiteral("color: #c4182e"));
    err->hide();
    l->addWidget(err);
    auto *box = new QDialogButtonBox;
    box->addButton(QStringLiteral("Utwórz warstwę"), QDialogButtonBox::AcceptRole);
    box->addButton(QStringLiteral("Anuluj"), QDialogButtonBox::RejectRole);
    l->addWidget(box);
    const auto opts = [&] { return LinesOptions{dedupe->isChecked(), open->isChecked()}; };
    const auto update = [&] {
        const LinesResult r = polygonsToLines(session.drawing(), session.targets(), opts());
        count->setText(QStringLiteral("Obrysy: %1, powstanie linii: %2").arg(r.polygons).arg(r.segs.size()));
    };
    update();
    connect(dedupe, &QCheckBox::toggled, &d, update);
    connect(open, &QCheckBox::toggled, &d, update);
    connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, &d, [&] {
        const QString e = makeLines(name->text().trimmed(), opts());
        if (e.isEmpty())
            return d.accept();
        err->setText(e);
        err->show();
    });
    d.exec();
}

void MainWindow::askImport(QString path)
{
    const QString title = QStringLiteral("Wczytaj punkty");
    if (!session.hasDrawing())
        return warn(title, QStringLiteral("Najpierw otwórz rysunek DXF, a potem dograj do niego punkty."));
    if (path.isEmpty())
        path = QFileDialog::getOpenFileName(this, title, QFileInfo(session.path()).absolutePath(), QStringLiteral("Punkty (*.txt *.csv *.TXT *.CSV);;Wszystkie pliki (*)"));
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return warn(title, QStringLiteral("Nie można otworzyć pliku: %1").arg(f.errorString()));
    if (f.size() > 100'000'000)
        return warn(title, QStringLiteral("Plik jest za duży."));
    const TextPoints t = parsePoints(f.readAll());
    if (t.pts.isEmpty())
        return warn(title, QStringLiteral("Nie znaleziono punktów. Każdy wiersz powinien mieć postać: nr X Y, opcjonalnie H."));

    const QPointF center = session.visibleBox().center();
    const ImportGuess g = guessImport(t, session.crs(), center);
    QDialog d(this);
    d.setWindowTitle(title);
    auto *l = new QVBoxLayout(&d);
    QString head = QStringLiteral("%1\nPunkty w pliku: %2").arg(QFileInfo(path).fileName()).arg(t.pts.size());
    if (!t.badLines.isEmpty())
        head += QStringLiteral("\nNieodczytane wiersze: %1, pierwszy: „%2”").arg(t.badLines.size()).arg(t.badLines.first().left(60));
    l->addWidget(new QLabel(head));
    auto *order = new QComboBox;
    order->addItem(QStringLiteral("nr, X (północ), Y (wschód)"), false);
    order->addItem(QStringLiteral("nr, Y (wschód), X (północ)"), true);
    order->setCurrentIndex(g.eastFirst);
    auto *crs = new QComboBox;
    for (const Crs c : kCrs)
        if ((c == Crs::Local) == (session.crs() == Crs::Local))
            crs->addItem(crsName(c), int(c));
    crs->setCurrentIndex(crs->findData(int(g.crs)));
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Kolejność kolumn"), order);
    form->addRow(QStringLiteral("Układ współrzędnych"), crs);
    auto *layer = new QComboBox;
    layer->setEditable(true);
    layer->setInsertPolicy(QComboBox::NoInsert);
    for (int i = 0; i < pointLayer_->count(); ++i)
        layer->addItem(pointLayer_->itemText(i));
    layer->setEditText(pointLayer());
    form->addRow(QStringLiteral("Warstwa punktów"), layer);
    l->addLayout(form);
    auto *replace = new QCheckBox(QStringLiteral("Zastąp punkty, które już są na rysunku (%1)").arg(points.rowCount()));
    replace->setVisible(points.rowCount() > 0);
    l->addWidget(replace);
    auto *far = new QLabel;
    far->setWordWrap(true);
    far->setStyleSheet(QStringLiteral("color: #c4182e"));
    l->addWidget(far);
    auto *box = new QDialogButtonBox;
    box->addButton(QStringLiteral("Wczytaj"), QDialogButtonBox::AcceptRole);
    box->addButton(QStringLiteral("Anuluj"), QDialogButtonBox::RejectRole);
    l->addWidget(box);
    const auto opts = [&] { return ImportOptions{Crs(crs->currentData().toInt()), order->currentData().toBool(), replace->isChecked(), layer->currentText().trimmed()}; };
    const auto check = [&] {
        const ImportOptions o = opts();
        const double dist = importDistance(t, o.crs, o.eastFirst, session.crs(), center);
        const QRectF b = session.visibleBox();
        const bool bad = dist > 2 * std::hypot(b.width(), b.height()) + 1000;
        far->setText(bad ? QStringLiteral("Uwaga: punkty leżą ok. %1 km od rysunku. Sprawdź układ i kolejność kolumn.").arg(dist / 1000, 0, 'f', 1) : QString());
    };
    check();
    connect(order, &QComboBox::currentIndexChanged, &d, check);
    connect(crs, &QComboBox::currentIndexChanged, &d, check);
    connect(box, &QDialogButtonBox::accepted, &d, [&] {
        if (const QString e = setPointLayer(layer->currentText().trimmed()); !e.isEmpty())
            return far->setText(e);
        d.accept();
    });
    connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return;
    int n = 0;
    const QStringList clash = importPoints(t, opts(), &n);
    map_->fit();
    say(QStringLiteral("Wczytano punkty: %1").arg(n));
    if (!clash.isEmpty())
        warn(title, QStringLiteral("Pominięto punkty: %1. Te numery są już zajęte przez punkty w innym miejscu:\n%2").arg(clash.size()).arg(clash.mid(0, 20).join(QStringLiteral(", ")) + (clash.size() > 20 ? QStringLiteral("…") : QString())));
}

void MainWindow::askExport()
{
    if (!points.rowCount())
        return say(QStringLiteral("Najpierw dodaj punkty."));
    const QFileInfo src(session.path());
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Zapisz wykaz współrzędnych"), src.absolutePath() + u'/' + src.completeBaseName() + QStringLiteral("_punkty.txt"),
                                                   QStringLiteral("Tekst: nr X Y (*.txt);;Excel CSV (*.csv)"));
    if (p.isEmpty())
        return;
    if (const QString e = exportPoints(p); !e.isEmpty())
        warn(QStringLiteral("Nie zapisano pliku"), e);
    else
        say(QStringLiteral("Zapisano %1").arg(QFileInfo(p).fileName()));
}

// ---- Recovery copy ----

static QString recoveryDir() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); }

QString MainWindow::recoveryPath() const { return recoveryDir() + QStringLiteral("/kopia-%1.json").arg(QCoreApplication::applicationPid()); }

void MainWindow::writeRecovery()
{
    if (!session.modified()) {
        QFile::remove(recoveryPath());
        return;
    }
    QDir().mkpath(recoveryDir());
    if (!lock_) { // the lock tells other instances that this copy is in use
        lock_ = std::make_unique<QLockFile>(recoveryPath() + QStringLiteral(".lock"));
        lock_->setStaleLockTime(0);
        lock_->tryLock(0);
    }
    writeFile(recoveryPath(), QJsonDocument(session.toJson()).toJson(QJsonDocument::Compact));
}

void MainWindow::offerRecovery()
{
    const QDir dir(recoveryDir());
    for (const QString &n : dir.entryList({QStringLiteral("kopia-*.json")}, QDir::Files, QDir::Time)) {
        const QString path = dir.filePath(n);
        QLockFile lock(path + QStringLiteral(".lock"));
        lock.setStaleLockTime(0);
        if (path == recoveryPath() || !lock.tryLock(0))
            continue;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QMessageBox m(QMessageBox::Question, QStringLiteral("Odzyskiwanie pracy"),
                      QStringLiteral("Program został poprzednio zamknięty bez zapisu. Przywrócić punkty i linie z rysunku „%1”?").arg(QFileInfo(o["path"].toString()).fileName()),
                      QMessageBox::NoButton, this);
        auto *yes = m.addButton(QStringLiteral("Przywróć"), QMessageBox::AcceptRole);
        auto *no = m.addButton(QStringLiteral("Odrzuć"), QMessageBox::DestructiveRole);
        m.setDefaultButton(yes);
        m.exec();
        if (m.clickedButton() == no) {
            QFile::remove(path);
            continue;
        }
        if (m.clickedButton() != yes)
            return;
        try {
            session.restore(o);
            map_->fit();
            writeRecovery();
            QFile::remove(path);
        } catch (const std::exception &e) {
            warn(QStringLiteral("Nie udało się przywrócić pracy"), QString::fromUtf8(e.what()));
        }
        return;
    }
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (confirmDiscard())
        e->accept();
    else
        e->ignore();
}

static bool isPointFile(const QString &p) { return p.endsWith(QLatin1String(".txt"), Qt::CaseInsensitive) || p.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive); }

static QString droppedFile(const QMimeData *m)
{
    for (const QUrl &u : m->urls())
        if (u.isLocalFile() && (u.toLocalFile().endsWith(QLatin1String(".dxf"), Qt::CaseInsensitive) || isPointFile(u.toLocalFile())))
            return u.toLocalFile();
    return {};
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (!droppedFile(e->mimeData()).isEmpty())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    const QString p = droppedFile(e->mimeData());
    e->acceptProposedAction();
    QTimer::singleShot(0, this, [this, p] { isPointFile(p) ? askImport(p) : openWithPrompt(p); });
}
