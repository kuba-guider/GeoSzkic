#pragma once
#include "Labels.h"
#include <QPainter>
#include <QPolygonF>

struct ViewBox {
    QPointF center;    // world: x = east, y = north
    double scale = 1;  // pixels per metre
    QSizeF size;       // pixels
    QPointF toScreen(QPointF w) const
    {
        return {size.width() / 2 + (w.x() - center.x()) * scale, size.height() / 2 - (w.y() - center.y()) * scale};
    }
    QPointF toWorld(QPointF s) const
    {
        return {center.x() + (s.x() - size.width() / 2) / scale, center.y() - (s.y() - size.height() / 2) / scale};
    }
};

struct RenderStyle {
    double line = 1;        // line width [px]
    double added = 2;       // line width on new layers
    double mm = 0;          // pixels per millimetre of paper, for widths given in the DXF
    double thin = 1;        // no line is thinner
    double most = 1e9;      // nor thicker, unless the width is its size in the drawing
    double point = 3.5;     // point radius
    const QVector<PlacedLabel> *labels = nullptr; // placed labels, or null for none
    double labelHeight = 1;  // label height [m]
    int hideLabel = -1;      // label currently being dragged
    const Note *hideNote = nullptr; // text being dragged
    double minText = 3.5;   // smaller texts are not drawn
    double minLabel = 2.5;  // smaller point numbers are not drawn
    int maxLabels = 2000;   // with more visible points the labels would be unreadable
    bool selection = true;
};

void renderDrawing(QPainter &p, const Session &s, const ViewBox &v, const RenderStyle &st);
// Where a text is, in display axes [m]
struct TextShape {
    QString text;
    QPointF at, dir{1, 0};
    double height = 1;
    int hAlign = 0, vAlign = 0; // as in Prim
};
TextShape textShape(const Session &s, const Prim &p);
TextShape textShape(const Session &s, const Note &n);
QPolygonF textFrame(const TextShape &t, double margin); // corners, starting at the lower left
// Leader of a text: the place it shows, the near and the far end of the line under the text.
// In display axes; empty when there is none.
QVector<QPointF> leaderOf(const Session &s, const Note &n);
QVector<QPointF> leaderOf(const TextShape &t, QPointF tip);
QColor readable(QRgb c); // darkened if it would be lost on a white background
double cadTextWidth(const QString &line, double height);
// Text with a given capital height at a point, aligned as in DXF.
void drawCadText(QPainter &p, QPointF at, const QString &text, double height, double angleDeg, int hAlign, int vAlign);
