#pragma once
#include <QPageSize>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <optional>

struct PrintSettings {
    // A sheet placed on the drawing by hand
    struct Spot {
        QPointF center; // display axes
        bool landscape = false;
    };
    QString title = {};
    QPageSize::PageSizeId paper = QPageSize::A4;
    bool landscape = false;             // of the next sheet and of the coordinate list
    std::optional<QPointF> center = {}; // drawing position at the middle of the map; empty = centred
    bool labels = true;
    bool frame = true;
    bool footer = false;
    bool table = false;
    QVector<Spot> sheets = {};          // empty = one sheet at `center`

    int maps() const { return sheets.isEmpty() ? 1 : int(sheets.size()); }
    // Settings of a single sheet
    PrintSettings at(int i) const;
};

// Sheet geometry in millimetres.
struct Sheet {
    QRectF paper, page, map, foot;
};
Sheet sheetFor(const PrintSettings &o);
// The part of the drawing shown on a sheet, in display axes
QRectF sheetArea(const PrintSettings &o, const PrintSettings::Spot &s, int scale);
