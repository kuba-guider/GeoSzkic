#pragma once
#include "Drawing.h"

// Point label placed on the sketch, in file axes
struct ExportLabel {
    QPointF at;
    double width = 0;
    bool leader = false;
    QPointF a, b;
};

struct ExportOptions {
    QVector<AddedLayer> lines;
    QVector<SurveyPoint> points;
    QString pointLayer = QStringLiteral("PUNKTY"); // for points without a layer of their own
    QStringList removeLayers; // leave out everything on these layers
    QString onlyLayer;        // if set, keep only objects placed directly on this layer
    double textHeight = 1.0;
    QVector<ExportLabel> labels; // empty, or one per point
};

// Returns the new file: the original byte for byte plus the appended layers and entities (and an updated $HANDSEED).
QByteArray appendToDxf(const Drawing &d, const ExportOptions &o);

// Empty string = valid name, otherwise an error message.
QString layerNameError(const Drawing &d, const QString &name);
// Like layerNameError, but an existing layer is fine.
QString targetLayerError(const Drawing &d, const QString &name);
QString freeLayerName(const Drawing &d, const QVector<AddedLayer> &added, const QString &base);
