#include "MapView.h"
#include "DxfReader.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QMap>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QWheelEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

MapView::MapView(Session *s, QWidget *parent) : QWidget(parent), s_(s)
{
    setMouseTracking(true);
    setMinimumSize(300, 240);
    setFocusPolicy(Qt::ClickFocus);
    const auto forget = [this] { // the lines have changed
        resetMeasure();
        found_.reset();
        marked_.clear();
        linesOk_ = false;
        net_.reset();
        hoverText_ = {};
        if (text_.note >= s_->state().notes.size() || (text_.prim >= 0 && (text_.prim >= s_->drawing().prims.size() || s_->drawing().prims[text_.prim].src < 0 || s_->drawing().prims[text_.prim].gone)))
            text_ = {};
    };
    connect(s, &Session::loaded, this, [this] {
        text_ = {};
        sheet_ = -1;
        ghost_.reset();
    });
    connect(s, &Session::loaded, this, forget);
    connect(s, &Session::changed, this, forget);
    connect(s, &Session::viewChanged, this, [this] {
        if (!spots_.isEmpty() && !s_->layerVisible(netLayer_))
            resetMeasure();
    });
    const auto gone = [this] { // a hidden or deleted line is no longer selected
        if (hasInfo_ && s_->selected().isEmpty()) {
            hasInfo_ = false;
            emit selectionInfo({}, {});
        }
    };
    connect(s, &Session::changed, this, gone);
    connect(s, &Session::viewChanged, this, gone);
    connect(s, &Session::loaded, this, &MapView::stopOrdering);
    connect(s, &Session::changed, this, &MapView::stopShifting);
    connect(s, &Session::loaded, this, &MapView::fit);
    connect(s, &Session::changed, this, &MapView::redraw);
    connect(s, &Session::viewChanged, this, &MapView::redraw);
}

void MapView::setMode(Mode m)
{
    if (mode_ == Measure || m == Measure) {
        resetMeasure();
        dirty_ = true;
    }
    mode_ = m;
    stopOrdering();
    stopShifting();
    snap_.reset();
    target_.reset();
    ghost_.reset();
    text_ = hoverText_ = {};
    textDrag_ = None;
    sheet_ = -1;
    sheetDrag_ = false;
    numbered_.clear();
    hoverPoint_ = -1;
    setCursor(m != Select ? Qt::CrossCursor : Qt::ArrowCursor);
    update();
}

const QVector<WholeLine> &MapView::lines()
{
    if (!linesOk_) {
        lines_ = wholeLines(s_->drawing(), s_->state().added);
        linesOk_ = true;
    }
    return lines_;
}

void MapView::resetMeasure()
{
    spots_.clear();
    legs_.clear();
}

int MapView::lineAt(QPointF w, double tol)
{
    int r = -1;
    double best = tol;
    const QVector<WholeLine> &ls = lines();
    for (int i = 0; i < ls.size(); ++i) {
        const WholeLine &l = ls[i];
        if (!l.box.adjusted(-tol, -tol, tol, tol).contains(w) || !s_->layerVisible(l.layer))
            continue;
        // a drawn line wins over the edge of a hatch in the same place
        const double behind = !l.prims.isEmpty() && s_->drawing().prims[l.prims[0]].hatch ? 1 / v_.scale
                              : mode_ == Measure && l.closed && std::max(l.box.width(), l.box.height()) * v_.scale < 40 ? 6 / v_.scale // the sign of a pole or a manhole
                                                                                                                       : 0;
        for (qsizetype k = 1; k < l.pts.size(); ++k) {
            const QPointF a = l.pts[k - 1], ab = l.pts[k] - a, aw = w - a;
            const double len = QPointF::dotProduct(ab, ab);
            const QPointF q = aw - ab * (len > 0 ? std::clamp(QPointF::dotProduct(aw, ab) / len, 0.0, 1.0) : 0);
            if (const double dist = std::hypot(q.x(), q.y()) + behind; dist < best) {
                best = dist;
                r = i;
            }
        }
    }
    return r;
}

void MapView::selectAt(QPointF at)
{
    const int i = lineAt(s_->toFile(v_.toWorld(at)), 10 / v_.scale);
    if (i < 0) {
        s_->clearSelection();
        return;
    }
    s_->toggleSelected(lines()[i]);
    tellSelection();
}

QString MapView::selectLayers(const QStringList &names)
{
    // Lines inside blocks are symbols (hydrants, valves...) and hatches are fillings, not a
    // part of the network, unless the layer has nothing else.
    QVector<WholeLine> own, symbols;
    for (const WholeLine &l : lines()) {
        if (!names.contains(l.layer, Qt::CaseInsensitive))
            continue;
        const bool block = std::any_of(l.prims.cbegin(), l.prims.cend(), [&](int i) { return s_->drawing().prims[i].via >= 0 || s_->drawing().prims[i].hatch; });
        (block ? symbols : own).push_back(l);
    }
    if (own.isEmpty() && symbols.isEmpty())
        return names.size() == 1 ? QStringLiteral("Na warstwie „") + names[0] + QStringLiteral("” nie ma linii.") : QStringLiteral("Na tych warstwach nie ma linii.");
    const qsizetype skipped = own.isEmpty() ? 0 : symbols.size();
    for (const QString &n : names)
        s_->setLayerVisible(n, true);
    s_->setSelection(own.isEmpty() ? symbols : own);
    tellSelection(skipped ? QStringLiteral("Pominięte symbole i wypełnienia: %1").arg(skipped) : QString());
    return {};
}

QString MapView::selectionTotal() const
{
    double total = 0, outlines = 0;
    for (const WholeLine &l : s_->selected()) {
        total += l.length;
        outlines += l.closed ? l.length : 0;
    }
    QString r = QStringLiteral("Razem %1 m").arg(total, 0, 'f', 2);
    if (outlines > 0 && std::any_of(s_->selected().cbegin(), s_->selected().cend(), [](const WholeLine &l) { return !l.closed; }))
        r += QStringLiteral(" (w tym obwody %1 m)").arg(outlines, 0, 'f', 2);
    return r;
}

void MapView::tellSelection(const QString &note)
{
    const QVector<WholeLine> &sel = s_->selected();
    if (sel.isEmpty())
        return;
    hasInfo_ = true;
    if (sel.size() == 1)
        return emit selectionInfo(QStringLiteral("%1: %2 m, warstwa ").arg(sel[0].closed ? QStringLiteral("Obwód") : QStringLiteral("Długość linii")).arg(sel[0].length, 0, 'f', 2) + sel[0].layer, note);
    QMap<QString, double> byLayer;
    for (const WholeLine &l : sel)
        byLayer[l.layer] += l.length;
    QStringList parts;
    for (auto it = byLayer.cbegin(); it != byLayer.cend(); ++it)
        parts << (byLayer.size() == 1 ? QStringLiteral("warstwa ") + it.key() : it.key() + QStringLiteral(": %1 m").arg(it.value(), 0, 'f', 2));
    // The total goes first: a narrow window cuts the end of the text
    emit selectionInfo(selectionTotal() + QStringLiteral(", linie: %1, ").arg(sel.size()) + parts.join(QStringLiteral(", ")), note);
}

