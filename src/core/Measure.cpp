#include "Measure.h"
#include "DxfReader.h"
#include "Tools.h"
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <queue>

static double dist(QPointF a, QPointF b) { return std::hypot(b.x() - a.x(), b.y() - a.y()); }

double bulgeLength(QPointF a, QPointF b, double bulge)
{
    const double c = dist(a, b);
    if (std::abs(bulge) < 1e-9)
        return c;
    const double half = 2 * std::atan(std::abs(bulge)); // half of the arc angle
    return c * half / std::sin(half);
}

double curveLength(const QVector<QPointF> &pts)
{
    // Chords are shorter than the arc by angle^2 / 24, where angle is the turn per chord
    const qsizetype n = pts.size();
    const auto turn = [&](qsizetype i) -> double {
        if (i < 1 || i + 1 >= n)
            return -1;
        const QPointF u = pts[i] - pts[i - 1], w = pts[i + 1] - pts[i];
        const double t = std::abs(std::atan2(u.x() * w.y() - u.y() * w.x(), QPointF::dotProduct(u, w)));
        return t < 0.3 ? t : -1; // a real corner, not a curve
    };
    double sum = 0;
    for (qsizetype i = 1; i < n; ++i) {
        const double t0 = turn(i - 1), t1 = turn(i);
        const double t = t0 < 0 ? std::max(t1, 0.0) : t1 < 0 ? t0 : (t0 + t1) / 2;
        sum += dist(pts[i - 1], pts[i]) * (1 + t * t / 24);
    }
    return sum;
}

