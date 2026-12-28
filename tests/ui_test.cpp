#include "DxfReader.h"
#include "MainWindow.h"
#include "PrintDialog.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QClipboard>
#include <QPlainTextEdit>
#include <QAbstractButton>
#include <QDesktopServices>
#include <QMessageBox>
#include <QTimer>
#include <QUrl>
#include <QCheckBox>
#include <QSpinBox>
#include <QToolButton>
#include <QScreen>
#include <QSplitter>
#include <QAction>
#include <QComboBox>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QTableView>
#include <QTemporaryDir>
#include <QStatusBar>
#include <QToolBar>
#include <QtTest>

class UiTest : public QObject {
    Q_OBJECT
    QTemporaryDir dir_;
    static void shot(QWidget &w, const char *n)
    {
        if (const QString d = qEnvironmentVariable("SHOTS"); !d.isEmpty())
            w.grab().save(d + u'/' + QLatin1String(n));
    }
    static QString data(const char *n) { return QStringLiteral(TEST_DATA "/") + QLatin1String(n); }

    QUrl opened_;

public slots:
    void catchUrl(const QUrl &u) { opened_ = u; }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        // settings of their own, in a folder that goes away after the run
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir_.path());
        QCoreApplication::setOrganizationName(QStringLiteral("GeoSzkic tests"));
        QSettings().clear();
    }
    void cleanup() { QSettings().clear(); }

    void wholeWorkflow()
    {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        shot(w, "0_start.png");
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        auto *map = w.findChild<MapView *>();
        map->fit();
        QCOMPARE(int(w.session.crs()), 2176);

        // clicking near a vertex adds exactly that vertex
        map->setMode(MapView::Points);
        const Vertex v = w.session.drawing().prims[0].verts[0];
        const QPoint at = map->box().toScreen(v.p()).toPoint() + QPoint(4, -3);
        QTest::mouseMove(map, at);
        QTest::mouseClick(map, Qt::LeftButton, {}, at);
        QCOMPARE(w.session.state().points.size(), 1);
        QCOMPARE(w.session.state().points[0].v.x, v.x);
        QCOMPARE(w.session.state().points[0].v.y, v.y);
        QCOMPARE(w.points.row(0)[1], QString::number(v.y, 'f', 2)); // X = north
        QTest::mouseClick(map, Qt::LeftButton, {}, at);
        QCOMPARE(w.session.state().points.size(), 1);

        // selecting one polygon limits the conversion to it
        map->setMode(MapView::Select);
        const Prim &z = w.session.drawing().prims.last();
        QTest::mouseClick(map, Qt::LeftButton, {}, map->box().toScreen((z.pts[0] + z.pts[1]) / 2).toPoint());
        QCOMPARE(w.session.selected().size(), 1);
        QCOMPARE(w.makeLines(QStringLiteral("ZAKRES_LINIE"), {}), QString());
        QCOMPARE(w.session.state().added[0].segs.size(), 4);
        w.session.clearSelection();
        QCOMPARE(w.makeLines(QStringLiteral("LINIE"), {}), QString());
        QVERIFY(!w.makeLines(QStringLiteral("linie"), {}).isEmpty());
        w.addAllVertices();
        const auto n = w.session.state().points.size();
        QCOMPARE(n, 29);
        w.session.undo();
        QCOMPARE(w.session.state().points.size(), 1);
        w.session.redo();
        QCOMPARE(w.session.state().points.size(), n);
        shot(w, "1_main.png");

        // saving: never overwrites the original, the result can be read back
        QVERIFY(!w.saveDxf(w.session.path()).isEmpty());
        const QString out = dir_.filePath("wynik.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        QVERIFY(!w.session.modified());
        const Drawing d = readDxfFile(out);
        QCOMPARE(d.prims.size(), 12 + 4 + w.session.state().added[1].segs.size() + 2 * n);
        QVERIFY(d.findLayer("LINIE") >= 0 && d.findLayer("PUNKTY") >= 0);

        const QString txt = dir_.filePath("p.txt");
        QCOMPARE(w.exportPoints(txt), QString());
        QFile f(txt);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll().count('\n'), n);

        // printing: scale is kept, the coordinate list goes on the following pages
        QPrinter pr(QPrinter::HighResolution);
        pr.setOutputFormat(QPrinter::PdfFormat);
        pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + "/wydruk.pdf");
        pr.setFullPage(true);
        pr.setPageSize(QPageSize(QPageSize::A4));
        const PrintResult r = printSession(pr, w.session, w.points, [] {
            PrintSettings o;
            o.title = QStringLiteral("Barwice, działki");
            o.footer = o.table = true;
            return o;
        }());
        QCOMPARE(w.session.sketchScale(), 1000);
        QVERIFY(r.fits);
        QCOMPARE(r.pages, 2);

    }

    // Independent check: sample the lines and verify that no sample lies inside a label box
    static int collisions(const Session &s, QVector<PlacedLabel> l)
    {
        l.removeIf([](const PlacedLabel &q) { return !q.ok || q.forced; }); // there was no free space for these
        int bad = 0;
        const auto inside = [](const QRectF &r, QPointF p) { return p.x() > r.left() && p.x() < r.right() && p.y() > r.top() && p.y() < r.bottom(); };
        const auto line = [&](QPointF a, QPointF b) {
            const int n = int(std::hypot(b.x() - a.x(), b.y() - a.y()) / 0.02) + 1;
            for (const PlacedLabel &q : l) {
                bool hit = false;
                for (int i = 0; !hit && i <= n; ++i)
                    hit = inside(q.box, a + (b - a) * i / n);
                bad += hit;
            }
        };
        for (const Prim &p : s.drawing().prims)
            for (qsizetype i = 1; i < p.pts.size(); ++i)
                line(s.toWorld(p.pts[i - 1]), s.toWorld(p.pts[i]));
        for (const AddedLayer &a : s.state().added)
            for (const Segment &g : a.segs)
                line(s.toWorld(g.a.p()), s.toWorld(g.b.p()));
        for (qsizetype i = 0; i < l.size(); ++i) {
            if (l[i].leader) {
                line(l[i].to, l[i].end); // the line under the text
                bad += std::abs(l[i].to.y() - l[i].end.y()) > 1e-9 || l[i].to.y() >= l[i].box.top();
            }
            if (l[i].leader)
                line(l[i].from + (l[i].to - l[i].from) * 0.001, l[i].from + (l[i].to - l[i].from) * 0.98);
            for (qsizetype j = i + 1; j < l.size(); ++j)
                bad += l[i].box.intersects(l[j].box);
            for (const SurveyPoint &p : s.state().points)
                bad += inside(l[i].box, s.toWorld(p.v.p()));
        }
        return bad;
    }

    void labelsStayOffLines()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        // extra points packed along the building walls, right on the lines
        TextPoints t;
        const Prim &b = w.session.drawing().prims[6];
        for (int i = 0; i < 24; ++i) {
            const QPointF p = b.pts[i % 4] + (b.pts[i % 4 + 1] - b.pts[i % 4]) * ((i / 4 + 1) / 8.0);
            t.pts.push_back({QStringLiteral("10%1").arg(i, 2, 10, QLatin1Char('0')), p.y(), p.x(), 0});
        }
        int n = 0;
        QVERIFY(w.importPoints(t, {Crs::S5, false, false}, &n).isEmpty());
        QCOMPARE(n, 24);
        QCOMPARE(w.importPoints(t, {Crs::S5, false, false}, &n).size(), 0); // second time: the same points
        QCOMPARE(n, 0);
        t.pts[0].c1 += 5;
        QCOMPARE(w.importPoints(t, {Crs::S5, false, false}, &n).size(), 1); // number already taken
        for (const int scale : {200, 500, 1000, 2000})
            for (const double mm : {0.1, 0.5, 1.8, 2.5}) {
                const auto l = layoutLabels(w.session, scale, mm);
                QCOMPARE(l.size(), 53);
                QVector<PlacedLabel> drawn;
                for (const PlacedLabel &q : l) {
                    QVERIFY(q.ok); // every number is drawn
                    if (q.forced)
                        continue;
                    drawn.push_back(q);
                    if (q.leader) // no lines across the whole sketch
                        QVERIFY(QLineF(q.from, q.to).length() < 20 * mm * scale / 1000);
                }
                // 24 points on one building may lack room at small scales, never at 1:500.
                // How many depends on the font: letter widths differ a little between systems.
                QVERIFY2(drawn.size() >= (scale <= 500 ? 53 : scale == 1000 ? 45 : 35), qPrintable(QStringLiteral("1:%1 %2 mm: %3").arg(scale).arg(mm).arg(drawn.size())));
                QCOMPARE(collisions(w.session, drawn), 0);
            }

        // dragging a label with the mouse: to a free spot and onto a line
        w.session.setSketch(1000, 2.0); // large enough to grab in a small test window
        auto *map = w.findChild<MapView *>();
        map->fit();
        map->grab();
        const auto drag = [&](int i, QPointF world) {
            const QPoint a = map->box().toScreen(map->labels()[i].box.center()).toPoint(), z = map->box().toScreen(world).toPoint();
            QTest::mousePress(map, Qt::LeftButton, {}, a);
            QTest::mouseMove(map, (a + z) / 2);
            QTest::mouseMove(map, z);
            QTest::mouseRelease(map, Qt::LeftButton, {}, z);
            return map->box().toWorld(z);
        };
        const QPointF p2 = w.session.drawing().prims[0].verts[1].p();
        const QPointF open = p2 + QPointF(-14, 20);
        drag(1, open);
        QVERIFY(w.session.state().points[1].moved);
        QPointF c = map->labels()[1].box.center() - open;
        QVERIFY2(std::hypot(c.x(), c.y()) < 1, qPrintable(QString::number(std::hypot(c.x(), c.y()))));
        QVERIFY(map->labels()[1].leader);
        const auto &z = w.session.drawing().prims[0].pts;
        drag(2, (z[0] + z[1]) / 2);
        QVERIFY(w.session.state().points[2].moved && map->labels()[2].ok);
        QCOMPARE(collisions(w.session, map->labels()), 0);
        shot(w, "3_labels.png");

        // saving to DXF: labels stay in the same places
        const QString out = dir_.filePath("szkic.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        int texts = 0;
        for (const Prim &q : d.prims)
            if (q.type == Prim::Text) {
                const PlacedLabel &l = map->labels()[texts++];
                QVERIFY(std::hypot(q.pts[0].x() - l.box.left(), q.pts[0].y() - l.box.top()) < 0.001);
            }
        QCOMPARE(texts, 53);
        if (const QString s = qEnvironmentVariable("SHOTS"); !s.isEmpty()) {
            QFile::remove(s + "/szkic.dxf");
            QFile::copy(out, s + "/szkic.dxf");
            QPrinter pr(QPrinter::HighResolution);
            pr.setOutputFormat(QPrinter::PdfFormat);
            pr.setOutputFileName(s + "/szkic.pdf");
            pr.setFullPage(true);
            pr.setPageSize(QPageSize(QPageSize::A4));
            QVERIFY(printSession(pr, w.session, w.points, {}).crowded <= 5);
        }
        w.session.undo();
        QVERIFY(!w.session.state().points[2].moved);
        // exporting and importing again gives the same points
        const QString txt = dir_.filePath("tam.txt");
        w.points.setDecimals(3);
        QCOMPARE(w.exportPoints(txt), QString());
        QFile f(txt);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(w.importPoints(parsePoints(f.readAll()), {Crs::S5, false, true}, &n).size(), 0);
        QCOMPARE(n, 53);
        w.session.markSaved();
    }

    void exampleFiles()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        QCOMPARE(int(w.session.crs()), 2177);
        QCOMPARE(w.session.sketchScale(), 500); // wide drawing: landscape A4
        QFile f(QStringLiteral(TEST_DATA "/../../examples/punkty_pomiar.txt"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const TextPoints t = parsePoints(f.readAll());
        QCOMPARE(t.pts.size(), 20);
        const ImportGuess g = guessImport(t, w.session.crs(), w.session.visibleBox().center());
        QVERIFY(!g.eastFirst && g.crs == Crs::S6 && g.distance < 100);
        QVERIFY(w.importPoints(t, {g.crs, g.eastFirst, false}).isEmpty());
        const auto l = layoutLabels(w.session, w.session.sketchScale(), w.session.labelMm());
        for (const PlacedLabel &q : l)
            QVERIFY(q.ok);
        QCOMPARE(collisions(w.session, l), 0);
        w.findChild<MapView *>()->fit();
        shot(w, "4_example.png");
        if (const QString d = qEnvironmentVariable("SHOTS"); !d.isEmpty()) {
            QPrinter pr(QPrinter::HighResolution);
            pr.setOutputFormat(QPrinter::PdfFormat);
            pr.setOutputFileName(d + "/example.pdf");
            pr.setFullPage(true);
            pr.setPageSize(QPageSize(QPageSize::A4));
            w.session.setSketch(500, 2);
            const PrintResult r = printSession(pr, w.session, w.points, w.printSettings);
            QCOMPARE(r.pages, 1);
            QVERIFY(r.fits);
            QCOMPARE(r.crowded, 0);
        }
        w.session.markSaved();
    }

    void printOptions()
    {
        MainWindow w;
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        w.addAllVertices();
        PrintSettings &o = w.printSettings;
        QVERIFY(o.frame && !o.footer && !o.table && o.landscape); // defaults
        w.session.setSketch(500, 2);

        PrintDialog d(w.session, w.points, o, {}, &w);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        auto *pv = d.findChild<SheetPreview *>();
        shot(d, "2_print.png");

        // dragging by 20 mm on paper moves the map centre by 10 m at 1:500
        const QPointF before = w.session.visibleBox().center();
        const int px = int(std::lround(20 * pv->pixelsPerMm()));
        const QPoint a = pv->rect().center();
        QTest::mousePress(pv, Qt::LeftButton, {}, a);
        QTest::mouseMove(pv, a + QPoint(px / 2, 0));
        QTest::mouseMove(pv, a + QPoint(px, 0));
        QTest::mouseRelease(pv, Qt::LeftButton, {}, a + QPoint(px, 0));
        QVERIFY(o.center);
        QVERIFY(std::abs(before.x() - o.center->x() - px / pv->pixelsPerMm() * 0.5) < 0.001);
        QVERIFY(std::abs(before.y() - o.center->y()) < 0.001);
        shot(d, "5_moved.png");

        // typed scale; invalid text restores the previous one
        QComboBox *scale = nullptr;
        for (QComboBox *c : d.findChildren<QComboBox *>())
            if (c->isEditable())
                scale = c;
        const auto type = [&](const QString &t) {
            scale->lineEdit()->selectAll();
            QTest::keyClicks(scale->lineEdit(), t);
            QTest::keyClick(scale->lineEdit(), Qt::Key_Return);
        };
        type(QStringLiteral("1:750"));
        QCOMPARE(w.session.sketchScale(), 750);
        type(QStringLiteral("abc"));
        QCOMPARE(w.session.sketchScale(), 750);
        QCOMPARE(scale->currentText(), QStringLiteral("1:750"));
        QVERIFY(d.isVisible());
        o.footer = o.table = true;
        pv->setPage(1);
        QCOMPARE(pv->page(), 1);
        shot(d, "6_list.png");

        // every paper size, both orientations
        o = {};
        for (const auto &[id, z] : std::initializer_list<std::pair<QPageSize::PageSizeId, QSize>>{{QPageSize::A4, {210, 297}}, {QPageSize::A3, {297, 420}}, {QPageSize::A2, {420, 594}}, {QPageSize::A1, {594, 841}}, {QPageSize::A0, {841, 1189}}})
            for (const bool land : {false, true}) {
                o.paper = id;
                o.landscape = land;
                QCOMPARE(sheetFor(o).paper.size().toSize(), land ? z.transposed() : z);
                QPrinter pr(QPrinter::HighResolution);
                pr.setOutputFormat(QPrinter::PdfFormat);
                pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/paper_%1_%2.pdf").arg(z.width()).arg(land));
                QCOMPARE(printSession(pr, w.session, w.points, o).pages, 1);
                QCOMPARE(pr.pageLayout().fullRect(QPageLayout::Millimeter).size().toSize(), land ? z.transposed() : z);
            }
        w.session.markSaved();
    }

    void pointLayers()
    {
        MainWindow w;
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        QCOMPARE(w.pointLayer(), QStringLiteral("PUNKTY"));
        QVERIFY(!w.setPointLayer(QStringLiteral("a/b")).isEmpty());
        QCOMPARE(w.setPointLayer(QStringLiteral("PRZYLACZE_ENERG")), QString()); // existing layer
        TextPoints t = parsePoints("1 5953590.00 6414206.00\n2 5953595.00 6414237.00\n");
        QVERIFY(w.importPoints(t, {Crs::S6, false, false}).isEmpty());
        QCOMPARE(w.setPointLayer(QStringLiteral("POMIAR Żółty")), QString()); // new layer
        t = parsePoints("3 5953602.00 6414268.00\n");
        QVERIFY(w.importPoints(t, {Crs::S6, false, false}).isEmpty());
        QCOMPARE(w.movePoints({1}, QStringLiteral("SLUPY")), QString());
        QCOMPARE(w.pointLayer(), QStringLiteral("POMIAR Żółty"));
        const QString out = dir_.filePath("warstwy.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        QStringList got;
        for (const Prim &p : d.prims)
            if (p.type == Prim::Point)
                got << d.layers[p.layer].name;
        QCOMPARE(got, (QStringList{QStringLiteral("PRZYLACZE_ENERG"), QStringLiteral("SLUPY"), QStringLiteral("POMIAR Żółty")}));
        QCOMPARE(d.findLayer(QStringLiteral("PUNKTY")), -1);
        QCOMPARE(d.layers.size(), w.session.drawing().layers.size() + 1);
        if (const QString s = qEnvironmentVariable("SHOTS"); !s.isEmpty()) {
            QFile::remove(s + "/warstwy.dxf");
            QFile::copy(out, s + "/warstwy.dxf");
        }
        Session r;
        r.restore(w.session.toJson());
        QCOMPARE(r.state().points[2].layer, QStringLiteral("POMIAR Żółty"));
    }

    // Shown objects as "layer:type:x", for comparing the preview with a saved file
    static QStringList objects(const Drawing &d)
    {
        QStringList r;
        for (const Prim &p : d.prims)
            if (!d.isRemoved(p))
                r << QStringLiteral("%1:%2:%3").arg(d.layers[p.layer].name).arg(p.type).arg(p.box.x(), 0, 'f', 2);
        r.sort();
        return r;
    }

    void deleteLayers_data()
    {
        QTest::addColumn<QString>("file");
        QTest::newRow("r12") << QStringLiteral("blocks_r12");
        QTest::newRow("r2010") << QStringLiteral("blocks_r2010");
    }
    void deleteLayers()
    {
        QFETCH(QString, file);
        const QString shots = qEnvironmentVariable("SHOTS");
        MainWindow w;
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/%1.dxf").arg(file)), QString());
        const QStringList before = objects(w.session.drawing());
        QCOMPARE(before.size(), 10);
        QFile orig(w.session.path());
        QVERIFY(orig.open(QIODevice::ReadOnly));
        const QByteArray bytes = orig.readAll();
        for (const char *layer : {"A", "B", "C"}) {
            w.deleteLayer(QLatin1String(layer));
            QVERIFY(w.session.modified());
            const QStringList left = objects(w.session.drawing());
            QVERIFY(left.size() < before.size());
            const QString out = dir_.filePath("del.dxf");
            QCOMPARE(w.saveDxf(out), QString());
            const Drawing d = readDxfFile(out);
            QCOMPARE(objects(d), left); // the file matches what was on screen
            QCOMPARE(d.findLayer(QLatin1String(layer)), -1);
            QVERIFY(d.findLayer(QStringLiteral("UNUSED")) >= 0);
            if (!shots.isEmpty()) {
                const QString n = shots + QStringLiteral("/del_%1_%2.dxf").arg(file, QLatin1String(layer));
                QFile::remove(n);
                QFile::copy(out, n);
            }
            w.session.undo();
            QCOMPARE(objects(w.session.drawing()), before);
        }
        // single layer: 1 insert with 3 objects and its attribute, plus the polygon
        const QString one = shots.isEmpty() ? dir_.filePath("one.dxf") : shots + QStringLiteral("/one_%1.dxf").arg(file);
        QString note;
        QCOMPARE(w.exportLayer(QStringLiteral("A"), one, &note), QString());
        QVERIFY(!note.isEmpty()); // one line of A sits in the block placed on B
        const Drawing d = readDxfFile(one);
        QCOMPARE(d.prims.size(), 5);
        QCOMPARE(d.findLayer(QStringLiteral("B")), -1);
        QCOMPARE(d.findLayer(QStringLiteral("UNUSED")), -1);
        QVERIFY(!w.exportLayer(QStringLiteral("A"), w.session.path()).isEmpty());
        orig.seek(0);
        QCOMPARE(orig.readAll(), bytes);
        w.session.markSaved();
    }

    void newLayerInList()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        auto *list = w.findChild<QListWidget *>();
        const auto row = [&](const QString &name) -> QListWidgetItem * {
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->data(Qt::UserRole).toString() == name)
                    return list->item(i);
            return nullptr;
        };
        const QString name = QStringLiteral("Nowa Warstwa");
        QVERIFY(!row(name));
        QCOMPARE(w.setPointLayer(name), QString());
        w.addAllVertices();
        const auto n = w.session.state().points.size();
        QVERIFY(row(name));
        QCOMPARE(row(name)->text(), QStringLiteral("Nowa Warstwa (nowa, punkty: %1)").arg(n));
        QCOMPARE(w.movePoints({0, 1}, QStringLiteral("SLUPY")), QString());
        QCOMPARE(row(QStringLiteral("SLUPY"))->text(), QStringLiteral("SLUPY (4, punkty: 2)"));
        shot(w, "7_panel.png");

        // hiding the layer hides its points; saving still keeps them
        auto *map = w.findChild<MapView *>();
        row(name)->setCheckState(Qt::Unchecked);
        QCOMPARE(w.session.visiblePoints().count(true), 2);
        QVERIFY(!map->labels()[5].shown && map->labels()[0].shown);
        const QString out = dir_.filePath("hidden.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        QCOMPARE(std::count_if(d.prims.cbegin(), d.prims.cend(), [](const Prim &p) { return p.type == Prim::Point; }), n);

        // adding points to a hidden layer shows it again
        QVERIFY(w.importPoints(parsePoints("900 5953650.00 6414250.00\n"), {Crs::S6, false, false}).isEmpty());
        QCOMPARE(row(name)->checkState(), Qt::Checked);
        w.session.setAllVisible(false);
        QCOMPARE(w.session.visiblePoints().count(true), 0);
        QVERIFY(w.session.targets().isEmpty());
        w.session.setAllVisible(true);

        // a layer holding only points can be exported and deleted
        const QString one = dir_.filePath("points.dxf");
        QCOMPARE(w.exportLayer(name, one), QString());
        QCOMPARE(readDxfFile(one).layers.size(), 3); // "0", "Defpoints" and the exported one
        w.deleteLayer(name);
        QVERIFY(!row(name));
        QCOMPARE(w.session.state().points.size(), 2);
        w.session.undo();
        QCOMPARE(w.session.state().points.size(), n + 1);

        // recovery keeps deleted layers
        w.deleteLayer(QStringLiteral("GAZ"));
        QVERIFY(!row(QStringLiteral("GAZ")));
        Session r;
        r.restore(w.session.toJson());
        QVERIFY(r.drawing().layers[r.drawing().findLayer(QStringLiteral("GAZ"))].removed);
        w.session.markSaved();
    }

    void recovery()
    {
        MainWindow w;
        QCOMPARE(w.openFile(data("szczecinek_pl1992.dxf")), QString());
        QCOMPARE(int(w.session.crs()), 2180);
        QCOMPARE(int(w.session.outCrs()), 2177); // the list defaults to PL-2000 zone 6
        w.addAllVertices();
        QCOMPARE(w.makeLines(QStringLiteral("L"), {}), QString());
        const QJsonObject o = w.session.toJson();
        Session s;
        s.restore(QJsonDocument::fromJson(QJsonDocument(o).toJson()).object());
        QCOMPARE(s.state().points.size(), 29);
        QCOMPARE(s.state().points[5].v.x, w.session.state().points[5].v.x);
        QCOMPARE(s.state().added[0].segs.size(), w.session.state().added[0].segs.size());
        QVERIFY(s.modified());
        w.session.markSaved();
    }

    void lookAt() // only when a file is given: LOOK=...
    {
        const QString file = qEnvironmentVariable("LOOK");
        if (file.isEmpty())
            QSKIP("brak pliku LOOK");
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(file), QString());
        w.findChild<MapView *>()->fit();
        QTest::qWait(100);
        shot(w, "look.png");
        // POINTS=<txt>, SIZES="number mm,sign mm;...": the sketch as a PDF for every pair of sizes
        QFile txt(qEnvironmentVariable("POINTS"));
        if (txt.fileName().isEmpty())
            return;
        QVERIFY(txt.open(QIODevice::ReadOnly));
        const QByteArray list = txt.readAll();
        const TextPoints t = parsePoints(list);
        QStringList problems = w.importPoints(t, {w.session.crs(), false, false});
        qInfo("points %lld, skipped %lld, scale 1:%d", (long long)w.session.state().points.size(), (long long)problems.size(), w.session.sketchScale());
        for (const QString &pair : qEnvironmentVariable("SIZES").split(u';', Qt::SkipEmptyParts)) {
            const QStringList v = pair.split(u',');
            Session::PointStyle look = w.session.pointStyle();
            look.mm = v[1].toDouble();
            w.session.setPointStyle(look);
            w.session.setSketch(v.size() > 2 ? v[2].toInt() : w.session.sketchScale(), v[0].toDouble());
            QPrinter pr(QPrinter::HighResolution);
            pr.setOutputFormat(QPrinter::PdfFormat);
            pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/size_%1.pdf").arg(QString(pair).replace(u',', u'_')));
            QElapsedTimer timer;
            timer.start();
            const PrintResult r = printSession(pr, w.session, w.points, w.printSettings);
            qInfo("%s: no room %d, %lld ms", qPrintable(pair), r.crowded, timer.elapsed());
        }
        if (const QString part = qEnvironmentVariable("PART"); !part.isEmpty()) {
            w.quiet = true;
            QElapsedTimer t1;
            t1.start();
            const auto n = w.session.drawing().prims.size();
            const QString e = w.attachDxf(part, false);
            qInfo("part: %s, %lld + %lld objects, %lld ms, %s", qPrintable(e), (long long)n, (long long)(w.session.drawing().prims.size() - n), t1.restart(), qPrintable(w.statusBar()->currentMessage()));
            const QString p = dir_.filePath("big.geoszkic");
            QCOMPARE(w.saveProject(p), QString());
            const QJsonObject was = w.session.toJson();
            QCOMPARE(w.openProject(p), QString());
            qInfo("project: %lld bytes, same: %d, %lld ms", QFileInfo(p).size(), w.session.toJson() == was, t1.elapsed());
            const QString out = qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/real_joined.dxf");
            QCOMPARE(w.saveDxf(out), QString());
        }
        // how many points go away with every layer
        for (const Session::LayerInfo &l : w.session.layerList()) {
            w.session.setLayerVisible(l.name, false);
            qInfo("without %s: %lld points", qPrintable(l.name), (long long)w.session.visiblePoints().count(true));
            w.session.setLayerVisible(l.name, true);
        }
        if (const QString only = qEnvironmentVariable("ONLY"); !only.isEmpty())
            w.showOnlyLayers({only});
        QTest::qWait(100);
        shot(w, "look_points.png");
    }

    void bigDrawing() // only when a file is given: BIG=...
    {
        const QString big = qEnvironmentVariable("BIG");
        if (big.isEmpty())
            QSKIP("brak pliku BIG");
        MainWindow w;
        w.show();
        QElapsedTimer t;
        const auto lap = [&](const char *n) { qInfo("%s: %lld ms", n, t.restart()); };
        t.start();
        QCOMPARE(w.openFile(big), QString());
        lap("otwarcie");
        auto *map = w.findChild<MapView *>();
        map->fit();
        map->grab();
        lap("rysowanie calosci");
        QCOMPARE(w.makeLines(QStringLiteral("L"), {}), QString());
        lap("poligony na linie");
        w.addAllVertices();
        lap("wszystkie punkty");
        map->fit();
        map->grab();
        lap("rysowanie z punktami i liniami");
        QCOMPARE(w.saveDxf(dir_.filePath("big.dxf")), QString());
        lap("zapis");
        const auto click = [&](int prim) {
            QTest::mouseClick(map, Qt::LeftButton, {}, map->box().toScreen(w.session.toWorld(w.session.drawing().prims[prim].verts[0].p())).toPoint());
            map->grab();
        };
        t.restart();
        click(0);
        lap("zaznaczenie, pierwsze");
        click(80'000);
        lap("zaznaczenie, drugie");
        w.selectLayer(w.session.drawing().layers[w.session.drawing().prims[0].layer].name);
        map->grab();
        lap("cala warstwa");
        w.session.clearSelection();
        map->setMode(MapView::Measure);
        click(0);
        lap("punkt A");
        click(80'000);
        lap("punkt B");
    }

    void pointsAnywhere()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        MapView *m = map(w);
        QAction *corners = nullptr, *lines = nullptr, *add = nullptr;
        for (QAction *a : w.actions()) {
            if (a->text() == QStringLiteral("Łap wierzchołki"))
                corners = a;
            if (a->text() == QStringLiteral("Łap linie"))
                lines = a;
            if (a->text() == QStringLiteral("Dodawanie punktów"))
                add = a;
        }
        QVERIFY(corners && lines && add && corners->isChecked() && !lines->isChecked());
        add->trigger();
        m->fit();
        const auto &points = [&]() -> const QVector<SurveyPoint> & { return w.session.state().points; };
        const auto px = [&](QPointF p) { return m->box().toScreen(w.session.toWorld(p)).toPoint(); };
        const auto click = [&](QPoint at, Qt::KeyboardModifiers k = {}) {
            const auto n = points().size();
            QTest::mouseMove(m, at);
            QTest::mouseClick(m, Qt::LeftButton, k, at);
            return points().size() == n + 1;
        };
        const auto away = [&](QPointF p) { // from the closest line
            double r = 1e300;
            for (const Prim &q : w.session.drawing().prims)
                if (q.type == Prim::Path)
                    r = std::min(r, nearestOn(q, p).dist);
            return r;
        };
        // the outline of the whole area: a long side with nothing else beside it
        const Prim *zone = nullptr;
        for (const Prim &p : w.session.drawing().prims)
            if (w.session.drawing().layers[p.layer].name == QStringLiteral("ZAKRES"))
                zone = &p;
        QVERIFY(zone);
        const QPointF a = zone->verts[0].p(), b = zone->verts[1].p(), third = a + (b - a) * 0.37;
        const QPoint beside = px(third) + QPoint(3, 3);
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("załamanie")));
        QVERIFY(!click(beside)); // corners only, as before
        lines->trigger();
        QVERIFY(click(beside));
        QVERIFY(away(points().last().v.p()) < 1e-6);
        QVERIFY(std::hypot(points().last().v.x - third.x(), points().last().v.y - third.y()) * m->box().scale < 8);
        shot(w, "point_on_line.png");
        QVERIFY(click(px(a) + QPoint(4, 2))); // both: close to a corner it wins
        QCOMPARE(points().last().v.p(), a);
        corners->trigger();
        QVERIFY(click(px(b + (a - b) * (9 / m->box().scale / std::hypot(a.x() - b.x(), a.y() - b.y()))))); // lines only: next to the corner, not on it
        QVERIFY(points().last().v.p() != b);
        QVERIFY(away(points().last().v.p()) < 1e-6);
        // far from every line the closest one is still found
        const QPoint far(4, m->height() / 2);
        QVERIFY(click(far));
        QVERIFY(away(points().last().v.p()) < 1e-6);
        // neither: exactly there, in whole centimetres
        lines->trigger();
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("Shift")));
        const QPoint free = far + QPoint(20, 60);
        QVERIFY(click(free));
        const QPointF p = points().last().v.p(), want = w.session.toFile(m->box().toWorld(free));
        QVERIFY(std::hypot(p.x() - want.x(), p.y() - want.y()) < 0.008);
        QVERIFY(std::abs(p.x() * 100 - std::round(p.x() * 100)) < 1e-5 && away(p) > 0.5);
        shot(w, "point_free.png");
        // with Shift: on the closest line
        QVERIFY(click(free + QPoint(0, 40), Qt::ShiftModifier));
        QVERIFY(away(points().last().v.p()) < 1e-6);
        // a point on a line hides with it, one beside the lines does not
        const auto n = points().size();
        w.session.setLayerVisible(QStringLiteral("ZAKRES"), false);
        const QVector<bool> seen = w.session.visiblePoints();
        QVERIFY(!seen[0]);
        QVERIFY(seen[n - 2]);
        // a hidden line does not catch points
        QVERIFY(click(beside, Qt::ShiftModifier));
        QVERIFY(std::hypot(points().last().v.x - third.x(), points().last().v.y - third.y()) > 0.5);
        // the next start is with the corners
        MainWindow again;
        for (QAction *x : again.actions()) {
            if (x->text() == QStringLiteral("Łap wierzchołki"))
                QVERIFY(x->isChecked());
            if (x->text() == QStringLiteral("Łap linie"))
                QVERIFY(!x->isChecked());
        }
    }

    void stakingPoints()
    {
        const auto press = [](MainWindow &w) {
            for (QPushButton *b : w.findChildren<QPushButton *>())
                if (b->text() == QStringLiteral("Dodaj punkty do tyczenia"))
                    b->click();
        };
        const auto spacing = [](MainWindow &w) {
            for (QSpinBox *b : w.findChildren<QSpinBox *>())
                if (b->suffix() == QStringLiteral(" m"))
                    return b;
            return static_cast<QSpinBox *>(nullptr);
        };
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QVERIFY(spacing(w));
        QCOMPARE(spacing(w)->value(), 40);
        w.addAllVertices();
        const auto corners = w.session.state().points;
        w.session.undo();
        press(w);
        const auto all = w.session.state().points;
        QVERIFY(all.size() > corners.size());
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("pośrednie: %1").arg(all.size() - corners.size())));
        PointIndex idx;
        for (const SurveyPoint &p : all)
            idx.insert(p.v, 1);
        for (const SurveyPoint &p : corners) // nothing is missing
            QVERIFY(idx.find(p.v) >= 0);
        shot(w, "stakes.png");
        press(w); // a second time adds nothing
        QCOMPARE(w.session.state().points.size(), all.size());
        w.session.undo(); // one step
        QVERIFY(w.session.state().points.isEmpty());
        // only the selected line
        MapView *m = map(w);
        m->fit();
        const Prim &z = w.session.drawing().prims.last();
        QTest::mouseClick(m, Qt::LeftButton, {}, m->box().toScreen((z.pts[0] + z.pts[1]) / 2).toPoint());
        QCOMPARE(w.session.selected().size(), 1);
        spacing(w)->setValue(10);
        press(w);
        for (const SurveyPoint &p : w.session.state().points)
            QVERIFY(nearestOn(z, p.v.p()).dist < 0.001);
        for (qsizetype i = 1; i < w.session.state().points.size(); ++i)
            QVERIFY(QLineF(w.session.state().points[i - 1].v.p(), w.session.state().points[i].v.p()).length() < 10.03);
        MainWindow again;
        QCOMPARE(spacing(again)->value(), 10); // remembered
    }

    void numberInOrder()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        auto *map = w.findChild<MapView *>();
        QAction *numbers = nullptr;
        for (QAction *a : w.findChildren<QAction *>())
            if (a->shortcut() == QKeySequence(Qt::Key_N))
                numbers = a;
        QVERIFY(numbers);
        numbers->trigger(); // nothing to number yet
        QCOMPARE(map->mode(), MapView::Select);
        w.addAllVertices();
        numbers->trigger();
        QCOMPARE(map->mode(), MapView::Numbers);
        map->fit();
        map->grab();
        const auto points = [&]() -> const QVector<SurveyPoint> & { return w.session.state().points; };
        const auto before = points();
        const auto at = [&](QPointF p) { return map->box().toScreen(w.session.toWorld(p)).toPoint(); };
        const auto nrOf = [&](QPointF p) {
            for (const SurveyPoint &q : points())
                if (q.v.p() == p)
                    return q.nr;
            return QString();
        };
        // three points far enough from one another to be clicked
        QVector<QPointF> pick;
        for (qsizetype i = before.size() - 1; i >= 0 && pick.size() < 3; --i)
            if (std::all_of(before.cbegin(), before.cend(), [&](const SurveyPoint &q) { return q.v.p() == before[i].v.p() || (at(q.v.p()) - at(before[i].v.p())).manhattanLength() > 40; }))
                pick << before[i].v.p();
        QCOMPARE(pick.size(), 3);
        for (const QPointF &p : pick)
            QTest::mouseClick(map, Qt::LeftButton, {}, at(p) + QPoint(3, 3));
        QCOMPARE(nrOf(pick[0]), QStringLiteral("1"));
        QCOMPARE(nrOf(pick[1]), QStringLiteral("2"));
        QCOMPARE(nrOf(pick[2]), QStringLiteral("3"));
        for (qsizetype i = 0; i < points().size(); ++i) // unique and in order in the table
            QCOMPARE(points()[i].nr, QString::number(i + 1));
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("Następny numer: 4")));
        shot(w, "numbers.png");
        QTest::mouseClick(map, Qt::LeftButton, {}, at(pick[0])); // it has its number already
        QCOMPARE(nrOf(pick[0]), QStringLiteral("1"));
        // the right button takes back the last one, Ctrl+Z and Ctrl+Y are followed too
        QTest::mouseClick(map, Qt::RightButton, {}, at(pick[0]));
        QVERIFY(nrOf(pick[2]) != QStringLiteral("3"));
        QCOMPARE(nrOf(pick[1]), QStringLiteral("2"));
        w.session.undo();
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("Następny numer: 2")));
        w.session.redo();
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("Następny numer: 3")));
        QTest::mouseClick(map, Qt::LeftButton, {}, at(pick[2]));
        QCOMPARE(nrOf(pick[2]), QStringLiteral("3"));
        for (int i = 0; i < 5; ++i)
            QTest::mouseClick(map, Qt::RightButton, {}, at(pick[0]));
        QCOMPARE(points().size(), before.size()); // stops at the beginning, the points stay
        for (qsizetype i = 0; i < before.size(); ++i)
            QVERIFY(points()[i].nr == before[i].nr && points()[i].v.p() == before[i].v.p());
        // a whole line at once, one step to take back
        const auto lines = wholeLines(w.session.drawing(), {});
        bool clicked = false;
        for (const WholeLine &l : lines) {
            QVector<QPointF> p;
            for (const SurveyPoint &q : points())
                p << q.v.p();
            // the middle of a side, away from every point
            std::optional<QPointF> mid;
            for (qsizetype k = 1; k < l.pts.size() && !mid; ++k) {
                const QPointF m = (l.pts[k - 1] + l.pts[k]) / 2;
                const auto near = std::count_if(lines.cbegin(), lines.cend(), [&](const WholeLine &o) { return !pointsAlong(o, {m}, m).isEmpty(); });
                if (near == 1 && std::none_of(p.cbegin(), p.cend(), [&](QPointF q) { return (at(q) - at(m)).manhattanLength() < 30; }))
                    mid = m;
            }
            if (!mid)
                continue;
            const QPointF seen = w.session.toFile(map->box().toWorld(at(*mid))); // whole pixels
            const auto on = pointsAlong(l, p, seen);
            if (on.size() < 3)
                continue;
            QTest::mouseClick(map, Qt::LeftButton, {}, at(*mid));
            if (nrOf(p[on[0]]) != QStringLiteral("1"))
                continue; // another line lies there
            for (qsizetype k = 0; k < on.size(); ++k)
                QCOMPARE(nrOf(p[on[k]]), QString::number(k + 1));
            shot(w, "numbers_line.png");
            QTest::mouseClick(map, Qt::RightButton, {}, at(*mid));
            for (qsizetype i = 0; i < before.size(); ++i)
                QCOMPARE(points()[i].v.p(), before[i].v.p());
            clicked = true;
            break;
        }
        QVERIFY(clicked);
        // the button above the table shows the mode too
        int shown = 0;
        for (const QToolButton *b : w.findChildren<QToolButton *>())
            shown += b->defaultAction() == numbers && b->isChecked() && !b->icon().isNull();
        QCOMPARE(shown, 2);
        for (QAction *a : w.findChildren<QAction *>())
            if (a->text() == QStringLiteral("Zaznaczanie"))
                a->trigger();
        QCOMPARE(map->mode(), MapView::Select);
        QVERIFY(!numbers->isChecked());
    }

    void pointTools()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        const auto press = [&](const QString &name) {
            for (QToolButton *b : w.findChildren<QToolButton *>())
                if (b->defaultAction() && b->defaultAction()->text() == name && !b->icon().isNull()) {
                    b->click();
                    return true;
                }
            return false;
        };
        const auto n = w.session.state().points.size();
        QVERIFY(press(QStringLiteral("Usuń zaznaczone"))); // nothing is marked
        QCOMPARE(w.session.state().points.size(), n);
        auto *table = w.findChild<QTableView *>();
        table->selectRow(0);
        QCOMPARE(w.setPointLayer(QStringLiteral("INNE")), QString());
        QVERIFY(press(QStringLiteral("Przenieś na warstwę")));
        QCOMPARE(w.session.state().points[0].layer, QStringLiteral("INNE"));
        table->selectRow(0);
        QVERIFY(press(QStringLiteral("Usuń zaznaczone")));
        QCOMPARE(w.session.state().points.size(), n - 1);
        QCOMPARE(w.session.state().points[0].nr, QStringLiteral("2"));
        QVERIFY(press(QStringLiteral("Numeruj od nowa")));
        QCOMPARE(w.session.state().points[0].nr, QStringLiteral("1"));
        Session::State s = w.session.state();
        s.points[0].moved = true;
        w.session.apply(std::move(s));
        QVERIFY(press(QStringLiteral("Ułóż numery")));
        QVERIFY(!w.session.state().points[0].moved);
        if (QGuiApplication::platformName() == QLatin1String("offscreen")) // else it would replace the real clipboard
            QVERIFY(press(QStringLiteral("Kopiuj")));
        shot(w, "point_tools.png");
    }

    void recentFiles()
    {
        QTemporaryDir box;
        const QString a = box.filePath("a & b.dxf"), b = box.filePath("drugi.dxf"), project = box.filePath("praca.geoszkic");
        QVERIFY(QFile::copy(data("barwice_pl2000_strefa5.dxf"), a) && QFile::copy(data("barwice_pl2000_strefa5.dxf"), b));
        {
            MainWindow w;
            QCOMPARE(w.openFile(a), QString());
            QCOMPARE(w.openFile(b), QString());
            QCOMPARE(w.openFile(a), QString());
            QCOMPARE(MainWindow::recentFiles(), QStringList({a, b}));
            QVERIFY(!w.openFile(box.filePath("nie ma.dxf")).isEmpty());
            QCOMPARE(w.saveProject(project), QString());
            QCOMPARE(MainWindow::recentFiles(), QStringList({project, a, b}));
        }
        MainWindow w;
        w.quiet = true;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        shot(w, "start_recent.png");
        const auto button = [&](const QString &t) {
            QCoreApplication::processEvents(); // a new list is laid out a moment later
            for (QPushButton *x : w.findChild<MapView *>()->findChildren<QPushButton *>())
                if (x->isVisible() && x->text().startsWith(t))
                    return x;
            return static_cast<QPushButton *>(nullptr);
        };
        QVERIFY(button(QStringLiteral("a && b.dxf")) && button(QStringLiteral("praca.geoszkic")));
        QVERIFY(QFile::remove(b));
        QTest::mouseClick(button(QStringLiteral("drugi.dxf")), Qt::LeftButton); // it is gone
        QVERIFY(!w.session.hasDrawing());
        QCOMPARE(MainWindow::recentFiles(), QStringList({project, a}));
        QVERIFY(!button(QStringLiteral("drugi.dxf")));
        QTest::mouseClick(button(QStringLiteral("praca.geoszkic")), Qt::LeftButton);
        QCOMPARE(w.session.path(), a);
        QVERIFY(!button(QStringLiteral("praca.geoszkic"))); // the list makes room for the drawing
        for (int i = 0; i < 14; ++i) {
            const QString p = box.filePath(QStringLiteral("%1.dxf").arg(i));
            QVERIFY(QFile::copy(a, p));
            QCOMPARE(w.openFile(p), QString());
        }
        QCOMPARE(MainWindow::recentFiles().size(), 10);
    }

    void remembersWindowAndPaper()
    {
        QList<int> sizes;
        QSize size;
        {
            MainWindow w;
            w.show();
            w.resize(1180, 760);
            auto *split = w.findChild<QSplitter *>();
            split->setSizes({180, 600, 400});
            QCoreApplication::processEvents();
            sizes = split->sizes();
            size = w.size();
            QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
            QCOMPARE(int(w.printSettings.paper), int(QPageSize::A4));
            QComboBox *paper = nullptr, *turn = nullptr;
            for (QComboBox *c : w.findChildren<QComboBox *>()) {
                if (c->findText(QStringLiteral("A3")) >= 0)
                    paper = c;
                if (c->findText(QStringLiteral("Poziomo")) >= 0)
                    turn = c;
            }
            QVERIFY(paper && turn);
            paper->setCurrentIndex(paper->findText(QStringLiteral("A3")));
            emit paper->activated(paper->currentIndex());
            const int other = 1 - turn->currentIndex();
            turn->setCurrentIndex(other);
            emit turn->activated(other);
            QCOMPARE(w.printSettings.landscape, other == 1);
            QVERIFY(w.close());
            MainWindow n;
            n.show();
            QCoreApplication::processEvents();
            const QSize room = n.screen()->availableSize();
            if (room.width() > size.width() + 20 && room.height() > size.height() + 60) { // else it is made to fit
                QCOMPARE(n.size(), size);
                QCOMPARE(n.findChild<QSplitter *>()->sizes(), sizes);
            } else {
                QCOMPARE(n.findChild<QSplitter *>()->sizes()[0], sizes[0]);
            }
            QCOMPARE(n.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
            QCOMPARE(int(n.printSettings.paper), int(QPageSize::A3));
            QCOMPARE(n.printSettings.landscape, other == 1);
        }
        QSettings().setValue(QStringLiteral("print/paper"), 999); // damaged settings
        QSettings().setValue(QStringLiteral("window/geometry"), QByteArray("x"));
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QCOMPARE(int(w.printSettings.paper), int(QPageSize::A4));
    }

    void foldedSections()
    {
        const auto head = [](MainWindow &w, const QString &name) {
            for (QToolButton *b : w.findChildren<QToolButton *>())
                if (b->text().trimmed() == name && !b->defaultAction())
                    return b;
            return static_cast<QToolButton *>(nullptr);
        };
        const auto scaleShown = [](MainWindow &w) {
            QCoreApplication::processEvents();
            for (QLabel *l : w.findChildren<QLabel *>())
                if (l->text() == QStringLiteral("Skala szkicu"))
                    return l->isVisible();
            return false;
        };
        const QString look = QStringLiteral("Wygląd szkicu"), fresh = QStringLiteral("Nowe punkty");
        {
            MainWindow w;
            w.show();
            QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
            QVERIFY(scaleShown(w)); // open at first
            QVERIFY(head(w, look) && head(w, fresh) && head(w, QStringLiteral("Współrzędne w tabeli")));
            QVERIFY(head(w, look)->y() < head(w, fresh)->y());
            shot(w, "sections_open.png");
            QTest::mouseClick(head(w, look), Qt::LeftButton);
            QVERIFY(!scaleShown(w));
            shot(w, "sections_folded.png");
        }
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QVERIFY(!scaleShown(w)); // remembered
        QTest::mouseClick(head(w, look), Qt::LeftButton);
        QVERIFY(scaleShown(w));
    }

    void toolbarIcons()
    {
        MainWindow w;
        w.show();
        auto *bar = w.findChild<QToolBar *>();
        const auto look = [&] {
            int n = 0;
            for (const QToolButton *b : bar->findChildren<QToolButton *>()) {
                const QAction *a = b->defaultAction();
                if (!a)
                    continue; // the button for what does not fit
                QVERIFY(b->toolButtonStyle() == Qt::ToolButtonIconOnly);
                ++n;
                const QImage on = a->icon().pixmap(24, QIcon::Normal).toImage();
                const QImage off = a->icon().pixmap(24, QIcon::Disabled).toImage();
                int most = 0, mostOff = 0;
                QColor c;
                for (int y = 0; y < on.height(); ++y)
                    for (int x = 0; x < on.width(); ++x) {
                        if (on.pixelColor(x, y).alpha() > most)
                            c = on.pixelColor(x, y), most = c.alpha();
                        mostOff = std::max(mostOff, off.pixelColor(x, y).alpha());
                    }
                QVERIFY2(most > 200, qPrintable(a->text())); // the picture exists
                QVERIFY(mostOff > 50 && mostOff < 120);      // and is faded when unavailable
                QVERIFY(std::abs(c.lightness() - w.palette().color(QPalette::WindowText).lightness()) < 10);
                QVERIFY(a->toolTip().startsWith(QStringLiteral("<b>") + a->text().toHtmlEscaped()));
            }
            QCOMPARE(n, 20);
        };
        QStringList groups;
        for (const QLabel *l : bar->findChildren<QLabel *>())
            groups << l->text();
        QCOMPARE(groups, QStringList({"Projekt", "Edycja", "Widok", "Rysunek", "Punkty", "Drukowanie"}));
        QVERIFY2(bar->sizeHint().width() <= 960, qPrintable(QString::number(bar->sizeHint().width()))); // fits the smallest window
        for (const bool dark : {false, true}) {
            QPalette p = w.palette();
            p.setColor(QPalette::WindowText, dark ? Qt::white : Qt::black);
            p.setColor(QPalette::Window, dark ? QColor(30, 30, 30) : QColor(240, 240, 240));
            w.setPalette(p);
            look();
            shot(*bar, dark ? "bar_dark.png" : "bar_light.png");
        }
    }

    void selectedLength()
    {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        auto *map = w.findChild<MapView *>();
        map->fit();
        const auto line = [&](const char *layer) {
            for (const Prim &p : w.session.drawing().prims)
                if (w.session.drawing().layers[p.layer].name == QLatin1String(layer))
                    return p;
            return Prim{};
        };
        const auto click = [&](QPointF file) { QTest::mouseClick(map, Qt::LeftButton, {}, map->box().toScreen(w.session.toWorld(file)).toPoint()); };
        const auto status = [&] { return w.statusBar()->currentMessage(); };
        const Prim nn = line("LINIA_NN_ISTN"), gas = line("GAZ");
        QVERIFY(nn.verts.size() == 4 && gas.verts.size() >= 2);
        const auto len = [&](int i) { return QLineF(nn.verts[i].p(), nn.verts[i + 1].p()).length(); };
        const double whole = len(0) + len(1) + len(2);

        // selecting a line in the default mode shows its whole length
        QCOMPARE(map->mode(), MapView::Select);
        click(nn.verts[0].p() * 0.4 + nn.verts[1].p() * 0.6);
        QCOMPARE(w.session.selected().size(), 1);
        QVERIFY(std::abs(w.session.selected()[0].length - whole) < 1e-6);
        QCOMPARE(status(), QStringLiteral("Długość linii: %1 m, warstwa LINIA_NN_ISTN").arg(whole, 0, 'f', 2));
        shot(w, "10_selected.png");
        // the length stays for as long as the line is selected
        const QString text = status();
        w.statusBar()->showMessage(QStringLiteral("inny komunikat"), 50);
        QCOMPARE(status(), QStringLiteral("inny komunikat"));
        QTRY_COMPARE(status(), text);
        QTest::keyClick(&w, Qt::Key_Escape);
        QCOMPARE(status(), text);
        // a second line is added to the selection, clicking it again takes it away
        const QPointF g = gas.verts[0].p() * 0.2 + gas.verts[1].p() * 0.8;
        click(g);
        QCOMPARE(w.session.selected().size(), 2);
        QVERIFY(status().startsWith(QStringLiteral("Razem %1 m, linie: 2, ").arg(whole + w.session.selected()[1].length, 0, 'f', 2)));
        click(g);
        QCOMPARE(w.session.selected().size(), 1);
        // points only from the selected line
        w.addAllVertices();
        QCOMPARE(w.session.state().points.size(), 4);
        QCOMPARE(w.session.selected().size(), 1);
        // hiding the layer drops the selection and its text
        click(g);
        click(g);
        w.session.setLayerVisible(QStringLiteral("LINIA_NN_ISTN"), false);
        QVERIFY(w.session.selected().isEmpty());
        QVERIFY(!status().contains(QStringLiteral("LINIA_NN_ISTN")));
        w.session.setLayerVisible(QStringLiteral("LINIA_NN_ISTN"), true);

        // lines added by the user can be selected too
        w.session.setAllVisible(true);
        QCOMPARE(w.makeLines(QStringLiteral("NOWE"), {}), QString());
        for (const Layer &l : w.session.drawing().layers)
            w.session.setLayerVisible(l.name, false);
        w.session.setLayerVisible(QStringLiteral("NOWE"), true);
        const Segment one = w.session.state().added[0].segs[0];
        click((one.a.p() + one.b.p()) / 2);
        QCOMPARE(w.session.selected().size(), 1);
        QCOMPARE(w.session.selected()[0].layer, QStringLiteral("NOWE"));
        QVERIFY(w.session.targets().isEmpty() && !w.session.targetVertices().isEmpty());
        QVERIFY(w.makeLines(QStringLiteral("INNE"), {}).contains(QStringLiteral("W zaznaczeniu")));
        w.session.undo();
        QVERIFY(w.session.selected().isEmpty());
        w.session.setAllVisible(true);

        // measuring through A, B, C, D; the right button takes points back
        map->setMode(MapView::Measure);
        const auto is = [&](int points) { // the legs drawn so far and their sum
            double sum = 0;
            for (int i = 0; i + 1 < points; ++i)
                sum += len(i);
            return map->legs().size() == std::max(0, points - 1) && std::abs(map->measured() - sum) < 1e-6;
        };
        const auto back = [&] { QTest::mouseClick(map, Qt::RightButton, {}, map->rect().center()); };
        for (int i = 0; i < 4; ++i) {
            click(nn.verts[i].p());
            QVERIFY(is(i + 1));
        }
        QVERIFY(status().startsWith(QStringLiteral("A–B–C–D: razem %1 m").arg(whole, 0, 'f', 2)));
        shot(w, "11_abcd.png");
        back(); // D is gone, C is the last one
        QVERIFY(is(3));
        QVERIFY(status().startsWith(QStringLiteral("A–B–C: ")));
        QTest::mouseClick(map, Qt::LeftButton, {}, QPoint(5, 5)); // a stray click changes nothing
        QVERIFY(is(3));
        click(nn.verts[3].p());
        QVERIFY(is(4));
        for (int i = 3; i >= 0; --i) {
            back();
            QVERIFY(is(i));
        }
        back(); // nothing left to take back
        QVERIFY(is(0));
        // swapped axes change the picture, not the measurement
        click(nn.verts[0].p());
        click(nn.verts[1].p());
        w.session.setCrs(w.session.crs(), !w.session.swapped());
        map->fit();
        QVERIFY(is(2));
        click(nn.verts[2].p());
        QVERIFY(is(3));
        w.session.setLayerVisible(QStringLiteral("LINIA_NN_ISTN"), false);
        QVERIFY(is(0));
        w.session.setLayerVisible(QStringLiteral("LINIA_NN_ISTN"), true);
        click(nn.verts[0].p());
        click(nn.verts[1].p());
        // the line is caught, not the sign of a pole on it, also when the sign is a pixel wide
        for (int i = 0; i < 25; ++i) {
            map->fit();
            QWheelEvent out(map->rect().center(), map->mapToGlobal(map->rect().center()), {}, QPoint(0, -i * 30), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &out);
            map->setMode(MapView::Measure);
            for (const Vertex &v : nn.verts)
                click(v.p());
            QVERIFY2(is(4) && std::all_of(map->legs().cbegin(), map->legs().cend(), [](const MapView::Leg &l) { return l.linked; }), qPrintable(QString::number(i)));
        }
        map->fit();
        map->setMode(MapView::Measure);
        click(nn.verts[0].p());
        click(nn.verts[1].p());
        // changing or replacing the drawing while measuring
        w.deleteLayer(QStringLiteral("LINIA_NN_ISTN"));
        map->grab();
        QVERIFY(is(0));
        w.session.undo();
        click(nn.verts[0].p());
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        map->grab();
        QVERIFY(is(0) && w.session.selected().isEmpty());
        QVERIFY(!w.session.modified());
    }

    void wholeLayerLength()
    {
        // 8 separate lines of 10 m, one of them drawn twice, one closed outline and a block with a line
        const auto line = [](int y, const char *layer) { return QStringLiteral("0\nLINE\n8\n%1\n10\n0\n20\n%2\n11\n10\n21\n%2\n").arg(QLatin1String(layer)).arg(y); };
        QString dxf = QStringLiteral("0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nSYM\n10\n0\n20\n0\n") + line(0, "KABEL") + QStringLiteral("0\nENDBLK\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n");
        for (int i = 0; i < 8; ++i)
            dxf += line(i * 5, "KABEL");
        dxf += line(0, "KABEL") + line(100, "INNA");
        dxf += QStringLiteral("0\nLWPOLYLINE\n8\nKABEL\n90\n4\n70\n1\n10\n20\n20\n0\n10\n25\n20\n0\n10\n25\n20\n5\n10\n20\n20\n5\n");
        dxf += QStringLiteral("0\nINSERT\n8\nKABEL\n2\nSYM\n10\n40\n20\n40\n0\nTEXT\n8\nOPIS\n10\n0\n20\n50\n40\n2\n1\nabc\n0\nENDSEC\n0\nEOF\n");
        QFile f(dir_.filePath("kabel.dxf"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(dxf.toUtf8());
        f.close();
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(f.fileName()), QString());
        w.session.setLayerVisible(QStringLiteral("KABEL"), false);
        const auto total = [&] {
            double r = 0;
            for (const WholeLine &l : w.session.selected())
                r += l.length;
            return r;
        };
        const auto status = [&] { return w.statusBar()->currentMessage(); };
        w.selectLayer(QStringLiteral("KABEL"));
        QVERIFY(w.session.layerVisible(QStringLiteral("KABEL")));
        QCOMPARE(w.session.selected().size(), 9);
        QVERIFY(std::abs(total() - 100) < 1e-6);
        QVERIFY2(status().contains(QStringLiteral("Razem 100.00 m (w tym obwody 20.00 m), linie: 9, warstwa KABEL")), qPrintable(status()));
        QVERIFY(w.statusBar()->toolTip().contains(QStringLiteral("symbole i wypełnienia: 1")));
        // clicking a line takes it out of the total
        auto *map = w.findChild<MapView *>();
        map->fit();
        QTest::mouseClick(map, Qt::LeftButton, {}, map->box().toScreen(w.session.toWorld({5, 35})).toPoint());
        QVERIFY(std::abs(total() - 90) < 1e-6);
        // choosing another layer replaces the selection; a layer without lines changes nothing
        w.selectLayer(QStringLiteral("INNA"));
        QCOMPARE(w.session.selected().size(), 1);
        w.selectLayer(QStringLiteral("OPIS"));
        QVERIFY(status().contains(QStringLiteral("nie ma linii")));
        QCOMPARE(w.session.selected().size(), 1);
        QVERIFY(!w.session.modified());

        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        w.selectLayer(QStringLiteral("WODOCIAG"));
        QVERIFY(std::abs(total() - 130) < 0.02);
        QTest::qWait(50);
        shot(w, "12_layer.png");
        QTest::mouseClick(map, Qt::LeftButton, {}, QPoint(5, 5)); // nothing there
        QVERIFY(w.session.selected().isEmpty() && status().isEmpty() && w.statusBar()->toolTip().isEmpty());
    }

    void leadersOnPaper()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("leaders_r2010.dxf")), QString());
        w.addAllVertices();
        for (const PlacedLabel &l : w.findChild<MapView *>()->labels()) // numbers keep off the leaders
            for (const Prim &p : w.session.drawing().prims)
                for (qsizetype i = 1; p.leader && l.ok && i < p.pts.size(); ++i) {
                    const QLineF seg(w.session.toWorld(p.pts[i - 1]), w.session.toWorld(p.pts[i]));
                    for (int k = 0; k <= 50; ++k)
                        QVERIFY(!l.box.contains(seg.pointAt(k / 50.0)));
                }
        QTest::qWait(50);
        shot(w, "13_leaders.png");
        w.session.setSketch(500, 2.0);
        QPrinter pr(QPrinter::HighResolution);
        pr.setOutputFormat(QPrinter::PdfFormat);
        const QString pdf = qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/leaders.pdf");
        pr.setOutputFileName(pdf);
        printSession(pr, w.session, w.points, w.printSettings);
        QVERIFY(QFileInfo(pdf).size() > 3000);
        // deleting the layer takes its leaders along
        w.deleteLayer(QStringLiteral("OPISY"));
        const QString out = dir_.filePath("no_leaders.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        for (const Prim &p : readDxfFile(out).prims)
            QVERIFY(!p.leader);
        w.session.markSaved();
    }

    void hatchPolygons()
    {
        // a drawing made of hatches only, as exported by some GIS programs
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("hatches_r2010.dxf")), QString());
        QCOMPARE(w.makeLines(QStringLiteral("LINIE"), {}), QString());
        QVERIFY(w.session.state().added[0].segs.size() > 20);
        QTest::qWait(50);
        shot(w, "14_hatches.png");
        w.session.undo();
        w.selectLayer(QStringLiteral("DZIALKI"));
        QCOMPARE(w.session.selected().size(), 3);
        // next to real lines hatches are only a filling
        QFile f(data("hatches_r2010.dxf"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QByteArray dxf = f.readAll();
        const qsizetype at = dxf.indexOf("HATCH", dxf.indexOf("ENTITIES")) - 5;
        const qsizetype zero = dxf.lastIndexOf('0', dxf.indexOf("HATCH", at));
        dxf.insert(dxf.lastIndexOf('\n', zero) + 1, "0\nLINE\n5\nFFF1\n100\nAcDbEntity\n8\nDZIALKI\n100\nAcDbLine\n10\n5589400\n20\n5957890\n11\n5589450\n21\n5957890\n");
        QFile o(dir_.filePath("mixed.dxf"));
        QVERIFY(o.open(QIODevice::WriteOnly));
        o.write(dxf);
        o.close();
        QCOMPARE(w.openFile(o.fileName()), QString());
        QCOMPARE(w.session.targets().size(), 1);
        w.selectLayer(QStringLiteral("DZIALKI"));
        QCOMPARE(w.session.selected().size(), 1);
        QVERIFY(std::abs(w.session.selected()[0].length - 50) < 1e-6);
        // an unsupported file says what is inside
        QFile u(dir_.filePath("wipeout.dxf"));
        QVERIFY(u.open(QIODevice::WriteOnly));
        u.write("0\nSECTION\n2\nENTITIES\n0\nWIPEOUT\n8\n0\n0\nENDSEC\n0\nEOF\n");
        u.close();
        QVERIFY(w.openFile(u.fileName()).contains(QStringLiteral("WIPEOUT (1)")));
    }

    void pointLook()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        QCOMPARE(w.session.pointStyle().color, qRgb(0, 0, 0));
        QCOMPARE(w.session.pointStyle().shape, int(Session::PointStyle::Dot));
        QCOMPARE(w.session.pointStyle().mm, 0.1);
        // another sign comes with a size that can be seen
        for (QComboBox *b : w.findChildren<QComboBox *>())
            if (const int i = b->findText(QStringLiteral("Krzyżyk")); i >= 0) {
                b->setCurrentIndex(i);
                emit b->activated(i);
            }
        QCOMPARE(w.session.pointStyle().shape, int(Session::PointStyle::Cross));
        QCOMPARE(w.session.pointStyle().mm, 0.6);
        MainWindow next;
        QCOMPARE(next.session.pointStyle().shape, int(Session::PointStyle::Cross));
        QCOMPARE(next.session.pointStyle().mm, 0.6);
        // every sign in its colour on paper, 4 mm wide at 1:1000
        w.session.setSketch(1000, 2.0);
        ViewBox v;
        v.center = w.session.toWorld(w.session.state().points[0].v.p());
        v.scale = 10; // 1 mm on paper = 1 m = 10 px
        v.size = {200, 200};
        for (const int shape : {Session::PointStyle::Circle, Session::PointStyle::Dot, Session::PointStyle::Cross}) {
            w.session.setPointStyle({shape, 4.0, qRgb(0, 0, 255)});
            QImage img(200, 200, QImage::Format_RGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            RenderStyle st;
            st.point = labelSize(w.session, 1000, 2.0).marker * v.scale;
            QCOMPARE(st.point, 20.0);
            renderDrawing(p, w.session, v, st);
            p.end();
            const auto blue = [&](int x, int y) { const QColor c = img.pixelColor(x, y); return c.blue() > 200 && c.red() < 80; };
            QCOMPARE(blue(100, 100), shape != Session::PointStyle::Circle);
            QCOMPARE(blue(112, 112), shape != Session::PointStyle::Circle); // inside the dot, on the arm of the x
            QCOMPARE(blue(110, 96), shape == Session::PointStyle::Dot);
            // numbers keep off the sign
            for (const PlacedLabel &l : layoutLabels(w.session, 1000, 2.0))
                for (const SurveyPoint &q : w.session.state().points)
                    QVERIFY(!l.ok || !l.box.contains(w.session.toWorld(q.v.p())));
        }
        // the smallest dot, 0.1 mm, is still there on a 600 dpi printout
        w.session.setPointStyle({Session::PointStyle::Dot, 0.1, qRgb(0, 0, 0)});
        for (QDoubleSpinBox *b : w.findChildren<QDoubleSpinBox *>())
            if (b->toolTip().endsWith(QStringLiteral("na papierze")))
                QCOMPARE(b->minimum(), 0.1);
        QImage tiny(60, 60, QImage::Format_RGB32);
        tiny.fill(Qt::white);
        QPainter tp(&tiny);
        tp.setRenderHint(QPainter::Antialiasing);
        ViewBox tv = v;
        tv.scale = 600 / 25.4;
        tv.size = {60, 60};
        w.session.setHidesWithLines(false); // the points alone
        w.session.setAllVisible(false);
        w.session.setLayerVisible(QStringLiteral("PUNKTY"), true);
        RenderStyle ts;
        ts.point = labelSize(w.session, 1000, 2.0).marker * tv.scale;
        renderDrawing(tp, w.session, tv, ts);
        tp.end();
        int darkest = 255;
        for (int x = 25; x < 35; ++x)
            for (int y = 25; y < 35; ++y)
                darkest = std::min(darkest, tiny.pixelColor(x, y).lightness());
        QVERIFY2(darkest < 100, qPrintable(QString::number(darkest)));
        w.session.setAllVisible(true);
        w.session.setPointStyle({Session::PointStyle::Circle, 1.0, qRgb(0, 0, 0)});
        const QString out = dir_.filePath("black.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        QCOMPARE(d.layers[d.findLayer(QStringLiteral("PUNKTY"))].color & 0xffffff, aciColor(7) & 0xffffff);
        w.session.markSaved();
    }

    void pointsFollowLines()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        w.addAllVertices();
        Session &s = w.session;
        // one point away from everything and one in the middle of a cable
        const Prim *water = nullptr, *gas = nullptr;
        for (const Prim &p : s.drawing().prims) {
            const QString &l = s.drawing().layers[p.layer].name;
            water = !water && l == QStringLiteral("WODOCIAG") ? &p : water;
            gas = !gas && l == QStringLiteral("GAZ") ? &p : gas;
        }
        const QPointF mid = (water->verts[0].p() + water->verts[1].p()) / 2;
        TextPoints t;
        t.pts = {{QStringLiteral("srodek"), mid.y(), mid.x(), 0}, {QStringLiteral("wolny"), mid.y() + 500, mid.x(), 0}};
        QVERIFY(w.importPoints(t, {Crs::S6, false, false}).isEmpty());
        const auto visible = [&](const Vertex &v) {
            const auto shown = s.visiblePoints();
            for (int i = 0; i < shown.size(); ++i)
                if (std::hypot(s.state().points[i].v.x - v.x, s.state().points[i].v.y - v.y) < 0.02)
                    return shown[i];
            return false;
        };
        const Vertex middle{mid.x(), mid.y()}, away{mid.x(), mid.y() + 500};
        const auto all = s.visiblePoints().count(true);
        QCOMPARE(all, s.state().points.size());
        s.setLayerVisible(QStringLiteral("WODOCIAG"), false);
        for (const Vertex &v : water->verts)
            QVERIFY(!visible(v));
        QVERIFY(!visible(middle));
        QVERIFY(visible(away) && visible(gas->verts[0]));
        QCOMPARE(w.points.visibleRows().size(), s.visiblePoints().count(true)); // the printed list too
        // numbers of hidden points are not drawn and take no room
        const auto labels = layoutLabels(s, s.sketchScale(), s.labelMm());
        for (int i = 0; i < labels.size(); ++i)
            QCOMPARE(labels[i].shown, s.visiblePoints()[i]);
        // the same lines on a visible layer keep the points
        s.setLayerVisible(QStringLiteral("WODOCIAG"), true);
        QCOMPARE(s.visiblePoints().count(true), all);
        const auto corner = [&] { // shared by plots only
            for (const Prim &p : s.drawing().prims)
                if (s.drawing().layers[p.layer].name == QStringLiteral("DZIALKI"))
                    return p.verts[0];
            return Vertex{};
        }();
        QCOMPARE(w.makeLines(QStringLiteral("KOPIA"), {}), QString());
        s.setLayerVisible(QStringLiteral("DZIALKI"), false);
        QVERIFY(visible(corner));
        s.setLayerVisible(QStringLiteral("KOPIA"), false);
        QVERIFY(!visible(corner));
        s.setAllVisible(true);
        // only one cable: its points come along
        w.showOnlyLayers({QStringLiteral("WODOCIAG")});
        QVERIFY(visible(water->verts[0]) && visible(middle) && !visible(gas->verts[0]) && !visible(away));
        w.showOnlyLayers({QStringLiteral("PUNKTY")});
        QCOMPARE(s.visiblePoints().count(true), all);
        s.restoreVisible();
        QCOMPARE(s.visiblePoints().count(true), all);
        // switched off: points depend only on their own layer; saving always keeps them all
        s.setLayerVisible(QStringLiteral("WODOCIAG"), false);
        const QString out = dir_.filePath("follow.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        QCOMPARE(std::count_if(d.prims.cbegin(), d.prims.cend(), [](const Prim &p) { return p.type == Prim::Point; }), all);
        s.setHidesWithLines(false);
        QCOMPARE(s.visiblePoints().count(true), all);
        s.markSaved();
    }

    void changedTexts_data()
    {
        QTest::addColumn<QString>("file");
        QTest::newRow("r12") << QStringLiteral("texts_r12");
        QTest::newRow("r2010") << QStringLiteral("texts_r2010");
    }
    // Every kind of change looks the same after saving and reading the file again
    void changedTexts()
    {
        QFETCH(QString, file);
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/%1.dxf").arg(file)), QString());
        Session &s = w.session;
        QFile f(s.path());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString first = dir_.filePath("first.dxf");
        QCOMPARE(w.saveDxf(first), QString());
        QFile unchanged(first);
        QVERIFY(unchanged.open(QIODevice::ReadOnly));
        const QByteArray original = unchanged.readAll();
        QVERIFY(std::abs(original.size() - f.size()) < 10); // at most the next free handle differs
        const auto find = [&](const char *t) {
            for (int i = 0; i < s.drawing().prims.size(); ++i)
                if (s.drawing().prims[i].type == Prim::Text && s.drawing().prims[i].text.startsWith(QLatin1String(t)))
                    return MapView::TextRef{-1, i};
            return MapView::TextRef{};
        };
        const auto same = [&](const char *name) {
            const QString out = dir_.filePath("texts.dxf");
            const QString e = w.saveDxf(out);
            if (!e.isEmpty())
                return e;
            const Drawing d = readDxfFile(out);
            QVector<Prim> a, b;
            for (const Prim &p : s.drawing().prims)
                if (!s.drawing().isRemoved(p))
                    a << p;
            for (const Prim &p : d.prims)
                b << p;
            if (a.size() != b.size())
                return QStringLiteral("%1: %2 zamiast %3 obiektów").arg(QLatin1String(name)).arg(b.size()).arg(a.size());
            for (int i = 0; i < a.size(); ++i) {
                const QPointF at = a[i].pts[0] - b[i].pts[0], dir = a[i].dir - b[i].dir;
                if (a[i].text != b[i].text || std::hypot(at.x(), at.y()) > 1e-4 || std::hypot(dir.x(), dir.y()) > 1e-4 || std::abs(a[i].height - b[i].height) > 1e-6)
                    return QStringLiteral("%1: „%2” i „%3”, odległość %4, kierunek %5").arg(QLatin1String(name), a[i].text.left(20), b[i].text.left(20)).arg(std::hypot(at.x(), at.y())).arg(std::hypot(dir.x(), dir.y()));
            }
            return QString();
        };
        QCOMPARE(same("bez zmian"), QString());
        for (const char *t : {"lewy", "srodek", "prawy", "lustro", "pierwszy", "gruby"}) {
            const auto ref = find(t);
            if (!ref.valid()) {
                QVERIFY(file.endsWith(QStringLiteral("r12")));
                continue;
            }
            w.moveText(ref, {3.25, -1.5});
            QCOMPARE(same("przesunięty"), QString());
            w.turnText(ref, 25);
            QCOMPARE(same("obrócony"), QString());
            w.changeText(ref, QStringLiteral("%1 żółw {a}\\b").arg(QLatin1String(t)), 12.5, 0);
            QCOMPARE(same("zmieniony"), QString());
            const double before = map(w)->shapeOf(ref).height;
            w.sizeText(ref, 1.1);
            QVERIFY(std::abs(map(w)->shapeOf(ref).height - before * 1.1) < 1e-9);
            QCOMPARE(same("większy"), QString());
            w.changeText(ref, map(w)->shapeOf(ref).text, 12.5, 7);
            QVERIFY(std::abs(map(w)->shapeOf(ref).height - 7 * s.sketchScale() / 1000.0) < 1e-9);
            QCOMPARE(same("o podanej wysokości"), QString());
            QVERIFY(std::abs(std::atan2(map(w)->shapeOf(ref).dir.y(), map(w)->shapeOf(ref).dir.x()) * 180 / M_PI - 12.5) < 1e-6);
        }
        if (!qEnvironmentVariable("SHOTS").isEmpty()) {
            const QString copy = qEnvironmentVariable("SHOTS") + u'/' + file + QStringLiteral("_zmiana.dxf");
            QFile::remove(copy);
            QFile::copy(dir_.filePath("texts.dxf"), copy);
        }
        // both ways of changing the size work together, only the change of a single text is saved
        const auto other = find("inny");
        const double own = map(w)->shapeOf(other).height;
        for (QDoubleSpinBox *b : w.findChildren<QDoubleSpinBox *>())
            if (b->suffix() == QStringLiteral(" %"))
                b->setValue(200);
        QVERIFY(std::abs(map(w)->shapeOf(other).height - own * 2) < 1e-9);
        w.sizeText(other, 1.5);
        QVERIFY(std::abs(map(w)->shapeOf(other).height - own * 3) < 1e-9);
        s.setTextScale(1);
        QVERIFY(std::abs(map(w)->shapeOf(other).height - own * 1.5) < 1e-9);
        QCOMPARE(same("wielkość z obu miejsc"), QString());
        w.removeText(find("prawy"));
        QVERIFY(!find("prawy").valid() || s.drawing().isRemoved(s.drawing().prims[find("prawy").prim]));
        QCOMPARE(same("usunięty"), QString());
        // a changed text on a deleted or not exported layer goes with the layer
        w.changeText(find("inny"), QStringLiteral("inny 2"), 0, 0);
        const QString one = dir_.filePath("one_layer.dxf");
        QCOMPARE(w.exportLayer(QStringLiteral("OPISY"), one), QString());
        for (const Prim &p : readDxfFile(one).prims)
            QVERIFY(!p.text.startsWith(QStringLiteral("inny")));
        w.deleteLayer(QStringLiteral("INNE"));
        QCOMPARE(same("usunięta warstwa"), QString());
        // recovery, larger descriptions and undoing everything
        Session copy;
        copy.restore(s.toJson());
        QCOMPARE(copy.drawing().prims[find("lewy").prim].text, s.drawing().prims[find("lewy").prim].text);
        const double h = s.drawing().prims[find("lewy").prim].height;
        s.setTextScale(1.5);
        QVERIFY(std::abs(s.drawing().prims[find("lewy").prim].height - h * 1.5) < 1e-9);
        while (s.canUndo())
            s.undo();
        QVERIFY(std::abs(s.drawing().prims[find("lewy").prim].height - 2 * 1.5) < 1e-9); // 2 m in the file
        s.setTextScale(1);
        const QString back = dir_.filePath("back.dxf");
        QCOMPARE(w.saveDxf(back), QString());
        QFile b(back);
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), original); // byte for byte
        s.markSaved();
    }

    void formattedHeight()
    {
        // a height written inside a formatted text grows with it
        QFile f(data("texts_r2010.dxf"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QByteArray dxf = f.readAll();
        dxf.replace("pierwszy\\Pdrugi", "{\\H2.5;pierwszy}\\P\\H1.5x;drugi");
        QFile o(dir_.filePath("height.dxf"));
        QVERIFY(o.open(QIODevice::WriteOnly));
        o.write(dxf);
        o.close();
        MainWindow w;
        QCOMPARE(w.openFile(o.fileName()), QString());
        for (int i = 0; i < w.session.drawing().prims.size(); ++i)
            if (w.session.drawing().prims[i].text.startsWith(QStringLiteral("pierwszy")))
                w.sizeText({-1, i}, 2);
        const QString out = dir_.filePath("height_out.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        QFile r(out);
        QVERIFY(r.open(QIODevice::ReadOnly));
        QVERIFY(r.readAll().contains("{\\H5.0;pierwszy}\\P\\H1.5x;drugi"));
        w.session.markSaved();
    }

    static MapView *map(MainWindow &w) { return w.findChild<MapView *>(); }

    void notesOnMap()
    {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        Session &s = w.session;
        MapView *m = map(w);
        m->fit();
        m->setMode(MapView::Texts);
        const QPoint c = m->rect().center() + QPoint(0, -m->height() / 3);
        Note n;
        n.text = QStringLiteral("h = 1,50\ndrugi wiersz");
        n.at = s.toFile(m->box().toWorld(c));
        n.mm = 5;
        w.addNote(n);
        QCOMPARE(s.state().notes.size(), 1);
        QCOMPARE(m->chosenText().note, 0);
        const auto press = [&](QPoint a, QPoint b) {
            QTest::mousePress(m, Qt::LeftButton, {}, a);
            QTest::mouseMove(m, (a + b) / 2);
            QTest::mouseMove(m, b);
            QTest::mouseRelease(m, Qt::LeftButton, {}, b);
        };
        const auto middle = [&] { return m->box().toScreen(textFrame(m->shapeOf({0, -1}), 0).boundingRect().center()).toPoint(); };
        // drag, then turn by the handle to upright
        const QPointF before = s.state().notes[0].at;
        press(middle(), middle() + QPoint(30, 20));
        const QPointF by = (s.state().notes[0].at - before) * m->box().scale;
        QVERIFY2(std::hypot(by.x() - 30, by.y() + 20) < 0.01, qPrintable(QStringLiteral("%1 %2").arg(by.x()).arg(by.y())));
        const QPoint pivot = m->box().toScreen(s.toWorld(s.state().notes[0].at)).toPoint(), handle = m->textHandle().toPoint();
        const QPoint arm = handle - pivot;
        press(handle, pivot + QPoint(arm.y(), -arm.x()));
        QCOMPARE(s.state().notes[0].angle, 90.0);
        // point numbers and a second look at the saved file
        w.addAllVertices();
        m->grab();
        const QPolygonF frame = textFrame(m->shapeOf({0, -1}), 0);
        for (const PlacedLabel &l : m->labels())
            QVERIFY(!l.ok || !frame.intersects(QPolygonF(l.box)));
        QTest::qWait(50);
        shot(w, "17_texts.png");
        const QString out = dir_.filePath("notes.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        const Drawing d = readDxfFile(out);
        QVector<Prim> t;
        for (const Prim &p : d.prims)
            if (d.layers[p.layer].name == Session::noteLayer())
                t << p;
        QCOMPARE(t.size(), 2);
        QCOMPARE(t[1].text, QStringLiteral("drugi wiersz"));
        QVERIFY(std::abs(t[0].height - 5 * s.sketchScale() / 1000.0) < 1e-6);
        QVERIFY(std::abs(t[0].dir.y() - 1) < 1e-6);
        const TextShape shape = m->shapeOf({0, -1});
        QVERIFY(std::abs(s.toWorld(t[0].pts[0]).x() - (shape.at.x() + shape.height)) < 1e-4); // upright: rows go to the right
        // hiding and deleting its layer
        s.setLayerVisible(Session::noteLayer(), false);
        QVERIFY(m->find(QStringLiteral("drugi")).isEmpty());
        s.setLayerVisible(Session::noteLayer(), true);
        QCOMPARE(m->find(QStringLiteral("drugi")).size(), 1);
        // a text of the drawing: drag it and take it back
        m->fit();
        const auto ref = [&] {
            for (int i = 0; i < s.drawing().prims.size(); ++i)
                if (s.drawing().prims[i].text == QStringLiteral("124/1"))
                    return MapView::TextRef{-1, i};
            return MapView::TextRef{};
        }();
        const QPointF was = s.drawing().prims[ref.prim].pts[0];
        const QPoint on = m->box().toScreen(textFrame(m->shapeOf(ref), 0).boundingRect().center()).toPoint();
        press(on, on + QPoint(-25, 0));
        QCOMPARE(m->chosenText().prim, ref.prim);
        QVERIFY(std::abs((s.drawing().prims[ref.prim].pts[0].x() - was.x()) * m->box().scale + 25) < 0.01);
        s.undo();
        QCOMPARE(s.drawing().prims[ref.prim].pts[0], was);
        // Delete removes the chosen one
        QTest::mouseClick(m, Qt::LeftButton, {}, on);
        QTest::keyClick(m, Qt::Key_Delete);
        QVERIFY(s.drawing().isRemoved(s.drawing().prims[ref.prim]) && !m->chosenText().valid());
        w.deleteLayer(Session::noteLayer());
        QVERIFY(s.state().notes.isEmpty());
        s.markSaved();
    }

    void leadersOff()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        Session::State s = w.session.state();
        s.points[1].moved = true;
        s.points[1].label = {-14, 20};
        w.session.apply(s);
        const auto label = [&] { return layoutLabels(w.session, 1000, 2)[1]; };
        const PlacedLabel with = label();
        QVERIFY(with.ok && with.leader);
        w.setLeaders({1}, false);
        QVERIFY(label().ok && !label().leader);
        QCOMPARE(label().box, with.box); // the number stays where it was
        Session r;
        r.restore(w.session.toJson());
        QVERIFY(r.state().points[1].noLeader && !r.state().points[0].noLeader);
        w.setLeaders({1}, true);
        QVERIFY(label().leader);
        w.session.markSaved();
    }

    void sheetsOnMap()
    {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        w.session.setSketch(250, 1.5);
        MapView *m = map(w);
        m->fit();
        QAction *tool = nullptr;
        for (QAction *a : w.actions())
            if (a->text() == QStringLiteral("Arkusze do wydruku"))
                tool = a;
        QVERIFY(tool);
        tool->trigger();
        QCOMPARE(m->mode(), MapView::Sheets);
        PrintSettings &o = w.printSettings;
        o.landscape = false;
        const auto area = [&](int i) { return sheetArea(o, o.sheets[i], 250); };
        const auto px = [&](QPointF world) { return m->box().toScreen(world).toPoint(); };
        const QPoint c = m->rect().center() - QPoint(m->width() / 6, 0);
        QTest::mouseClick(m, Qt::LeftButton, {}, c);
        QCOMPARE(o.sheets.size(), 1);
        QVERIFY(std::abs(area(0).width() - 190 * 0.25) < 1e-6 && std::abs(area(0).height() - 277 * 0.25) < 1e-6); // A4 without margins
        // the second one sticks to the first: no gap and the same height
        QTest::mouseClick(m, Qt::LeftButton, {}, px({area(0).right() + area(0).width() / 2, area(0).center().y()}) + QPoint(5, 4));
        QCOMPARE(o.sheets.size(), 2);
        QVERIFY(std::abs(area(1).left() - area(0).right()) < 1e-6 && std::abs(area(1).top() - area(0).top()) < 1e-6);
        // a click on a sheet chooses it, dragging moves it, R turns it
        QTest::mouseClick(m, Qt::LeftButton, {}, px(area(0).center()));
        QCOMPARE(o.sheets.size(), 2);
        QCOMPARE(m->chosenSheet(), 0);
        QTest::keyClick(m, Qt::Key_R);
        QVERIFY(o.sheets[0].landscape && !o.sheets[1].landscape);
        const QPointF was = o.sheets[0].center;
        const QPoint from = px(was - QPointF(area(0).width() / 3, 0));
        QTest::mousePress(m, Qt::LeftButton, {}, from);
        QTest::mouseMove(m, from + QPoint(-20, -20));
        QTest::mouseMove(m, from + QPoint(-40, -45));
        QTest::mouseRelease(m, Qt::LeftButton, {}, from + QPoint(-40, -45));
        QVERIFY(o.sheets[0].center != was);
        w.addAllVertices();
        QTest::qWait(50);
        shot(w, "18_sheets.png");
        for (QComboBox *b : w.findChildren<QComboBox *>())
            if (const int i = b->findText(QStringLiteral("Puste miejsce")); i >= 0 && b->isVisible()) {
                b->setCurrentIndex(i);
                emit b->activated(i);
            }
        QVERIFY(!o.footer && o.space == 30);
        QTest::qWait(50);
        shot(w, "20_space.png");
        {
            PrintDialog empty(w.session, w.points, o, {}, &w);
            empty.show();
            QTest::qWait(50);
            shot(empty, "21_space_print.png");
            QVERIFY2(empty.minimumSizeHint().height() <= 720, qPrintable(QString::number(empty.minimumSizeHint().height()))); // fits a 768 px laptop screen
        }
        o.space = 0;
        // an empty place at the bottom makes the sheets lower; they still touch
        {
            PrintSettings g;
            const double w4 = 190 * 0.25, h4 = 277 * 0.25;
            const QPointF at(1000, 2000);
            g.sheets = {{at, false}, {at + QPointF(w4, 0), false}, {at + QPointF(0, -h4), false}, {at + QPointF(w4, -h4), false}, {at + QPointF(500, 500), false}};
            const auto grid = [](const PrintSettings &p, int scale) { // a 2 x 2 block without gaps, equal edges
                const QRectF a = sheetArea(p, p.sheets[0], scale), b = sheetArea(p, p.sheets[1], scale), c = sheetArea(p, p.sheets[2], scale), e = sheetArea(p, p.sheets[3], scale);
                const auto same = [](double x, double y) { return std::abs(x - y) < 1e-6; };
                return same(a.right(), b.left()) && same(a.top(), b.top()) && same(a.top(), c.bottom()) && same(a.left(), c.left()) && same(c.right(), e.left()) && same(b.top(), e.bottom());
            };
            QVERIFY(grid(g, 250));
            PrintSettings s2 = g;
            s2.space = 40;
            QVERIFY(!grid(s2, 250));
            keepTogether(g, 250, s2, 250);
            QVERIFY(grid(s2, 250));
            QVERIFY(std::abs(sheetArea(s2, s2.sheets[0], 250).height() - 237 * 0.25) < 1e-6);
            QCOMPARE(s2.sheets[0].center, at);
            QCOMPARE(s2.sheets[4].center, at + QPointF(500, 500)); // on its own: stays
            PrintSettings s3 = s2;
            s3.paper = QPageSize::A3;
            keepTogether(s2, 250, s3, 500);
            QVERIFY(grid(s3, 500));
            PrintSettings s4 = s3;
            s4.footer = true;
            keepTogether(s3, 500, s4, 500);
            QVERIFY(grid(s4, 500));
            QCOMPARE(sheetFor(s4).foot.height(), 18.0); // the title block goes before the empty place
        }
        // nothing at all is drawn in the empty place
        {
            PrintSettings e;
            e.space = 60;
            const QString file = qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/space.pdf");
            QPrinter q(QPrinter::HighResolution);
            q.setOutputFormat(QPrinter::PdfFormat);
            q.setOutputFileName(file);
            QCOMPARE(printSession(q, w.session, w.points, e).pages, 1);
            QCOMPARE(sheetFor(e).map.bottom(), 297.0 - 10 - 60);
        }
        // every sheet is a page of its own size, showing its own place
        o.footer = true;
        o.table = true;
        const QString pdf = qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/sheets.pdf");
        QPrinter pr(QPrinter::HighResolution);
        pr.setOutputFormat(QPrinter::PdfFormat);
        pr.setOutputFileName(pdf);
        const PrintResult r = printSession(pr, w.session, w.points, o);
        QVERIFY(r.pages >= 3);
        QVERIFY(QFileInfo(pdf).size() > 5000);
        PrintDialog d(w.session, w.points, o, {}, &w);
        d.show();
        auto *preview = d.findChild<SheetPreview *>();
        preview->setPage(1);
        QTest::qWait(50);
        shot(d, "19_sheets_print.png");
        const QPointF second = o.sheets[1].center, first = o.sheets[0].center;
        QTest::mousePress(preview, Qt::LeftButton, {}, preview->rect().center());
        QTest::mouseMove(preview, preview->rect().center() + QPoint(30, 0));
        QTest::mouseRelease(preview, Qt::LeftButton, {}, preview->rect().center() + QPoint(30, 0));
        QVERIFY(o.sheets[1].center.x() < second.x() && o.sheets[0].center == first);
        d.close();
        m->setFocus();
        QTest::mouseClick(m, Qt::LeftButton, {}, px(o.sheets[1].center));
        QCOMPARE(m->chosenSheet(), 1);
        QTest::keyClick(m, Qt::Key_Delete);
        QCOMPARE(o.sheets.size(), 1);
        QVERIFY(w.session.state().added.isEmpty());
        w.session.markSaved();
        // another drawing starts without sheets
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QVERIFY(w.printSettings.sheets.isEmpty());
    }

    // A casing 0.5 m wide drawn over a cable, thin and thick lines, and a point of the file
    QString linesFile(const char *name)
    {
        const QString path = dir_.filePath(QLatin1String(name));
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            return {};
        const auto layer = [](const char *n, int aci, int lw) { return QByteArray("0\nLAYER\n100\nAcDbSymbolTableRecord\n100\nAcDbLayerTableRecord\n2\n") + n + "\n70\n0\n62\n" + QByteArray::number(aci) + "\n6\nCONTINUOUS\n370\n" + QByteArray::number(lw) + "\n"; };
        const auto poly = [](const char *n, double y, const QByteArray &extra) {
            return QByteArray("0\nLWPOLYLINE\n100\nAcDbEntity\n8\n") + n + "\n" + extra + "10\n100.0\n20\n" + QByteArray::number(y) + "\n10\n120.0\n20\n" + QByteArray::number(y) + "\n";
        };
        f.write("0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n0\nENDSEC\n0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nLAYER\n70\n4\n" + layer("0", 7, -3) + layer("KABEL", 1, 50) + layer("OBUDOWA", 5, -3) + layer("CIENKA", 3, -3)
                + "0\nENDTAB\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n" + poly("KABEL", 100, "90\n2\n70\n0\n") + poly("OBUDOWA", 100, "90\n2\n70\n0\n43\n0.5\n")
                + poly("CIENKA", 104, "90\n2\n70\n0\n") + poly("CIENKA", 108, "370\n100\n90\n2\n70\n0\n") + "0\nPOINT\n8\nCIENKA\n10\n110.0\n20\n112.0\n0\nENDSEC\n0\nEOF\n");
        return path;
    }
    // Height of the coloured stripe in the middle of the drawing at this place [px of paper, 20 per mm]
    static int stripe(const Session &s, double y, QRgb *middle = nullptr)
    {
        QImage i(800, 800, QImage::Format_RGB32);
        i.fill(Qt::white);
        QPainter p(&i);
        ViewBox v;
        v.size = i.size();
        v.center = {110, y};
        v.scale = 1000.0 / s.sketchScale() * 20;
        RenderStyle st;
        st.line = 0.18 * 20;
        st.mm = 20;
        st.thin = 1.8;
        renderDrawing(p, s, v, st);
        p.end();
        if (middle)
            *middle = i.pixel(400, 400);
        int n = 0;
        for (int k = 0; k < 800; ++k)
            n += qGray(i.pixel(300, k)) < 200;
        return n;
    }

    void lineWidthsAndOrder()
    {
        MainWindow w;
        w.show();
        const QString path = linesFile("linie.dxf");
        QCOMPARE(w.openFile(path), QString());
        w.session.setSketch(100, 2);
        const auto near = [](int a, double b) { return std::abs(a - b) <= 2; };
        QRgb c = 0;
        QVERIFY(near(stripe(w.session, 100, &c), 100)); // 0.5 m is 5 mm at 1:100
        QVERIFY(qBlue(c) > 200 && qRed(c) < 60);        // the casing hides the cable, as in the file
        QVERIFY(near(stripe(w.session, 104), 3.6));     // no width given
        QVERIFY(near(stripe(w.session, 108), 20));      // 1 mm of its own
        w.session.setLineWeights(false);
        QVERIFY(near(stripe(w.session, 100), 3.6) && near(stripe(w.session, 108), 3.6));
        w.session.setLineWeights(true);
        // the casing goes under the cable; undone and done again
        w.stackLayers({QStringLiteral("OBUDOWA")}, -1);
        QVERIFY(near(stripe(w.session, 100, &c), 100));
        QVERIFY(qRed(c) > 200 && qBlue(c) < 60);
        shot(w, "casing.png");
        w.session.undo();
        stripe(w.session, 100, &c);
        QVERIFY(qBlue(c) > 200);
        w.session.redo();
        // colours only on the sketch; the file keeps its own
        w.session.colorLayers({QStringLiteral("KABEL")}, qRgb(0, 150, 0));
        stripe(w.session, 100, &c);
        QCOMPARE(c, qRgb(0, 150, 0));
        const QString project = dir_.filePath("linie.geoszkic"), saved = dir_.filePath("linie zapis.dxf");
        QCOMPARE(w.saveProject(project), QString());
        QCOMPARE(w.saveDxf(saved), QString());
        QFile a(path), b(saved);
        QVERIFY(a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly));
        QCOMPARE(a.readAll(), b.readAll());
        {
            MainWindow n;
            QCOMPARE(n.openProject(project), QString());
            n.session.setSketch(100, 2);
            stripe(n.session, 100, &c);
            QCOMPARE(c, qRgb(0, 150, 0));
            // the next drawing has the casing at the back from the start, and nothing to save
            QCOMPARE(n.openFile(path), QString());
            n.session.setSketch(100, 2);
            stripe(n.session, 100, &c);
            QVERIFY(qRed(c) > 200 && qBlue(c) < 60);
            QVERIFY(!n.session.modified() && !n.session.canUndo());
            n.stackLayers({QStringLiteral("OBUDOWA")}, 0);
            QCOMPARE(n.openFile(path), QString());
            n.session.setSketch(100, 2);
            stripe(n.session, 100, &c);
            QVERIFY(qBlue(c) > 200);
        }
        w.session.colorLayers({QStringLiteral("KABEL")}, {});
        stripe(w.session, 100, &c);
        QVERIFY(qRed(c) > 200);
        // over everything: also over lines and texts added in the program
        {
            MainWindow n;
            n.show();
            QCOMPARE(n.openFile(linesFile("wierzch.dxf")), QString());
            n.session.setSketch(100, 2);
            LinesOptions all;
            all.openToo = true;
            QCOMPARE(n.makeLines(QStringLiteral("LINIE"), all), QString());
            n.session.colorLayers({QStringLiteral("LINIE")}, qRgb(10, 10, 10));
            stripe(n.session, 100, &c);
            QCOMPARE(c, qRgb(10, 10, 10));
            n.stackLayers({QStringLiteral("KABEL")}, 1);
            stripe(n.session, 100, &c);
            QVERIFY(qRed(c) > 200 && qBlue(c) < 60);
            n.stackLayers({QStringLiteral("LINIE")}, 1); // the last one asked for wins
            stripe(n.session, 100, &c);
            QCOMPARE(c, qRgb(10, 10, 10));
            n.stackLayers({QStringLiteral("OBUDOWA")}, 1);
            stripe(n.session, 100, &c);
            QVERIFY(qBlue(c) > 200);
            QStringList labels;
            for (const Session::LayerInfo &l : n.session.layerList())
                labels << l.label();
            QCOMPARE(labels.filter(QStringLiteral("↑")).size(), 3);
            QVERIFY(labels.filter(QStringLiteral("↓")).isEmpty());
        }
        // an attached drawing keeps its widths
        MainWindow j;
        QCOMPARE(j.openFile(linesFile("drugi.dxf")), QString());
        QCOMPARE(j.attachDxf(path, true), QString());
        int wide = 0, thick = 0;
        for (const Prim &p : j.session.drawing().prims) {
            wide += std::abs(p.wide - 0.5) < 1e-9;
            thick += p.mm == 1;
        }
        QCOMPARE(wide, 2);
        QCOMPARE(thick, 2);
    }

    void pointsOfTheFile()
    {
        // they look like the points of the user, whatever sign is chosen
        MainWindow w;
        QCOMPARE(w.openFile(linesFile("punkt.dxf")), QString());
        w.session.setSketch(100, 2);
        const auto dark = [&](int shape, QPoint at) {
            w.session.setPointStyle({shape, 4, qRgb(0, 0, 0)});
            QImage i(200, 200, QImage::Format_RGB32);
            i.fill(Qt::white);
            QPainter p(&i);
            ViewBox v;
            v.size = i.size();
            v.center = {110, 112};
            v.scale = 200;
            RenderStyle st;
            st.point = 40;
            st.line = 4;
            renderDrawing(p, w.session, v, st);
            return qGray(i.pixel(QPoint(100, 100) + at)) < 200;
        };
        using P = Session::PointStyle;
        QVERIFY(dark(P::Dot, {0, 0}) && dark(P::Dot, {25, 0}) && dark(P::Dot, {20, 20}));
        QVERIFY(!dark(P::Circle, {0, 0}) && dark(P::Circle, {40, 0}));
        QVERIFY(dark(P::Cross, {25, 25}) && !dark(P::Cross, {30, 0})); // x, not +
    }

    void shiftedSign()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        w.session.setSketch(500, 2);
        MapView *m = map(w);
        m->fit();
        const auto pt = [&]() -> const SurveyPoint & { return w.session.state().points[3]; };
        const Vertex place = pt().v;
        const QStringList row = w.points.row(3);
        const QPoint at = m->box().toScreen(w.session.toWorld(place.p())).toPoint(), to = at + QPoint(25, 18);
        m->startShifting(3);
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("nowe miejsce")));
        QTest::keyClick(m, Qt::Key_Escape); // nothing happens
        QTest::mouseClick(m, Qt::LeftButton, {}, to);
        QVERIFY(pt().shift.isNull());
        m->startShifting(3);
        QTest::mouseClick(m, Qt::LeftButton, {}, to);
        QVERIFY(!pt().shift.isNull());
        QVERIFY(QLineF(m->box().toScreen(w.session.toWorld(pt().seen())), to).length() < 1.5);
        shot(w, "shifted_sign.png");
        // the true place everywhere else
        QCOMPARE(pt().v.p(), place.p());
        QCOMPARE(w.points.row(3), row);
        QVERIFY(QLineF(layoutLabels(w.session, 500, 2)[3].box.center(), w.session.toWorld(pt().seen())).length() < QLineF(layoutLabels(w.session, 500, 2)[3].box.center(), w.session.toWorld(place.p())).length());
        const QString dxf = dir_.filePath("przesuniety.dxf"), project = dir_.filePath("przesuniety.geoszkic");
        QCOMPARE(w.saveDxf(dxf), QString());
        QCOMPARE(w.saveProject(project), QString());
        MainWindow n;
        QCOMPARE(n.openFile(dxf), QString());
        QVERIFY(QLineF(n.session.state().points[3].v.p(), place.p()).length() < 1e-6);
        QCOMPARE(n.openProject(project), QString());
        QVERIFY(QLineF(n.session.state().points[3].seen(), pt().seen()).length() < 1e-9);
        // hidden with the line it really lies on
        QCOMPARE(w.session.visiblePoints().count(true), w.session.state().points.size());
        w.session.undo();
        QVERIFY(pt().shift.isNull());
    }

    void listOnTheSheet()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        PrintSettings &o = w.printSettings;
        o.landscape = true;
        o.inside = true;
        o.north = true;
        const Sheet sh = sheetFor(o);
        const QRectF whole(QPointF(), sh.map.size());
        const QRectF at = listOnSheet(w.session, w.points, o);
        QVERIFY(at.width() > 20 && at.height() > 20 && whole.contains(at));
        const auto print = [&](const char *name) {
            QPrinter pr(QPrinter::HighResolution);
            pr.setOutputFormat(QPrinter::PdfFormat);
            pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + u'/' + QLatin1String(name));
            return printSession(pr, w.session, w.points, o).pages;
        };
        QCOMPARE(print("list_inside.pdf"), 1); // no page of its own
        // larger text, more columns: still on the sheet
        o.listMm = 3;
        const QRectF big = listOnSheet(w.session, w.points, o);
        QVERIFY(big.width() * big.height() > at.width() * at.height() && whole.contains(big));
        o.listMm = 2;
        {
            PrintDialog d(w.session, w.points, o, {}, &w);
            d.show();
            auto *pv = d.findChild<SheetPreview *>();
            QCoreApplication::processEvents();
            shot(d, "list_dialog.png");
            const double k = pv->pixelsPerMm();
            const QSizeF z = sh.paper.size() * k;
            const QPointF from((pv->width() - z.width()) / 2, (pv->height() - z.height()) / 2);
            const auto px = [&](QPointF mm) { return (from + (sh.map.topLeft() + mm) * k).toPoint(); };
            const auto drag = [&](QPoint a, QPoint b) {
                QTest::mousePress(pv, Qt::LeftButton, {}, a);
                QTest::mouseMove(pv, (a + b) / 2);
                QTest::mouseMove(pv, b);
                QTest::mouseRelease(pv, Qt::LeftButton, {}, b);
            };
            const QPointF want(60, 40);
            const auto centre = o.center;
            drag(px(at.topLeft() + QPointF(5, 5)), px(want + QPointF(5, 5)));
            QVERIFY(o.list);
            QVERIFY(QLineF(*o.list, want).length() < 1.5);
            QCOMPARE(o.center.has_value(), centre.has_value()); // the drawing did not move
            drag(px(want + QPointF(5, 5)), px({-300, -300})); // stops at the edge
            QCOMPARE(*o.list, QPointF(0, 0));
            drag(px({sh.map.width() - 20, sh.map.height() / 2}), px({sh.map.width() - 40, sh.map.height() / 2})); // beside the list: the drawing
            QVERIFY(o.center);
        }
        const PrintSettings back = printSettingsFrom(toJson(o));
        QVERIFY(back.inside && back.list == o.list);
        // every sheet has the points that lie on it, at a place of its own
        const QPointF c = w.session.visibleBox().center();
        w.session.setSketch(250, 2);
        o.sheets = {{c - QPointF(60, 0), false}, {c + QPointF(60, 0), false, QPointF(10, 12)}, {c + QPointF(900, 0), false}};
        QVERIFY(!listOnSheet(w.session, w.points, o.at(0)).isEmpty());
        QCOMPARE(listOnSheet(w.session, w.points, o.at(1)).topLeft(), QPointF(10, 12));
        QVERIFY(listOnSheet(w.session, w.points, o.at(2)).isEmpty()); // no points there
        const PrintSettings many = printSettingsFrom(toJson(o));
        QVERIFY(!many.sheets[0].list && many.sheets[1].list == QPointF(10, 12));
        QCOMPARE(print("list_sheets.pdf"), 3);
    }

    void savedPointsComeBack_data()
    {
        QTest::addColumn<QString>("name");
        for (const char *n : {"barwice_pl2000_strefa5", "blocks_r12", "blocks_r2010"})
            QTest::newRow(n) << QString::fromLatin1(n) + QStringLiteral(".dxf");
    }
    void savedPointsComeBack()
    {
        QFETCH(QString, name);
        MainWindow w;
        QCOMPARE(w.openFile(data(qPrintable(name))), QString());
        w.session.setSketch(500, 2);
        w.addAllVertices();
        QVERIFY(w.session.state().points.size() > 4);
        { // one number placed by hand, one without its line
            Session::State s = w.session.state();
            s.points[1].moved = true;
            s.points[1].label = {9, 7};
            s.points[2].noLeader = true;
            s.points[2].moved = true;
            s.points[2].label = {-8, 6};
            s.points[0].nr = QStringLiteral("Aż-1");
            w.session.apply(std::move(s));
        }
        const auto before = w.session.state().points;
        const auto was = layoutLabels(w.session, 500, 2, true);
        const QString dxf = dir_.filePath(QStringLiteral("wraca_") + name);
        QCOMPARE(w.saveDxf(dxf), QString());

        const auto check = [&](MainWindow &n) {
            const auto &now = n.session.state().points;
            QCOMPARE(now.size(), before.size());
            QCOMPARE(n.session.drawing().prims.size(), w.session.drawing().prims.size()); // not there twice
            const auto l = layoutLabels(n.session, n.session.sketchScale(), n.session.labelMm(), true);
            for (qsizetype i = 0; i < now.size(); ++i) {
                QCOMPARE(now[i].nr, before[i].nr);
                QCOMPARE(now[i].layer, before[i].layer);
                QVERIFY(QLineF(now[i].v.p(), before[i].v.p()).length() < 1e-6 && std::abs(now[i].v.z - before[i].v.z) < 1e-6);
                QVERIFY2(QLineF(l[i].box.center(), was[i].box.center()).length() < 0.35, qPrintable(now[i].nr)); // a third of the height
                QCOMPARE(l[i].leader, was[i].leader);
            }
        };
        MainWindow n;
        QCOMPARE(n.openFile(dxf), QString());
        QVERIFY(!n.session.modified() && !n.session.canUndo());
        QCOMPARE(n.pointLayer(), before[0].layer);
        check(n);
        // saved and opened once more, with one point added
        const QString second = dir_.filePath(QStringLiteral("wraca2_") + name);
        n.addStakes();
        QCOMPARE(n.saveDxf(second), QString());
        MainWindow m;
        QCOMPARE(m.openFile(second), QString());
        QCOMPARE(m.session.state().points.size(), n.session.state().points.size());
        QCOMPARE(m.session.drawing().prims.size(), w.session.drawing().prims.size());
        // the height of the numbers does not stay for another drawing
        m.session.setSketch(500, 7);
        QCOMPARE(m.openFile(data("szczecinek_pl2000_strefa6.dxf")), QString());
        QCOMPARE(m.session.labelMm(), 2.0);
        QVERIFY(m.session.state().points.isEmpty());

        // a project on such a file
        const QString project = dir_.filePath(name + QStringLiteral(".geoszkic"));
        MainWindow p;
        QCOMPARE(p.openFile(dxf), QString());
        QCOMPARE(p.saveProject(project), QString());
        MainWindow q;
        QCOMPARE(q.openProject(project), QString());
        check(q);
        QCOMPARE(q.attachDxf(data("hatches_r2010.dxf"), true), QString());
        QCOMPARE(q.session.state().points.size(), before.size());
        // and one made by an older version: there the points were only a part of the drawing
        QFile f(project), raw(dxf);
        QVERIFY(f.open(QIODevice::ReadOnly) && raw.open(QIODevice::ReadOnly));
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object(), work = o["work"].toObject();
        f.close();
        work.remove("taken");
        work["points"] = QJsonArray();
        work["loose"] = QJsonArray();
        work["scale"] = 500;
        work["labelMm"] = 2;
        work["content"] = QString::fromLatin1(QCryptographicHash::hash(raw.readAll(), QCryptographicHash::Sha1).toHex());
        o["work"] = work;
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(o).toJson());
        f.close();
        {
            MainWindow old;
            QCOMPARE(old.openProject(project), QString());
            check(old);
        }
        // also when the DXF was saved again later, and some of the points are in the project too
        work["content"] = QStringLiteral("0");
        const QJsonArray mine{QStringLiteral("moj"), before[3].v.x, before[3].v.y, before[3].v.z, false, 0, 0, before[3].layer, false};
        QJsonArray list; // a list in braces with one list in it is that list itself for some compilers
        list.push_back(mine);
        work["points"] = list;
        o["work"] = work;
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(o).toJson());
        f.close();
        MainWindow old;
        QCOMPARE(old.openProject(project), QString());
        QCOMPARE(old.session.state().points.size(), before.size()); // the shared one is not doubled
        QCOMPARE(old.session.state().points[0].nr, QStringLiteral("moj"));
    }

    void otherPointsStay()
    {
        // points and texts of other programs are left alone, byte for byte
        for (const char *n : {"barwice_pl2000_strefa5.dxf", "blocks_r12.dxf", "texts_r2010.dxf", "leaders_r2010.dxf"}) {
            QVector<SavedPoint> p;
            QVERIFY(takeSavedPoints(readDxfFile(data(n)), p).isEmpty() && p.isEmpty());
        }
        QVector<SavedPoint> p;
        const QByteArray file = "0\nSECTION\n2\nENTITIES\n0\nPOINT\n8\nA\n10\n1.0\n20\n2.0\n0\nTEXT\n8\nA\n10\n1.0\n20\n2.0\n40\n1.0\n1\n7\n0\nLINE\n8\nA\n10\n0.0\n20\n0.0\n11\n5.0\n21\n5.0\n0\nENDSEC\n0\nEOF\n";
        QVERIFY(takeSavedPoints(readDxf(file), p).isEmpty());
        // a file with nothing but such points stays a drawing
        QFile f(dir_.filePath("same punkty.dxf"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("0\nSECTION\n2\nENTITIES\n0\nPOINT\n8\nA\n10\n1.0\n20\n2.0\n0\nTEXT\n8\nA\n10\n1.0\n20\n2.0\n40\n1.0\n1\n7\n72\n5\n11\n2.0\n21\n2.0\n0\nENDSEC\n0\nEOF\n");
        f.close();
        MainWindow w;
        QCOMPARE(w.openFile(f.fileName()), QString());
        QCOMPARE(w.session.savedPoints(), 0);
    }

    void numbersAlwaysShown()
    {
        QCOMPARE(Session().labelMm(), 2.0);
        QVERIFY(kScales.contains(50));
        {
            QSettings().setValue(QStringLiteral("point/text"), 0.5); // stored by an older version without asking
            MainWindow w;
            QCOMPARE(w.session.labelMm(), 2.0);
            QSettings().setValue(QStringLiteral("point/text"), 1.5); // chosen
            MainWindow v;
            QCOMPARE(v.session.labelMm(), 1.5);
            QSettings().setValue(QStringLiteral("point/height"), 0.5);
            MainWindow u;
            QCOMPARE(u.session.labelMm(), 0.5);
        }
        QSettings().setValue(QStringLiteral("point/stake"), 3);
        MainWindow w;
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addStakes();
        const auto l = layoutLabels(w.session, 5000, 2.5); // far too small a scale
        int forced = 0;
        for (qsizetype i = 0; i < l.size(); ++i) {
            QVERIFY(l[i].ok);
            forced += l[i].forced;
            const QPointF p = w.session.toWorld(w.session.state().points[i].v.p());
            QVERIFY(QLineF(p, l[i].box.center()).length() < 40 * 2.5 * 5);
        }
        QVERIFY(forced > 0);
    }

    void northAndList()
    {
        MainWindow w;
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addStakes();
        PrintSettings o;
        o.table = true;
        o.north = true;
        o.listMm = 5;
        const auto pages = [&](const char *name) {
            QPrinter pr(QPrinter::HighResolution);
            pr.setOutputFormat(QPrinter::PdfFormat);
            pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + u'/' + QLatin1String(name));
            return printSession(pr, w.session, w.points, o).pages;
        };
        const int large = pages("north_5mm.pdf");
        const PrintSettings back = printSettingsFrom(toJson(o));
        QVERIFY(back.north && back.listMm == 5);
        o.listMm = 2;
        QVERIFY(pages("north_2mm.pdf") < large);
        // the arrow is in the upper right corner and only there
        const auto corner = [&](bool on) {
            w.printSettings.north = on;
            PrintDialog d(w.session, w.points, w.printSettings, {}, &w);
            auto *pv = d.findChild<SheetPreview *>();
            pv->resize(700, 900);
            const QImage i = pv->grab().toImage();
            const double k = pv->pixelsPerMm(), r = i.devicePixelRatio();
            const QRectF m = sheetFor(w.printSettings).map;
            const QSizeF z = sheetFor(w.printSettings).paper.size() * k;
            const QPointF from((pv->width() - z.width()) / 2, (pv->height() - z.height()) / 2);
            int n = 0;
            for (double x = m.right() - 14; x < m.right() - 4; x += 0.4)
                for (double y = m.top() + 4; y < m.top() + 26; y += 0.4)
                    n += qGray(i.pixel(((from + QPointF(x, y) * k) * r).toPoint())) < 60;
            return n;
        };
        QCOMPARE(corner(false), 0);
        QVERIFY(corner(true) > 40);
    }

    void copiedTexts()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("texts_r2010.dxf")), QString());
        MapView *m = map(w);
        m->setMode(MapView::Texts);
        int prim = -1;
        for (int i = 0; i < w.session.drawing().prims.size() && prim < 0; ++i)
            if (w.session.drawing().prims[i].src >= 0)
                prim = i;
        QVERIFY(prim >= 0);
        const TextShape was = m->shapeOf({-1, prim});
        if (QGuiApplication::platformName() != QLatin1String("offscreen"))
            QSKIP("schowek"); // else it would replace the real clipboard
        m->chooseText({-1, prim});
        QTest::keyClick(m, Qt::Key_C, Qt::ControlModifier);
        const QPoint at(120, 90);
        QTest::mouseMove(m, at);
        QTest::keyClick(m, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(w.session.state().notes.size(), 1);
        const Note &n = w.session.state().notes[0];
        QCOMPARE(n.text, was.text);
        const TextShape now = textShape(w.session, n);
        QVERIFY(std::abs(now.height - was.height) < 1e-9 && std::abs(QPointF::dotProduct(now.dir, was.dir) - 1) < 1e-9);
        QVERIFY(QLineF(m->box().toScreen(w.session.toWorld(n.at)), at).length() < 2);
        // a copy of the copy, then words from another program
        QTest::keyClick(m, Qt::Key_C, Qt::ControlModifier);
        w.pasteText(n.at + QPointF(3, 3));
        QCOMPARE(w.session.state().notes[1].text, was.text);
        QApplication::clipboard()->setText(QStringLiteral("  z zewnątrz "));
        w.pasteText({1, 2});
        QCOMPARE(w.session.state().notes[2].text, QStringLiteral("z zewnątrz"));
        w.session.undo();
        QCOMPARE(w.session.state().notes.size(), 2);
    }

    void textLibrary()
    {
        QCOMPARE(MainWindow::library().size(), 3);
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.session.setSketch(500, 2);
        MapView *m = map(w);
        m->setMode(MapView::Texts);
        m->fit();
        // the window for a new text: a description from the list, one more of the user, a leader
        bool seen = false;
        QTimer::singleShot(200, this, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto *list = d->findChild<QListWidget *>();
            auto *edit = d->findChild<QPlainTextEdit *>();
            QStringList names;
            for (QPushButton *b : d->findChildren<QPushButton *>())
                names << b->text();
            const auto press = [&](const QString &t) { d->findChildren<QPushButton *>().at(names.indexOf(t))->click(); };
            emit list->itemClicked(list->item(0));
            emit list->itemClicked(list->item(1));
            seen = edit->toPlainText() == QStringLiteral("ist. (0.40x0.25)");
            press(QStringLiteral("Dodaj"));
            seen = seen && list->count() == 4;
            edit->setPlainText(QStringLiteral("słup ist."));
            press(QStringLiteral("Zmień")); // the one just added
            seen = seen && MainWindow::library().last() == QStringLiteral("słup ist.");
            d->findChild<QCheckBox *>()->setChecked(true);
            shot(*d, "text_dialog.png");
            press(QStringLiteral("OK"));
        });
        const QPoint at(m->width() / 2, m->height() / 2);
        QTest::mouseClick(m, Qt::LeftButton, {}, at);
        QVERIFY(seen);
        QCOMPARE(w.session.state().notes.size(), 1);
        const auto note = [&]() -> const Note & { return w.session.state().notes[0]; };
        QCOMPARE(note().text, QStringLiteral("słup ist."));
        QVERIFY(note().leader);
        QVERIFY(QLineF(m->box().toScreen(w.session.toWorld(note().tip)), at).length() < 2);
        const auto lead = leaderOf(w.session, note());
        QCOMPARE(lead.size(), 3);
        QVERIFY(lead[1].y() > lead[0].y() && lead[1].y() < textFrame(textShape(w.session, note()), 0)[0].y()); // under the text
        shot(w, "text_leader.png");
        // the text moves, the place it shows stays; then the end of the line is dragged
        const QPointF tip = note().tip;
        w.moveText({0, -1}, {5, 5});
        QCOMPARE(note().tip, tip);
        const QPoint a = m->box().toScreen(w.session.toWorld(tip)).toPoint(), b = a + QPoint(-40, 30);
        m->chooseText({0, -1});
        QTest::mousePress(m, Qt::LeftButton, {}, a);
        QTest::mouseMove(m, (a + b) / 2);
        QTest::mouseMove(m, b);
        QTest::mouseRelease(m, Qt::LeftButton, {}, b);
        QVERIFY(QLineF(m->box().toScreen(w.session.toWorld(note().tip)), b).length() < 2);
        // saved in the project and in the DXF
        const QString project = dir_.filePath("opis.geoszkic"), dxf = dir_.filePath("opis.dxf");
        QCOMPARE(w.saveProject(project), QString());
        QCOMPARE(w.saveDxf(dxf), QString());
        MainWindow n;
        QCOMPARE(n.openProject(project), QString());
        QVERIFY(n.session.state().notes[0].leader && n.session.state().notes[0].tip == note().tip);
        QCOMPARE(n.openFile(dxf), QString());
        int lines = 0;
        for (const Prim &p : n.session.drawing().prims)
            lines += p.type == Prim::Path && n.session.drawing().layers[p.layer].name == Session::noteLayer();
        QCOMPARE(lines, 2);
        w.leadText({0, -1}, false);
        QVERIFY(leaderOf(w.session, note()).isEmpty());
        MainWindow::setLibrary({});
        QVERIFY(MainWindow::library().isEmpty()); // stays empty when the user wants it so
    }

    void sheetOrder()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        MapView *m = map(w);
        for (QAction *a : w.actions())
            if (a->text() == QStringLiteral("Arkusze do wydruku"))
                a->trigger();
        QCOMPARE(m->mode(), MapView::Sheets);
        w.session.setSketch(250, w.session.labelMm());
        PrintSettings &o = w.printSettings;
        o.numbers = true;
        o.first = 3;
        const QPointF c = w.session.visibleBox().center();
        const QVector<QPointF> at{c + QPointF(-50, 0), c, c + QPointF(50, 0), c + QPointF(0, 80)};
        for (const QPointF &p : at)
            o.sheets.push_back({p, false});
        m->fit();
        const auto click = [&](QPointF p, Qt::MouseButton b = Qt::LeftButton) { QTest::mouseClick(m, b, {}, m->box().toScreen(p).toPoint()); };
        const auto is = [&](const QVector<int> &want) {
            for (qsizetype i = 0; i < want.size(); ++i)
                if (o.sheets.size() != want.size() || o.sheets[i].center != at[want[i]])
                    return false;
            return true;
        };
        // one place earlier or later
        click(at[2]);
        QCOMPARE(m->chosenSheet(), 2);
        m->shiftSheet(-1);
        QVERIFY(is({0, 2, 1, 3}));
        QCOMPARE(m->chosenSheet(), 1);
        m->shiftSheet(1);
        m->shiftSheet(1);
        m->shiftSheet(1); // the last one stays last
        QVERIFY(is({0, 1, 3, 2}));
        m->shiftSheet(-1);
        QVERIFY(is({0, 1, 2, 3}));
        // by clicking
        QPushButton *button = nullptr;
        for (QPushButton *b : w.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Ustaw kolejność"))
                button = b;
        QVERIFY(button);
        m->startOrdering();
        QVERIFY(m->ordering() && button->isChecked());
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("numer 3")));
        click(at[3]);
        QVERIFY(is({3, 0, 1, 2}));
        click(at[3]); // has its place already
        click(c + QPointF(300, 300)); // no new sheet either
        QVERIFY(is({3, 0, 1, 2}));
        click(at[2]);
        QVERIFY(is({3, 2, 0, 1}));
        shot(w, "sheet_order.png");
        click(at[0], Qt::RightButton);
        QVERIFY(is({3, 0, 1, 2}));
        click(at[2]);
        click(at[1]);
        QVERIFY(is({3, 2, 1, 0}));
        QVERIFY(!m->ordering() && !button->isChecked()); // the last one is known
        // Esc ends only the ordering
        button->click();
        QVERIFY(m->ordering());
        click(at[0]);
        QTest::keyClick(m, Qt::Key_Escape);
        QVERIFY(!m->ordering());
        QCOMPARE(m->mode(), MapView::Sheets);
        QVERIFY(is({0, 3, 2, 1}));
        button->click();
        w.session.markSaved();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QVERIFY(!m->ordering() && !button->isEnabled());
    }

    void openedPdf_data()
    {
        QTest::addColumn<bool>("open");
        QTest::newRow("ok") << false;
        QTest::newRow("open") << true;
    }
    void openedPdf()
    {
        QFETCH(bool, open);
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        PrintDialog d(w.session, w.points, w.printSettings, {}, &w);
        d.show();
        opened_.clear();
        QDesktopServices::setUrlHandler(QStringLiteral("file"), this, "catchUrl");
        const QString path = dir_.filePath(QStringLiteral("zapis ąę %1.pdf").arg(open));
        bool found = false;
        QTimer::singleShot(200, this, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            for (QAbstractButton *b : box->buttons())
                if (b->text() == (open ? QStringLiteral("Otwórz PDF") : QStringLiteral("OK"))) {
                    found = true;
                    return b->click();
                }
            box->close();
        });
        d.savePdfAs(path);
        QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
        QVERIFY(found);
        QVERIFY(QFileInfo(path).size() > 1000);
        QCOMPARE(opened_, open ? QUrl::fromLocalFile(path) : QUrl());
    }

    void pageNumbers()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        w.addAllVertices();
        PrintSettings &o = w.printSettings;
        QVERIFY(!o.numbers);
        const QPointF c = w.session.visibleBox().center();
        o.sheets = {{c - QPointF(50, 0), false}, {c + QPointF(50, 0), true}};
        o.table = true;
        PrintDialog d(w.session, w.points, o, {}, &w);
        d.show();
        auto *preview = d.findChild<SheetPreview *>();
        QCheckBox *on = nullptr;
        for (QCheckBox *b : d.findChildren<QCheckBox *>())
            if (b->text() == QStringLiteral("Numeruj strony od"))
                on = b;
        auto *first = d.findChild<QSpinBox *>();
        QVERIFY(on && first && !first->isEnabled());
        // dark pixels in the margin above the frame: in the middle and elsewhere
        const auto ink = [&](int page, int *beside = nullptr) {
            preview->setPage(page);
            QCoreApplication::processEvents();
            const QImage i = preview->grab().toImage();
            const double k = preview->pixelsPerMm(), r = i.devicePixelRatio();
            const QSizeF z = sheetFor(o.at(page)).paper.size() * k;
            const QPointF from((preview->width() - z.width()) / 2, (preview->height() - z.height()) / 2);
            int n = 0;
            for (int y = int((from.y() + 4.5 * k) * r); y < int((from.y() + 9 * k) * r); ++y)
                for (int x = int((from.x() + 3 * k) * r); x < int((from.x() + z.width() - 3 * k) * r); ++x)
                    if (i.pixelColor(x, y).lightness() < 128)
                        std::abs(x / r - from.x() - z.width() / 2) < 12 * k ? ++n : beside ? ++*beside : 0;
            return n;
        };
        const QRectF map = sheetFor(o.at(0)).map;
        QCOMPARE(ink(0), 0);
        on->click();
        QVERIFY(first->isEnabled());
        first->setValue(3);
        QVERIFY(o.numbers);
        QCOMPARE(o.first, 3);
        int beside = 0;
        for (const int page : {0, 1, 2}) // both sheets and the coordinate list
            QVERIFY2(ink(page, &beside) > 3, qPrintable(QString::number(page)));
        QCOMPARE(beside, 0);
        QCOMPARE(sheetFor(o.at(0)).map, map); // takes no place from the drawing
        shot(d, "page_numbers.png");
        // the list of layers can be folded away, and stays so
        const auto fold = [](PrintDialog &p) {
            for (QToolButton *b : p.findChildren<QToolButton *>())
                if (b->text().trimmed() == QStringLiteral("Drukowane warstwy"))
                    return b;
            return static_cast<QToolButton *>(nullptr);
        };
        QVERIFY(fold(d) && d.findChild<QListWidget *>()->isVisible());
        const int formAt = on->y();
        QTest::mouseClick(fold(d), Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(!d.findChild<QListWidget *>()->isVisible());
        QVERIFY(std::abs(on->y() - formAt) < 5); // the rest does not move
        shot(d, "print_folded.png");
        {
            PrintDialog again(w.session, w.points, o, {}, &w);
            again.show();
            QVERIFY(!again.findChild<QListWidget *>()->isVisible());
            QTest::mouseClick(fold(again), Qt::LeftButton);
            QVERIFY(again.findChild<QListWidget *>()->isVisible());
        }
        const PrintSettings back = printSettingsFrom(toJson(o));
        QVERIFY(back.numbers && back.first == 3);
        QVERIFY(!printSettingsFrom({}).numbers && printSettingsFrom({}).first == 1); // older projects
        QPrinter pr(QPrinter::HighResolution);
        pr.setOutputFormat(QPrinter::PdfFormat);
        pr.setOutputFileName(qEnvironmentVariable("SHOTS", dir_.path()) + QStringLiteral("/page_numbers.pdf"));
        QCOMPARE(printSession(pr, w.session, w.points, o).pages, 3);
        d.close();
        // the next drawing starts with the same choice
        QSettings().setValue(QStringLiteral("print/numbers"), true);
        QSettings().setValue(QStringLiteral("print/first"), 5);
        w.session.markSaved();
        QCOMPARE(w.openFile(data("barwice_pl2000_strefa5.dxf")), QString());
        QVERIFY(w.printSettings.numbers && w.printSettings.first == 5);
    }

    // What is visible of every object, for comparing drawings
    static QStringList looks(const Drawing &d, qsizetype from = 0, const std::function<QPointF(QPointF)> &map = {})
    {
        QStringList r;
        const auto at = [&](QPointF p) {
            p = map ? map(p) : p;
            return QStringLiteral("%1,%2").arg(p.x(), 0, 'f', 2).arg(p.y(), 0, 'f', 2);
        };
        for (qsizetype i = from; i < d.prims.size(); ++i) {
            const Prim &p = d.prims[i];
            if (p.type == Prim::Text) { // every row on its own, by its start
                const QStringList rows = p.text.split(u'\n');
                const QPointF up(-p.dir.y(), p.dir.x());
                const double h = p.height, total = h * (1 + 1.67 * double(rows.size() - 1));
                double y = p.vAlign == 2 ? h : p.vAlign == 1 ? h - total / 2 : h - total;
                for (const QString &t : rows) {
                    if (!t.trimmed().isEmpty())
                        r << QStringLiteral("T %1 %2 %3 %4 %5 %6").arg(d.layers[p.layer].name, t, at(p.pts[0] - up * y)).arg(h, 0, 'f', 3).arg(std::atan2(p.dir.y(), p.dir.x()), 0, 'f', 3).arg(p.hAlign);
                    y += h * 1.67;
                }
                continue;
            }
            double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
            for (const QPointF &q : p.pts) {
                const QPointF m = map ? map(q) : q;
                x0 = std::min(x0, m.x()), x1 = std::max(x1, m.x()), y0 = std::min(y0, m.y()), y1 = std::max(y1, m.y());
            }
            r << QString(QChar(p.type == Prim::Point ? u'P' : p.hatch ? u'H' : p.leader ? u'L' : u'G')) + QStringLiteral(" %1 %2 %3 %4 %5").arg(d.layers[p.layer].name, at({0, 0}).isNull() ? QString() : QStringLiteral("%1,%2").arg(x0, 0, 'f', 1).arg(y0, 0, 'f', 1),
                                                          QStringLiteral("%1,%2").arg(x1, 0, 'f', 1).arg(y1, 0, 'f', 1)).arg(p.arrow.isEmpty() ? 0 : 1).arg(qRed(p.color) / 16 * 256 + qGreen(p.color) / 16 * 16 + qBlue(p.color) / 16);
        }
        return r;
    }

    void attachDrawing_data()
    {
        QTest::addColumn<QString>("base");
        QTest::addColumn<QString>("part");
        const QStringList zone5{QStringLiteral("texts_r2010"), QStringLiteral("texts_r12"), QStringLiteral("barwice_pl2000_strefa5"), QStringLiteral("hatches_r2010"), QStringLiteral("leaders_r2010")};
        const QStringList zone6{QStringLiteral("blocks_r12"), QStringLiteral("blocks_r2010"), QStringLiteral("szczecinek_pl2000_strefa6")};
        for (const QStringList &zone : {zone5, zone6})
            for (const QString &b : zone)
                for (const QString &p : zone)
                    if (b != p)
                        QTest::newRow(qPrintable(b + u'+' + p)) << b << p;
    }
    // The other drawing looks the same after being written into this one
    void attachDrawing()
    {
        QFETCH(QString, base);
        QFETCH(QString, part);
        const auto file = [](const QString &n) { return QStringLiteral(TEST_DATA "/%1.dxf").arg(n); };
        MainWindow w;
        w.quiet = true;
        QCOMPARE(w.openFile(file(base)), QString());
        const Drawing a = w.session.drawing(), b = readDxfFile(file(part));
        QCOMPARE(w.attachDxf(file(part), false), QString());
        const Drawing &d = w.session.drawing();
        QCOMPARE(looks(d).mid(0, looks(a).size()), looks(a)); // the first one is untouched
        QStringList want = looks(b), got = looks(d, a.prims.size());
        const bool old = a.version < QLatin1String("AC1012");
        if (old) { // R12 has neither hatches nor leaders: their outlines stay
            for (QStringList *l : {&want, &got})
                for (QString &x : *l)
                    if (x[0] == u'H' || x[0] == u'L' || x[0] == u'G') {
                        QStringList f = x.split(u' ');
                        f[0] = QStringLiteral("G");
                        f[f.size() - 2] = QStringLiteral("0");
                        x = f.join(u' ');
                    }
        }
        QCOMPARE(got.size(), want.size());
        for (int i = 0; i < got.size(); ++i)
            QCOMPARE(got[i], want[i]);
        // saving, separate layers, taking it out again
        const QString out = dir_.filePath("joined.dxf");
        QCOMPARE(w.saveDxf(out), QString());
        QCOMPARE(looks(readDxfFile(out)), looks(d));
        if (const QString s = qEnvironmentVariable("SHOTS"); !s.isEmpty()) {
            const QString copy = s + QStringLiteral("/joined_%1_%2.dxf").arg(base, part);
            QFile::remove(copy);
            QFile::copy(out, copy);
        }
        QVERIFY(!w.saveDxf(file(part)).isEmpty()); // never over a source
        QCOMPARE(w.detachDxf(0), QString());
        QCOMPARE(looks(w.session.drawing()), looks(a));
        QCOMPARE(w.attachDxf(file(part), true), QString());
        for (qsizetype i = a.prims.size(); i < w.session.drawing().prims.size(); ++i)
            QVERIFY(w.session.drawing().layers[w.session.drawing().prims[i].layer].name.endsWith(QStringLiteral("_2")));
        QVERIFY(!w.attachDxf(file(part), true).isEmpty()); // twice the same
        w.session.markSaved();
    }

    void attachOtherSystem()
    {
        // a drawing in PL-1992 lands in its place in zone 6
        MainWindow w;
        w.quiet = true;
        QCOMPARE(w.openFile(data("szczecinek_pl2000_strefa6.dxf")), QString());
        const Drawing a = w.session.drawing();
        w.addAllVertices();
        const auto n = w.session.state().points.size();
        QCOMPARE(w.attachDxf(QStringLiteral(TEST_DATA "/szczecinek_pl1992.dxf"), true), QString());
        QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("Przeliczono z układu PL-1992")));
        const Drawing &d = w.session.drawing();
        const Drawing b = readDxfFile(QStringLiteral(TEST_DATA "/szczecinek_pl1992.dxf"));
        QCOMPARE(d.prims.size(), a.prims.size() + b.prims.size());
        for (int i = 0; i < b.prims.size(); ++i)
            for (int k = 0; k < b.prims[i].verts.size(); ++k) {
                const QPointF got = d.prims[i + a.prims.size()].verts[k].p(), want = *convertCrs(b.prims[i].verts[k].p(), Crs::Pl1992, Crs::S6), near = got - a.prims[i].verts[k].p();
                QVERIFY(std::hypot(got.x() - want.x(), got.y() - want.y()) < 1e-4);
                QVERIFY(std::hypot(near.x(), near.y()) < 3); // a similar drawing of the same place
            }
        QCOMPARE(w.session.state().points.size(), n);
        w.session.markSaved();
    }

    void projectFile()
    {
        QTemporaryDir box;
        const QString dxf = box.filePath("rysunek.dxf"), other = box.filePath("czesc 2.dxf"), file = box.filePath("praca.geoszkic");
        QVERIFY(QFile::copy(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf"), dxf));
        QVERIFY(QFile::copy(data("szczecinek_pl2000_strefa6.dxf"), other));
        const auto same = [](const Session &a, const Session &b) {
            QJsonObject x = a.toJson(), y = b.toJson();
            for (QJsonObject *o : {&x, &y})
                for (const char *k : {"path", "parts"}) // the folder may differ
                    o->remove(QLatin1String(k));
            return x == y;
        };
        const auto prim = [](const MainWindow &w, const QString &t) {
            for (int i = 0; i < w.session.drawing().prims.size(); ++i)
                if (w.session.drawing().prims[i].text == t)
                    return MapView::TextRef{-1, i};
            return MapView::TextRef{};
        };
        MainWindow w;
        w.quiet = true;
        w.show();
        QCOMPARE(w.openFile(dxf), QString());
        QCOMPARE(w.attachDxf(other, false), QString());
        w.addAllVertices();
        QCOMPARE(w.makeLines(QStringLiteral("LINIE"), {}), QString());
        Session::State s = w.session.state();
        s.points[3].moved = true;
        s.points[3].label = {4, 5};
        s.points[4].noLeader = true;
        w.session.apply(s);
        Note n;
        n.text = QStringLiteral("uwaga ąę");
        n.at = s.points[0].v.p() + QPointF(5, 5);
        w.addNote(n);
        w.moveText(prim(w, QStringLiteral("124/1")), {2, 1});
        w.changeText(prim(w, QStringLiteral("124/2")), QStringLiteral("124/2A"), 0, 3);
        w.removeText(prim(w, QStringLiteral("eNA")));
        w.deleteLayer(QStringLiteral("DROGA"));
        w.session.setLayerVisible(QStringLiteral("GAZ"), false);
        w.session.setLayerVisible(QStringLiteral("LINIE"), false);
        w.session.setSketch(250, 0.8);
        w.session.setTextScale(1.4);
        w.session.setPointStyle({Session::PointStyle::Cross, 0.7, qRgb(0, 70, 190)});
        w.printSettings.sheets = {{{6414250, 5953620}, true}, {{6414300, 5953620}, false}};
        w.printSettings.space = 45;
        w.printSettings.paper = QPageSize::A3;
        QCOMPARE(w.saveProject(file), QString());
        QVERIFY(!w.session.modified());

        MainWindow v;
        v.quiet = true;
        v.show();
        QCOMPARE(v.openProject(file), QString());
        QVERIFY(!v.session.modified());
        QVERIFY(same(v.session, w.session));
        QCOMPARE(looks(v.session.drawing()), looks(w.session.drawing()));
        QCOMPARE(v.session.pointStyle().mm, 0.7);
        QCOMPARE(v.printSettings.sheets.size(), 2);
        QVERIFY(v.printSettings.sheets[0].landscape && v.printSettings.space == 45 && v.printSettings.paper == QPageSize::A3);
        QVERIFY(!v.session.layerVisible(QStringLiteral("GAZ")) && !v.session.layerVisible(QStringLiteral("LINIE")) && v.session.layerVisible(QStringLiteral("WODOCIAG")));
        const auto &la = map(v)->labels(), &lb = map(w)->labels();
        for (int i = 0; i < la.size(); ++i)
            QCOMPARE(la[i].box, lb[i].box);
        QVERIFY(v.windowTitle().contains(QStringLiteral("praca.geoszkic + 1 DXF")));
        QTest::qWait(50);
        shot(v, "22_project.png");

        // the whole folder on another computer
        QTemporaryDir away;
        for (const char *f : {"rysunek.dxf", "czesc 2.dxf", "praca.geoszkic"})
            QVERIFY(QFile::copy(box.filePath(QLatin1String(f)), away.filePath(QLatin1String(f))));
        QCOMPARE(QFileInfo(v.drawingOf(away.filePath("praca.geoszkic"))).canonicalFilePath(), QFileInfo(away.filePath("rysunek.dxf")).canonicalFilePath());
        QCOMPARE(v.openProject(away.filePath("praca.geoszkic")), QString());
        QVERIFY(same(v.session, w.session));
        // a project from before the program was renamed
        {
            QFile o(away.filePath("praca.geoszkic")), past(away.filePath("dawna.geotools"));
            QVERIFY(o.open(QIODevice::ReadOnly) && past.open(QIODevice::WriteOnly));
            past.write(o.readAll().replace("\"GeoSzkic\"", "\"geoTools\""));
            past.close();
            QCOMPARE(v.openProject(past.fileName()), QString());
            QVERIFY(same(v.session, w.session));
        }
        // the drawing is missing, or the file is not a project: nothing changes
        QVERIFY(QFile::remove(away.filePath("czesc 2.dxf")) && QFile::remove(box.filePath("czesc 2.dxf")));
        QVERIFY(v.openProject(away.filePath("praca.geoszkic")).contains(QStringLiteral("czesc 2.dxf")));
        QVERIFY(!v.openProject(dxf).isEmpty());
        QVERIFY(same(v.session, w.session));
        w.session.markSaved();
        v.session.markSaved();
    }

    void newerDrawing()
    {
        QTemporaryDir box;
        const QString dxf = box.filePath("a.dxf"), newer = box.filePath("b.dxf"), file = box.filePath("a.geoszkic");
        QVERIFY(QFile::copy(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf"), dxf));
        MainWindow w;
        w.quiet = true;
        w.show();
        QCOMPARE(w.openFile(dxf), QString());
        w.addAllVertices();
        TextPoints t;
        t.pts = {{QStringLiteral("wolny"), 5953700, 6414100, 0}};
        QVERIFY(w.importPoints(t, {Crs::S6, false, false}).isEmpty());
        const auto find = [&](const QString &x) {
            for (int i = 0; i < w.session.drawing().prims.size(); ++i)
                if (w.session.drawing().prims[i].text == x)
                    return MapView::TextRef{-1, i};
            return MapView::TextRef{};
        };
        w.changeText(find(QStringLiteral("124/3")), QStringLiteral("124/3 nowa"), 0, 0);
        w.changeText(find(QStringLiteral("124/1")), QStringLiteral("124/1 nowa"), 0, 0);
        const auto &pts = w.session.state().points;
        const auto count = pts.size();
        QVector<Vertex> before;
        for (const SurveyPoint &p : pts)
            before << p.v;
        QCOMPARE(w.saveProject(file), QString());
        // the newer file: the gas pipe moved away, the text 124/1 gone, something new in front
        {
            MainWindow e;
            QCOMPARE(e.openFile(dxf), QString());
            for (int i = 0; i < e.session.drawing().prims.size(); ++i)
                if (e.session.drawing().prims[i].text == QStringLiteral("124/1"))
                    e.removeText({-1, i});
            e.deleteLayer(QStringLiteral("GAZ"));
            const QString half = box.filePath("half.dxf");
            QCOMPARE(e.saveDxf(half), QString());
            QFile f(half);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QByteArray raw = f.readAll();
            const qsizetype at = raw.indexOf("ENTITIES") + 9;
            raw.insert(at, "  0\nTEXT\n  5\nFFF0\n100\nAcDbEntity\n  8\nOPISY\n100\nAcDbText\n 10\n6414200.0\n 20\n5953700.0\n 40\n1.0\n  1\nnowy\n100\nAcDbText\n");
            QFile o(newer);
            QVERIFY(o.open(QIODevice::WriteOnly));
            o.write(raw);
            e.session.markSaved();
        }
        const Drawing old = readDxfFile(dxf);
        const auto check = [&] {
            QCOMPARE(w.session.state().points.size(), count);
            for (int i = 0; i < count; ++i)
                QVERIFY(w.session.state().points[i].v.x == before[i].x && w.session.state().points[i].v.y == before[i].y);
            QVERIFY(find(QStringLiteral("124/3 nowa")).valid() && find(QStringLiteral("nowy")).valid() && !find(QStringLiteral("124/1 nowa")).valid());
            const QString said = w.statusBar()->currentMessage();
            QVERIFY2(said.contains(QStringLiteral("124/1")) && !said.contains(QStringLiteral("wolny")), qPrintable(said));
            const auto rows = w.findChild<QTableView *>()->selectionModel()->selectedRows();
            QVERIFY(!rows.isEmpty());
            for (const QModelIndex &r : rows) { // exactly points of the gas pipe
                bool gas = false;
                for (const Prim &p : old.prims)
                    for (const Vertex &v : p.verts)
                        gas = gas || (old.layers[p.layer].name == QStringLiteral("GAZ") && std::hypot(v.x - before[r.row()].x, v.y - before[r.row()].y) < 0.02);
                QVERIFY(gas);
            }
        };
        QCOMPARE(w.replaceDrawing(newer), QString());
        check();
        w.session.markSaved();
        // the same when the file was overwritten and the project is opened later
        QVERIFY(QFile::remove(dxf) && QFile::copy(newer, dxf));
        QCOMPARE(w.openProject(file), QString());
        check();
        // another coordinate system is refused
        QVERIFY(w.replaceDrawing(data("barwice_pl2000_strefa5.dxf")).contains(QStringLiteral("innym układzie")));
        QCOMPARE(w.session.state().points.size(), count);
        w.session.markSaved();
    }

    void severalLayers()
    {
        MainWindow w;
        w.show();
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        QCOMPARE(w.makeLines(QStringLiteral("10 A"), {}), QString());
        QCOMPARE(w.makeLines(QStringLiteral("2 b"), {}), QString());
        auto *list = w.findChild<QListWidget *>();
        QStringList names;
        for (int i = 0; i < list->count(); ++i)
            names << list->item(i)->data(Qt::UserRole).toString();
        QCOMPARE(names.mid(0, 3), QStringList({QStringLiteral("2 b"), QStringLiteral("10 A"), QStringLiteral("BUDYNKI")}));
        QCOMPARE(names.last(), QStringLiteral("ZLACZE"));

        // only two layers, then back to what was visible before
        const auto visible = [&] {
            QStringList r;
            for (int i = 0; i < list->count(); ++i) {
                const QString n = list->item(i)->data(Qt::UserRole).toString();
                if ((list->item(i)->checkState() == Qt::Checked) != w.session.layerVisible(n))
                    return QStringList{QStringLiteral("lista niezgodna")};
                if (w.session.layerVisible(n))
                    r << n;
            }
            return r;
        };
        w.session.setLayerVisible(QStringLiteral("GAZ"), false);
        w.showOnlyLayers({QStringLiteral("WODOCIAG"), QStringLiteral("2 b")});
        QCOMPARE(visible(), QStringList({QStringLiteral("2 b"), QStringLiteral("WODOCIAG")}));
        w.showOnlyLayers({QStringLiteral("DROGA")});
        QCOMPARE(visible(), QStringList{QStringLiteral("DROGA")});
        QPushButton *back = nullptr;
        for (QPushButton *b : w.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Przywróć poprzednie warstwy"))
                back = b;
        QVERIFY(back && back->isVisible());
        back->click();
        QStringList all = names;
        all.removeAll(QStringLiteral("GAZ"));
        QCOMPARE(visible(), all);
        QVERIFY(!back->isVisible());

        // export: exactly these layers, the length is their sum
        const QStringList two{QStringLiteral("WODOCIAG"), QStringLiteral("GAZ"), QStringLiteral("2 b")};
        const QString out = dir_.filePath("two.dxf");
        QCOMPARE(w.exportLayers(two, out), QString());
        const Drawing d = readDxfFile(out);
        QSet<QString> used;
        for (const Prim &p : d.prims)
            used.insert(d.layers[p.layer].name);
        QCOMPARE(used, QSet<QString>(two.cbegin(), two.cend()));
        if (const QString s = qEnvironmentVariable("SHOTS"); !s.isEmpty()) {
            QFile::remove(s + "/two.dxf");
            QFile::copy(out, s + "/two.dxf");
        }
        w.selectLayers({QStringLiteral("WODOCIAG"), QStringLiteral("GAZ")});
        QCOMPARE(w.session.selected().size(), 4);
        // deleting several is one step back
        const int before = list->count();
        w.deleteLayers(two);
        QCOMPARE(list->count(), before - 3);
        w.session.undo();
        QCOMPARE(list->count(), before);
        w.session.markSaved();
    }

    void markAndSearch()
    {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCOMPARE(w.openFile(QStringLiteral(TEST_DATA "/../../examples/przylacze_energetyczne.dxf")), QString());
        w.addAllVertices();
        auto *map = w.findChild<MapView *>();
        auto *table = w.findChild<QTableView *>();
        map->fit();
        map->grab();
        const auto rows = [&] { return table->selectionModel()->selectedRows(); };
        const auto screen = [&](int i) { return map->box().toScreen(w.session.toWorld(w.session.state().points[i].v.p())); };
        // clicking a point marks its row
        QTest::mouseClick(map, Qt::LeftButton, {}, screen(5).toPoint());
        QCOMPARE(rows().size(), 1);
        QCOMPARE(w.session.state().points[rows()[0].row()].v.x, w.session.state().points[5].v.x);
        QVERIFY(w.session.selected().isEmpty());
        // the mark survives moving a number
        Session::State s = w.session.state();
        s.points[5].moved = true;
        s.points[5].label = {3, 3};
        w.session.apply(s);
        QCOMPARE(rows().size(), 1);
        // choosing a row brings the point into view
        QTest::mouseClick(map, Qt::LeftButton, {}, QPoint(4, 4));
        QVERIFY(rows().isEmpty());
        QWheelEvent z(QPointF(5, 5), map->mapToGlobal(QPointF(5, 5)), {}, QPoint(0, 1800), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(map, &z);
        QVERIFY(!map->rect().contains(screen(5).toPoint()));
        table->selectRow(5);
        QVERIFY(map->rect().contains(screen(5).toPoint()));
        shot(w, "15_marked.png");

        // searching: the exact text first, any letter case
        int hidden = 0;
        auto f = map->find(QStringLiteral("ul. przykł"), &hidden);
        QCOMPARE(f.size(), 1);
        QCOMPARE(hidden, 0);
        QVERIFY(map->find(QStringLiteral("124/")).size() == 3);
        QVERIFY(map->find(QStringLiteral("  ")).isEmpty());
        f = map->find(QStringLiteral("5"));
        QVERIFY(f.size() > 1);
        QVERIFY(f[0].frame.containsPoint(w.session.toWorld(w.session.state().points[4].v.p()), Qt::OddEvenFill)); // number 5, not 15
        map->fit();
        QTest::keyClick(&w, Qt::Key_F, Qt::ControlModifier);
        auto *field = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        if (!field) // no keyboard focus on some test machines
            for (QLineEdit *e : w.findChildren<QLineEdit *>())
                if (e->placeholderText().startsWith(QStringLiteral("Tekst na")))
                    field = e;
        QVERIFY(field && field->isVisible());
        const auto info = [&] {
            for (QLabel *l : w.findChildren<QLabel *>())
                if (l->text().contains(QStringLiteral(" z 3")) || l->text().startsWith(QStringLiteral("Tylko na")) || l->text() == QStringLiteral("Nie znaleziono"))
                    return l->text();
            return QString();
        };
        QTest::keyClicks(field, QStringLiteral("124/"));
        QCOMPARE(info(), QStringLiteral("1 z 3"));
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(info(), QStringLiteral("2 z 3"));
        shot(w, "16_search.png");
        QTest::keyClick(field, Qt::Key_Return, Qt::ShiftModifier);
        QTest::keyClick(field, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(info(), QStringLiteral("3 z 3"));
        w.session.setLayerVisible(QStringLiteral("OPISY"), false);
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(info(), QStringLiteral("Tylko na ukrytych warstwach: 3"));
        QTest::keyClick(field, Qt::Key_Escape);
        QVERIFY(!field->isVisible());
        w.session.markSaved();
    }

    void badFileKeepsCurrent()
    {
        MainWindow w;
        QCOMPARE(w.openFile(data("szczecinek_pl2000_strefa6.dxf")), QString());
        QFile f(dir_.filePath("zly.dxf"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("to nie jest dxf\n");
        f.close();
        QVERIFY(!w.openFile(f.fileName()).isEmpty());
        QCOMPARE(w.session.drawing().prims.size(), 12);
    }
};
QTEST_MAIN(UiTest)
#include "ui_test.moc"
