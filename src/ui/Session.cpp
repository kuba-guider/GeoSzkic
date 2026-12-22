#include "Session.h"
#include "DxfReader.h"
#include "Labels.h"
#include "Tools.h"
#include <QJsonArray>
#include <algorithm>

void Session::load(const QString &path)
{
    Drawing d = readDxfFile(path); // on error the current drawing is kept
    if (d.prims.isEmpty())
    {
        QStringList l;
        for (auto it = d.skipped.cbegin(); it != d.skipped.cend(); ++it)
            l << it.key() + QStringLiteral(" (%1)").arg(it.value());
        throw DxfError(l.isEmpty() ? QStringLiteral("Rysunek w tym pliku jest pusty.")
                                   : QStringLiteral("Program nie potrafi jeszcze pokazać obiektów z tego pliku: ") + l.join(QStringLiteral(", ")) + u'.');
    }
    drawing_ = std::move(d);
    path_ = path;
    state_ = {};
    undo_.clear();
    redo_.clear();
    selected_.clear();
    selectedPrims_.clear();
    hidden_.clear();
    modified_ = false;
    // Guess the coordinate system from the median position of all objects
    QVector<double> xs, ys;
    for (const Prim &p : drawing_.prims) {
        xs.push_back(p.pts[0].x());
        ys.push_back(p.pts[0].y());
    }
    const auto median = [](QVector<double> &v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    const QPointF mid(median(xs), median(ys));
    const CrsGuess g = guessCrs(mid);
    crs_ = g.crs;
    swapped_ = g.swapped;
    outCrs_ = crs_ == Crs::Pl1992 ? nearestZone(toWorld(mid), crs_) : crs_;
    // Whole drawing on A4, landscape for wide drawings
    const QSizeF size = visibleBox().size();
    scale_ = fitScale(size, size.width() > size.height() * 1.1 ? QSizeF(261, 174) : QSizeF(174, 261));
    emit loaded();
    ++version_;
    emit changed();
}

void Session::apply(State s)
{
    undo_.push_back(state_);
    if (undo_.size() > 200)
        undo_.removeFirst();
    redo_.clear();
    state_ = std::move(s);
    syncRemoved();
    modified_ = true;
    ++version_;
    emit changed();
}

void Session::undo()
{
    if (undo_.isEmpty())
        return;
    redo_.push_back(state_);
    state_ = undo_.takeLast();
    syncRemoved();
    modified_ = true;
    ++version_;
    emit changed();
}

void Session::redo()
{
    if (redo_.isEmpty())
        return;
    undo_.push_back(state_);
    state_ = redo_.takeLast();
    syncRemoved();
    modified_ = true;
    ++version_;
    emit changed();
}

void Session::markSaved()
{
    modified_ = false;
    emit changed();
}

void Session::setSketch(int scale, double mm)
{
    scale_ = scale;
    labelMm_ = mm;
    ++version_;
    emit viewChanged();
}

void Session::setCrs(Crs c, bool swapped)
{
    crs_ = c;
    swapped_ = swapped;
    ++version_;
    outCrs_ = c;
    if (c == Crs::Pl1992 && !drawing_.prims.isEmpty())
        outCrs_ = nearestZone(toWorld(drawing_.prims[0].pts[0]), c);
    emit viewChanged();
}

void Session::setOutCrs(Crs c)
{
    outCrs_ = crs_ == Crs::Local ? crs_ : c;
    emit viewChanged();
}

bool Session::ownsLayer(const QString &name) const
{
    const int i = drawing_.findLayer(name);
    return i >= 0 && !drawing_.layers[i].removed;
}

bool Session::layerVisible(const QString &name) const
{
    return ownsLayer(name) ? drawing_.layers[drawing_.findLayer(name)].visible : !hidden_.contains(name.toUpper());
}

void Session::setLayerVisible(const QString &name, bool on)
{
    if (ownsLayer(name))
        drawing_.layers[drawing_.findLayer(name)].visible = on;
    else if (on)
        hidden_.remove(name.toUpper());
    else
        hidden_.insert(name.toUpper());
    dropHiddenSelection();
    ++version_;
    emit viewChanged();
}

void Session::setAllVisible(bool on)
{
    for (Layer &l : drawing_.layers)
        l.visible = on;
    hidden_.clear();
    if (!on) {
        for (const AddedLayer &l : std::as_const(state_.added))
            hidden_.insert(l.name.toUpper());
        for (const SurveyPoint &p : std::as_const(state_.points))
            hidden_.insert(p.layer.toUpper());
    }
    dropHiddenSelection();
    ++version_;
    emit viewChanged();
}

void Session::deleteLayer(const QString &name)
{
    const auto same = [&](const QString &n) { return n.compare(name, Qt::CaseInsensitive) == 0; };
    State s = state_;
    s.points.removeIf([&](const SurveyPoint &p) { return same(p.layer); });
    s.added.removeIf([&](const AddedLayer &l) { return same(l.name); });
    if (ownsLayer(name))
        s.removed.insert(name.toUpper());
    apply(std::move(s));
}

QVector<bool> Session::visiblePoints() const
{
    QHash<QString, bool> known;
    QVector<bool> r;
    r.reserve(state_.points.size());
    for (const SurveyPoint &p : state_.points) {
        auto it = known.constFind(p.layer);
        if (it == known.cend())
            it = known.insert(p.layer, layerVisible(p.layer));
        r.push_back(*it);
    }
    return r;
}

void Session::syncRemoved()
{
    for (Layer &l : drawing_.layers)
        l.removed = state_.removed.contains(l.name.toUpper());
    dropHiddenSelection();
}

void Session::dropHiddenSelection()
{
    selected_.removeIf([this](const WholeLine &l) {
        const auto gone = [this](int i) { return !drawing_.isShown(drawing_.prims[i]); };
        const auto same = [&](const AddedLayer &a) { return a.name.compare(l.layer, Qt::CaseInsensitive) == 0; };
        return !layerVisible(l.layer) || std::any_of(l.prims.cbegin(), l.prims.cend(), gone)
            || (!l.segs.isEmpty() && std::none_of(state_.added.cbegin(), state_.added.cend(), same));
    });
    syncSelection();
}

void Session::syncSelection()
{
    selectedPrims_.clear();
    for (const WholeLine &l : std::as_const(selected_))
        for (const int i : l.prims)
            selectedPrims_.insert(i);
}

void Session::toggleSelected(const WholeLine &line)
{
    const auto same = [&](const WholeLine &l) { return l.layer == line.layer && l.prims == line.prims && l.pts == line.pts; };
    if (!selected_.removeIf(same))
        selected_.push_back(line);
    syncSelection();
    emit viewChanged();
}

void Session::setSelection(QVector<WholeLine> lines)
{
    selected_ = std::move(lines);
    syncSelection();
    emit viewChanged();
}

void Session::clearSelection()
{
    if (selected_.isEmpty())
        return;
    selected_.clear();
    selectedPrims_.clear();
    emit viewChanged();
}

QVector<int> Session::targets() const
{
    // Hatches usually repeat an outline drawn next to them. Without a selection they are
    // taken only from drawings that have nothing else.
    const bool lines = std::any_of(drawing_.prims.cbegin(), drawing_.prims.cend(), [this](const Prim &p) { return !p.hatch && p.verts.size() > 1 && drawing_.isShown(p); });
    QVector<int> r;
    for (int i = 0; i < drawing_.prims.size(); ++i)
        if (selected_.isEmpty() ? drawing_.isShown(drawing_.prims[i]) && !(lines && drawing_.prims[i].hatch) : selectedPrims_.contains(i))
            r.push_back(i);
    return r;
}

QVector<Vertex> Session::targetVertices() const
{
    QVector<Vertex> r = collectVertices(drawing_, targets());
    for (const WholeLine &l : selected_)
        for (const Segment &g : l.segs)
            r << g.a << g.b;
    return r;
}

QRectF Session::visibleBox() const
{
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    const auto grow = [&](QPointF p) {
        p = toWorld(p);
        x0 = std::min(x0, p.x());
        x1 = std::max(x1, p.x());
        y0 = std::min(y0, p.y());
        y1 = std::max(y1, p.y());
    };
    for (const Prim &p : drawing_.prims)
        if (drawing_.isShown(p)) {
            grow(p.box.topLeft());
            grow(p.box.bottomRight());
        }
    const QVector<bool> shown = visiblePoints();
    for (qsizetype i = 0; i < shown.size(); ++i)
        if (shown[i])
            grow(state_.points[i].v.p());
    return x1 < x0 ? QRectF() : QRectF(x0, y0, x1 - x0, y1 - y0);
}

QPointF Session::outCoords(const Vertex &v) const
{
    const QPointF w = toWorld(v.p());
    return convertCrs(w, crs_, outCrs_).value_or(w);
}

QJsonObject Session::toJson() const
{
    QJsonArray pts, added;
    for (const SurveyPoint &p : state_.points)
        pts.push_back(QJsonArray{p.nr, p.v.x, p.v.y, p.v.z, p.moved, p.label.x(), p.label.y(), p.layer});
    for (const AddedLayer &l : state_.added) {
        QJsonArray s;
        for (const Segment &g : l.segs)
            s.push_back(QJsonArray{g.a.x, g.a.y, g.a.z, g.b.x, g.b.y, g.b.z, g.bulge});
        added.push_back(QJsonObject{{"name", l.name}, {"color", double(l.color)}, {"segs", s}});
    }
    return {{"path", path_}, {"crs", int(crs_)}, {"out", int(outCrs_)}, {"swap", swapped_}, {"scale", scale_}, {"labelMm", labelMm_}, {"removed", QJsonArray::fromStringList(QStringList(state_.removed.cbegin(), state_.removed.cend()))}, {"points", pts}, {"added", added}};
}

void Session::restore(const QJsonObject &o)
{
    load(o["path"].toString());
    State s;
    for (const QJsonValue v : o["removed"].toArray())
        s.removed.insert(v.toString());
    for (const QJsonValue v : o["points"].toArray()) {
        const QJsonArray a = v.toArray();
        s.points.push_back({a[0].toString(), {a[1].toDouble(), a[2].toDouble(), a[3].toDouble()}, a[4].toBool(), {a[5].toDouble(), a[6].toDouble()}, a[7].toString()});
    }
    for (const QJsonValue v : o["added"].toArray()) {
        AddedLayer l;
        l.name = v["name"].toString();
        l.color = QRgb(v["color"].toDouble());
        for (const QJsonValue w : v["segs"].toArray()) {
            const QJsonArray a = w.toArray();
            l.segs.push_back({{a[0].toDouble(), a[1].toDouble(), a[2].toDouble()}, {a[3].toDouble(), a[4].toDouble(), a[5].toDouble()}, a[6].toDouble()});
        }
        s.added.push_back(l);
    }
    crs_ = Crs(o["crs"].toInt());
    outCrs_ = Crs(o["out"].toInt());
    swapped_ = o["swap"].toBool();
    scale_ = std::max(1, o["scale"].toInt(scale_));
    labelMm_ = o["labelMm"].toDouble(labelMm_);
    apply(std::move(s));
    emit viewChanged();
}
