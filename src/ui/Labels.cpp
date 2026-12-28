#include "Labels.h"
#include "DxfReader.h"
#include "Render.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

const QVector<int> kScales{50, 100, 200, 250, 500, 1000, 2000, 5000, 10000, 25000, 50000};

int fitScale(QSizeF m, QSizeF mm)
{
    for (const int s : kScales)
        if (m.width() * 1000 / s <= mm.width() && m.height() * 1000 / s <= mm.height())
            return s;
    return int(std::ceil(std::max(m.width() / mm.width(), m.height() / mm.height()) / 10)) * 10000;
}

LabelSize labelSize(const Session &s, int scale, double mm) { return {mm * scale / 1000, s.pointStyle().mm / 2 * scale / 1000}; }

namespace {

struct Seg { // segment with thickness 2r
    QPointF a, b;
    double r;
    bool line = false; // of the drawing, not a text or a point
};

bool hits(const QRectF &box, const Seg &s, double margin)
{
    const double m = margin + s.r;
    double t0 = 0, t1 = 1;
    const auto clip = [&](double p, double d, double lo, double hi) {
        if (std::abs(d) < 1e-12)
            return p >= lo && p <= hi;
        double u = (lo - p) / d, v = (hi - p) / d;
        if (u > v)
            std::swap(u, v);
        t0 = std::max(t0, u);
        t1 = std::min(t1, v);
        return t0 <= t1;
    };
    return clip(s.a.x(), s.b.x() - s.a.x(), box.left() - m, box.right() + m) && clip(s.a.y(), s.b.y() - s.a.y(), box.top() - m, box.bottom() + m);
}

class Grid {
public:
    Grid(double cell, QPointF origin) : c_(cell), o_(origin) {}
    using Key = qint64;
    Key key(qint64 x, qint64 y) const { return (x << 32) ^ (y & 0xffffffff); }
    qint64 ix(double x) const { return qint64(std::floor((x - o_.x()) / c_)); }
    qint64 iy(double y) const { return qint64(std::floor((y - o_.y()) / c_)); }

    template <class F> void cellsOf(const QRectF &r, F f) const
    {
        for (qint64 x = ix(r.left()); x <= ix(r.right()); ++x)
            for (qint64 y = iy(r.top()); y <= iy(r.bottom()); ++y)
                if (f(key(x, y)))
                    return;
    }
    // Cells crossed by the segment (padded for its thickness)
    template <class F> void cellsOf(const Seg &s, double pad, F f) const
    {
        const double p = pad + s.r;
        QPointF a = s.a, b = s.b;
        if (a.x() > b.x())
            std::swap(a, b);
        const double dx = b.x() - a.x(), k = dx > 1e-9 ? (b.y() - a.y()) / dx : 0;
        for (qint64 x = ix(a.x() - p); x <= ix(b.x() + p); ++x) {
            double y0 = std::min(a.y(), b.y()), y1 = std::max(a.y(), b.y());
            if (dx > 1e-9) {
                const double l = std::clamp(o_.x() + double(x) * c_ - p, a.x(), b.x()), r = std::clamp(o_.x() + double(x + 1) * c_ + p, a.x(), b.x());
                const double u = a.y() + k * (l - a.x()), v = a.y() + k * (r - a.x());
                y0 = std::min(u, v);
                y1 = std::max(u, v);
            }
            for (qint64 y = iy(y0 - p); y <= iy(y1 + p); ++y)
                f(key(x, y));
        }
    }

private:
    double c_;
    QPointF o_;
};

class Layout {
public:
    Layout(const Session &s, int scale, double mm, bool file) : s_(s), scale_(scale), file_(file), z_(labelSize(s, scale, mm)), margin_(std::max(0.18 * z_.height, std::clamp(0.25 * mm, 0.12, 0.3) * scale / 1000)),
          grid_(std::max({z_.height * 4, 0.002 * scale, 1e-3}), s.state().points.isEmpty() ? QPointF() : at(s.state().points[0].seen())) {}

