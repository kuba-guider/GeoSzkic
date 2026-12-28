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
class QMenu;
class QPushButton;
class QSpinBox;
class QSplitter;
class QTableView;
class QToolButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;

    // Operations without dialogs. They return an error message; empty means success.
    QString openFile(const QString &path);
    QString makeLines(const QString &layer, const LinesOptions &o);
    QString saveDxf(const QString &path);
    // The work of the user without the drawing itself; the file names the drawing.
    // openProject: drawing = use this file instead, e.g. when it was moved
    QString saveProject(const QString &path);
    QString openProject(const QString &path, const QString &drawing = {});
    QString drawingOf(const QString &project) const; // empty when it cannot be found
    QString attachDxf(const QString &path, bool ownLayers);
    QString detachDxf(int part);
    QString replaceDrawing(const QString &path);
    // .geotools: projects from before the program was renamed
    static bool isProject(const QString &path) { return path.endsWith(QStringLiteral(".geoszkic"), Qt::CaseInsensitive) || path.endsWith(QStringLiteral(".geotools"), Qt::CaseInsensitive); }
    // Saves one layer to its own DXF. note: what could not be included.
    QString exportLayer(const QString &layer, const QString &path, QString *note = nullptr) { return exportLayers({layer}, path, note); }
    QString exportLayers(const QStringList &layers, const QString &path, QString *note = nullptr);
    void deleteLayers(const QStringList &layers);
    void deleteLayer(const QString &layer) { deleteLayers({layer}); }
    void selectLayers(const QStringList &names);
    void selectLayer(const QString &name) { selectLayers({name}); }
    void showOnlyLayers(const QStringList &names);
    // Ctrl+F: shows the place with the text; step moves between the places found
    void search(const QString &words, int step = 0);
    // Texts: new ones of the user and changes to those of the drawing
    void addNote(const Note &n);
    void changeText(MapView::TextRef t, const QString &text, double angle, double mm); // mm: height on paper, 0 = as it was
    void sizeText(MapView::TextRef t, double factor);
    void moveText(MapView::TextRef t, QPointF by);
    void turnText(MapView::TextRef t, double by);
    void removeText(MapView::TextRef t);
    void copyText(MapView::TextRef t);
    void pasteText(QPointF at); // the copied text, or words from another program
    void leadText(MapView::TextRef t, bool on);
    // Descriptions used again and again; the user can change the list
    static QStringList library();
    static void setLibrary(const QStringList &l);
    void stackLayers(const QStringList &names, int by); // see Session; remembered for the next drawings
    void setLeaders(const QVector<int> &rows, bool on);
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
    void addStakes(); // for staking out, with the spacing set in the panel
    // Numbering in a chosen order: the points get the next numbers. One undoable step.
    void numberNext(const QVector<int> &rows);
    void numberBack();
    // Drawings and projects opened lately, the last one first
    static QStringList recentFiles();
    void openRecent(const QString &path);
    // Layer for new points; returns an error message
    QString setPointLayer(const QString &name);
    QString pointLayer() const;
    QString movePoints(const QVector<int> &rows, const QString &layer);
    PrintSettings printSettings;
    bool quiet = false; // no message boxes, for tests
    void askImport(QString path = {});

    void openWithPrompt(const QString &path);
    void offerRecovery();

    Session session;
    PointModel points{&session};

