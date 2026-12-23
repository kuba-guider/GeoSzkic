#include "Tools.h"
#include "DxfReader.h"
#include <QSet>
#include <algorithm>
#include <cmath>

namespace {
constexpr double kTol = 0.001;
}

int PointIndex::find(const Vertex &v) const
{
    const qint64 cx = qint64(std::floor(v.x / 0.01)), cy = qint64(std::floor(v.y / 0.01));
    for (qint64 i = cx - 1; i <= cx + 1; ++i)
        for (qint64 j = cy - 1; j <= cy + 1; ++j)
            for (auto it = cells_.constFind({i, j}); it != cells_.cend() && it.key() == qMakePair(i, j); ++it)
                if (std::hypot(it->v.x - v.x, it->v.y - v.y) <= kTol)
                    return it->id;
    return -1;
}

void PointIndex::insert(const Vertex &v, int id)
{
    cells_.insert({qint64(std::floor(v.x / 0.01)), qint64(std::floor(v.y / 0.01))}, {v, id});
}

LinesResult polygonsToLines(const Drawing &d, const QVector<int> &prims, const LinesOptions &o)
{
    LinesResult r;
    PointIndex nodes;
    int nodeCount = 0;
    const auto node = [&](const Vertex &v) {
        int id = nodes.find(v);
        if (id < 0) {
            id = nodeCount++;
            nodes.insert(v, id);
        }
        return id;
    };
    // Side key: both ends and the bulge (measured from the lower-numbered end)
    QSet<QPair<QPair<int, int>, qint64>> seen;
    for (const int idx : prims) {
        const Prim &p = d.prims[idx];
        if (!p.polyline)
            continue;
        if (!p.closed && !o.openToo) {
            ++r.openSkipped;
            continue;
        }
        ++r.polygons;
        const qsizetype n = p.verts.size();
        for (qsizetype i = 0; i < (p.closed ? n : n - 1); ++i) {
            const Segment s{p.verts[i], p.verts[(i + 1) % n], p.bulge[i]};
            if (std::hypot(s.a.x - s.b.x, s.a.y - s.b.y) <= kTol)
                continue;
            if (o.dedupe) {
                const int a = node(s.a), b = node(s.b);
                const auto key = qMakePair(qMakePair(std::min(a, b), std::max(a, b)), qRound64((a < b ? s.bulge : -s.bulge) * 1e4));
                if (seen.contains(key)) {
                    ++r.duplicates;
                    continue;
                }
                seen.insert(key);
            }
            r.segs.push_back(s);
        }
    }
    return r;
}

QVector<Vertex> collectVertices(const Drawing &d, const QVector<int> &prims)
{
    QVector<Vertex> out;
    PointIndex idx;
    for (const int i : prims)
        for (const Vertex &v : d.prims[i].verts)
            if (idx.find(v) < 0) {
                idx.insert(v, int(out.size()));
                out.push_back(v);
            }
    return out;
}

QString nextNumber(const QVector<SurveyPoint> &pts, const QString &prefix, int start)
{
    QSet<QString> used;
    for (const SurveyPoint &p : pts)
        used.insert(p.nr);
    int n = start;
    while (used.contains(prefix + QString::number(n)))
        ++n;
    return prefix + QString::number(n);
}

void addPoints(QVector<SurveyPoint> &pts, const QVector<Vertex> &vs, const QString &prefix, int start, int *added)
{
    QSet<QString> used;
    PointIndex idx;
    for (qsizetype i = 0; i < pts.size(); ++i) {
        used.insert(pts[i].nr);
        idx.insert(pts[i].v, int(i));
    }
    int n = start, count = 0;
    for (const Vertex &v : vs) {
        if (idx.find(v) >= 0)
            continue;
        while (used.contains(prefix + QString::number(n)))
            ++n;
        const QString nr = prefix + QString::number(n++);
        used.insert(nr);
        idx.insert(v, int(pts.size()));
        pts.push_back({nr, v, false, {}, {}});
        ++count;
    }
    if (added)
        *added = count;
}

