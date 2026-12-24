#pragma once
#include "Drawing.h"
#include <memory>
#include <optional>

double bulgeLength(QPointF a, QPointF b, double bulge);
// Length of a smooth curve given as short chords
double curveLength(const QVector<QPointF> &pts);

// The place on a line closest to p. Arcs are followed exactly, not by their short chords.
struct NearPlace {
    Vertex v;
    double dist = 1e300;
};
NearPlace nearestOn(const Prim &line, QPointF p);
NearPlace nearestOn(const Segment &s, QPointF p);

// A line measured from its beginning to its end. Open pieces of one layer that meet end
// to end are one line; it stops where three or more of them meet.
struct WholeLine {
    QString layer;
    double length = 0;
    bool closed = false;
    QVector<QPointF> pts;  // for drawing, arcs flattened
    QRectF box;
    QVector<int> prims;    // objects of the drawing it consists of
    QVector<Segment> segs; // and lines added by the user
};
QVector<WholeLine> wholeLines(const Drawing &d, const QVector<AddedLayer> &added);

// Connected lines of one layer, for measuring along them.
class LineNet {
public:
    struct Spot {
        int edge = -1;
        double at = 0; // distance from the beginning of the edge
        QPointF p;
    };
    struct Path {
        double length = 0;
        QVector<QPointF> pts;
    };
    LineNet(const Drawing &d, const QVector<AddedLayer> &added, const QString &layer);
    // The closest place on a line; a vertex within vertexTol wins.
    std::optional<Spot> nearest(QPointF p, double vertexTol, double lineTol) const;
    // The shortest way along the lines; empty when the places are not connected.
    std::optional<Path> path(const Spot &a, const Spot &b) const;

private:
    struct Edge {
        int a, b;
        double length;
        QVector<QPointF> pts;
    };
    QVector<Edge> edges_;
    QVector<int> first_;             // node -> first half-edge
    QVector<QPair<int, int>> next_;  // half-edge -> (next one, node at the other end)
    QVector<QPointF> part(int edge, double from, double to) const;
};
