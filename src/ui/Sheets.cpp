#include "Sheets.h"
#include <QJsonArray>
#include <algorithm>
#include <cmath>

PrintSettings PrintSettings::at(int i) const
{
    PrintSettings o = *this;
    if (i >= 0 && i < sheets.size()) {
        o.center = sheets[i].center;
        o.landscape = sheets[i].landscape;
    }
    return o;
}

Sheet sheetFor(const PrintSettings &o)
{
    QSizeF z = QPageSize(o.paper).size(QPageSize::Millimeter);
    if (o.landscape)
        z.transpose();
    Sheet s;
    s.paper = QRectF(QPointF(0, 0), z);
    s.page = s.paper.adjusted(10, 10, -10, -10);
    const double foot = o.footer ? 18 : std::clamp(o.space, 0.0, s.page.height() * 0.6);
    s.map = s.page.adjusted(0, 0, 0, -foot);
    s.foot = QRectF(s.page.left(), s.map.bottom(), s.page.width(), foot);
    return s;
}

QRectF sheetArea(const PrintSettings &o, const PrintSettings::Spot &s, int scale)
{
    PrintSettings one = o;
    one.landscape = s.landscape;
    const QSizeF z = sheetFor(one).map.size() * (scale / 1000.0);
    return {s.center.x() - z.width() / 2, s.center.y() - z.height() / 2, z.width(), z.height()};
}

void keepTogether(const PrintSettings &before, int scaleBefore, PrintSettings &now, int scale)
{
    const int n = int(std::min(before.sheets.size(), now.sheets.size()));
    QVector<QRectF> was;
    for (int i = 0; i < n; ++i)
        was << sheetArea(before, before.sheets[i], scaleBefore);
    const auto same = [](double a, double b) { return std::abs(a - b) < 0.001; };
    // Moves b to the neighbour a the way it was: touching side by side, or one above the other
    const auto follow = [&](int a, int b) {
        const QRectF &p = was[a], &q = was[b];
        const bool across = q.top() < p.bottom() - 0.001 && q.bottom() > p.top() + 0.001, along = q.left() < p.right() - 0.001 && q.right() > p.left() + 0.001;
        const QRectF at = sheetArea(now, now.sheets[a], scale);
        const QSizeF size = sheetArea(now, now.sheets[b], scale).size();
        // the free direction: equal edges stay equal, other shifts keep their proportion
        const auto slide = [&](double p0, double p1, double q0, double q1, double a0, double a1, double len) {
            return same(p0, q0) ? a0 + len / 2 : same(p1, q1) ? a1 - len / 2 : (a0 + a1) / 2 + ((q0 + q1) - (p0 + p1)) / 2 * (a1 - a0) / (p1 - p0);
        };
        if (across && (same(p.right(), q.left()) || same(p.left(), q.right()))) {
            const double x = same(p.right(), q.left()) ? at.right() + size.width() / 2 : at.left() - size.width() / 2;
            now.sheets[b].center = {x, slide(p.top(), p.bottom(), q.top(), q.bottom(), at.top(), at.bottom(), size.height())};
            return true;
        }
        if (along && (same(p.bottom(), q.top()) || same(p.top(), q.bottom()))) {
            const double y = same(p.bottom(), q.top()) ? at.bottom() + size.height() / 2 : at.top() - size.height() / 2;
            now.sheets[b].center = {slide(p.left(), p.right(), q.left(), q.right(), at.left(), at.right(), size.width()), y};
            return true;
        }
        return false;
    };
    QVector<bool> done(n, false);
    for (int root = 0; root < n; ++root) {
        if (done[root])
            continue;
        done[root] = true;
        QVector<int> queue{root};
        for (qsizetype k = 0; k < queue.size(); ++k)
            for (int b = 0; b < n; ++b)
                if (!done[b] && follow(queue[k], b)) {
                    done[b] = true;
                    queue << b;
                }
    }
}

QJsonObject toJson(const PrintSettings &o)
{
    QJsonArray sheets;
    for (const PrintSettings::Spot &s : o.sheets)
        sheets.push_back(QJsonArray{s.center.x(), s.center.y(), s.landscape});
    QJsonObject r{{"title", o.title}, {"paper", int(o.paper)}, {"landscape", o.landscape}, {"labels", o.labels}, {"frame", o.frame}, {"footer", o.footer}, {"space", o.space}, {"table", o.table}, {"numbers", o.numbers}, {"first", o.first}, {"north", o.north}, {"listMm", o.listMm}, {"sheets", sheets}};
    if (o.center)
        r["center"] = QJsonArray{o.center->x(), o.center->y()};
    return r;
}

PrintSettings printSettingsFrom(const QJsonObject &o)
{
    PrintSettings r;
    r.title = o["title"].toString();
    r.paper = QPageSize::A4;
    for (const QPageSize::PageSizeId id : {QPageSize::A0, QPageSize::A1, QPageSize::A2, QPageSize::A3})
        if (int(id) == o["paper"].toInt())
            r.paper = id;
    r.landscape = o["landscape"].toBool();
    r.labels = o["labels"].toBool(true);
    r.frame = o["frame"].toBool(true);
    r.footer = o["footer"].toBool();
    r.space = std::clamp(o["space"].toDouble(), 0.0, 200.0);
    r.table = o["table"].toBool();
    r.numbers = o["numbers"].toBool();
    r.first = std::clamp(o["first"].toInt(1), 1, 9999);
    r.north = o["north"].toBool();
    r.listMm = std::clamp(o["listMm"].toDouble(2), 1.0, 8.0);
    if (const QJsonArray c = o["center"].toArray(); c.size() == 2)
        r.center = QPointF(c[0].toDouble(), c[1].toDouble());
    for (const QJsonValue v : o["sheets"].toArray())
        r.sheets.push_back({{v[0].toDouble(), v[1].toDouble()}, v[2].toBool()});
    return r;
}
