#include "DxfReader.h"
#include "MainWindow.h"
#include "PrintDialog.h"
#include <QAction>
#include <QComboBox>
#include <QLineEdit>
#include <QListWidget>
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

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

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
    static int collisions(const Session &s, const QVector<PlacedLabel> &l)
    {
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
            for (const double mm : {1.8, 2.5}) {
                const auto l = layoutLabels(w.session, scale, mm);
                QCOMPARE(l.size(), 53);
                for (const PlacedLabel &q : l)
                    QVERIFY(q.ok);
                QCOMPARE(collisions(w.session, l), 0);
            }

        // dragging a label with the mouse: to a free spot and onto a line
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
            QCOMPARE(printSession(pr, w.session, w.points, {}).crowded, 0);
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

    void toolbarIcons()
    {
        MainWindow w;
        w.show();
        auto *bar = w.findChild<QToolBar *>();
        const auto look = [&] {
            int n = 0;
            for (QAction *a : bar->actions()) {
                if (a->isSeparator())
                    continue;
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
            QCOMPARE(n, 10);
        };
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
