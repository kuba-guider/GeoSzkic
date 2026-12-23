#include "Render.h"
#include "DxfReader.h"
#include <QFontMetricsF>
#include <QPainterPath>
#include <cmath>

// Light colours (e.g. yellow) are darkened because the background is white
static QColor readable(QRgb c)
{
    const double lum = (0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c)) / 255;
    const QColor q(c | 0xff000000u);
    return lum > 0.65 ? q.darker(int(100 + (lum - 0.5) * 180)) : q;
}

namespace {
struct CadFont {
    QFont font = [] {
        QFont f(QStringLiteral("Arial"));
        f.setPixelSize(64);
        return f;
    }();
    QFontMetricsF fm{font};
    double cap = fm.capHeight() > 0 ? fm.capHeight() : 46;
};
const CadFont &cadFont()
{
    static const CadFont f;
    return f;
}
} // namespace

double cadTextWidth(const QString &line, double height) { return cadFont().fm.horizontalAdvance(line) * height / cadFont().cap; }

TextShape textShape(const Session &s, const Prim &p) { return {p.text, s.toWorld(p.pts[0]), s.toWorld(p.dir), p.height, p.hAlign, p.vAlign}; }

TextShape textShape(const Session &s, const Note &n)
{
    const double a = n.angle * M_PI / 180;
    return {n.text, s.toWorld(n.at), {std::cos(a), std::sin(a)}, n.mm * s.sketchScale() / 1000, 0, 2};
}

QPolygonF textFrame(const TextShape &t, double m)
{
    const QStringList rows = t.text.split(u'\n');
    const double full = t.height * (1 + 1.67 * double(rows.size() - 1));
    double w = 0;
    for (const QString &l : rows)
        w = std::max(w, cadTextWidth(l, t.height));
    const QPointF up(-t.dir.y(), t.dir.x());
    const double x = t.hAlign == 1 ? -w / 2 : t.hAlign == 2 ? -w : 0, y = t.vAlign == 2 ? -full : t.vAlign == 1 ? -full / 2 : 0;
    QPolygonF frame;
    for (const QPointF &c : {QPointF(x - m, y - m), QPointF(x + w + m, y - m), QPointF(x + w + m, y + full + m), QPointF(x - m, y + full + m)})
        frame << t.at + t.dir * c.x() + up * c.y();
    return frame;
}

void drawCadText(QPainter &p, QPointF at, const QString &text, double height, double angle, int h, int v)
{
    const auto &[font, fm, cap] = cadFont();
    const double k = height / cap;
    const QStringList lines = text.split(u'\n');
    const double step = cap * 1.67, total = cap + step * double(lines.size() - 1);
    p.save();
    p.translate(at);
    p.rotate(angle);
    p.scale(k, k);
    p.setFont(font);
    double y = v == 2 ? cap : v == 1 ? cap - total / 2 : cap - total;
    for (const QString &l : lines) {
        const double w = h ? fm.horizontalAdvance(l) : 0;
        p.drawText(QPointF(h == 1 ? -w / 2 : h == 2 ? -w : 0, y), l);
        y += step;
    }
    p.restore();
}

