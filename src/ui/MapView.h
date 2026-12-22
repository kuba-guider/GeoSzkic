#pragma once
#include "Render.h"
#include <QPixmap>
#include <QWidget>
#include <optional>

class MapView : public QWidget {
    Q_OBJECT
public:
    enum Mode { Select, Points };
    explicit MapView(Session *s, QWidget *parent = nullptr);

    void setMode(Mode m);
    Mode mode() const { return mode_; }
    void fit();
    const ViewBox &box() const { return v_; }
    const QVector<PlacedLabel> &labels(); // current label layout

signals:
    void vertexClicked(const Vertex &v);
    void labelDropped(int point, QPointF offset); // offset of the label centre, in file axes
    void labelReset(int point);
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
    int grabbed_ = -1;      // label being dragged
    QPointF grabOffset_;    // label centre minus cursor [m]

    int labelAt(QPointF at) const;
    void idleCursor(QPointF at);

    void redraw();
    void zoomAt(QPointF at, double factor);
    std::optional<Vertex> findSnap(QPointF at) const;
    int findPath(QPointF at) const;
};
