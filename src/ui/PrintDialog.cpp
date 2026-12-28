#include "PrintDialog.h"
#include "Fold.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPrintDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {

QRectF scaled(const QRectF &r, double k) { return {r.x() * k, r.y() * k, r.width() * k, r.height() * k}; }

QPointF mapCenter(const Session &s, const PrintSettings &o) { return o.center.value_or(s.visibleBox().center()); }

// k: device pixels per millimetre; minLine keeps thin lines visible on screen
void drawMap(QPainter &p, double k, const Session &s, const PrintSettings &o, const Sheet &sh, const QVector<PlacedLabel> &labels, double minLine)
{
    ViewBox v;
    v.center = mapCenter(s, o);
    v.scale = 1000.0 / s.sketchScale() * k;
    v.size = sh.map.size() * k;
    RenderStyle st;
    st.line = std::max(0.18 * k, minLine);
    st.mm = k;
    st.thin = std::max(0.09 * k, minLine);
    st.added = std::max(0.35 * k, minLine * 1.5);
    st.point = s.pointStyle().mm / 2 * k;
    st.minText = 0.5 * k;
    st.selection = false;
    st.maxLabels = 1 << 30;
    st.minLabel = 0; // on paper every number counts, however small
    if (o.labels) {
        st.labels = &labels;
        st.labelHeight = labelSize(s, s.sketchScale(), s.labelMm()).height;
    }
    p.setRenderHint(QPainter::Antialiasing);
    renderDrawing(p, s, v, st);
}

// In the margin above the frame, so it takes no place from the drawing. index: page of this print, from 0
void drawPageNumber(QPainter &p, double k, const PrintSettings &o, const Sheet &sh, int index)
{
    if (!o.numbers)
        return;
    p.setPen(Qt::black);
    // printers leave out about 5 mm at the edge of the paper
    drawCadText(p, QPointF(sh.page.center().x(), sh.page.top() - 1.7) * k, QStringLiteral("- %1 -").arg(o.first + index), 3 * k, 0, 1, 0);
}

// North is always up. The white edge keeps the arrow readable on top of the drawing.
void drawNorth(QPainter &p, double k, const Sheet &sh)
{
    const double x = sh.map.right() - 9, y = sh.map.top() + 5;
    const auto shape = [&](std::initializer_list<QPointF> pts) {
        QPolygonF f;
        for (const QPointF &q : pts)
            f << (QPointF(x, y) + q) * k;
        return f;
    };
    const QPolygonF whole = shape({{0, 5}, {-4, 19}, {0, 16}, {4, 19}}), right = shape({{0, 5}, {0, 16}, {4, 19}});
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::white);
    p.setPen(QPen(Qt::white, 2 * k, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolygon(whole);
    p.drawEllipse(QPointF(x, y + 1.7) * k, 2 * k, 2 * k);
    p.setPen(QPen(Qt::black, 0.3 * k, Qt::SolidLine, Qt::RoundCap, Qt::MiterJoin));
    p.drawPolygon(whole);
    p.setBrush(Qt::black);
    p.drawPolygon(right);
    drawCadText(p, QPointF(x, y + 3.6) * k, QStringLiteral("N"), 3.8 * k, 0, 1, 0);
}

void drawSurround(QPainter &p, double k, const Session &s, const PrintSettings &o, const Sheet &sh, int number)
{
    const auto text = [&](double x, double y, const QString &t, double h, int al = 0) { drawCadText(p, {x * k, y * k}, t, h * k, 0, al, 0); };
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::black, 0.3 * k));
    if (o.frame)
        p.drawRect(scaled(sh.map, k));
    drawPageNumber(p, k, o, sh, number);
    if (o.north)
        drawNorth(p, k, sh);
    if (!o.footer)
        return;
    p.drawRect(scaled(sh.foot, k));
    const QRectF &f = sh.foot;
    const double y = f.top();

    // North arrow
    const double nx = f.right() - 58, ny = y + 2.5;
    p.setBrush(Qt::black);
    p.setPen(Qt::NoPen);
    p.drawPolygon(QPolygonF({{nx * k, ny * k}, {(nx - 2) * k, (ny + 8) * k}, {nx * k, (ny + 6.2) * k}, {(nx + 2) * k, (ny + 8) * k}}));
    p.setPen(Qt::black);
    text(nx, ny + 12, QStringLiteral("N"), 2.6, 1);

    text(f.left() + 4, y + 7.5, o.title, 3.4);
    text(f.left() + 4, y + 13.5,
         QStringLiteral("Układ rysunku: %1    %2").arg(crsName(s.crs()), QDate::currentDate().toString(QStringLiteral("dd.MM.yyyy")))
             + (o.maps() > 1 ? QStringLiteral("    Arkusz %1 z %2").arg(number + 1).arg(o.maps()) : QString()),
         2);
    text(f.right() - 4, y + 7.5, QStringLiteral("Skala 1:%1").arg(s.sketchScale()), 3.4, 2);
    // Scale bar, 4 x 1 cm
    const double bx = f.right() - 44;
    for (int i = 0; i < 4; ++i) {
        p.setPen(QPen(Qt::black, 0.15 * k));
        p.setBrush(i % 2 ? Qt::white : Qt::black);
        p.drawRect(scaled({bx + i * 10, y + 13, 10, 1.4}, k));
    }
    p.setPen(Qt::black);
    text(bx, y + 12, QStringLiteral("0"), 1.6);
    text(bx + 40, y + 12, QStringLiteral("%1 m").arg(s.sketchScale() * 0.04), 1.6, 2);
}