static QString spotName(qsizetype i)
{
    const QString letter(QChar(u'A' + int(i % 26)));
    return i < 26 ? letter : letter + QString::number(i / 26);
}

double MapView::measured() const
{
    double r = 0;
    for (const Leg &l : legs_)
        r += l.path.length;
    return r;
}

void MapView::tellMeasure()
{
    if (spots_.isEmpty())
        return emit measureInfo(QStringLiteral("Kliknij linię w punkcie A."));
    if (legs_.isEmpty())
        return emit measureInfo(QStringLiteral("Punkt A. Kliknij następny punkt na tej samej warstwie. Prawy przycisk cofa."));
    QString names;
    for (qsizetype i = 0; i < spots_.size(); ++i)
        names += (i ? QStringLiteral("–") : QString()) + spotName(i);
    if (spots_.size() > 8)
        names = QStringLiteral("A–…–") + spotName(spots_.size() - 1);
    const bool straight = std::any_of(legs_.cbegin(), legs_.cend(), [](const Leg &l) { return !l.linked; });
    emit measureInfo(QStringLiteral("%1: razem %2 m%3. Lewy przycisk dodaje punkt, prawy cofa ostatni.")
                         .arg(names)
                         .arg(measured(), 0, 'f', 2)
                         .arg(straight ? QStringLiteral(" (przerywane odcinki w linii prostej, bo linie się nie łączą)") : QString()));
}

void MapView::undoMeasure()
{
    if (spots_.isEmpty())
        return;
    spots_.removeLast();
    if (!legs_.isEmpty())
        legs_.removeLast();
    tellMeasure();
    redraw();
}

void MapView::measureAt(QPointF at)
{
    const QPointF w = s_->toFile(v_.toWorld(at));
    const double vertexTol = 14 / v_.scale, lineTol = 10 / v_.scale;
    if (!spots_.isEmpty()) {
        const LineNet::Spot last = spots_.last();
        if (const auto next = net_->nearest(w, vertexTol, lineTol)) {
            const double straight = std::hypot(next->p.x() - last.p.x(), next->p.y() - last.p.y());
            if (straight < 0.0005)
                return;
            const auto path = net_->path(last, *next);
            legs_.push_back(path ? Leg{*path, true} : Leg{{straight, {last.p, next->p}}, false});
            spots_.push_back(*next);
            tellMeasure();
            return redraw();
        }
        if (!legs_.isEmpty()) // a stray click does not throw the measurement away
            return emit measureInfo(QStringLiteral("Następny punkt musi leżeć na warstwie %1. Prawy przycisk cofa ostatni punkt.").arg(netLayer_));
    }
    resetMeasure();
    if (const int i = lineAt(w, vertexTol); i >= 0) {
        const QString layer = lines_[i].layer;
        if (!net_ || netLayer_.compare(layer, Qt::CaseInsensitive) != 0) {
            net_ = std::make_unique<LineNet>(s_->drawing(), s_->state().added, layer);
            netLayer_ = layer;
        }
        if (const auto a = net_->nearest(w, vertexTol, vertexTol))
            spots_.push_back(*a);
    }
    tellMeasure();
    redraw();
}