    QVector<PlacedLabel> run()
    {
        const auto &pts = s_.state().points;
        QVector<PlacedLabel> out(pts.size());
        if (pts.isEmpty())
            return out;
        shown_ = file_ ? QVector<bool>(pts.size(), true) : s_.visiblePoints();
        near_ = pts.size() < 20'000; // with few points, distant lines are skipped
        if (near_)
            for (const SurveyPoint &p : pts) {
                const QPointF c = at(p.seen()) + (p.moved ? at(p.label) : QPointF());
                const double r = z_.height * 14;
                grid_.cellsOf(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), [&](Grid::Key k) {
                    active_.insert(k);
                    return false;
                });
            }
        obstacles();
        // Manually placed labels go first; the rest adapt to them
        for (const bool moved : {true, false})
            for (qsizetype i = 0; i < pts.size(); ++i)
                if (!shown_[i])
                    out[i].shown = false;
                else if (pts[i].moved == moved)
                    out[i] = place(pts[i]);
        return out;
    }

private:
    const Session &s_;
    int scale_;
    bool file_;
    LabelSize z_;
    double margin_;
    Grid grid_;
    bool near_ = true;
    QVector<bool> shown_;
    mutable qint64 work_ = 0; // comparisons done; the limit prevents a freeze with thousands of points at a small scale
    static constexpr qint64 kMaxWork = 60'000'000, kMoreWork = 20'000'000; // more: for numbers without free space
    std::unordered_set<Grid::Key> active_;
    std::vector<Seg> segs_;
    std::vector<std::pair<Grid::Key, int>> index_; // line cells, sorted
    std::unordered_map<Grid::Key, std::vector<QRectF>> boxes_;
    std::unordered_map<Grid::Key, std::vector<Seg>> leaders_;

    QPointF at(QPointF p) const { return file_ ? p : s_.toWorld(p); }
    // The DXF gets the true place of a point
    QPointF sign(const SurveyPoint &p) const { return at(file_ ? p.v.p() : p.seen()); }

    void add(QPointF a, QPointF b, double r, bool line = false)
    {
        const Seg s{a, b, r, line};
        const int id = int(segs_.size());
        bool used = false;
        grid_.cellsOf(s, 0, [&](Grid::Key k) {
            if (near_ && !active_.count(k))
                return;
            index_.push_back({k, id});
            used = true;
        });
        if (used)
            segs_.push_back(s);
    }

    void obstacles()
    {
        const Drawing &d = s_.drawing();
        for (const Prim &p : d.prims) {
            if (!d.isShown(p))
                continue;
            if (p.type == Prim::Path) {
                // the free margin covers the usual thin lines
                const double half = s_.lineWeights() ? std::max(p.wide, p.mm * scale_ / 1000) / 2 : 0, r = std::max(0.0, half - 0.0001 * scale_);
                for (qsizetype i = 1; i < p.pts.size(); ++i)
                    add(at(p.pts[i - 1]), at(p.pts[i]), r, true);
                for (qsizetype i = 0; i < p.arrow.size(); ++i)
                    add(at(p.arrow[i]), at(p.arrow[(i + 1) % p.arrow.size()]), 0, true);
            } else if (p.type == Prim::Point) {
                add(at(p.pts[0]), at(p.pts[0]), z_.marker);
            } else {
                const QPointF u = at(p.dir), n(-u.y(), u.x());
                const QStringList lines = p.text.split(u'\n');
                const double step = p.height * 1.67, total = p.height + step * double(lines.size() - 1);
                double y = p.vAlign == 2 ? -p.height / 2 : p.vAlign == 1 ? total / 2 - p.height / 2 : total - p.height / 2;
                for (const QString &l : lines) {
                    const double w = cadTextWidth(l, p.height), x = p.hAlign == 1 ? -w / 2 : p.hAlign == 2 ? -w : 0;
                    const QPointF o = at(p.pts[0]) + n * y;
                    add(o + u * x, o + u * (x + w), p.height * 0.6);
                    y -= step;
                }
            }
        }
        for (const Note &n : s_.state().notes) // their size follows the sketch scale of the layout
            if (s_.layerVisible(n.layer)) {
                const double h = n.mm * scale_ / 1000, a = n.angle * M_PI / 180;
                QPointF u(std::cos(a), std::sin(a)), down(u.y(), -u.x());
                if (file_) {
                    u = s_.toFile(u);
                    down = s_.toFile(down);
                }
                if (const QVector<QPointF> lead = leaderOf(TextShape{n.text, s_.toWorld(n.at), {std::cos(a), std::sin(a)}, h, 0, 2}, s_.toWorld(n.tip)); n.leader && !lead.isEmpty())
                    for (int i = 0; i < 2; ++i)
                        add(at(s_.toFile(lead[i])), at(s_.toFile(lead[i + 1])), 0, true);
                double y = h / 2;
                for (const QString &l : n.text.split(u'\n')) {
                    const QPointF o = at(n.at) + down * y;
                    add(o, o + u * cadTextWidth(l, h), h * 0.6);
                    y += h * 1.67;
                }
            }
        QVector<QPointF> q;
        for (const AddedLayer &l : s_.state().added)
            if (s_.layerVisible(l.name))
                for (const Segment &g : l.segs) {
                    q = {g.a.p()};
                    flattenBulge(g.a.p(), g.b.p(), g.bulge, q);
                    for (qsizetype i = 1; i < q.size(); ++i)
                        add(at(q[i - 1]), at(q[i]), 0, true);
                }
        for (qsizetype i = 0; i < shown_.size(); ++i)
            if (const QPointF p = sign(s_.state().points[i]); shown_[i])
                add(p, p, z_.marker);
        std::sort(index_.begin(), index_.end());
    }

