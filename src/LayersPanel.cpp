#include "LayersPanel.h"
#include "DrawingUtils.h"
#include "Layer.h"
#include "LayerStack.h"
#include "Settings.h"
#include "Theme.h"

#include <QApplication>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMimeData>
#include <QLabel>
#include <QLineEdit>
#include <QItemSelectionModel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStyle>
#include <algorithm>
#include <functional>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

QImage thumbFor(const QImage& img, const QSize& out, bool dimmed) {
    QImage canvas(out, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    if (img.isNull()) return canvas;
    const QSize scaled = img.size().scaled(out - QSize(2, 2), Qt::KeepAspectRatio);
    if (scaled.width() < 1 || scaled.height() < 1) return canvas;
    QPainter p(&canvas);
    const auto& tk = Theme::tokens();
    Draw::checkerboard(p, QRect(QPoint(0, 0), out), tk.gap, tk.checkerLight, tk.checkerDark);
    const QImage thumb =
        img.scaled(scaled, Qt::KeepAspectRatio,
                   Settings::thumbnailQuality() == 1 ? Qt::SmoothTransformation
                                                     : Qt::FastTransformation);
    const QPoint pos((out.width() - thumb.width()) / 2,
                     (out.height() - thumb.height()) / 2);
    p.drawImage(pos, thumb);
    if (dimmed) {
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.fillRect(QRect(QPoint(0, 0), out), tk.thumbnailDisabled);
    }
    p.end();
    return canvas;
}

QIcon backgroundSwatch(const QColor& color) {
    const auto& t = Theme::tokens();
    QPixmap pm(t.layerThumbW, t.layerThumbH);
    pm.fill(color);
    QPainter p(&pm);
    p.setPen(QPen(t.canvasBorder, 1));
    p.drawRect(pm.rect().adjusted(0, 0, -1, -1));
    p.end();
    return QIcon(pm);
}

// The chevron that folds a folder. Pointing right when closed, down when open,
// which is the same pair the toolbar's drop-down uses.
QIcon foldChevron(bool folded, const QColor& tint) {
    return Theme::icon(folded ? QStringLiteral("chevron-right")
                              : QStringLiteral("chevron-down"),
                       14, tint);
}

// Extra data role: is this row a folder? The list needs it to know that a drop
// on the row means "into it" rather than "before it", and that is a question
// about the row, not about the stack.
constexpr int kFolderRole = Qt::UserRole + 1;

const char kDragFormat[] = "application/x-wpaint-layers";

// Is this the rail's own drag, and not something a file manager or another
// application is offering? The window refuses it too, but it has to be able to
// tell the difference as well.
static bool isOurLayerDrag(const QMimeData* mime) {
    return mime && mime->hasFormat(QLatin1String(kDragFormat));
}

// The rail's list, with a drag of its own.
//
// QListWidget's InternalMove is no use here on three counts: it moves a row,
// while a drag has to move a whole group with everything in it; it cannot drop
// *into* a row, which is the only thing a collapsed group can be dropped into;
// and it reports the move as rowsMoved(), which the shell then had to translate
// back into stack indices that no longer meant what they did. So the drag is
// started here, with the layers' own indices in the mime data, and the drop is
// reported as a row and what was meant by it -- the list knows rows, the panel
// knows the stack, and each is asked only what it can answer.
class LayerList : public QListWidget {
public:
    explicit LayerList(QWidget* parent = nullptr) : QListWidget(parent) {}

    // (row, onto a folder row). -1 for the row means "past the last one".
    using DropFn = std::function<void(int, bool)>;
    void setDropHandler(DropFn fn) { m_onDrop = std::move(fn); }

    // Where a drop at this point would put the run. `row` is the row it goes
    // *above*, or the group it goes *inside*; `row == count()` is the bottom of
    // the stack. `valid` is false for a point that is not in the rail at all.
    struct DropSpot {
        int row = -1;
        bool intoFolder = false;
        bool valid = false;
    };

    // The two questions a drag over the rail asks, asked of the rail rather than
    // of one widget. Both are answered here and from the panel, because which
    // widget Qt hands a drag to is not ours to choose -- see dropFilter.
    DropSpot dropSpotAt(const QPoint& at) const {
        DropSpot spot;
        auto* self = const_cast<LayerList*>(this);
        const int row = rowAt(at);
        if (row < 0) {
            // The empty space below the last row is the *bottom of the stack*,
            // not a refusal: the background is the only thing down there and it
            // cannot be a target, but the rail is mostly empty and that space
            // has to mean "put it at the end". Compared against the viewport's
            // own height -- the test used the view's, which is taller by the
            // frame, so a drop in the last few pixels of the rail was refused
            // for being 4px too high.
            if (count() == 0 || at.y() < 0 || at.y() > viewport()->height())
                return spot;
            spot.row = count();
            spot.valid = true;
            return spot;
        }
        if (isFolderRow(row)) {
            // A group row is a door rather than a boundary, and the whole row is
            // that door. Splitting it in half would leave the only way into a
            // group as the sliver below its middle, and "put this inside that
            // group" is the one thing a rail can do that nothing else can.
            spot.row = row;
            spot.intoFolder = true;
            spot.valid = true;
            return spot;
        }
        // Which half of the row the pointer is in decides which side of it the
        // run lands on. Without this, hovering anywhere over a row put the run
        // *below* it -- so the only way to get a layer above the topmost one was
        // to aim at the empty space above the first row, and the indicator drew
        // its line on the top edge while the drop went underneath the row.
        const QRect r = self->visualItemRect(self->item(row));
        spot.row = at.y() < r.center().y() ? row : row + 1;
        spot.valid = true;
        return spot;
    }

    bool acceptsDropAt(const QPoint& at) const { return dropSpotAt(at).valid; }

    void setDropHintAt(const QPoint& at) { highlight(dropSpotAt(at)); }
    void clearDropHint() { highlight(DropSpot{}); }

protected:
    // Still here for the case where the drag manager hands the drag to the view
    // rather than to the viewport; both ask the same question, so there is one
    // rule and one answer whichever widget is asked.
    void dragMoveEvent(QDragMoveEvent* ev) override {
        const QPoint at = ev->position().toPoint();
        if (acceptsDropAt(at)) {
            ev->acceptProposedAction();
            setDropHintAt(at);
        } else {
            ev->ignore();
            clearDropHint();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent* ev) override {
        clearDropHint();
        QListWidget::dragLeaveEvent(ev);
    }

    void dropEvent(QDropEvent* ev) override {
        const bool landed = dropAt(ev->position().toPoint());
        if (landed)
            ev->acceptProposedAction();
        else
            ev->ignore();
    }

public:
    // What a drop at this point in the list means, and the doing of it. Public so
    // the rule can be exercised without a live drag: Qt delivers real drops
    // through the drag manager, which will not route a synthetic one.
    bool dropAt(const QPoint& at) {
        const DropSpot spot = dropSpotAt(at);
        highlight(DropSpot{});
        if (!spot.valid || !m_onDrop)
            return false;
        m_onDrop(spot.row, spot.intoFolder);
        return true;
    }

    int rowAt(const QPoint& at) const {
        const QModelIndex index = indexAt(at);
        return index.isValid() ? index.row() : -1;
    }

    bool isFolderRow(int row) const {
        QListWidgetItem* item = const_cast<LayerList*>(this)->item(row);
        return item && item->data(kFolderRole).toBool();
    }

private:

    // The drop is shown on the row widget rather than by the view's own
    // indicator, which draws one line between rows and so cannot say which side
    // of a row it is on, nor "into this".
    void highlight(const DropSpot& spot) {
        if (spot.row == m_markRow && spot.intoFolder == m_markInto)
            return;
        m_markRow = spot.row;
        m_markInto = spot.intoFolder;
        // "After the last row" has no row of its own, so it is drawn on the
        // bottom edge of the last one -- which is the bottom of the stack.
        int marked = -1;
        bool after = false;
        if (spot.valid) {
            if (spot.intoFolder) {
                marked = spot.row; // the group itself, filled and ringed
            } else {
                marked = spot.row < count() ? spot.row : count() - 1;
                after = spot.row >= count();
            }
        }
        for (int r = 0; r < count(); ++r) {
            QWidget* w = itemWidget(item(r));
            if (!w)
                continue;
            const bool mark = r == marked;
            w->setProperty("wpDropInto", mark && spot.intoFolder);
            w->setProperty("wpDropBefore", mark && !after && !spot.intoFolder);
            w->setProperty("wpDropAfter", mark && after);
            w->style()->unpolish(w);
            w->style()->polish(w);
            w->update();
        }
    }

    DropFn m_onDrop;
    int m_markRow = -1;
    bool m_markInto = false;
};

} // namespace

LayersPanel::LayersPanel(LayerStack* stack, QWidget* parent)
    : QWidget(parent), m_stack(stack) {
    setObjectName("LayersPanel");
    setMinimumWidth(Theme::tokens().panelW);
    setMaximumWidth(Theme::tokens().panelMaxW);

    m_count = new QLabel("Layer 1", this);
    m_count->setObjectName("LayersCount");
    m_list = new LayerList(this);
    m_list->setObjectName("LayersList");
    // Extended rather than single: ctrl-click is how you pick several layers to
    // move, copy or group, and every one of those needs more than one.
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Drops only: the panel starts the drag itself (see its eventFilter), so
    // the view must not start one of its own as well. DragDrop, not
    // InternalMove -- InternalMove is a row move, and a drag here has to carry
    // a whole group and be able to land inside a collapsed one.
    m_list->setDragDropMode(QAbstractItemView::DropOnly);
    m_list->setDragEnabled(false);
    m_list->setAcceptDrops(true);
    m_list->setDropIndicatorShown(false);
    m_list->viewport()->setAcceptDrops(true);
    // Drops are routed by Qt's drag manager through the top-level widget, so the
    // window has to be willing to take them or the list never hears about it.
    if (window())
        window()->setAcceptDrops(true);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setDragDropOverwriteMode(false);
    // Not uniform: a group row is a third the height of a layer row, and
    // uniformItemSizes caches one size for the whole list from the first item --
    // so with a group at the top, every row in the rail would be that height.
    m_list->setUniformItemSizes(false);
    m_list->setFocusPolicy(Qt::StrongFocus);

    const auto* t = &Theme::tokens();

    m_folder = new QToolButton(this);
    m_folder->setObjectName("LayerStripBtn");
    m_folder->setAutoRaise(true);
    m_folder->setToolTip(tr("Group the selected layers into a folder"));
    Theme::setIcon(m_folder, "layer-folder", t->toolbarBtnSmall);

    m_add = new QToolButton(this);
    m_add->setObjectName("LayerStripBtn");
    m_add->setAutoRaise(true);
    m_add->setToolTip(tr("Add new layer"));
    Theme::setIcon(m_add, "layer-add", t->toolbarBtnSmall);

    m_remove = new QToolButton(this);
    m_remove->setObjectName("LayerStripBtn");
    m_remove->setAutoRaise(true);
    m_remove->setToolTip(tr("Delete selected layer"));
    Theme::setIcon(m_remove, "layer-delete", t->toolbarBtnSmall);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(6, 4, 4, 4);
    header->setSpacing(4);
    header->addWidget(m_count);
    header->addStretch(1);
    header->addWidget(m_folder);
    header->addWidget(m_add);
    header->addWidget(m_remove);

    m_header = new QWidget(this);
    m_header->setObjectName("LayersHeader");
    m_header->setLayout(header);

    // The background lives in its own pinned strip under the list: it is a
    // document property rather than a layer, so it should not look like one.
    m_backgroundBar = new QWidget(this);
    m_backgroundBar->setObjectName("LayerBackgroundBar");
    auto* bgLayout = new QHBoxLayout(m_backgroundBar);
    bgLayout->setContentsMargins(6, 4, 6, 6);
    bgLayout->setSpacing(6);
    auto* bgSwatch = new QToolButton(m_backgroundBar);
    bgSwatch->setObjectName("LayerBackgroundSwatch");
    bgSwatch->setFixedSize(Theme::tokens().layerThumbW, Theme::tokens().backgroundSwatchH);
    bgSwatch->setToolTip(tr("Change background color"));
    bgSwatch->setIcon(backgroundSwatch(QColor(Qt::white)));
    bgSwatch->setIconSize(QSize(Theme::tokens().layerThumbW,
                                Theme::tokens().backgroundSwatchH));
    connect(bgSwatch, &QToolButton::clicked, this, [this] {
        emit backgroundEditRequested(m_stack->backgroundIndex());
    });
    auto* bgLabel = new QLabel(tr("Background"), m_backgroundBar);
    bgLabel->setObjectName("LayerName");
    // The background is a layer the user can hide -- a transparent canvas is a
    // perfectly ordinary thing to want -- so it needs the same eye as the rest.
    // It was the one row without one, which is the sort of asymmetry that reads
    // as "this is not really a layer" when it is exactly that.
    auto* bgEye = new QToolButton(m_backgroundBar);
    bgEye->setObjectName("LayerEyeBtn");
    bgEye->setAutoRaise(true);
    bgEye->setCheckable(true);
    bgEye->setToolTip(tr("Show or hide the background"));
    bgEye->setIconSize(QSize(18, 18));
    const int bgIndex = m_stack->backgroundIndex();
    if (bgIndex >= 0) {
        bgEye->setChecked(m_stack->layerAt(bgIndex).visible);
        bgEye->setIcon(Theme::icon(m_stack->layerAt(bgIndex).visible
                                       ? QStringLiteral("eye")
                                       : QStringLiteral("eye-off"),
                                   18, Theme::tokens().icon));
    }
    connect(bgEye, &QToolButton::clicked, this, [this, bgEye](bool on) {
        const int index = m_stack->backgroundIndex();
        if (index < 0)
            return;
        bgEye->setIcon(Theme::icon(on ? QStringLiteral("eye")
                                      : QStringLiteral("eye-off"),
                                  18, Theme::tokens().icon));
        emit visibilityRequested(index, on);
    });
    bgLayout->addWidget(bgEye);
    bgLayout->addWidget(bgSwatch);
    bgLayout->addWidget(bgLabel, 1);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_header);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_backgroundBar);

    connect(m_add, &QToolButton::clicked, this, &LayersPanel::addRequested);
    connect(m_remove, &QToolButton::clicked, this,
            [this] { emit removeSelectionRequested(selectedIndices()); });
    connect(m_folder, &QToolButton::clicked, this,
            [this] { emit folderRequested(selectedIndices()); });
    connect(m_list, &QListWidget::currentRowChanged, this,
            &LayersPanel::onCurrentRowChanged);
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this] {
        const QList<int> sel = selectedIndices();
        m_lastSelected = sel.isEmpty() ? -1 : sel.last();
        // The active row keeps the accent; every selected row gets the softer
        // selection fill, so the two never read as the same thing.
        for (int i = 0; i < m_list->count(); ++i) {
            QWidget* row = m_list->itemWidget(m_list->item(i));
            QListWidgetItem* item = m_list->item(i);
            if (!row || !item) continue;
            if (row->property("wpSelected").toBool() == item->isSelected()) continue;
            row->setProperty("wpSelected", item->isSelected());
            row->style()->unpolish(row);
            row->style()->polish(row);
        }
        updateHeaderState();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) {
                if (!item) return;
                startRename(item->data(Qt::UserRole).toInt());
            });
    connect(m_list, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint& at) {
                // Right-clicking a row that is not already selected moves the
                // selection to it first, the way every list in every program
                // does -- otherwise the menu acts on rows the pointer is not
                // even over.
                QListWidgetItem* item = m_list->itemAt(at);
                if (item && !item->isSelected())
                    m_list->setCurrentItem(item);
                emit contextRequested(selectedIndices(), mapToGlobal(at));
            });
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->viewport()->installEventFilter(this);
    static_cast<LayerList*>(m_list)->setDropHandler(
        [this](int row, bool ontoFolder) { handleDrop(row, ontoFolder); });

    connect(m_stack, &LayerStack::changed, this, &LayersPanel::rebuildList);
    connect(m_stack, &LayerStack::activeChanged, this,
            &LayersPanel::setActiveLayer);

    // A light/dark flip re-resolves the stylesheet but not the icons: the rail
    // draws its own, none of them is tagged for the theme's icon sweep, and
    // without this the rows keep the tints of the mode they were built in.
    QPointer<LayersPanel> guard(this);
    Theme::setModeChangedCallback([guard] {
        if (!guard)
            return;
        guard->applyActiveProperty(guard->rowOfIndex(guard->m_stack->activeIndex()));
        guard->updateThumbnails();
    });

    rebuildList();
}

