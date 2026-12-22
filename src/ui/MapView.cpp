#include "MapView.h"
#include <QApplication>
#include <QContextMenuEvent>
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
    connect(s, &Session::loaded, this, &MapView::fit);
    connect(s, &Session::changed, this, &MapView::redraw);
    connect(s, &Session::viewChanged, this, &MapView::redraw);
}

void MapView::setMode(Mode m)
{
    mode_ = m;
    snap_.reset();
    setCursor(m == Points ? Qt::CrossCursor : Qt::ArrowCursor);
    update();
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

int MapView::findPath(QPointF at) const
{
    const double tol = 7 / v_.scale;
    const QPointF w = s_->toFile(v_.toWorld(at));
    double best = tol;
    int r = -1;
    const Drawing &d = s_->drawing();
    for (int i = 0; i < d.prims.size(); ++i) {
        const Prim &p = d.prims[i];
        if (!p.polyline || !d.isShown(p))
            continue;
        if (w.x() < p.box.left() - tol || w.x() > p.box.right() + tol || w.y() < p.box.top() - tol || w.y() > p.box.bottom() + tol)
            continue;
        for (qsizetype k = 1; k < p.pts.size(); ++k) {
            const QPointF a = p.pts[k - 1], ab = p.pts[k] - a, aw = w - a;
            const double len = QPointF::dotProduct(ab, ab);
            const double t = len > 0 ? std::clamp(QPointF::dotProduct(aw, ab) / len, 0.0, 1.0) : 0;
            const QPointF q = aw - ab * t;
            if (const double dist = std::hypot(q.x(), q.y()); dist < best) {
                best = dist;
                r = i;
            }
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
    } else if (mode_ == Points) {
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
    if (mode_ == Points) {
        if (const auto v = findSnap(e->position()))
            emit vertexClicked(*v);
        else
            emit missed();
    } else if (const int i = findPath(e->position()); i >= 0) {
        s_->toggleSelected(i);
    } else {
        s_->clearSelection();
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
    setCursor(mode_ == Points ? Qt::CrossCursor : labelAt(at) >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void MapView::contextMenuEvent(QContextMenuEvent *e)
{
    const int i = labelAt(e->pos());
    if (i < 0 || !s_->state().points[i].moved)
        return;
    QMenu m(this);
    connect(m.addAction(QStringLiteral("Ułóż numer automatycznie")), &QAction::triggered, this, [this, i] { emit labelReset(i); });
    m.exec(e->globalPos());
}
