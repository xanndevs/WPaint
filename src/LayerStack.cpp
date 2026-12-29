#include "LayerStack.h"

#include "DrawingUtils.h"

#include <QBuffer>
#include <QDataStream>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <QFile>
#include <QPainter>

namespace {
constexpr quint32 kMagic = 0x57504154; // "WPAT"
constexpr qint32 kVersion = 3;         // v3 added the folder fields
} // namespace

LayerStack::LayerStack(QObject* parent) : QObject(parent) {}

int LayerStack::backgroundIndex() const {
    for (int i = m_layers.size() - 1; i >= 0; --i)
        if (m_layers.at(i).isBackground) return i;
    return -1;
}

QColor LayerStack::exportBackdrop() const {
    const int bg = backgroundIndex();
    if (bg < 0) return QColor(Qt::white);
    const Layer& l = m_layers.at(bg);
    if (!l.visible) return QColor(Qt::white);
    return l.backgroundColor;
}

QSize LayerStack::size() const {
    // The canvas size comes from the first pixel-bearing layer; the background
    // layer holds no image.
    for (int i = 0; i < m_layers.size(); ++i) {
        const QImage& img = m_layers.at(i).image;
        if (!m_layers.at(i).isBackground && !img.isNull()) return img.size();
    }
    return QSize();
}

QImage LayerStack::composite() const { return flatten(-1, -1, true, true); }

// onlyVisible is the difference between what the canvas shows and what a merge
// is asked to do: a hidden layer is still a layer with pixels in it, and a merge
// of the layers the user picked has to carry all of them.
QImage LayerStack::flatten(int first, int last, bool withBackground,
                           bool onlyVisible) const {
    const QSize sz = size();
    if (sz.isEmpty()) return QImage();
    if (first < 0) {
        first = 0;
        last = m_layers.size() - 1;
    }
    QImage out(sz, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    {
        QPainter p(&out);
        const int bg = backgroundIndex();
        // A hidden background leaves the canvas fully transparent.
        if (withBackground && bg >= 0 && bg >= first && bg <= last &&
            m_layers.at(bg).visible) {
            p.fillRect(out.rect(), m_layers.at(bg).backgroundColor);
            p.end();
        }
        p.begin(&out);
        // Index 0 is the topmost, so the drawing order is the list backwards.
        for (int i = qMin(last, m_layers.size() - 1); i >= first; --i) {
            const Layer& l = m_layers.at(i);
            if (l.isBackground || l.image.isNull()) continue;
            if (onlyVisible && !isEffectivelyVisible(i)) continue;
            p.drawImage(0, 0, l.image);
        }
    }
    return out;
}

QRect LayerStack::contentBounds() const {
    QRect r;
    for (int i = 0; i < m_layers.size(); ++i) {
        const Layer& l = m_layers.at(i);
        if (!isEffectivelyVisible(i) || l.isBackground) continue;
        const QImage img = l.image;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                if (qAlpha(line[x]) != 0) {
                    r |= QRect(x, y, 1, 1);
                }
            }
        }
    }
    return r;
}

void LayerStack::setSize(const QSize& size) {
    if (size.isEmpty()) return;
    // The background layer carries no pixels, so resizing leaves it untouched
    // and its colour keeps covering whatever the new canvas size is.
    for (Layer& l : m_layers) {
        if (l.isBackground) continue;
        l.image = Draw::resizeCanvasImage(l.image, size);
    }
    emit changed();
}

void LayerStack::replaceAll(const QList<Layer>& layers, int activeIndex) {
    m_layers = layers;
    m_active = layers.isEmpty() ? -1 : qBound(0, activeIndex, m_layers.size() - 1);
    emit changed();
    emit activeChanged(m_active);
}

int LayerStack::addLayer(int index, const Layer& layer) {
    return addLayer(NewEntrySpot{index, NewEntrySpot::kFromIndex}, layer);
}

int LayerStack::addLayer(const NewEntrySpot& spot, const Layer& layer) {
    // A background layer is a document property, not a paintable layer; it is
    // only ever created by addBackgroundLayer().
    if (layer.isBackground) return -1;
    int index = spot.index;
    // New layers go above the background (the background is the bottom entry).
    if (backgroundIndex() >= 0 && (index < 0 || index > backgroundIndex()))
        index = backgroundIndex();
    // With nothing but a background there is no size to conform to -- the
    // background carries no image -- and resizing to an empty size throws the
    // layer's pixels away rather than keeping them.
    if (!m_layers.isEmpty() && !layer.isFolder && !layer.isBackground &&
        !size().isEmpty() && layer.image.size() != size()) {
        Layer copy = layer;
        copy.image = Draw::resizeCanvasImage(copy.image, size());
        return insertEntry(index, copy, spot.owner);
    }
    return insertEntry(index, layer, spot.owner);
}

