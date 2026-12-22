#pragma once
#include "Measure.h"
#include "Render.h"
#include <QPixmap>
#include <QWidget>
#include <memory>
#include <optional>

class MapView : public QWidget {
    Q_OBJECT
public:
    enum Mode { Select, Points, Measure };
    explicit MapView(Session *s, QWidget *parent = nullptr);

    void setMode(Mode m);
    Mode mode() const { return mode_; }
    void fit();
    // Measure mode: the way through the clicked points A, B, C...
    struct Leg {
        LineNet::Path path;
        bool linked = true; // false: no connection, measured in a straight line
    };
    const QVector<Leg> &legs() const { return legs_; }
    double measured() const;
    // Selects every line of a layer and shows their total length; returns an error message
    QString selectLayer(const QString &name);
    const ViewBox &box() const { return v_; }
    const QVector<PlacedLabel> &labels(); // current label layout

signals:
    void vertexClicked(const Vertex &v);
    void labelDropped(int point, QPointF offset); // offset of the label centre, in file axes
    void labelReset(int point);
    void measureInfo(const QString &text);
    void selectionInfo(const QString &text, const QString &details); // empty = nothing selected
    void missed(); // click in points mode away from any vertex
    void cursorAt(QPointF world, bool valid);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    bool event(QEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

private:
    Session *s_;
    ViewBox v_;
    Mode mode_ = Select;
    QPixmap cache_;
    bool dirty_ = true, drag_ = false, pressed_ = false;
    QPointF press_, last_;
    std::optional<Vertex> snap_;
    QVector<PlacedLabel> labels_;
    int labelsVersion_ = -1;
    QVector<WholeLine> lines_;
    bool linesOk_ = false;
    std::unique_ptr<LineNet> net_;       // lines of the measured layer
    QString netLayer_;
    bool hasInfo_ = false;               // the length of the selection was announced
    QVector<LineNet::Spot> spots_;
    QVector<Leg> legs_;                  // legs_[i] joins spots_[i] and spots_[i + 1]
    int grabbed_ = -1;      // label being dragged
    QPointF grabOffset_;    // label centre minus cursor [m]

    int labelAt(QPointF at) const;
    void idleCursor(QPointF at);

    void redraw();
    void resetMeasure();
    void measureAt(QPointF at);
    void undoMeasure();
    void tellMeasure();
    int lineAt(QPointF file, double tol);
    void selectAt(QPointF at);
    void tellSelection(const QString &note = {});
    QString selectionTotal() const;
    const QVector<WholeLine> &lines();
    void drawMeasure(QPainter &p) const;
    void zoomAt(QPointF at, double factor);
    std::optional<Vertex> findSnap(QPointF at) const;
};
