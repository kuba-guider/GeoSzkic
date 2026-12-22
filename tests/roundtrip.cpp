#include "Crs.h"
#include "DxfReader.h"
#include "DxfWriter.h"
#include "Tools.h"
#include <QFile>
#include <QTextStream>

int main(int argc, char **argv)
{
    QTextStream out(stdout);
    if (argc < 3)
        return 2;
    try {
        const Drawing d = readDxfFile(QString::fromLocal8Bit(argv[1]));
        QVector<int> all;
        for (int i = 0; i < d.prims.size(); ++i) {
            all.push_back(i);
            const Prim &p = d.prims[i];
            if (d.prims.size() < 60)
                out << d.layers[p.layer].name << " t" << p.type << " pts" << p.pts.size() << " box " << p.box.x() << ',' << p.box.y() << ' '
                    << p.box.width() << 'x' << p.box.height() << ' ' << p.text << '\n';
        }
        ExportOptions o;
        const LinesResult r = polygonsToLines(d, all, {});
        o.lines.push_back({QStringLiteral("LINIE"), qRgb(214, 51, 74), r.segs});
        addPoints(o.points, collectVertices(d, all), QStringLiteral("P"), 1, nullptr);
        QFile f(QString::fromLocal8Bit(argv[2]));
        if (!f.open(QIODevice::WriteOnly))
            return 3;
        f.write(appendToDxf(d, o));
        out << "prims " << d.prims.size() << " polygons " << r.polygons << " segs " << r.segs.size() << " dup " << r.duplicates << " points "
            << o.points.size() << '\n';
        for (auto it = d.skipped.cbegin(); it != d.skipped.cend(); ++it)
            out << "skipped " << it.key() << ' ' << it.value() << '\n';
    } catch (const std::exception &e) {
        out << "ERROR " << e.what() << '\n';
        return 1;
    }
}