protected:
    void changeEvent(QEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    MapView *map_;
    QSplitter *split_;
    QWidget *startPage_;
    QMenu *recentMenu_;
    QListWidget *layers_;
    QTableView *table_;
    QLineEdit *prefix_;
    QSpinBox *start_, *stake_;
    QComboBox *crs_, *outCrs_, *decimals_, *scale_, *pointLayer_;
    QCheckBox *swap_, *withLines_, *weights_;
    QComboBox *shape_, *color_;
    QDoubleSpinBox *shapeMm_;
    QPushButton *restore_;
    QToolButton *orderButton_;
    QWidget *searchBar_, *sheetBar_;
    QComboBox *sheetPaper_, *sheetScale_, *sheetTurn_, *sheetFoot_;
    QDoubleSpinBox *sheetSpace_;
    int sheetsAt_ = 0; // scale the sheets were last arranged for
    QLabel *sheetInfo_;
    QPushButton *sheetOrder_;
    QDoubleSpinBox *textScale_;
    double noteMm_ = 2, noteAngle_ = 0; // of the last note
    QLineEdit *searchText_;
    QLabel *searchInfo_;
    QVector<MapView::Found> found_;
    int foundHidden_ = 0, foundAt_ = 0;
    QString foundFor_, searchedText_;
    QDoubleSpinBox *labelMm_;
    QLabel *cursor_, *pointInfo_, *crowdInfo_;
    QAction *actSelect_, *actPoints_, *actNumbers_, *actCorners_, *actLines_, *actUndo_, *actRedo_;
    QList<QAction *> needDrawing_;
    QList<std::pair<QAction *, QString>> toolIcons_; // toolbar action and its picture
    QWidget *side_;
    QTimer autosave_;
    std::unique_ptr<QLockFile> lock_;
    bool filling_ = false, picking_ = false;
    QVector<int> rows_; // points marked in the table
    int rowCount_ = 0;
    QString selectionText_; // length of the selected lines

    void buildToolbar();
    void paintIcons();
    QWidget *buildLayers();
    QWidget *buildPoints();
    void buildStatus();
    void fillLayers();
    QStringList selectedLayers() const;
    void fillPointLayers();
    void showLayer(const QString &name);
    void layerMenu(const QPoint &at);
    void askColor(const QStringList &names);
    void askExportLayers(const QStringList &layers);
    QWidget *buildSearch();
    QWidget *buildSheets();
    void showSheets(); // brings the sheet bar up to date
    void setTool(MapView::Mode m, const QString &hint = {});
    void openPrint();
    void changeSheets(const PrintSettings &before);
    bool askText(QString &text, double &angle, double &mm, const QString &title, bool *leader = nullptr);
    void askNote(QPointF at, const QString &text = {});
    void textMenu(QPointF at, QPoint global);
    QPointF besideTip(QPointF tip, const Note &n) const; // place for a text on a leader, file axes
    std::optional<Note> copied_;
    void askChange(MapView::TextRef t);
    void closeSearch();
    void setPointStyle();
    void showPointStyle();
    ExportOptions exportOptions(int *crowded) const;
    QVector<int> selectedRows() const;
    bool pointLayerOk();
    void sync();
    void say(const QString &t);
    void warn(const QString &title, const QString &t);
    bool confirmDiscard();
    void askOpen();
    bool askSaveDxf();
    bool askSaveProject(bool other = false);
    void askAttach();
    void askReplace();
    void openProjectWithPrompt(const QString &path);
    void tellLost(const Session::Lost &l);
    void fillParts();
    bool isSource(const QString &path) const;
    QMenu *partsMenu_;
    QAction *actReplace_;
    QString lostText_;
    QString project_; // file of the open project
    void askLines();
    int addNew(const QVector<Vertex> &v); // returns the number of points added
    void askExport();
    void copyPoints();
    void removeSelectedPoints();
    void resetLabels();
    void renumber();
    struct Numbered {
        QString nr;
        Vertex v;
    };
    QVector<QVector<Numbered>> order_; // what every click has numbered
    int orderDone_ = 0;                // fewer after an undo
    void startNumbering();
    void followNumbers(); // compares order_ with the points, which can be undone or edited
    void tellNumbers();
    QString pointHint() const;
    void remember(const QString &path);
    static double usualMm(); // height of the numbers chosen last time
    void fillRecent();
    void defaultLayout();
    QString recoveryPath() const;
    void writeRecovery();
};
