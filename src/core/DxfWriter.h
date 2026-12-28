#pragma once
#include "Drawing.h"
#include <functional>

// Point label placed on the sketch, in file axes
struct ExportLabel {
    QPointF at;
    double width = 0;
    bool leader = false;
    QPointF a, b, c; // point - near end of the line under the text - its far end
};

// One line of a text added by the user, in file axes
struct ExportText {
    QString text, layer;
    QRgb color = 0;
    QPointF at; // start of the baseline
    double height = 1, angle = 0;
};

// A straight line belonging to a text, in file axes
struct ExportMark {
    QString layer;
    QPointF a, b;
};

// Another drawing to be added to the file. Its blocks are taken apart, its curves become
// circles, arcs or polylines.
struct ExportJoin {
    const Drawing *drawing = nullptr;
    QString suffix;              // added to the names of its layers; empty = same names share a layer
    bool swapped = false;        // its CAD X axis points north
    bool targetSwapped = false;  // so does the one of the target file
    std::function<QPointF(QPointF)> convert; // of its display axes to those of the target
};

struct ExportOptions {
    QVector<AddedLayer> lines;
    QVector<SurveyPoint> points;
    QVector<ExportText> texts;
    QVector<ExportMark> marks; // on layers of the texts
    QMap<int, TextEdit> edits; // changed texts of the drawing, by Prim::src
    QString pointLayer = QStringLiteral("PUNKTY"); // for points without a layer of their own
    QStringList removeLayers; // leave out everything on these layers
    QStringList onlyLayers;   // if set, keep only objects placed directly on these layers
    ExportJoin join;
    double textHeight = 1.0;
    QRgb pointColor = qRgb(255, 0, 0); // new layers made for points
    QVector<ExportLabel> labels; // empty, or one per point
};

// Returns the new file: the original byte for byte plus the appended layers and entities (and an updated $HANDSEED).
QByteArray appendToDxf(const Drawing &d, const ExportOptions &o);

// A survey point as this program has written it to a file: a point, its number fitted to a fixed
// width and, for a number further away, two lines.
struct SavedPoint {
    SurveyPoint point;
    QPointF at;        // start of the baseline of the number, file axes
    double height = 1; // of the number [m]
    bool leader = false;
};
// The file without such points, which can then be edited again. Empty when there are none.
QByteArray takeSavedPoints(const Drawing &d, QVector<SavedPoint> &out);

// Empty string = valid name, otherwise an error message.
QString layerNameError(const Drawing &d, const QString &name);
// Like layerNameError, but an existing layer is fine.
QString targetLayerError(const Drawing &d, const QString &name);
QString freeLayerName(const Drawing &d, const QVector<AddedLayer> &added, const QString &base);
