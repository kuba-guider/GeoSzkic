#include "DxfReader.h"
#include <QFile>
#include <QHash>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr double kPi = 3.14159265358979323846;

// Pieces of an arc: 2 degrees each, and no more than 5 mm away from it, because
// whatever lies within 2 cm of a line counts as lying on it.
static int arcPieces(double sweep, double radius)
{
    const double step = std::min(kPi / 90, radius > 1 ? 2 * std::acos(1 - 0.005 / radius) : kPi / 90);
    return int(std::ceil(std::min(std::abs(sweep) / step, 2000.0)));
}
constexpr qsizetype kMaxPrims = 3'000'000;

struct Affine {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0; // x' = a x + c y + e, y' = b x + d y + f
    QPointF map(double x, double y) const { return {a * x + c * y + e, b * x + d * y + f}; }
    QPointF vec(double x, double y) const { return {a * x + c * y, b * x + d * y}; }
    double det() const { return a * d - b * c; }
    // applies `in` first, then `this`
    Affine after(const Affine &in) const
    {
        const QPointF o = map(in.e, in.f), u = vec(in.a, in.b), v = vec(in.c, in.d);
        return {u.x(), u.y(), v.x(), v.y(), o.x(), o.y()};
    }
};

// Windows-1250, characters 0x80-0xFF
const char16_t kCp1250[] =
    u"\u20AC\uFFFD\u201A\uFFFD\u201E\u2026\u2020\u2021\uFFFD\u2030\u0160\u2039\u015A\u0164\u017D\u0179"
    u"\uFFFD\u2018\u2019\u201C\u201D\u2022\u2013\u2014\uFFFD\u2122\u0161\u203A\u015B\u0165\u017E\u017A"
    u"\u00A0\u02C7\u02D8\u0141\u00A4\u0104\u00A6\u00A7\u00A8\u00A9\u015E\u00AB\u00AC\u00AD\u00AE\u017B"
    u"\u00B0\u00B1\u02DB\u0142\u00B4\u00B5\u00B6\u00B7\u00B8\u0105\u015F\u00BB\u013D\u02DD\u013E\u017C"
    u"\u0154\u00C1\u00C2\u0102\u00C4\u0139\u0106\u00C7\u010C\u00C9\u0118\u00CB\u011A\u00CD\u00CE\u010E"
    u"\u0110\u0143\u0147\u00D3\u00D4\u0150\u00D6\u00D7\u0158\u016E\u00DA\u0170\u00DC\u00DD\u0162\u00DF"
    u"\u0155\u00E1\u00E2\u0103\u00E4\u013A\u0107\u00E7\u010D\u00E9\u0119\u00EB\u011B\u00ED\u00EE\u010F"
    u"\u0111\u0144\u0148\u00F3\u00F4\u0151\u00F6\u00F7\u0159\u016F\u00FA\u0171\u00FC\u00FD\u0163\u02D9";

struct Ent {
    QByteArray type;
    qsizetype b = 0, e = 0; // token range, b points at group code 0
};

struct Block {
    qsizetype b = 0, e = 0;
    double x = 0, y = 0;
};

// The part of a dimension style that leaders use; DXF codes of the DIMSTYLE table
struct DimStyle {
    double scale = 1, arrow = 0.18, gap = 0.09; // 40, 41, 147
    int above = 0, color = 0;                    // 77, 176
    QByteArray block;                            // 341, handle of the arrow block
    void set(int code, const QByteArray &v)
    {
        switch (code) {
        case 40: scale = v.toDouble(); break;
        case 41: arrow = v.toDouble(); break;
        case 147: gap = v.toDouble(); break;
        case 77: above = v.toInt(); break;
        case 176: color = v.toInt(); break;
        case 341: block = v.toUpper(); break;
        default: break;
        }
    }
};

struct Ctx {
    Affine m;
    int layer = -1;      // layer of the insert (for block entities on layer 0)
    QRgb color = 0;
    int depth = 0;
    int via = -1;        // innermost insert, see Drawing::inserts
    double mm = -1;      // line width of the insert
    QVector<double> dash = {}; // and its line type
};

class Reader {
public:
    explicit Reader(const QByteArray &raw) : raw_(raw) { d_.raw = raw; }

    Drawing run()
    {
        if (raw_.startsWith("AutoCAD Binary DXF"))
            throw DxfError(QStringLiteral("To jest binarny DXF. Zapisz rysunek jako DXF tekstowy (ASCII)."));
        if (raw_.startsWith("AC10"))
            throw DxfError(QStringLiteral("To jest plik DWG. Zapisz rysunek jako DXF."));
        t_ = tokenizeDxf(raw_);

        // Sections
        qsizetype entB = -1, entE = -1;
        for (qsizetype i = 0; i + 1 < t_.size(); ++i) {
            if (!is(i, 0, "SECTION"))
                continue;
            const QByteArray name = val(i + 1).toUpper();
            qsizetype e = i + 2;
            while (e < t_.size() && !is(e, 0, "ENDSEC"))
                ++e;
            if (name == "HEADER")
                header(i + 2, e);
            else if (name == "TABLES")
                tables(i + 2, e);
            else if (name == "BLOCKS")
                blocks(i + 2, e);
            else if (name == "ENTITIES") {
                entB = i + 2;
                entE = e;
            }
            i = e;
        }
        if (entB < 0)
            throw DxfError(QStringLiteral("To nie jest poprawny plik DXF (brak sekcji ENTITIES)."));
        entities(entB, entE, Ctx{});
        return std::move(d_);
    }

private:
    QByteArray raw_;
    QVector<DxfToken> t_;
    Drawing d_;
    QHash<QString, Block> blocks_;
    QHash<QString, int> layerIdx_;
    QHash<QString, QVector<double>> lineTypes_; // by name in upper case
    QHash<int, QString> layerTypes_;
    QHash<QPair<int, int>, int> insertIdx_;
    QHash<QString, DimStyle> dimStyles_;
    QHash<QByteArray, QString> blockNames_; // by handle

