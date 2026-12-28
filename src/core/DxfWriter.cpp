#include "DxfWriter.h"
#include "DxfReader.h"
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

QByteArray real(double v)
{
    QByteArray s = QByteArray::number(v, 'f', 8);
    while (s.endsWith('0') && !s.endsWith(".0"))
        s.chop(1);
    return s;
}

class Out {
public:
    Out(const Drawing &d, QByteArray eol, quint64 next)
        : modern(d.version >= QLatin1String("AC1012")), utf8(d.utf8), eol_(std::move(eol)), next_(next) {}
    QByteArray buf;
    bool modern, utf8;

    void g(int code, const QByteArray &v) { buf += QByteArray::number(code).rightJustified(3) + eol_ + v + eol_; }
    void g(int code, double v) { g(code, real(v)); }
    void i(int code, int v) { g(code, QByteArray::number(v)); }
    void handle() { g(5, QByteArray::number(next_++, 16).toUpper()); }
    quint64 next() const { return next_; }
    void xyz(int c, const Vertex &v)
    {
        g(c, v.x);
        g(c + 10, v.y);
        g(c + 20, v.z);
    }
    QByteArray text(const QString &s) const
    {
        if (utf8)
            return s.toUtf8();
        QByteArray o;
        for (const QChar ch : s)
            o += ch.unicode() < 0x80 ? QByteArray(1, char(ch.unicode()))
                                     : "\\U+" + QByteArray::number(ch.unicode(), 16).toUpper().rightJustified(4, '0');
        return o;
    }
    // aci: colour of the object, 256 = that of its layer
    // weight: line width in 1/100 mm, -1 = that of the layer, -3 = default
    void head(const char *type, const QString &layer, const QByteArray &owner, const char *sub, int aci = 256, int weight = -1, const QByteArray &lineType = {})
    {
        g(0, QByteArray(type));
        if (modern) {
            handle();
            if (!owner.isEmpty())
                g(330, owner);
            g(100, QByteArray("AcDbEntity"));
        }
        g(8, text(layer));
        if (!lineType.isEmpty())
            g(6, lineType);
        if (aci != 256)
            i(62, aci);
        if (weight != -1)
            i(370, weight);
        if (modern && *sub)
            g(100, QByteArray(sub));
    }

private:
    QByteArray eol_;
    quint64 next_;
};

int nearestAci(QRgb c)
{
    int best = 7, dist = 1 << 30;
    for (int i = 1; i < 250; ++i) {
        const QRgb q = aciColor(i);
        const int r = qRed(q) - qRed(c), g = qGreen(q) - qGreen(c), b = qBlue(q) - qBlue(c);
        if (const int d = r * r + g * g + b * b; d < dist) {
            dist = d;
            best = i;
        }
    }
    return best;
}

struct Edit {
    qsizetype pos, len;
    QByteArray ins;
};

// Finds the byte ranges of entities and layer records to leave out.
class Stripper {
public:
    Stripper(const Drawing &d, const QVector<DxfToken> &t, const ExportOptions &o) : d_(d), t_(t)
    {
        for (const QString &n : o.onlyLayers)
            only_.insert(n.toUpper());
        for (const QString &n : o.removeLayers)
            remove_.insert(n.toUpper());
        // Layers that the appended objects need
        for (const AddedLayer &l : o.lines)
            used_.insert(l.name.toUpper());
        for (const SurveyPoint &p : o.points)
            used_.insert((p.layer.isEmpty() ? o.pointLayer : p.layer).toUpper());
        for (const ExportText &x : o.texts)
            used_.insert(x.layer.toUpper());
    }

    QVector<Edit> run()
    {
        if (remove_.isEmpty() && only_.isEmpty())
            return {};
        entities();
        records();
        return edits_;
    }

private:
    const Drawing &d_;
    const QVector<DxfToken> &t_;
    QSet<QString> only_, remove_, used_;
    QVector<Edit> edits_;

    QByteArray val(qsizetype i) const { return tokenValue(d_.raw, t_[i]); }
    QString name(qsizetype i) const { return decodeDxfText(val(i), d_.utf8, d_.codepage).toUpper(); }
    qsizetype next(qsizetype i) const // the following group code 0
    {
        for (++i; i < t_.size() && t_[i].code != 0;)
            ++i;
        return i;
    }
    void cut(qsizetype a, qsizetype b) { edits_.push_back({t_[a].pos, t_[b].pos - t_[a].pos, {}}); }