void MapView::drawMeasure(QPainter &p) const
{
    const QColor blue(0, 110, 255);
    const auto scr = [&](QPointF q) { return v_.toScreen(s_->toWorld(q)); };
    const auto trace = [&](const QVector<QPointF> &pts, const QPen &pen) {
        QPolygonF poly;
        for (const QPointF &q : pts)
            poly.push_back(scr(q));
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(poly);
    };
    const auto tag = [&](QPointF at, const QString &t, double h) {
        const double w = cadTextWidth(t, h);
        // stays inside the window
        at.setX(std::clamp(at.x(), w / 2 + 10, std::max(w / 2 + 10, width() - w / 2 - 10)));
        at.setY(std::clamp(at.y(), h, std::max(h, height() - h)));
        p.setPen(Qt::NoPen);
        p.setBrush(blue);
        p.drawRoundedRect(QRectF(at.x() - w / 2 - 6, at.y() - h / 2 - 5, w + 12, h + 10), 4, 4);
        p.setPen(Qt::white);
        drawCadText(p, at, t, h, 0, 1, 1);
    };
    p.setRenderHint(QPainter::Antialiasing);
    for (const Leg &l : legs_)
        trace(l.path.pts, QPen(blue, l.linked ? 4 : 1.5, l.linked ? Qt::SolidLine : Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
    if (mode_ != Measure)
        for (const WholeLine &l : s_->selected())
            trace(l.pts, QPen(blue, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const auto halfway = [&](const QVector<QPointF> &pts) {
        double total = 0;
        for (qsizetype i = 1; i < pts.size(); ++i)
            total += QLineF(pts[i - 1], pts[i]).length();
        double left = total / 2;
        for (qsizetype i = 1; i < pts.size(); ++i) {
            const QLineF e(pts[i - 1], pts[i]);
            if (e.length() >= left && e.length() > 0)
                return e.pointAt(left / e.length());
            left -= e.length();
        }
        return pts.last();
    };
    for (const Leg &l : legs_)
        tag(scr(halfway(l.path.pts)) - QPointF(0, 20), QStringLiteral("%1 m").arg(l.path.length, 0, 'f', 2), legs_.size() > 1 ? 8 : 10);
    for (qsizetype i = 0; i < spots_.size(); ++i) {
        const QPointF c = scr(spots_[i].p);
        p.setPen(QPen(Qt::white, 2));
        p.setBrush(blue);
        p.drawEllipse(c, 9, 9);
        p.setPen(Qt::white);
        drawCadText(p, c, spotName(i), i < 26 ? 8 : 6, 0, 1, 1);
    }
    if (legs_.size() > 1)
        tag(scr(spots_.last().p) + QPointF(0, 26), QStringLiteral("razem %1 m").arg(measured(), 0, 'f', 2), 10);
}

void MapView::setNumbered(const QVector<Numbered> &n)
{
    numbered_ = n;
    hoverPoint_ = -1;
    update();
}

void MapView::drawNumbered(QPainter &p) const
{
    const QColor blue(0, 110, 255);
    const auto scr = [&](QPointF q) { return v_.toScreen(s_->toWorld(q)); };
    p.setRenderHint(QPainter::Antialiasing);
    if (hoverPoint_ >= 0 && hoverPoint_ < s_->state().points.size()) {
        p.setPen(QPen(blue, 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(scr(s_->state().points[hoverPoint_].seen()), 9, 9);
    }
    const QRectF view = QRectF(rect()).adjusted(-30, -30, 30, 30);
    p.setPen(QPen(blue, 1.5, Qt::DashLine));
    for (qsizetype i = 1; i < numbered_.size(); ++i) {
        const QPointF a = scr(numbered_[i - 1].at), b = scr(numbered_[i].at);
        if (view.intersects(QRectF(a, b).normalized().adjusted(-1, -1, 1, 1)))
            p.drawLine(a, b);
    }
    // The last number is always shown, the others where there is room for them
    QVector<QRectF> taken;
    for (qsizetype i = numbered_.size() - 1; i >= 0; --i) {
        const QPointF c = scr(numbered_[i].at);
        if (!view.contains(c))
            continue;
        p.setPen(QPen(Qt::white, 1));
        p.setBrush(blue);
        p.drawEllipse(c, 4, 4);
        const double h = 9, w = cadTextWidth(numbered_[i].nr, h);
        const QRectF r(c.x() - w / 2 - 5, c.y() - h - 17, w + 10, h + 8);
        if (taken.size() > 300 || std::any_of(taken.cbegin(), taken.cend(), [&](const QRectF &t) { return t.intersects(r); }))
            continue;
        taken.push_back(r);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(r, 4, 4);
        p.setPen(Qt::white);
        drawCadText(p, r.center(), numbered_[i].nr, h, 0, 1, 1);
    }
}

void MapView::setStartPage(QWidget *w)
{
    startPage_ = w;
    auto *l = new QVBoxLayout(this);
    l->setSizeConstraint(QLayout::SetNoConstraint); // a long name must not widen the window
    l->addStretch(2);
    l->addWidget(w, 0, Qt::AlignHCenter);
    l->addStretch(1);
}

void MapView::redraw()
{
    dirty_ = true;
    update();
}

void MapView::fit()
{
    v_.size = size();
    const QRectF r = s_->visibleBox();
    if (r.isNull() && s_->drawing().prims.isEmpty())
        return;
    v_.center = r.center();
    const double w = std::max(r.width(), 0.5), h = std::max(r.height(), 0.5);
    v_.scale = std::min(width() / w, height() / h) * 0.92;
    snap_.reset();
    target_.reset();
    redraw();
}

void MapView::zoomAt(QPointF at, double f)
{
    if (!s_->hasDrawing())
        return;
    const QPointF w = v_.toWorld(at);
    v_.scale = std::clamp(v_.scale * f, 1e-5, 1e5);
    const QPointF n = v_.toWorld(at);
    v_.center += w - n;
    snap_.reset();
    target_.reset();
    redraw();
}

std::optional<Vertex> MapView::findSnap(QPointF at) const
{
    const double tol = 14 / v_.scale;
    const QPointF w = s_->toFile(v_.toWorld(at));
    double best = tol;
    std::optional<Vertex> r;
    const Drawing &d = s_->drawing();
    for (const Prim &p : d.prims) {
        if (p.verts.isEmpty() || !d.isShown(p))
            continue;
        if (w.x() < p.box.left() - tol || w.x() > p.box.right() + tol || w.y() < p.box.top() - tol || w.y() > p.box.bottom() + tol)
            continue;
        for (const Vertex &v : p.verts)
            if (const double q = std::hypot(v.x - w.x(), v.y - w.y()); q < best) {
                best = q;
                r = v;
            }
    }
    return r;
}

void MapView::setSnapping(bool corners, bool lines)
{
    corners_ = corners;
    onLines_ = lines;
    target_.reset();
    if (mode_ == Points && mouse_)
        target_ = pointTarget(*mouse_, false);
    update();
}

std::optional<MapView::Target> MapView::pointTarget(QPointF at, bool shift) const
{
    if (!s_->hasDrawing())
        return {};
    if (corners_)
        if (const auto v = findSnap(at))
            return Target{Target::Corner, *v, {}};
    const QPointF w = s_->toFile(v_.toWorld(at));
    if (onLines_ || (!corners_ && shift)) {
        Target t{Target::Line, {}, {}};
        double best = 1e300;
        const auto take = [&](const QRectF &box, double behind, const auto &line, const auto &shape) {
            const double dx = std::max({box.left() - w.x(), 0.0, w.x() - box.right()}), dy = std::max({box.top() - w.y(), 0.0, w.y() - box.bottom()});
            if (std::hypot(dx, dy) + behind >= best)
                return;
            if (const NearPlace n = nearestOn(line, w); n.dist + behind < best) {
                best = n.dist + behind;
                t.v = n.v;
                t.line = shape();
            }
        };
        const Drawing &d = s_->drawing();
        for (const Prim &p : d.prims) {
            if (p.type != Prim::Path || p.leader || p.pts.size() < 2 || !d.isShown(p))
                continue;
            // a drawn line wins over a filling and over the sign of a pole or a valve on it
            const double behind = (p.hatch ? 1 : p.via >= 0 && std::max(p.box.width(), p.box.height()) < 10 ? 6 : 0) / v_.scale;
            take(p.box, behind, p, [&] { return p.pts; });
        }
        for (const AddedLayer &l : s_->state().added)
            if (s_->layerVisible(l.name))
                for (const Segment &g : l.segs) {
                    QVector<QPointF> pts{g.a.p()};
                    if (g.bulge != 0)
                        flattenBulge(g.a.p(), g.b.p(), g.bulge, pts);
                    else
                        pts << g.b.p();
                    double x0 = pts[0].x(), x1 = x0, y0 = pts[0].y(), y1 = y0;
                    for (const QPointF &q : std::as_const(pts))
                        x0 = std::min(x0, q.x()), x1 = std::max(x1, q.x()), y0 = std::min(y0, q.y()), y1 = std::max(y1, q.y());
                    take(QRectF(QPointF(x0, y0), QPointF(x1, y1)), 0, g, [&] { return pts; });
                }
        if (best < 1e300)
            return t;
        return {};
    }
    if (corners_)
        return {};
    // placed by hand: whole centimetres
    return Target{Target::Free, {std::round(w.x() * 100) / 100, std::round(w.y() * 100) / 100, 0}, {}};
}

void MapView::drawTarget(QPainter &p) const
{
    const QColor blue(0, 110, 255);
    const auto scr = [&](QPointF q) { return v_.toScreen(s_->toWorld(q)); };
    const QPointF c = scr(target_->v.p());
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    if (target_->kind == Target::Line) {
        QPolygonF line;
        for (const QPointF &q : target_->line)
            line << scr(q);
        p.setPen(QPen(QColor(0, 110, 255, 90), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(line);
        p.setPen(QPen(blue, 2));
        p.setBrush(Qt::white);
        p.drawEllipse(c, 6, 6);
        p.setBrush(blue);
        p.drawEllipse(c, 1.5, 1.5);
    } else if (target_->kind == Target::Corner) {
        p.setPen(QPen(blue, 2));
        p.drawRect(QRectF(c.x() - 7, c.y() - 7, 14, 14));
    } else {
        p.setPen(QPen(blue, 2));
        p.drawLine(c - QPointF(9, 0), c + QPointF(9, 0));
        p.drawLine(c - QPointF(0, 9), c + QPointF(0, 9));
    }
}

void MapView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (!s_->hasDrawing()) {
        p.fillRect(rect(), Qt::white);
        p.setPen(QColor(90, 98, 110));
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() + 4);
        p.setFont(f);
        const bool list = startPage_ && startPage_->isVisible();
        p.drawText(list ? QRect(0, 0, width(), startPage_->y() - 24) : rect(), list ? Qt::AlignHCenter | Qt::AlignBottom : Qt::AlignCenter, QStringLiteral("Przeciągnij tu plik DXF\nalbo kliknij „Otwórz DXF”"));
        return;
    }
    if (dirty_) {
        const double r = devicePixelRatioF();
        cache_ = QPixmap(size() * r);
        cache_.setDevicePixelRatio(r);
        cache_.fill(Qt::white);
        QPainter q(&cache_);
        q.setRenderHint(QPainter::Antialiasing, s_->drawing().prims.size() < 50'000);
        RenderStyle st;
        const LabelSize z = labelSize(*s_, s_->sketchScale(), s_->labelMm());
        st.labels = &labels();
        st.labelHeight = z.height;
        st.hideLabel = drag_ ? grabbed_ : -1;
        st.point = std::max(1.3, z.marker * v_.scale);
        st.mm = v_.scale * s_->sketchScale() / 1000; // as on paper, but not so thick that it hides the place
        st.most = 8;
        if (drag_ && textDrag_ != None && text_.note >= 0)
            st.hideNote = &s_->state().notes.at(text_.note);
        renderDrawing(q, *s_, v_, st);
        drawMeasure(q);
        dirty_ = false;
    }
    p.drawPixmap(0, 0, cache_);
    if (grabbed_ >= 0 && drag_) {
        const PlacedLabel &l = labels_[grabbed_];
        const QPointF c = v_.toWorld(last_) + grabOffset_;
        const double h = labelSize(*s_, s_->sketchScale(), s_->labelMm()).height;
        p.setRenderHint(QPainter::Antialiasing);
        const QColor blue(0, 110, 255);
        p.setPen(QPen(blue, 1, Qt::DashLine));
        p.drawLine(v_.toScreen(s_->toWorld(s_->state().points[grabbed_].seen())), v_.toScreen(c));
        p.setPen(blue);
        drawCadText(p, v_.toScreen({c.x() - l.box.width() / 2, c.y() - l.box.height() / 2 + l.descent}), s_->state().points[grabbed_].nr, h * v_.scale, 0, 0, 0);
    }
    const QColor mark(255, 140, 0);
    const QVector<bool> visible = marked_.isEmpty() ? QVector<bool>() : s_->visiblePoints();
    p.setRenderHint(QPainter::Antialiasing);
    for (const int i : std::as_const(marked_)) {
        if (i >= visible.size() || !visible[i])
            continue;
        const QPointF c = v_.toScreen(s_->toWorld(s_->state().points[i].seen()));
        if (!rect().adjusted(-20, -20, 20, 20).contains(c.toPoint()))
            continue;
        const double r = std::max(2.0, labelSize(*s_, s_->sketchScale(), s_->labelMm()).marker * v_.scale) + 5;
        p.setPen(QPen(mark, 3));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, r, r);
        if (i < labels_.size() && labels_[i].ok && labels_[i].shown && !(drag_ && i == grabbed_) && labels_[i].box.height() * v_.scale > 5) {
            p.setPen(QPen(mark, 1.5));
            p.drawRoundedRect(QRectF(v_.toScreen(labels_[i].box.topLeft()), v_.toScreen(labels_[i].box.bottomRight())).normalized().adjusted(-3, -3, 3, 3), 3, 3);
        }
    }
    // Only on the screen: where the points with a shifted sign really are
    const QColor away(130, 138, 150);
    const auto trueMark = [&](QPointF a, QPointF b, const QColor &c) {
        p.setPen(QPen(c, 1, Qt::DashLine));
        p.drawLine(a, b);
        p.setPen(QPen(c, 1.2));
        p.drawLine(a - QPointF(4, 0), a + QPointF(4, 0));
        p.drawLine(a - QPointF(0, 4), a + QPointF(0, 4));
    };
    const QVector<SurveyPoint> &all = s_->state().points;
    if (std::any_of(all.cbegin(), all.cend(), [](const SurveyPoint &q) { return !q.shift.isNull(); })) {
        const QVector<bool> on = s_->visiblePoints();
        for (int i = 0; i < all.size(); ++i)
            if (on[i] && !all[i].shift.isNull() && i != shifting_)
                trueMark(v_.toScreen(s_->toWorld(all[i].v.p())), v_.toScreen(s_->toWorld(all[i].seen())), away);
    }
    if (shifting_ >= 0 && shifting_ < all.size() && mouse_) {
        const QColor blue(0, 110, 255);
        trueMark(v_.toScreen(s_->toWorld(all[shifting_].v.p())), *mouse_, blue);
        p.setPen(QPen(blue, 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(*mouse_, 6, 6);
    }
    if (found_) {
        QPolygonF f;
        for (const QPointF &q : found_->frame)
            f << v_.toScreen(q);
        p.setPen(QPen(mark, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(255, 140, 0, 40));
        p.drawPolygon(f);
    }
    if (mode_ == Texts)
        drawTexts(p);
    if (mode_ == Sheets)
        drawSheets(p);
    if (mode_ == Numbers)
        drawNumbered(p);
    if (mode_ == Points && target_)
        drawTarget(p);
    if (snap_) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0, 110, 255), 2));
        const QPointF c = v_.toScreen(s_->toWorld(snap_->p()));
        p.drawRect(QRectF(c.x() - 7, c.y() - 7, 14, 14));
    }
}

void MapView::resizeEvent(QResizeEvent *)
{
    v_.size = size();
    dirty_ = true;
}

void MapView::mousePressEvent(QMouseEvent *e)
{
    if (mode_ == Measure && e->button() == Qt::RightButton)
        return undoMeasure();
    if (mode_ == Numbers && e->button() == Qt::RightButton)
        return emit numberBack();
    if (shifting_ >= 0 && e->button() == Qt::RightButton)
        return stopShifting();
    if (ordering_ && e->button() == Qt::RightButton)
        return orderBack();
    pressed_ = s_->hasDrawing() && (e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton);
    drag_ = false;
    press_ = last_ = e->position();
    grabbed_ = pressed_ && mode_ == Select && shifting_ < 0 && e->button() == Qt::LeftButton ? labelAt(press_) : -1;
    if (grabbed_ >= 0)
        grabOffset_ = labels_[grabbed_].box.center() - v_.toWorld(press_);
    if (!pressed_ || e->button() != Qt::LeftButton)
        return;
    if (mode_ == Texts) {
        const QPointF h = text_.valid() ? textHandle() - press_ : QPointF(1e9, 0);
        if (std::hypot(h.x(), h.y()) < 10) {
            textDrag_ = Turn;
        } else if (const auto tip = leaderTip(); tip && std::hypot(tip->x() - press_.x(), tip->y() - press_.y()) < 10) {
            textDrag_ = Tip;
        } else {
            text_ = textAt(press_);
            textDrag_ = text_.valid() ? Move : None;
        }
        update();
    } else if (mode_ == Sheets && print_ && !ordering_) {
        sheet_ = sheetAt(press_);
        sheetDrag_ = sheet_ >= 0;
        if (sheetDrag_)
            grabOffset_ = print_->sheets[sheet_].center - v_.toWorld(press_);
        update();
    }
}

void MapView::mouseMoveEvent(QMouseEvent *e)
{
    if (!s_->hasDrawing())
        return;
    const QPointF at = e->position();
    mouse_ = at;
    if (pressed_) {
        if (!drag_ && (at - press_).manhattanLength() > 5)
            drag_ = dirty_ = true;
        if (drag_ && grabbed_ >= 0) {
            last_ = at;
            setCursor(Qt::ClosedHandCursor);
            update();
        } else if (drag_ && textDrag_ != None) {
            last_ = at;
            setCursor(Qt::ClosedHandCursor);
            update();
        } else if (drag_ && sheetDrag_) {
            print_->sheets[sheet_].center = v_.toWorld(at) + grabOffset_;
            print_->sheets[sheet_].center = snapped(print_->sheets[sheet_], sheet_);
            setCursor(Qt::ClosedHandCursor);
            update();
        } else if (drag_) {
            ghost_.reset();
            const QPointF m = at - last_;
            v_.center -= QPointF(m.x() / v_.scale, -m.y() / v_.scale);
            last_ = at;
            snap_.reset();
            target_.reset();
    target_.reset();
            setCursor(Qt::ClosedHandCursor);
            redraw();
        }
    } else if (mode_ == Points) {
        target_ = pointTarget(at, e->modifiers() & Qt::ShiftModifier);
        update();
    } else if (mode_ == Measure) {
        snap_ = findSnap(at);
        update();
    } else if (mode_ == Numbers) {
        if (const int i = numberAt(at); i != std::exchange(hoverPoint_, i))
            update();
    } else if (mode_ == Texts) {
        hoverText_ = textAt(at);
        const QPointF h = text_.valid() ? textHandle() - at : QPointF(1e9, 0);
        const auto tip = leaderTip();
        setCursor(std::hypot(h.x(), h.y()) < 10 || (tip && std::hypot(tip->x() - at.x(), tip->y() - at.y()) < 10) ? Qt::PointingHandCursor : hoverText_.valid() ? Qt::OpenHandCursor : Qt::IBeamCursor);
        update();
    } else if (mode_ == Sheets && print_) {
        ghost_.reset();
        if (sheetAt(at) < 0 && !ordering_)
            ghost_ = snapped({v_.toWorld(at), print_->landscape}, -1);
        setCursor(ordering_ ? (sheetAt(at) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor) : ghost_ ? Qt::CrossCursor : Qt::OpenHandCursor);
        update();
    } else {
        idleCursor(at);
        if (shifting_ >= 0)
            update();
    }
    emit cursorAt(target_ ? s_->toWorld(target_->v.p()) : snap_ ? s_->toWorld(snap_->p()) : v_.toWorld(at), true);
}

void MapView::mouseReleaseEvent(QMouseEvent *e)
{
    const bool click = pressed_ && !drag_ && e->button() == Qt::LeftButton;
    const int moved = drag_ ? grabbed_ : -1, clicked = grabbed_;
    const bool dragged = drag_;
    pressed_ = drag_ = false;
    grabbed_ = -1;
    idleCursor(e->position());
    if (textDrag_ != None && e->button() == Qt::LeftButton) {
        const auto what = std::exchange(textDrag_, None);
        dirty_ = true;
        if (dragged && what == Move)
            emit textMoved(text_, s_->toFile(v_.toWorld(e->position())) - s_->toFile(v_.toWorld(press_)));
        else if (dragged && what == Tip)
            emit textTip(text_, s_->toFile(v_.toWorld(e->position())));
        else if (dragged)
            emit textTurned(text_, turned(e->position()));
        return update();
    }
    if (sheetDrag_ && e->button() == Qt::LeftButton) {
        sheetDrag_ = false;
        emit sheetsChanged();
        return update();
    }
    if (moved >= 0) {
        const QPointF p = s_->toWorld(s_->state().points[moved].seen());
        emit labelDropped(moved, s_->toFile(v_.toWorld(e->position()) + grabOffset_ - p));
        return redraw();
    }
    if (clicked >= 0) {
        emit pointPicked(clicked);
        return;
    }
    if (!click)
        return;
    if (shifting_ >= 0) {
        const int i = shifting_;
        const QPointF by = s_->toFile(v_.toWorld(e->position())) - s_->state().points[i].v.p();
        stopShifting();
        emit signShifted(i, by);
        return;
    }
    if (mode_ == Texts) {
        emit textWanted(s_->toFile(v_.toWorld(e->position())));
    } else if (ordering_) {
        orderSheet(sheetAt(e->position()));
    } else if (mode_ == Sheets && print_) {
        const PrintSettings::Spot s{snapped({v_.toWorld(e->position()), print_->landscape}, -1), print_->landscape};
        print_->sheets.push_back(s);
        sheet_ = int(print_->sheets.size()) - 1;
        ghost_.reset();
        emit sheetsChanged();
        update();
    } else if (mode_ == Measure) {
        measureAt(e->position());
    } else if (mode_ == Numbers) {
        const QPointF at = s_->toFile(v_.toWorld(e->position()));
        if (const int i = numberAt(e->position()); i >= 0)
            emit numberPoint(i);
        else if (const int l = lineAt(at, 10 / v_.scale); l >= 0)
            emit numberLine(WholeLine(lines()[l]), at);
    } else if (mode_ == Points) {
        if (const auto t = pointTarget(e->position(), e->modifiers() & Qt::ShiftModifier))
            emit vertexClicked(t->v);
        else
            emit missed();
    } else if (const int i = pointAt(e->position()); i >= 0) {
        emit pointPicked(i);
    } else {
        emit pointPicked(-1);
        selectAt(e->position());
    }
}

void MapView::leaveEvent(QEvent *)
{
    mouse_.reset();
    ghost_.reset();
    hoverText_ = {};
    hoverPoint_ = -1;
    snap_.reset();
    target_.reset();
    update();
    emit cursorAt({}, false);
}

void MapView::wheelEvent(QWheelEvent *e)
{
    zoomAt(e->position(), std::pow(1.0015, e->angleDelta().y()));
}

bool MapView::event(QEvent *e)
{
    // Esc first ends the ordering, only then the tool
    if (e->type() == QEvent::ShortcutOverride && (ordering_ || shifting_ >= 0) && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
        e->accept();
        return true;
    }
    if (e->type() == QEvent::NativeGesture) {
        auto *g = static_cast<QNativeGestureEvent *>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            zoomAt(g->position(), 1 + g->value());
            return true;
        }
    }
    return QWidget::event(e);
}

const QVector<PlacedLabel> &MapView::labels()
{
    if (labelsVersion_ != s_->layoutVersion()) {
        labels_ = layoutLabels(*s_, s_->sketchScale(), s_->labelMm());
        labelsVersion_ = s_->layoutVersion();
    }
    return labels_;
}

int MapView::labelAt(QPointF at) const
{
    if (labelsVersion_ != s_->layoutVersion() || labelSize(*s_, s_->sketchScale(), s_->labelMm()).height * v_.scale <= 2.5)
        return -1;
    const QPointF w = v_.toWorld(at);
    const double m = 3 / v_.scale;
    for (int i = 0; i < labels_.size(); ++i)
        if (labels_[i].ok && labels_[i].shown && labels_[i].box.adjusted(-m, -m, m, m).contains(w))
            return i;
    return -1;
}

void MapView::idleCursor(QPointF at)
{
    setCursor(mode_ != Select ? Qt::CrossCursor : labelAt(at) >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void MapView::contextMenuEvent(QContextMenuEvent *e)
{
    if (mode_ == Measure || mode_ == Numbers || ordering_ || shifting_ >= 0) // there the right button takes back a point
        return;
    QMenu m(this);
    const auto add = [&](const QString &t, auto fn) { connect(m.addAction(t), &QAction::triggered, this, fn); };
    if (mode_ == Texts) {
        const TextRef t = textAt(e->pos());
        if (!t.valid())
            return emit textMenu(s_->toFile(v_.toWorld(e->pos())), e->globalPos());
        chooseText(t);
        add(QStringLiteral("Zmień tekst…"), [this, t] { emit textEdit(t); });
        add(QStringLiteral("Kopiuj"), [this, t] { emit textCopied(t); });
        if (t.note >= 0) {
            const bool on = s_->state().notes[t.note].leader;
            add(on ? QStringLiteral("Usuń odnośnik") : QStringLiteral("Dodaj odnośnik"), [this, t, on] { emit textLeader(t, !on); });
        }
        add(QStringLiteral("Obróć o 90°"), [this, t] { emit textTurned(t, 90); });
        add(QStringLiteral("Większy (+)"), [this, t] { emit textSized(t, 1.1); });
        add(QStringLiteral("Mniejszy (−)"), [this, t] { emit textSized(t, 1 / 1.1); });
        m.addSeparator();
        add(QStringLiteral("Usuń tekst"), [this, t] { emit textRemoved(t); });
    } else if (mode_ == Sheets && print_) {
        if (const int i = sheetAt(e->pos()); i >= 0) {
            sheet_ = i;
            update();
            if (i > 0)
                add(QStringLiteral("Przesuń wcześniej (nr %1)").arg(sheetNumber(i - 1)), [this] { shiftSheet(-1); });
            if (i + 1 < print_->sheets.size())
                add(QStringLiteral("Przesuń później (nr %1)").arg(sheetNumber(i + 1)), [this] { shiftSheet(1); });
            if (print_->sheets.size() > 1) {
                add(QStringLiteral("Ustaw kolejność klikaniem"), [this] { startOrdering(); });
                m.addSeparator();
            }
            add(QStringLiteral("Obróć arkusz"), [this] { turnSheet(); });
            add(QStringLiteral("Usuń arkusz"), [this] { removeSheet(); });
        }
    } else {
        const int label = labelAt(e->pos()), i = label >= 0 ? label : pointAt(e->pos());
        if (i < 0)
            return;
        const SurveyPoint &p = s_->state().points[i];
        if (p.moved)
            add(QStringLiteral("Ułóż numer automatycznie"), [this, i] { emit labelReset(i); });
        add(QStringLiteral("Przesuń znak na szkicu…"), [this, i] { startShifting(i); });
        if (!p.shift.isNull())
            add(QStringLiteral("Znak na prawdziwym miejscu"), [this, i] { emit signShifted(i, {}); });
        const bool off = p.noLeader;
        add(off ? QStringLiteral("Przywróć odnośnik") : QStringLiteral("Usuń odnośnik"), [this, i, off] { emit leaderWanted(i, off); });
    }
    if (!m.isEmpty())
        m.exec(e->globalPos());
}

// A little further than elsewhere: a click next to a point must not number a whole line
int MapView::numberAt(QPointF at) const
{
    const int i = pointAt(at, 12);
    return i >= 0 ? i : labelAt(at);
}

int MapView::pointAt(QPointF at, double reach) const
{
    const double tol = std::max(2.0, labelSize(*s_, s_->sketchScale(), s_->labelMm()).marker * v_.scale) + reach;
    const QVector<bool> visible = s_->visiblePoints();
    double best = tol;
    int r = -1;
    for (int i = 0; i < visible.size(); ++i) {
        const QPointF d = v_.toScreen(s_->toWorld(s_->state().points[i].seen())) - at;
        if (const double q = std::hypot(d.x(), d.y()); visible[i] && q < best) {
            best = q;
            r = i;
        }
    }
    return r;
}

void MapView::setMarked(const QVector<int> &points, bool bringIntoView)
{
    marked_ = points;
    if (bringIntoView && points.size() == 1 && points[0] < s_->state().points.size()) {
        const QPointF w = s_->toWorld(s_->state().points[points[0]].seen());
        if (!rect().adjusted(20, 20, -20, -20).contains(v_.toScreen(w).toPoint())) {
            v_.center = w;
            redraw();
        }
    }
    update();
}

QVector<MapView::Found> MapView::find(const QString &words, int *hidden) const
{
    const QString want = words.simplified();
    if (hidden)
        *hidden = 0;
    if (want.isEmpty())
        return {};
    // 0 the same text, 1 begins with the words, 2 contains them
    const auto rank = [&](const QString &text) {
        const QString t = text.simplified();
        return t.compare(want, Qt::CaseInsensitive) == 0 ? 0 : t.startsWith(want, Qt::CaseInsensitive) ? 1 : t.contains(want, Qt::CaseInsensitive) ? 2 : -1;
    };
    QVector<Found> r[3];
    const auto put = [&](int k, bool visible, const Found &f) {
        if (visible)
            r[k].push_back(f);
        else if (hidden)
            ++*hidden;
    };
    const auto &points = s_->state().points;
    const QVector<bool> shown = s_->visiblePoints();
    const LabelSize z = labelSize(*s_, s_->sketchScale(), s_->labelMm());
    for (int i = 0; i < points.size(); ++i)
        if (const int k = rank(points[i].nr); k >= 0) {
            QRectF b(s_->toWorld(points[i].seen()) - QPointF(z.marker, z.marker), QSizeF(z.marker, z.marker) * 2);
            if (i < labels_.size() && labels_[i].ok)
                b = b.united(labels_[i].box);
            put(k, shown[i], {QPolygonF(b.adjusted(-z.height * 0.3, -z.height * 0.3, z.height * 0.3, z.height * 0.3)), z.height});
        }
    const Drawing &d = s_->drawing();
    for (const Prim &p : d.prims) {
        if (p.type != Prim::Text || d.isRemoved(p))
            continue;
        const int k = rank(p.text);
        if (k < 0)
            continue;
        put(k, d.isShown(p), {textFrame(textShape(*s_, p), p.height * 0.4), p.height});
    }
    for (const Note &n : s_->state().notes)
        if (const int k = rank(n.text); k >= 0) {
            const TextShape t = textShape(*s_, n);
            put(k, s_->layerVisible(n.layer), {textFrame(t, t.height * 0.4), t.height});
        }
    return r[0] + r[1] + r[2];
}

void MapView::showFound(const std::optional<Found> &f)
{
    found_ = f;
    if (f) {
        v_.center = f->frame.boundingRect().center();
        if (f->height > 0 && (f->height * v_.scale < 14 || f->height * v_.scale > 60)) // readable size
            v_.scale = std::clamp(20 / f->height, 1e-5, 1e5);
        redraw();
    }
    update();
}

void MapView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (const TextRef t = mode_ == Texts && e->button() == Qt::LeftButton ? textAt(e->position()) : TextRef{}; t.valid()) {
        chooseText(t);
        emit textEdit(t);
        return;
    }
    QWidget::mouseDoubleClickEvent(e);
}

void MapView::keyReleaseEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Shift && mode_ == Points && mouse_ && !pressed_) {
        target_ = pointTarget(*mouse_, false);
        update();
    }
    QWidget::keyReleaseEvent(e);
}

void MapView::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Shift && mode_ == Points && mouse_ && !pressed_) { // without moving the mouse
        target_ = pointTarget(*mouse_, true);
        update();
    }
    const bool del = e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace;
    if (mode_ == Texts && text_.valid() && e->matches(QKeySequence::Copy))
        emit textCopied(text_);
    else if (mode_ == Texts && e->matches(QKeySequence::Paste))
        emit textPasted(s_->toFile(v_.toWorld(mouse_.value_or(QPointF(width() / 2.0, height() / 2.0)))));
    else if (mode_ == Texts && del && text_.valid())
        emit textRemoved(text_);
    else if (mode_ == Texts && text_.valid() && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter))
        emit textEdit(text_);
    else if (mode_ == Texts && text_.valid() && (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal))
        emit textSized(text_, 1.1);
    else if (mode_ == Texts && text_.valid() && e->key() == Qt::Key_Minus)
        emit textSized(text_, 1 / 1.1);
    else if (shifting_ >= 0 && e->key() == Qt::Key_Escape)
        stopShifting();
    else if (ordering_ && e->key() == Qt::Key_Escape)
        stopOrdering();
    else if (ordering_)
        QWidget::keyPressEvent(e);
    else if (mode_ == Sheets && del)
        removeSheet();
    else if (mode_ == Sheets && e->key() == Qt::Key_R)
        turnSheet();
    else
        QWidget::keyPressEvent(e);
}