    QByteArray val(qsizetype i) const { return tokenValue(raw_, t_[i]); }
    bool is(qsizetype i, int code, const char *v) const { return t_[i].code == code && val(i) == v; }

    QString decode(const QByteArray &b) const { return decodeDxfText(b, d_.utf8, d_.codepage); }

    void header(qsizetype b, qsizetype e)
    {
        for (qsizetype i = b; i + 1 < e; ++i) {
            if (t_[i].code != 9)
                continue;
            const QByteArray n = val(i);
            if (n == "$ACADVER") {
                d_.version = QString::fromLatin1(val(i + 1).toUpper());
                d_.utf8 = d_.version >= QLatin1String("AC1021");
            } else if (n == "$DWGCODEPAGE") {
                d_.codepage = val(i + 1).toUpper();
            } else if (n == "$LTSCALE" && number(i + 1) > 0) {
                d_.ltscale = number(i + 1);
            }
        }
    }

    int layerId(const QString &name)
    {
        const QString key = name.toUpper();
        if (const auto it = layerIdx_.constFind(key); it != layerIdx_.cend())
            return *it;
        Layer l;
        l.name = name;
        d_.layers.push_back(l);
        layerIdx_.insert(key, int(d_.layers.size()) - 1);
        return int(d_.layers.size()) - 1;
    }

    void tables(qsizetype b, qsizetype e)
    {
        for (qsizetype i = b; i < e; ++i) {
            if (is(i, 0, "DIMSTYLE")) {
                const Ent x = entAt(i, e);
                DimStyle s;
                for (qsizetype k = x.b + 1; k < x.e; ++k)
                    s.set(t_[k].code, val(k));
                dimStyles_.insert(decode(str(x, 2)).toUpper(), s);
                i = x.e - 1;
                continue;
            }
            if (is(i, 0, "LTYPE")) {
                const Ent x = entAt(i, e);
                QVector<double> parts;
                for (qsizetype k = x.b + 1; k < x.e; ++k)
                    if (t_[k].code == 49)
                        parts.push_back(number(k));
                lineTypes_.insert(decode(str(x, 2)).toUpper(), dashes(parts));
                i = x.e - 1;
                continue;
            }
            if (is(i, 0, "BLOCK_RECORD")) {
                const Ent x = entAt(i, e);
                blockNames_.insert(str(x, 5).toUpper(), decode(str(x, 2)).toUpper());
                i = x.e - 1;
                continue;
            }
            if (!is(i, 0, "LAYER"))
                continue;
            const Ent x = entAt(i, e);
            const int id = layerId(decode(str(x, 2)));
            const int c = integer(x, 62, 7);
            const int tc = integer(x, 420, -1);
            Layer &l = d_.layers[id];
            l.color = tc >= 0 ? (0xff000000u | unsigned(tc)) : aciColor(std::abs(c));
            l.visible = c >= 0 && !(integer(x, 70, 0) & 1);
            layerTypes_.insert(id, decode(str(x, 6)).toUpper());
            if (const int w = integer(x, 370, -3); w >= 0)
                l.mm = w / 100.0;
            i = x.e - 1;
        }
    }

    // Dashes are positive and gaps negative; neighbours of one kind are joined and a dash goes first.
    // Letters and symbols between the dashes are left out.
    static QVector<double> dashes(QVector<double> parts)
    {
        const auto gap = [](double v) { return v < 0; };
        if (std::none_of(parts.cbegin(), parts.cend(), gap) || std::all_of(parts.cbegin(), parts.cend(), gap))
            return {};
        while (gap(parts.first()) || !gap(parts.last())) // turn it round to begin right after a gap
            parts.push_back(parts.takeFirst());
        QVector<double> r;
        bool last = true;
        for (const double v : std::as_const(parts)) {
            if (!r.isEmpty() && gap(v) == last)
                r.last() += std::abs(v);
            else
                r.push_back(std::abs(v));
            last = gap(v);
        }
        return r;
    }

    void blocks(qsizetype b, qsizetype e)
    {
        for (qsizetype i = b; i < e; ++i) {
            if (!is(i, 0, "BLOCK"))
                continue;
            const Ent h = entAt(i, e);
            Block bl;
            bl.x = num(h, 10);
            bl.y = num(h, 20);
            bl.b = h.e;
            qsizetype j = h.e;
            while (j < e && !is(j, 0, "ENDBLK"))
                ++j;
            bl.e = j;
            blocks_.insert(decode(str(h, 2)).toUpper(), bl);
            i = j;
        }
    }

    Ent entAt(qsizetype i, qsizetype end) const
    {
        Ent x{val(i).toUpper(), i, i + 1};
        while (x.e < end && t_[x.e].code != 0)
            ++x.e;
        return x;
    }
    qsizetype find(const Ent &x, int code) const
    {
        for (qsizetype i = x.b + 1; i < x.e; ++i)
            if (t_[i].code == code)
                return i;
        return -1;
    }
    double number(qsizetype i) const
    {
        bool ok = false;
        const double v = val(i).toDouble(&ok);
        return ok && std::isfinite(v) ? v : 0.0;
    }
    double num(const Ent &x, int code, double def = 0) const
    {
        const qsizetype i = find(x, code);
        return i < 0 ? def : number(i);
    }
    int integer(const Ent &x, int code, int def) const
    {
        const qsizetype i = find(x, code);
        if (i < 0)
            return def;
        bool ok = false;
        const int v = val(i).toInt(&ok);
        return ok ? v : def;
    }
    QByteArray str(const Ent &x, int code) const
    {
        const qsizetype i = find(x, code);
        return i < 0 ? QByteArray() : val(i);
    }