    void entities()
    {
        QByteArray section;
        for (qsizetype i = 0; i < t_.size();) {
            if (t_[i].code != 0) {
                ++i;
                continue;
            }
            const QByteArray type = val(i);
            const qsizetype head = next(i);
            if (type == "SECTION" && i + 1 < t_.size())
                section = val(i + 1);
            const bool inBlocks = section == "BLOCKS";
            static const QSet<QByteArray> structure{"SECTION", "ENDSEC", "EOF", "BLOCK", "ENDBLK", "SEQEND", "VIEWPORT"};
            if ((section != "ENTITIES" && !inBlocks) || structure.contains(type) || head >= t_.size()) {
                i = head;
                continue;
            }
            // Vertices and attributes go together with their owner
            qsizetype end = head;
            const QByteArray child = type == "POLYLINE" ? "VERTEX" : type == "INSERT" ? "ATTRIB" : "";
            if (!child.isEmpty()) {
                while (end < t_.size() && t_[end].code == 0 && val(end) == child)
                    end = next(end);
                if (end < t_.size() && val(end) == "SEQEND")
                    end = next(end);
            }
            if (end >= t_.size())
                return;
            QString layer = QStringLiteral("0");
            for (qsizetype k = i + 1; k < head; ++k)
                if (t_[k].code == 8) {
                    layer = name(k);
                    break;
                }
            const bool drop = remove_.contains(layer) || (!inBlocks && !only_.isEmpty() && !only_.contains(layer));
            if (drop)
                cut(i, end);
            // Attributes of a kept insert can still sit on a removed layer
            i = drop || type != "INSERT" || !only_.isEmpty() ? end : head;
        }
    }

    // A layer record goes only when nothing left in the file refers to it.
    void records()
    {
        QSet<QByteArray> handles;
        qsizetype cutAt = 0;
        QByteArray section, table, type;
        struct Rec {
            qsizetype b, e;
            QString name;
            QByteArray handle;
        };
        QVector<Rec> recs;
        for (qsizetype i = 0; i < t_.size(); ++i) {
            while (cutAt < edits_.size() && edits_[cutAt].pos + edits_[cutAt].len <= t_[i].pos)
                ++cutAt;
            if (cutAt < edits_.size() && t_[i].pos >= edits_[cutAt].pos)
                continue;
            const int c = t_[i].code;
            if (c == 0) {
                type = val(i);
                if (type == "SECTION" && i + 1 < t_.size())
                    section = val(i + 1);
                if (type == "TABLE" && i + 1 < t_.size())
                    table = val(i + 1);
                if (section == "TABLES" && table == "LAYER" && type == "LAYER") {
                    Rec r{i, next(i), {}, {}};
                    if (r.e >= t_.size())
                        return;
                    for (qsizetype k = i + 1; k < r.e; ++k) {
                        if (t_[k].code == 2)
                            r.name = name(k);
                        if (t_[k].code == 5)
                            r.handle = val(k).toUpper();
                    }
                    recs.push_back(r);
                }
            } else if (c == 8 || c == 1003) {
                used_.insert(name(i));
            } else if ((c >= 320 && c <= 369) || (c >= 390 && c <= 399) || c == 480 || c == 481 || c == 1005) {
                handles.insert(val(i).toUpper());
            }
        }
        for (const Rec &r : recs) {
            const bool wanted = only_.isEmpty() ? !remove_.contains(r.name) : only_.contains(r.name);
            if (wanted || r.name == QLatin1String("0") || r.name == QLatin1String("DEFPOINTS") || used_.contains(r.name) || handles.contains(r.handle))
                continue;
            cut(r.b, r.e);
        }
    }
};

class Joiner {
public:
    // types: names of the line types
    Joiner(const Drawing &target, const ExportJoin &j, const QByteArray &owner, Out &out, const QHash<QVector<double>, QByteArray> &types = {})
        : t_(target), j_(j), d_(*j.drawing), owner_(owner), o_(out), types_(types)
    {
    }

    QString layer(int i) const
    {
        const QString n = d_.layers[i].name + j_.suffix;
        const int same = t_.findLayer(n);
        return same >= 0 ? t_.layers[same].name : n;
    }

    void run()
    {
        const QVector<Prim> &all = d_.prims;
        for (qsizetype i = 0; i < all.size(); ++i) {
            const Prim &p = all[i];
            if (d_.isRemoved(p))
                continue;
            if (p.type == Prim::Point) {
                head("POINT", p, "AcDbPoint");
                xy(10, map(p.pts[0]));
            } else if (p.type == Prim::Text) {
                text(p);
            } else if (p.leader) {
                leader(p);
            } else if (p.hatch) {
                qsizetype e = i + 1; // all loops of one hatch follow each other
                while (e < all.size() && e < i + p.fill.size() && all[e].hatch && all[e].fill.isEmpty())
                    ++e;
                hatch(i, e);
                i = e - 1;
            } else if (p.verts.size() >= 2 && p.bulge.size() == p.verts.size()) {
                QVector<QPointF> v;
                for (const Vertex &q : p.verts)
                    v << q.p();
                polyline(p, v, p.bulge, p.closed);
            } else if (p.verts.size() == 2 && p.pts.size() == 2) {
                head("LINE", p, "AcDbLine");
                xy(10, map(p.pts[0]));
                xy(11, map(p.pts[1]));
            } else if (p.verts.isEmpty() && p.pts.size() >= 4 && p.pts.size() <= 5 && p.pts.first() == p.pts.last()) {
                head("SOLID", p, "AcDbTrace");
                const bool four = p.pts.size() == 5;
                xy(10, map(p.pts[0]));
                xy(11, map(p.pts[1]));
                xy(12, map(p.pts[four ? 3 : 2]));
                xy(13, map(p.pts[2]));
            } else if (p.pts.size() >= 2) {
                curve(p);
            }
        }
    }

private:
    const Drawing &t_;
    const ExportJoin &j_;
    const Drawing &d_;
    QByteArray owner_;
    Out &o_;
    QHash<QVector<double>, QByteArray> types_;

