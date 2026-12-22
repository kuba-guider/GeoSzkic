#pragma once
#include "Drawing.h"

struct DxfToken {
    int code = 0;
    qsizetype pos = 0;    // start of the pair (the group code line)
    qsizetype val = 0;    // start of the value
    int len = 0;
};

QVector<DxfToken> tokenizeDxf(const QByteArray &raw);
QByteArray tokenValue(const QByteArray &raw, const DxfToken &t);

Drawing readDxf(const QByteArray &raw);
Drawing readDxfFile(const QString &path);

QString decodeCp1250(const QByteArray &b);
QString decodeDxfText(const QByteArray &b, bool utf8, const QByteArray &codepage);
QRgb aciColor(int index);
// Arc points from a to b (excluding a, including b).
void flattenBulge(QPointF a, QPointF b, double bulge, QVector<QPointF> &out);