    Prim base(const Ent &x, const Ctx &c)
    {
        Prim p;
        p.via = c.via;
        const QByteArray ln = str(x, 8);
        p.layer = c.layer >= 0 && (ln == "0" || ln.isEmpty()) ? c.layer : layerId(ln.isEmpty() ? QStringLiteral("0") : decode(ln));
        const int ci = integer(x, 62, 256);
        const int tc = integer(x, 420, -1);
        if (tc >= 0)
            p.color = 0xff000000u | unsigned(tc);
        else if (ci == 0 && c.depth > 0)
            p.color = c.color;
        else if (ci <= 0 || ci >= 256)
            p.color = d_.layers[p.layer].color;
        else
            p.color = aciColor(ci);
        const int w = integer(x, 370, -1); // -1 by layer, -2 by block, -3 default
        QString type = decode(str(x, 6)).toUpper();
        if (type.isEmpty() || type == QLatin1String("BYLAYER"))
            type = layerTypes_.value(p.layer);
        if (type == QLatin1String("BYBLOCK")) {
            p.dash = c.dash;
        } else if (const auto it = lineTypes_.constFind(type); it != lineTypes_.cend()) {
            p.dash = *it;
            if (const double k = d_.ltscale * std::max(0.0, num(x, 48, 1)); k > 0 && k != 1)
                for (double &v : p.dash)
                    v *= k;
        }
        p.mm = w >= 0 ? w / 100.0 : w == -3 ? -1 : w == -2 && c.depth > 0 ? c.mm : d_.layers[p.layer].mm;
        return p;
    }

    void add(Prim p)
    {
        if (d_.prims.size() >= kMaxPrims)
            throw DxfError(QStringLiteral("Rysunek jest za duży (ponad 3 miliony obiektów)."));
        const QVector<QPointF> &q = p.pts;
        if (q.isEmpty())
            return;
        double x0 = q[0].x(), x1 = x0, y0 = q[0].y(), y1 = y0;
        const auto grow = [&](const QVector<QPointF> &part) {
            for (const QPointF &v : part) {
                x0 = std::min(x0, v.x());
                x1 = std::max(x1, v.x());
                y0 = std::min(y0, v.y());
                y1 = std::max(y1, v.y());
            }
        };
        grow(p.pts);
        grow(p.arrow);
        for (const QVector<QPointF> &loop : std::as_const(p.fill))
            grow(loop);
        p.box = QRectF(x0, y0, x1 - x0, y1 - y0);
        ++d_.layers[p.layer].count;
        d_.prims.push_back(std::move(p));
    }

    int insertId(int parent, int layer)
    {
        const auto key = qMakePair(parent, layer);
        if (const auto it = insertIdx_.constFind(key); it != insertIdx_.cend())
            return *it;
        d_.inserts.push_back({parent, layer});
        const int id = int(d_.inserts.size()) - 1;
        insertIdx_.insert(key, id);
        return id;
    }

    static Vertex vert(const Affine &m, double x, double y, double z)
    {
        const QPointF q = m.map(x, y);
        return {q.x(), q.y(), z};
    }

    static void ellipseArc(Prim &p, const Affine &m, double cx, double cy, QPointF u, QPointF v, double a0, double a1)
    {
        const int n = std::clamp(arcPieces(a1 - a0, std::max(std::hypot(u.x(), u.y()), std::hypot(v.x(), v.y()))), 4, 2000);
        for (int i = 0; i <= n; ++i) {
            const double t = a0 + (a1 - a0) * i / n;
            p.pts.push_back(m.map(cx + u.x() * std::cos(t) + v.x() * std::sin(t), cy + u.y() * std::cos(t) + v.y() * std::sin(t)));
        }
    }

    void finishPolyline(Prim &p, const Ctx &c)
    {
        if (buildPolyline(p, c))
            add(std::move(p));
    }

    bool buildPolyline(Prim &p, const Ctx &c)
    {
        if (p.verts.size() < 2)
            return false;
        const auto near = [](const Vertex &a, const Vertex &b) { return std::hypot(a.x - b.x, a.y - b.y) < 0.0005; };
        // A repeated last vertex means the polyline is closed
        if (p.verts.size() > 3 && near(p.verts.first(), p.verts.last())) {
            p.verts.removeLast();
            p.bulge.removeLast();
            p.closed = true;
        }
        p.polyline = c.depth == 0;
        const qsizetype n = p.verts.size();
        p.pts.push_back(p.verts[0].p());
        for (qsizetype i = 0; i < (p.closed ? n : n - 1); ++i)
            flattenBulge(p.verts[i].p(), p.verts[(i + 1) % n].p(), p.bulge[i], p.pts);
        return true;
    }

    static QString cleanText(QString s)
    {
        s.replace(QLatin1String("%%c"), QStringLiteral("Ø"), Qt::CaseInsensitive);
        s.replace(QLatin1String("%%d"), QStringLiteral("°"), Qt::CaseInsensitive);
        s.replace(QLatin1String("%%p"), QStringLiteral("±"), Qt::CaseInsensitive);
        s.remove(QLatin1String("%%u"), Qt::CaseInsensitive);
        s.remove(QLatin1String("%%o"), Qt::CaseInsensitive);
        return s;
    }