void LayersPanel::refresh() { rebuildList(); }

bool LayersPanel::hasFocus() const { return m_list->hasFocus(); }

QList<int> LayersPanel::selectedIndices() const {
    QList<int> out;
    for (QListWidgetItem* item : m_list->selectedItems()) {
        bool ok = false;
        const int index = item->data(Qt::UserRole).toInt(&ok);
        if (ok)
            out << index;
    }
    std::sort(out.begin(), out.end());
    return out;
}

// A drop arrives as a row, which only means anything once it is turned back into
// the layers it stands for. A run with a hole in it is refused for the same
// reason grouping one is: moving across the gap would drag layers the user did
// not pick. Returns whether the drop was one that can be acted on.
bool LayersPanel::handleDrop(int row, bool ontoFolder) {
    const QList<QList<int>> runs = m_stack->resolveSelection(selectedIndices());
    if (runs.size() != 1 || runs.first().isEmpty()) {
        emit moveRefused();
        return false;
    }
    // `row` is the row the run goes *above*, or the group it goes inside, and
    // one past the last row is the bottom of the stack -- the same numbers the
    // drop indicator is drawn from, so what the rail says and what the drop
    // does cannot come apart.
    int to = -1;
    if (ontoFolder) {
        to = indexOfRow(row);
    } else if (row < m_list->count()) {
        to = indexOfRow(row);
    } else {
        // The bottom of the stack, which is the layer above the background: the
        // background is the last entry and is never a target.
        to = m_stack->backgroundIndex() >= 0 ? m_stack->backgroundIndex()
                                             : m_stack->count();
    }
    if (to < 0) {
        emit moveRefused();
        return false;
    }
    // How many entries the run is: the selected ones, and whatever the last of
    // them holds, because a folder dragged on its own takes its children. A run
    // of a layer and the group under it is two rows and four entries, and a
    // model told only where it started would move the layer and leave the group.
    const QList<int> run = runs.first();
    int count = run.last() - run.first() + 1;
    if (m_stack->isFolder(run.last()))
        count += m_stack->childCountOf(run.last());
    emit moveRequested(run.first(), count, to, ontoFolder);
    return true;
}