// Coordinate list layout
struct ListLayout {
    static constexpr double top = 14, gap = 5;
    int cols, rows, pages;
    double f, rowH, colW; // f: size of the text, 1 = 2 mm
    ListLayout(const Sheet &sh, const PointModel &pts, double mm) : f(mm / 2), rowH(5.5 * f)
    {
        cols = std::max(1, int(sh.page.width() / ((pts.header().size() > 3 ? 95 : 85) * f)));
        colW = (sh.page.width() - (cols - 1) * gap) / cols;
        rows = std::max(1, int((sh.page.height() - top) / rowH) - 1);
        pages = (int(pts.visibleRows().size()) + rows * cols - 1) / (rows * cols);
    }
};

int pageCount(const PointModel &pts, const PrintSettings &o) { return o.maps() + (o.table && !pts.visibleRows().isEmpty() ? ListLayout(sheetFor(o), pts, o.listMm).pages : 0); }

void drawList(QPainter &p, double k, const Session &s, const PointModel &pts, const PrintSettings &o, const Sheet &sh, int pg)
{
    const auto text = [&](double x, double y, const QString &t, double h, int al = 0) { drawCadText(p, {x * k, y * k}, t, h * k, 0, al, 0); };
    const ListLayout l(sh, pts, o.listMm);
    const QRectF &page = sh.page;
    const QStringList head = pts.header();
    const QVector<int> shown = pts.visibleRows();
    const int n = int(shown.size());
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::black);
    text(page.left(), page.top() + 4, QStringLiteral("Wykaz współrzędnych: %1").arg(o.title), 3.2);
    text(page.left(), page.top() + 9.5, QStringLiteral("Układ: %1").arg(crsName(s.outCrs())), 2.2);
    drawPageNumber(p, k, o, sh, o.maps() + pg);
    if (!o.numbers) // two different numbers on one page would be confusing
        text(page.right(), page.top() + 9.5, QStringLiteral("strona %1 z %2").arg(pg + 1).arg(l.pages), 2.2, 2);
    for (int c = 0; c < l.cols; ++c) {
        const double x = page.left() + c * (l.colW + l.gap), nrW = l.colW * 0.22;
        const double w = (l.colW - nrW) / double(head.size() - 1);
        const auto line = [&](int r, const QStringList &cells, bool header) {
            const QRectF cell(x, page.top() + l.top + r * l.rowH, l.colW, l.rowH);
            p.setPen(QPen(QColor(120, 120, 120), 0.12 * k));
            p.setBrush(header ? QBrush(QColor(232, 235, 239)) : QBrush(Qt::NoBrush));
            p.drawRect(scaled(cell, k));
            p.setPen(Qt::black);
            const double base = cell.top() + 3.8 * l.f, h = 2 * l.f;
            text(x + 1.5 * l.f, base, cells[0], h);
            for (int j = 1; j < cells.size(); ++j)
                text(x + nrW + w * j - 1.5 * l.f, base, cells[j], h, 2);
        };
        const int first = pg * l.rows * l.cols + c * l.rows;
        if (first >= n)
            break;
        line(0, head, true);
        for (int r = 0; r < l.rows && first + r < n; ++r)
            line(r + 1, pts.row(shown[first + r]), false);
    }
}

