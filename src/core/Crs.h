#pragma once
#include <QPointF>
#include <QString>
#include <optional>

// Values are EPSG codes; Local = unknown system, no conversion.
enum class Crs { Local = 0, S5 = 2176, S6 = 2177, S7 = 2178, S8 = 2179, Pl1992 = 2180 };

struct CrsGuess {
    Crs crs = Crs::Local;
    bool swapped = false; // CAD X = north
};

QString crsName(Crs c);
CrsGuess guessCrs(QPointF filePoint);
// p.x = easting, p.y = northing
std::optional<QPointF> convertCrs(QPointF p, Crs from, Crs to);
// PL-2000 zone closest to a point given in the `from` system.
Crs nearestZone(QPointF p, Crs from);
