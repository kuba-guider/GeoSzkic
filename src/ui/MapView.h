#pragma once
#include "Measure.h"
#include "Render.h"
#include "Sheets.h"
#include <QPixmap>
#include <QPolygonF>
#include <QWidget>
#include <memory>
#include <optional>

class MapView : public QWidget {
    Q_OBJECT
public:
    enum Mode { Select, Points, Measure, Texts, Sheets, Numbers };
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
    // Selects every line of the layers and shows their total length; returns an error message
    QString selectLayers(const QStringList &names);
    // Points marked in the table; one point outside the view is brought into it
    void setMarked(const QVector<int> &points, bool bringIntoView);
    // Texts of the drawing and point numbers containing the given words
    struct Found {
        QPolygonF frame;    // around the text, in display axes
        double height = 0;  // of the text [m]
    };
    QVector<Found> find(const QString &words, int *hidden = nullptr) const;
    void showFound(const std::optional<Found> &f);
    // A text that can be changed: a note of the user or a text of the drawing
    struct TextRef {
        int note = -1, prim = -1;
        bool valid() const { return note >= 0 || prim >= 0; }
        bool operator==(const TextRef &) const = default;
    };
    TextRef chosenText() const { return text_; }
    void chooseText(TextRef t);
    TextShape shapeOf(TextRef t) const;
    QPointF textHandle() const; // where the chosen text is grabbed to turn it [px]
    // Sheets mode places sheets of these settings
    void setPrintSettings(PrintSettings *o) { print_ = o; }
    int chosenSheet() const { return sheet_; }
    void startShifting(int point);
    void turnSheet();   // the chosen one, or the next one
    void removeSheet();
    void shiftSheet(int by); // the chosen one, earlier or later in the print
    // Putting the sheets in order by clicking them one after another
    void startOrdering();
    void stopOrdering();
    bool ordering() const { return ordering_; }
    int ordered() const { return int(order_.size()); }
    // Points mode: what a new point sticks to. With neither, it goes exactly where it was
    // clicked, and Shift takes it to the closest line.
    void setSnapping(bool corners, bool lines);
    // Numbers mode: points numbered so far, in file axes
    struct Numbered {
        QString nr;
        QPointF at;
    };
    void setNumbered(const QVector<Numbered> &n);
    // Shown under the invitation to open a file, until there is a drawing
    void setStartPage(QWidget *w);
    const ViewBox &box() const { return v_; }
    const QVector<PlacedLabel> &labels(); // current label layout

signals:
    void vertexClicked(const Vertex &v);
    void labelDropped(int point, QPointF offset); // offset of the label centre, in file axes
    void labelReset(int point);
    void signShifted(int point, QPointF by); // file axes
    void shiftingSign(int point);            // -1: no more
    void measureInfo(const QString &text);
    void selectionInfo(const QString &text, const QString &details); // empty = nothing selected
    void pointPicked(int point); // -1: clicked away from points
    void leaderWanted(int point, bool on);
    void textWanted(QPointF at);                     // click on a free place, file axes
    void textEdit(MapView::TextRef t);
    void textMoved(MapView::TextRef t, QPointF by);  // file axes
    void textTurned(MapView::TextRef t, double by);  // degrees, counterclockwise as seen
    void textRemoved(MapView::TextRef t);
    void textSized(MapView::TextRef t, double factor);
    void textCopied(MapView::TextRef t);
    void textPasted(QPointF at);                     // file axes
    void textLeader(MapView::TextRef t, bool on);
    void textTip(MapView::TextRef t, QPointF at);    // end of the leader moved, file axes
    void textMenu(QPointF at, QPoint global);        // right click on a free place, file axes
    void sheetsChanged();
    void orderingChanged();
    void numberPoint(int point);
    void numberLine(const WholeLine &line, QPointF at); // file axes
    void numberBack();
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
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;

private:
    Session *s_;
    ViewBox v_;
    Mode mode_ = Select;
    QPixmap cache_;
    bool dirty_ = true, drag_ = false, pressed_ = false;
    QPointF press_, last_;
    std::optional<Vertex> snap_;
    struct Target { // where a click in points mode puts the point
        enum { Corner, Line, Free } kind = Free;
        Vertex v;
        QVector<QPointF> line; // the line it is on
    };
    std::optional<Target> target_;
    bool corners_ = true, onLines_ = false;
    std::optional<QPointF> mouse_;
    std::optional<Target> pointTarget(QPointF at, bool shift) const;
    void drawTarget(QPainter &p) const;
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
    int shifting_ = -1;     // point whose sign gets another place with the next click
    void stopShifting();
    QPointF grabOffset_;    // label centre minus cursor [m]

    int labelAt(QPointF at) const;
    int pointAt(QPointF at, double reach = 4) const; // reach: how far from the sign [px]
    int numberAt(QPointF at) const;
    QVector<int> marked_;
    std::optional<Found> found_;
    void idleCursor(QPointF at);

    TextRef text_, hoverText_;
    enum { None, Move, Turn, Tip } textDrag_ = None;
    TextRef textAt(QPointF at) const;
    std::optional<QPointF> leaderTip() const; // of the chosen text [px]
    double turned(QPointF to) const; // angle for the handle dragged to this place
    void drawTexts(QPainter &p) const;

    PrintSettings *print_ = nullptr;
    int sheet_ = -1;
    bool sheetDrag_ = false;
    bool ordering_ = false;
    QVector<int> order_; // where the sheets clicked so far were before
    void orderSheet(int i);
    void orderBack();
    std::optional<QPointF> ghost_; // centre of the sheet a click would place
    int sheetAt(QPointF at) const;
    int sheetNumber(int i) const;
    QPointF snapped(PrintSettings::Spot s, int skip) const; // edges stick to other sheets
    void drawSheets(QPainter &p) const;

    QVector<Numbered> numbered_;
    int hoverPoint_ = -1;
    void drawNumbered(QPainter &p) const;

    QWidget *startPage_ = nullptr;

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