void renderDrawing(QPainter &p, const Session &s, const ViewBox &v, const RenderStyle &st)
{
    const Drawing &d = s.drawing();
    const QPointF a = v.toWorld({0, 0}), b = v.toWorld({v.size.width(), v.size.height()});
    const double x0 = a.x(), x1 = b.x(), y0 = b.y(), y1 = a.y();
    const auto scr = [&](QPointF q) { return v.toScreen(s.toWorld(q)); };
    QPolygonF poly;

    for (int i = 0; i < d.prims.size(); ++i) {
        const Prim &q = d.prims[i];
        if (!d.isShown(q))
            continue;
        QPointF lo = s.toWorld(q.box.topLeft()), hi = s.toWorld(q.box.bottomRight());
        const double pad = q.type == Prim::Text ? q.height * double(q.text.size() + 2) : 0;
        if (hi.x() + pad < x0 || lo.x() - pad > x1 || hi.y() + pad < y0 || lo.y() - pad > y1)
            continue;
        const bool sel = st.selection && s.isSelected(i);
        const QColor col = sel ? QColor(0, 110, 255) : readable(q.color);
        p.setPen(QPen(col, sel ? st.line * 3 : st.line, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        if (q.type == Prim::Text) {
            const double h = q.height * v.scale;
            if (h < st.minText)
                continue;
            const QPointF dir = s.swapped() ? QPointF(q.dir.y(), q.dir.x()) : q.dir;
            drawCadText(p, scr(q.pts[0]), q.text, h, -std::atan2(dir.y(), dir.x()) * 180 / M_PI, q.hAlign, q.vAlign);
        } else if (q.type == Prim::Point) {
            const QPointF c = scr(q.pts[0]);
            const double r = st.point * 0.7;
            p.drawLine(c - QPointF(r, 0), c + QPointF(r, 0));
            p.drawLine(c - QPointF(0, r), c + QPointF(0, r));
        } else if (std::max(hi.x() - lo.x(), hi.y() - lo.y()) * v.scale < 0.7) {
            p.drawPoint(scr(q.pts[0]));
        } else {
            if (!q.fill.isEmpty()) {
                QPainterPath area; // odd-even filling keeps the holes empty
                for (const QVector<QPointF> &loop : q.fill) {
                    poly.clear();
                    for (const QPointF &w : loop)
                        poly.push_back(scr(w));
                    area.addPolygon(poly);
                    area.closeSubpath();
                }
                QColor light = col;
                light.setAlpha(45);
                p.fillPath(area, light);
            }
            poly.clear();
            for (const QPointF &w : q.pts)
                poly.push_back(scr(w));
            p.drawPolyline(poly);
            if (!q.arrow.isEmpty()) {
                poly.clear();
                for (const QPointF &w : q.arrow)
                    poly.push_back(scr(w));
                p.setBrush(col);
                p.drawPolygon(poly);
            }
        }
    }

    for (const AddedLayer &l : s.state().added) {
        if (!s.layerVisible(l.name))
            continue;
        p.setPen(QPen(readable(l.color), st.added, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QVector<QPointF> pts;
        for (const Segment &g : l.segs) {
            pts = {g.a.p()};
            flattenBulge(g.a.p(), g.b.p(), g.bulge, pts);
            poly.clear();
            for (const QPointF &w : pts)
                poly.push_back(scr(w));
            p.drawPolyline(poly);
        }
    }

    for (const Note &n : s.state().notes) {
        const TextShape t = textShape(s, n);
        if (t.height * v.scale <= st.minLabel || !s.layerVisible(n.layer) || &n == st.hideNote)
            continue;
        const QRectF f = textFrame(t, 0).boundingRect();
        if (f.right() < x0 || f.left() > x1 || f.bottom() < y0 || f.top() > y1)
            continue;
        p.setPen(QColor(n.color));
        drawCadText(p, v.toScreen(t.at), t.text, t.height * v.scale, -n.angle, 0, 2);
    }

    const QColor ink(s.pointStyle().color);
    int shown = 0;
    const QVector<bool> visible = s.visiblePoints();
    for (qsizetype i = 0; i < visible.size(); ++i) {
        const QPointF w = s.toWorld(s.state().points[i].v.p());
        shown += visible[i] && w.x() >= x0 && w.x() <= x1 && w.y() >= y0 && w.y() <= y1;
    }
    const bool labels = st.labels && shown <= st.maxLabels && st.labelHeight * v.scale > st.minLabel;
    for (qsizetype i = 0; i < s.state().points.size(); ++i) {
        if (!visible[i])
            continue;
        const SurveyPoint &q = s.state().points[i];
        const QPointF w = s.toWorld(q.v.p());
        if (labels && i != st.hideLabel && i < st.labels->size() && (*st.labels)[i].ok && (*st.labels)[i].shown) {
            const PlacedLabel &l = (*st.labels)[i];
            p.setPen(QPen(ink, std::min(st.line * 0.8, st.labelHeight * v.scale * 0.15))); // thin next to small numbers
            if (l.leader)
                p.drawPolyline(QPolygonF{v.toScreen(l.from), v.toScreen(l.to), v.toScreen(l.end)});
            p.setPen(ink);
            drawCadText(p, v.toScreen({l.box.left(), l.box.top() + l.descent}), q.nr, st.labelHeight * v.scale, 0, 0, 0);
        }
        if (w.x() < x0 || w.x() > x1 || w.y() < y0 || w.y() > y1)
            continue;
        const QPointF c = v.toScreen(w);
        const double r = st.point, pen = std::min(st.line * 1.3, r * 0.6); // a thick line would fill a small sign
        switch (s.pointStyle().shape) {
        case Session::PointStyle::Dot:
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            p.drawEllipse(c, r, r);
            break;
        case Session::PointStyle::Cross:
            p.setPen(QPen(ink, pen));
            p.drawLine(c - QPointF(r, r), c + QPointF(r, r));
            p.drawLine(c - QPointF(r, -r), c + QPointF(r, -r));
            break;
        default:
            p.setPen(QPen(ink, pen));
            p.setBrush(Qt::white);
            p.drawEllipse(c, r, r);
        }
    }
}
