#pragma once
#include "Session.h"

// Point label placed on the sketch. The y axis points up; units are metres.
struct PlacedLabel {
    QRectF box;          // left/top = lower left corner
    double descent = 0;  // distance from the box bottom to the text baseline
    // A label placed further away stands on a line; the leader joins its end to the point
    bool leader = false;
    QPointF from, to, end; // point - near end of the line under the text - its far end
    bool ok = true;      // false: not drawn
    bool forced = false; // no free space: it may lie on a line
    bool shown = true;   // false: the layer of the point is hidden
};

struct LabelSize {
    double height, marker; // metres on the ground
};
LabelSize labelSize(const Session &s, int scale, double heightMm);

// Places labels so that they do not touch lines, texts, points or each other.
// fileSpace: in DXF file axes and including hidden points (for saving), otherwise in display axes.
QVector<PlacedLabel> layoutLabels(const Session &s, int scale, double heightMm, bool fileSpace = false);

extern const QVector<int> kScales;
int fitScale(QSizeF meters, QSizeF paperMm);
