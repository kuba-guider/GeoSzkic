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
#include <QJsonObject>
#include <QJsonArray>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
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
    setWindowTitle(QStringLiteral("GeoSzkic"));
    setAcceptDrops(true);
    resize(QSize(1320, 900).boundedTo(screen()->availableSize() - QSize(40, 60)));
    map_ = new MapView(&session);
    auto *split = new QSplitter;
    split->addWidget(buildLayers());
    auto *middle = new QWidget;
    auto *column = new QVBoxLayout(middle);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(buildSearch());
    column->addWidget(buildSheets());
    column->addWidget(map_, 1);
    split->addWidget(middle);
    side_ = buildPoints();
    auto *scroll = new QScrollArea; // small laptop screens are lower than the panel
    scroll->setWidget(side_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumWidth(side_->minimumWidth() + 16);
    split->addWidget(scroll);
    map_->setPrintSettings(&printSettings);
    split->setStretchFactor(1, 1);
    split->setSizes({250, 560, 430});
    setCentralWidget(split);
    buildToolbar();
    buildStatus();
    Session::PointStyle style; // the look chosen last time
    const QSettings saved;
    style.shape = std::clamp(saved.value(QStringLiteral("point/shape"), style.shape).toInt(), 0, 2);
    style.mm = std::clamp(saved.value(QStringLiteral("point/width"), Session::PointStyle::defaultMm(style.shape)).toDouble(), 0.1, 5.0);
    style.color = 0xff000000u | saved.value(QStringLiteral("point/color"), style.color).toUInt();
    session.setPointStyle(style);
    showPointStyle();
    session.setSketch(session.sketchScale(), std::clamp(saved.value(QStringLiteral("point/text"), session.labelMm()).toDouble(), 0.1, 10.0));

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
    connect(map_, &MapView::leaderWanted, this, [this](int i, bool on) { setLeaders(rows_.contains(i) ? rows_ : QVector<int>{i}, on); });
    connect(map_, &MapView::textWanted, this, &MainWindow::askNote);
    connect(map_, &MapView::textEdit, this, &MainWindow::askChange);
    connect(map_, &MapView::textMoved, this, &MainWindow::moveText);
    connect(map_, &MapView::textTurned, this, &MainWindow::turnText);
    connect(map_, &MapView::textRemoved, this, &MainWindow::removeText);
    connect(map_, &MapView::textSized, this, &MainWindow::sizeText);
    connect(map_, &MapView::sheetsChanged, this, [this] {
        showSheets();
        session.touch();
    });
    connect(map_, &MapView::missed, this, [this] { say(QStringLiteral("Kliknij bliżej załamania linii. Niebieski kwadrat pokazuje, co zostanie wybrane.")); });
    connect(map_, &MapView::cursorAt, this, [this](QPointF w, bool ok) {
        cursor_->setText(ok ? QStringLiteral("X: %1   Y: %2").arg(w.y(), 0, 'f', 2).arg(w.x(), 0, 'f', 2) : QString());
    });
    connect(&session, &Session::loaded, this, [this] {
        rows_.clear();
        pointLayer_->setEditText(freeLayerName(session.drawing(), {}, QStringLiteral("PUNKTY")));
        project_.clear();
        printSettings = {};
        printSettings.footer = QSettings().value(QStringLiteral("print/footer"), false).toBool();
        printSettings.space = std::clamp(QSettings().value(QStringLiteral("print/space"), 0.0).toDouble(), 0.0, 200.0);
        sheetsAt_ = session.sketchScale();
        printSettings.title = QFileInfo(session.path()).completeBaseName();
        const QRectF b = session.visibleBox();
        printSettings.landscape = b.width() > b.height() * 1.1;
        showSheets();
    });
    connect(&session, &Session::changed, this, [this] {
        fillLayers();
        sync();
        autosave_.start();
    });
    connect(&session, &Session::viewChanged, this, &MainWindow::sync);
    connect(&session, &Session::changed, this, [this] { foundFor_.clear(); });
    connect(&session, &Session::viewChanged, this, [this] { foundFor_.clear(); });
    // The table and the map mark the same points
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        rows_ = selectedRows();
        map_->setMarked(rows_, !picking_);
    });
    connect(&points, &QAbstractItemModel::modelReset, this, [this] { // a change of the drawing clears the table
        if (rowCount_ != points.rowCount())
            rows_.clear();
        rowCount_ = points.rowCount();
        const QVector<int> rows = rows_;
        picking_ = true;
        QItemSelection sel;
        for (const int r : rows)
            sel.select(points.index(r, 0), points.index(r, points.columnCount() - 1));
        table_->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
        picking_ = false;
        rows_ = rows;
        QTimer::singleShot(0, this, [this] { map_->setMarked(rows_, false); });
    });
    connect(map_, &MapView::pointPicked, this, [this](int i) {
        picking_ = true;
        if (i < 0) {
            table_->clearSelection();
        } else {
            table_->selectRow(i);
            table_->scrollTo(points.index(i, 0));
            say(QStringLiteral("Punkt ") + points.row(i).join(QStringLiteral("   ")) + QStringLiteral("   warstwa ") + session.state().points[i].layer);
        }
        picking_ = false;
    });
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
    auto *project = add("project", QStringLiteral("Zapisz projekt"), QStringLiteral("Zapisz swoją pracę: punkty, numery, teksty, arkusze i widok. Rysunek DXF się nie zmienia."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] { askSaveProject(); });
    auto *attach = add("attach", QStringLiteral("Dołącz DXF"), QStringLiteral("Dodaj do rysunku drugi plik, np. kolejną część pomiaru"), {}, [this] { askAttach(); });
    bar->addSeparator();
    actSelect_ = add("select", QStringLiteral("Zaznaczanie"), QStringLiteral("Kliknij linię lub poligon, aby zobaczyć długość. Przeciągnij numer, aby go przestawić, albo tło, aby przesunąć widok."), QKeySequence(Qt::Key_Escape),
                     [this] { setTool(MapView::Select); });
    actPoints_ = add("points", QStringLiteral("Dodawanie punktów"), QStringLiteral("Klikaj załamania linii, aby dodać punkty"), QKeySequence(Qt::Key_P),
                     [this] { setTool(MapView::Points); });
    auto *measure = add("lengths", QStringLiteral("Pomiar po linii"),
                        QStringLiteral("Klikaj kolejne punkty A, B, C… na linii, a program zsumuje długość. Prawy przycisk cofa ostatni punkt."),
                        QKeySequence(Qt::Key_D), [this] { setTool(MapView::Measure, QStringLiteral("Kliknij linię w punkcie A.")); });
    auto *texts = add("texts", QStringLiteral("Teksty"),
                      QStringLiteral("Kliknij wolne miejsce, aby wstawić tekst. Istniejący tekst, także z rysunku, możesz przeciągnąć, obrócić, a po dwukliku zmienić."), QKeySequence(Qt::Key_T),
                      [this] { setTool(MapView::Texts, QStringLiteral("Kliknij wolne miejsce, aby wstawić tekst. Tekst z rysunku przeciągnij, obróć za kółko, zmień dwuklikiem, a wielkość klawiszami + i −.")); });
    auto *sheets = add("sheets", QStringLiteral("Arkusze do wydruku"),
                       QStringLiteral("Ustaw na rysunku jeden lub kilka arkuszy i wydrukuj je razem"), QKeySequence(Qt::Key_A),
                       [this] { setTool(MapView::Sheets, QStringLiteral("Kliknij, aby postawić arkusz. Przeciągnij go, aby przesunąć. R obraca, Delete usuwa.")); });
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
    for (QAction *a : {actSelect_, actPoints_, measure, texts, sheets}) {
        a->setCheckable(true);
        g->addAction(a);
    }
    actSelect_->setChecked(true);
    bar->addSeparator();
    auto *lines = add("lines", QStringLiteral("Poligony → linie"), QStringLiteral("Rozbij obrysy na linie na nowej warstwie"), {}, [this] { askLines(); });
    bar->addSeparator();
    auto *fit = add("fit", QStringLiteral("Cały rysunek"), QStringLiteral("Pokaż cały rysunek"), QKeySequence(Qt::Key_Home), [this] { map_->fit(); });
    auto *find = add("search", QStringLiteral("Szukaj"), QStringLiteral("Znajdź tekst na rysunku albo numer punktu"), QKeySequence::Find, [this] {
        searchBar_->show();
        searchText_->setFocus();
        searchText_->selectAll();
    });
    actUndo_ = add("undo", QStringLiteral("Cofnij"), QStringLiteral("Cofnij ostatnią zmianę"), QKeySequence::Undo, [this] { session.undo(); }, false);
    actRedo_ = add("redo", QStringLiteral("Ponów"), QStringLiteral("Przywróć cofniętą zmianę"), QKeySequence::Redo, [this] { session.redo(); }, false);
    bar->addSeparator();
    auto *print = add("print", QStringLiteral("Drukuj / PDF"), QStringLiteral("Wydruk w skali"), QKeySequence::Print, [this] {
        openPrint();
    });

    auto *imp = new QAction(QStringLiteral("Wczytaj punkty…"), this);
    connect(imp, &QAction::triggered, this, [this] { askImport(); });
    auto *exp = new QAction(QStringLiteral("Zapisz punkty…"), this);
    connect(exp, &QAction::triggered, this, &MainWindow::askExport);
    needDrawing_ << imp << exp;
    auto *file = menuBar()->addMenu(QStringLiteral("Plik"));
    actReplace_ = new QAction(QStringLiteral("Podmień rysunek…"), this);
    connect(actReplace_, &QAction::triggered, this, &MainWindow::askReplace);
    auto *other = new QAction(QStringLiteral("Zapisz projekt jako…"), this);
    connect(other, &QAction::triggered, this, [this] { askSaveProject(true); });
    needDrawing_ << actReplace_ << other;
    file->addActions({open, save, project, other});
    file->addSeparator();
    file->addActions({attach, actReplace_});
    partsMenu_ = file->addMenu(QStringLiteral("Odłącz DXF"));
    file->addSeparator();
    file->addActions({imp, exp, print});
    auto *edit = menuBar()->addMenu(QStringLiteral("Edycja"));
    edit->addActions({actUndo_, actRedo_, find});
    auto *tools = menuBar()->addMenu(QStringLiteral("Narzędzia"));
    tools->addActions({actSelect_, actPoints_, measure, texts, sheets, lines});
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
    restore_ = new QPushButton(QStringLiteral("Przywróć poprzednie warstwy"));
    restore_->hide();
    l->addWidget(restore_);
    connect(restore_, &QPushButton::clicked, this, [this] {
        session.restoreVisible();
        fillLayers();
    });
    withLines_ = new QCheckBox(QStringLiteral("Ukrywaj punkty razem z liniami"));
    withLines_->setToolTip(QStringLiteral("Po wyłączeniu warstwy, np. kabla, znikają też punkty, które na nim leżą. Punkt wspólny z widoczną linią zostaje."));
    withLines_->setChecked(QSettings().value(QStringLiteral("point/withLines"), true).toBool());
    session.setHidesWithLines(withLines_->isChecked());
    l->addWidget(withLines_);
    connect(withLines_, &QCheckBox::toggled, this, [this](bool on) {
        session.setHidesWithLines(on);
        QSettings().setValue(QStringLiteral("point/withLines"), on);
    });
    layers_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layers_->setToolTip(QStringLiteral("Prawy przycisk: długość, tylko ta warstwa, eksport, usuwanie. Kilka warstw zaznaczysz z klawiszem Ctrl lub Shift."));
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