    static QPointF swap(QPointF p, bool on) { return on ? QPointF(p.y(), p.x()) : p; }
    QPointF fromWorld(QPointF w) const { return swap(j_.convert ? j_.convert(w) : w, j_.targetSwapped); }
    QPointF map(QPointF p) const { return fromWorld(swap(p, j_.swapped)); }
    double side() const { return j_.swapped != j_.targetSwapped ? -1 : 1; } // arcs turn the other way in mirrored axes

    void xy(int code, QPointF p) { o_.xyz(code, {p.x(), p.y(), 0}); }
    void head(const char *type, const Prim &p, const char *sub)
    {
        const QString n = layer(p.layer);
        const int same = t_.findLayer(n);
        const QRgb own = same >= 0 ? t_.layers[same].color : d_.layers[p.layer].color;
        o_.head(type, n, owner_, sub, (own & 0xffffff) == (p.color & 0xffffff) ? 256 : nearestAci(p.color),
                t_.version < QLatin1String("AC1015") ? -1 : p.mm >= 0 ? qRound(p.mm * 100) : -3, p.hatch || p.type != Prim::Path ? QByteArray() : p.dash.isEmpty() ? QByteArray("CONTINUOUS") : types_.value(p.dash));
    }

    void polyline(const Prim &p, const QVector<QPointF> &v, const QVector<double> &bulge, bool closed)
    {
        if (o_.modern) {
            head("LWPOLYLINE", p, "AcDbPolyline");
            o_.i(90, int(v.size()));
            o_.i(70, closed);
            if (p.wide > 0)
                o_.g(43, p.wide);
        } else {
            head("POLYLINE", p, "");
            o_.i(66, 1);
            o_.i(70, closed);
            if (p.wide > 0) {
                o_.g(40, p.wide);
                o_.g(41, p.wide);
            }
        }
        for (qsizetype i = 0; i < v.size(); ++i) {
            const QPointF q = map(v[i]);
            if (!o_.modern) {
                o_.g(0, QByteArray("VERTEX"));
                o_.g(8, o_.text(layer(p.layer)));
            }
            o_.g(10, q.x());
            o_.g(20, q.y());
            if (bulge.value(i) != 0)
                o_.g(42, bulge[i] * side());
        }
        if (!o_.modern) {
            o_.g(0, QByteArray("SEQEND"));
            o_.g(8, o_.text(layer(p.layer)));
        }
    }

    // Circles and arcs come back from their short chords
    void curve(const Prim &p)
    {
        const QVector<QPointF> &q = p.pts;
        const qsizetype n = q.size();
        const bool full = n > 8 && std::hypot(q[0].x() - q[n - 1].x(), q[0].y() - q[n - 1].y()) < 1e-6;
        const QPointF a = q[0], b = q[full ? n / 3 : n / 2] - a, c = q[full ? 2 * n / 3 : n - 1] - a;
        const double det = 2 * (b.x() * c.y() - b.y() * c.x());
        if (std::abs(det) > 1e-12) {
            const double bb = QPointF::dotProduct(b, b), cc = QPointF::dotProduct(c, c);
            const QPointF o((c.y() * bb - b.y() * cc) / det, (b.x() * cc - c.x() * bb) / det);
            const double rad = std::hypot(o.x(), o.y());
            const QPointF mid = a + o;
            if (std::all_of(q.cbegin(), q.cend(), [&](QPointF v) { return std::abs(std::hypot(v.x() - mid.x(), v.y() - mid.y()) - rad) < 1e-5 * (1 + rad); })) {
                if (full) {
                    head("CIRCLE", p, "AcDbCircle");
                    const QPointF m = map(mid), e = map(a) - m;
                    xy(10, m);
                    o_.g(40, std::hypot(e.x(), e.y()));
                    return;
                }
                // one bulge per half, so that arcs over 180 degrees work too
                const auto bulge = [&](QPointF u, QPointF v) {
                    const QPointF s = u - mid, e = v - mid;
                    const double turn = std::remainder(std::atan2(e.y(), e.x()) - std::atan2(s.y(), s.x()), 2 * kPi);
                    return std::tan(turn / 4);
                };
                const QPointF h = q[n / 2];
                polyline(p, {a, h, q[n - 1]}, {bulge(a, h), bulge(h, q[n - 1]), 0}, false);
                return;
            }
        }
        QVector<QPointF> v = q;
        if (full)
            v.removeLast();
        polyline(p, v, {}, full);
    }

    void text(const Prim &p)
    {
        // rows as they are seen on the screen
        const QPointF at = swap(p.pts[0], j_.swapped), dir = swap(p.dir, j_.swapped), up(-dir.y(), dir.x());
        const QStringList rows = p.text.split(u'\n');
        const double h = p.height, total = h * (1 + 1.67 * double(rows.size() - 1));
        double y = p.vAlign == 2 ? h : p.vAlign == 1 ? h - total / 2 : h - total;
        for (const QString &r : rows) {
            const QPointF base = at - up * y, a = fromWorld(base), b = fromWorld(base + dir * h);
            y += h * 1.67;
            if (r.trimmed().isEmpty())
                continue;
            head("TEXT", p, "AcDbText");
            xy(10, a);
            o_.g(40, h);
            o_.g(1, o_.text(r));
            o_.g(50, std::atan2(b.y() - a.y(), b.x() - a.x()) * 180 / kPi);
            if (p.hAlign) {
                o_.i(72, p.hAlign);
                xy(11, a);
            }
            if (o_.modern)
                o_.g(100, QByteArray("AcDbText"));
        }
    }