int LayersPanel::rowOfIndex(int index) const {
    for (int row = 0; row < m_list->count(); ++row)
        if (m_list->item(row)->data(Qt::UserRole).toInt() == index)
            return row;
    return -1; // inside a folded group, or gone
}

int LayersPanel::indexOfRow(int row) const {
    if (row < 0 || row >= m_list->count())
        return -1;
    bool ok = false;
    const int index = m_list->item(row)->data(Qt::UserRole).toInt(&ok);
    return ok ? index : -1;
}

void LayersPanel::setSelection(const QList<int>& indices) {
    m_list->blockSignals(true);
    m_list->clearSelection();
    QItemSelection selection;
    for (int row = 0; row < m_list->count(); ++row) {
        QListWidgetItem* item = m_list->item(row);
        if (item && indices.contains(item->data(Qt::UserRole).toInt())) {
            const QModelIndex idx = m_list->model()->index(row, 0);
            selection.select(idx, idx);
        }
    }
    m_list->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect |
                                                    QItemSelectionModel::Rows);
    if (indices.isEmpty()) {
        m_list->setCurrentRow(-1);
    } else {
        // NoUpdate: the default command is ClearAndSelect, which would throw
        // away every row but the one being made current -- so a five-row
        // selection collapsed to one, and it looked like the selection was not
        // taking at all.
        m_list->setCurrentRow(m_list->currentRow(), QItemSelectionModel::NoUpdate);
        m_lastSelected = indices.last();
    }
    m_list->blockSignals(false);
    applyActiveProperty(rowOfIndex(m_stack->activeIndex()));
    updateHeaderState();
}