void MainWindow::selectLayers(const QStringList &names)
{
    actSelect_->trigger();
    if (const QString e = map_->selectLayers(names); !e.isEmpty())
        return say(e);
    fillLayers(); // a hidden layer has just been shown
}

void MainWindow::showOnlyLayers(const QStringList &names)
{
    session.showOnly(names);
    fillLayers();
}

void MainWindow::layerMenu(const QPoint &at)
{
    const QListWidgetItem *i = layers_->itemAt(at);
    if (!i)
        return;
    const QString name = i->data(Qt::UserRole).toString();
    // The menu is for all marked layers if one of them was clicked
    const QStringList names = i->isSelected() ? selectedLayers() : QStringList{name};
    const bool one = names.size() == 1;
    const QString n = QString::number(names.size());
    QMenu m(this);
    const auto add = [&](const QString &text, auto fn) { connect(m.addAction(text), &QAction::triggered, this, fn); };
    add(one ? QStringLiteral("Zaznacz całą warstwę") : QStringLiteral("Zaznacz całe warstwy (") + n + u')', [this, names] { selectLayers(names); });
    add(one ? QStringLiteral("Pokaż tylko tę warstwę") : QStringLiteral("Pokaż tylko te warstwy (") + n + u')', [this, names] { showOnlyLayers(names); });
    m.addSeparator();
    add(one ? QStringLiteral("Eksportuj warstwę „%1”…").arg(name) : QStringLiteral("Eksportuj warstwy do jednego DXF (") + n + QStringLiteral(")…"), [this, names] { askExportLayers(names); });
    m.addSeparator();
    add(one ? QStringLiteral("Usuń warstwę „%1”").arg(name) : QStringLiteral("Usuń warstwy (") + n + u')', [this, names] { deleteLayers(names); });
    m.exec(layers_->viewport()->mapToGlobal(at));
}

