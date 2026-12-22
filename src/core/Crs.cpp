#include "Crs.h"
#include <cmath>
#include <map>
#include <memory>
#include <proj.h>

namespace {

QByteArray definition(Crs c)
{
    if (c == Crs::Pl1992)
        return "+proj=tmerc +lat_0=0 +lon_0=19 +k=0.9993 +x_0=500000 +y_0=-5300000 +ellps=GRS80";
    const int zone = int(c) - 2171;
    return "+proj=tmerc +lat_0=0 +lon_0=" + QByteArray::number(zone * 3) + " +k=0.999923 +x_0=" + QByteArray::number(zone * 1000000 + 500000)
        + " +y_0=0 +ellps=GRS80";
}

PJ *projection(Crs c)
{
    struct Del {
        void operator()(PJ *p) const { proj_destroy(p); }
    };
    static std::map<Crs, std::unique_ptr<PJ, Del>> cache; // GUI thread only
    auto &p = cache[c];
    if (!p)
        p.reset(proj_create(PJ_DEFAULT_CTX, definition(c).constData()));
    return p.get();
}

Crs guessAxis(double e, double n)
{
    if (n > 5'400'000 && n < 6'150'000) {
        const int zone = int(std::floor(e / 1e6));
        if (zone >= 5 && zone <= 8 && std::abs(e - (zone * 1e6 + 5e5)) < 150'000)
            return Crs(2171 + zone);
    }
    if (e > 160'000 && e < 870'000 && n > 120'000 && n < 790'000)
        return Crs::Pl1992;
    return Crs::Local;
}

} // namespace

QString crsName(Crs c)
{
    if (c == Crs::Local)
        return QStringLiteral("nieznany / lokalny");
    if (c == Crs::Pl1992)
        return QStringLiteral("PL-1992");
    return QStringLiteral("PL-2000 strefa %1").arg(int(c) - 2171);
}

CrsGuess guessCrs(QPointF p)
{
    if (const Crs c = guessAxis(p.x(), p.y()); c != Crs::Local)
        return {c, false};
    if (const Crs c = guessAxis(p.y(), p.x()); c != Crs::Local)
        return {c, true};
    return {};
}

std::optional<QPointF> convertCrs(QPointF p, Crs from, Crs to)
{
    if (from == to)
        return p;
    if (from == Crs::Local || to == Crs::Local)
        return std::nullopt;
    PJ *a = projection(from), *b = projection(to);
    if (!a || !b)
        return std::nullopt;
    const PJ_COORD geo = proj_trans(a, PJ_INV, proj_coord(p.x(), p.y(), 0, 0));
    const PJ_COORD r = proj_trans(b, PJ_FWD, geo);
    if (!std::isfinite(r.xy.x) || !std::isfinite(r.xy.y))
        return std::nullopt;
    return QPointF(r.xy.x, r.xy.y);
}

Crs nearestZone(QPointF p, Crs from)
{
    Crs best = from;
    double dist = 1e12;
    for (const Crs c : {Crs::S5, Crs::S6, Crs::S7, Crs::S8})
        if (const auto q = convertCrs(p, from, c))
            if (const double d = std::abs(q->x() - ((int(c) - 2171) * 1e6 + 5e5)); d < dist) {
                dist = d;
                best = c;
            }
    return best;
}