    // loose: only thin lines may be covered, but no texts, points or other numbers
    bool isFree(const QRectF &r, bool loose = false) const
    {
        if (++work_ > kMaxWork + (loose ? kMoreWork : 0))
            return false;
        const double m = margin_;
        const QRectF big(r.left() - m, r.top() - m, r.width() + 2 * m, r.height() + 2 * m);
        bool ok = true;
        grid_.cellsOf(big.adjusted(-z_.marker, -z_.marker, z_.marker, z_.marker), [&](Grid::Key k) {
            for (auto it = std::lower_bound(index_.begin(), index_.end(), std::pair(k, 0)); it != index_.end() && it->first == k; ++it, ++work_)
                if (const Seg &o = segs_[size_t(it->second)]; !(loose && o.line) && hits(r, o, m)) {
                    ok = false;
                    return true;
                }
            if (const auto b = boxes_.find(k); b != boxes_.end())
                for (const QRectF &o : b->second)
                    if (big.left() < o.right() && o.left() < big.right() && big.top() < o.bottom() && o.top() < big.bottom()) {
                        ok = false;
                        return true;
                    }
            if (const auto l = leaders_.find(k); !loose && l != leaders_.end())
                for (const Seg &o : l->second)
                    if (hits(r, o, m)) {
                        ok = false;
                        return true;
                    }
            return false;
        });
        return ok;
    }

    // A leader must not cross another label
    bool leaderFree(const Seg &s) const
    {
        bool ok = true;
        grid_.cellsOf(s, margin_, [&](Grid::Key k) {
            if (const auto b = boxes_.find(k); ok && b != boxes_.end())
                for (const QRectF &o : b->second)
                    ok = ok && !hits(o, s, margin_ / 2);
        });
        return ok;
    }

    bool tryAt(QPointF center, QPointF p, PlacedLabel &l, bool loose = false) const
    {
        l.box.moveCenter(center);
        if (!isFree(l.box, loose))
            return false;
        l.to = {std::clamp(p.x(), l.box.left(), l.box.right()), std::clamp(p.y(), l.box.top(), l.box.bottom())};
        const QPointF d = l.to - p;
        const double len = std::hypot(d.x(), d.y());
        l.leader = len > z_.marker + z_.height * 1.1;
        l.from = p;
        if (!l.leader)
            return true;
        const double y = l.box.top() - std::min(z_.height * 0.15, margin_ * 0.6); // within the free margin
        const bool left = p.x() < center.x();
        l.to = {left ? l.box.left() : l.box.right(), y};
        l.end = {left ? l.box.right() : l.box.left(), y};
        const QPointF e = l.to - p;
        const double n = std::hypot(e.x(), e.y());
        l.from = n > 0 ? p + e * (z_.marker / n) : p;
        const Seg s{l.from, l.to, 0};
        return !hits(l.box, s, 0) && leaderFree(s); // never through its own text either
    }

