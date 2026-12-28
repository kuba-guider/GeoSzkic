#pragma once
#include "Crs.h"
#include "Drawing.h"
#include "DxfWriter.h"
#include "Measure.h"
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QSet>
#include <optional>

// Working state: the loaded drawing and everything the user has added to it.
class Session : public QObject {
    Q_OBJECT
public:
    struct State {
        QVector<SurveyPoint> points;
        QVector<AddedLayer> added;
        QSet<QString> removed; // deleted layers of the original drawing, upper case
        QVector<Note> notes;
        QMap<int, TextEdit> edits; // changed texts of the drawing, by index of the object
        // Look of the layers of the drawing, by name in upper case. The saved DXF keeps its own.
        QMap<QString, int> ranks;   // lower = drawn earlier, under the others; 0 when missing
        QMap<QString, QRgb> colors;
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
    // How survey points look on the screen and on paper
    struct PointStyle {
        enum Shape { Circle, Dot, Cross };
        static constexpr double defaultMm(int shape) { return shape == Dot ? 0.1 : 0.6; }
        int shape = Dot;
        double mm = defaultMm(Dot); // width on paper
        QRgb color = qRgb(0, 0, 0);
    };
    const PointStyle &pointStyle() const { return pointStyle_; }
    void setPointStyle(const PointStyle &p);
    // Size of the texts of the drawing on the screen and on paper; the saved file keeps its own
    double textScale() const { return textScale_; }
    void setTextScale(double k);
    // The layer new notes go to
    static QString noteLayer() { return QStringLiteral("TEKSTY"); }
    // Changes whenever the labels need a new layout
    int layoutVersion() const { return version_; }
    bool modified() const { return modified_; }
    bool canUndo() const { return !undo_.isEmpty(); }
    bool canRedo() const { return !redo_.isEmpty(); }

    // Points that this program saved in the DXF earlier become points to edit again.
    void load(const QString &path); // throws DxfError
    int savedPoints() const { return int(saved_.size()); } // taken from the drawing
    // Other drawings shown and saved together with this one
    struct Part {
        QString path;
        bool ownLayers = false; // layers with a name of their own instead of shared ones
    };
    const QVector<Part> &parts() const { return parts_; }
    // What did not fit the drawing after it was replaced
    struct Lost {
        QStringList texts;  // changed texts that are not there any more
        QVector<int> points; // points that no longer lie on anything
    };
    // The next three throw DxfError and then change nothing. The work of the user stays.
    void attach(const Part &p, QString *note = nullptr);
    void detach(int part);
    Lost replace(const QString &path);
    // Changes when the content of the files does
    QString fingerprint() const;
    void touch(); // something outside the session, e.g. the sheets, has changed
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
    void deleteLayers(const QStringList &names); // undoable, one step
    void deleteLayer(const QString &name) { deleteLayers({name}); }
    // Hides all other layers except those that hold only points; restoreVisible() brings back what was visible before.
    void showOnly(const QStringList &names);
    bool inDrawing(const QString &layer) const { return ownsLayer(layer); }
    // Under or over all other layers; points and their numbers always stay on top. by: -1, 1, or 0 = as in the file. Undoable.
    void stackLayers(const QStringList &names, int by);
    void startAtBack(const QStringList &names); // after loading: not a change of the user
    void colorLayers(const QStringList &names, std::optional<QRgb> color); // empty = as in the file
    // Line widths given in the DXF; otherwise all lines are equally thin
    bool lineWeights() const { return weights_; }
    void setLineWeights(bool on);
    bool canRestoreVisible() const { return before_.has_value(); }
    void restoreVisible();
    struct LayerInfo {
        QString name;
        QRgb color = 0;
        bool added = false; // not in the original drawing
        int objects = 0, points = 0;
        int rank = 0; // see State::ranks
        QString label() const;
    };
    QVector<LayerInfo> layerList() const; // everything the user can see, in alphabetical order
    // One entry per point. A point is hidden with its own layer and, if hidesWithLines(),
    // also when it lies on lines or symbols and all their layers are hidden. After showOnly()
    // points that lie on nothing are hidden too, unless a layer of points was chosen.
    QVector<bool> visiblePoints() const;
    bool hidesWithLines() const { return withLines_; }
    void setHidesWithLines(bool on);
    void toggleSelected(const WholeLine &line);
    void setSelection(QVector<WholeLine> lines);
    void clearSelection();

    // Objects to process: the selected ones or, with no selection, all visible ones.
    QVector<int> targets() const;
    QVector<Vertex> targetVertices() const;
    QVector<Vertex> stakeVertices(double spacing) const; // the same and points between them, see Tools.h
    QRectF visibleBox() const; // in display axes: x = east, y = north

    QPointF toWorld(QPointF p) const { return swapped_ ? QPointF(p.y(), p.x()) : p; }
    QPointF toFile(QPointF p) const { return toWorld(p); }
    // Point coordinates in the output system (x = east, y = north)
    QPointF outCoords(const Vertex &v) const;

    QJsonObject toJson() const;
    // drawing: use this file instead of the one named in the object. Throws DxfError.
    Lost restore(const QJsonObject &o, const QString &drawing = {});

signals:
    void loaded();
    void changed();     // points / new layers
    void viewChanged(); // visibility, selection, coordinate system

private:
    QString path_;
    QVector<Part> parts_;
    Drawing drawing_;
    State state_;
    QVector<State> undo_, redo_;
    bool withLines_ = true;
    bool onlyPoints_ = false; // showOnly() was used for a layer of points
    mutable std::optional<QVector<QVector<int>>> touching_; // see layersAtPoints()
    QVector<WholeLine> selected_;
    QSet<int> selectedPrims_;
    Crs crs_ = Crs::Local, outCrs_ = Crs::Local;
    QSet<QString> hidden_; // hidden new layers, upper case
    bool swapped_ = false, modified_ = false;
    int scale_ = 500, version_ = 0;
    double labelMm_ = 2;
    PointStyle pointStyle_;
    double textScale_ = 1;
    bool weights_ = true;
    QMap<int, Prim> originals_; // changed texts as they were in the file
    std::optional<QSet<QString>> before_; // hidden layers before showOnly(), upper case

    bool ownsLayer(const QString &name) const; // a layer of the original drawing that still exists
    void syncRemoved();
    // A text that was changed, as it was in the file
    struct Anchor {
        TextEdit edit;
        QString text;
        QPointF at;
    };
    QVector<Anchor> anchors() const;
    static QMap<int, TextEdit> matchTexts(const Drawing &d, const QVector<Anchor> &a, QStringList *lost);
    // saved: when given, points saved in the main file are taken out of it
    static Drawing build(const QString &path, const QVector<Part> &parts, std::optional<CrsGuess> base, QString *note = nullptr, QVector<SavedPoint> *saved = nullptr);
    QVector<SavedPoint> saved_;
    bool taken_ = false; // the points were taken out of the main file
    void settleSaved(qsizetype first); // numbers of saved_, now the points from `first` on, stand where they were
    Lost setDrawing(Drawing d, const QString &path, const QVector<Part> &parts);
    void syncTexts();
    void dropHiddenSelection();
    void syncSelection();
};