// The insert that addLayer() and addFolder() share, because putting a layer in
// the middle of a group is only half the job: the group it lands in has just
// gained a child, and in a flat list nothing else knows that. A count that is
// left alone is not a rounding error -- the group goes on claiming entries that
// are no longer under it, so the entry that follows it is read as a child and
// painting inside the group lands on the wrong layer.
int LayerStack::insertEntry(int index, const Layer& layer, int owner) {
    const int at = qBound(0, index, m_layers.size());
    // Worked out *before* the insert, when the runs still mean what they said.
    // A caller with only an index gets the strict reading: the group gains a
    // child only if the index is already inside its run. Just past the last child
    // is a sibling -- which is what "above the layer below the group" means. A
    // caller that means "the bottom of that group" says so in its spot, because
    // the position and the intent are the same number and cannot be told apart
    // after the fact.
    if (owner == NewEntrySpot::kFromIndex)
        owner = owningFolder(at);
    m_layers.insert(at, layer);
    if (owner >= 0) {
        // The owner itself moved down by the insert if the entry went in above.
        const int shifted = owner >= at ? owner + 1 : owner;
        if (shifted < m_layers.size() && isFolder(shifted))
            m_layers[shifted].childCount += 1;
    }
    fixChildCounts();
    clampActive();
    emit changed();
    return at;
}

LayerStack::NewEntrySpot LayerStack::newEntrySpot(NewLayerPlacement placement, int anchor,
                                                 bool stayInGroup) const {
    const int bg = backgroundIndex();
    // Above the background is the bottom of the stack: the last place an entry
    // can go, whatever the rule says.
    const int bottom = bg >= 0 ? bg : m_layers.size();
    const bool anchorOk =
        anchor >= 0 && anchor < m_layers.size() && !m_layers.at(anchor).isBackground;
    // "The group it is in", which is the group that owns the anchor -- and a
    // group anchor means the group *above* it, since a group is not inside
    // itself. An anchor with no group above it has no group to stay in, and the
    // checkbox has nothing to do.
    const int owner = anchorOk ? owningFolder(anchor) : -1;
    const bool inGroup = stayInGroup && owner >= 0;

    switch (placement) {
    case NewLayerPlacement::AboveAll:
        // The top of its group, not the top of the document: a new layer for the
        // group you are working in belongs in it, at the top, or it lands on top
        // of the group and reads as a sibling of it.
        return inGroup ? NewEntrySpot{owner + 1, owner} : NewEntrySpot{0, -1};
    case NewLayerPlacement::AboveSelected:
        // Directly above the selected layer: inserting *at* the anchor is above
        // it, because everything from this index down shifts. The owner is left
        // to the index, so that "above the selected layer" never quietly changes
        // which group a layer belongs to.
        return anchorOk ? NewEntrySpot{anchor, NewEntrySpot::kFromIndex} : NewEntrySpot{0, -1};
    case NewLayerPlacement::BelowSelected:
        return anchorOk ? NewEntrySpot{anchor + 1, NewEntrySpot::kFromIndex} : NewEntrySpot{bottom, -1};
    case NewLayerPlacement::BelowAll:
        // The bottom of its group is the entry just past that group's children,
        // and the group is named as the owner because that is the whole point of
        // the option: the position is outside the run until the count grows to
        // reach it.
        return inGroup ? NewEntrySpot{owner + 1 + childCountOf(owner), owner}
                       : NewEntrySpot{bottom, -1};
    }
    return NewEntrySpot{0, -1};
}

int LayerStack::newEntryIndex(NewLayerPlacement placement, int anchor,
                              bool stayInGroup) const {
    return newEntrySpot(placement, anchor, stayInGroup).index;
}

void LayerStack::addBackgroundLayer(const QColor& color) {
    const int existing = backgroundIndex();
    if (existing >= 0) {
        m_layers[existing].backgroundColor = color;
        m_layers[existing].visible = true;
        emit changed();
        return;
    }
    Layer bg;
    bg.name = tr("Background");
    bg.isBackground = true;
    bg.backgroundColor = color;
    bg.visible = true;
    m_layers.append(bg);
    emit changed();
}

void LayerStack::removeLayer(int index) {
    if (index < 0 || index >= m_layers.size()) return;
    if (m_layers.at(index).isBackground) return; // never remove the backdrop
    // A folder takes its children with it, and a document always keeps at least
    // one real layer: with nothing left there is no layer to draw on and no
    // sensible thing for the panel's add button to add to.
    if (!canRemove(index)) return;
    // removeSpans() rebuilds the list and fixes every surviving folder's count
    // from the whole doomed run; removing the span by hand here used to leave
    // the parent folder still claiming the entry that slid up into its place.
    removeSpans({index});
}