bool drawingFits(const Session &s, const PrintSettings &o)
{
    const QSizeF m = sheetFor(o).map.size() * (s.sketchScale() / 1000.0);
    const QPointF c = mapCenter(s, o);
    const QRectF area(c.x() - m.width() / 2, c.y() - m.height() / 2, m.width(), m.height()), box = s.visibleBox();
    return box.left() >= area.left() && box.right() <= area.right() && box.top() >= area.top() && box.bottom() <= area.bottom();
}

int crowdedCount(const QVector<PlacedLabel> &l)
{
    return int(std::count_if(l.cbegin(), l.cend(), [](const PlacedLabel &q) { return q.forced; }));
}

} // namespace

QSizeF labelSafeArea(const Sheet &s) { return {s.map.width() - 16, s.map.height() - 16}; }

void applyPage(QPrinter &p, const PrintSettings &o)
{
    p.setFullPage(true);
    p.setPageSize(QPageSize(o.paper));
    p.setPageOrientation(o.landscape ? QPageLayout::Landscape : QPageLayout::Portrait);
    p.setDocName(o.title);
}

PrintResult printSession(QPrinter &pr, const Session &s, const PointModel &pts, const PrintSettings &o)
{
    PrintResult res;
    applyPage(pr, o.at(0));
    QPainter p(&pr);
    if (!p.isActive())
        return res;
    const double k = pr.resolution() / 25.4;
    QVector<PlacedLabel> labels;
    if (o.labels)
        labels = layoutLabels(s, s.sketchScale(), s.labelMm());
    res.crowded = crowdedCount(labels);
    res.fits = o.sheets.isEmpty() ? drawingFits(s, o) : true;
    const auto newPage = [&](bool landscape) {
        pr.setPageOrientation(landscape ? QPageLayout::Landscape : QPageLayout::Portrait);
        pr.newPage();
    };
    for (int i = 0; i < o.maps(); ++i) {
        const PrintSettings one = o.at(i);
        const Sheet sh = sheetFor(one);
        if (i)
            newPage(one.landscape);
        p.save();
        p.setClipRect(scaled(sh.map, k));
        p.translate(sh.map.topLeft() * k);
        drawMap(p, k, s, one, sh, labels, 0);
        p.restore();
        drawSurround(p, k, s, one, sh, i);
    }
    res.pages = pageCount(pts, o);
    for (int i = o.maps(); i < res.pages; ++i) {
        newPage(o.landscape);
        drawList(p, k, s, pts, o, sheetFor(o), i - o.maps());
    }
    return res;
}

// ---- Preview ----

SheetPreview::SheetPreview(const Session &s, const PointModel &pts, PrintSettings &o, QWidget *parent) : QWidget(parent), s_(s), pts_(pts), o_(o)
{
    setMinimumSize(420, 420);
    setCursor(Qt::OpenHandCursor);
}

const QVector<PlacedLabel> &SheetPreview::labels()
{
    if (labelsVersion_ != s_.layoutVersion()) {
        labels_ = layoutLabels(s_, s_.sketchScale(), s_.labelMm());
        labelsVersion_ = s_.layoutVersion();
    }
    return labels_;
}

