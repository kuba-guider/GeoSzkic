#pragma once
#include "PointModel.h"
#include "Render.h"
#include "Sheets.h"
#include <QDialog>
#include <QPixmap>
#include <QPrinter>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

struct PrintResult {
    bool fits = true;
    int pages = 0;
    int crowded = 0; // labels with no free space
};

QSizeF labelSafeArea(const Sheet &s); // map area minus room for labels near the edge

void applyPage(QPrinter &pr, const PrintSettings &o);
// Prints every sheet at the session's sketch scale, then the coordinate list if enabled.
PrintResult printSession(QPrinter &pr, const Session &s, const PointModel &pts, const PrintSettings &o);

// Where the coordinate list lies on a sheet of these settings (see PrintSettings::at), from the
// corner of the map [mm]. Empty when it is not there or has no points.
QRectF listOnSheet(const Session &s, const PointModel &pts, const PrintSettings &one);

// Shows one sheet. The drawing on the map sheet can be dragged, and so can the list on it.
class SheetPreview : public QWidget {
    Q_OBJECT
public:
    SheetPreview(const Session &s, const PointModel &pts, PrintSettings &o, QWidget *parent = nullptr);
    void refresh();
    void setPage(int page);
    int page() const { return page_; }
    double pixelsPerMm() const;
    const QVector<PlacedLabel> &labels();

signals:
    void moved();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    const Session &s_;
    const PointModel &pts_;
    PrintSettings &o_;
    int page_ = 0;
    QPixmap map_;           // map content only, without frame and footer
    bool dirty_ = true, drag_ = false;
    qint64 renderMs_ = 0;
    bool listDrag_ = false; // the list on the sheet is being moved
    QPointF last_, shift_;  // shift_: pixels moved since map_ was rendered
    QVector<PlacedLabel> labels_;
    int labelsVersion_ = -1;

    QPointF origin() const;
    void renderMap();
};

// What is at the bottom of a sheet: a choice and the height of the empty place
void fillFoot(QComboBox *foot, QDoubleSpinBox *space);
void showFoot(QComboBox *foot, QDoubleSpinBox *space, const PrintSettings &o);
void readFoot(const QComboBox *foot, const QDoubleSpinBox *space, PrintSettings &o);

class PrintDialog : public QDialog {
    Q_OBJECT
public:
    // The settings outlive the dialog, so reopening it keeps the chosen position.
    PrintDialog(Session &s, const PointModel &pts, PrintSettings &o, QPointF viewCenter, QWidget *parent = nullptr);
    void savePdfAs(const QString &path);

private:
    Session &s_;
    const PointModel &pts_;
    PrintSettings &o_;
    SheetPreview *preview_;
    QLineEdit *title_;
    QComboBox *paper_, *orient_, *scale_, *range_, *list_;
    QPushButton *fit_, *middle_;
    QCheckBox *labels_, *frame_, *numbers_, *north_;
    QSpinBox *first_;
    QComboBox *foot_;
    QDoubleSpinBox *space_, *listMm_;
    QLabel *info_, *pageInfo_;
    QPushButton *prev_, *next_;

    void readControls();
    PrintSettings chosen() const; // all sheets or only the one in the preview
    void applyScale();
    void showScale();
    void update();
    void print();
    void savePdf();
};