    static QString cleanMText(const QString &s)
    {
        QString o;
        for (qsizetype i = 0; i < s.size(); ++i) {
            const QChar ch = s[i];
            if (ch == u'{' || ch == u'}')
                continue;
            if (ch != u'\\' || i + 1 >= s.size()) {
                o += ch;
                continue;
            }
            const QChar k = s[++i];
            if (k == u'P' || k == u'X')
                o += u'\n';
            else if (k == u'~')
                o += u' ';
            else if (k == u'\\' || k == u'{' || k == u'}')
                o += k;
            else if (QStringLiteral("LlOoKkN").contains(k))
                continue;
            else if (k == u'S') {
                for (++i; i < s.size() && s[i] != u';'; ++i)
                    o += s[i] == u'^' || s[i] == u'#' ? QChar(u'/') : s[i];
            } else { // \f...; \H...; \C...; and similar
                while (i < s.size() && s[i] != u';')
                    ++i;
            }
        }
        return cleanText(o);
    }

    void entities(qsizetype b, qsizetype e, const Ctx &ctx)
    {
        int attribVia = ctx.via; // attributes belong to the insert before them
        for (qsizetype i = b; i < e;) {
            if (t_[i].code != 0) {
                ++i;
                continue;
            }
            const Ent x = entAt(i, e);
            i = x.e;
            if (x.type == "POLYLINE") {
                i = polyline(x, e, ctx);
                continue;
            }
            if (integer(x, 67, 0) == 1 || integer(x, 60, 0) == 1) // paper space / invisible
                continue;
            if (x.type == "INSERT")
                attribVia = insertId(ctx.via, base(x, ctx).layer);
            if (x.type == "ATTRIB") {
                Ctx c = ctx;
                c.via = attribVia;
                entity(x, c);
                continue;
            }
            entity(x, ctx);
        }
    }

    // Mirrored object coordinate system (extrusion Z = -1)
    Affine ocs(const Ent &x, const Ctx &c) const
    {
        return num(x, 230, 1) < 0 ? c.m.after(Affine{-1, 0, 0, 1, 0, 0}) : c.m;
    }

    qsizetype polyline(const Ent &x, qsizetype end, const Ctx &c)
    {
        const int fl = integer(x, 70, 0);
        const bool skip = integer(x, 67, 0) == 1 || integer(x, 60, 0) == 1;
        const bool mesh = fl & (16 | 64);
        const Affine m = (fl & 8) ? c.m : ocs(x, c);
        const double sign = m.det() < 0 ? -1 : 1;
        Prim p;
        if (!skip && !mesh)
            p = base(x, c);
        p.closed = fl & 1;
        const double elev = num(x, 30);
        Width wide;
        qsizetype i = x.e;
        while (i < end) {
            const Ent v = entAt(i, end);
            if (v.type != "VERTEX") {
                if (v.type == "SEQEND")
                    i = v.e;
                break;
            }
            i = v.e;
            if (integer(v, 70, 0) & 16) // spline control point
                continue;
            p.verts.push_back(vert(m, num(v, 10), num(v, 20), (fl & 8) ? num(v, 30) : elev));
            p.bulge.push_back((fl & 8) ? 0 : sign * num(v, 42));
            wide.add(num(v, 40, num(x, 40)));
            wide.add(num(v, 41, num(x, 41)));
        }
        p.wide = wide.on(m);
        if (mesh)
            ++d_.skipped[QStringLiteral("POLYLINE (siatka)")];
        else if (!skip)
            finishPolyline(p, c);
        return i;
    }

    // Width of a polyline that is equally wide everywhere
    struct Width {
        double w = -1;
        bool same = true;
        void add(double v)
        {
            same = same && (w < 0 || std::abs(v - w) < 1e-9);
            w = v;
        }
        double on(const Affine &m) const { return same && w > 0 ? w * std::sqrt(std::abs(m.det())) : 0; }
    };