QWidget *MainWindow::buildSearch()
{
    searchBar_ = new QWidget;
    auto *l = new QHBoxLayout(searchBar_);
    l->setContentsMargins(8, 6, 8, 6);
    searchText_ = new QLineEdit;
    searchText_->setPlaceholderText(QStringLiteral("Tekst na rysunku lub numer punktu"));
    searchText_->installEventFilter(this);
    searchInfo_ = new QLabel;
    searchInfo_->setMinimumWidth(searchInfo_->fontMetrics().horizontalAdvance(QStringLiteral("888 z 888")));
    auto *prev = new QPushButton(QStringLiteral("‹"));
    auto *next = new QPushButton(QStringLiteral("›"));
    auto *close = new QPushButton(QStringLiteral("Zamknij"));
    prev->setToolTip(QStringLiteral("Poprzedni (Shift+Enter)"));
    next->setToolTip(QStringLiteral("Następny (Enter)"));
    l->addWidget(searchText_, 1);
    l->addWidget(searchInfo_);
    for (QPushButton *b : {prev, next, close})
        l->addWidget(b);
    connect(searchText_, &QLineEdit::textChanged, this, [this](const QString &t) { search(t); });
    connect(prev, &QPushButton::clicked, this, [this] { search(searchText_->text(), -1); });
    connect(next, &QPushButton::clicked, this, [this] { search(searchText_->text(), 1); });
    connect(close, &QPushButton::clicked, this, &MainWindow::closeSearch);
    searchBar_->hide();
    return searchBar_;
}

QWidget *MainWindow::buildSheets()
{
    sheetBar_ = new QWidget;
    auto *rows = new QVBoxLayout(sheetBar_); // two rows, so that a small window has room for them
    rows->setContentsMargins(8, 6, 8, 6);
    auto *l = new QHBoxLayout, *second = new QHBoxLayout;
    rows->addLayout(l);
    rows->addLayout(second);
    sheetPaper_ = new QComboBox;
    for (const auto &[name, id] : std::initializer_list<std::pair<const char *, QPageSize::PageSizeId>>{{"A4", QPageSize::A4}, {"A3", QPageSize::A3}, {"A2", QPageSize::A2}, {"A1", QPageSize::A1}, {"A0", QPageSize::A0}})
        sheetPaper_->addItem(QLatin1String(name), int(id));
    sheetTurn_ = new QComboBox;
    sheetTurn_->addItems({QStringLiteral("Pionowo"), QStringLiteral("Poziomo")});
    sheetTurn_->setToolTip(QStringLiteral("Wybrany arkusz albo następny (klawisz R)"));
    sheetScale_ = new QComboBox;
    sheetInfo_ = new QLabel;
    auto *clear = new QPushButton(QStringLiteral("Usuń wszystkie"));
    auto *print = new QPushButton(QStringLiteral("Drukuj / PDF…"));
    sheetFoot_ = new QComboBox;
    sheetSpace_ = new QDoubleSpinBox;
    fillFoot(sheetFoot_, sheetSpace_);
    for (QWidget *w : std::initializer_list<QWidget *>{sheetPaper_, sheetTurn_, sheetScale_, sheetFoot_, sheetSpace_})
        l->addWidget(w);
    l->addStretch();
    second->addWidget(sheetInfo_);
    second->addStretch();
    second->addWidget(clear);
    second->addWidget(print);
    const auto foot = [this] {
        const PrintSettings before = printSettings;
        readFoot(sheetFoot_, sheetSpace_, printSettings);
        changeSheets(before);
    };
    connect(sheetFoot_, &QComboBox::activated, this, foot);
    connect(sheetSpace_, &QDoubleSpinBox::valueChanged, this, foot);
    connect(sheetPaper_, &QComboBox::activated, this, [this] {
        const PrintSettings before = printSettings;
        printSettings.paper = QPageSize::PageSizeId(sheetPaper_->currentData().toInt());
        changeSheets(before);
    });
    connect(sheetTurn_, &QComboBox::activated, this, [this](int i) {
        const int n = map_->chosenSheet();
        if ((n >= 0 ? printSettings.sheets[n].landscape : printSettings.landscape) != (i == 1))
            map_->turnSheet();
    });
    connect(sheetScale_, &QComboBox::activated, this, [this] { session.setSketch(sheetScale_->currentData().toInt(), session.labelMm()); });
    connect(clear, &QPushButton::clicked, this, [this] {
        printSettings.sheets.clear();
        map_->setMode(MapView::Sheets);
        showSheets();
    });
    connect(print, &QPushButton::clicked, this, &MainWindow::openPrint);
    sheetBar_->hide();
    return sheetBar_;
}

void MainWindow::changeSheets(const PrintSettings &before)
{
    keepTogether(before, session.sketchScale(), printSettings, session.sketchScale());
    showSheets();
    map_->update();
}

void MainWindow::showSheets()
{
    if (sheetsAt_ != session.sketchScale()) { // wherever the scale was changed
        if (sheetsAt_)
            keepTogether(PrintSettings(printSettings), sheetsAt_, printSettings, session.sketchScale());
        sheetsAt_ = session.sketchScale();
    }
    showFoot(sheetFoot_, sheetSpace_, printSettings);
    if (session.hasDrawing()) { // the bottom is usually the same for every drawing
        QSettings s;
        s.setValue(QStringLiteral("print/footer"), printSettings.footer);
        s.setValue(QStringLiteral("print/space"), printSettings.space);
    }
    sheetPaper_->setCurrentIndex(sheetPaper_->findData(int(printSettings.paper)));
    const int n = map_->chosenSheet();
    sheetTurn_->setCurrentIndex(n >= 0 && n < printSettings.sheets.size() ? printSettings.sheets[n].landscape : printSettings.landscape);
    sheetScale_->clear();
    for (const int v : kScales)
        sheetScale_->addItem(QStringLiteral("1:%1").arg(v), v);
    if (sheetScale_->findData(session.sketchScale()) < 0)
        sheetScale_->addItem(QStringLiteral("1:%1").arg(session.sketchScale()), session.sketchScale());
    sheetScale_->setCurrentIndex(sheetScale_->findData(session.sketchScale()));
    sheetInfo_->setText(QStringLiteral("Arkusze: %1").arg(printSettings.sheets.size()));
}

void MainWindow::setTool(MapView::Mode m, const QString &hint)
{
    map_->setMode(m);
    sheetBar_->setVisible(m == MapView::Sheets);
    showSheets();
    if (hint.isEmpty())
        statusBar()->clearMessage();
    else
        statusBar()->showMessage(hint);
}

void MainWindow::openPrint()
{
    PrintDialog(session, points, printSettings, map_->box().center, this).exec();
    fillLayers(); // layers can be switched there too
    showSheets();
    map_->update();
}

// ---- Texts ----