    PlacedLabel place(const SurveyPoint &sp)
    {
        static const QString low = QStringLiteral("gjpqy,;()_/ĄĘąę");
        const double h = z_.height;
        PlacedLabel l;
        l.descent = std::any_of(sp.nr.begin(), sp.nr.end(), [](QChar c) { return low.contains(c); }) ? h * 0.3 : 0;
        l.box = QRectF(0, 0, cadTextWidth(sp.nr, h), h + l.descent);
        const QPointF p = sign(sp), away = file_ ? sp.shift : QPointF(); // a saved number stays where it is seen
        const QSizeF half = l.box.size() / 2;
        bool found = false;
        if (sp.moved) {
            const QPointF want = p + at(sp.label) + away;
            found = tryAt(want, p, l);
            for (int k = 1; !found && k <= 160 && work_ < kMaxWork; ++k) {
                const double r = h * 0.15 * k * (1 + k / 60.0);
                const int n = 12 + k * 2;
                for (int i = 0; !found && i < n; ++i)
                    found = tryAt(want + QPointF(std::cos(2 * M_PI * i / n), std::sin(2 * M_PI * i / n)) * r, p, l);
            }
        } else {
            // Growing rings around the point, starting at the upper right. A leader longer than
            // about 15 text heights makes a dense sketch unreadable, so the search ends there.
            for (int k = 0; !found && k <= 26 && work_ < kMaxWork; ++k) {
                const double r = z_.marker + margin_ * 1.1 + h * 0.3 * k * (1 + k / 30.0);
                const int n = 24 + (k / 4) * 8;
                for (int i = 0; !found && i < n; ++i) {
                    const double a = M_PI / 4 + (i % 2 ? -1 : 1) * double((i + 1) / 2) * 2 * M_PI / n;
                    const double cs = std::cos(a), sn = std::sin(a);
                    const double t = std::min(half.width() / std::max(std::abs(cs), 1e-9), half.height() / std::max(std::abs(sn), 1e-9));
                    found = tryAt(p + QPointF(cs, sn) * (r * 1.02 / std::max(std::abs(cs), std::abs(sn)) + t), p, l);
                }
            }
        }
        if (!found) { // the closest place, even on a line: the user moves it by hand if need be
            l.forced = true;
            const QPointF start = sp.moved ? p + at(sp.label) + away : p;
            for (int k = sp.moved ? 0 : 1; !found && k <= 14 && work_ < kMaxWork + kMoreWork; ++k)
                for (int i = 0; !found && i < 16; ++i) {
                    const double a = M_PI / 4 + (i % 2 ? -1 : 1) * double((i + 1) / 2) * M_PI / 8, cs = std::cos(a), sn = std::sin(a);
                    const double t = sp.moved ? 0 : std::min(half.width() / std::max(std::abs(cs), 1e-9), half.height() / std::max(std::abs(sn), 1e-9)) + z_.marker + margin_;
                    found = tryAt(start + QPointF(cs, sn) * (t + h * 0.4 * (sp.moved ? k : k - 1)), p, l, true);
                }
        }
        if (!found) {
            l.leader = false;
            l.box.moveCenter(p + (sp.moved ? at(sp.label) + away : QPointF(half.width() + z_.marker * 2, half.height() + z_.marker * 2)));
        }
        l.leader = l.leader && !sp.noLeader;
        grid_.cellsOf(l.box, [&](Grid::Key k) {
            boxes_[k].push_back(l.box);
            return false;
        });
        if (l.leader) {
            const Seg s{l.from, l.to, 0};
            const Seg under{l.to, l.end, 0};
            for (const Seg &g : {s, under})
                grid_.cellsOf(g, 0, [&](Grid::Key k) { leaders_[k].push_back(g); });
        }
        return l;
    }
};

} // namespace

QVector<PlacedLabel> layoutLabels(const Session &s, int scale, double mm, bool fileSpace) { return Layout(s, scale, mm, fileSpace).run(); }
