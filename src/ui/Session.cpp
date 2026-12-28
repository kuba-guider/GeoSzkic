#include "Session.h"
#include "DxfReader.h"
#include "Labels.h"
#include "Tools.h"
#include "DxfWriter.h"
#include <QCollator>
#include <QCryptographicHash>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

static QPointF middle(const Drawing &d)
{
    QVector<double> xs, ys;
    for (const Prim &p : d.prims) {
        xs.push_back(p.pts[0].x());
        ys.push_back(p.pts[0].y());
    }
    const auto median = [](QVector<double> &v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    return {median(xs), median(ys)};
}

static Drawing readChecked(const QString &path)
{
    Drawing d = readDxfFile(path);
    if (d.prims.isEmpty()) {
        QStringList l;
        for (auto it = d.skipped.cbegin(); it != d.skipped.cend(); ++it)
            l << it.key() + QStringLiteral(" (%1)").arg(it.value());
        throw DxfError(l.isEmpty() ? QStringLiteral("Rysunek w tym pliku jest pusty.")
                                   : QStringLiteral("Program nie potrafi jeszcze pokazać obiektów z tego pliku: ") + l.join(QStringLiteral(", ")) + u'.');
    }
    return d;
}

static Drawing takeSaved(Drawing d, QVector<SavedPoint> &saved)
{
    saved.clear();
    const QByteArray rest = takeSavedPoints(d, saved);
    if (saved.isEmpty())
        return d;
    Drawing r = readDxf(rest);
    if (r.prims.isEmpty()) { // nothing but points: they stay the drawing
        saved.clear();
        return d;
    }
    r.skipped = d.skipped;
    return r;
}

// The main drawing with all parts written into it. base: its coordinate system, if known.
Drawing Session::build(const QString &path, const QVector<Part> &parts, std::optional<CrsGuess> base, QString *note, QVector<SavedPoint> *saved)
{
    Drawing d = readChecked(path);
    if (saved)
        d = takeSaved(std::move(d), *saved);
    if (parts.isEmpty())
        return d;
    const CrsGuess to = base.value_or(guessCrs(middle(d)));
    for (int i = 0; i < parts.size(); ++i) {
        const Drawing p = readChecked(parts[i].path);
        const CrsGuess from = guessCrs(middle(p));
        ExportOptions o;
        o.join.drawing = &p;
        if (parts[i].ownLayers)
            o.join.suffix = QStringLiteral("_%1").arg(i + 2);
        const bool known = from.crs != Crs::Local && to.crs != Crs::Local;
        o.join.targetSwapped = to.swapped;
        o.join.swapped = known ? from.swapped : to.swapped; // local systems are taken as they are
        QStringList said;
        if (known && from.crs != to.crs) {
            o.join.convert = [&](QPointF w) { return convertCrs(w, from.crs, to.crs).value_or(w); };
            said << QStringLiteral("Przeliczono z układu %1.").arg(crsName(from.crs));
        }
        const auto world = [](QPointF q, bool swapped) { return swapped ? QPointF(q.y(), q.x()) : q; };
        QPointF at = world(middle(p), o.join.swapped);
        if (o.join.convert)
            at = o.join.convert(at);
        const QPointF far = at - world(middle(d), to.swapped);
        if (const double km = std::hypot(far.x(), far.y()) / 1000; km > 5)
            said << QStringLiteral("Uwaga: leży %1 km od głównego rysunku.").arg(km, 0, 'f', 0);
        if (!p.skipped.isEmpty()) {
            QStringList l;
            for (auto it = p.skipped.cbegin(); it != p.skipped.cend(); ++it)
                l << it.key() + QStringLiteral(" (%1)").arg(it.value());
            said << QStringLiteral("Pominięto: ") + l.join(QStringLiteral(", ")) + u'.';
        }
        if (note) // of the last one
            *note = said.join(u' ');
        const QMap<QString, int> skipped = d.skipped;
        d = readDxf(appendToDxf(d, o));
        d.skipped = skipped;
    }
    return d;
}

QVector<Session::Anchor> Session::anchors() const
{
    QVector<Anchor> r;
    for (auto it = state_.edits.cbegin(); it != state_.edits.cend(); ++it)
        if (const auto o = originals_.constFind(it.key()); o != originals_.cend())
            r.push_back({*it, o->text, o->pts[0]});
    return r;
}

// The same words, the nearest ones if they are there more than once
QMap<int, TextEdit> Session::matchTexts(const Drawing &d, const QVector<Anchor> &a, QStringList *lost)
{
    QMap<int, TextEdit> r;
    for (const Anchor &k : a) {
        int best = -1, same = 0;
        double dist = 0;
        for (int i = 0; i < d.prims.size(); ++i) {
            const Prim &p = d.prims[i];
            if (p.src < 0 || p.text != k.text || r.contains(i))
                continue;
            ++same;
            const QPointF v = p.pts[0] - k.at;
            if (const double q = std::hypot(v.x(), v.y()); best < 0 || q < dist) {
                best = i;
                dist = q;
            }
        }
        if (best >= 0 && (dist < 1 || (same == 1 && dist < 50)))
            r.insert(best, k.edit);
        else if (lost)
            *lost << k.text;
    }
    return r;
}

// Shows another version of the drawing and keeps everything the user has done
Session::Lost Session::setDrawing(Drawing d, const QString &path, const QVector<Part> &parts)
{
    Lost lost;
    const QVector<QVector<int>> before = layersAtPoints(drawing_, state_.added, state_.points);
    QSet<QString> hidden;
    for (const Layer &l : std::as_const(drawing_.layers))
        if (!l.visible)
            hidden.insert(l.name.toUpper());
    const QVector<Anchor> texts = anchors();
    QSet<QString> old;
    for (const Layer &l : std::as_const(drawing_.layers))
        old.insert(l.name.toUpper());
    for (Layer &l : d.layers)
        if (const QString key = l.name.toUpper(); old.contains(key))
            l.visible = !hidden.contains(key);
    for (Prim &p : d.prims)
        if (p.type == Prim::Text)
            p.height *= textScale_;
    drawing_ = std::move(d);
    path_ = path;
    parts_ = parts;
    originals_.clear();
    state_.edits = matchTexts(drawing_, texts, &lost.texts);
    undo_.clear(); // earlier steps describe the other version
    redo_.clear();
    selected_.clear();
    before_.reset();
    touching_.reset();
    syncRemoved();
    const QVector<QVector<int>> after = layersAtPoints(drawing_, state_.added, state_.points);
    for (int i = 0; i < after.size(); ++i)
        if (after[i].isEmpty() && !before[i].isEmpty())
            lost.points << i;
    modified_ = true;
    ++version_;
    emit changed();
    emit viewChanged();
    return lost;
}

void Session::attach(const Part &p, QString *note)
{
    QVector<Part> parts = parts_;
    parts.push_back(p);
    QVector<SavedPoint> again; // they are among the points already
    setDrawing(build(path_, parts, CrsGuess{crs_, swapped_}, note, taken_ ? &again : nullptr), path_, parts);
}

void Session::detach(int part)
{
    QVector<Part> parts = parts_;
    parts.removeAt(part);
    QVector<SavedPoint> again;
    setDrawing(build(path_, parts, CrsGuess{crs_, swapped_}, nullptr, taken_ ? &again : nullptr), path_, parts);
}

Session::Lost Session::replace(const QString &path)
{
    const CrsGuess now = guessCrs(middle(readChecked(path)));
    if (now.crs != Crs::Local && crs_ != Crs::Local && (now.crs != crs_ || now.swapped != swapped_))
        throw DxfError(QStringLiteral("Nowy rysunek jest w innym układzie (%1) niż obecny (%2).").arg(crsName(now.crs), crsName(crs_)));
    QVector<SavedPoint> again;
    return setDrawing(build(path, parts_, CrsGuess{crs_, swapped_}, nullptr, taken_ ? &again : nullptr), path, parts_);
}

QString Session::fingerprint() const { return QString::fromLatin1(QCryptographicHash::hash(drawing_.raw, QCryptographicHash::Sha1).toHex()); }

void Session::touch()
{
    modified_ = true;
    emit changed();
}

void Session::load(const QString &path)
{
    QVector<SavedPoint> saved;
    drawing_ = takeSaved(readChecked(path), saved); // on error the current drawing is kept
    saved_ = saved;
    taken_ = !saved.isEmpty();
    path_ = path;
    parts_.clear();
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
    const QPointF mid = middle(drawing_);
    const CrsGuess g = guessCrs(mid);
    crs_ = g.crs;
    swapped_ = g.swapped;
    outCrs_ = crs_ == Crs::Pl1992 ? nearestZone(toWorld(mid), crs_) : crs_;
    // Whole drawing on A4, landscape for wide drawings
    const QSizeF size = visibleBox().size();
    scale_ = fitScale(size, size.width() > size.height() * 1.1 ? QSizeF(261, 174) : QSizeF(174, 261));
    if (taken_) {
        for (const SavedPoint &p : std::as_const(saved_))
            state_.points.push_back(p.point);
        // The file does not say the scale: the one at which the numbers have a usual height
        const double wanted = labelMm_, h = saved_[0].height * 1000;
        int best = 0;
        for (const int s : kScales)
            if (const double mm = h / s; mm >= 0.1 && mm <= 10 && (!best || std::abs(std::log(mm / wanted)) < std::abs(std::log(h / best / wanted))))
                best = s;
        if (best) {
            scale_ = best;
            labelMm_ = h / best;
        }
        settleSaved(0);
    }
    emit loaded();
    ++version_;
    emit changed();
}

void Session::settleSaved(qsizetype first)
{
    QVector<SurveyPoint> &pts = state_.points;
    const QVector<PlacedLabel> own = layoutLabels(*this, scale_, labelMm_, true);
    for (qsizetype i = 0; i < saved_.size(); ++i) {
        const PlacedLabel &l = own[first + i];
        const QPointF was = saved_[i].at + QPointF(l.box.width() / 2, l.box.height() / 2 - l.descent), off = was - l.box.center();
        if (std::hypot(off.x(), off.y()) > saved_[i].height * 0.3) { // moved by hand
            pts[first + i].moved = true;
            pts[first + i].label = was - pts[first + i].v.p();
        }
    }
    const QVector<PlacedLabel> now = layoutLabels(*this, scale_, labelMm_, true);
    for (qsizetype i = 0; i < saved_.size(); ++i)
        pts[first + i].noLeader = now[first + i].leader && !saved_[i].leader;
    ++version_;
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
    return name + QStringLiteral(" (") + info.join(QStringLiteral(", ")) + u')' + (rank > 0 ? QStringLiteral("  ↑") : rank < 0 ? QStringLiteral("  ↓") : QString());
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
        r.push_back({name, color, added, objects, count.value(key), state_.ranks.value(key, 0)});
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
            add(l.name, state_.colors.value(l.name.toUpper(), l.color), false, l.count);
    QCollator order{QLocale(QLocale::Polish)};
    order.setNumericMode(true); // 2 before 10
    order.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(r.begin(), r.end(), [&](const LayerInfo &a, const LayerInfo &b) { return order.compare(a.name, b.name) < 0; });
    return r;
}

void Session::stackLayers(const QStringList &names, int by)
{
    State s = state_;
    int lowest = 0, highest = 0;
    for (const int r : std::as_const(s.ranks))
        lowest = std::min(lowest, r), highest = std::max(highest, r);
    for (const QString &n : names) {
        if (by)
            s.ranks[n.toUpper()] = by < 0 ? lowest - 1 : highest + 1;
        else
            s.ranks.remove(n.toUpper());
    }
    apply(std::move(s));
}

void Session::startAtBack(const QStringList &names)
{
    for (const QString &n : names)
        if (ownsLayer(n))
            state_.ranks[n.toUpper()] = -1;
    emit viewChanged();
}

void Session::colorLayers(const QStringList &names, std::optional<QRgb> color)
{
    State s = state_;
    for (const QString &n : names) {
        if (ownsLayer(n)) {
            if (color)
                s.colors[n.toUpper()] = *color;
            else
                s.colors.remove(n.toUpper());
        }
        for (AddedLayer &l : s.added)
            if (color && l.name.compare(n, Qt::CaseInsensitive) == 0)
                l.color = *color;
        for (Note &t : s.notes)
            if (color && t.layer.compare(n, Qt::CaseInsensitive) == 0)
                t.color = *color;
    }
    apply(std::move(s));
}

void Session::setLineWeights(bool on)
{
    if (on == weights_)
        return;
    weights_ = on;
    ++version_;
    emit viewChanged();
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

QVector<Vertex> Session::stakeVertices(double spacing) const
{
    QVector<WholeLine> lines = selected_;
    if (lines.isEmpty()) {
        const QVector<int> t = targets();
        const QSet<int> wanted(t.cbegin(), t.cend());
        for (const WholeLine &l : wholeLines(drawing_, state_.added))
            if (layerVisible(l.layer) && std::all_of(l.prims.cbegin(), l.prims.cend(), [&](int i) { return wanted.contains(i); }))
                lines << l;
    }
    return ::stakeVertices(drawing_, lines, spacing) + targetVertices();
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
            grow(state_.points[i].seen());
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
        pts.push_back(QJsonArray{p.nr, p.v.x, p.v.y, p.v.z, p.moved, p.label.x(), p.label.y(), p.layer, p.noLeader, p.shift.x(), p.shift.y()});
    for (const AddedLayer &l : state_.added) {
        QJsonArray s;
        for (const Segment &g : l.segs)
            s.push_back(QJsonArray{g.a.x, g.a.y, g.a.z, g.b.x, g.b.y, g.b.z, g.bulge});
        added.push_back(QJsonObject{{"name", l.name}, {"color", double(l.color)}, {"segs", s}});
    }
    QJsonArray notes, edits;
    for (const Note &n : state_.notes)
        notes.push_back(QJsonArray{n.text, n.at.x(), n.at.y(), n.angle, n.mm, n.layer, double(n.color), n.leader, n.tip.x(), n.tip.y()});
    for (auto it = state_.edits.cbegin(); it != state_.edits.cend(); ++it)
    {
        const auto o = originals_.constFind(it.key());
        if (o != originals_.cend())
            edits.push_back(QJsonArray{o->text, o->pts[0].x(), o->pts[0].y(), it->text.isNull() ? QJsonValue() : QJsonValue(it->text), it->by.x(), it->by.y(), it->angle, it->gone, it->scale});
    }
    QJsonArray parts, hidden;
    for (const Part &p : parts_)
        parts.push_back(QJsonObject{{"path", p.path}, {"ownLayers", p.ownLayers}});
    for (const LayerInfo &l : layerList())
        if (!layerVisible(l.name))
            hidden.push_back(l.name.toUpper());
    QJsonArray loose; // points that lie on nothing, to tell them from those a new drawing leaves behind
    if (!touching_)
        touching_ = layersAtPoints(drawing_, state_.added, state_.points);
    for (int i = 0; i < touching_->size(); ++i)
        if ((*touching_)[i].isEmpty())
            loose.push_back(i);
    QJsonObject ranks, colors;
    for (auto it = state_.ranks.cbegin(); it != state_.ranks.cend(); ++it)
        ranks[it.key()] = *it;
    for (auto it = state_.colors.cbegin(); it != state_.colors.cend(); ++it)
        colors[it.key()] = double(*it);
    return {{"taken", taken_}, {"ranks", ranks}, {"colors", colors}, {"weights", weights_}, {"loose", loose}, {"notes", notes}, {"edits", edits}, {"textScale", textScale_}, {"parts", parts}, {"hidden", hidden}, {"content", fingerprint()}, {"path", path_}, {"crs", int(crs_)}, {"out", int(outCrs_)}, {"swap", swapped_}, {"scale", scale_}, {"labelMm", labelMm_}, {"removed", QJsonArray::fromStringList(QStringList(state_.removed.cbegin(), state_.removed.cend()))}, {"points", pts}, {"added", added}};
}

Session::Lost Session::restore(const QJsonObject &o, const QString &drawing)
{
    const QString path = drawing.isEmpty() ? o["path"].toString() : drawing;
    const CrsGuess base{Crs(o["crs"].toInt()), o["swap"].toBool()};
    QVector<Part> parts;
    for (const QJsonValue v : o["parts"].toArray())
        parts.push_back({v["path"].toString(), v["ownLayers"].toBool()});
    // Projects made before the points could be taken out of the drawing get them now
    QVector<SavedPoint> saved;
    bool take = o["taken"].toBool(), late = false;
    Drawing joined = build(path, parts, base, nullptr, take ? &saved : nullptr); // before anything is changed
    const auto sum = [](const Drawing &d) { return QString::fromLatin1(QCryptographicHash::hash(d.raw, QCryptographicHash::Sha1).toHex()); };
    const bool other = o.contains("content") && o["content"].toString() != sum(joined);
    if (!take && !o.contains("taken")) {
        joined = build(path, parts, base, nullptr, &saved);
        take = late = !saved.isEmpty();
    }
    load(path);
    drawing_ = std::move(joined);
    taken_ = take;
    saved_ = late ? saved : QVector<SavedPoint>();
    parts_ = parts;
    Lost lost;
    QVector<Anchor> texts;
    State s;
    for (const QJsonValue v : o["removed"].toArray())
        s.removed.insert(v.toString());
    for (const QJsonValue v : o["points"].toArray()) {
        const QJsonArray a = v.toArray();
        s.points.push_back({a[0].toString(), {a[1].toDouble(), a[2].toDouble(), a[3].toDouble()}, a[4].toBool(), {a[5].toDouble(), a[6].toDouble()}, a[7].toString(), a[8].toBool(), {a[9].toDouble(), a[10].toDouble()}});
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
        s.notes.push_back({a[0].toString(), {a[1].toDouble(), a[2].toDouble()}, a[3].toDouble(), a[4].toDouble(), a[5].toString(), QRgb(a[6].toDouble()), a[7].toBool(), {a[8].toDouble(), a[9].toDouble()}});
    }
    for (const QJsonValue v : o["edits"].toArray()) {
        const QJsonArray a = v.toArray();
        texts.push_back({{a[3].isString() ? a[3].toString(QStringLiteral("")) : QString(), {a[4].toDouble(), a[5].toDouble()}, a[6].toDouble(), a[7].toBool(), a[8].toDouble(1)}, a[0].toString(), {a[1].toDouble(), a[2].toDouble()}});
    }
    s.edits = matchTexts(drawing_, texts, &lost.texts);
    if (late) {
        PointIndex places;
        QSet<QString> numbers;
        for (const SurveyPoint &p : std::as_const(s.points)) {
            places.insert(p.v, 0);
            numbers.insert(p.nr);
        }
        saved_.removeIf([&](const SavedPoint &p) { return places.find(p.point.v) >= 0; });
        for (SavedPoint &p : saved_) {
            for (int k = 2; numbers.contains(p.point.nr); ++k)
                if (const QString nr = p.point.nr + QStringLiteral("_%1").arg(k); !numbers.contains(nr))
                    p.point.nr = nr;
            numbers.insert(p.point.nr);
            s.points.push_back(p.point);
        }
    }
    const QJsonObject ranks = o["ranks"].toObject(), colors = o["colors"].toObject();
    for (auto it = ranks.begin(); it != ranks.end(); ++it)
        s.ranks[it.key()] = it.value().toInt();
    for (auto it = colors.begin(); it != colors.end(); ++it)
        s.colors[it.key()] = QRgb(it.value().toDouble());
    weights_ = o["weights"].toBool(true);
    crs_ = Crs(o["crs"].toInt());
    outCrs_ = Crs(o["out"].toInt());
    swapped_ = o["swap"].toBool();
    scale_ = std::max(1, o["scale"].toInt(scale_));
    labelMm_ = o["labelMm"].toDouble(labelMm_);
    apply(std::move(s));
    undo_.clear();
    for (const QJsonValue v : o["hidden"].toArray()) {
        if (const QString n = v.toString(); ownsLayer(n))
            drawing_.layers[drawing_.findLayer(n)].visible = false;
        else
            hidden_.insert(n);
    }
    for (Layer &l : drawing_.layers) // shown by the user although the file has it switched off
        if (o.contains("hidden") && !o["hidden"].toArray().contains(l.name.toUpper()))
            l.visible = true;
    setTextScale(o["textScale"].toDouble(1));
    if (late && !saved_.isEmpty())
        settleSaved(state_.points.size() - saved_.size());
    if (other) { // another version of the drawing
        const QVector<QVector<int>> at = layersAtPoints(drawing_, state_.added, state_.points);
        const QSet<int> loose = [&] {
            QSet<int> r;
            for (const QJsonValue v : o["loose"].toArray())
                r.insert(v.toInt());
            return r;
        }();
        for (int i = 0; i < at.size(); ++i)
            if (at[i].isEmpty() && !loose.contains(i) && i < o["points"].toArray().size())
                lost.points << i;
    }
    return lost;
}
