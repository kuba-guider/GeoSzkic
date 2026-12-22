#include "Crs.h"
#include "DxfReader.h"
#include "DxfWriter.h"
#include "PointsIO.h"
#include "Tools.h"
#include <QtTest>
#include <cmath>

static QByteArray lw(const char *flags, const QByteArray &body)
{
    return QByteArray("0\nLWPOLYLINE\n8\nA\n70\n") + flags + "\n" + body;
}
static QByteArray v(double x, double y, double b = 0)
{
    QByteArray s = "10\n" + QByteArray::number(x, 'f', 3) + "\n20\n" + QByteArray::number(y, 'f', 3) + "\n";
    return b ? s + "42\n" + QByteArray::number(b, 'g', 12) + "\n" : s;
}
static QByteArray file(const QByteArray &ents, const char *ver = "AC1009")
{
    return QByteArray("0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\n") + ver + "\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n" + ents + "0\nENDSEC\n0\nEOF\n";
}
static QVector<int> all(const Drawing &d)
{
    QVector<int> a;
    for (int i = 0; i < d.prims.size(); ++i)
        a.push_back(i);
    return a;
}

class CoreTest : public QObject {
    Q_OBJECT
private slots:
    void readsTestFiles()
    {
        for (const char *n : {"barwice_pl2000_strefa5", "szczecinek_pl2000_strefa6", "szczecinek_pl1992"}) {
            const Drawing d = readDxfFile(QStringLiteral(TEST_DATA "/%1.dxf").arg(QLatin1String(n)));
            QCOMPARE(d.prims.size(), 12);
            const CrsGuess g = guessCrs(d.prims[0].pts[0]);
            QVERIFY(!g.swapped);
            QCOMPARE(int(g.crs), QByteArray(n).endsWith("5") ? 2176 : QByteArray(n).endsWith("6") ? 2177 : 2180);
        }
    }
    void sharedSideOnce()
    {
        const Drawing d = readDxf(file(lw("1", v(0, 0) + v(10, 0) + v(10, 10) + v(0, 10)) + lw("1", v(10, 0) + v(20, 0) + v(20, 10) + v(10, 10))));
        LinesResult r = polygonsToLines(d, all(d), {});
        QCOMPARE(r.segs.size(), 7);
        QCOMPARE(r.duplicates, 1);
        r = polygonsToLines(d, all(d), {false, false});
        QCOMPARE(r.segs.size(), 8);
        QCOMPARE(collectVertices(d, all(d)).size(), 6);
    }
    void openAndRepeatedClosing()
    {
        const Drawing d = readDxf(file(lw("0", v(0, 0) + v(10, 0) + v(10, 10)) + lw("0", v(0, 0) + v(5, 0) + v(5, 5) + v(0, 0))));
        const LinesResult r = polygonsToLines(d, all(d), {});
        QCOMPARE(r.polygons, 1);
        QCOMPARE(r.openSkipped, 1);
        QCOMPARE(r.segs.size(), 3);
        QCOMPARE(polygonsToLines(d, all(d), {true, true}).polygons, 2);
    }
    void arcSurvivesRoundTrip()
    {
        // two arcs forming a closed shape, in both directions
        for (const double b : {1.0, -1.0, 0.3, -0.3, 2.0}) {
            const Drawing d = readDxf(file(lw("1", v(100, 100, b) + v(110, 100, b))));
            ExportOptions o;
            o.lines.push_back({QStringLiteral("L"), 0, polygonsToLines(d, all(d), {}).segs});
            QCOMPARE(o.lines[0].segs.size(), 2);
            const Drawing e = readDxf(appendToDxf(d, o));
            QCOMPARE(e.prims.size(), 3);
            const QRectF u = e.prims[1].box.united(e.prims[2].box), w = d.prims[0].box;
            QVERIFY(std::abs(u.top() - w.top()) < 0.01 && std::abs(u.height() - w.height()) < 0.01);
            QVERIFY(std::abs(u.left() - w.left()) < 0.01 && std::abs(u.width() - w.width()) < 0.01);
        }
    }
    void originalBytesKept()
    {
        QFile f(QStringLiteral(TEST_DATA "/barwice_pl2000_strefa5.dxf"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        const Drawing d = readDxf(raw);
        QCOMPARE(appendToDxf(d, {}), raw);
    }
    void pointNumbering()
    {
        QVector<SurveyPoint> p{{QStringLiteral("2"), {0, 0, 0}, false, {}}};
        int added = 0;
        addPoints(p, {{0.0004, 0, 0}, {1, 1, 0}, {2, 2, 0}}, QString(), 1, &added);
        QCOMPARE(added, 2);
        QCOMPARE(p[1].nr, QStringLiteral("1"));
        QCOMPARE(p[2].nr, QStringLiteral("3"));
        QCOMPARE(nextNumber(p, QString(), 1), QStringLiteral("4"));
    }
    void crsZones()
    {
        // the same point in the neighbouring zone and back
        const QPointF p(5'610'000, 5'950'000);
        const auto q = convertCrs(p, Crs::S5, Crs::S6);
        QVERIFY(q);
        const auto back = convertCrs(*q, Crs::S6, Crs::S5);
        QVERIFY(std::hypot(back->x() - p.x(), back->y() - p.y()) < 0.0005);
        // PL-1992 central meridian lies east of the zone 6 axis
        const auto m = convertCrs({500000, 500000}, Crs::Pl1992, Crs::S6);
        QVERIFY(m && m->x() > 6'500'000);
        QCOMPARE(int(guessCrs({5'950'000, 5'610'000}).crs), 2176);
        QVERIFY(guessCrs({5'950'000, 5'610'000}).swapped);
        QCOMPARE(int(guessCrs({7'500'000, 5'800'000}).crs), 2178);
        QCOMPARE(int(guessCrs({8'450'000, 5'700'000}).crs), 2179);
        QCOMPARE(int(guessCrs({100, 100}).crs), 0);
    }
    void badFiles()
    {
        for (const QByteArray &b : {QByteArray(), QByteArray("ala ma kota\nx\n"), QByteArray("AC1032xxxx"), QByteArray("0\nSECTION\n2\nHEADER\n"),
                                    QByteArray("AutoCAD Binary DXF\r\n"), QByteArray("0"), QByteArray("0\nSECTION")})
            QVERIFY_THROWS_EXCEPTION(DxfError, readDxf(b));
        // a truncated file must not crash the program
        QFile f(QStringLiteral(TEST_DATA "/barwice_pl2000_strefa5.dxf"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        for (qsizetype n = 0; n < raw.size(); n += 7)
            try {
                appendToDxf(readDxf(raw.left(n)), {});
            } catch (const DxfError &) {
            }
    }
    void textPoints()
    {
        const QByteArray variants[] = {
            "1 5957928.00 5589388.00\n2 5957936.32 5589427.13 141.20\n",
            "Nr;X;Y;H\r\n1;5957928,00;5589388,00;0\r\n2;5957936,32;5589427,13;141,20\r\n",
            "\xEF\xBB\xBF# komentarz\n1\t5957928,00\t5589388,00\n\n2\t5957936,32\t5589427,13\t141,20\tGR\n",
            "1,5957928.00,5589388.00\n2,5957936.32,5589427.13,141.20\n",
            "1, 5957928.00, 5589388.00\n2, 5957936.32, 5589427.13, 141.20\n",
            "1 110 5957928.00 5589388.00\n2 110 5957936.32 5589427.13 141.20\n",
        };
        for (const QByteArray &b : variants) {
            const TextPoints t = parsePoints(b);
            QCOMPARE(t.pts.size(), 2);
            QVERIFY(t.badLines.isEmpty());
            QCOMPARE(t.pts[1].nr, QStringLiteral("2"));
            QCOMPARE(t.pts[1].c1, 5957936.32);
            QCOMPARE(t.pts[1].c2, 5589427.13);
            QCOMPARE(t.pts[1].h, 141.20);
        }
        QCOMPARE(parsePoints("1 10.5 20.5\nzle\n3 1 2\n").badLines.size(), 1);
        QVERIFY(parsePoints("").pts.isEmpty());
    }
    void importGuess()
    {
        const QPointF c(5589400, 5957950);
        ImportGuess g = guessImport(parsePoints("1 5957928.00 5589388.00\n"), Crs::S5, c);
        QVERIFY(!g.eastFirst && g.crs == Crs::S5 && g.distance < 50);
        g = guessImport(parsePoints("1 5589388.00 5957928.00\n"), Crs::S5, c);
        QVERIFY(g.eastFirst && g.crs == Crs::S5 && g.distance < 50);
        // points from the neighbouring zone land in the right place
        const QPointF z6 = *convertCrs({5589388, 5957928}, Crs::S5, Crs::S6);
        TextPoints t;
        t.pts = {{QStringLiteral("1"), z6.y(), z6.x(), 0}};
        g = guessImport(t, Crs::S5, c);
        QVERIFY(!g.eastFirst && g.crs == Crs::S6 && g.distance < 50);
        const QPointF q = importedPosition(t.pts[0], g.crs, g.eastFirst, Crs::S5);
        QVERIFY(std::hypot(q.x() - 5589388, q.y() - 5957928) < 0.001);
    }
    void layerNames()
    {
        const Drawing old = readDxf(file(lw("1", v(0, 0) + v(1, 0) + v(1, 1))));
        QVERIFY(!layerNameError(old, QStringLiteral("a")).isEmpty()); // exists as A
        QVERIFY(!layerNameError(old, QStringLiteral("działki linie")).isEmpty());
        QVERIFY(layerNameError(old, QStringLiteral("LINIE_1")).isEmpty());
        QCOMPARE(freeLayerName(old, {}, QStringLiteral("A")), QStringLiteral("A_2"));
    }
};
QTEST_GUILESS_MAIN(CoreTest)
#include "core_test.moc"
