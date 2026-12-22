#pragma once
#include "Crs.h"
#include "Drawing.h"
#include "Measure.h"
#include <QJsonObject>
#include <QObject>
#include <QSet>

// Working state: the loaded drawing and everything the user has added to it.
class Session : public QObject {
    Q_OBJECT
public:
    struct State {
        QVector<SurveyPoint> points;
        QVector<AddedLayer> added;
        QSet<QString> removed; // deleted layers of the original drawing, upper case
    };

    using QObject::QObject;

    bool hasDrawing() const { return !path_.isEmpty(); }
    const QString &path() const { return path_; }
    const Drawing &drawing() const { return drawing_; }
    const State &state() const { return state_; }
    const QVector<WholeLine> &selected() const { return selected_; }
    bool isSelected(int prim) const { return selectedPrims_.contains(prim); }
    Crs crs() const { return crs_; }
    Crs outCrs() const { return outCrs_; }
    bool swapped() const { return swapped_; }
    int sketchScale() const { return scale_; }
    double labelMm() const { return labelMm_; }
    void setSketch(int scale, double labelMm);
    // Changes whenever the labels need a new layout
    int layoutVersion() const { return version_; }
    bool modified() const { return modified_; }
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }

    void load(const QString &path); // throws DxfError
    void apply(State s);            // undoable change
    void undo();
    void redo();
    void markSaved();
    void setCrs(Crs c, bool swapped);
    void setOutCrs(Crs c);
    // Layers are addressed by name: one name can hold original objects, new lines and points.
    bool layerVisible(const QString &name) const;
    void setLayerVisible(const QString &name, bool on);
    void setAllVisible(bool on);
    void deleteLayer(const QString &name); // undoable
    QVector<bool> visiblePoints() const;   // one entry per point
    void toggleSelected(const WholeLine &line);
    void setSelection(QVector<WholeLine> lines);
    void clearSelection();

    // Objects to process: the selected ones or, with no selection, all visible ones.
    QVector<int> targets() const;
    QVector<Vertex> targetVertices() const;
    QRectF visibleBox() const; // in display axes: x = east, y = north

    QPointF toWorld(QPointF p) const { return swapped_ ? QPointF(p.y(), p.x()) : p; }
    QPointF toFile(QPointF p) const { return toWorld(p); }
    // Point coordinates in the output system (x = east, y = north)
    QPointF outCoords(const Vertex &v) const;

    QJsonObject toJson() const;
    void restore(const QJsonObject &o); // throws DxfError

signals:
    void loaded();
    void changed();     // points / new layers
    void viewChanged(); // visibility, selection, coordinate system

private:
    QString path_;
    Drawing drawing_;
    State state_;
    QVector<State> undo_, redo_;
    QVector<WholeLine> selected_;
    QSet<int> selectedPrims_;
    Crs crs_ = Crs::Local, outCrs_ = Crs::Local;
    QSet<QString> hidden_; // hidden new layers, upper case
    bool swapped_ = false, modified_ = false;
    int scale_ = 500, version_ = 0;
    double labelMm_ = 2.0;

    bool ownsLayer(const QString &name) const; // a layer of the original drawing that still exists
    void syncRemoved();
    void dropHiddenSelection();
    void syncSelection();
};