void LayerStack::moveLayer(int from, int to) {
    if (from < 0 || from >= m_layers.size()) return;
    if (m_layers.at(from).isBackground) return; // always stays at the bottom
    to = qBound(0, to, m_layers.size() - 1);
    if (to == from) return;
    // A folder carries its whole run with it, and moving a single entry across
    // a folder boundary still has to adjust the folders it leaves and joins.
    // moveSpan() is the one implementation that knows how to do both.
    const int count = isFolder(from) ? childCountOf(from) + 1 : 1;
    const int toIndex = to < from ? to : to + count;
    moveSpan(from, count, toIndex, false);
}

// A drag carries a run, not an entry: moving a folder means moving everything it
// holds, or the counts stop describing the list.
//
// `to` is an index in the list as the caller sees it, before anything moves, and
// the run comes to rest immediately before that entry -- the convention
// moveLayer() has always used, and the one a drop between two rows already
// speaks. intoFolder means the top of the folder at `to` instead: its first
// child slot, which for a folded group is the only place a drop can mean
// anything, since none of its children are on screen to aim at.
int LayerStack::spanDestination(int from, int count, int to, bool intoFolder) const {
    if (from < 0 || from >= m_layers.size())
        return -1;
    if (m_layers.at(from).isBackground)
        return -1; // the background holds the canvas and stays at the bottom
    if (count < 1)
        return -1;
    const int n = qMin(count, m_layers.size() - from);
    // A run that reaches into the background is not a run of layers.
    for (int i = from; i < from + n; ++i)
        if (m_layers.at(i).isBackground)
            return -1;
    if (from + n > m_layers.size())
        return -1;

    int after = 0; // the answer, as an index into the list with the run lifted
    if (intoFolder) {
        if (to < 0 || to >= m_layers.size() || !isFolder(to))
            return -1;
        // A group cannot go inside itself, nor inside anything it already holds.
        if (to == from || (to > from && to < from + n))
            return -1;
        // The entry below the header is its first child. Lifting a run that came
        // from *above* the header shifts the header up by n in the list that
        // remains, so the child's slot moves *down* by n -- subtracting is the
        // whole of it, and adding put the run past the group's children instead
        // of at the top of them, which for a collapsed group looked like the
        // layer had vanished.
        after = to + 1 - (to > from ? n : 0);
    } else {
        // Landing inside the run being moved is not a move at all.
        if (to < 0 || to >= m_layers.size() + 1)
            return -1;
        if (to > from && to < from + n)
            return -1;
        after = to > from ? to - n : to;
    }

    const int size = m_layers.size() - n;
    after = qBound(0, after, size);
    // Nothing may come to rest below the background.
    const int bg = backgroundIndex();
    if (bg >= 0) {
        const int bgAfter = bg - (from < bg ? n : 0);
        if (after > bgAfter)
            return -1;
    }
    return after;
}

bool LayerStack::canMoveSpan(int from, int count, int to, bool intoFolder) const {
    return spanDestination(from, count, to, intoFolder) >= 0;
}

int LayerStack::moveSpan(int from, int count, int to, bool intoFolder) {
    const int at = spanDestination(from, count, to, intoFolder);
    if (at < 0)
        return -1;
    const int n = qMin(count, m_layers.size() - from);
    // The group the run is leaving, and the one it is joining, have to be told:
    // nothing else in a flat list knows that a run landing below a folder header
    // is now that folder's business. Left alone, the group keeps claiming its
    // old children and the run sits inside the list unowned -- which is not a
    // cosmetic miscount, it is the difference between a layer being inside a
    // group and merely being next to one.
    const int lost = owningFolder(from);
    const QList<Layer> run = m_layers.mid(from, n);
    m_layers.remove(from, n);
    // QList has no run-insert, and inserting one at a time from `at` upwards
    // keeps the run's own order.
    for (int k = 0; k < n; ++k)
        m_layers.insert(at + k, run.at(k));
    // The group the run is leaving, and whether the run comes to rest inside it
    // again -- a reorder of its own children, which changes nothing about it.
    //
    // Both questions are answered by arithmetic rather than by asking the list,
    // because at this point the counts are half-updated and `owningFolder` reads
    // them. Dragging a layer out of a group moved it in the list and left the
    // count alone, so the group went on claiming a child that had left and
    // swallowed whatever slid into the gap: that is the whole of "there is no way
    // to get a layer out of a group" -- it does move, and it is still inside.
    const int lostLifted = lost > from ? lost - n : lost;
    const int lostCount = lost >= 0 ? m_layers.at(lostLifted).childCount : 0;
    const bool staysInside = lost >= 0 && at > lostLifted && at <= lostLifted + lostCount - n;
    if (lost >= 0 && !staysInside) {
        const int lostAfter = lostLifted < at ? lostLifted : lostLifted + n;
        m_layers[lostAfter].childCount = qMax(0, m_layers[lostAfter].childCount - n);
    }

    // The group the run is joining. When the caller said "into this folder" the
    // folder is *known*, and going to look for it is how dropping a layer into an
    // empty group did nothing at all: an empty group claims nothing, so a lookup
    // cannot find it. Either way the counts are consistent now, because the group
    // the run left has already been settled.
    int gained = -1;
    if (intoFolder) {
        const int f = at - 1; // the run was put at the top of the folder at `to`
        if (f >= 0 && m_layers.at(f).isFolder)
            gained = f;
    } else if (!staysInside) {
        gained = owningFolder(at);
    }
    if (gained >= 0)
        m_layers[gained].childCount += n;
    // The entry that was active is still active, wherever it ended up.
    if (m_active >= from && m_active < from + n)
        m_active = at;
    else if (m_active >= from + n)
        m_active -= n;
    else if (m_active >= at)
        ++m_active;
    fixChildCounts();
    clampActive();
    emit changed();
    emit activeChanged(m_active);
    return at;
}

