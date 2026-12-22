#pragma once
#include "MapView.h"
#include "DxfWriter.h"
#include "PointModel.h"
#include "PointsIO.h"
#include "PrintDialog.h"
#include "Tools.h"
#include <QLockFile>
#include <QMainWindow>
#include <QTimer>
#include <memory>
#include <utility>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QTableView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    // Operations without dialogs. They return an error message; empty means success.
    QString openFile(const QString &path);
    QString makeLines(const QString &layer, const LinesOptions &o);
    QString saveDxf(const QString &path);
    // Saves one layer to its own DXF. note: what could not be included.
    QString exportLayer(const QString &layer, const QString &path, QString *note = nullptr);
    void deleteLayer(const QString &layer);
    void selectLayer(const QString &name);
    QString exportPoints(const QString &path) const;
    struct ImportOptions {
        Crs crs = Crs::Local;
        bool eastFirst = false;
        bool replace = false;
        QString layer = {}; // empty = the layer chosen in the panel
    };
    // Returns the numbers skipped because they already exist elsewhere in the drawing.
    QStringList importPoints(const TextPoints &t, const ImportOptions &o, int *added = nullptr);
    void addAllVertices();
    // Layer for new points; returns an error message
    QString setPointLayer(const QString &name);
    QString pointLayer() const;
    QString movePoints(const QVector<int> &rows, const QString &layer);
    PrintSettings printSettings;
    void askImport(QString path = {});

    void openWithPrompt(const QString &path);
    void offerRecovery();

    Session session;
    PointModel points{&session};

protected:
    void changeEvent(QEvent *) override;
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    MapView *map_;
    QListWidget *layers_;
    QTableView *table_;
    QLineEdit *prefix_;
    QSpinBox *start_;
    QComboBox *crs_, *outCrs_, *decimals_, *scale_, *pointLayer_;
    QCheckBox *swap_;
    QDoubleSpinBox *labelMm_;
    QLabel *cursor_, *pointInfo_, *crowdInfo_;
    QAction *actSelect_, *actPoints_, *actUndo_, *actRedo_;
    QList<QAction *> needDrawing_;
    QList<std::pair<QAction *, QString>> toolIcons_; // toolbar action and its picture
    QWidget *side_;
    QTimer autosave_;
    std::unique_ptr<QLockFile> lock_;
    bool filling_ = false;
    QString selectionText_; // length of the selected lines

    void buildToolbar();
    void paintIcons();
    QWidget *buildLayers();
    QWidget *buildPoints();
    void buildStatus();
    void fillLayers();
    void fillPointLayers();
    void showLayer(const QString &name);
    void layerMenu(const QPoint &at);
    void askExportLayer(const QString &layer);
    ExportOptions exportOptions(int *crowded) const;
    QVector<int> selectedRows() const;
    bool pointLayerOk();
    void sync();
    void say(const QString &t);
    void warn(const QString &title, const QString &t);
    bool confirmDiscard();
    void askOpen();
    bool askSaveDxf();
    void askLines();
    void askExport();
    void copyPoints();
    void removeSelectedPoints();
    void resetLabels();
    void renumber();
    QString recoveryPath() const;
    void writeRecovery();
};
