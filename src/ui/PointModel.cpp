#include "PointModel.h"
#include <algorithm>

PointModel::PointModel(Session *s, QObject *parent) : QAbstractTableModel(parent), s_(s)
{
    connect(s, &Session::changed, this, &PointModel::reload);
    connect(s, &Session::viewChanged, this, [this] {
        if (rowCount())
            emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    });
}

void PointModel::reload()
{
    beginResetModel();
    const auto &p = s_->state().points;
    heights_ = std::any_of(p.begin(), p.end(), [](const SurveyPoint &q) { return q.v.z != 0; });
    endResetModel();
}

void PointModel::setDecimals(int d)
{
    beginResetModel();
    decimals_ = d;
    endResetModel();
}

QStringList PointModel::header() const
{
    QStringList h{QStringLiteral("Nr"), QStringLiteral("X"), QStringLiteral("Y")};
    if (heights_)
        h << QStringLiteral("H");
    return h;
}

QStringList PointModel::row(int i) const
{
    const SurveyPoint &p = s_->state().points[i];
    const QPointF c = s_->outCoords(p.v);
    QStringList r{p.nr, QString::number(c.y(), 'f', decimals_), QString::number(c.x(), 'f', decimals_)};
    if (heights_)
        r << QString::number(p.v.z, 'f', decimals_);
    return r;
}

QVector<int> PointModel::visibleRows() const
{
    QVector<int> r;
    const QVector<bool> visible = s_->visiblePoints();
    for (int i = 0; i < visible.size(); ++i)
        if (visible[i])
            r << i;
    return r;
}

int PointModel::rowCount(const QModelIndex &p) const { return p.isValid() ? 0 : int(s_->state().points.size()); }
int PointModel::columnCount(const QModelIndex &p) const { return p.isValid() ? 0 : heights_ ? 5 : 4; }

QVariant PointModel::data(const QModelIndex &i, int role) const
{
    if (!i.isValid())
        return {};
    if (role == Qt::DisplayRole || role == Qt::EditRole)
        return i.column() == columnCount() - 1 ? s_->state().points[i.row()].layer : row(i.row()).value(i.column());
    if (role == Qt::TextAlignmentRole)
        return int(Qt::AlignVCenter | (i.column() && i.column() < columnCount() - 1 ? Qt::AlignRight : Qt::AlignLeft));
    return {};
}

bool PointModel::setData(const QModelIndex &i, const QVariant &v, int role)
{
    if (role != Qt::EditRole || i.column() != 0)
        return false;
    const QString nr = v.toString().simplified().replace(u' ', u'_');
    Session::State s = s_->state();
    if (nr.isEmpty() || nr == s.points[i.row()].nr)
        return false;
    for (const SurveyPoint &p : s.points)
        if (p.nr == nr) {
            emit rejected(QStringLiteral("Punkt o numerze %1 już istnieje.").arg(nr));
            return false;
        }
    s.points[i.row()].nr = nr;
    // Change the model only after the cell editor has closed
    QMetaObject::invokeMethod(this, [this, s] { s_->apply(s); }, Qt::QueuedConnection);
    return true;
}

QVariant PointModel::headerData(int s, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::DisplayRole)
        return s == columnCount() - 1 ? QStringLiteral("Warstwa") : header().value(s);
    if (role == Qt::ToolTipRole && (s == 1 || s == 2))
        return s == 1 ? QStringLiteral("X: współrzędna północna") : QStringLiteral("Y: współrzędna wschodnia (z numerem strefy)");
    return {};
}

Qt::ItemFlags PointModel::flags(const QModelIndex &i) const
{
    const Qt::ItemFlags f = QAbstractTableModel::flags(i);
    return i.column() == 0 ? f | Qt::ItemIsEditable : f;
}