void LayerStack::setLayerVisible(int i, bool visible) {
    if (i < 0 || i >= m_layers.size()) return;
    m_layers[i].visible = visible;
    emit changed();
}

void LayerStack::setBackgroundColor(int i, const QColor& color) {
    if (i < 0 || i >= m_layers.size()) return;
    if (!m_layers.at(i).isBackground) return;
    m_layers[i].backgroundColor = color;
    emit changed();
}

void LayerStack::renameLayer(int i, const QString& name) {
    if (i < 0 || i >= m_layers.size()) return;
    m_layers[i].name = name;
    emit changed();
}

void LayerStack::setActiveIndex(int i) {
    if (i < 0 || i >= m_layers.size() || i == m_active) return;
    m_active = i;
    // activeChanged and not changed: nothing about the layers themselves moved.
    // Emitting both used to make the rail tear itself down and rebuild on every
    // click -- and it rebuilds *from inside* the click, so Qt finished its own
    // selection update afterwards and threw away everything the user had
    // ctrl-clicked. Selecting a second layer looked like doing nothing at all.
    emit activeChanged(m_active);
}


// ---- folders ----------------------------------------------------------
// Everything here reads the flat list. A folder owns a contiguous run after it,
// so "is this inside a folder" is a scan rather than a parent pointer, and the
// list stays a list for the undo stack, the .wpa file and composite().

bool LayerStack::isFolder(int i) const {
    return i >= 0 && i < m_layers.size() && m_layers.at(i).isFolder;
}

int LayerStack::childCountOf(int i) const {
    return isFolder(i) ? qMax(0, m_layers.at(i).childCount) : 0;
}

QList<int> LayerStack::childrenOf(int i) const {
    QList<int> out;
    const int n = childCountOf(i);
    for (int k = 1; k <= n; ++k)
        if (i + k < m_layers.size())
            out << i + k;
    return out;
}

// Everything a folder carries: itself and its whole run, nested groups
// included. This is what an operation that takes a layer away has to take with
// it -- a folder whose grandchildren were left behind would be a group that
// claims to hold layers that are no longer inside it.
QList<int> LayerStack::spanOf(int i) const {
    QList<int> out;
    if (i < 0 || i >= m_layers.size() || !isFolder(i))
        return out << i;
    const int last = qMin(m_layers.size() - 1, i + childCountOf(i));
    for (int k = i; k <= last; ++k)
        out << k;
    return out;
}

int LayerStack::depthOf(int i) const {
    int depth = 0;
    for (int folder = owningFolder(i); folder >= 0; folder = owningFolder(folder))
        ++depth;
    return depth;
}

// The nearest folder that encloses `i`: a folder at f owns f+1 .. f+childCount.
// Scanning upwards and taking the first folder whose run reaches i gives the
// *nearest* ancestor, and asking again with that index gives the next one up --
// which is how nesting is derived without a parent pointer. Counting the runs
// while walking down does not work: the folders above i are, by definition, at
// indices already passed, so a child of one of them is a sibling, not a child.
int LayerStack::owningFolder(int i) const {
    for (int f = i - 1; f >= 0; --f) {
        if (m_layers.at(f).isFolder && f + m_layers.at(f).childCount >= i)
            return f;
    }
    return -1;
}

bool LayerStack::isChildOfFolder(int i) const { return owningFolder(i) >= 0; }