// ---- Texts ----

TextShape MapView::shapeOf(TextRef t) const
{
    if (t.note >= 0)
        return textShape(*s_, s_->state().notes[t.note]);
    return t.prim >= 0 ? textShape(*s_, s_->drawing().prims[t.prim]) : TextShape{};
}

void MapView::chooseText(TextRef t)
{
    text_ = t;
    update();
}

MapView::TextRef MapView::textAt(QPointF at) const
{
    const QPointF w = v_.toWorld(at);
    const double m = 3 / v_.scale;
    const auto hit = [&](const TextShape &t) {
        if (t.height * v_.scale < 2.5) // not drawn
            return false;
        const double reach = t.height * (double(t.text.size()) * 1.7 + 4);
        return std::abs(w.x() - t.at.x()) < reach && std::abs(w.y() - t.at.y()) < reach && textFrame(t, m).containsPoint(w, Qt::OddEvenFill);
    };
    const QVector<Note> &notes = s_->state().notes;
    for (int i = int(notes.size()) - 1; i >= 0; --i)
        if (s_->layerVisible(notes[i].layer) && hit(textShape(*s_, notes[i])))
            return {i, -1};
    const Drawing &d = s_->drawing();
    for (int i = int(d.prims.size()) - 1; i >= 0; --i)
        if (d.prims[i].src >= 0 && d.isShown(d.prims[i]) && hit(textShape(*s_, d.prims[i])))
            return {-1, i};
    return {};
}

