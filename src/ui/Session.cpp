#include "Session.h"
#include "DxfReader.h"
#include "Labels.h"
#include "Tools.h"
#include <QCollator>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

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
    originals_.clear();
    textScale_ = 1;
    hidden_.clear();
    touching_.reset();
    before_.reset();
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
    touching_.reset();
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
    touching_.reset();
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
    touching_.reset();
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

void Session::setPointStyle(const PointStyle &p)
{
    pointStyle_ = p;
    ++version_; // numbers keep off the marker
    emit viewChanged();
}

QString Session::LayerInfo::label() const
{
    QStringList info;
    if (added)
        info << QStringLiteral("nowa");
    if (objects || !added)
        info << QString::number(objects);
    if (points)
        info << QStringLiteral("punkty: ") + QString::number(points);
    return name + QStringLiteral(" (") + info.join(QStringLiteral(", ")) + u')';
}

QVector<Session::LayerInfo> Session::layerList() const
{
    QHash<QString, int> count; // points per layer
    for (const SurveyPoint &p : state_.points)
        ++count[p.layer.toUpper()];
    QVector<LayerInfo> r;
    QSet<QString> listed;
    const auto add = [&](const QString &name, QRgb color, bool added, int objects) {
        const QString key = name.toUpper();
        if (listed.contains(key))
            return;
        listed.insert(key);
        r.push_back({name, color, added, objects, count.value(key)});
    };
    for (const AddedLayer &l : state_.added)
        add(l.name, l.color, true, int(l.segs.size()));
    QHash<QString, int> notes;
    for (const Note &n : state_.notes)
        ++notes[n.layer.toUpper()];
    for (const Note &n : state_.notes)
        if (!ownsLayer(n.layer))
            add(n.layer, n.color, true, notes.value(n.layer.toUpper()));
    for (const SurveyPoint &p : state_.points)
        if (!listed.contains(p.layer.toUpper()) && !ownsLayer(p.layer))
            add(p.layer, pointStyle_.color, true, 0);
    for (const Layer &l : drawing_.layers)
        if (!l.removed && (l.count || count.contains(l.name.toUpper())))
            add(l.name, l.color, false, l.count);
    QCollator order{QLocale(QLocale::Polish)};
    order.setNumericMode(true); // 2 before 10
    order.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(r.begin(), r.end(), [&](const LayerInfo &a, const LayerInfo &b) { return order.compare(a.name, b.name) < 0; });
    return r;
}

void Session::showOnly(const QStringList &names)
{
    const QVector<LayerInfo> all = layerList();
    if (!before_) {
        QSet<QString> hidden;
        for (const LayerInfo &l : all)
            if (!layerVisible(l.name))
                hidden.insert(l.name.toUpper());
        before_ = hidden;
    }
    const std::optional<QSet<QString>> keep = before_;
    setAllVisible(false);
    for (const QString &n : names) {
        if (ownsLayer(n))
            drawing_.layers[drawing_.findLayer(n)].visible = true;
        else
            hidden_.remove(n.toUpper());
    }
    // the points of the chosen lines stay with them
    for (const LayerInfo &l : all)
        if (withLines_ && l.points && !l.objects && !(keep && keep->contains(l.name.toUpper()))) {
            hidden_.remove(l.name.toUpper());
            if (ownsLayer(l.name))
                drawing_.layers[drawing_.findLayer(l.name)].visible = true;
        }
    before_ = keep;
    onlyPoints_ = std::any_of(all.cbegin(), all.cend(), [&](const LayerInfo &l) { return l.points && !l.objects && names.contains(l.name, Qt::CaseInsensitive); });
    ++version_;
    emit viewChanged();
}

void Session::restoreVisible()
{
    if (!before_)
        return;
    const QSet<QString> hidden = *before_;
    setAllVisible(true);
    for (Layer &l : drawing_.layers)
        l.visible = !hidden.contains(l.name.toUpper());
    for (const LayerInfo &l : layerList())
        if (!ownsLayer(l.name) && hidden.contains(l.name.toUpper()))
            hidden_.insert(l.name.toUpper());
    dropHiddenSelection();
    ++version_;
    emit viewChanged();
}

void Session::setAllVisible(bool on)
{
    before_.reset();
    for (Layer &l : drawing_.layers)
        l.visible = on;
    hidden_.clear();
    if (!on) {
        for (const AddedLayer &l : std::as_const(state_.added))
            hidden_.insert(l.name.toUpper());
        for (const SurveyPoint &p : std::as_const(state_.points))
            hidden_.insert(p.layer.toUpper());
        for (const Note &n : std::as_const(state_.notes))
            hidden_.insert(n.layer.toUpper());
    }
    dropHiddenSelection();
    ++version_;
    emit viewChanged();
}

void Session::deleteLayers(const QStringList &names)
{
    const auto among = [&](const QString &n) { return names.contains(n, Qt::CaseInsensitive); };
    State s = state_;
    s.points.removeIf([&](const SurveyPoint &p) { return among(p.layer); });
    s.added.removeIf([&](const AddedLayer &l) { return among(l.name); });
    s.notes.removeIf([&](const Note &n) { return among(n.layer); });
    for (const QString &n : names)
        if (ownsLayer(n))
            s.removed.insert(n.toUpper());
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
    if (!withLines_ || (before_ && onlyPoints_))
        return r;
    QVector<bool> on; // by the indices of layersAtPoints()
    for (const Layer &l : drawing_.layers)
        on.push_back(l.visible);
    for (const AddedLayer &l : state_.added)
        on.push_back(layerVisible(l.name));
    if (!on.contains(false))
        return r;
    if (!touching_)
        touching_ = layersAtPoints(drawing_, state_.added, state_.points);
    for (qsizetype i = 0; i < r.size(); ++i) {
        const QVector<int> &at = (*touching_)[i];
        r[i] = r[i] && ((at.isEmpty() && !before_) || std::any_of(at.cbegin(), at.cend(), [&](int l) { return on[l]; }));
    }
    return r;
}