double SheetPreview::pixelsPerMm() const
{
    const QSizeF z = sheetFor(o_.at(page_)).paper.size();
    return std::max(0.05, std::min((width() - 24) / z.width(), (height() - 24) / z.height()));
}

QPointF SheetPreview::origin() const
{
    const QSizeF z = sheetFor(o_.at(page_)).paper.size() * pixelsPerMm();
    return {(width() - z.width()) / 2, (height() - z.height()) / 2};
}

void SheetPreview::refresh()
{
    page_ = std::min(page_, pageCount(pts_, o_) - 1);
    setCursor(page_ < o_.maps() ? Qt::OpenHandCursor : Qt::ArrowCursor);
    dirty_ = true;
    QWidget::update();
}

void SheetPreview::setPage(int page)
{
    page_ = std::clamp(page, 0, pageCount(pts_, o_) - 1);
    refresh();
}

void SheetPreview::renderMap()
{
    const Sheet sh = sheetFor(o_.at(page_));
    const double k = pixelsPerMm(), r = devicePixelRatioF();
    QElapsedTimer t;
    t.start();
    map_ = QPixmap((sh.map.size() * k * r).toSize().expandedTo({1, 1}));
    map_.setDevicePixelRatio(r);
    map_.fill(Qt::white);
    QPainter p(&map_);
    drawMap(p, k, s_, o_.at(page_), sh, labels(), 0.7);
    renderMs_ = t.elapsed();
    shift_ = {};
    dirty_ = false;
}

void SheetPreview::paintEvent(QPaintEvent *)
{
    const Sheet sh = sheetFor(o_.at(page_));
    const double k = pixelsPerMm();
    QPainter p(this);
    p.fillRect(rect(), QColor(150, 154, 160));
    p.translate(origin());
    p.fillRect(scaled(sh.paper, k), Qt::white);
    if (page_ >= o_.maps())
        return drawList(p, k, s_, pts_, o_, sh, page_ - o_.maps());
    // Slow drawings: while dragging only shift the last image
    if (dirty_ && !(drag_ && renderMs_ > 60))
        renderMap();
    p.save();
    p.setClipRect(scaled(sh.map, k));
    p.drawPixmap(sh.map.topLeft() * k + shift_, map_);
    p.restore();
    drawSurround(p, k, s_, o_, sh, page_);
}

void SheetPreview::resizeEvent(QResizeEvent *) { dirty_ = true; }

void SheetPreview::mousePressEvent(QMouseEvent *e)
{
    if (page_ >= o_.maps() || e->button() != Qt::LeftButton)
        return;
    drag_ = true;
    last_ = e->position();
    setCursor(Qt::ClosedHandCursor);
}

void SheetPreview::mouseMoveEvent(QMouseEvent *e)
{
    if (!drag_)
        return;
    const QPointF d = e->position() - last_;
    last_ = e->position();
    const double metres = s_.sketchScale() / 1000.0 / pixelsPerMm(); // per pixel
    const QPointF by = QPointF(-d.x(), d.y()) * metres;
    if (o_.sheets.isEmpty())
        o_.center = mapCenter(s_, o_) + by;
    else
        o_.sheets[page_].center += by;
    shift_ += d;
    dirty_ = true;
    QWidget::update();
}

void SheetPreview::mouseReleaseEvent(QMouseEvent *e)
{
    if (!drag_ || e->button() != Qt::LeftButton)
        return;
    drag_ = false;
    refresh();
    emit moved();
}

// ---- Dialog ----

void fillFoot(QComboBox *foot, QDoubleSpinBox *space)
{
    foot->addItems({QStringLiteral("Bez tabelki"), QStringLiteral("Tabelka"), QStringLiteral("Puste miejsce")});
    foot->setToolTip(QStringLiteral("Tabelka: tytuł, skala i układ. Puste miejsce: na własną tabelkę lub pieczątkę."));
    space->setRange(5, 200);
    space->setDecimals(0);
    space->setSingleStep(5);
    space->setSuffix(QStringLiteral(" mm"));
    space->setValue(30);
    space->setToolTip(QStringLiteral("Wysokość pustego miejsca na dole"));
}