std::optional<QPointF> MapView::leaderTip() const
{
    if (text_.note < 0 || !s_->state().notes[text_.note].leader)
        return {};
    return v_.toScreen(s_->toWorld(s_->state().notes[text_.note].tip));
}

// The handle sits beside the end that is further from the point the text turns around
QPointF MapView::textHandle() const
{
    const TextShape t = shapeOf(text_);
    const QPolygonF f = textFrame(t, 0);
    const bool left = t.hAlign == 2;
    const QPointF end = v_.toScreen(left ? (f[0] + f[3]) / 2 : (f[1] + f[2]) / 2);
    const QPointF out(t.dir.x(), -t.dir.y());
    return end + out * (left ? -20 : 20);
}

double MapView::turned(QPointF to) const
{
    const TextShape t = shapeOf(text_);
    const QPointF c = v_.toScreen(t.at), a = textHandle() - c, b = to - c;
    if (std::hypot(b.x(), b.y()) < 3)
        return 0;
    const double now = std::atan2(t.dir.y(), t.dir.x()) * 180 / M_PI;
    double by = (std::atan2(-b.y(), b.x()) - std::atan2(-a.y(), a.x())) * 180 / M_PI;
    double want = std::round(now + by);
    if (const double right = std::round(want / 90) * 90; std::abs(want - right) <= 3) // sticks to level and upright
        want = right;
    by = std::remainder(want - now, 360);
    return by;
}

