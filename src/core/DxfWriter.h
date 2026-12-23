#pragma once
#include "Drawing.h"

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

struct ExportOptions {
    QVector<AddedLayer> lines;
    QVector<SurveyPoint> points;
    QVector<ExportText> texts;
    QMap<int, TextEdit> edits; // changed texts of the drawing, by Prim::src
    QString pointLayer = QStringLiteral("PUNKTY"); // for points without a layer of their own
    QStringList removeLayers; // leave out everything on these layers
    QStringList onlyLayers;   // if set, keep only objects placed directly on these layers
    double textHeight = 1.0;
    QRgb pointColor = qRgb(255, 0, 0); // new layers made for points
    QVector<ExportLabel> labels; // empty, or one per point
};

// Returns the new file: the original byte for byte plus the appended layers and entities (and an updated $HANDSEED).
QByteArray appendToDxf(const Drawing &d, const ExportOptions &o);

// Empty string = valid name, otherwise an error message.
QString layerNameError(const Drawing &d, const QString &name);
// Like layerNameError, but an existing layer is fine.
QString targetLayerError(const Drawing &d, const QString &name);
QString freeLayerName(const Drawing &d, const QVector<AddedLayer> &added, const QString &base);