// Repaints the previews in place. Drawing only changes pixels, so there is no
// reason to tear the rows down and rebuild them on every stroke -- that
// discards the selection, the eye buttons and the hover state each time.
void LayersPanel::updateThumbnails() {
    for (int i = 0; i < m_list->count(); ++i) {
        QWidget* row = m_list->itemWidget(m_list->item(i));
        if (!row) continue;
        const int index = row->property("layerIndex").toInt();
        if (index < 0 || index >= m_stack->count()) continue;
        const Layer& layer = m_stack->layerAt(index);
        if (auto* thumb = row->findChild<QLabel*>("LayerThumb")) {
            if (layer.isDrawable()) {
                const auto& t = Theme::tokens();
                thumb->setPixmap(QPixmap::fromImage(
                    thumbFor(layer.image, QSize(t.layerThumbInnerW,
                                                t.layerThumbInnerH),
                             !m_stack->isEffectivelyVisible(index))));
            }
        }
    }
}

void LayersPanel::setActiveLayer(int index) {
    if (m_syncing) return;
    // The canvas's active layer and the rail's selection are two different
    // things, and with more than one row picked they come apart on purpose: the
    // accent follows the canvas, the highlight follows the user. Moving the
    // current row here would clear a multi-selection, and it happens *during*
    // the click that made it -- so a shift-click would extend from the wrong
    // anchor and quietly skip a row in the middle.
    if (selectedIndices().size() <= 1 && index >= 0) {
        // `index` is the active *layer*; the row it is on is a different number
        // as soon as a group above it is folded.
        const int row = rowOfIndex(index);
        if (row >= 0 && m_list->currentRow() != row)
            m_list->setCurrentRow(row);
        m_lastSelected = index;
    }
    applyActiveProperty(rowOfIndex(index));
}