void showFoot(QComboBox *foot, QDoubleSpinBox *space, const PrintSettings &o)
{
    const QSignalBlocker a(foot), b(space);
    foot->setCurrentIndex(o.footer ? 1 : o.space > 0 ? 2 : 0);
    if (o.space > 0)
        space->setValue(o.space);
    space->setVisible(!o.footer && o.space > 0);
}

void readFoot(const QComboBox *foot, const QDoubleSpinBox *space, PrintSettings &o)
{
    o.footer = foot->currentIndex() == 1;
    o.space = foot->currentIndex() == 2 ? space->value() : 0;
}

PrintDialog::PrintDialog(Session &s, const PointModel &pts, PrintSettings &o, QPointF viewCenter, QWidget *parent)
    : QDialog(parent), s_(s), pts_(pts), o_(o)
{
    setWindowTitle(QStringLiteral("Wydruk"));
    resize(1020, 760);
    title_ = new QLineEdit(o.title);
    paper_ = new QComboBox;
    for (const auto &[name, id] : std::initializer_list<std::pair<const char *, QPageSize::PageSizeId>>{{"A4", QPageSize::A4}, {"A3", QPageSize::A3}, {"A2", QPageSize::A2}, {"A1", QPageSize::A1}, {"A0", QPageSize::A0}})
        paper_->addItem(QLatin1String(name), int(id));
    paper_->setCurrentIndex(paper_->findData(int(o.paper)));
    orient_ = new QComboBox;
    orient_->addItems({QStringLiteral("Pionowo"), QStringLiteral("Poziomo")});
    orient_->setCurrentIndex(o.at(0).landscape);
    range_ = new QComboBox;
    range_->addItems({QStringLiteral("Wszystkie arkusze (%1)").arg(o.maps()), QStringLiteral("Tylko arkusz z podglądu")});
    scale_ = new QComboBox;
    scale_->setEditable(true);
    scale_->setInsertPolicy(QComboBox::NoInsert);
    scale_->setToolTip(QStringLiteral("Wybierz z listy albo wpisz własną, np. 1:750"));
    for (const int v : kScales)
        scale_->addItem(QStringLiteral("1:%1").arg(v), v);
    showScale();
    auto *fitBtn = fit_ = new QPushButton(QStringLiteral("Dopasuj skalę do arkusza"));
    auto *centerBtn = middle_ = new QPushButton(QStringLiteral("Wyśrodkuj rysunek"));
    auto *viewBtn = new QPushButton(QStringLiteral("Ustaw jak na ekranie"));
    viewBtn->setToolTip(QStringLiteral("Środek arkusza tam, gdzie środek widoku w głównym oknie"));
    labels_ = new QCheckBox(QStringLiteral("Numery punktów"));
    frame_ = new QCheckBox(QStringLiteral("Ramka"));
    foot_ = new QComboBox;
    space_ = new QDoubleSpinBox;
    fillFoot(foot_, space_);
    showFoot(foot_, space_, o);
    table_ = new QCheckBox(QStringLiteral("Wykaz współrzędnych na osobnej stronie"));
    labels_->setChecked(o.labels);
    frame_->setChecked(o.frame);
    table_->setChecked(o.table);
    north_ = new QCheckBox(QStringLiteral("Strzałka północy"));
    north_->setToolTip(QStringLiteral("W prawym górnym rogu rysunku"));
    north_->setChecked(o.north);
    listMm_ = new QDoubleSpinBox;
    listMm_->setRange(1, 8);
    listMm_->setDecimals(1);
    listMm_->setSingleStep(0.5);
    listMm_->setSuffix(QStringLiteral(" mm"));
    listMm_->setValue(o.listMm);
    listMm_->setToolTip(QStringLiteral("Wysokość tekstu w wykazie współrzędnych"));
    listMm_->setEnabled(o.table);
    numbers_ = new QCheckBox(QStringLiteral("Numeruj strony od"));
    numbers_->setToolTip(QStringLiteral("Numer na środku nad ramką"));
    numbers_->setChecked(o.numbers);
    first_ = new QSpinBox;
    first_->setRange(1, 9999);
    first_->setValue(o.first);
    first_->setToolTip(QStringLiteral("Numer pierwszej strony, np. 3, gdy szkice są dalszą częścią operatu"));
    first_->setEnabled(o.numbers);
    table_->setEnabled(pts.rowCount() > 0);
    info_ = new QLabel;
    info_->setWordWrap(true);
    info_->setStyleSheet(QStringLiteral("color: #c4182e"));

    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::DontWrapRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    if (o.maps() > 1)
        form->addRow(QStringLiteral("Drukuj"), range_);
    form->addRow(QStringLiteral("Papier"), paper_);
    form->addRow(QStringLiteral("Układ strony"), orient_);
    form->addRow(QStringLiteral("Skala"), scale_);
    form->addRow(fitBtn);
    form->addRow(centerBtn);
    form->addRow(viewBtn);
    form->addRow(labels_);
    form->addRow(frame_);
    form->addRow(north_);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(foot_, 1);
    bottom->addWidget(space_);
    form->addRow(bottom);
    form->addRow(table_);
    form->addRow(QStringLiteral("Tekst wykazu"), listMm_);
    auto *pages = new QHBoxLayout;
    pages->addWidget(numbers_);
    pages->addWidget(first_, 1);
    form->addRow(pages);
    form->addRow(QStringLiteral("Tytuł"), title_);
    auto *printBtn = new QPushButton(QStringLiteral("Drukuj…"));
    auto *pdfBtn = new QPushButton(QStringLiteral("Zapisz PDF…"));
    auto *closeBtn = new QPushButton(QStringLiteral("Zamknij"));
    auto *left = new QVBoxLayout;
    left->addLayout(form);
    left->addWidget(info_);
    auto *layers = new QListWidget;
    left->addWidget(foldHead(QStringLiteral("Drukowane warstwy"), QStringLiteral("printLayers"), layers));
    layers->setMinimumHeight(90);
    for (const Session::LayerInfo &l : s.layerList()) {
        auto *i = new QListWidgetItem(l.name, layers);
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        i->setCheckState(s.layerVisible(l.name) ? Qt::Checked : Qt::Unchecked);
    }
    connect(layers, &QListWidget::itemChanged, this, [this](QListWidgetItem *i) {
        s_.setLayerVisible(i->text(), i->checkState() == Qt::Checked);
        update();
    });
    left->addWidget(layers, 1);
    left->addSpacerItem(new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding)); // takes the place of a folded list
    left->addWidget(printBtn);
    left->addWidget(pdfBtn);
    left->addWidget(closeBtn);
    auto *panel = new QWidget;
    panel->setFixedWidth(310);
    panel->setLayout(left);
    // Enter in the scale or title field must not press a button
    for (QPushButton *b : panel->findChildren<QPushButton *>())
        b->setAutoDefault(false);

    preview_ = new SheetPreview(s, pts, o);
    preview_->setToolTip(QStringLiteral("Rysunek w podglądzie można przesuwać."));
    prev_ = new QPushButton(QStringLiteral("‹ Poprzednia"));
    next_ = new QPushButton(QStringLiteral("Następna ›"));
    prev_->setAutoDefault(false);
    next_->setAutoDefault(false);
    pageInfo_ = new QLabel;
    auto *nav = new QHBoxLayout;
    nav->addStretch();
    nav->addWidget(prev_);
    nav->addWidget(pageInfo_);
    nav->addWidget(next_);
    nav->addStretch();
    auto *right = new QVBoxLayout;
    right->addWidget(preview_, 1);
    right->addLayout(nav);
    auto *root = new QHBoxLayout(this);
    root->addWidget(panel);
    root->addLayout(right, 1);

    const auto changed = [this] {
        readControls();
        update();
    };
    connect(title_, &QLineEdit::textChanged, this, changed);
    for (QComboBox *w : {paper_, orient_})
        connect(w, &QComboBox::currentIndexChanged, this, changed);
    for (QCheckBox *w : {labels_, frame_, table_, numbers_, north_})
        connect(w, &QCheckBox::toggled, this, changed);
    connect(first_, &QSpinBox::valueChanged, this, changed);
    connect(listMm_, &QDoubleSpinBox::valueChanged, this, changed);
    connect(foot_, &QComboBox::currentIndexChanged, this, changed);
    connect(space_, &QDoubleSpinBox::valueChanged, this, changed);
    connect(scale_, &QComboBox::activated, this, &PrintDialog::applyScale);
    connect(scale_->lineEdit(), &QLineEdit::editingFinished, this, &PrintDialog::applyScale);
    connect(fitBtn, &QPushButton::clicked, this, [this] {
        s_.setSketch(fitScale(s_.visibleBox().size(), labelSafeArea(sheetFor(o_))), s_.labelMm());
        o_.center.reset();
        showScale();
        update();
    });
    connect(centerBtn, &QPushButton::clicked, this, [this] {
        o_.center.reset();
        update();
    });
    connect(viewBtn, &QPushButton::clicked, this, [this, viewCenter] {
        if (o_.sheets.isEmpty())
            o_.center = viewCenter;
        else if (preview_->page() < o_.maps())
            o_.sheets[preview_->page()].center = viewCenter;
        update();
    });
    connect(preview_, &SheetPreview::moved, this, &PrintDialog::update);
    connect(prev_, &QPushButton::clicked, this, [this] {
        preview_->setPage(preview_->page() - 1);
        update();
    });
    connect(next_, &QPushButton::clicked, this, [this] {
        preview_->setPage(preview_->page() + 1);
        update();
    });
    connect(printBtn, &QPushButton::clicked, this, &PrintDialog::print);
    connect(pdfBtn, &QPushButton::clicked, this, &PrintDialog::savePdf);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    update();
}

