#pragma once
#include "Session.h"

// Point label placed on the sketch. The y axis points up; units are metres.
struct PlacedLabel {
    QRectF box;          // left/top = lower left corner
    double descent = 0;  // distance from the box bottom to the text baseline
    bool leader = false; // line joining the point to a label placed further away
    QPointF from, to;
    bool ok = true;      // false: no free space, the label is not drawn
    bool shown = true;   // false: the layer of the point is hidden
};

struct LabelSize {
    double height, marker; // metres on the ground
};
LabelSize labelSize(int scale, double heightMm);

// Places labels so that they do not touch lines, texts, points or each other.
// fileSpace: in DXF file axes and including hidden points (for saving), otherwise in display axes.
QVector<PlacedLabel> layoutLabels(const Session &s, int scale, double heightMm, bool fileSpace = false);

extern const QVector<int> kScales;
int fitScale(QSizeF meters, QSizeF paperMm);
