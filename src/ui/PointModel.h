#pragma once
#include "Session.h"
#include <QAbstractTableModel>

class PointModel : public QAbstractTableModel {
    Q_OBJECT
public:
    explicit PointModel(Session *s, QObject *parent = nullptr);
    int decimals() const { return decimals_; }
    void setDecimals(int d);
    bool hasHeights() const { return heights_; }
    // Cells of one row as text: number, X (north), Y (east), optionally H
    QStringList row(int i) const;
    QStringList header() const;
    QVector<int> visibleRows() const; // points on the sketch, for the printed list

    int rowCount(const QModelIndex &p = {}) const override;
    int columnCount(const QModelIndex &p = {}) const override;
    QVariant data(const QModelIndex &i, int role) const override;
    bool setData(const QModelIndex &i, const QVariant &v, int role) override;
    QVariant headerData(int s, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &i) const override;

signals:
    void rejected(const QString &why);

private:
    Session *s_;
    int decimals_ = 2;
    bool heights_ = false;
    void reload();
};