// Shift-click, done here rather than by the view.
//
// QAbstractItemView anchors a shift-click on a private persistent index that it
// invalidates whenever the model resets -- and rebuilding the rail resets the
// model, so the anchor was silently gone and shift-click quietly selected one
// row instead of a range. The panel already knows which row the user last
// touched, because the context menu needs it for the rename rule, and that is
// the anchor a user expects: the last row they picked, not whichever row Qt
// happens to have remembered from before the last structural edit.
bool LayersPanel::eventFilter(QObject* watched, QEvent* ev) {
    if (watched != m_list->viewport())
        return QWidget::eventFilter(watched, ev);
    if (ev->type() == QEvent::UngrabMouse) {
        // Another window took the pointer, or the grab was lost. Either way the
        // gesture is over and no drag is owed.
        m_dragPressPos = QPoint();
        m_dragArmed = false;
        m_dragGrabbed = false;
        return QWidget::eventFilter(watched, ev);
    }
    if (ev->type() == QEvent::MouseButtonRelease) {
        releaseDragGrab();
        m_dragPressPos = QPoint();
        m_dragArmed = false;
        return QWidget::eventFilter(watched, ev);
    }
    if (ev->type() == QEvent::MouseMove)
        return dragMoveFilter(static_cast<QMouseEvent*>(ev));
    if (ev->type() == QEvent::DragEnter || ev->type() == QEvent::DragMove)
        return dropFilter(static_cast<QDragMoveEvent*>(ev));
    if (ev->type() == QEvent::DragLeave) {
        static_cast<LayerList*>(m_list)->clearDropHint();
        return QWidget::eventFilter(watched, ev);
    }
    if (ev->type() == QEvent::Drop) {
        auto* drop = static_cast<QDropEvent*>(ev);
        if (!isLayerDrag(drop->mimeData()))
            return QWidget::eventFilter(watched, ev);
        auto* list = static_cast<LayerList*>(m_list);
        const QPoint at = drop->position().toPoint();
        list->clearDropHint();
        if (list->dropAt(at))
            drop->acceptProposedAction();
        else
            drop->ignore();
        return true;
    }
    if (ev->type() != QEvent::MouseButtonPress)
        return QWidget::eventFilter(watched, ev);
    auto* press = static_cast<QMouseEvent*>(ev);
    if (press->button() != Qt::LeftButton)
        return QWidget::eventFilter(watched, ev);

    // A drag is started here rather than by the view, and the reason is that a
    // row is a widget. The press lands on a QLabel inside the row, which
    // ignores it, and it reaches the viewport by propagation -- so the view
    // never gets a press of its own to open a drag from, and no amount of
    // setDragEnabled on it changes that. The panel already answers the
    // viewport's events (shift-click is a few lines below, for the same class
    // of reason), so the gesture belongs here too.
    //
    // And it grabs the mouse, because reaching the viewport by propagation is
    // only true of the press: the moves after it go to whichever row the
    // pointer is over, and each one has to ignore them for the viewport to see
    // them. Left to the propagation, a drag that left the pressed row simply
    // stopped arriving -- which is why the drop side could be perfect and the
    // drag still not happen.
    m_dragPressPos = press->position().toPoint();
    m_dragArmed = true;
    m_dragGrabbed = true;
    m_list->viewport()->grabMouse();
    if (!(press->modifiers() & Qt::ShiftModifier))
        return QWidget::eventFilter(watched, ev);

    const QModelIndex index = m_list->indexAt(press->position().toPoint());
    if (!index.isValid())
        return QWidget::eventFilter(watched, ev);
    const int row = index.row();
    // The anchor is a layer, and the row it sits on is a question, not a given:
    // a folded group puts the layer the user clicked four rows away from where
    // they clicked. Comparing the layer index against the clicked row is what
    // made shift-click *upwards* drop the anchor and select just the one row.
    int anchor = rowOfIndex(m_lastSelected);
    if (anchor < 0)
        anchor = m_list->currentRow();
    if (anchor < 0)
        return QWidget::eventFilter(watched, ev);

    const int from = qMin(anchor, row);
    const int to = qMax(anchor, row);
    m_list->blockSignals(true);
    m_list->clearSelection();
    for (int r = from; r <= to; ++r)
        if (QListWidgetItem* item = m_list->item(r))
            item->setSelected(true);
    // NoUpdate, like setSelection(): the default command is ClearAndSelect, so
    // making the clicked row current threw away the range that had just been
    // built and left one row selected -- which reads as shift-click dropping
    // everything it had just picked.
    m_list->setCurrentRow(row, QItemSelectionModel::NoUpdate);
    m_list->blockSignals(false);
    m_lastSelected = indexOfRow(row);
    applyActiveProperty(row);
    updateHeaderState();
    press->accept();
    return true;
}

// The accept decision for a drag over the rail, and where it has to be taken.
//
// Qt hands a drag to the first widget under the pointer that says it takes
// drops, and the rows are widgets: that is the *viewport*, which the list made
// accept drops so that drops could be routed. Nothing forwards from there to
// the list -- an event filter on the viewport belongs to the view's frame, not
// to the view -- so the list's own dragMoveEvent was never called, the viewport
// accepted the event and did nothing with it, and the drag manager walked on up
// to the window, which refuses the app's own layer drag on purpose. The result
// was a drag that started, followed the pointer perfectly, and showed the
// "no entry" cursor the whole way: the accept and the refusal were both
// correct, in two widgets, and they cancelled.
//
// So the rail answers it here, in the filter that is already the rail's own
// event routing for shift-click and the drag, and the view's handlers stay for
// the case where the manager does hand the drag to the view.
bool LayersPanel::dropFilter(QDragMoveEvent* ev) {
    if (!isLayerDrag(ev->mimeData()))
        return QWidget::eventFilter(m_list->viewport(), ev);
    auto* list = static_cast<LayerList*>(m_list);
    const QPoint at = ev->position().toPoint();
    if (acceptsLayerDropAt(at)) {
        ev->acceptProposedAction();
        list->setDropHintAt(at);
    } else {
        ev->ignore();
        list->clearDropHint();
    }
    return true;
}

void LayersPanel::setDropHintAtForTest(const QPoint& at) {
    static_cast<LayerList*>(m_list)->setDropHintAt(at);
    m_list->viewport()->update();
}

bool LayersPanel::dropLayerDragAt(const QPoint& at) {
    return static_cast<LayerList*>(m_list)->dropAt(at);
}

bool LayersPanel::acceptsLayerDropAt(const QPoint& at) const {
    return static_cast<LayerList*>(m_list)->acceptsDropAt(at);
}

bool LayersPanel::isLayerDrag(const QMimeData* mime) { return isOurLayerDrag(mime); }

