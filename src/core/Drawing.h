#pragma once
#include <QByteArray>
#include <QColor>
#include <QMap>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <stdexcept>

// All coordinates are as stored in the file: x = CAD X, y = CAD Y.

struct Vertex {
    double x = 0, y = 0, z = 0;
    QPointF p() const { return {x, y}; }
};

struct Layer {
    QString name;
    QRgb color = qRgb(0, 0, 0);
    bool visible = true;
    bool removed = false;    // deleted by the user, left out when saving
    int count = 0;
    double mm = -1;          // line width on paper, -1 = not given
};

struct Prim {
    enum Type { Path, Text, Point };
    Type type = Path;
    int layer = 0;
    int via = -1;            // innermost block insert it comes from, index into Drawing::inserts
    QRgb color = 0;
    double mm = -1;          // line width on paper, -1 = not given
    double wide = 0;         // width of a polyline in the drawing [m]
    QVector<double> dash;    // dash, gap, dash... [m]; empty = continuous, a dash of 0 is a dot
    bool polyline = false;   // LWPOLYLINE / POLYLINE outside blocks, can be converted to lines
    bool closed = false;
    QVector<QPointF> pts;    // for drawing, arcs flattened into short segments
    QVector<Vertex> verts;   // true vertices
    QVector<double> bulge;   // arc following vertex i
    bool leader = false;     // points at something from a description, never measured
    QVector<QPointF> arrow;  // filled arrowhead of a leader
    bool hatch = false;      // outline of a filled area, one object per loop
    QVector<QVector<QPointF>> fill; // first loop of a hatch: all its loops, holes included
    QString text;
    double height = 0;
    QPointF dir{1, 0};
    int hAlign = 0;          // 0 left, 1 centre, 2 right
    int vAlign = 0;          // 0 baseline/bottom, 1 middle, 2 top
    QRectF box;
    int src = -1;            // text placed directly in the drawing: index into Drawing::texts
    bool gone = false;       // text deleted by the user
};

// A change to a text of the original drawing, in file axes.
struct TextEdit {
    QString text;
    QPointF by;              // moved by this much
    double angle = 0;        // turned by this much [degrees, counterclockwise]
    bool gone = false;
    double scale = 1;        // of the height
};

// A text added by the user.
struct Note {
    QString text;
    QPointF at;              // upper left corner, file axes
    double angle = 0;        // degrees, counterclockwise as seen on the screen
    double mm = 2;           // capital height on paper
    QString layer;
    QRgb color = qRgb(0, 0, 0);
    bool leader = false;     // the text stands on a line that leads to `tip`
    QPointF tip = {};        // file axes
};

// Block insert: the one it is nested in (-1 = none) and its layer.
struct InsertRef {
    int parent = -1;
    int layer = 0;
};

struct Drawing {
    QByteArray raw;          // original file bytes
    QString version;         // e.g. AC1015
    bool utf8 = false;
    QByteArray codepage = "ANSI_1250";
    double ltscale = 1;      // $LTSCALE, already applied to Prim::dash
    QVector<InsertRef> inserts;
    QVector<Layer> layers;
    QVector<Prim> prims;
    QVector<qsizetype> texts; // first token of every text that can be changed
    QMap<QString, int> skipped; // unsupported entity types

    // Deleting a layer also deletes the block inserts placed on it.
    bool isRemoved(const Prim &p) const
    {
        if (p.gone || layers[p.layer].removed)
            return true;
        for (int i = p.via; i >= 0; i = inserts[i].parent)
            if (layers[inserts[i].layer].removed)
                return true;
        return false;
    }
    bool isShown(const Prim &p) const { return layers[p.layer].visible && !isRemoved(p); }

    int findLayer(const QString &name) const
    {
        for (int i = 0; i < layers.size(); ++i)
            if (layers[i].name.compare(name, Qt::CaseInsensitive) == 0)
                return i;
        return -1;
    }
};

// A single side: a line, or an arc when bulge != 0.
struct Segment {
    Vertex a, b;
    double bulge = 0;
};

struct AddedLayer {
    QString name;
    QRgb color = qRgb(214, 51, 74);
    QVector<Segment> segs;
};

struct SurveyPoint {
    QString nr;
    Vertex v;
    bool moved = false; // label placed manually
    QPointF label;      // if moved: offset of the label centre from the point [m]
    QString layer = {}; // DXF layer the point is saved on
    bool noLeader = false; // no line to a number placed further away
    QPointF shift = {};    // the sign is drawn this much away on the sketch, e.g. out of a large symbol [m]
    QPointF seen() const { return v.p() + shift; }
};

struct DxfError : std::runtime_error {
    explicit DxfError(const QString &m) : std::runtime_error(m.toStdString()) {}
};