    void entity(const Ent &x, const Ctx &c)
    {
        const QByteArray &t = x.type;
        if (t == "SEQEND" || t == "ATTDEF" || t == "VIEWPORT" || t == "VERTEX")
            return;
        if (t == "LINE") {
            Prim p = base(x, c);
            p.verts = {vert(c.m, num(x, 10), num(x, 20), num(x, 30)), vert(c.m, num(x, 11), num(x, 21), num(x, 31))};
            p.pts = {p.verts[0].p(), p.verts[1].p()};
            add(std::move(p));
        } else if (t == "LWPOLYLINE") {
            Prim p = base(x, c);
            const Affine m = ocs(x, c);
            const double sign = m.det() < 0 ? -1 : 1, z = num(x, 38);
            p.closed = integer(x, 70, 0) & 1;
            double px = 0;
            Width wide;
            for (qsizetype i = x.b + 1; i < x.e; ++i) {
                if (t_[i].code == 43 || t_[i].code == 40 || t_[i].code == 41)
                    wide.add(number(i));
                if (t_[i].code == 10) {
                    px = number(i);
                } else if (t_[i].code == 20) {
                    p.verts.push_back(vert(m, px, number(i), z));
                    p.bulge.push_back(0);
                } else if (t_[i].code == 42 && !p.bulge.isEmpty()) {
                    p.bulge.last() = sign * number(i);
                }
            }
            p.wide = wide.on(m);
            finishPolyline(p, c);
        } else if (t == "CIRCLE" || t == "ARC") {
            Prim p = base(x, c);
            const double r = num(x, 40);
            double a0 = 0, a1 = 2 * kPi;
            if (t == "ARC") {
                a0 = num(x, 50) * kPi / 180;
                a1 = num(x, 51) * kPi / 180;
                while (a1 <= a0)
                    a1 += 2 * kPi;
            }
            ellipseArc(p, ocs(x, c), num(x, 10), num(x, 20), {r, 0}, {0, r}, a0, a1);
            if (t == "ARC")
                p.verts = {{p.pts.first().x(), p.pts.first().y(), num(x, 30)}, {p.pts.last().x(), p.pts.last().y(), num(x, 30)}};
            add(std::move(p));
        } else if (t == "ELLIPSE") {
            Prim p = base(x, c);
            const QPointF u(num(x, 11), num(x, 21));
            const double k = num(x, 40, 1) * (num(x, 230, 1) < 0 ? -1 : 1);
            double a0 = num(x, 41, 0), a1 = num(x, 42, 2 * kPi);
            if (a1 <= a0)
                a1 += 2 * kPi;
            ellipseArc(p, c.m, num(x, 10), num(x, 20), u, {-u.y() * k, u.x() * k}, a0, a1);
            add(std::move(p));
        } else if (t == "SPLINE") {
            spline(x, c);
        } else if (t == "POINT") {
            Prim p = base(x, c);
            p.type = Prim::Point;
            p.verts = {vert(c.m, num(x, 10), num(x, 20), num(x, 30))};
            p.pts = {p.verts[0].p()};
            add(std::move(p));
        } else if (t == "SOLID" || t == "TRACE" || t == "3DFACE") {
            Prim p = base(x, c);
            const Affine m = t == "3DFACE" ? c.m : ocs(x, c);
            QVector<int> order = t == "3DFACE" ? QVector<int>{0, 1, 2, 3} : QVector<int>{0, 1, 3, 2};
            for (const int k : order)
                if (find(x, 10 + k) >= 0)
                    p.pts.push_back(m.map(num(x, 10 + k), num(x, 20 + k)));
            if (!p.pts.isEmpty())
                p.pts.push_back(p.pts.first());
            add(std::move(p));
        } else if (t == "TEXT" || t == "ATTRIB") {
            if (t == "ATTRIB" && (integer(x, 70, 0) & 1))
                return;
            Prim p = base(x, c);
            p.type = Prim::Text;
            const Affine m = ocs(x, c);
            const int h = integer(x, 72, 0), v = integer(x, t == "TEXT" ? 73 : 74, 0);
            const bool second = (h || v) && find(x, 11) >= 0 && h != 3 && h != 5;
            p.pts = {second ? m.map(num(x, 11), num(x, 21)) : m.map(num(x, 10), num(x, 20))};
            p.hAlign = h == 1 || h == 4 ? 1 : h == 2 ? 2 : 0;
            p.vAlign = h == 4 || v == 2 ? 1 : v == 3 ? 2 : 0;
            p.text = cleanText(decode(str(x, 1)));
            setTextDir(p, m, num(x, 50) * kPi / 180, num(x, 40, 1));
            if (!p.text.trimmed().isEmpty())
                addText(std::move(p), x, c);
        } else if (t == "MTEXT") {
            Prim p = base(x, c);
            p.type = Prim::Text;
            QByteArray s;
            for (qsizetype i = x.b + 1; i < x.e; ++i)
                if (t_[i].code == 3 || t_[i].code == 1)
                    s += val(i);
            p.text = cleanMText(decode(s));
            p.pts = {c.m.map(num(x, 10), num(x, 20))};
            const int at = std::clamp(integer(x, 71, 1), 1, 9) - 1;
            p.hAlign = at % 3;
            p.vAlign = 2 - at / 3;
            double a = num(x, 50) * kPi / 180;
            if (find(x, 11) >= 0)
                a = std::atan2(num(x, 21), num(x, 11));
            setTextDir(p, c.m, a, num(x, 40, 1));
            if (!p.text.trimmed().isEmpty())
                addText(std::move(p), x, c);
        } else if (t == "HATCH") {
            hatch(x, c);
        } else if (t == "LEADER") {
            leader(x, c);
        } else if (t == "INSERT" || t == "DIMENSION") {
            insert(x, c, t == "DIMENSION");
        } else {
            ++d_.skipped[QString::fromLatin1(t)];
        }
    }

    // Texts inside blocks belong to every copy of the block and stay as they are
    void addText(Prim p, const Ent &x, const Ctx &c)
    {
        if (c.depth == 0) {
            p.src = int(d_.texts.size());
            d_.texts.push_back(x.b);
        }
        add(std::move(p));
    }

    static void setTextDir(Prim &p, const Affine &m, double angle, double height)
    {
        const QPointF u = m.vec(std::cos(angle), std::sin(angle));
        const double len = std::hypot(u.x(), u.y());
        p.dir = len > 0 ? u / len : QPointF(1, 0);
        p.height = height * std::sqrt(std::abs(m.det()));
    }

    void insert(const Ent &x, const Ctx &c, bool dimension)
    {
        const auto it = blocks_.constFind(decode(str(x, 2)).toUpper());
        if (it == blocks_.cend()) {
            if (dimension)
                ++d_.skipped[QStringLiteral("DIMENSION")];
            return;
        }
        if (c.depth >= 16)
            return;
        const Block bl = *it;
        const Prim own = base(x, c);
        Ctx in;
        in.layer = own.layer;
        in.color = own.color;
        in.mm = own.mm;
        in.dash = own.dash;
        in.depth = c.depth + 1;
        in.via = insertId(c.via, own.layer);
        if (dimension) { // dimension geometry is already in place
            in.m = c.m;
            entities(bl.b, bl.e, in);
            return;
        }
        const Affine m = ocs(x, c);
        const double a = num(x, 50) * kPi / 180, cs = std::cos(a), sn = std::sin(a);
        const double sx = num(x, 41, 1), sy = num(x, 42, 1);
        const int cols = std::clamp(integer(x, 70, 1), 1, 1000), rows = std::clamp(integer(x, 71, 1), 1, 1000);
        const double dc = num(x, 44), dr = num(x, 45);
        for (int r = 0; r < rows; ++r)
            for (int k = 0; k < cols; ++k) {
                Affine l{cs * sx, sn * sx, -sn * sy, cs * sy, 0, 0};
                const QPointF o = l.vec(bl.x, bl.y);
                l.e = num(x, 10) - o.x() + cs * k * dc - sn * r * dr;
                l.f = num(x, 20) - o.y() + sn * k * dc + cs * r * dr;
                in.m = m.after(l);
                entities(bl.b, bl.e, in);
            }
    }