    void leader(const Prim &p)
    {
        if (!o_.modern) {
            polyline(p, p.pts, {}, false);
            return;
        }
        // CAD programs draw no arrow on a very short first part, so a curve starts a little further
        QVector<QPointF> v{p.pts[0]};
        const QPointF back = p.arrow.isEmpty() ? QPointF() : (p.arrow[1] + p.arrow[2]) / 2 - p.arrow[0];
        for (qsizetype i = 1; i < p.pts.size(); ++i)
            if (const QPointF q = p.pts[i] - p.pts[0]; v.size() > 1 || i + 1 == p.pts.size() || std::hypot(q.x(), q.y()) > 2.01 * std::hypot(back.x(), back.y()))
                v << p.pts[i];
        head("LEADER", p, "AcDbLeader");
        o_.g(3, QByteArray("Standard"));
        o_.i(71, !p.arrow.isEmpty());
        o_.i(72, 0);
        o_.i(73, 3);
        o_.i(74, 0);
        o_.i(75, 0);
        o_.i(76, int(v.size()));
        for (const QPointF &q : v)
            xy(10, map(q));
        if (!p.arrow.isEmpty()) {
            o_.g(1001, QByteArray("ACAD"));
            o_.g(1000, QByteArray("DSTYLE"));
            o_.g(1002, QByteArray("{"));
            o_.i(1070, 40);
            o_.g(1040, 1.0);
            o_.i(1070, 41);
            o_.g(1040, std::hypot(back.x(), back.y()));
            o_.g(1002, QByteArray("}"));
        }
    }

    void hatch(qsizetype b, qsizetype e)
    {
        const auto points = [&](const Prim &p) {
            QVector<QPointF> v;
            for (const Vertex &q : p.verts)
                v << q.p();
            return v;
        };
        if (!o_.modern) {
            for (qsizetype i = b; i < e; ++i)
                polyline(d_.prims[i], points(d_.prims[i]), d_.prims[i].bulge, true);
            return;
        }
        head("HATCH", d_.prims[b], "AcDbHatch");
        xy(10, {0, 0});
        o_.g(210, 0.0);
        o_.g(220, 0.0);
        o_.g(230, 1.0);
        o_.g(2, QByteArray("SOLID"));
        o_.i(70, 1);
        o_.i(71, 0);
        o_.i(91, int(e - b));
        for (qsizetype i = b; i < e; ++i) {
            const Prim &p = d_.prims[i];
            const QVector<QPointF> v = points(p);
            const bool arcs = std::any_of(p.bulge.cbegin(), p.bulge.cend(), [](double q) { return q != 0; });
            o_.i(92, i == b ? 3 : 2); // polyline, the first one outside
            o_.i(72, arcs);
            o_.i(73, 1);
            o_.i(93, int(v.size()));
            for (qsizetype k = 0; k < v.size(); ++k) {
                const QPointF q = map(v[k]);
                o_.g(10, q.x());
                o_.g(20, q.y());
                if (arcs)
                    o_.g(42, p.bulge[k] * side());
            }
            o_.i(97, 0);
        }
        o_.i(75, 0);
        o_.i(76, 1);
        o_.i(98, 0);
    }
};

