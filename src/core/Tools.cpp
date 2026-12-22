#include "Tools.h"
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