bool LayersPanel::dragMoveFilter(QMouseEvent* move) {
    if (!m_dragArmed)
        return QWidget::eventFilter(m_list->viewport(), move);
    if (!(move->buttons() & Qt::LeftButton)) {
        m_dragArmed = false;
        return QWidget::eventFilter(m_list->viewport(), move);
    }
    if ((move->position().toPoint() - m_dragPressPos).manhattanLength() <=
        QApplication::startDragDistance())
        return QWidget::eventFilter(m_list->viewport(), move);
    m_dragArmed = false;
    QMimeData* mime = dragPayload();
    if (!mime) {
        releaseDragGrab();
        return QWidget::eventFilter(m_list->viewport(), move);
    }
    // The drag runs its own nested loop and its own grab from here, so ours has
    // to be given up rather than held underneath it.
    releaseDragGrab();
    auto* drag = new QDrag(m_list);
    drag->setMimeData(mime);
    const QPixmap carried = dragPixmap();
    if (!carried.isNull()) {
        drag->setPixmap(carried);
        drag->setHotSpot(QPoint(20, carried.height() / 2));
    }
    // The view's drag is switched off (see the constructor), so this is the
    // only drag in the rail, and it runs a nested loop until the pointer comes
    // up.
    drag->exec(Qt::MoveAction, Qt::MoveAction);
    return true;
}

void LayersPanel::releaseDragGrab() {
    if (!m_dragGrabbed)
        return;
    m_dragGrabbed = false;
    if (QWidget* vp = m_list ? m_list->viewport() : nullptr)
        vp->releaseMouse();
}

QMimeData* LayersPanel::dragPayload() const {
    const QList<QListWidgetItem*> items = m_list->selectedItems();
    if (items.isEmpty())
        return nullptr;
    // The stack indices, not the rows: a row is a position in this widget and
    // says nothing about which layer it is once a group is folded.
    QStringList ids;
    for (QListWidgetItem* item : items)
        ids << item->data(Qt::UserRole).toString();
    auto* mime = new QMimeData;
    mime->setData(QLatin1String(kDragFormat), ids.join(QLatin1Char(',')).toUtf8());
    return mime;
}

QPixmap LayersPanel::dragPixmap() const {
    // A stack of the rows being moved, so the pointer carries something.
    QPixmap carried;
    for (QListWidgetItem* item : m_list->selectedItems())
        if (QWidget* row = m_list->itemWidget(item))
            carried = row->grab();
    if (carried.isNull())
        return carried;
    return carried.scaledToWidth(qMin(180, carried.width()), Qt::SmoothTransformation);
}