void Session::setHidesWithLines(bool on)
{
    withLines_ = on;
    ++version_;
    emit viewChanged();
}

void Session::syncRemoved()
{
    for (Layer &l : drawing_.layers)
        l.removed = state_.removed.contains(l.name.toUpper());
    syncTexts();
    dropHiddenSelection();
}

// The drawing in memory shows the changed texts, so everything else needs no special care
void Session::syncTexts()
{
    for (auto it = originals_.cbegin(); it != originals_.cend(); ++it)
        drawing_.prims[it.key()] = *it;
    originals_.clear();
    for (auto it = state_.edits.cbegin(); it != state_.edits.cend(); ++it) {
        if (it.key() < 0 || it.key() >= drawing_.prims.size() || drawing_.prims[it.key()].src < 0)
            continue;
        Prim &p = drawing_.prims[it.key()];
        originals_.insert(it.key(), p);
        if (!it->text.isNull())
            p.text = it->text;
        p.pts[0] += it->by;
        const double a = it->angle * M_PI / 180, c = std::cos(a), s = std::sin(a);
        p.dir = {p.dir.x() * c - p.dir.y() * s, p.dir.x() * s + p.dir.y() * c};
        p.gone = it->gone;
        p.height *= it->scale;
        p.box = QRectF(p.pts[0], QSizeF(0, 0));
    }
}

void Session::setTextScale(double k)
{
    k = std::clamp(k, 0.05, 20.0);
    const double f = k / textScale_;
    for (Prim &p : drawing_.prims)
        if (p.type == Prim::Text)
            p.height *= f;
    for (Prim &p : originals_)
        p.height *= f;
    textScale_ = k;
    ++version_;
    emit viewChanged();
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
        pts.push_back(QJsonArray{p.nr, p.v.x, p.v.y, p.v.z, p.moved, p.label.x(), p.label.y(), p.layer, p.noLeader});
    for (const AddedLayer &l : state_.added) {
        QJsonArray s;
        for (const Segment &g : l.segs)
            s.push_back(QJsonArray{g.a.x, g.a.y, g.a.z, g.b.x, g.b.y, g.b.z, g.bulge});
        added.push_back(QJsonObject{{"name", l.name}, {"color", double(l.color)}, {"segs", s}});
    }
    QJsonArray notes, edits;
    for (const Note &n : state_.notes)
        notes.push_back(QJsonArray{n.text, n.at.x(), n.at.y(), n.angle, n.mm, n.layer, double(n.color)});
    for (auto it = state_.edits.cbegin(); it != state_.edits.cend(); ++it)
        edits.push_back(QJsonArray{it.key(), it->text.isNull() ? QJsonValue() : QJsonValue(it->text), it->by.x(), it->by.y(), it->angle, it->gone, it->scale});
    return {{"notes", notes}, {"edits", edits}, {"textScale", textScale_}, {"path", path_}, {"crs", int(crs_)}, {"out", int(outCrs_)}, {"swap", swapped_}, {"scale", scale_}, {"labelMm", labelMm_}, {"removed", QJsonArray::fromStringList(QStringList(state_.removed.cbegin(), state_.removed.cend()))}, {"points", pts}, {"added", added}};
}

void Session::restore(const QJsonObject &o)
{
    load(o["path"].toString());
    State s;
    for (const QJsonValue v : o["removed"].toArray())
        s.removed.insert(v.toString());
    for (const QJsonValue v : o["points"].toArray()) {
        const QJsonArray a = v.toArray();
        s.points.push_back({a[0].toString(), {a[1].toDouble(), a[2].toDouble(), a[3].toDouble()}, a[4].toBool(), {a[5].toDouble(), a[6].toDouble()}, a[7].toString(), a[8].toBool()});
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
    for (const QJsonValue v : o["notes"].toArray()) {
        const QJsonArray a = v.toArray();
        s.notes.push_back({a[0].toString(), {a[1].toDouble(), a[2].toDouble()}, a[3].toDouble(), a[4].toDouble(), a[5].toString(), QRgb(a[6].toDouble())});
    }
    for (const QJsonValue v : o["edits"].toArray()) {
        const QJsonArray a = v.toArray();
        s.edits.insert(a[0].toInt(), {a[1].isString() ? a[1].toString(QStringLiteral("")) : QString(), {a[2].toDouble(), a[3].toDouble()}, a[4].toDouble(), a[5].toBool(), a[6].toDouble(1)});
    }
    crs_ = Crs(o["crs"].toInt());
    outCrs_ = Crs(o["out"].toInt());
    swapped_ = o["swap"].toBool();
    scale_ = std::max(1, o["scale"].toInt(scale_));
    labelMm_ = o["labelMm"].toDouble(labelMm_);
    apply(std::move(s));
    setTextScale(o["textScale"].toDouble(1));
}