bool LayerStack::isInsideFoldedFolder(int i) const {
    int folder = owningFolder(i);
    while (folder >= 0) {
        if (m_layers.at(folder).folded)
            return true;
        folder = owningFolder(folder);
    }
    return false;
}

bool LayerStack::isInsideHiddenFolder(int i) const {
    int folder = owningFolder(i);
    while (folder >= 0) {
        if (!m_layers.at(folder).visible)
            return true;
        folder = owningFolder(folder);
    }
    return false;
}

bool LayerStack::isEffectivelyVisible(int i) const {
    if (i < 0 || i >= m_layers.size())
        return false;
    return m_layers.at(i).visible && !isInsideHiddenFolder(i);
}

void LayerStack::setFolded(int i, bool folded) {
    if (!isFolder(i) || m_layers.at(i).folded == folded)
        return;
    m_layers[i].folded = folded;
    emit changed();
}

bool LayerStack::isDrawable(int i) const {
    if (i < 0 || i >= m_layers.size())
        return false;
    const Layer& l = m_layers.at(i);
    return l.isDrawable() && !isInsideFoldedFolder(i);
}

int LayerStack::drawableIndex() const {
    const int i = m_active;
    if (isDrawable(i))
        return i;
    // A folder is a perfectly good selection -- it is just not a thing you can
    // paint on -- so fall back to the nearest drawable layer above it, which is
    // the one the user was drawing on a moment ago.
    for (int k = i; k >= 0; --k)
        if (isDrawable(k))
            return k;
    for (int k = qMax(0, i + 1); k < m_layers.size(); ++k)
        if (isDrawable(k))
            return k;
    return -1;
}

QList<QList<int>> LayerStack::resolveSelection(const QList<int>& selection) const {
    QList<int> wanted;
    for (int i : selection) {
        if (i < 0 || i >= m_layers.size() || m_layers.at(i).isBackground)
            continue;
        wanted += spanOf(i);
    }
    // No dedupe against the parent is needed: spanOf() already returns a
    // folder's *whole* run, so a child whose folder was picked is in the set
    // once, by the same route. Sorting and uniquing is the whole of it.
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());

    QList<QList<int>> runs;
    for (int i : wanted) {
        if (!runs.isEmpty() && runs.last().last() + 1 == i)
            runs.last() << i;
        else
            runs.append(QList<int>{i});
    }
    return runs;
}

int LayerStack::layerCount() const {
    int n = 0;
    for (const Layer& l : m_layers)
        if (!l.isBackground)
            ++n;
    return n;
}

// What a document keeps alive. A group counts only while it still holds
// something, because an empty group is a container rather than content -- and
// counting it would let the last real layer be deleted, leaving a document with
// nothing to draw on and a group that cannot itself be deleted.
static bool holdsContent(const Layer& l) {
    return l.isDrawable() || (l.isFolder && l.childCount > 0);
}

bool LayerStack::canRemove(int i) const {
    if (i < 0 || i >= m_layers.size() || m_layers.at(i).isBackground)
        return false;
    // A folder takes its children with it.
    const QList<int> span = spanOf(i);
    int survivors = 0;
    for (int k = 0; k < m_layers.size(); ++k) {
        if (span.contains(k) || m_layers.at(k).isBackground)
            continue;
        if (holdsContent(m_layers.at(k)))
            ++survivors;
    }
    // An empty group holds nothing, so removing one cannot leave the document
    // without a layer -- it must always be removable, or a group created by the
    // button is a thing the user cannot get rid of again.
    if (survivors == 0 && span.size() == 1 && isFolder(span.first()))
        return true;
    return survivors > 0;
}

bool LayerStack::canRemoveAny(const QList<int>& selection) const {
    const QList<QList<int>> runs = resolveSelection(selection);
    if (runs.isEmpty())
        return false;
    QList<int> doomed;
    for (const QList<int>& run : runs)
        doomed += run;
    int survivors = 0;
    for (int k = 0; k < m_layers.size(); ++k) {
        if (doomed.contains(k) || m_layers.at(k).isBackground)
            continue;
        if (holdsContent(m_layers.at(k)))
            ++survivors;
    }
    // The same exception as canRemove(): an empty group in the selection is
    // content-free, so it does not count as what is being kept.
    if (survivors == 0)
        for (int k : doomed)
            if (isFolder(k) && spanOf(k).size() == 1)
                return true;
    return survivors > 0;
}

// ---- merging ------------------------------------------------------------
//
// A merge is always downward and always whole: the result sits where the top of
// the run was and carries the name of the bottom of it, because that is the
// entry the user was looking at when they asked. What happens to a group is not
// a special case -- flattening a run draws its children in order, so a folder
// merges by way of its own contents.