QVector<QVector<int>> layersAtPoints(const Drawing &d, const QVector<AddedLayer> &added, const QVector<SurveyPoint> &pts)
{
    constexpr double tol = 0.02; // coordinates are often rounded to 1 cm
    QVector<QVector<int>> r(pts.size());
    if (pts.isEmpty())
        return r;
    double x0 = pts[0].v.x, x1 = x0, y0 = pts[0].v.y, y1 = y0;
    for (const SurveyPoint &p : pts) {
        x0 = std::min(x0, p.v.x), x1 = std::max(x1, p.v.x);
        y0 = std::min(y0, p.v.y), y1 = std::max(y1, p.v.y);
    }
    const double cell = std::max(1.0, std::max(x1 - x0, y1 - y0) / 1000);
    const auto key = [&](double v) { return qint64(std::floor(v / cell)); };
    QMultiHash<QPair<qint64, qint64>, int> grid;
    grid.reserve(pts.size());
    for (int i = 0; i < pts.size(); ++i)
        grid.insert({key(pts[i].v.x), key(pts[i].v.y)}, i);
    const auto inArea = [&](double ax, double ay, double bx, double by, auto f) {
        for (qint64 x = key(ax - tol); x <= key(bx + tol); ++x)
            for (qint64 y = key(ay - tol); y <= key(by + tol); ++y)
                for (auto it = grid.constFind({x, y}); it != grid.cend() && it.key() == qMakePair(x, y); ++it)
                    f(*it);
    };
    const auto mark = [&](int i, int layer) {
        if (!r[i].contains(layer))
            r[i].push_back(layer);
    };
    const auto side = [&](QPointF a, QPointF b, int layer) {
        // only the part near the points
        if (std::max(a.x(), b.x()) < x0 - tol || std::min(a.x(), b.x()) > x1 + tol || std::max(a.y(), b.y()) < y0 - tol || std::min(a.y(), b.y()) > y1 + tol)
            return;
        const QPointF ab = b - a;
        const double len = std::hypot(ab.x(), ab.y());
        const int steps = std::clamp(int(std::ceil(len / cell)), 1, 100'000);
        for (int k = 0; k < steps; ++k) {
            const QPointF u = a + ab * (double(k) / steps), w = a + ab * (double(k + 1) / steps);
            inArea(std::min(u.x(), w.x()), std::min(u.y(), w.y()), std::max(u.x(), w.x()), std::max(u.y(), w.y()), [&](int i) {
                const QPointF p = pts[i].v.p() - u, s = w - u;
                const double sq = QPointF::dotProduct(s, s), t = sq > 0 ? std::clamp(QPointF::dotProduct(p, s) / sq, 0.0, 1.0) : 0;
                const QPointF q = p - s * t;
                if (std::hypot(q.x(), q.y()) <= tol)
                    mark(i, layer);
            });
        }
    };
    for (const Prim &p : d.prims) {
        if (p.type == Prim::Text || p.leader || d.isRemoved(p))
            continue;
        if (p.via >= 0) { // a symbol belongs to the point it is drawn around
            if (std::max(p.box.width(), p.box.height()) < 10)
                inArea(p.box.left(), p.box.top(), p.box.right(), p.box.bottom(), [&](int i) {
                    if (p.box.adjusted(-tol, -tol, tol, tol).contains(pts[i].v.p()))
                        mark(i, p.layer);
                });
        } else if (p.pts.size() == 1) {
            side(p.pts[0], p.pts[0], p.layer);
        }
        for (qsizetype k = 1; k < p.pts.size(); ++k)
            side(p.pts[k - 1], p.pts[k], p.layer);
    }
    QVector<QPointF> q;
    for (int n = 0; n < added.size(); ++n)
        for (const Segment &g : added[n].segs) {
            q = {g.a.p()};
            flattenBulge(g.a.p(), g.b.p(), g.bulge, q);
            for (qsizetype k = 1; k < q.size(); ++k)
                side(q[k - 1], q[k], int(d.layers.size()) + n);
        }
    return r;
}