void PrintDialog::readControls()
{
    const PrintSettings before = o_;
    o_.title = title_->text().trimmed();
    o_.paper = QPageSize::PageSizeId(paper_->currentData().toInt());
    const bool landscape = orient_->currentIndex() == 1;
    if (o_.sheets.isEmpty())
        o_.landscape = landscape;
    else if (preview_->page() < o_.maps())
        o_.sheets[preview_->page()].landscape = landscape;
    o_.labels = labels_->isChecked();
    o_.frame = frame_->isChecked();
    readFoot(foot_, space_, o_);
    showFoot(foot_, space_, o_);
    if (o_.paper != before.paper || o_.footer != before.footer || o_.space != before.space)
        keepTogether(before, s_.sketchScale(), o_, s_.sketchScale());
    o_.table = table_->isChecked();
    o_.numbers = numbers_->isChecked();
    o_.north = north_->isChecked();
    o_.listMm = listMm_->value();
    listMm_->setEnabled(o_.table);
    o_.first = first_->value();
    first_->setEnabled(o_.numbers);
}

PrintSettings PrintDialog::chosen() const
{
    PrintSettings o = o_;
    if (o.maps() > 1 && range_->currentIndex() == 1) {
        const int only = std::min(preview_->page(), o_.maps() - 1);
        o.sheets = {o_.sheets[only]};
        o.first += only; // printed alone it keeps its number
        o.table = false;
    }
    return o;
}