int LayerStack::mergeTargetOf(int i) const {
    if (i < 0 || i >= m_layers.size() || m_layers.at(i).isBackground)
        return -1;
    // A folder's own children are part of it, not below it: they run to
    // i + childCount inclusive, so the first entry after the run is one past
    // that.
    int below = isFolder(i) ? i + childCountOf(i) + 1 : i + 1;
    if (below >= m_layers.size() || m_layers.at(below).isBackground)
        return -1; // the background is the canvas, not somewhere to merge into
    return below;
}

bool LayerStack::canMergeDown(int i) const {
    if (i < 0 || i >= m_layers.size() || m_layers.at(i).isBackground)
        return false;
    if (mergeTargetOf(i) >= 0)
        return true;
    // Nothing below, but a group of several can still become the one layer it
    // is standing in for.
    return isFolder(i) && spanOf(i).size() > 1;
}

bool LayerStack::canMergeSelection(const QList<int>& selection) const {
    const QList<QList<int>> runs = resolveSelection(selection);
    // A hole in the selection is refused rather than closed: merging across it
    // would move pixels past layers the user never picked.
    return runs.size() == 1 && runs.first().size() > 1;
}

int LayerStack::mergeDown(int i) {
    const int target = mergeTargetOf(i);
    if (target < 0) {
        if (!canMergeDown(i))
            return -1;
        return mergeRun(spanOf(i)); // flatten the group where it stands
    }
    QList<int> run = spanOf(i);
    run << target;
    return mergeRun(run);
}

int LayerStack::mergeSelected(const QList<int>& selection) {
    if (!canMergeSelection(selection))
        return -1;
    return mergeRun(resolveSelection(selection).first());
}

int LayerStack::mergeRun(const QList<int>& run) {
    if (run.size() < 2)
        return -1;
    const int first = run.first();
    const int last = run.last();
    if (first < 0 || last >= m_layers.size())
        return -1;
    if (m_layers.at(first).isBackground || m_layers.at(last).isBackground)
        return -1;

    Layer merged;
    merged.name = m_layers.at(last).name;
    // Hidden means "do not show this", not "this does not exist" -- so a hidden
    // layer's pixels are part of the merge, and a merge of anything effectively
    // visible comes out visible. A hidden folder inside the run still suppresses
    // its children, even though their own visible flags were never touched.
    merged.visible = false;
    for (int k = first; k <= last && !merged.visible; ++k) {
        if (!m_layers.at(k).visible)
            continue;
        bool hiddenByRunFolder = false;
        for (int f = owningFolder(k); f >= first; f = owningFolder(f)) {
            if (!m_layers.at(f).visible) {
                hiddenByRunFolder = true;
                break;
            }
        }
        if (!hiddenByRunFolder)
            merged.visible = true;
    }
    merged.image = flatten(first, last, false, false);

    m_layers[first] = merged;
    for (int k = last; k > first; --k)
        m_layers.removeAt(k);
    // Whatever folder the run started inside just lost a child.
    fixChildCounts();

    if (m_active >= first && m_active <= last)
        m_active = first;
    else if (m_active > last)
        m_active -= last - first;
    clampActive();
    emit changed();
    emit activeChanged(m_active);
    return first;
}

// Keeps every folder's childCount agreeing with the entries that actually
// follow it, and truncates a count that runs off the end of the list. Called
// after anything that can take entries out from under a folder.
//
// A folder with no children left stays a folder. It used to be demoted to a
// plain layer here, which quietly threw away a group the user had emptied on
// purpose -- and it made the button that creates one unusable, since the count
// is zero the moment it is born.
void LayerStack::fixChildCounts() {
    for (int i = 0; i < m_layers.size(); ++i) {
        if (!m_layers.at(i).isFolder)
            continue;
        const int available = m_layers.size() - i - 1;
        if (m_layers.at(i).childCount > available)
            m_layers[i].childCount = qMax(0, available);
    }
}

int LayerStack::groupInto(const QList<int>& selection, bool folded) {
    const QList<QList<int>> runs = resolveSelection(selection);
    // Grouping is contiguous by construction: a folder owns a run. A selection
    // with a hole in it is refused rather than quietly widened, because
    // quietly widening would swallow layers the user did not pick.
    if (runs.size() != 1)
        return -1;
    const QList<int> run = runs.first();
    if (run.isEmpty())
        return -1;

    // The new folder goes where the top of the run was, so nothing above the
    // selection moves.
    const int at = run.first();
    // Grouping inside a group changes the parent's span: the new folder header
    // lands inside that span and the run's entries stay inside it, so the
    // parent gains exactly one entry, not one minus the run's direct children.
    int parent = -1;
    for (int index : run) {
        const int owner = owningFolder(index);
        if (owner >= 0 && !run.contains(owner)) {
            parent = owner;
            break;
        }
    }
    Layer folder;
    folder.name = nextName(tr("Group"));
    folder.isFolder = true;
    folder.childCount = run.size();
    folder.folded = folded;
    folder.visible = true;
    m_layers.insert(at, folder);
    if (parent >= 0)
        m_layers[parent].childCount += 1;
    m_active = at;
    fixChildCounts();
    emit changed();
    emit activeChanged(m_active);
    return at;
}