// mm: capital height on paper at the sketch scale
bool MainWindow::askText(QString &text, double &angle, double &mm, const QString &title)
{
    QDialog d(this);
    d.setWindowTitle(title);
    auto *l = new QVBoxLayout(&d);
    auto *edit = new QPlainTextEdit(text);
    edit->setTabChangesFocus(true);
    edit->setMinimumSize(320, 90);
    edit->selectAll();
    l->addWidget(edit);
    auto *form = new QFormLayout;
    auto *height = new QDoubleSpinBox;
    height->setRange(0.01, 1000);
    height->setDecimals(2);
    height->setSingleStep(0.5);
    height->setSuffix(QStringLiteral(" mm"));
    height->setValue(mm);
    height->setToolTip(QStringLiteral("Przy skali 1:%1").arg(session.sketchScale()));
    form->addRow(QStringLiteral("Wysokość na wydruku"), height);
    auto *turn = new QDoubleSpinBox;
    turn->setRange(-360, 360);
    turn->setDecimals(1);
    turn->setSuffix(QStringLiteral("°"));
    turn->setValue(angle);
    turn->setToolTip(QStringLiteral("0 poziomo, 90 pionowo do góry"));
    form->addRow(QStringLiteral("Obrót"), turn);
    l->addLayout(form);
    auto *box = new QDialogButtonBox;
    box->addButton(QStringLiteral("OK"), QDialogButtonBox::AcceptRole);
    box->addButton(QStringLiteral("Anuluj"), QDialogButtonBox::RejectRole);
    l->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    edit->setFocus();
    if (d.exec() != QDialog::Accepted)
        return false;
    text = edit->toPlainText();
    while (text.endsWith(u'\n'))
        text.chop(1);
    angle = turn->value();
    if (std::abs(height->value() - std::round(mm * 100) / 100) > 1e-9) // untouched: keep the exact value
        mm = height->value();
    return true;
}

void MainWindow::askNote(QPointF at)
{
    Note n;
    n.at = at;
    n.mm = noteMm_;
    n.angle = noteAngle_;
    if (!askText(n.text, n.angle, n.mm, QStringLiteral("Nowy tekst")) || n.text.trimmed().isEmpty())
        return;
    noteMm_ = n.mm;
    noteAngle_ = n.angle;
    addNote(n);
}

void MainWindow::askChange(MapView::TextRef t)
{
    const TextShape s = map_->shapeOf(t);
    QString text = s.text;
    const double was = std::atan2(s.dir.y(), s.dir.x()) * 180 / M_PI;
    double angle = std::round(was * 10) / 10, mm = s.height * 1000 / session.sketchScale();
    const double shown = angle;
    if (!askText(text, angle, mm, QStringLiteral("Zmień tekst")))
        return;
    if (text.trimmed().isEmpty())
        return removeText(t);
    changeText(t, text, angle == shown ? was : angle, mm);
}

void MainWindow::addNote(const Note &n)
{
    Session::State s = session.state();
    s.notes.push_back(n);
    s.notes.last().layer = Session::noteLayer();
    session.apply(std::move(s));
    showLayer(Session::noteLayer());
    map_->chooseText({int(session.state().notes.size()) - 1, -1});
}

void MainWindow::changeText(MapView::TextRef t, const QString &text, double angle, double mm)
{
    const TextShape was = map_->shapeOf(t);
    Session::State s = session.state();
    if (t.note >= 0) {
        Note &n = s.notes[t.note];
        n.text = text;
        n.angle = angle;
        if (mm > 0)
            n.mm = mm;
    } else {
        TextEdit &e = s.edits[t.prim];
        if (text != was.text)
            e.text = text;
        const double by = std::remainder(angle - std::atan2(was.dir.y(), was.dir.x()) * 180 / M_PI, 360);
        if (std::abs(by) > 1e-6)
            e.angle += session.swapped() ? -by : by;
        if (const double now = was.height * 1000 / session.sketchScale(); mm > 0 && std::abs(mm / now - 1) > 1e-9)
            e.scale *= mm / now;
    }
    session.apply(std::move(s));
}

void MainWindow::sizeText(MapView::TextRef t, double factor)
{
    Session::State s = session.state();
    if (t.note >= 0)
        s.notes[t.note].mm *= factor;
    else
        s.edits[t.prim].scale *= factor;
    session.apply(std::move(s));
}

void MainWindow::moveText(MapView::TextRef t, QPointF by)
{
    Session::State s = session.state();
    if (t.note >= 0)
        s.notes[t.note].at += by;
    else
        s.edits[t.prim].by += by;
    session.apply(std::move(s));
}

void MainWindow::turnText(MapView::TextRef t, double by)
{
    if (by == 0)
        return;
    Session::State s = session.state();
    if (t.note >= 0)
        s.notes[t.note].angle = std::remainder(s.notes[t.note].angle + by, 360);
    else
        s.edits[t.prim].angle += session.swapped() ? -by : by;
    session.apply(std::move(s));
}

void MainWindow::removeText(MapView::TextRef t)
{
    Session::State s = session.state();
    if (t.note >= 0)
        s.notes.removeAt(t.note);
    else
        s.edits[t.prim].gone = true;
    map_->chooseText({});
    session.apply(std::move(s));
    say(QStringLiteral("Usunięto tekst. „Cofnij” go przywraca."));
}

void MainWindow::setLeaders(const QVector<int> &rows, bool on)
{
    Session::State s = session.state();
    for (const int i : rows)
        s.points[i].noLeader = !on;
    session.apply(std::move(s));
}

void MainWindow::closeSearch()
{
    searchBar_->hide();
    map_->showFound({});
    map_->setFocus();
}

bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
    if (o == searchText_ && (e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress)) {
        auto *k = static_cast<QKeyEvent *>(e);
        const bool enter = k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter;
        if (k->key() == Qt::Key_Escape || enter) {
            if (e->type() == QEvent::ShortcutOverride) // otherwise Escape would only change the tool
                e->accept();
            else if (enter)
                search(searchText_->text(), k->modifiers() & Qt::ShiftModifier ? -1 : 1);
            else
                closeSearch();
            return true;
        }
    }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::search(const QString &words, int step)
{
    if (words != foundFor_) {
        const bool same = foundFor_.isEmpty() && words == searchedText_; // only the view has changed
        found_ = map_->find(words, &foundHidden_);
        foundAt_ = same && !found_.isEmpty() ? int((foundAt_ + step + found_.size()) % found_.size()) : 0;
        foundFor_ = searchedText_ = words;
    } else if (!found_.isEmpty()) {
        foundAt_ = int((foundAt_ + step + found_.size()) % found_.size());
    }
    if (found_.isEmpty()) {
        map_->showFound({});
        searchInfo_->setText(words.simplified().isEmpty() ? QString()
                             : foundHidden_           ? QStringLiteral("Tylko na ukrytych warstwach: %1").arg(foundHidden_)
                                                      : QStringLiteral("Nie znaleziono"));
        return;
    }
    map_->showFound(found_[foundAt_]);
    searchInfo_->setText(QStringLiteral("%1 z %2").arg(foundAt_ + 1).arg(found_.size()) + (foundHidden_ ? QStringLiteral(" (ukryte: %1)").arg(foundHidden_) : QString()));
}

void MainWindow::setPointStyle()
{
    if (filling_)
        return;
    const Session::PointStyle p{shape_->currentData().toInt(), shapeMm_->value(), QRgb(color_->currentData().toUInt())};
    session.setPointStyle(p);
    fillLayers();
    QSettings s;
    s.setValue(QStringLiteral("point/shape"), p.shape);
    s.setValue(QStringLiteral("point/width"), p.mm);
    s.setValue(QStringLiteral("point/color"), p.color);
}