namespace {
bool isPolyline(const Prim &p) { return p.type == Prim::Path && p.verts.size() >= 2 && p.bulge.size() == p.verts.size(); }
// LINE, ARC, CIRCLE, ELLIPSE, SPLINE; filled shapes are not lines
bool isSimple(const Prim &p)
{
    return p.type == Prim::Path && !p.leader && p.bulge.isEmpty() && ((p.verts.size() == 2 && p.pts.size() >= 2) || (p.verts.isEmpty() && p.pts.size() > 8));
}

QRectF boxOf(const QVector<QPointF> &pts)
{
    double x0 = pts[0].x(), x1 = x0, y0 = pts[0].y(), y1 = y0;
    for (const QPointF &p : pts) {
        x0 = std::min(x0, p.x()), x1 = std::max(x1, p.x());
        y0 = std::min(y0, p.y()), y1 = std::max(y1, p.y());
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

class Nodes {
public:
    int operator()(QPointF p)
    {
        const Vertex v{p.x(), p.y(), 0};
        int id = index_.find(v);
        if (id < 0) {
            id = int(pos.size());
            index_.insert(v, id);
            pos.push_back(p);
        }
        return id;
    }
    QVector<QPointF> pos;

private:
    PointIndex index_;
};
} // namespace

NearPlace nearestOn(const Segment &s, QPointF p)
{
    const QPointF a = s.a.p(), b = s.b.p(), ab = b - a;
    const double sq = QPointF::dotProduct(ab, ab);
    double t = sq > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / sq, 0.0, 1.0) : 0;
    QPointF q = a + ab * t;
    if (std::abs(s.bulge) > 1e-9 && sq > 1e-18) {
        const double k = (1 - s.bulge * s.bulge) / (4 * s.bulge), full = 2 * std::numbers::pi;
        const QPointF o = (a + b) / 2 + QPointF(-ab.y(), ab.x()) * k, oa = a - o, op = p - o;
        const double sweep = 4 * std::atan(s.bulge), far = std::hypot(op.x(), op.y());
        double turn = std::atan2(op.y(), op.x()) - std::atan2(oa.y(), oa.x()); // from a, the way the arc goes
        turn = std::fmod(s.bulge > 0 ? turn : -turn, full);
        turn = turn < 0 ? turn + full : turn;
        if (far > 1e-12 && turn <= std::abs(sweep)) {
            t = turn / std::abs(sweep);
            q = o + op * (std::hypot(oa.x(), oa.y()) / far);
        } else {
            t = dist(p, a) <= dist(p, b) ? 0 : 1;
            q = t > 0 ? b : a;
        }
    }
    return {{q.x(), q.y(), s.a.z + (s.b.z - s.a.z) * t}, dist(p, q)};
}

NearPlace nearestOn(const Prim &l, QPointF p)
{
    NearPlace r;
    const auto take = [&](const NearPlace &n) {
        if (n.dist < r.dist)
            r = n;
    };
    const qsizetype n = l.verts.size();
    if (isPolyline(l) || (n == 2 && l.pts.size() == 2)) {
        for (qsizetype i = 0; i < (l.closed ? n : n - 1); ++i)
            take(nearestOn(Segment{l.verts[i], l.verts[(i + 1) % n], l.bulge.value(i)}, p));
        return r;
    }
    qsizetype at = 0;
    for (qsizetype i = 1; i < l.pts.size(); ++i) {
        const QPointF a = l.pts[i - 1], b = l.pts[i];
        const NearPlace c = nearestOn(Segment{{a.x(), a.y(), 0}, {b.x(), b.y(), 0}, 0}, p);
        if (c.dist < r.dist)
            r = c, at = i;
    }
    if (at && isSimple(l) && l.pts.size() > 3) { // a circle, an arc or a smooth curve: from the chord to the curve
        const qsizetype m = std::clamp<qsizetype>(at, 1, l.pts.size() - 2);
        const QPointF a = l.pts[m - 1], b = l.pts[m] - a, c = l.pts[m + 1] - a, f = r.v.p();
        const double det = 2 * (b.x() * c.y() - b.y() * c.x()), chord = dist(l.pts[at], l.pts[at - 1]);
        if (std::abs(det) > 1e-12 && dist(f, l.pts.first()) > 1e-9 && dist(f, l.pts.last()) > 1e-9) {
            const double bb = QPointF::dotProduct(b, b), cc = QPointF::dotProduct(c, c);
            const QPointF o = a + QPointF((c.y() * bb - b.y() * cc) / det, (b.x() * cc - c.x() * bb) / det), of = f - o;
            const double len = std::hypot(of.x(), of.y());
            if (len > 1e-9) {
                const QPointF q = o + of * (dist(o, a) / len);
                if (dist(q, f) < chord)
                    r = {{q.x(), q.y(), l.verts.isEmpty() ? 0 : l.verts[0].z}, dist(p, q)};
            }
        }
    }
    return r;
}

QVector<WholeLine> wholeLines(const Drawing &d, const QVector<AddedLayer> &added)
{
    QVector<WholeLine> out;
    QHash<QString, QVector<WholeLine>> open; // by layer
    const auto put = [&](WholeLine l) {
        if (l.pts.size() < 2 || l.length < 0.0005)
            return;
        if (!l.closed)
            return open[l.layer.toUpper()].push_back(std::move(l));
        l.box = boxOf(l.pts);
        out.push_back(std::move(l));
    };
    for (int i = 0; i < d.prims.size(); ++i) {
        const Prim &p = d.prims[i];
        const bool poly = isPolyline(p);
        if ((!poly && !isSimple(p)) || d.isRemoved(p))
            continue;
        WholeLine l{d.layers[p.layer].name, 0, false, p.pts, {}, {i}, {}};
        if (poly) {
            const qsizetype n = p.verts.size();
            for (qsizetype k = 0; k < (p.closed ? n : n - 1); ++k)
                l.length += bulgeLength(p.verts[k].p(), p.verts[(k + 1) % n].p(), p.bulge[k]);
            l.closed = p.closed;
        } else {
            l.length = curveLength(p.pts);
        }
        l.closed = l.closed || (p.pts.size() > 2 && dist(p.pts.first(), p.pts.last()) < 0.0005);
        put(std::move(l));
    }
    for (const AddedLayer &a : added)
        for (const Segment &g : a.segs) {
            WholeLine l{a.name, bulgeLength(g.a.p(), g.b.p(), g.bulge), false, {g.a.p()}, {}, {}, {g}};
            flattenBulge(g.a.p(), g.b.p(), g.bulge, l.pts);
            put(std::move(l));
        }

    for (auto it = open.begin(); it != open.end(); ++it) {
        QVector<WholeLine> &ls = it.value();
        Nodes node;
        struct Ends {
            int n = 0;
            int line[2] = {-1, -1};
        };
        QVector<QPair<int, int>> ends(ls.size(), {-1, -1});
        QVector<Ends> at;
        QSet<QPair<QPair<int, int>, qint64>> seen; // the same line drawn twice counts once
        for (int i = 0; i < ls.size(); ++i) {
            const int a = node(ls[i].pts.first()), b = node(ls[i].pts.last());
            const auto key = qMakePair(qMakePair(std::min(a, b), std::max(a, b)), qRound64(ls[i].length * 1000));
            if (seen.contains(key))
                continue;
            seen.insert(key);
            ends[i] = {a, b};
            at.resize(node.pos.size());
            for (const int n : {a, b}) {
                if (at[n].n < 2)
                    at[n].line[at[n].n] = i;
                ++at[n].n;
            }
        }
        QVector<bool> used(ls.size(), false);
        const auto walk = [&](int i, int from) {
            WholeLine l{ls[i].layer, 0, false, {}, {}, {}, {}};
            const int start = from;
            while (i >= 0 && !used[i]) {
                used[i] = true;
                QVector<QPointF> pts = ls[i].pts;
                const int to = ends[i].first == from ? ends[i].second : ends[i].first;
                if (ends[i].first != from)
                    std::reverse(pts.begin(), pts.end());
                l.length += ls[i].length;
                l.prims += ls[i].prims;
                l.segs += ls[i].segs;
                l.pts += l.pts.isEmpty() ? pts : pts.mid(1);
                from = to;
                i = at[to].n == 2 ? (at[to].line[0] == i ? at[to].line[1] : at[to].line[0]) : -1;
            }
            l.closed = from == start;
            l.box = boxOf(l.pts);
            out.push_back(std::move(l));
        };
        for (int i = 0; i < ls.size(); ++i) // from the free ends first, then closed loops
            if (ends[i].first >= 0 && !used[i]) {
                if (at[ends[i].first].n != 2)
                    walk(i, ends[i].first);
                else if (at[ends[i].second].n != 2)
                    walk(i, ends[i].second);
            }
        for (int i = 0; i < ls.size(); ++i)
            if (ends[i].first >= 0 && !used[i])
                walk(i, ends[i].first);
    }
    return out;
}

LineNet::LineNet(const Drawing &d, const QVector<AddedLayer> &added, const QString &layer)
{
    Nodes node;
    QSet<QPair<QPair<int, int>, qint64>> seen;
    const auto add = [&](QVector<QPointF> pts, double len) {
        if (len < 0.0005)
            return;
        const int a = node(pts.first()), b = node(pts.last());
        const auto key = qMakePair(qMakePair(std::min(a, b), std::max(a, b)), qRound64(len * 1000));
        if (seen.contains(key))
            return;
        seen.insert(key);
        edges_.push_back({a, b, len, std::move(pts)});
    };
    const auto side = [&](QPointF a, QPointF b, double bulge) {
        QVector<QPointF> pts{a};
        flattenBulge(a, b, bulge, pts);
        add(std::move(pts), bulgeLength(a, b, bulge));
    };
    for (const Prim &p : d.prims) {
        if (d.layers[p.layer].name.compare(layer, Qt::CaseInsensitive) != 0 || d.isRemoved(p))
            continue;
        if (isPolyline(p)) {
            const qsizetype n = p.verts.size();
            for (qsizetype i = 0; i < (p.closed ? n : n - 1); ++i)
                side(p.verts[i].p(), p.verts[(i + 1) % n].p(), p.bulge[i]);
        } else if (isSimple(p)) {
            add(p.pts, curveLength(p.pts));
        }
    }
    for (const AddedLayer &a : added)
        if (a.name.compare(layer, Qt::CaseInsensitive) == 0)
            for (const Segment &g : a.segs)
                side(g.a.p(), g.b.p(), g.bulge);

    // A line may end in the middle of another one (e.g. a connection to a main):
    // cut the other line there, so that a way can turn.
    double total = 0;
    for (const Edge &e : std::as_const(edges_))
        total += e.length;
    const double cell = std::max(0.05, edges_.isEmpty() ? 1 : total / double(edges_.size()));
    const auto cellOf = [&](double v) { return qint64(std::floor(v / cell)); };
    QMultiHash<QPair<qint64, qint64>, int> grid;
    for (int i = 0; i < node.pos.size(); ++i)
        grid.insert({cellOf(node.pos[i].x()), cellOf(node.pos[i].y())}, i);
    constexpr double kTouch = 0.002;
    const int count = int(edges_.size());
    for (int i = 0; i < count; ++i) {
        const Edge e = edges_[i];
        double chords = 0;
        for (qsizetype k = 1; k < e.pts.size(); ++k)
            chords += dist(e.pts[k - 1], e.pts[k]);
        const double k1 = e.length / chords;
        QVector<QPair<double, int>> cuts;
        double done = 0;
        for (qsizetype k = 1; k < e.pts.size(); ++k) {
            const QPointF a = e.pts[k - 1], ab = e.pts[k] - a;
            const double len = std::hypot(ab.x(), ab.y());
            const int steps = std::clamp(int(std::ceil(len / cell)), 1, 100'000);
            for (int q = 0; q < steps && len > 0; ++q) {
                const QPointF u = a + ab * (double(q) / steps), w = a + ab * (double(q + 1) / steps);
                const qint64 x0 = cellOf(std::min(u.x(), w.x()) - kTouch), x1 = cellOf(std::max(u.x(), w.x()) + kTouch);
                const qint64 y0 = cellOf(std::min(u.y(), w.y()) - kTouch), y1 = cellOf(std::max(u.y(), w.y()) + kTouch);
                for (qint64 x = x0; x <= x1; ++x)
                    for (qint64 y = y0; y <= y1; ++y)
                        for (auto it = grid.constFind({x, y}); it != grid.cend() && it.key() == qMakePair(x, y); ++it) {
                            if (*it == e.a || *it == e.b)
                                continue;
                            const QPointF an = node.pos[*it] - a;
                            const double t = QPointF::dotProduct(an, ab) / (len * len);
                            if (t < 0 || t > 1 || std::abs(an.x() * ab.y() - an.y() * ab.x()) / len > kTouch)
                                continue;
                            const QPair<double, int> cut((done + t * len) * k1, *it);
                            if (std::none_of(cuts.cbegin(), cuts.cend(), [&](const auto &c) { return c.second == cut.second; }))
                                cuts.push_back(cut);
                        }
            }
            done += len;
        }
        if (cuts.isEmpty())
            continue;
        std::sort(cuts.begin(), cuts.end());
        cuts.push_back({e.length, e.b});
        double from = 0;
        int a = e.a;
        QVector<Edge> pieces;
        for (const auto &[to, b] : std::as_const(cuts)) {
            pieces.push_back({a, b, std::max(0.0, to - from), part(i, from, to)});
            from = to;
            a = b;
        }
        edges_[i] = pieces[0];
        for (qsizetype k = 1; k < pieces.size(); ++k)
            edges_.push_back(pieces[k]);
    }

    first_.fill(-1, node.pos.size());
    next_.reserve(edges_.size() * 2);
    for (const Edge &e : std::as_const(edges_)) {
        next_.push_back({first_[e.a], e.b}); // half-edge 2i leaves a, 2i + 1 leaves b
        first_[e.a] = int(next_.size()) - 1;
        next_.push_back({first_[e.b], e.a});
        first_[e.b] = int(next_.size()) - 1;
    }
}

QVector<QPointF> LineNet::part(int edge, double from, double to) const
{
    const Edge &e = edges_[edge];
    const bool back = from > to;
    if (back)
        std::swap(from, to);
    double chords = 0;
    for (qsizetype k = 1; k < e.pts.size(); ++k)
        chords += dist(e.pts[k - 1], e.pts[k]);
    const double k1 = e.length > 0 ? chords / e.length : 1;
    from *= k1;
    to *= k1;
    QVector<QPointF> r;
    double done = 0;
    for (qsizetype k = 1; k < e.pts.size(); ++k) {
        const QPointF a = e.pts[k - 1], b = e.pts[k];
        const double len = dist(a, b), t0 = len > 0 ? (from - done) / len : 0, t1 = len > 0 ? (to - done) / len : 1;
        const bool last = k + 1 == e.pts.size();
        if (r.isEmpty() && (t0 < 1 || last))
            r.push_back(a + (b - a) * std::clamp(t0, 0.0, 1.0));
        if (!r.isEmpty()) {
            r.push_back(a + (b - a) * std::clamp(t1, 0.0, 1.0));
            if (t1 <= 1)
                break;
        }
        done += len;
    }
    if (back)
        std::reverse(r.begin(), r.end());
    return r;
}

std::optional<LineNet::Spot> LineNet::nearest(QPointF p, double vertexTol, double lineTol) const
{
    std::optional<Spot> vertex, line;
    double bestV = vertexTol, bestL = lineTol;
    for (int i = 0; i < edges_.size(); ++i) {
        const Edge &e = edges_[i];
        if (const double q = dist(e.pts.first(), p); q < bestV) {
            bestV = q;
            vertex = Spot{i, 0, e.pts.first()};
        }
        if (const double q = dist(e.pts.last(), p); q < bestV) {
            bestV = q;
            vertex = Spot{i, e.length, e.pts.last()};
        }
        double done = 0, hit = -1;
        QPointF at;
        for (qsizetype k = 1; k < e.pts.size(); ++k) {
            const QPointF a = e.pts[k - 1], ab = e.pts[k] - a;
            const double sq = QPointF::dotProduct(ab, ab), len = std::sqrt(sq);
            const double t = sq > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / sq, 0.0, 1.0) : 0;
            if (const double q = dist(a + ab * t, p); q < bestL) {
                bestL = q;
                hit = done + t * len;
                at = a + ab * t;
            }
            done += len;
        }
        if (hit >= 0)
            line = Spot{i, done > 0 ? hit * e.length / done : 0, at};
    }
    return vertex ? vertex : line;
}

std::optional<LineNet::Path> LineNet::path(const Spot &a, const Spot &b) const
{
    constexpr double inf = std::numeric_limits<double>::infinity();
    const Edge &ea = edges_[a.edge], &eb = edges_[b.edge];
    QVector<double> best(first_.size(), inf);
    QVector<int> via(first_.size(), -1); // half-edge used to get here; -1 = straight from A
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
    const auto reach = [&](int n, double len, int half) {
        if (len < best[n]) {
            best[n] = len;
            via[n] = half;
            queue.push({len, n});
        }
    };
    reach(ea.a, a.at, -1);
    reach(ea.b, ea.length - a.at, -1);
    double goal = a.edge == b.edge ? std::abs(a.at - b.at) : inf;
    int last = -1; // node from which B is entered; -1 = within one edge
    bool atEnd = false;
    while (!queue.empty()) {
        const auto [len, n] = queue.top();
        queue.pop();
        if (len >= goal)
            break;
        if (len > best[n])
            continue;
        if (n == eb.a && len + b.at < goal)
            goal = len + b.at, last = n, atEnd = false;
        if (n == eb.b && len + eb.length - b.at < goal)
            goal = len + eb.length - b.at, last = n, atEnd = true;
        for (int h = first_[n]; h >= 0; h = next_[h].first)
            reach(next_[h].second, len + edges_[h / 2].length, h);
    }
    if (goal == inf)
        return {};
    Path r;
    r.length = goal;
    if (last < 0) {
        r.pts = part(a.edge, a.at, b.at);
        return r;
    }
    QVector<QVector<QPointF>> parts{part(b.edge, atEnd ? eb.length : 0, b.at)};
    int n = last;
    while (via[n] >= 0) {
        const int h = via[n];
        const Edge &e = edges_[h / 2];
        parts.push_back(h % 2 ? part(h / 2, e.length, 0) : part(h / 2, 0, e.length));
        n = h % 2 ? e.b : e.a;
    }
    // a loop edge has both ends in one node: take the shorter way out
    const bool toA = n == ea.a && (ea.a != ea.b || a.at <= ea.length - a.at);
    parts.push_back(part(a.edge, a.at, toA ? 0 : ea.length));
    for (qsizetype i = parts.size() - 1; i >= 0; --i)
        r.pts += parts[i];
    return r;
}
