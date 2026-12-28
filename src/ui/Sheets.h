#pragma once
#include <QJsonObject>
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
        std::optional<QPointF> list = {}; // see below
    };
    QString title = {};
    QPageSize::PageSizeId paper = QPageSize::A4;
    bool landscape = false;             // of the next sheet and of the coordinate list
    std::optional<QPointF> center = {}; // drawing position at the middle of the map; empty = centred
    bool labels = true;
    bool frame = true;
    bool footer = false;                // our own title block at the bottom
    double space = 0;                   // without it: empty place at the bottom for another one [mm]
    bool table = false;                 // coordinate list on pages of its own
    bool inside = false;                // or on every sheet, with the points of that sheet
    std::optional<QPointF> list = {};   // its upper left corner, from that of the map [mm]; empty = the freest corner
    bool numbers = false;               // page numbers above the frame
    int first = 1;                      // number of the first page
    bool north = false;                 // arrow in the upper right corner of the drawing
    double listMm = 2;                  // text height in the coordinate list
    QVector<Spot> sheets = {};          // empty = one sheet at `center`

    int maps() const { return sheets.isEmpty() ? 1 : int(sheets.size()); }
    // Settings of a single sheet
    PrintSettings at(int i) const;
};

QJsonObject toJson(const PrintSettings &o);
PrintSettings printSettingsFrom(const QJsonObject &o);

// Sheet geometry in millimetres.
struct Sheet {
    QRectF paper, page, map, foot;
};
Sheet sheetFor(const PrintSettings &o);
// The part of the drawing shown on a sheet, in display axes
QRectF sheetArea(const PrintSettings &o, const PrintSettings::Spot &s, int scale);
// After a change of the paper, the bottom or the scale: sheets that touched still touch
void keepTogether(const PrintSettings &before, int scaleBefore, PrintSettings &now, int scale);
