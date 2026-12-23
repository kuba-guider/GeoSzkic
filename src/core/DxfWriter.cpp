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
    void head(const char *type, const QString &layer, const QByteArray &owner, const char *sub)
    {
        g(0, QByteArray(type));
        if (modern) {
            handle();
            if (!owner.isEmpty())
                g(330, owner);
            g(100, QByteArray("AcDbEntity"));
        }
        g(8, text(layer));
        if (modern)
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
    qsizetype entEnd = -1, layerEnd = -1, seed = -1;
    QByteArray layerTable, modelSpace, section, table, recType, recHandle;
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
            else if (recType == "ENDSEC" && section == "ENTITIES")
                entEnd = i;
        } else if (section == "TABLES") {
            const QByteArray v = tokenValue(raw, t[i]);
            if (c == 5)
                recHandle = v;
            if (recType == "TABLE" && table == "LAYER" && c == 5)
                layerTable = v;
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
    Out layers(d, eol, maxHandle + 1);

    const auto addLayer = [&](const QString &name, QRgb color) {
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
        layers.i(62, nearestAci(color));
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

    QVector<Edit> edits = strip.run();
    editTexts(d, t, o.edits, eol, ents, edits);
    edits.push_back({t[entEnd].pos, 0, ents.buf});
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