void MapView::drawTexts(QPainter &p) const
{
    const QColor blue(0, 110, 255);
    const auto outline = [&](const TextShape &t, const QPen &pen) {
        QPolygonF f;
        for (const QPointF &q : textFrame(t, 3 / v_.scale))
            f << v_.toScreen(q);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(f);
    };
    p.setRenderHint(QPainter::Antialiasing);
    if (hoverText_.valid() && !(hoverText_ == text_) && textDrag_ == None)
        outline(shapeOf(hoverText_), QPen(blue, 1, Qt::DotLine));
    if (!text_.valid())
        return;
    TextShape t = shapeOf(text_);
    if (drag_ && textDrag_ == Move) {
        t.at += v_.toWorld(last_) - v_.toWorld(press_);
    } else if (drag_ && textDrag_ == Turn) {
        const double a = std::atan2(t.dir.y(), t.dir.x()) + turned(last_) * M_PI / 180;
        t.dir = {std::cos(a), std::sin(a)};
    }
    outline(t, QPen(blue, 1.5));
    const auto tip = leaderTip();
    if (tip && drag_ && textDrag_ != None) {
        QPolygonF line;
        for (const QPointF &q : leaderOf(t, textDrag_ == Tip ? v_.toWorld(last_) : v_.toWorld(*tip)))
            line << v_.toScreen(q);
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(line);
    }
    if (drag_ && textDrag_ != None) {
        p.setPen(blue);
        drawCadText(p, v_.toScreen(t.at), t.text, t.height * v_.scale, -std::atan2(t.dir.y(), t.dir.x()) * 180 / M_PI, t.hAlign, t.vAlign);
        return;
    }
    const QPointF h = textHandle(), out(t.dir.x(), -t.dir.y());
    p.setPen(QPen(blue, 1.5));
    p.drawLine(h, h - out * (t.hAlign == 2 ? -17 : 17));
    p.setBrush(Qt::white);
    p.drawEllipse(h, 5, 5);
    if (tip)
        p.drawEllipse(*tip, 5, 5);
}