// Changes texts in place: only the values that differ are replaced.
void editTexts(const Drawing &d, const QVector<DxfToken> &t, const QMap<int, TextEdit> &changes, const QByteArray &eol, const Out &out, QVector<Edit> &edits)
{
    const qsizetype cuts = edits.size();
    const auto pair = [&](int code, const QByteArray &v) { return QByteArray::number(code).rightJustified(3) + eol + v + eol; };
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const TextEdit &e = *it;
        const qsizetype b = d.texts.value(it.key(), -1);
        if (b < 0 || std::any_of(edits.cbegin(), edits.cbegin() + cuts, [&](const Edit &q) { return t[b].pos >= q.pos && t[b].pos < q.pos + q.len; }))
            continue; // left out together with its layer
        qsizetype end = b + 1;
        while (end < t.size() && t[end].code != 0)
            ++end;
        if (end >= t.size())
            continue;
        if (e.gone) {
            edits.push_back({t[b].pos, t[end].pos - t[b].pos, {}});
            continue;
        }
        const bool mtext = tokenValue(d.raw, t[b]).toUpper() == "MTEXT";
        QMap<int, qsizetype> at; // the last pair with a code, except the first position
        for (qsizetype i = b + 1; i < end; ++i)
            if (!at.contains(t[i].code) || t[i].code == 1)
                at[t[i].code] = i;
        const auto num = [&](int code, double def = 0) { return at.contains(code) ? tokenValue(d.raw, t[at[code]]).toDouble() : def; };
        const auto put = [&](qsizetype i, const QByteArray &v) { edits.push_back({t[i].val, t[i].len, v}); };
        const auto drop = [&](int code) {
            if (at.contains(code))
                edits.push_back({t[at[code]].pos, t[at[code] + 1].pos - t[at[code]].pos, {}});
        };
        if (!e.text.isNull() && at.contains(1)) {
            QString s = e.text;
            if (mtext) {
                s.replace(u'\\', QLatin1String("\\\\")).replace(u'{', QLatin1String("\\{")).replace(u'}', QLatin1String("\\}")).replace(u'\n', QLatin1String("\\P"));
                for (qsizetype i = b + 1; i < end; ++i)
                    if (t[i].code == 3)
                        edits.push_back({t[i].pos, t[i + 1].pos - t[i].pos, {}});
            } else {
                s.replace(u'\n', u' ');
            }
            put(at[1], out.text(s));
        }
        if (e.scale != 1 && at.contains(40)) {
            put(at[40], real(num(40) * e.scale));
            // Formatted texts can carry heights of their own, e.g. \\H2.5;
            static const QRegularExpression own(QStringLiteral("\\\\H([0-9.]+);"));
            for (qsizetype i = b + 1; mtext && e.text.isNull() && i < end; ++i) {
                if (t[i].code != 1 && t[i].code != 3)
                    continue;
                const QString was = QString::fromLatin1(tokenValue(d.raw, t[i]));
                QString now;
                qsizetype from = 0;
                for (auto m = own.globalMatch(was); m.hasNext();) {
                    const auto h = m.next();
                    now += was.mid(from, h.capturedStart(1) - from) + QString::fromLatin1(real(h.captured(1).toDouble() * e.scale));
                    from = h.capturedEnd(1);
                }
                if (from)
                    put(i, (now + was.mid(from)).toLatin1());
            }
        }
        // The file stores a mirrored system when the text faces down
        const double side = !mtext && num(230, 1) < 0 ? -1 : 1, turn = e.angle * side;
        const QPointF by(e.by.x() * side, e.by.y());
        QPointF p(num(10), num(20)), q(num(11), num(21));
        const bool second = !mtext && at.contains(11) && at.contains(21);
        if (turn != 0) {
            const double a = turn * kPi / 180, c = std::cos(a), s = std::sin(a);
            const auto rotated = [&](QPointF v) { return QPointF(v.x() * c - v.y() * s, v.x() * s + v.y() * c); };
            QByteArray more;
            if (mtext) {
                QPointF dir = at.contains(11) ? q : QPointF(std::cos(num(50) * kPi / 180), std::sin(num(50) * kPi / 180));
                dir = rotated(dir);
                for (const int code : {11, 21, 31, 50})
                    drop(code);
                more = pair(11, real(dir.x())) + pair(21, real(dir.y())) + pair(31, real(0));
            } else {
                // aligned texts turn around their second point
                if (second && (num(72) != 0 || num(73) != 0 || num(74) != 0))
                    p = q + rotated(p - q);
                if (at.contains(50))
                    put(at[50], real(num(50) + turn));
                else
                    more = pair(50, real(turn));
            }
            if (!more.isEmpty() && at.contains(40))
                edits.push_back({t[at[40] + 1].pos, 0, more});
        }
        if (turn != 0 || !by.isNull()) {
            if (at.contains(10) && at.contains(20)) {
                put(at[10], real(p.x() + by.x()));
                put(at[20], real(p.y() + by.y()));
            }
            if (second && !by.isNull()) {
                put(at[11], real(q.x() + by.x()));
                put(at[21], real(q.y() + by.y()));
            }
        }
    }
}

} // namespace

