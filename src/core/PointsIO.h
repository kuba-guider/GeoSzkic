#pragma once
#include "Crs.h"
#include "Drawing.h"

// One text file row: number and two coordinates in file order.
struct TextPoint {
    QString nr;
    double c1 = 0, c2 = 0, h = 0;
};
struct TextPoints {
    QVector<TextPoint> pts;
    QStringList badLines; // rows that could not be read
};
TextPoints parsePoints(const QByteArray &data);

struct ImportGuess {
    Crs crs = Crs::Local;
    bool eastFirst = false; // columns are Y X instead of X Y
    double distance = 0;    // distance from the drawing centre [m]
};
// center: drawing centre (x = east, y = north) in the `drawing` system
ImportGuess guessImport(const TextPoints &t, Crs drawing, QPointF center);
// Coordinates in the drawing's system (x = east, y = north)
QPointF importedPosition(const TextPoint &p, Crs from, bool eastFirst, Crs drawing);
double importDistance(const TextPoints &t, Crs from, bool eastFirst, Crs drawing, QPointF center);