// ---- Sheets ----

int MapView::sheetAt(QPointF at) const
{
    const QPointF w = v_.toWorld(at);
    int r = -1;
    double best = 1e300;
    for (int i = 0; print_ && i < print_->sheets.size(); ++i) {
        const QPointF d = print_->sheets[i].center - w;
        if (sheetArea(*print_, print_->sheets[i], s_->sketchScale()).contains(w) && std::hypot(d.x(), d.y()) < best) {
            best = std::hypot(d.x(), d.y());
            r = i;
        }
    }
    return r;
}

QPointF MapView::snapped(PrintSettings::Spot s, int skip) const
{
    const QRectF a = sheetArea(*print_, s, s_->sketchScale());
    double dx = 12 / v_.scale, dy = dx, mx = 0, my = 0;
    const auto closer = [](double d, double &best, double &move) {
        if (std::abs(d) < best) {
            best = std::abs(d);
            move = d;
        }
    };
    for (int i = 0; i < print_->sheets.size(); ++i) {
        if (i == skip)
            continue;
        const QRectF b = sheetArea(*print_, print_->sheets[i], s_->sketchScale());
        for (const double d : {b.right() - a.left(), b.left() - a.right(), b.left() - a.left(), b.right() - a.right()})
            closer(d, dx, mx);
        for (const double d : {b.bottom() - a.top(), b.top() - a.bottom(), b.top() - a.top(), b.bottom() - a.bottom()})
            closer(d, dy, my);
    }
    return s.center + QPointF(mx, my);
}

