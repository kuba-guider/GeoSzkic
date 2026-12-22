#include "MapView.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QMap>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

MapView::MapView(Session *s, QWidget *parent) : QWidget(parent), s_(s)
{
    setMouseTracking(true);
    setMinimumSize(300, 240);
    setFocusPolicy(Qt::ClickFocus);
    const auto forget = [this] { // the lines have changed
        resetMeasure();
        linesOk_ = false;
        net_.reset();
    };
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
    snap_.reset();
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
        const double behind = !l.prims.isEmpty() && s_->drawing().prims[l.prims[0]].hatch ? 1 / v_.scale : 0;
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

QString MapView::selectLayer(const QString &name)
{
    // Lines inside blocks are symbols (hydrants, valves...) and hatches are fillings, not a
    // part of the network, unless the layer has nothing else.
    QVector<WholeLine> own, symbols;
    for (const WholeLine &l : lines()) {
        if (l.layer.compare(name, Qt::CaseInsensitive) != 0)
            continue;
        const bool block = std::any_of(l.prims.cbegin(), l.prims.cend(), [&](int i) { return s_->drawing().prims[i].via >= 0 || s_->drawing().prims[i].hatch; });
        (block ? symbols : own).push_back(l);
    }
    if (own.isEmpty() && symbols.isEmpty())
        return QStringLiteral("Na warstwie „") + name + QStringLiteral("” nie ma linii.");
    const qsizetype skipped = own.isEmpty() ? 0 : symbols.size();
    s_->setLayerVisible(name, true);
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

void MapView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (!s_->hasDrawing()) {
        p.fillRect(rect(), Qt::white);
        p.setPen(QColor(90, 98, 110));
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() + 4);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Przeciągnij tu plik DXF\nalbo kliknij „Otwórz DXF”"));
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
        const LabelSize z = labelSize(s_->sketchScale(), s_->labelMm());
        st.labels = &labels();
        st.labelHeight = z.height;
        st.hideLabel = drag_ ? grabbed_ : -1;
        st.point = std::max(2.0, z.marker * v_.scale);
        renderDrawing(q, *s_, v_, st);
        drawMeasure(q);
        dirty_ = false;
    }
    p.drawPixmap(0, 0, cache_);
    if (grabbed_ >= 0 && drag_) {
        const PlacedLabel &l = labels_[grabbed_];
        const QPointF c = v_.toWorld(last_) + grabOffset_;
        const double h = labelSize(s_->sketchScale(), s_->labelMm()).height;
        p.setRenderHint(QPainter::Antialiasing);
        const QColor blue(0, 110, 255);
        p.setPen(QPen(blue, 1, Qt::DashLine));
        p.drawLine(v_.toScreen(s_->toWorld(s_->state().points[grabbed_].v.p())), v_.toScreen(c));
        p.setPen(blue);
        drawCadText(p, v_.toScreen({c.x() - l.box.width() / 2, c.y() - l.box.height() / 2 + l.descent}), s_->state().points[grabbed_].nr, h * v_.scale, 0, 0, 0);
    }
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
    pressed_ = s_->hasDrawing() && (e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton);
    drag_ = false;
    press_ = last_ = e->position();
    grabbed_ = pressed_ && mode_ == Select && e->button() == Qt::LeftButton ? labelAt(press_) : -1;
    if (grabbed_ >= 0)
        grabOffset_ = labels_[grabbed_].box.center() - v_.toWorld(press_);
}

void MapView::mouseMoveEvent(QMouseEvent *e)
{
    if (!s_->hasDrawing())
        return;
    const QPointF at = e->position();
    if (pressed_) {
        if (!drag_ && (at - press_).manhattanLength() > 5)
            drag_ = dirty_ = true;
        if (drag_ && grabbed_ >= 0) {
            last_ = at;
            setCursor(Qt::ClosedHandCursor);
            update();
        } else if (drag_) {
            const QPointF m = at - last_;
            v_.center -= QPointF(m.x() / v_.scale, -m.y() / v_.scale);
            last_ = at;
            snap_.reset();
            setCursor(Qt::ClosedHandCursor);
            redraw();
        }
    } else if (mode_ != Select) {
        snap_ = findSnap(at);
        update();
    } else {
        idleCursor(at);
    }
    emit cursorAt(snap_ ? s_->toWorld(snap_->p()) : v_.toWorld(at), true);
}

void MapView::mouseReleaseEvent(QMouseEvent *e)
{
    const bool click = pressed_ && !drag_ && e->button() == Qt::LeftButton;
    const int moved = drag_ ? grabbed_ : -1, clicked = grabbed_;
    pressed_ = drag_ = false;
    grabbed_ = -1;
    idleCursor(e->position());
    if (moved >= 0) {
        const QPointF p = s_->toWorld(s_->state().points[moved].v.p());
        emit labelDropped(moved, s_->toFile(v_.toWorld(e->position()) + grabOffset_ - p));
        return redraw();
    }
    if (clicked >= 0) // just clicking a label selects nothing
        return;
    if (!click)
        return;
    if (mode_ == Measure) {
        measureAt(e->position());
    } else if (mode_ == Points) {
        if (const auto v = findSnap(e->position()))
            emit vertexClicked(*v);
        else
            emit missed();
    } else {
        selectAt(e->position());
    }
}

void MapView::leaveEvent(QEvent *)
{
    snap_.reset();
    update();
    emit cursorAt({}, false);
}

void MapView::wheelEvent(QWheelEvent *e)
{
    zoomAt(e->position(), std::pow(1.0015, e->angleDelta().y()));
}

bool MapView::event(QEvent *e)
{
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
    if (labelsVersion_ != s_->layoutVersion() || labelSize(s_->sketchScale(), s_->labelMm()).height * v_.scale <= 2.5)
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
    const int i = mode_ == Measure ? -1 : labelAt(e->pos()); // there the right button takes back a point
    if (i < 0 || !s_->state().points[i].moved)
        return;
    QMenu m(this);
    connect(m.addAction(QStringLiteral("Ułóż numer automatycznie")), &QAction::triggered, this, [this, i] { emit labelReset(i); });
    m.exec(e->globalPos());
}