    // The boundary of a hatch is a list of values that only make sense in their order
    void hatch(const Ent &x, const Ctx &c)
    {
        const Affine m = ocs(x, c);
        const double sign = m.det() < 0 ? -1 : 1;
        qsizetype i = find(x, 91);
        if (i < 0)
            return;
        const auto count = [&](qsizetype k) { return std::clamp(val(k).toInt(), 0, int(x.e - k)); };
        // The value of the next pair if it has the given code
        const auto next = [&](int code, double def = 0) {
            if (i < x.e && t_[i].code == code)
                return number(i++);
            return def;
        };
        const int loops = count(i++);
        QVector<Prim> out;
        for (int l = 0; l < loops; ++l) {
            while (i < x.e && t_[i].code != 92)
                ++i;
            if (i >= x.e)
                break;
            const int flags = int(number(i++));
            Prim p = base(x, c);
            p.hatch = p.closed = true;
            QVector<QPair<QPointF, double>> v; // local coordinates and the bulge that follows
            if (flags & 2) {
                next(72);
                next(73);
                const int n = i < x.e && t_[i].code == 93 ? count(i++) : 0;
                for (int k = 0; k < n && i < x.e && t_[i].code == 10; ++k) {
                    const double px = next(10), py = next(20);
                    v.push_back({{px, py}, next(42)});
                }
            } else {
                const int n = i < x.e && t_[i].code == 93 ? count(i++) : 0;
                for (int k = 0; k < n && i < x.e && t_[i].code == 72; ++k) {
                    QVector<QPair<QPointF, double>> e = hatchEdge(int(number(i++)), i, x.e, next);
                    if (e.size() < 2)
                        continue;
                    const auto gap = [](QPointF a, QPointF b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); };
                    if (!v.isEmpty()) {
                        if (gap(v.last().first, e.last().first) < gap(v.last().first, e.first().first)) { // drawn backwards
                            QVector<QPair<QPointF, double>> r;
                            for (qsizetype q = e.size() - 1; q >= 0; --q)
                                r.push_back({e[q].first, q ? -e[q - 1].second : 0});
                            e = r;
                        }
                        if (gap(v.last().first, e.first().first) < 0.0005)
                            v.removeLast();
                    }
                    v += e;
                }
            }
            if (flags & 8) // the box around a text inside the hatch
                continue;
            for (const auto &[q, b] : std::as_const(v)) {
                p.verts.push_back(vert(m, q.x(), q.y(), 0));
                p.bulge.push_back(sign * b);
            }
            if (buildPolyline(p, c))
                out.push_back(std::move(p));
        }
        if (out.isEmpty())
            return;
        for (const Prim &p : std::as_const(out))
            out[0].fill.push_back(p.pts);
        const int layer = out[0].layer;
        for (Prim &p : out)
            add(std::move(p));
        d_.layers[layer].count -= int(out.size()) - 1; // one object in the file
    }

    template<typename Next>
    QVector<QPair<QPointF, double>> hatchEdge(int type, qsizetype &i, qsizetype end, Next next)
    {
        QVector<QPair<QPointF, double>> r;
        if (type == 1) {
            const double x0 = next(10), y0 = next(20), x1 = next(11), y1 = next(21);
            r = {{{x0, y0}, 0}, {{x1, y1}, 0}};
        } else if (type == 2 || type == 3) {
            const double cx = next(10), cy = next(20);
            QPointF u, w;
            if (type == 2) {
                const double rad = next(40);
                u = {rad, 0};
                w = {0, rad};
            } else {
                const double ux = next(11), uy = next(21), k = next(40, 1);
                u = {ux, uy};
                w = {-uy * k, ux * k};
            }
            double a0 = next(50) * kPi / 180, a1 = next(51) * kPi / 180;
            const bool ccw = next(73, 1) != 0;
            if (a1 <= a0 + 1e-9)
                a1 += 2 * kPi;
            if (a1 - a0 > 2 * kPi + 1e-6)
                a1 = a0 + 2 * kPi;
            if (!ccw) { // clockwise edges store mirrored angles
                a0 = -a0;
                a1 = -a1;
            }
            // Circles as true arcs, ellipses as short lines
            const int n = type == 2 ? (std::abs(a1 - a0) > kPi ? 2 : 1) : std::clamp(int(std::ceil(std::abs(a1 - a0) / (kPi / 36))), 2, 72);
            const double bulge = type == 2 ? std::tan((a1 - a0) / n / 4) : 0;
            for (int k = 0; k <= n; ++k) {
                const double t = a0 + (a1 - a0) * k / n;
                r.push_back({QPointF(cx, cy) + u * std::cos(t) + w * std::sin(t), k < n ? bulge : 0});
            }
        } else if (type == 4) {
            const int deg = int(next(94, 3));
            const bool rational = next(73) != 0;
            next(74);
            const int nk = std::clamp(int(next(95)), 0, int(end - i)), nc = std::clamp(int(next(96)), 0, int(end - i));
            QVector<double> knots, weights;
            QVector<QPointF> ctrl;
            for (int k = 0; k < nk; ++k)
                knots.push_back(next(40));
            for (int k = 0; k < nc; ++k) {
                const double px = next(10), py = next(20);
                ctrl.push_back({px, py});
                weights.push_back(next(42, 1));
            }
            Q_UNUSED(rational)
            QVector<QPointF> pts = splinePoints(deg, knots, weights, ctrl);
            for (const QPointF &q : pts.isEmpty() ? ctrl : pts)
                r.push_back({q, 0});
        }
        return r;
    }

    void leader(const Ent &x, const Ctx &c)
    {
        DimStyle s = dimStyles_.value(decode(str(x, 3)).toUpper());
        QVector<QPointF> v;
        double px = 0;
        for (qsizetype i = x.b + 1; i < x.e; ++i) {
            if (t_[i].code == 10)
                px = number(i);
            else if (t_[i].code == 20)
                v.push_back({px, number(i)});
            else if (t_[i].code == 1000 && val(i) == "DSTYLE") // settings of this leader only
                for (i += 2; i + 1 < x.e && t_[i].code == 1070; i += 2)
                    s.set(val(i).toInt(), val(i + 1));
        }
        if (v.size() < 2)
            return;
        const double scale = std::isfinite(s.scale) && s.scale > 0 ? s.scale : 1;
        const double arrow = std::isfinite(s.arrow) ? s.arrow * scale : 0;
        // The line under (or over) the text
        const double width = num(x, 41);
        if (integer(x, 73, 3) == 0 && integer(x, 75, 1) && s.above && width > 0 && std::isfinite(s.gap)) {
            QPointF h(num(x, 211, 1), num(x, 221));
            if (integer(x, 74, 1) == 1)
                h = -h;
            v.push_back(v.last() + h * (width + s.gap * scale));
        }
        Prim p = base(x, c);
        p.leader = true;
        if (s.color > 0 && s.color < 256)
            p.color = aciColor(s.color);
        else if (s.color == 256)
            p.color = d_.layers[p.layer].color;
        const auto put = [&](QPointF q) { p.pts.push_back(c.m.map(q.x(), q.y())); };
        put(v[0]);
        for (qsizetype i = 1; i < v.size(); ++i) {
            if (integer(x, 72, 0) == 1 && v.size() > 2) { // a smooth curve through the vertices
                const QPointF a = v[i - 1], b = v[i], ta = (b - v[std::max<qsizetype>(i - 2, 0)]) / (i > 1 ? 2 : 1), tb = (v[std::min(i + 1, v.size() - 1)] - a) / (i + 1 < v.size() ? 2 : 1);
                for (int k = 1; k < 12; ++k) {
                    const double t = k / 12.0, t2 = t * t, t3 = t2 * t;
                    put(a * (2 * t3 - 3 * t2 + 1) + ta * (t3 - 2 * t2 + t) + b * (3 * t2 - 2 * t3) + tb * (t3 - t2));
                }
            }
            put(v[i]);
        }

        const QPointF back = v[1] - v[0];
        const double len = std::hypot(back.x(), back.y());
        const QString name = blockNames_.value(s.block);
        // CAD programs leave the arrow out when the first part of the line is too short for it
        const bool hasArrow = integer(x, 71, 1) && arrow > 0 && len >= 2 * arrow && name != QLatin1String("_NONE");
        const auto own = name.isEmpty() ? blocks_.cend() : blocks_.constFind(name);
        if (hasArrow && own == blocks_.cend()) {
            const QPointF u = back / len * arrow, n(-u.y() / 6, u.x() / 6);
            for (const QPointF &q : {v[0], v[0] + u + n, v[0] + u - n})
                p.arrow.push_back(c.m.map(q.x(), q.y()));
        }
        Ctx in = c;
        in.layer = p.layer;
        in.color = p.color;
        in.depth = c.depth + 1;
        add(std::move(p));
        if (hasArrow && own != blocks_.cend() && c.depth < 16) { // dots, open arrows...
            const Block bl = *own;
            const QPointF u = -back / len * arrow;
            in.m = c.m.after(Affine{u.x(), u.y(), -u.y(), u.x(), v[0].x(), v[0].y()});
            const qsizetype first = d_.prims.size();
            entities(bl.b, bl.e, in);
            for (qsizetype i = first; i < d_.prims.size(); ++i) {
                Prim &q = d_.prims[i];
                q.leader = true;
                q.polyline = false;
                q.verts.clear();
                q.bulge.clear();
                --d_.layers[q.layer].count;
            }
        }
    }

    void spline(const Ent &x, const Ctx &c)
    {
        Prim p = base(x, c);
        const int deg = integer(x, 71, 3);
        QVector<double> knots, w;
        QVector<QPointF> ctrl, fit;
        double px = 0;
        for (qsizetype i = x.b + 1; i < x.e; ++i) {
            const int code = t_[i].code;
            if (code == 40)
                knots.push_back(number(i));
            else if (code == 41)
                w.push_back(number(i));
            else if (code == 10 || code == 11)
                px = number(i);
            else if (code == 20)
                ctrl.push_back({px, number(i)});
            else if (code == 21)
                fit.push_back({px, number(i)});
        }
        const QVector<QPointF> pts = splinePoints(deg, knots, w, ctrl);
        for (const QPointF &q : !pts.isEmpty() ? pts : fit.isEmpty() ? ctrl : fit)
            p.pts.push_back(c.m.map(q.x(), q.y()));
        add(std::move(p));
    }

    // Empty when the data does not describe a spline
    static QVector<QPointF> splinePoints(int deg, const QVector<double> &knots, QVector<double> w, const QVector<QPointF> &ctrl)
    {
        QVector<QPointF> r;
        const qsizetype n = ctrl.size();
        if (deg < 1 || deg > 10 || n <= deg || knots.size() < n + deg + 1)
            return r;
        if (w.size() != n)
            w.fill(1.0, n);
        for (qsizetype s = deg; s < n; ++s) { // each knot span separately
            const double u0 = knots[s], u1 = knots[s + 1];
            if (u1 <= u0)
                continue;
            for (int j = r.isEmpty() ? 0 : 1; j <= 24; ++j) {
                const double u = u0 + (u1 - u0) * j / 24;
                double dx[11], dy[11], dw[11];
                for (int k = 0; k <= deg; ++k) {
                    const qsizetype q = s - deg + k;
                    dx[k] = ctrl[q].x() * w[q];
                    dy[k] = ctrl[q].y() * w[q];
                    dw[k] = w[q];
                }
                for (int h = 1; h <= deg; ++h)
                    for (int k = deg; k >= h; --k) {
                        const double lo = knots[s - deg + k], hi = knots[s + 1 + k - h];
                        const double al = hi > lo ? (u - lo) / (hi - lo) : 0;
                        dx[k] = (1 - al) * dx[k - 1] + al * dx[k];
                        dy[k] = (1 - al) * dy[k - 1] + al * dy[k];
                        dw[k] = (1 - al) * dw[k - 1] + al * dw[k];
                    }
                if (dw[deg] != 0)
                    r.push_back({dx[deg] / dw[deg], dy[deg] / dw[deg]});
            }
        }
        return r;
    }
};

} // namespace