void MapView::turnSheet()
{
    if (!print_)
        return;
    bool &l = sheet_ >= 0 ? print_->sheets[sheet_].landscape : print_->landscape;
    l = !l;
    if (sheet_ >= 0)
        print_->landscape = l; // the next one like this one
    emit sheetsChanged();
    update();
}

void MapView::removeSheet()
{
    if (!print_ || sheet_ < 0 || sheet_ >= print_->sheets.size())
        return;
    print_->sheets.removeAt(sheet_);
    sheet_ = -1;
    emit sheetsChanged();
    update();
}

void MapView::startShifting(int point)
{
    shifting_ = point;
    emit shiftingSign(point);
    setFocus();
    update();
}

void MapView::stopShifting()
{
    if (shifting_ < 0)
        return;
    shifting_ = -1;
    emit shiftingSign(-1);
    update();
}

int MapView::sheetNumber(int i) const { return i + (print_->numbers ? print_->first : 1); }

void MapView::shiftSheet(int by)
{
    const int to = sheet_ + by;
    if (!print_ || sheet_ < 0 || to < 0 || sheet_ >= print_->sheets.size() || to >= print_->sheets.size())
        return;
    print_->sheets.move(sheet_, to);
    sheet_ = to;
    emit sheetsChanged();
    update();
}

void MapView::startOrdering()
{
    if (mode_ != Sheets || !print_ || print_->sheets.size() < 2)
        return;
    ordering_ = true;
    order_.clear();
    sheet_ = -1;
    ghost_.reset();
    emit orderingChanged();
    setFocus();
    update();
}

void MapView::stopOrdering()
{
    if (!ordering_)
        return;
    ordering_ = false;
    order_.clear();
    emit orderingChanged();
    update();
}

void MapView::orderSheet(int i)
{
    const int n = ordered();
    if (i < n) // beside the sheets, or one that has its place already
        return;
    print_->sheets.move(i, n);
    order_ << i;
    emit sheetsChanged();
    if (n + 2 >= print_->sheets.size()) // the last one is where it should be
        stopOrdering();
    else
        emit orderingChanged();
    update();
}

void MapView::orderBack()
{
    if (order_.isEmpty())
        return;
    const int from = order_.takeLast();
    print_->sheets.move(ordered(), from);
    emit sheetsChanged();
    emit orderingChanged();
    update();
}

void MapView::drawSheets(QPainter &p) const
{
    if (!print_)
        return;
    const QColor blue(0, 110, 255), mark(255, 140, 0);
    p.setRenderHint(QPainter::Antialiasing);
    const auto frame = [&](const PrintSettings::Spot &s) {
        const QRectF a = sheetArea(*print_, s, s_->sketchScale());
        return QRectF(v_.toScreen(a.topLeft()), v_.toScreen(a.bottomRight())).normalized();
    };
    for (int i = 0; i < print_->sheets.size(); ++i) {
        const QRectF f = frame(print_->sheets[i]);
        const bool waits = ordering_ && i >= ordered();
        const QColor c = i == sheet_ ? mark : waits ? QColor(130, 138, 150) : blue;
        p.setPen(QPen(c, i == sheet_ ? 3 : 2));
        p.setBrush(QColor(c.red(), c.green(), c.blue(), 18));
        p.drawRect(f);
        const QString n = waits ? QStringLiteral("?") : QString::number(sheetNumber(i)); // as on paper
        const QRectF tag(f.topLeft(), QSizeF(cadTextWidth(n, 11) + 14, 22));
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRect(tag);
        p.setPen(Qt::white);
        drawCadText(p, tag.center(), n, 11, 0, 1, 1);
    }
    if (ghost_) {
        p.setPen(QPen(blue, 1.5, Qt::DashLine));
        p.setBrush(QColor(0, 110, 255, 10));
        p.drawRect(frame({*ghost_, print_->landscape}));
    }
}