void PrintDialog::showScale()
{
    const QSignalBlocker b(scale_);
    scale_->setCurrentIndex(scale_->findData(s_.sketchScale()));
    scale_->setEditText(QStringLiteral("1:%1").arg(s_.sketchScale()));
}

// Accepts "1:750" as well as "750". The sketch scale is shared with the main window.
void PrintDialog::applyScale()
{
    bool ok = false;
    const int v = scale_->currentText().section(u':', -1).simplified().remove(u' ').toInt(&ok);
    if (ok && v >= 10 && v <= 1'000'000 && v != s_.sketchScale())
        s_.setSketch(v, s_.labelMm());
    showScale(); // restores the previous scale after invalid input
    update();
}

void PrintDialog::update()
{
    preview_->refresh();
    const int pages = pageCount(pts_, o_), page = preview_->page();
    pageInfo_->setText(QStringLiteral("Strona %1 z %2").arg(page + 1).arg(pages));
    for (QWidget *w : {static_cast<QWidget *>(prev_), static_cast<QWidget *>(next_), static_cast<QWidget *>(pageInfo_)})
        w->setVisible(pages > 1);
    prev_->setEnabled(page > 0);
    next_->setEnabled(page + 1 < pages);
    title_->setEnabled(o_.footer || o_.table);
    const bool map = page < o_.maps(), placed = !o_.sheets.isEmpty();
    if (map) {
        const QSignalBlocker b(orient_);
        orient_->setCurrentIndex(o_.at(page).landscape);
    }
    orient_->setEnabled(map);
    fit_->setEnabled(!placed);
    middle_->setEnabled(!placed);
    QStringList warn;
    if (!placed && !drawingFits(s_, o_))
        warn << QStringLiteral("Część rysunku wychodzi poza arkusz.");
    if (const int n = o_.labels ? crowdedCount(preview_->labels()) : 0)
        warn << QStringLiteral("Numery bez wolnego miejsca: %1. Mogą leżeć na liniach, przesuń je ręcznie na rysunku.").arg(n);
    info_->setText(warn.join(u'\n'));
}