QByteArray appendToDxf(const Drawing &d, const ExportOptions &o)
{
    const QByteArray &raw = d.raw;
    const QVector<DxfToken> t = tokenizeDxf(raw);
    Stripper strip(d, t, o);
    const auto is = [&](qsizetype i, int code, const char *v) { return t[i].code == code && tokenValue(raw, t[i]) == v; };

    // Places in the file that get modified
    qsizetype entEnd = -1, layerEnd = -1, typeEnd = -1, seed = -1;
    QByteArray layerTable, typeTable, modelSpace, section, table, recType, recHandle;
    QVector<std::pair<int, QByteArray>> layerExtras; // plot style and material: same as layer 0
    QVector<std::pair<int, QByteArray>> cur;
    bool curIsZero = false;
    quint64 maxHandle = 0x100;
    for (qsizetype i = 0; i < t.size(); ++i) {
        const int c = t[i].code;
        if (c == 5 || c == 105) {
            bool ok = false;
            const quint64 h = tokenValue(raw, t[i]).toULongLong(&ok, 16);
            if (ok && !(i > 0 && t[i - 1].code == 9)) // $HANDSEED is handled separately
                maxHandle = std::max(maxHandle, h);
        }
        if (is(i, 9, "$HANDSEED") && i + 1 < t.size()) {
            seed = i + 1;
            bool ok = false;
            const quint64 h = tokenValue(raw, t[seed]).toULongLong(&ok, 16);
            if (ok && h > 0)
                maxHandle = std::max(maxHandle, h - 1);
        }
        if (c == 0) {
            if (recType == "LAYER" && curIsZero)
                layerExtras = cur;
            cur.clear();
            curIsZero = false;
            recHandle.clear();
            recType = tokenValue(raw, t[i]);
            if (recType == "SECTION" && i + 1 < t.size())
                section = tokenValue(raw, t[i + 1]);
            else if (recType == "TABLE" && i + 1 < t.size())
                table = tokenValue(raw, t[i + 1]);
            else if (recType == "ENDTAB" && section == "TABLES" && table == "LAYER")
                layerEnd = i;
            else if (recType == "ENDTAB" && section == "TABLES" && table == "LTYPE")
                typeEnd = i;
            else if (recType == "ENDSEC" && section == "ENTITIES")
                entEnd = i;
        } else if (section == "TABLES") {
            const QByteArray v = tokenValue(raw, t[i]);
            if (c == 5)
                recHandle = v;
            if (recType == "TABLE" && table == "LAYER" && c == 5)
                layerTable = v;
            if (recType == "TABLE" && table == "LTYPE" && c == 5)
                typeTable = v;
            if (recType == "BLOCK_RECORD" && c == 2 && v.toUpper() == "*MODEL_SPACE")
                modelSpace = recHandle;
            if (recType == "LAYER") {
                if (c == 2 && v == "0")
                    curIsZero = true;
                if (c == 370 || c == 390 || c == 347)
                    cur.push_back({c, v});
            }
        }
    }
    if (entEnd < 0)
        throw DxfError(QStringLiteral("Plik DXF jest niekompletny (brak końca sekcji ENTITIES)."));

    const qsizetype nl = raw.indexOf('\n');
    const QByteArray eol = nl > 0 && raw[nl - 1] == '\r' ? "\r\n" : "\n";
    Out typeRecords(d, eol, maxHandle + 1);
    QHash<QVector<double>, QByteArray> types;
    int typeNo = 0;
    if (o.join.drawing && typeEnd >= 0)
        for (const Prim &p : o.join.drawing->prims) {
            if (p.dash.isEmpty() || p.hatch || types.contains(p.dash))
                continue;
            QByteArray name;
            do
                name = "GEOSZKIC_" + QByteArray::number(++typeNo);
            while (raw.contains(name));
            types.insert(p.dash, name);
            Out &w = typeRecords;
            w.g(0, QByteArray("LTYPE"));
            if (w.modern) {
                w.handle();
                if (!typeTable.isEmpty())
                    w.g(330, typeTable);
                w.g(100, QByteArray("AcDbSymbolTableRecord"));
                w.g(100, QByteArray("AcDbLinetypeTableRecord"));
            }
            w.g(2, name);
            w.i(70, 0);
            w.g(3, QByteArray());
            w.i(72, 65);
            w.i(73, int(p.dash.size()));
            double total = 0;
            for (const double v : p.dash)
                total += v / d.ltscale;
            w.g(40, total);
            for (qsizetype k = 0; k < p.dash.size(); ++k) {
                w.g(49, (k % 2 ? -1 : 1) * p.dash[k] / d.ltscale);
                if (w.modern)
                    w.i(74, 0);
            }
        }
    Out layers(d, eol, typeRecords.next());

    const auto addLayer = [&](const QString &name, QRgb color, bool visible = true) {
        layers.g(0, QByteArray("LAYER"));
        if (layers.modern) {
            layers.handle();
            if (!layerTable.isEmpty())
                layers.g(330, layerTable);
            layers.g(100, QByteArray("AcDbSymbolTableRecord"));
            layers.g(100, QByteArray("AcDbLayerTableRecord"));
        }
        layers.g(2, layers.text(name));
        layers.i(70, 0);
        layers.i(62, visible ? nearestAci(color) : -nearestAci(color));
        layers.g(6, QByteArray("CONTINUOUS"));
        if (layers.modern)
            for (const auto &[c, v] : layerExtras)
                layers.g(c, v);
    };
    if (layerEnd >= 0) {
        for (const AddedLayer &l : o.lines)
            addLayer(l.name, l.color);
        QSet<QString> known;
        for (const Layer &l : d.layers)
            known.insert(l.name.toUpper());
        for (const AddedLayer &l : o.lines)
            known.insert(l.name.toUpper());
        for (const SurveyPoint &p : o.points) {
            const QString &name = p.layer.isEmpty() ? o.pointLayer : p.layer;
            if (const QString key = name.toUpper(); !known.contains(key)) {
                known.insert(key);
                addLayer(name, o.pointColor);
            }
        }
        for (const ExportText &x : o.texts)
            if (const QString key = x.layer.toUpper(); !known.contains(key)) {
                known.insert(key);
                addLayer(x.layer, x.color);
            }
        if (o.join.drawing) {
            const Joiner names(d, o.join, {}, layers);
            for (int i = 0; i < o.join.drawing->layers.size(); ++i) {
                const Layer &l = o.join.drawing->layers[i];
                const QString name = names.layer(i);
                if (l.count && !known.contains(name.toUpper())) {
                    known.insert(name.toUpper());
                    addLayer(name, l.color, l.visible);
                }
            }
        }
    }

    Out ents(d, eol, layers.next());
    for (const AddedLayer &l : o.lines)
        for (const Segment &s : l.segs) {
            const double dx = s.b.x - s.a.x, dy = s.b.y - s.a.y, c = std::hypot(dx, dy);
            if (std::abs(s.bulge) < 1e-9 || c < 1e-9) {
                ents.head("LINE", l.name, modelSpace, "AcDbLine");
                ents.xyz(10, s.a);
                ents.xyz(11, s.b);
                continue;
            }
            const double k = (1 - s.bulge * s.bulge) / (4 * s.bulge);
            const Vertex o2{(s.a.x + s.b.x) / 2 - dy * k, (s.a.y + s.b.y) / 2 + dx * k, s.a.z};
            const auto ang = [&](const Vertex &v) {
                const double a = std::atan2(v.y - o2.y, v.x - o2.x) * 180 / kPi;
                return a < 0 ? a + 360 : a;
            };
            ents.head("ARC", l.name, modelSpace, "AcDbCircle");
            ents.xyz(10, o2);
            ents.g(40, std::hypot(s.a.x - o2.x, s.a.y - o2.y));
            if (ents.modern)
                ents.g(100, QByteArray("AcDbArc"));
            ents.g(50, ang(s.bulge > 0 ? s.a : s.b));
            ents.g(51, ang(s.bulge > 0 ? s.b : s.a));
        }
    for (qsizetype n = 0; n < o.points.size(); ++n) {
        const SurveyPoint &p = o.points[n];
        const QString &layer = p.layer.isEmpty() ? o.pointLayer : p.layer;
        const ExportLabel *l = n < o.labels.size() ? &o.labels[n] : nullptr;
        ents.head("POINT", layer, modelSpace, "AcDbPoint");
        ents.xyz(10, p.v);
        ents.head("TEXT", layer, modelSpace, "AcDbText");
        const Vertex pos{l ? l->at.x() : p.v.x + o.textHeight * 0.5, l ? l->at.y() : p.v.y + o.textHeight * 0.5, p.v.z};
        ents.xyz(10, pos);
        ents.g(40, o.textHeight);
        ents.g(1, ents.text(p.nr));
        if (l) { // text fitted to a fixed width, so a different CAD font cannot run into a line
            ents.i(72, 5);
            ents.xyz(11, {pos.x + l->width, pos.y, pos.z});
        }
        if (ents.modern)
            ents.g(100, QByteArray("AcDbText"));
        if (l && l->leader) {
            for (const auto &[from, to] : {std::pair(l->a, l->b), std::pair(l->b, l->c)}) {
                ents.head("LINE", layer, modelSpace, "AcDbLine");
                ents.xyz(10, {from.x(), from.y(), p.v.z});
                ents.xyz(11, {to.x(), to.y(), p.v.z});
            }
        }
    }

    for (const ExportText &x : o.texts) {
        ents.head("TEXT", x.layer, modelSpace, "AcDbText");
        ents.xyz(10, {x.at.x(), x.at.y(), 0});
        ents.g(40, x.height);
        ents.g(1, ents.text(x.text));
        ents.g(50, x.angle);
        if (ents.modern)
            ents.g(100, QByteArray("AcDbText"));
    }

    for (const ExportMark &m : o.marks) {
        ents.head("LINE", m.layer, modelSpace, "AcDbLine");
        ents.xyz(10, {m.a.x(), m.a.y(), 0});
        ents.xyz(11, {m.b.x(), m.b.y(), 0});
    }

    if (o.join.drawing)
        Joiner(d, o.join, modelSpace, ents, types).run();

    QVector<Edit> edits = strip.run();
    editTexts(d, t, o.edits, eol, ents, edits);
    edits.push_back({t[entEnd].pos, 0, ents.buf});
    if (typeEnd >= 0)
        edits.push_back({t[typeEnd].pos, 0, typeRecords.buf});
    if (layerEnd >= 0)
        edits.push_back({t[layerEnd].pos, 0, layers.buf});
    if (seed >= 0 && layers.modern)
        edits.push_back({t[seed].val, t[seed].len, QByteArray::number(ents.next(), 16).toUpper()});
    std::stable_sort(edits.begin(), edits.end(), [](const Edit &a, const Edit &b) { return a.pos < b.pos; });

    QByteArray out;
    out.reserve(raw.size() + ents.buf.size() + layers.buf.size() + 32);
    qsizetype at = 0;
    for (const Edit &e : edits) {
        out += QByteArrayView(raw).sliced(at, e.pos - at);
        out += e.ins;
        at = e.pos + e.len;
    }
    out += QByteArrayView(raw).sliced(at);
    return out;
}