int LayerStack::addFolder(bool folded, NewLayerPlacement placement, int anchor,
                           bool stayInGroup) {
    // Placed by the same rule as a new layer, so a group and a layer added one
    // after the other do not end up in two different parts of the document. The
    // default is the top of the stack: a group holds what is put in it, and what
    // goes in it goes on top.
    Layer folder;
    folder.name = nextName(tr("Group"));
    folder.isFolder = true;
    folder.childCount = 0;
    folder.folded = folded;
    folder.visible = true;
    const NewEntrySpot spot = newEntrySpot(placement, anchor, stayInGroup);
    insertEntry(spot.index, folder, spot.owner);
    m_active = spot.index;
    emit activeChanged(m_active);
    return spot.index;
}

bool LayerStack::ungroup(int folderIndex) {
    if (!isFolder(folderIndex))
        return false;
    // Ungrouping removes the folder header and promotes its children, rather
    // than deleting the children with it. A surviving parent loses the header
    // from its span; the promoted entries are still inside that parent.
    const int parent = owningFolder(folderIndex);
    const int parentCount = parent >= 0 ? m_layers.at(parent).childCount : 0;
    m_layers.removeAt(folderIndex);
    if (parent >= 0 && parent < folderIndex)
        m_layers[parent].childCount = qMax(0, parentCount - 1);
    fixChildCounts();
    m_active = qMin(m_active, m_layers.size() - 1);
    clampActive();
    emit changed();
    emit activeChanged(m_active);
    return true;
}

// Removes a selection, folders and all, as one structural step.
//
// Looping removeLayer() is not enough: a nested group's parent has to be told it
// just lost a child, and by the time the loop reaches the child the parent that
// knew is already gone. So the counts are worked out first, from the whole
// doomed set, and applied afterwards.
bool LayerStack::removeSpans(const QList<int>& selection) {
    const QList<QList<int>> runs = resolveSelection(selection);
    if (runs.isEmpty() || !canRemoveAny(selection))
        return false;

    QList<int> doomed;
    for (const QList<int>& run : runs)
        doomed += run;
    std::sort(doomed.begin(), doomed.end());
    QSet<int> doomedSet;
    for (int index : doomed)
        doomedSet.insert(index);

    // Rebuild the list and carry every surviving folder's count across by its
    // old index. Counting doomed entries inside each old span once handles
    // nested runs exactly; applying old indices after removals would point at
    // whichever entry shifted into that slot. Saving the folders first would
    // be the same arithmetic but much easier to get wrong -- one lost entry
    // per surviving folder is already known here.
    QList<Layer> kept;
    kept.reserve(m_layers.size() - doomedSet.size());
    QHash<int, int> newIndex;
    for (int i = 0; i < m_layers.size(); ++i) {
        if (doomedSet.contains(i))
            continue;
        newIndex.insert(i, kept.size());
        kept.append(m_layers.at(i));
    }
    for (int old = 0; old < m_layers.size(); ++old) {
        if (doomedSet.contains(old) || !m_layers.at(old).isFolder)
            continue;
        int lost = 0;
        const int last = qMin(m_layers.size() - 1,
                              old + m_layers.at(old).childCount);
        for (int k = old + 1; k <= last; ++k)
            if (doomedSet.contains(k))
                ++lost;
        const int ni = newIndex.value(old, -1);
        if (ni >= 0)
            kept[ni].childCount = qMax(0, m_layers.at(old).childCount - lost);
    }
    m_layers = kept;
    fixChildCounts();
    clampActive();
    emit changed();
    return true;
}

void LayerStack::clampActive() {
    if (m_layers.isEmpty()) {
        m_active = -1;
        return;
    }
    m_active = qBound(0, m_active, m_layers.size() - 1);
}

QString LayerStack::nextName(const QString& base) const {
    const QString full = base.isEmpty() ? tr("Layer") : base;
    QString candidate = full;
    int serial = 2;
    for (;;) {
        bool clash = false;
        for (const Layer& l : m_layers)
            if (l.name == candidate) { clash = true; break; }
        if (!clash) return candidate;
        candidate = QStringLiteral("%1 %2").arg(full).arg(serial++);
    }
}