void PrintDialog::print()
{
    applyScale();
    QPrinter p(QPrinter::HighResolution);
    applyPage(p, chosen().at(0));
    QPrintDialog dlg(&p, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    // The system dialog lets the user pick other paper; printing would then crop the sheet
    const QSizeF want = QPageSize(o_.paper).size(QPageSize::Millimeter), got = p.pageLayout().pageSize().size(QPageSize::Millimeter);
    if (std::abs(want.width() - got.width()) > 3 || std::abs(want.height() - got.height()) > 3) {
        QMessageBox::warning(this, QStringLiteral("Wydruk"),
                             QStringLiteral("W drukarce ustawiony jest inny papier (%1) niż w podglądzie (%2). Zmień papier w jednym z tych miejsc i wydrukuj ponownie.")
                                 .arg(p.pageLayout().pageSize().name(), paper_->currentText()));
        return;
    }
    if (!printSession(p, s_, pts_, chosen()).pages)
        QMessageBox::warning(this, QStringLiteral("Wydruk"), QStringLiteral("Nie udało się rozpocząć wydruku."));
}

void PrintDialog::savePdf()
{
    applyScale();
    const QFileInfo src(s_.path());
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Zapisz PDF"), src.absolutePath() + u'/' + src.completeBaseName() + QStringLiteral(".pdf"),
                                                      QStringLiteral("PDF (*.pdf)"));
    if (!path.isEmpty())
        savePdfAs(path);
}

void PrintDialog::savePdfAs(const QString &path)
{
    QPrinter p(QPrinter::HighResolution);
    p.setOutputFormat(QPrinter::PdfFormat);
    p.setOutputFileName(path);
    if (!printSession(p, s_, pts_, chosen()).pages) {
        QMessageBox::warning(this, QStringLiteral("PDF"), QStringLiteral("Nie udało się zapisać pliku PDF. Jeśli jest otwarty w innym programie, zamknij go i spróbuj ponownie."));
        return;
    }
    QMessageBox m(QMessageBox::Information, QStringLiteral("PDF"), QStringLiteral("Zapisano ") + QFileInfo(path).fileName(), QMessageBox::NoButton, this);
    auto *open = m.addButton(QStringLiteral("Otwórz PDF"), QMessageBox::ActionRole);
    auto *ok = m.addButton(QStringLiteral("OK"), QMessageBox::AcceptRole);
    m.setDefaultButton(ok);
    m.setEscapeButton(ok);
    m.exec();
    if (m.clickedButton() == open && !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        QMessageBox::warning(this, QStringLiteral("PDF"), QStringLiteral("Nie znaleziono programu do otwierania plików PDF."));
}