QByteArray takeSavedPoints(const Drawing &d, QVector<SavedPoint> &out)
{
    const QVector<DxfToken> t = tokenizeDxf(d.raw);
    const auto val = [&](qsizetype i) { return tokenValue(d.raw, t[i]); };
    struct Ent {
        qsizetype b = 0, e = 0;
        QByteArray type, layer, handle;
        double x = 0, y = 0, z = 0, x2 = 0, y2 = 0, h = 0;
        int fit = 0;
        QByteArray text;
    };
    QVector<Ent> all;
    QSet<QByteArray> used; // handles that something in the file refers to
    QByteArray section;
    for (qsizetype i = 0; i < t.size(); ++i) {
        const int c = t[i].code;
        if (c != 0) {
            if ((c >= 320 && c <= 369) || (c >= 390 && c <= 399) || c == 480 || c == 481 || c == 1005)
                used.insert(val(i).toUpper());
            if (section != "ENTITIES" || all.isEmpty())
                continue;
            Ent &x = all.last();
            const QByteArray v = val(i);
            switch (c) {
            case 1: x.text = v; break;
            case 5: x.handle = v.toUpper(); break;
            case 8: x.layer = v; break;
            case 10: x.x = v.toDouble(); break;
            case 20: x.y = v.toDouble(); break;
            case 30: x.z = v.toDouble(); break;
            case 11: x.x2 = v.toDouble(); break;
            case 21: x.y2 = v.toDouble(); break;
            case 40: x.h = v.toDouble(); break;
            case 72: x.fit = v.toInt(); break;
            default: break;
            }
            continue;
        }
        const QByteArray type = val(i);
        if (section == "ENTITIES" && !all.isEmpty())
            all.last().e = i;
        if (type == "SECTION" && i + 1 < t.size())
            section = val(i + 1);
        else if (section == "ENTITIES")
        {
            all.emplace_back();
            all.last().b = all.last().e = i;
            all.last().type = type;
        }
        if (type == "ENDSEC")
            section.clear();
    }
    const auto free = [&](const Ent &x) { return x.e > x.b && (x.handle.isEmpty() || !used.contains(x.handle)); };
    const auto same = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    QVector<Edit> cuts;
    for (qsizetype i = 0; i + 1 < all.size(); ++i) {
        const Ent &p = all[i], &n = all[i + 1];
        if (p.type != "POINT" || n.type != "TEXT" || p.layer != n.layer || n.fit != 5 || n.h <= 0 || n.text.trimmed().isEmpty() || !same(n.y, n.y2) || !free(p) || !free(n))
            continue;
        SavedPoint s;
        s.point.nr = decodeDxfText(n.text, d.utf8, d.codepage);
        s.point.v = {p.x, p.y, p.z};
        s.point.layer = decodeDxfText(p.layer, d.utf8, d.codepage);
        s.at = {n.x, n.y};
        s.height = n.h;
        qsizetype last = i + 1;
        if (i + 3 < all.size()) {
            const Ent &a = all[i + 2], &b = all[i + 3];
            // from the point to the line under the number
            if (a.type == "LINE" && b.type == "LINE" && a.layer == p.layer && b.layer == p.layer && same(a.x2, b.x) && same(a.y2, b.y) && same(b.y, b.y2) && b.y < n.y && n.y - b.y < n.h * 2 && free(a) && free(b)) {
                s.leader = true;
                last = i + 3;
            }
        }
        cuts.push_back({t[p.b].pos, t[all[last].e].pos - t[p.b].pos, {}});
        out.push_back(s);
        i = last;
    }
    if (cuts.isEmpty())
        return {};
    QByteArray rest;
    rest.reserve(d.raw.size());
    qsizetype at = 0;
    for (const Edit &c : std::as_const(cuts)) {
        rest += QByteArrayView(d.raw).sliced(at, c.pos - at);
        at = c.pos + c.len;
    }
    rest += QByteArrayView(d.raw).sliced(at);
    return rest;
}