void MainWindow::showPointStyle()
{
    filling_ = true;
    const Session::PointStyle &p = session.pointStyle();
    shape_->setCurrentIndex(shape_->findData(p.shape));
    shapeMm_->setValue(p.mm);
    color_->setCurrentIndex(std::max(0, color_->findData(p.color)));
    filling_ = false;
}

void MainWindow::deleteLayers(const QStringList &names)
{
    session.deleteLayers(names);
    say((names.size() == 1 ? QStringLiteral("Usunięto warstwę „") + names[0] + u'”' : QStringLiteral("Usunięto warstwy: %1").arg(names.size()))
        + QStringLiteral(". Oryginalny plik się nie zmienił. „Cofnij” przywraca."));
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
    scale_->setToolTip(QStringLiteral("W tej skali szkic się wydrukuje. Numery na ekranie mają taki rozmiar i położenie jak na wydruku."));
    labelMm_ = new QDoubleSpinBox;
    labelMm_->setRange(0.1, 10);
    labelMm_->setDecimals(1);
    labelMm_->setSingleStep(0.1);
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
    form = group(QStringLiteral("Wygląd szkicu"));
    form->addRow(QStringLiteral("Skala szkicu"), scale_);
    form->addRow(QStringLiteral("Wysokość numerów"), labelMm_);
    shape_ = new QComboBox;
    shape_->addItem(QStringLiteral("Kółko"), Session::PointStyle::Circle);
    shape_->addItem(QStringLiteral("Kropka"), Session::PointStyle::Dot);
    shape_->addItem(QStringLiteral("Krzyżyk"), Session::PointStyle::Cross);
    shapeMm_ = new QDoubleSpinBox;
    shapeMm_->setRange(0.1, 5);
    shapeMm_->setDecimals(1);
    shapeMm_->setSingleStep(0.1);
    shapeMm_->setSuffix(QStringLiteral(" mm"));
    shapeMm_->setToolTip(QStringLiteral("Szerokość znaku na papierze"));
    color_ = new QComboBox;
    for (const auto &[name, rgb] : std::initializer_list<std::pair<const char16_t *, QRgb>>{{u"Czarny", qRgb(0, 0, 0)}, {u"Czerwony", qRgb(196, 24, 46)}, {u"Niebieski", qRgb(0, 70, 190)}, {u"Zielony", qRgb(0, 120, 50)}}) {
        QPixmap px(12, 12);
        px.fill(QColor(rgb));
        color_->addItem(QIcon(px), QString::fromUtf16(name), rgb);
    }
    auto *sign = new QHBoxLayout;
    sign->addWidget(shape_, 1);
    sign->addWidget(shapeMm_);
    form->addRow(QStringLiteral("Znak punktu"), sign);
    form->addRow(QStringLiteral("Kolor"), color_);
    connect(shape_, &QComboBox::activated, this, [this] {
        filling_ = true; // a circle or an x as small as a dot could not be seen
        shapeMm_->setValue(Session::PointStyle::defaultMm(shape_->currentData().toInt()));
        filling_ = false;
        setPointStyle();
    });
    connect(color_, &QComboBox::activated, this, &MainWindow::setPointStyle);
    connect(shapeMm_, &QDoubleSpinBox::valueChanged, this, &MainWindow::setPointStyle);
    textScale_ = new QDoubleSpinBox;
    textScale_->setRange(10, 500);
    textScale_->setDecimals(0);
    textScale_->setSingleStep(10);
    textScale_->setValue(100);
    textScale_->setSuffix(QStringLiteral(" %"));
    textScale_->setToolTip(QStringLiteral("Wielkość opisów z pliku DXF na ekranie i wydruku. Zapisany DXF zachowuje oryginalną."));
    form->addRow(QStringLiteral("Opisy z rysunku"), textScale_);
    connect(textScale_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!filling_)
            session.setTextScale(v / 100);
    });
    form = group(QStringLiteral("Współrzędne w tabeli"));
    form->addRow(QStringLiteral("Układ"), outCrs_);
    form->addRow(QStringLiteral("Dokładność"), decimals_);

    table_ = new QTableView;
    table_->setModel(&points);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i < 4; ++i)
        table_->setColumnWidth(i, table_->fontMetrics().horizontalAdvance(i == 0 ? QStringLiteral("88888") : i == 3 ? QStringLiteral("888.888") : QStringLiteral("8888888.888")) + 18);
    table_->setMinimumHeight(100);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setAlternatingRowColors(true);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QTableView::customContextMenuRequested, this, [this](const QPoint &at) {
        const QVector<int> rows = selectedRows();
        if (rows.isEmpty())
            return;
        QMenu m(this);
        connect(m.addAction(QStringLiteral("Usuń odnośniki (%1)").arg(rows.size())), &QAction::triggered, this, [this, rows] { setLeaders(rows, false); });
        connect(m.addAction(QStringLiteral("Przywróć odnośniki (%1)").arg(rows.size())), &QAction::triggered, this, [this, rows] { setLeaders(rows, true); });
        m.exec(table_->viewport()->mapToGlobal(at));
    });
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
        if (filling_)
            return;
        session.setSketch(scale_->currentData().toInt(), labelMm_->value());
        QSettings().setValue(QStringLiteral("point/text"), labelMm_->value());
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
        if (flip) { // places on the drawing are kept in display axes
            const auto turn = [](QPointF p) { return QPointF(p.y(), p.x()); };
            for (PrintSettings::Spot &p : printSettings.sheets)
                p.center = turn(p.center);
            if (printSettings.center)
                printSettings.center = turn(*printSettings.center);
            map_->fit();
        }
    };
    connect(crs_, &QComboBox::activated, this, change);
    connect(swap_, &QCheckBox::clicked, this, change);
}

void MainWindow::fillLayers()
{
    filling_ = true;
    const QString current = layers_->currentItem() ? layers_->currentItem()->data(Qt::UserRole).toString() : QString();
    const QStringList chosen = selectedLayers();
    layers_->clear();
    for (const Session::LayerInfo &l : session.layerList()) {
        QPixmap px(12, 12);
        px.fill(Qt::gray); // the border keeps black visible on a dark background
        QPainter(&px).fillRect(1, 1, 10, 10, QColor(l.color));
        auto *i = new QListWidgetItem(QIcon(px), l.label(), layers_);
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        i->setCheckState(session.layerVisible(l.name) ? Qt::Checked : Qt::Unchecked);
        i->setData(Qt::UserRole, l.name);
        if (l.name == current)
            layers_->setCurrentItem(i, QItemSelectionModel::NoUpdate);
        i->setSelected(chosen.contains(l.name));
    }
    filling_ = false;
    fillPointLayers();
}