void LayersPanel::rebuildList() {
    m_syncing = true;
    commitRename();
    // A rebuild tears every row down, so whatever the user had selected has to
    // be put back. It used not to be, which is why ctrl-clicking two layers
    // appeared to do nothing: the second click changed the current row, the
    // shell made that layer active, the stack said `changed`, and the rebuild
    // that followed threw the selection away on the way past.
    const QList<int> keep = selectedIndices();
    const int keepCurrent = m_list->currentRow();
    m_list->blockSignals(true);
    // clear() only *schedules* the row widgets for deletion, so for a moment
    // they are still children of the viewport, still on top, and still eating
    // the mouse. A click in that window lands on a row that is about to
    // disappear -- which is the other half of "ctrl-click does nothing".
    for (int i = 0; i < m_list->count(); ++i) {
        if (QWidget* w = m_list->itemWidget(m_list->item(i))) {
            w->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            w->hide();
        }
    }
    m_list->clear();

    // The background is the last entry in the stack and is drawn in its own
    // pinned strip, so the list holds everything above it.
    const int bg = m_stack->backgroundIndex();
    const int n = bg >= 0 ? bg : m_stack->count();
    m_count->setText(tr("Layers (%1)").arg(m_stack->layerCount()));

    // A folder's children are hidden while it is folded, so a rebuild has to
    // leave them out of the row order and the indices with it.
    int skip = 0;

    for (int i = 0; i < n; ++i) {
        if (skip > 0) {
            --skip;
            continue;
        }
        const Layer& layer = m_stack->layerAt(i);
        const bool isFolder = layer.isFolder;
        if (isFolder && layer.folded)
            skip = layer.childCount;

        QListWidgetItem* item = new QListWidgetItem(m_list);
        item->setData(Qt::UserRole, i);
        item->setData(kFolderRole, isFolder);

        QWidget* row = new QWidget(this);
        row->setObjectName("LayerRow");
        row->setProperty("layerIndex", i);
        // A group is a label, not a picture, so it gets a row to itself and the
        // 36px a layer needs for its thumbnail. Two pixels of margin on top of
        // that, which is where the "2 to 4px" of padding actually lives: the
        // height of a row is its tallest child plus its margins, and the tallest
        // child of a layer row is the thumbnail holder.
        const auto& tk = Theme::tokens();
        const int rowHeight = isFolder ? tk.folderRowH : tk.layerRowH;
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setSpacing(tk.pad);
        // Depth is indentation: a child of a group reads as belonging to it
        // without a tree, a guide line or another widget.
        rowLayout->setContentsMargins(tk.gap + m_stack->depthOf(i) * 14,
                                      isFolder ? 1 : 2, tk.gap,
                                      isFolder ? 1 : 2);

        const bool isActive = i == m_stack->activeIndex();
        const bool dimmed = !m_stack->isEffectivelyVisible(i);
        const QColor glyphTint =
            isActive ? (dimmed ? tk.iconOnAccentDisabled : tk.iconOnAccent)
                     : (dimmed ? tk.iconDisabled : tk.icon);

        auto* eye = new QToolButton(row);
        eye->setObjectName("LayerEyeBtn");
        eye->setAutoRaise(true);
        eye->setCheckable(true);
        eye->setChecked(layer.visible);
        eye->setToolTip(tr("Toggle layer visibility"));
        eye->setIcon(Theme::icon(layer.visible ? QStringLiteral("eye")
                                               : QStringLiteral("eye-off"),
                                  18, glyphTint));
        eye->setIconSize(QSize(18, 18));
        const int index = i;
        connect(eye, &QToolButton::clicked, this, [this, eye, index](bool on) {
            const bool active = index == m_stack->activeIndex();
            const QColor tint =
                active ? Theme::tokens().iconOnAccent : Theme::tokens().icon;
            eye->setIcon(Theme::icon(on ? QStringLiteral("eye")
                                         : QStringLiteral("eye-off"), 18, tint));
            emit visibilityRequested(index, on);
        });

        auto* thumbHolder = new QWidget(row);
        thumbHolder->setFixedSize(tk.layerThumbW, rowHeight);
        auto* thumbLayout = new QHBoxLayout(thumbHolder);
        thumbLayout->setContentsMargins(0, 0, 0, 0);
        thumbLayout->setSpacing(0);

        if (isFolder) {
            // The chevron does the folding, and doubles as the row's thumbnail
            // area: a folder has no pixels to show.
            auto* fold = new QToolButton(thumbHolder);
            fold->setObjectName("LayerEyeBtn");
            fold->setAutoRaise(true);
            // Folding is a state, not a consequence of what is inside: an empty
            // group folds and unfolds like any other, it just has nothing to
            // reveal, and the state is the user's to have either way.
            fold->setToolTip(layer.folded ? tr("Expand this group")
                                          : tr("Collapse this group"));
            fold->setIcon(foldChevron(layer.folded, glyphTint));
            fold->setIconSize(QSize(16, 16));
            fold->setFixedSize(tk.folderChevronW, rowHeight);
            const int folderIndex = i;
            connect(fold, &QToolButton::clicked, this, [this, folderIndex] {
                emit foldedRequested(folderIndex, !m_stack->layerAt(folderIndex).folded);
            });
            auto* glyph = new QLabel(thumbHolder);
            glyph->setObjectName("LayerFolderGlyph");
            glyph->setFixedSize(tk.folderGlyphW, rowHeight);
            glyph->setPixmap(Theme::icon("layer-folder", 18, glyphTint)
                                 .pixmap(18, 18));
            thumbLayout->addWidget(fold);
            thumbLayout->addWidget(glyph, 1);
        } else {
            auto* thumb = new QLabel(thumbHolder);
            thumb->setObjectName("LayerThumb");
            thumb->setFixedSize(tk.layerThumbW, tk.layerThumbH);
            thumb->setPixmap(QPixmap::fromImage(
                thumbFor(layer.image,
                         QSize(tk.layerThumbInnerW, tk.layerThumbInnerH), dimmed)));
            thumbLayout->addWidget(thumb);
        }

        auto* name = new QLabel(layer.name, row);
        name->setObjectName("LayerName");
        name->setMinimumWidth(tk.layerNameMinW);
        if (isFolder)
            name->setToolTip(tr("A group. It holds layers and cannot be drawn on."));

        rowLayout->addWidget(eye);
        rowLayout->addWidget(thumbHolder);
        rowLayout->addWidget(name, 1);

        // Measured after the widgets are in the layout and the row is the item's
        // widget, so the label's stylesheet font is resolved. The hint is taken
        // once: uniformItemSizes is off, and each row is allowed to be its own
        // height, which is the whole point of the group row.
        m_list->setItemWidget(item, row);
        item->setSizeHint(row->sizeHint());
        // Built, then made to look like itself: the builder tints every glyph
        // with the accent for an active row, and this is what takes that back off
        // a row that is not (or is no longer) the active one.
        updateRowLook(row, item, isActive);
    }

    if (auto* swatch = m_backgroundBar->findChild<QToolButton*>("LayerBackgroundSwatch")) {
        const int b = m_stack->backgroundIndex();
        if (b >= 0)
            swatch->setIcon(backgroundSwatch(m_stack->layerAt(b).backgroundColor));
    }
    for (QToolButton* eye : m_backgroundBar->findChildren<QToolButton*>("LayerEyeBtn")) {
        const int b = m_stack->backgroundIndex();
        if (b < 0) continue;
        eye->setChecked(m_stack->layerAt(b).visible);
        eye->setIcon(Theme::icon(m_stack->layerAt(b).visible ? QStringLiteral("eye")
                                                              : QStringLiteral("eye-off"),
                                  18, Theme::tokens().icon));
    }

    const int active = m_stack->activeIndex();
    if (!keep.isEmpty()) {
        setSelection(keep);
        if (keepCurrent >= 0 && keepCurrent < m_list->count())
            m_list->setCurrentRow(keepCurrent);
    } else if (active >= 0) {
        // The active *layer*, which is not the row it is on when a group above
        // it is folded.
        const int row = rowOfIndex(active);
        if (row >= 0)
            m_list->setCurrentRow(row);
        m_lastSelected = active;
    }
    m_list->blockSignals(false);
    m_syncing = false;
    // The accent follows the canvas's active layer, never the current row: with
    // a multi-selection, or with a group folded above it, those are two
    // different rows and only one of them is the active layer.
    applyActiveProperty(rowOfIndex(m_stack->activeIndex()));
    updateHeaderState();
}

void LayersPanel::updateHeaderState() {
    const QList<int> sel = selectedIndices();
    const int bg = m_stack->backgroundIndex();
    // The list stops at the background, so a row index equal to it can only mean
    // a stale selection; either way the background is never a delete target.
    const bool removable =
        !sel.isEmpty() && !sel.contains(bg) && m_stack->canRemoveAny(sel);
    // A block of neighbours is what gets grouped; anything else -- nothing
    // picked, or one layer -- means the button makes an empty group instead, so
    // it stays live unless there is a selection it would have to refuse.
    const bool groupable = sel.size() > 1 && m_stack->resolveSelection(sel).size() == 1;
    const bool makesGroup = groupable || sel.size() < 2;

    m_remove->setEnabled(removable);
    m_remove->setToolTip(removable ? tr("Delete the selected layers")
                                   : tr("A document keeps at least one layer"));
    // A different glyph, not just a dimmed one: "delete" and "nothing to delete"
    // are different states and the stock disabled tint does not say which.
    Theme::setIcon(m_remove, removable ? QStringLiteral("layer-delete")
                                       : QStringLiteral("layer-delete-disabled"),
                   Theme::tokens().toolbarBtnSmall);
    m_folder->setEnabled(makesGroup);
    m_folder->setToolTip(groupable ? tr("Group the selected layers into a folder")
                                   : makesGroup
                                         ? tr("Add an empty group")
                                         : tr("Select the layers to group, in one block"));
}