QString layerNameError(const Drawing &d, const QString &name)
{
    if (d.findLayer(name) >= 0)
        return QStringLiteral("Warstwa „%1” już istnieje w rysunku.").arg(name);
    return targetLayerError(d, name);
}

QString targetLayerError(const Drawing &d, const QString &name)
{
    if (d.findLayer(name) >= 0)
        return {};
    if (name.trimmed().isEmpty())
        return QStringLiteral("Podaj nazwę warstwy.");
    for (const QChar c : name)
        if (QStringLiteral("<>/\\\":;?*|=`,").contains(c) || c.unicode() < 32)
            return QStringLiteral("Nazwa warstwy zawiera niedozwolony znak: %1").arg(c);
    if (d.version < QLatin1String("AC1015")) { // old DXF versions: simple names only
        if (name.size() > 31)
            return QStringLiteral("W tej wersji DXF nazwa warstwy może mieć najwyżej 31 znaków.");
        for (const QChar c : name)
            if (!(c.unicode() < 128 && (c.isLetterOrNumber() || QStringLiteral("_-$").contains(c))))
                return QStringLiteral("W tej wersji DXF nazwa warstwy może mieć tylko litery bez polskich znaków, cyfry, _ i -.");
    }
    return {};
}

QString freeLayerName(const Drawing &d, const QVector<AddedLayer> &added, const QString &base)
{
    const auto used = [&](const QString &n) {
        return d.findLayer(n) >= 0 || std::any_of(added.begin(), added.end(), [&](const AddedLayer &l) {
                   return l.name.compare(n, Qt::CaseInsensitive) == 0;
               });
    };
    QString n = base;
    for (int i = 2; used(n); ++i)
        n = QStringLiteral("%1_%2").arg(base).arg(i);
    return n;
}