QStringList MainWindow::selectedLayers() const
{
    QStringList r;
    for (int i = 0; i < layers_->count(); ++i)
        if (layers_->item(i)->isSelected())
            r << layers_->item(i)->data(Qt::UserRole).toString();
    return r;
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
    for (const Session::LayerInfo &l : session.layerList())
        names << l.name;
    for (const Layer &l : session.drawing().layers) // empty ones are not in the panel
        if (!l.removed && !names.contains(l.name, Qt::CaseInsensitive))
            names << l.name;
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
    fillParts();
    restore_->setVisible(session.canRestoreVisible());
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
    textScale_->setValue(session.textScale() * 100);
    filling_ = false;
    showSheets();
    const int sel = int(session.selected().size());
    const auto total = session.state().points.size(), shown = session.visiblePoints().count(true);
    pointInfo_->setText(QStringLiteral("Punkty: %1%2%3").arg(total).arg(shown < total ? QStringLiteral(" (widoczne: %1)").arg(shown) : QString()).arg(sel ? QStringLiteral("   Zaznaczone linie: %1").arg(sel) : QString()));
    const auto &lab = map_->labels();
    const auto crowded = std::count_if(lab.cbegin(), lab.cend(), [](const PlacedLabel &l) { return !l.ok; });
    crowdInfo_->setVisible(crowded > 0);
    crowdInfo_->setText(QStringLiteral("Brak miejsca na numery: %1. Są ukryte. Wybierz większą skalę szkicu lub mniejsze numery.").arg(crowded));
    if (on)
    {
        QString name = QFileInfo(project_.isEmpty() ? session.path() : project_).fileName();
        if (const auto n = session.parts().size())
            name += QStringLiteral(" + %1 DXF").arg(n);
        setWindowTitle(name + (session.modified() ? QStringLiteral(" •") : QString()) + QStringLiteral(" – GeoSzkic"));
    }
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
    o.pointColor = session.pointStyle().color;
    for (auto it = session.state().edits.cbegin(); it != session.state().edits.cend(); ++it)
        o.edits.insert(session.drawing().prims[it.key()].src, *it);
    for (const Note &n : session.state().notes) {
        const TextShape t = textShape(session, n);
        const QPointF down(t.dir.y(), -t.dir.x()), dir = session.toFile(t.dir);
        double y = t.height;
        for (const QString &l : n.text.split(u'\n')) {
            if (!l.trimmed().isEmpty())
                o.texts.push_back({l, n.layer, n.color, session.toFile(t.at + down * y), t.height, std::atan2(dir.y(), dir.x()) * 180 / M_PI});
            y += t.height * 1.67;
        }
    }
    o.lines = session.state().added;
    o.points = session.state().points;
    o.removeLayers = QStringList(session.state().removed.cbegin(), session.state().removed.cend());
    o.textHeight = labelSize(session, session.sketchScale(), session.labelMm()).height;
    *crowded = 0;
    for (const PlacedLabel &l : layoutLabels(session, session.sketchScale(), session.labelMm(), true)) {
        *crowded += !l.ok;
        o.labels.push_back({{l.box.left(), l.box.top() + l.descent}, l.box.width(), l.leader, l.from, l.to, l.end});
    }
    return o;
}

QString MainWindow::exportLayers(const QStringList &layers, const QString &path, QString *note)
{
    const QFileInfo dst(path);
    if (isSource(path))
        return QStringLiteral("To jest oryginalny rysunek. Wybierz inną nazwę, żeby go nie nadpisać.");
    const auto same = [&](const QString &n) { return layers.contains(n, Qt::CaseInsensitive); };
    int crowded = 0;
    ExportOptions all = exportOptions(&crowded), o = all;
    o.onlyLayers = layers;
    o.lines.removeIf([&](const AddedLayer &l) { return !same(l.name); });
    o.texts.removeIf([&](const ExportText &x) { return !same(x.layer); });
    o.points.clear();
    o.labels.clear();
    for (qsizetype i = 0; i < all.points.size(); ++i)
        if (same(all.points[i].layer)) {
            o.points.push_back(all.points[i]);
            o.labels.push_back(all.labels[i]);
        }
    // Objects of these layers inside blocks placed on other layers stay behind
    const Drawing &d = session.drawing();
    QSet<int> ids;
    for (const QString &n : layers)
        ids.insert(d.findLayer(n));
    int kept = 0, inBlocks = 0;
    for (const Prim &p : d.prims) {
        if (d.isRemoved(p))
            continue;
        int root = p.via;
        while (root >= 0 && d.inserts[root].parent >= 0)
            root = d.inserts[root].parent;
        if (ids.contains(root < 0 ? p.layer : d.inserts[root].layer))
            ++kept;
        else if (ids.contains(p.layer))
            ++inBlocks;
    }
    if (!kept && o.points.isEmpty() && o.lines.isEmpty() && o.texts.isEmpty())
        return QStringLiteral("Obiekty z wybranych warstw są tylko wewnątrz bloków z innych warstw, więc nie da się ich wyeksportować osobno.");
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

void MainWindow::askExportLayers(const QStringList &layers)
{
    const QFileInfo src(session.path());
    QString safe = layers.size() == 1 ? layers[0] : QStringLiteral("warstwy");
    for (QChar &c : safe)
        if (QStringLiteral("<>/\\\":;?*|").contains(c))
            c = u'_';
    const QString title = layers.size() == 1 ? QStringLiteral("Eksportuj warstwę") : QStringLiteral("Eksportuj warstwy");
    const QString p = QFileDialog::getSaveFileName(this, title, src.absolutePath() + u'/' + src.completeBaseName() + u'_' + safe + QStringLiteral(".dxf"),
                                                   QStringLiteral("Rysunek DXF (*.dxf)"));
    if (p.isEmpty())
        return;
    QString note;
    if (const QString e = exportLayers(layers, p, &note); !e.isEmpty())
        return warn(title, e);
    say((layers.size() == 1 ? QStringLiteral("Zapisano warstwę „") + layers[0] + QStringLiteral("” w pliku ") : QStringLiteral("Zapisano warstwy (%1) w pliku ").arg(layers.size()))
        + QFileInfo(p).fileName() + QStringLiteral(". ") + note);
}

// The drawing itself or one of the attached ones
bool MainWindow::isSource(const QString &path) const
{
    const QString to = QFileInfo(path).canonicalFilePath(); // empty for a new file
    if (to.isEmpty())
        return false;
    return QFileInfo(session.path()).canonicalFilePath() == to
        || std::any_of(session.parts().cbegin(), session.parts().cend(), [&](const Session::Part &p) { return QFileInfo(p.path).canonicalFilePath() == to; });
}

QString MainWindow::saveDxf(const QString &path)
{
    const QFileInfo dst(path);
    if (isSource(path))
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
    const Session::State &st = session.state();
    const bool empty = st.points.isEmpty() && st.added.isEmpty() && st.removed.isEmpty() && st.notes.isEmpty() && st.edits.isEmpty() && session.parts().isEmpty() && printSettings.sheets.isEmpty();
    if (!session.modified() || (empty && project_.isEmpty()))
        return true;
    QMessageBox m(QMessageBox::Question, QStringLiteral("Niezapisane zmiany"),
                  QStringLiteral("Twoja praca nad rysunkiem nie jest zapisana.\n\nProjekt pozwala wrócić do niej później. DXF jest gotowym rysunkiem do przekazania dalej."), QMessageBox::NoButton, this);
    auto *save = m.addButton(QStringLiteral("Zapisz projekt"), QMessageBox::AcceptRole);
    auto *dxf = m.addButton(QStringLiteral("Zapisz DXF…"), QMessageBox::AcceptRole);
    auto *drop = m.addButton(QStringLiteral("Nie zapisuj"), QMessageBox::DestructiveRole);
    m.addButton(QStringLiteral("Anuluj"), QMessageBox::RejectRole);
    m.setDefaultButton(save);
    m.exec();
    return m.clickedButton() == drop || (m.clickedButton() == save && askSaveProject()) || (m.clickedButton() == dxf && askSaveDxf());
}

static QString projectNextTo(const QString &drawing)
{
    const QFileInfo f(drawing);
    return f.absolutePath() + u'/' + f.completeBaseName() + QStringLiteral(".geoszkic");
}

QString MainWindow::saveProject(const QString &path)
{
    if (!isProject(path))
        return QStringLiteral("Plik projektu musi mieć rozszerzenie .geoszkic.");
    const QDir dir = QFileInfo(path).absoluteDir();
    // both ways of finding the drawing: next to the project and where it was
    const auto place = [&](const QString &p) { return QJsonObject{{"near", dir.relativeFilePath(p)}, {"path", QFileInfo(p).absoluteFilePath()}}; };
    QJsonObject work = session.toJson();
    QJsonArray parts;
    for (const Session::Part &p : session.parts())
        parts.push_back(place(p.path));
    const Session::PointStyle &look = session.pointStyle();
    const QJsonObject o{{"format", "GeoSzkic"}, {"version", 1}, {"drawing", place(session.path())}, {"parts", parts}, {"work", work}, {"print", toJson(printSettings)},
                        {"look", QJsonObject{{"shape", look.shape}, {"mm", look.mm}, {"color", double(look.color)}, {"withLines", session.hidesWithLines()}}}, {"pointLayer", pointLayer()}};
    if (const QString e = writeFile(path, QJsonDocument(o).toJson(QJsonDocument::Indented)); !e.isEmpty())
        return e;
    project_ = path;
    session.markSaved();
    say(QStringLiteral("Zapisano projekt ") + QFileInfo(path).fileName());
    return {};
}

static QJsonObject readProject(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Nie udało się otworzyć projektu: %1").arg(f.errorString());
        return {};
    }
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o["format"].toString() != QLatin1String("GeoSzkic") && o["format"].toString() != QLatin1String("geoTools"))
        *error = QStringLiteral("To nie jest plik projektu GeoSzkic albo jest uszkodzony.");
    else if (o["version"].toInt() > 1)
        *error = QStringLiteral("Ten projekt zapisano w nowszej wersji GeoSzkic. Zaktualizuj program.");
    return error->isEmpty() ? o : QJsonObject{};
}