QString decodeCp1250(const QByteArray &b)
{
    QString s;
    s.reserve(b.size());
    for (const char ch : b) {
        const auto u = static_cast<unsigned char>(ch);
        s += u < 0x80 ? QChar(u) : QChar(kCp1250[u - 0x80]);
    }
    return s;
}

QString decodeDxfText(const QByteArray &b, bool utf8, const QByteArray &codepage)
{
    QString s;
    if (utf8) {
        s = QString::fromUtf8(b);
    } else if (codepage == "ANSI_1250") {
        s = decodeCp1250(b);
    } else {
        s = QString::fromLatin1(b);
    }
    for (qsizetype i = s.indexOf(QLatin1String("\\U+")); i >= 0; i = s.indexOf(QLatin1String("\\U+"), i + 1)) {
        bool ok = false;
        const ushort c = s.mid(i + 3, 4).toUShort(&ok, 16);
        if (ok && s.size() >= i + 7)
            s.replace(i, 7, QChar(c));
    }
    return s;
}

QVector<DxfToken> tokenizeDxf(const QByteArray &raw)
{
    QVector<DxfToken> out;
    out.reserve(raw.size() / 14);
    const char *s = raw.constData();
    const qsizetype n = raw.size();
    qsizetype i = raw.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    qsizetype line = 0;
    const auto next = [&](qsizetype &b, qsizetype &e) {
        b = i;
        const qsizetype nl = raw.indexOf('\n', i);
        e = nl < 0 ? n : nl;
        i = nl < 0 ? n : nl + 1;
        if (e > b && s[e - 1] == '\r')
            --e;
        ++line;
    };
    while (i < n) {
        qsizetype b, e, vb, ve;
        next(b, e);
        const QByteArray c = QByteArray::fromRawData(s + b, e - b).trimmed();
        if (c.isEmpty() && i >= n)
            break;
        bool ok = false;
        const int code = c.toInt(&ok);
        if (!ok)
            throw DxfError(QStringLiteral("To nie jest poprawny plik DXF (błąd w linii %1).").arg(line));
        next(vb, ve);
        out.push_back({code, b, vb, int(ve - vb)});
        if (code == 0 && QByteArray::fromRawData(s + vb, ve - vb).trimmed() == "EOF")
            break;
    }
    return out;
}

