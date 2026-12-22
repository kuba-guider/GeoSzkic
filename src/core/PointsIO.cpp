#include "PointsIO.h"
#include "DxfReader.h"
#include <QRegularExpression>
#include <QStringDecoder>
#include <algorithm>
#include <cmath>

static bool number(QString s, double &v)
{
    bool ok = false;
    v = s.trimmed().replace(u',', u'.').toDouble(&ok);
    return ok && std::isfinite(v);
}

TextPoints parsePoints(const QByteArray &data)
{
    QStringDecoder dec(QStringDecoder::Utf8);
    QString text = dec(data);
    if (dec.hasError())
        text = decodeCp1250(data);
    text.remove(QChar(0xFEFF));
    static const QRegularExpression eol(QStringLiteral("\r\n|\n|\r")), blank(QStringLiteral("\\s+")), strong(QStringLiteral("[;\t]"));
    TextPoints r;
    bool first = true;
    for (const QString &raw : text.split(eol)) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(u'#') || line.startsWith(QLatin1String("//")))
            continue;
        QStringList f;
        if (line.contains(strong))
            f = line.split(strong);
        if (f.size() < 3)
            f = line.split(blank, Qt::SkipEmptyParts);
        if (f.size() < 3)
            f = line.split(u',');
        for (QString &s : f) {
            s = s.trimmed();
            while (s.endsWith(u',') || s.endsWith(u';'))
                s.chop(1);
        }
        // Coordinate pair: try large numbers first (a code may precede them), then any numbers
        qsizetype at = -1;
        double a = 0, b = 0;
        for (const double least : {100'000.0, 0.0}) {
            for (qsizetype i = 1; at < 0 && i + 1 < f.size(); ++i)
                if (number(f[i], a) && number(f[i + 1], b) && std::abs(a) >= least && std::abs(b) >= least)
                    at = i;
            if (at >= 0)
                break;
        }
        if (at < 0 || f[0].isEmpty()) {
            if (!first) // the first row is often a header
                r.badLines << line;
            first = false;
            continue;
        }
        first = false;
        TextPoint p{f[0].simplified().replace(u' ', u'_'), a, b, 0};
        if (at + 2 < f.size())
            if (double h = 0; number(f[at + 2], h))
                p.h = h;
        r.pts.push_back(p);
    }
    return r;
}

QPointF importedPosition(const TextPoint &p, Crs from, bool eastFirst, Crs drawing)
{
    const QPointF q = eastFirst ? QPointF(p.c1, p.c2) : QPointF(p.c2, p.c1);
    return convertCrs(q, from, drawing).value_or(q);
}

double importDistance(const TextPoints &t, Crs from, bool eastFirst, Crs drawing, QPointF center)
{
    QVector<double> d;
    for (const TextPoint &p : t.pts) {
        const QPointF q = importedPosition(p, from, eastFirst, drawing) - center;
        d.push_back(std::hypot(q.x(), q.y()));
    }
    if (d.isEmpty())
        return 0;
    std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
    return d[d.size() / 2];
}

ImportGuess guessImport(const TextPoints &t, Crs drawing, QPointF center)
{
    ImportGuess best;
    best.distance = 1e300;
    if (t.pts.isEmpty())
        return best;
    const TextPoint &m = t.pts[t.pts.size() / 2];
    for (const bool eastFirst : {false, true}) {
        Crs c = Crs::Local;
        if (drawing != Crs::Local) {
            const CrsGuess g = guessCrs(eastFirst ? QPointF(m.c1, m.c2) : QPointF(m.c2, m.c1));
            c = g.swapped || g.crs == Crs::Local ? drawing : g.crs;
        }
        if (const double d = importDistance(t, c, eastFirst, drawing, center); d < best.distance)
            best = {c, eastFirst, d};
    }
    return best;
}