// The file next to the project goes first: both may have been copied to another computer
static QString locate(const QJsonObject &place, const QString &project)
{
    const QString near = QFileInfo(project).absoluteDir().absoluteFilePath(place["near"].toString());
    for (const QString &p : {QDir::cleanPath(near), place["path"].toString()})
        if (!p.isEmpty() && QFileInfo(p).isFile())
            return p;
    return {};
}

QString MainWindow::drawingOf(const QString &project) const
{
    QString error;
    const QJsonObject o = readProject(project, &error);
    return error.isEmpty() ? locate(o["drawing"].toObject(), project) : QString();
}

QString MainWindow::openProject(const QString &path, const QString &drawing)
{
    QString error;
    const QJsonObject o = readProject(path, &error);
    if (!error.isEmpty())
        return error;
    const QString file = drawing.isEmpty() ? locate(o["drawing"].toObject(), path) : drawing;
    if (file.isEmpty())
        return QStringLiteral("Nie znaleziono rysunku tego projektu: ") + o["drawing"]["path"].toString();
    QJsonObject work = o["work"].toObject();
    QJsonArray parts = work["parts"].toArray();
    for (int i = 0; i < parts.size(); ++i) {
        const QString p = locate(o["parts"][i].toObject(), path);
        if (p.isEmpty())
            return QStringLiteral("Nie znaleziono dołączonego rysunku: ") + parts.at(i)["path"].toString();
        QJsonObject one = parts[i].toObject();
        one["path"] = p;
        parts[i] = one;
    }
    work["parts"] = parts;
    Session::Lost lost;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    try {
        lost = session.restore(work, file);
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
    QApplication::restoreOverrideCursor();
    if (!error.isEmpty())
        return error;
    const QJsonObject look = o["look"].toObject();
    session.setPointStyle({std::clamp(look["shape"].toInt(), 0, 2), std::clamp(look["mm"].toDouble(0.1), 0.1, 5.0), QRgb(look["color"].toDouble(double(qRgb(0, 0, 0))))});
    showPointStyle();
    withLines_->setChecked(look["withLines"].toBool(true));
    printSettings = printSettingsFrom(o["print"].toObject());
    sheetsAt_ = session.sketchScale();
    if (const QString l = o["pointLayer"].toString(); !l.isEmpty())
        pointLayer_->setEditText(l);
    fillLayers();
    project_ = path;
    map_->fit();
    session.markSaved();
    if (lost.texts.isEmpty() && lost.points.isEmpty())
        say(QStringLiteral("Wczytano projekt ") + QFileInfo(path).fileName());
    else
        tellLost(lost);
    return {};
}

QString MainWindow::attachDxf(const QString &path, bool ownLayers)
{
    const QString key = QFileInfo(path).canonicalFilePath();
    if (key == QFileInfo(session.path()).canonicalFilePath() || std::any_of(session.parts().cbegin(), session.parts().cend(), [&](const Session::Part &p) { return QFileInfo(p.path).canonicalFilePath() == key; }))
        return QStringLiteral("Ten plik jest już w rysunku.");
    QString note;
    const auto before = session.drawing().prims.size();
    try {
        session.attach({QFileInfo(path).absoluteFilePath(), ownLayers}, &note);
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    map_->fit();
    statusBar()->showMessage(QStringLiteral("Dołączono ") + QFileInfo(path).fileName() + QStringLiteral(", obiekty: %1. ").arg(session.drawing().prims.size() - before) + note, 15000);
    return {};
}

QString MainWindow::detachDxf(int part)
{
    try {
        session.detach(part);
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    say(QStringLiteral("Odłączono rysunek. Punkty zostały."));
    return {};
}

QString MainWindow::replaceDrawing(const QString &path)
{
    Session::Lost lost;
    const QString title = printSettings.title;
    try {
        lost = session.replace(QFileInfo(path).absoluteFilePath());
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
    fillLayers();
    tellLost(lost);
    return {};
}

void MainWindow::tellLost(const Session::Lost &l)
{
    if (l.points.isEmpty() && l.texts.isEmpty())
        return say(QStringLiteral("Rysunek podmieniony. Wszystkie punkty i teksty pasują."));
    rows_ = l.points; // marked in the table and on the map
    QItemSelection sel;
    for (const int r : l.points)
        sel.select(points.index(r, 0), points.index(r, points.columnCount() - 1));
    table_->selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
    if (!l.points.isEmpty())
        table_->scrollTo(points.index(l.points[0], 0));
    QStringList t;
    if (!l.points.isEmpty()) {
        QStringList nr;
        for (qsizetype i = 0; i < std::min<qsizetype>(l.points.size(), 12); ++i)
            nr << session.state().points[l.points[i]].nr;
        t << QStringLiteral("Punkty, które nie leżą już na żadnej linii: %1 (").arg(l.points.size()) + nr.join(QStringLiteral(", ")) + (l.points.size() > 12 ? QStringLiteral("…") : QString()) + QStringLiteral("). Są zaznaczone w tabeli i na rysunku.");
    }
    if (!l.texts.isEmpty())
        t << QStringLiteral("Zmienione teksty, których nie ma w nowym rysunku: ") + l.texts.mid(0, 12).join(QStringLiteral(", ")) + (l.texts.size() > 12 ? QStringLiteral("…") : QString());
    lostText_ = t.join(QStringLiteral("\n\n"));
    QTimer::singleShot(0, this, [this] {
        if (!lostText_.isEmpty() && isVisible() && !quiet)
            QMessageBox::information(this, QStringLiteral("Nowy rysunek różni się od poprzedniego"), lostText_);
    });
    say(t.join(u' '));
}

void MainWindow::fillParts()
{
    partsMenu_->clear();
    const auto &parts = session.parts();
    partsMenu_->setEnabled(!parts.isEmpty());
    for (int i = 0; i < parts.size(); ++i)
        connect(partsMenu_->addAction(QFileInfo(parts[i].path).fileName()), &QAction::triggered, this, [this, i] {
            if (const QString e = detachDxf(i); !e.isEmpty())
                warn(QStringLiteral("Nie udało się odłączyć rysunku"), e);
        });
}

bool MainWindow::askSaveProject(bool other)
{
    QString p = other ? QString() : project_;
    if (p.isEmpty()) {
        p = QFileDialog::getSaveFileName(this, QStringLiteral("Zapisz projekt"), project_.isEmpty() ? projectNextTo(session.path()) : project_, QStringLiteral("Projekt GeoSzkic (*.geoszkic)"));
        if (p.isEmpty())
            return false;
        if (!isProject(p))
            p += QStringLiteral(".geoszkic");
    }
    const QString e = saveProject(p);
    if (!e.isEmpty())
        warn(QStringLiteral("Nie zapisano projektu"), e);
    return e.isEmpty();
}

void MainWindow::askAttach()
{
    const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Dołącz rysunek"), QFileInfo(session.path()).absolutePath(), QStringLiteral("Rysunek DXF (*.dxf *.DXF)"));
    if (p.isEmpty())
        return;
    QMessageBox m(QMessageBox::Question, QStringLiteral("Dołącz DXF"),
                  QStringLiteral("Co zrobić z warstwami o takich samych nazwach?\n\nPołączone włączasz i wyłączasz razem. Osobne dostaną dopisek, np. „GAZ_2”."), QMessageBox::NoButton, this);
    auto *shared = m.addButton(QStringLiteral("Połącz"), QMessageBox::AcceptRole);
    auto *own = m.addButton(QStringLiteral("Osobne"), QMessageBox::AcceptRole);
    m.addButton(QStringLiteral("Anuluj"), QMessageBox::RejectRole);
    m.setDefaultButton(shared);
    m.exec();
    if (m.clickedButton() != shared && m.clickedButton() != own)
        return;
    if (const QString e = attachDxf(p, m.clickedButton() == own); !e.isEmpty())
        warn(QStringLiteral("Nie udało się dołączyć rysunku"), e);
}

void MainWindow::askReplace()
{
    const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Podmień rysunek na nowszy"), QFileInfo(session.path()).absolutePath(), QStringLiteral("Rysunek DXF (*.dxf *.DXF)"));
    if (p.isEmpty())
        return;
    if (const QString e = replaceDrawing(p); !e.isEmpty())
        warn(QStringLiteral("Nie udało się podmienić rysunku"), e);
}

void MainWindow::openProjectWithPrompt(const QString &path)
{
    QString drawing;
    QString error;
    readProject(path, &error);
    if (error.isEmpty() && drawingOf(path).isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Otwórz projekt"), QStringLiteral("Nie znaleziono rysunku tego projektu. Wskaż plik DXF."));
        drawing = QFileDialog::getOpenFileName(this, QStringLiteral("Wskaż rysunek projektu"), QFileInfo(path).absolutePath(), QStringLiteral("Rysunek DXF (*.dxf *.DXF)"));
        if (drawing.isEmpty())
            return;
    }
    if (const QString e = error.isEmpty() ? openProject(path, drawing) : error; !e.isEmpty())
        warn(QStringLiteral("Nie udało się otworzyć projektu"), e);
}

void MainWindow::openWithPrompt(const QString &path)
{
    if (!confirmDiscard())
        return;
    QSettings().setValue(QStringLiteral("dir"), QFileInfo(path).absolutePath());
    if (isProject(path))
        return openProjectWithPrompt(path);
    QString p = projectNextTo(path);
    if (!QFileInfo(p).isFile())
        p.replace(p.size() - 9, 9, QStringLiteral(".geotools"));
    if (QFileInfo(p).isFile()) {
        QMessageBox m(QMessageBox::Question, QStringLiteral("Otwórz rysunek"), QStringLiteral("Obok rysunku jest zapisany projekt z Twoją pracą. Wczytać go?"), QMessageBox::NoButton, this);
        auto *yes = m.addButton(QStringLiteral("Wczytaj projekt"), QMessageBox::AcceptRole);
        auto *no = m.addButton(QStringLiteral("Tylko rysunek"), QMessageBox::RejectRole);
        m.setDefaultButton(yes);
        m.setEscapeButton(no);
        m.exec();
        if (m.clickedButton() == yes)
            return openProjectWithPrompt(p);
    }
    if (const QString e = openFile(path); !e.isEmpty())
        warn(QStringLiteral("Nie udało się otworzyć pliku"), e);
}

void MainWindow::askOpen()
{
    const QString p = QFileDialog::getOpenFileName(this, QStringLiteral("Otwórz rysunek lub projekt"), QSettings().value(QStringLiteral("dir")).toString(), QStringLiteral("Rysunek DXF lub projekt (*.dxf *.DXF *.geoszkic *.geotools)"));
    if (!p.isEmpty())
        openWithPrompt(p);
}

bool MainWindow::askSaveDxf()
{
    const QFileInfo src(session.path());
    const QString p = QFileDialog::getSaveFileName(this, QStringLiteral("Zapisz jako nowy DXF"), src.absolutePath() + u'/' + src.completeBaseName() + QStringLiteral("_GeoSzkic.dxf"),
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
        if (u.isLocalFile() && (u.toLocalFile().endsWith(QLatin1String(".dxf"), Qt::CaseInsensitive) || MainWindow::isProject(u.toLocalFile()) || isPointFile(u.toLocalFile())))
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