void LayersPanel::applyActiveProperty(int activeRow) {
    for (int i = 0; i < m_list->count(); ++i)
        updateRowLook(m_list->itemWidget(m_list->item(i)), m_list->item(i), i == activeRow);
}

// Everything that decides what a row looks like, in one place.
//
// It used to be spread across the row builder (which tints every glyph with the
// accent when the row is built active) and a repair pass that could only reach
// some of them, and the gap between those two is what put black chevrons and
// black group glyphs on a pale panel: the chevron is a child of the thumbnail
// holder and was skipped for it, the folder glyph is a QLabel and was not looked
// for at all, and re-polishing the row left the *name* holding the on-accent
// colour, because the rule that sets it is a descendant rule and Qt caches a
// resolved rule per widget.
void LayersPanel::updateRowLook(QWidget* row, QListWidgetItem* item, bool active) {
    if (!row) return;
    const auto& t = Theme::tokens();
    const int index = row->property("layerIndex").toInt();
    const bool known = index >= 0 && index < m_stack->count();
    const bool dimmed = known && !m_stack->isEffectivelyVisible(index);
    const QColor tint =
        active ? (dimmed ? t.iconOnAccentDisabled : t.iconOnAccent)
               : (dimmed ? t.iconDisabled : t.icon);
    row->setProperty("wpActive", active);
    // A selection of three rows has to look like a selection of three rows. With
    // only the active row marked, ctrl-clicking two more changed nothing on
    // screen, which is indistinguishable from the clicks not registering --
    // which is exactly how the multi-select bug presented.
    row->setProperty("wpSelected", item && item->isSelected());
    row->setProperty("wpDimmed", dimmed);

    // The row and every widget under it. Re-polishing does not schedule a repaint
    // either, and these rows are widgets inside a viewport rather than items the
    // view paints, so without the update() the change only shows up on the next
    // incidental repaint of the list -- which for a programmatic selection may be
    // never.
    QList<QWidget*> all{row};
    all += row->findChildren<QWidget*>();
    for (QWidget* w : all) {
        w->style()->unpolish(w);
        w->style()->polish(w);
        w->update();
    }

    // The eye, and the fold chevron inside the thumbnail holder: both are
    // LayerEyeBtn, and the chevron is a child of something else, which is not a
    // reason for it to keep the colour it was built with.
    for (QToolButton* b : row->findChildren<QToolButton*>(QStringLiteral("LayerEyeBtn"))) {
        if (b->parent() == row)
            b->setIcon(Theme::icon(b->isChecked() ? QStringLiteral("eye")
                                                  : QStringLiteral("eye-off"),
                                   18, tint));
        else
            b->setIcon(foldChevron(known && m_stack->layerAt(index).folded, tint));
    }
    if (QLabel* glyph = row->findChild<QLabel*>(QStringLiteral("LayerFolderGlyph")))
        glyph->setPixmap(Theme::icon("layer-folder", 20, tint).pixmap(20, 20));
}

void LayersPanel::onCurrentRowChanged(int row) {
    if (m_syncing || row < 0) return;
    m_lastSelected = indexOfRow(row);
    applyActiveProperty(row);
    updateHeaderState();
    emit activeRequested(row);
}

void LayersPanel::beginRenameAt(int index) { startRename(index); }

void LayersPanel::startRename(int index) {
    if (index < 0 || index >= m_stack->count()) return;
    if (m_stack->layerAt(index).isBackground) return;
    if (m_renameEdit)
        return;
    QListWidgetItem* item = m_list->item(index);
    if (!item) return;
    QWidget* row = m_list->itemWidget(item);
    if (!row) return;

    // The editor replaces the label in place rather than opening a dialog: a
    // dialog cannot rename seven layers at once, and the point of the
    // multi-rename is that the name is typed once.
    auto* name = row->findChild<QLabel*>("LayerName");
    if (!name) return;
    m_renamingIndex = index;
    m_renameAlso = selectedIndices();
    m_renameAlso.removeAll(index);

    m_renameEdit = new QLineEdit(row);
    m_renameEdit->setObjectName("LayerNameEdit");
    m_renameEdit->setText(m_stack->layerAt(index).name);
    m_renameEdit->selectAll();
    name->hide();
    row->layout()->addWidget(m_renameEdit);
    m_renameEdit->setFocus();
    m_renameEdit->show();

    connect(m_renameEdit, &QLineEdit::returnPressed, this, &LayersPanel::commitRename);
    connect(m_renameEdit, &QLineEdit::editingFinished, this, [this] {
        // Escape closes the editor without renaming, so the finished signal has
        // to be able to tell "done" from "abandoned".
        if (m_renamingIndex < 0) return;
        if (m_renameEdit && !m_renameEdit->hasFocus()) commitRename();
    });
}

void LayersPanel::commitRename() {
    if (!m_renameEdit) {
        m_renamingIndex = -1;
        return;
    }
    const QString name = m_renameEdit->text().trimmed();
    const int index = m_renamingIndex;
    const QList<int> also = m_renameAlso;
    m_renameEdit->deleteLater();
    m_renameEdit = nullptr;
    m_renamingIndex = -1;
    m_renameAlso.clear();
    if (name.isEmpty() || index < 0)
        return;
    emit renameFinished(index, name, also);
}
