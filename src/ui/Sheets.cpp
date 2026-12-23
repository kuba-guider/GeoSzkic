#include "Sheets.h"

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
    const double foot = o.footer ? 18 : 0;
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