void LayerStack::clear() {
    m_layers.clear();
    m_active = 0;
    emit changed();
}

LayerStack::SaveResult LayerStack::saveProject(const QString& path) const {
    SaveResult res{false, {}};
    if (m_layers.isEmpty() || size().isEmpty()) {
        res.error = tr("Nothing to save.");
        return res;
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        res.error = f.errorString();
        return res;
    }
    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_6_0);
    out << kMagic << kVersion << static_cast<qint32>(size().width())
        << static_cast<qint32>(size().height())
        << static_cast<qint32>(m_layers.size());
    for (const Layer& l : m_layers) {
        QByteArray png;
        if (!l.isBackground) {
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            l.image.save(&b, "PNG");
            b.close();
        }
        // A folder has no pixels, so it writes an empty payload rather than
        // being special-cased: the reader already skips the image for the
        // background, and one branch for "holds no pixels" is easier to keep
        // right than two.
        out << l.name << l.visible << l.isBackground << l.backgroundColor << png
            << l.isFolder << l.childCount << l.folded;
    }
    res.ok = true;
    return res;
}

LayerStack::SaveResult LayerStack::loadProject(const QString& path) {
    SaveResult res{false, {}};
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        res.error = f.errorString();
        return res;
    }
    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    qint32 version = 0, w = 0, h = 0, n = 0;
    in >> magic >> version >> w >> h >> n;
    if (in.status() != QDataStream::Ok || magic != kMagic ||
        (version < 1 || version > kVersion) ||
        n < 1 || w <= 0 || h <= 0 || w > 100000 || h > 100000) {
        res.error = tr("Not a valid WPaint project file.");
        return res;
    }
    QList<Layer> layers;
    for (qint32 i = 0; i < n; ++i) {
        QString name;
        bool visible = true;
        QByteArray png;
        if (version >= 2) {
            bool isBackground = false;
            QColor backgroundColor = QColor(Qt::white);
            bool isFolder = false, folded = false;
            qint32 childCount = 0;
            in >> name >> visible >> isBackground >> backgroundColor >> png;
            if (version >= 3) {
                in >> isFolder >> childCount >> folded;
            }
            if (in.status() != QDataStream::Ok) {
                res.error = tr("Project file is corrupted.");
                return res;
            }
            Layer l;
            l.name = name;
            l.visible = visible;
            l.isBackground = isBackground;
            l.backgroundColor = backgroundColor;
            l.isFolder = isFolder;
            l.childCount = isFolder ? int(childCount) : 0;
            l.folded = isFolder && folded;
            if (isBackground && isFolder) {
                res.error = tr("Project file is corrupted (bad layer metadata).");
                return res;
            }
            if (!isBackground && !isFolder) {
                QImage img;
                if (!img.loadFromData(png, "PNG")) {
                    res.error = tr("Project file is corrupted (bad layer image).");
                    return res;
                }
                l.image = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }
            layers.append(l);
        } else {
            // v1 predates the background layer: every layer is a paint layer.
            in >> name >> visible >> png;
            if (in.status() != QDataStream::Ok) {
                res.error = tr("Project file is corrupted.");
                return res;
            }
            QImage img;
            if (!img.loadFromData(png, "PNG")) {
                res.error = tr("Project file is corrupted (bad layer image).");
                return res;
            }
            layers.append(Layer(name,
                                img.convertToFormat(QImage::Format_ARGB32_Premultiplied),
                                visible));
        }
    }
    // Validate the flat-list invariants before installing a file's folder
    // metadata. A malformed or hand-edited count must not be allowed to make a
    // folder own entries past the end of the stack (or be negative).
    int backgrounds = 0;
    for (int i = 0; i < layers.size(); ++i) {
        const Layer& l = layers.at(i);
        if (l.isBackground) {
            ++backgrounds;
            if (i != layers.size() - 1) {
                res.error = tr("Project file is corrupted (background is not at the bottom).");
                return res;
            }
        }
        if (l.isFolder) {
            if (l.childCount < 0 || i + l.childCount >= layers.size()) {
                res.error = tr("Project file is corrupted (invalid folder layout).");
                return res;
            }
        }
    }
    if (backgrounds > 1) {
        res.error = tr("Project file is corrupted (multiple backgrounds).");
        return res;
    }
    m_layers = layers;
    // Give v1 documents (and any old file with no backdrop) a backdrop so they
    // open in the same shape as new ones.
    if (backgroundIndex() < 0) addBackgroundLayer(QColor(Qt::white));
    m_active = 0;
    for (int i = 0; i < m_layers.size(); ++i)
        if (m_layers.at(i).visible) { m_active = i; break; }
    emit changed();
    emit activeChanged(m_active);
    res.ok = true;
    return res;
}