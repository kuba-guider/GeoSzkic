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

QVector<Vertex> stakeVertices(const Drawing &d, const QVector<WholeLine> &lines, double spacing)
{
    // 2 cm over the spacing is still the spacing: coordinates are rounded
    const auto parts = [&](double length) { return std::clamp(int(std::ceil((length - 0.02) / std::max(spacing, 0.1))), 1, 100'000); };
    QVector<Vertex> out;
    PointIndex all;
    for (const WholeLine &l : lines) {
        QVector<Vertex> on;
        PointIndex here;
        const auto put = [&](const Vertex &v) {
            if (here.find(v) < 0) {
                here.insert(v, int(on.size()));
                on.push_back(v);
            }
        };
        const auto side = [&](const Segment &s) {
            put(s.a);
            const QPointF a = s.a.p(), ab = s.b.p() - a;
            const int n = parts(bulgeLength(a, s.b.p(), s.bulge));
            for (int i = 1; i < n; ++i) {
                const double t = double(i) / n;
                QPointF q = a + ab * t;
                if (std::abs(s.bulge) > 1e-9) {
                    const double k = (1 - s.bulge * s.bulge) / (4 * s.bulge), turn = 4 * std::atan(s.bulge) * t;
                    const QPointF o = a + ab / 2 + QPointF(-ab.y(), ab.x()) * k, r = a - o;
                    q = o + QPointF(r.x() * std::cos(turn) - r.y() * std::sin(turn), r.x() * std::sin(turn) + r.y() * std::cos(turn));
                }
                put({q.x(), q.y(), s.a.z + (s.b.z - s.a.z) * t});
            }
            put(s.b);
        };
        for (const int i : l.prims) {
            const Prim &p = d.prims[i];
            const qsizetype n = p.verts.size();
            if (n >= 2 && (p.bulge.size() == n || p.pts.size() == 2)) {
                for (qsizetype k = 0; k < (p.closed ? n : n - 1); ++k)
                    side({p.verts[k], p.verts[(k + 1) % n], p.bulge.value(k)});
                continue;
            }
            // an arc, a circle or a smooth curve: divided along its length
            for (const Vertex &v : p.verts)
                put(v);
            double length = 0;
            for (qsizetype k = 1; k < p.pts.size(); ++k)
                length += std::hypot(p.pts[k].x() - p.pts[k - 1].x(), p.pts[k].y() - p.pts[k - 1].y());
            const int m = parts(length);
            double done = 0;
            int next = p.verts.isEmpty() && m > 1 ? 0 : 1; // a circle has no beginning of its own
            for (qsizetype k = 1; k < p.pts.size() && next < m; ++k) {
                const QPointF a = p.pts[k - 1], ab = p.pts[k] - a;
                const double len = std::hypot(ab.x(), ab.y());
                for (; next < m && length * next / m <= done + len && len > 0; ++next)
                    put(nearestOn(p, a + ab * ((length * next / m - done) / len)).v);
                done += len;
            }
        }
        for (const Segment &g : l.segs)
            side(g);
        // the pieces of a line come in any direction
        QVector<QPointF> places;
        for (const Vertex &v : std::as_const(on))
            places << v.p();
        QVector<int> order = l.pts.isEmpty() ? QVector<int>() : pointsAlong(l, places, l.pts[0]);
        QVector<bool> used(on.size(), false);
        for (const int i : std::as_const(order))
            used[i] = true;
        for (int i = 0; i < on.size(); ++i)
            if (!used[i])
                order << i;
        for (const int i : std::as_const(order))
            if (all.find(on[i]) < 0) {
                all.insert(on[i], int(out.size()));
                out.push_back(on[i]);
            }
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

QVector<int> giveNumbers(QVector<SurveyPoint> &pts, QVector<int> who, const QString &prefix, int start, int after)
{
    for (qsizetype n = 0; n < who.size(); ++n) {
        const QString nr = prefix + QString::number(start + n);
        const int i = who[n];
        int to = i;
        const auto holder = std::find_if(pts.cbegin(), pts.cend(), [&](const SurveyPoint &p) { return p.nr == nr; });
        if (holder != pts.cend() && holder - pts.cbegin() != i) {
            to = int(holder - pts.cbegin());
            std::swap(pts[i], pts[to]);
            std::swap(pts[i].nr, pts[to].nr); // the numbers stay in their rows
            for (qsizetype k = n + 1; k < who.size(); ++k)
                if (who[k] == to)
                    who[k] = i;
        } else {
            pts[i].nr = nr;
            if (after >= 0 && after + 1 != i) {
                to = i > after ? after + 1 : after;
                pts.move(i, to);
                for (qsizetype k = 0; k < who.size(); ++k)
                    if (k != n && i > to && who[k] >= to && who[k] < i)
                        ++who[k];
                    else if (k != n && i < to && who[k] > i && who[k] <= to)
                        --who[k];
            }
        }
        who[n] = after = to;
    }
    return who;
}

QVector<int> pointsAlong(const WholeLine &line, const QVector<QPointF> &pts, QPointF from, bool mirrored)
{
    constexpr double tol = 0.02; // as in layersAtPoints()
    // the distance from the line and from its beginning
    const auto place = [&](QPointF p) {
        double best = 1e300, at = 0, done = 0;
        for (qsizetype k = 1; k < line.pts.size(); ++k) {
            const QPointF a = line.pts[k - 1], ab = line.pts[k] - a;
            const double sq = QPointF::dotProduct(ab, ab), len = std::sqrt(sq);
            const double t = sq > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / sq, 0.0, 1.0) : 0;
            const QPointF q = p - a - ab * t;
            if (const double d = std::hypot(q.x(), q.y()); d < best - 1e-9)
                best = d, at = done + t * len;
            done += len;
        }
        return std::pair(best, at);
    };
    QVector<std::pair<double, int>> on;
    for (int i = 0; i < pts.size(); ++i)
        if (line.box.adjusted(-tol, -tol, tol, tol).contains(pts[i]))
            if (const auto [d, at] = place(pts[i]); d <= tol)
                on.push_back({at, i});
    std::sort(on.begin(), on.end());
    if (on.isEmpty())
        return {};
    if (line.closed) {
        double area = 0;
        const QPointF o = line.pts[0];
        for (qsizetype k = 1; k < line.pts.size(); ++k) {
            const QPointF a = line.pts[k - 1] - o, b = line.pts[k] - o;
            area += a.x() * b.y() - a.y() * b.x();
        }
        if ((area > 0) != mirrored)
            std::reverse(on.begin(), on.end());
        const auto dist = [&](const std::pair<double, int> &p) { return std::hypot(pts[p.second].x() - from.x(), pts[p.second].y() - from.y()); };
        std::rotate(on.begin(), std::min_element(on.begin(), on.end(), [&](const auto &a, const auto &b) { return dist(a) < dist(b); }), on.end());
    } else {
        double all = 0;
        for (qsizetype k = 1; k < line.pts.size(); ++k)
            all += std::hypot(line.pts[k].x() - line.pts[k - 1].x(), line.pts[k].y() - line.pts[k - 1].y());
        if (place(from).second > all / 2)
            std::reverse(on.begin(), on.end());
    }
    QVector<int> r;
    for (const auto &p : std::as_const(on))
        r.push_back(p.second);
    return r;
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
