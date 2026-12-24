#pragma once
#include "Drawing.h"
#include "Measure.h"
#include <QHash>

struct LinesOptions {
    bool dedupe = true;      // output a side shared by neighbouring polygons only once
    bool openToo = false;    // also split open polylines
};
struct LinesResult {
    QVector<Segment> segs;
    int polygons = 0;
    int openSkipped = 0;
    int duplicates = 0;
};
LinesResult polygonsToLines(const Drawing &d, const QVector<int> &prims, const LinesOptions &o);

// Fast lookup of whether a point already exists at a location (1 mm).
class PointIndex {
public:
    int find(const Vertex &v) const;
    void insert(const Vertex &v, int id);

private:
    struct Item {
        Vertex v;
        int id;
    };
    QMultiHash<QPair<qint64, qint64>, Item> cells_;
};

// Vertices of the given objects in outline order, without duplicates.
QVector<Vertex> collectVertices(const Drawing &d, const QVector<int> &prims);
// Points for staking out: every vertex, and between them points that divide a longer side into
// equal parts of at most `spacing`. In order along every line, without duplicates.
QVector<Vertex> stakeVertices(const Drawing &d, const QVector<WholeLine> &lines, double spacing);
// For every point the layers whose objects it lies on: indices into Drawing::layers,
// or Drawing::layers.size() + n for added[n]. Descriptions do not count.
QVector<QVector<int>> layersAtPoints(const Drawing &d, const QVector<AddedLayer> &added, const QVector<SurveyPoint> &pts);
// The next free point number.
QString nextNumber(const QVector<SurveyPoint> &pts, const QString &prefix, int start);
// Gives the points consecutive numbers from `start`, in the order of `who`, and returns their new
// rows. A point that already has such a number takes the old number and row of the other one, so
// numbers stay unique and the list in order. after: the row to continue from, or -1.
QVector<int> giveNumbers(QVector<SurveyPoint> &pts, QVector<int> who, const QString &prefix, int start, int after = -1);
// The points lying on a line, from its end closer to `from`. An outline starts at the point closest
// to `from` and goes clockwise; mirrored: the drawing is shown with its axes swapped.
QVector<int> pointsAlong(const WholeLine &line, const QVector<QPointF> &pts, QPointF from, bool mirrored = false);
void addPoints(QVector<SurveyPoint> &pts, const QVector<Vertex> &v, const QString &prefix, int start, int *added);
