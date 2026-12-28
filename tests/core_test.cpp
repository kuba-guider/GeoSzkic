#include "Crs.h"
#include "DxfReader.h"
#include "DxfWriter.h"
#include "PointsIO.h"
#include "Measure.h"
#include "Tools.h"
#include <QtTest>
#include <numeric>
#include <cmath>
#include <algorithm>
#include <random>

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
    void measuring()
    {
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        QVERIFY(near(bulgeLength({0, 0}, {10, 0}, 1), 5 * M_PI)); // half circle
        QVERIFY(near(bulgeLength({0, 0}, {3, 4}, 0), 5));
        QVector<QPointF> c;
        for (int i = 0; i <= 90; ++i)
            c.push_back({100 * std::cos(i * M_PI / 90), 100 * std::sin(i * M_PI / 90)});
        QVERIFY(std::abs(curveLength(c) - 100 * M_PI) < 1e-4);

        const auto seg = [](double x0, double y0, double x1, double y1, double b = 0) { return Segment{{x0, y0}, {x1, y1}, b}; };
        const Drawing none;
        // three pieces drawn in different directions, one of them twice
        QVector<AddedLayer> a{{QStringLiteral("W"), 0, {seg(0, 0, 10, 0), seg(10, 20, 10, 0), seg(0, 0, 10, 0), seg(10, 20, 40, 20)}}};
        auto w = wholeLines(none, a);
        QCOMPARE(w.size(), 1);
        QVERIFY(near(w[0].length, 60) && !w[0].closed);
        QCOMPARE(w[0].pts.size(), 4);
        // another layer is another line
        a.push_back({QStringLiteral("G"), 0, {seg(40, 20, 50, 20)}});
        QCOMPARE(wholeLines(none, a).size(), 2);
        // a fork ends the line
        a[0].segs.push_back(seg(10, 0, 30, 0));
        QCOMPARE(wholeLines(none, a).size(), 4);
        // a closed outline built from lines
        w = wholeLines(none, {{QStringLiteral("O"), 0, {seg(0, 0, 10, 0), seg(10, 0, 10, 5), seg(0, 5, 10, 5), seg(0, 5, 0, 0)}}});
        QCOMPARE(w.size(), 1);
        QVERIFY(w[0].closed && near(w[0].length, 30));

        // a connection that ends in the middle of the main
        const QVector<AddedLayer> t{{QStringLiteral("W"), 0, {seg(0, 0, 100, 0), seg(30, 0, 30, 40), seg(500, 0, 510, 0), seg(100, 0, 110, 0, 1)}}};
        const LineNet net(none, t, QStringLiteral("w"));
        const auto at = [&](double x, double y) { return *net.nearest({x, y}, 0.5, 2); };
        auto p = net.path(at(30, 40), at(100, 0));
        QVERIFY(p && near(p->length, 110));
        QCOMPARE(p->pts.first(), QPointF(30, 40));
        QCOMPARE(p->pts.last(), QPointF(100, 0));
        p = net.path(at(20, 1), at(30, 25)); // places between vertices
        QVERIFY(p && near(p->length, 35));
        p = net.path(at(50, 0), at(75, 0)); // within one line, both ways
        QVERIFY(p && near(p->length, 25));
        p = net.path(at(75, 0), at(50, 0));
        QVERIFY(p && near(p->length, 25) && p->pts.first() == QPointF(75, 0));
        p = net.path(at(0, 0), at(110, 0)); // through an arc
        QVERIFY(p && near(p->length, 100 + 5 * M_PI));
        QVERIFY(!net.path(at(0, 0), at(505, 0)));
        QVERIFY(!net.nearest({0, 50}, 1, 1));

        // around a closed outline the shorter way is taken; the drawn way has the same length
        const Drawing d = readDxf(file(lw("1", v(0, 0) + v(40, 0) + v(40, 10) + v(0, 10))));
        w = wholeLines(d, {});
        QCOMPARE(w.size(), 1);
        QVERIFY(w[0].closed && near(w[0].length, 100));
        const LineNet box(d, {}, w[0].layer);
        const auto drawn = [](const QVector<QPointF> &pts) {
            double r = 0;
            for (qsizetype i = 1; i < pts.size(); ++i)
                r += std::hypot(pts[i].x() - pts[i - 1].x(), pts[i].y() - pts[i - 1].y());
            return r;
        };
        for (int i = 0; i < 20; ++i)
            for (int k = 0; k < 20; ++k) {
                const auto on = [](double q) { return q <= 40 ? QPointF(q, 0) : q <= 50 ? QPointF(40, q - 40) : q <= 90 ? QPointF(90 - q, 10) : QPointF(0, 100 - q); };
                const auto r = box.path(*box.nearest(on(i * 5), 0.01, 0.1), *box.nearest(on(k * 5), 0.01, 0.1));
                const double q = std::abs(i - k) * 5;
                QVERIFY(r && near(r->length, std::min(q, 100 - q)));
                QVERIFY(near(drawn(r->pts), r->length));
            }
    }
    void leaders()
    {
        // expected values: the same file rendered by ezdxf
        const Drawing d = readDxfFile(QStringLiteral(TEST_DATA "/leaders_r2010.dxf"));
        QVERIFY(d.skipped.isEmpty());
        QVector<Prim> l;
        for (const Prim &p : d.prims)
            if (p.leader)
                l.push_back(p);
        const auto is = [](const QVector<QPointF> &pts, std::initializer_list<QPointF> want) {
            return pts.size() == qsizetype(want.size()) && std::equal(pts.cbegin(), pts.cend(), want.begin(), [](QPointF a, QPointF b) {
                return std::hypot(a.x() - 5589400 - b.x(), a.y() - 5957900 - b.y()) < 0.005; // ezdxf rounds the arrow angle
            });
        };
        QVERIFY(l.size() > 7); // 7 leaders and the parts of a dot
        QVERIFY(is(l[0].pts, {{0, 0}, {5, 10}, {7, 10}, {11.6, 10}}));      // with the line under the text
        QVERIFY(is(l[0].arrow, {{0, 0}, {0.15, 0.484}, {0.297, 0.41}}));
        QVERIFY(is(l[1].pts, {{40, 5}, {35, 15}, {33, 15}, {28.4, 15}}));   // text on the left
        QVERIFY(is(l[2].arrow, {{80, 0}, {80.45, 1.452}, {80.891, 1.231}})); // its own arrow size
        QVERIFY(l[3].pts.size() > 20 && !l[3].arrow.isEmpty());             // curve
        QVERIFY(is({l[3].pts.first(), l[3].pts.last()}, {{60, 2.5}, {70, 14}}));
        QVERIFY(is(l[4].pts, {{20, 2.5}, {20, -6}}) && l[4].arrow.isEmpty());
        QVERIFY(is(l[5].pts, {{50, 3.75}, {50, -6}}) && l[5].arrow.isEmpty());
        QVERIFY(is(l[6].pts, {{50, 3.5}, {50, 3.25}}));                     // from the dot block
        QVERIFY(l.last().arrow.isEmpty());                                  // too short for an arrow
        QCOMPARE(d.layers[d.findLayer(QStringLiteral("OPISY"))].count, 9);  // 7 leaders, 2 texts
        // leaders have no length and no vertices to put points on
        const auto w = wholeLines(d, {});
        QCOMPARE(w.size(), 1);
        QCOMPARE(w[0].layer, QStringLiteral("RURA"));
        QVector<int> all(d.prims.size());
        std::iota(all.begin(), all.end(), 0);
        QCOMPARE(collectVertices(d, all).size(), 3);
        // broken ones are harmless
        for (const char *t : {"0\nLEADER\n8\nA\n", "0\nLEADER\n8\nA\n10\n1\n20\n1\n", "0\nLEADER\n8\nA\n10\n1\n20\n1\n10\n1\n20\n1\n1000\nDSTYLE\n",
                              "0\nLEADER\n8\nA\n10\n1\n20\n1\n10\n9\n20\n1\n1000\nDSTYLE\n1002\n{\n1070\n41\n"})
            readDxf(file(QByteArray(t)));
    }
    void hatches()
    {
        // length and area of every outline; expected values come from ezdxf
        const Drawing d = readDxfFile(QStringLiteral(TEST_DATA "/hatches_r2010.dxf"));
        QVERIFY(d.skipped.isEmpty());
        const double want[][2] = {{140.000, 1200.000}, {40.000, 100.000}, {94.602, 627.006}, {102.840, 400.000}, {50.272, 201.113}, {54.167, 196.400}, {44.224, 78.558}, {51.955, 157.497}, {69.464, 159.283}, {64.721, 200.000}};
        QCOMPARE(d.prims.size(), qsizetype(std::size(want)));
        const auto w = wholeLines(d, {});
        QCOMPARE(w.size(), d.prims.size());
        for (qsizetype i = 0; i < w.size(); ++i) {
            double area = 0;
            const QPointF o = w[i].pts[0];
            for (qsizetype k = 1; k < w[i].pts.size(); ++k) {
                const QPointF a = w[i].pts[k - 1] - o, b = w[i].pts[k] - o;
                area += (a.x() * b.y() - a.y() * b.x()) / 2;
            }
            QVERIFY(w[i].closed);
            QVERIFY2(std::abs(w[i].length - want[i][0]) < want[i][0] * 0.003 && std::abs(std::abs(area) - want[i][1]) < want[i][1] * 0.005, qPrintable(QStringLiteral("%1: %2 %3").arg(i).arg(w[i].length).arg(area)));
        }
        QCOMPARE(d.prims[0].fill.size(), 2); // the outline and its hole
        QVERIFY(d.prims[1].fill.isEmpty() && d.prims[1].hatch);
        QCOMPARE(d.layers[d.findLayer(QStringLiteral("DZIALKI"))].count, 2);
        // cut off at any place it must not crash or hang
        QFile f(QStringLiteral(TEST_DATA "/hatches_r2010.dxf"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray all = f.readAll();
        const qsizetype from = all.indexOf("ENTITIES");
        for (qsizetype n = from + 10; n < all.size(); n += 211)
            readDxf(all.left(n));
    }
    void numbersInOrder()
    {
        std::mt19937 rnd(5);
        for (int round = 0; round < 400; ++round) {
            const int n = 1 + int(rnd() % 12);
            QVector<SurveyPoint> p;
            for (int i = 0; i < n; ++i) // the place tells which point it is
                p.push_back({QString::number(i + 1), {double(i), 0, 0}, false, {}});
            std::shuffle(p.begin(), p.end(), rnd);
            QVector<int> who;
            for (int i = 0; i < n; ++i)
                who << i;
            std::shuffle(who.begin(), who.end(), rnd);
            who.resize(1 + int(rnd() % n));
            QVector<double> places;
            for (const int i : who)
                places << p[i].v.x;
            const int start = round % 3 == 0 ? 100 : 1 + int(rnd() % 6);
            // in one go or in two steps
            const int cut = int(rnd() % who.size());
            QVector<int> rows = giveNumbers(p, who.mid(0, cut), {}, start);
            for (qsizetype k = cut; k < who.size(); ++k) {
                const int i = int(std::find_if(p.cbegin(), p.cend(), [&](const SurveyPoint &q) { return q.v.x == places[k]; }) - p.cbegin());
                rows = giveNumbers(p, {i}, {}, start + int(k), rows.isEmpty() ? -1 : rows.last());
            }
            QSet<QString> nr;
            QSet<double> at;
            for (const SurveyPoint &q : p)
                nr << q.nr, at << q.v.x;
            QCOMPARE(nr.size(), n); // no number twice, no point lost
            QCOMPARE(at.size(), n);
            for (qsizetype k = 0; k < places.size(); ++k)
                QVERIFY(std::any_of(p.cbegin(), p.cend(), [&](const SurveyPoint &q) { return q.v.x == places[k] && q.nr == QString::number(start + k); }));
            if (start == 100) // new numbers: the rows follow one another
                for (qsizetype i = 1; i < p.size(); ++i)
                    if (p[i].nr.toInt() > 100)
                        QCOMPARE(p[i - 1].nr.toInt(), p[i].nr.toInt() - 1);
        }
    }
    void nearestPlace()
    {
        std::mt19937 rnd(9);
        const auto num = [&](double a, double b) { return a + (b - a) * double(rnd() % 100000) / 100000; };
        for (int k = 0; k < 300; ++k) { // compared with the arc cut into very small pieces
            const Segment s{{num(-50, 50), num(-50, 50), 1}, {num(-50, 50), num(-50, 50), 3}, k % 4 ? num(-3, 3) : 0};
            const QPointF p(num(-90, 90), num(-90, 90)), a = s.a.p(), b = s.b.p(), ab = b - a;
            const NearPlace n = nearestOn(s, p);
            double best = 1e300;
            const double sweep = 4 * std::atan(s.bulge), half = (1 - s.bulge * s.bulge) / (4 * (s.bulge ? s.bulge : 1));
            const QPointF o = (a + b) / 2 + QPointF(-ab.y(), ab.x()) * half, oa = a - o;
            for (int i = 0; i <= 20000; ++i) {
                const double t = i / 20000.0, c = std::cos(sweep * t), z = std::sin(sweep * t);
                const QPointF q = s.bulge ? o + QPointF(oa.x() * c - oa.y() * z, oa.x() * z + oa.y() * c) : a + ab * t;
                best = std::min(best, std::hypot(q.x() - p.x(), q.y() - p.y()));
            }
            QVERIFY2(std::abs(n.dist - best) < 0.02 && n.dist < best + 1e-6, qPrintable(QStringLiteral("%1: %2 %3").arg(k).arg(n.dist, 0, 'f', 6).arg(best, 0, 'f', 6)));
            QVERIFY(std::abs(std::hypot(n.v.x - p.x(), n.v.y - p.y()) - n.dist) < 1e-9);
            QVERIFY(n.v.z >= 1 - 1e-9 && n.v.z <= 3 + 1e-9);
        }
        // a wide circle: the place is on the circle itself, and counts as lying on the line
        const Drawing d = readDxf(file("0\nCIRCLE\n8\n0\n10\n5000.0\n20\n7000.0\n40\n900.0\n"));
        QCOMPARE(d.prims.size(), 1);
        const auto lines = wholeLines(d, {});
        QCOMPARE(lines.size(), 1);
        for (int k = 0; k < 200; ++k) {
            const double t = num(0, 6.28), r = num(500, 1300);
            const NearPlace n = nearestOn(d.prims[0], {5000 + r * std::cos(t), 7000 + r * std::sin(t)});
            QVERIFY(std::abs(std::hypot(n.v.x - 5000, n.v.y - 7000) - 900) < 0.0005);
            QVERIFY(std::abs(n.dist - std::abs(r - 900)) < 0.01);
            QCOMPARE(pointsAlong(lines[0], {n.v.p()}, {0, 0}).size(), 1);
            QCOMPARE(layersAtPoints(d, {}, {SurveyPoint{QStringLiteral("1"), n.v, false, {}}})[0].size(), 1);
        }
    }
    void lineTypes()
    {
        const auto type = [](const char *name, const QList<double> &parts) {
            QByteArray r = QByteArray("0\nLTYPE\n2\n") + name + "\n70\n0\n3\n\n72\n65\n73\n" + QByteArray::number(parts.size()) + "\n40\n1.0\n";
            for (const double v : parts)
                r += "49\n" + QByteArray::number(v) + "\n";
            return r;
        };
        const auto drawing = [&](const QByteArray &scale) {
            const auto line = [](const char *layer, const QByteArray &extra) { return QByteArray("0\nLINE\n8\n") + layer + "\n" + extra + "10\n0.0\n20\n0.0\n11\n50.0\n21\n0.0\n"; };
            return "0\nSECTION\n2\nHEADER\n9\n$LTSCALE\n40\n" + scale + "\n0\nENDSEC\n0\nSECTION\n2\nTABLES\n0\nTABLE\n2\nLTYPE\n70\n5\n"
                   + type("KRESKI", {4, -1}) + type("OD_PRZERWY", {-3, 3}) + type("KROPKA", {4, -1.5, 0, -1.5}) + type("W_LINE", {0.5, -0.2, -0.1}) + type("ZNAKI", {5, 0, 5}) + type("SAMA_PRZERWA", {-1})
                   + "0\nENDTAB\n0\nTABLE\n2\nLAYER\n70\n2\n0\nLAYER\n2\nA\n70\n0\n62\n1\n6\nKRESKI\n0\nLAYER\n2\nB\n70\n0\n62\n1\n6\nCONTINUOUS\n0\nENDTAB\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n"
                   + line("A", "") + line("A", "6\nCONTINUOUS\n") + line("B", "") + line("B", "6\nod_przerwy\n") + line("B", "6\nKROPKA\n48\n0.5\n") + line("B", "6\nW_LINE\n") + line("B", "6\nZNAKI\n") + line("B", "6\nSAMA_PRZERWA\n") + "0\nENDSEC\n0\nEOF\n";
        };
        const Drawing d = readDxf(drawing("2.0"));
        QCOMPARE(d.prims.size(), 8);
        using V = QVector<double>;
        QCOMPARE(d.prims[0].dash, (V{8, 2})); // of its layer, times $LTSCALE
        QVERIFY(d.prims[1].dash.isEmpty() && d.prims[2].dash.isEmpty() && d.prims[6].dash.isEmpty() && d.prims[7].dash.isEmpty());
        QCOMPARE(d.prims[3].dash, (V{6, 6}));
        QCOMPARE(d.prims[4].dash, (V{4, 1.5, 0, 1.5}));
        QCOMPARE(d.prims[5].dash.size(), 2);
        QVERIFY(std::abs(d.prims[5].dash[1] - 0.6) < 1e-9);
        // kept when the drawing is attached to one with another scale of the lines
        ExportOptions o;
        o.join.drawing = &d;
        const Drawing t = readDxf(appendToDxf(readDxf(drawing("5.0")), o));
        QCOMPARE(t.prims.size(), 16);
        for (int i = 0; i < 8; ++i) {
            QCOMPARE(t.prims[8 + i].dash.size(), d.prims[i].dash.size());
            for (qsizetype k = 0; k < d.prims[i].dash.size(); ++k)
                QVERIFY(std::abs(t.prims[8 + i].dash[k] - d.prims[i].dash[k]) < 1e-6);
        }
    }
    void stakes()
    {
        const auto along = [](const QVector<Vertex> &v) {
            QVector<double> r;
            for (qsizetype i = 1; i < v.size(); ++i)
                r << std::round(std::hypot(v[i].x - v[i - 1].x, v[i].y - v[i - 1].y) * 1000) / 1000;
            return r;
        };
        // sides of 70, 200 and 40 m, in one polyline
        const Drawing d = readDxf(file(lw("0", v(0, 0) + v(70, 0) + v(70, 200) + v(110, 200))));
        QCOMPARE(along(stakeVertices(d, wholeLines(d, {}), 40)), (QVector<double>{35, 35, 40, 40, 40, 40, 40, 40}));
        QCOMPARE(along(stakeVertices(d, wholeLines(d, {}), 1000)), (QVector<double>{70, 200, 40}));
        QCOMPARE(along(stakeVertices(d, wholeLines(d, {}), 100)), (QVector<double>{70, 100, 100, 40}));
        // rounded coordinates do not add a point
        const Drawing r = readDxf(file(lw("0", v(0, 0) + v(200.01, 0))));
        QCOMPARE(stakeVertices(r, wholeLines(r, {}), 40).size(), 6);
        // separate pieces drawn in opposite directions are one line, in order
        const Drawing p = readDxf(file(lw("0", v(0, 0) + v(80, 0)) + lw("0", v(200, 0) + v(80, 0))));
        const auto q = stakeVertices(p, wholeLines(p, {}), 40);
        QCOMPARE(along(q), (QVector<double>{40, 40, 40, 40, 40}));
        // an outline: every corner once
        const Drawing c = readDxf(file(lw("1", v(0, 0) + v(60, 0) + v(60, 60) + v(0, 60))));
        QCOMPARE(stakeVertices(c, wholeLines(c, {}), 40).size(), 8);
        // a circle and an arc: on the curve, evenly
        const Drawing o = readDxf(file("0\nCIRCLE\n8\n0\n10\n500.0\n20\n500.0\n40\n100.0\n"));
        const auto ring = stakeVertices(o, wholeLines(o, {}), 40);
        QCOMPARE(ring.size(), 16); // 628 m
        for (const Vertex &x : ring)
            QVERIFY(std::abs(std::hypot(x.x - 500, x.y - 500) - 100) < 0.001);
        const Drawing a = readDxf(file("0\nARC\n8\n0\n10\n0.0\n20\n0.0\n40\n100.0\n50\n0.0\n51\n90.0\n"));
        const auto bow = stakeVertices(a, wholeLines(a, {}), 40); // 157 m
        QCOMPARE(bow.size(), 5);
        for (const double x : along(bow))
            QVERIFY(std::abs(x - 200 * std::sin(std::acos(-1.0) / 16)) < 0.01);
        const Drawing small = readDxf(file("0\nCIRCLE\n8\n0\n10\n500.0\n20\n500.0\n40\n0.5\n"));
        QVERIFY(stakeVertices(small, wholeLines(small, {}), 40).isEmpty()); // the sign of a pole
    }
    void pointsOnLine()
    {
        const Drawing d = readDxf(file(lw("0", v(0, 0) + v(10, 0) + v(10, 10)) + lw("1", v(100, 0) + v(110, 0) + v(110, 10) + v(100, 10))));
        const auto w = wholeLines(d, {});
        QCOMPARE(w.size(), 2);
        const WholeLine &open = w[0].closed ? w[1] : w[0], &closed = w[0].closed ? w[0] : w[1];
        const QVector<QPointF> p{{10, 10}, {0, 0}, {5, 0.01}, {10, 0}, {5, 1}, {100, 0}, {110, 0}, {110, 10}, {100, 10}};
        QCOMPARE(pointsAlong(open, p, {1, 0}), (QVector<int>{1, 2, 3, 0}));
        QCOMPARE(pointsAlong(open, p, {10, 8}), (QVector<int>{0, 3, 2, 1}));
        QCOMPARE(pointsAlong(closed, p, {101, 9}), (QVector<int>{8, 7, 6, 5})); // clockwise
        QCOMPARE(pointsAlong(closed, p, {109, 1}, true), (QVector<int>{6, 7, 8, 5}));
        QVERIFY(pointsAlong(open, {{50, 50}}, {0, 0}).isEmpty());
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