QByteArray tokenValue(const QByteArray &raw, const DxfToken &t)
{
    const QByteArray v = raw.mid(t.val, t.len);
    return t.code == 1 || t.code == 3 ? v : v.trimmed();
}

Drawing readDxf(const QByteArray &raw) { return Reader(raw).run(); }

Drawing readDxfFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        throw DxfError(QStringLiteral("Nie można otworzyć pliku: %1").arg(f.errorString()));
    return readDxf(f.readAll());
}

QRgb aciColor(int i)
{
    static const QRgb basic[] = {qRgb(0, 0, 0), qRgb(255, 0, 0), qRgb(255, 255, 0), qRgb(0, 255, 0), qRgb(0, 255, 255),
                                 qRgb(0, 0, 255), qRgb(255, 0, 255), qRgb(0, 0, 0), qRgb(128, 128, 128), qRgb(192, 192, 192)};
    if (i < 0 || i > 255)
        return basic[7];
    if (i < 10)
        return basic[i];
    if (i >= 250) {
        const int g = 51 + (i - 250) * 40;
        return qRgb(std::min(g, 255), std::min(g, 255), std::min(g, 255));
    }
    static const double value[] = {1.0, 0.8, 0.6, 0.5, 0.3};
    return QColor::fromHsvF(float((i / 10 - 1) * 15 / 360.0), i % 2 ? 0.5f : 1.0f, float(value[(i % 10) / 2])).rgb();
}

void flattenBulge(QPointF a, QPointF b, double bulge, QVector<QPointF> &out)
{
    const double dx = b.x() - a.x(), dy = b.y() - a.y(), c = std::hypot(dx, dy);
    if (std::abs(bulge) > 1e-9 && c > 1e-9) {
        const double k = (1 - bulge * bulge) / (4 * bulge);
        const QPointF o((a.x() + b.x()) / 2 - dy * k, (a.y() + b.y()) / 2 + dx * k);
        const double r = std::hypot(a.x() - o.x(), a.y() - o.y());
        const double a0 = std::atan2(a.y() - o.y(), a.x() - o.x()), sweep = 4 * std::atan(bulge);
        const int n = std::clamp(arcPieces(sweep, r), 2, 2000);
        for (int i = 1; i < n; ++i) {
            const double t = a0 + sweep * i / n;
            out.push_back({o.x() + r * std::cos(t), o.y() + r * std::sin(t)});
        }
    }
    out.push_back(b);
}
