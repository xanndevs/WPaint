#include "EditorDocument.h"

#include "Commands.h"
#include "DrawingUtils.h"
#include "SelectionShape.h"
#include "ShapeKit.h"

#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonValue>
#include <QPainter>
#include <QPolygonF>
#include <QUndoCommand>
#include <cmath>

namespace {

QString colorString(const QColor& color) {
    if (!color.isValid()) return QString();
    return color.alpha() == 255 ? color.name(QColor::HexRgb)
                                : color.name(QColor::HexArgb);
}

QString brushStyleName(BrushStyle style) {
    switch (style) {
    case BrushStyle::Round: return QStringLiteral("round");
    case BrushStyle::Square: return QStringLiteral("square");
    case BrushStyle::Spray: return QStringLiteral("spray");
    case BrushStyle::Calligraphy: return QStringLiteral("calligraphy");
    }
    return QStringLiteral("round");
}

QString shapeStyleName(ShapeStyle style) {
    switch (style) {
    case ShapeStyle::Outline: return QStringLiteral("outline");
    case ShapeStyle::Fill: return QStringLiteral("fill");
    case ShapeStyle::OutlineFill: return QStringLiteral("outline_fill");
    }
    return QStringLiteral("outline");
}

QJsonObject rectJson(const QRectF& r) {
    QJsonObject o;
    o.insert(QStringLiteral("x"), r.x());
    o.insert(QStringLiteral("y"), r.y());
    o.insert(QStringLiteral("width"), r.width());
    o.insert(QStringLiteral("height"), r.height());
    return o;
}

QRectF clampedRect(const QRectF& rect, const QSize& size) {
    return rect.normalized().intersected(QRectF(QPointF(0, 0), QSizeF(size)));
}

QRect alignedClampedRect(const QRect& rect, const QSize& size) {
    return rect.normalized().intersected(QRect(QPoint(0, 0), size));
}

bool saveOverwriteCheck(const QString& path, bool overwrite, QString& error) {
    if (path.isEmpty()) {
        error = QStringLiteral("A file path is required.");
        return false;
    }
    if (QFileInfo::exists(path) && !overwrite) {
        error = QStringLiteral("File already exists (set overwrite=true to replace it): %1").arg(path);
        return false;
    }
    return true;
}

bool loadFlatImage(const QString& path, QImage& out, QString& error) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage img = reader.read();
    if (img.isNull()) {
        error = QStringLiteral("Could not load image %1: %2")
                    .arg(path, reader.errorString());
        return false;
    }
    out = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return true;
}

struct BatchCommand : public QUndoCommand {
    BatchCommand(LayerStack* stack, const QList<Layer>& before, int beforeActive,
                 const QString& text)
        : QUndoCommand(text), m_stack(stack), m_before(before),
          m_after(stack->layers()), m_beforeActive(beforeActive),
          m_afterActive(stack->activeIndex()) {}

    void undo() override { m_stack->replaceAll(m_before, m_beforeActive); }
    void redo() override { m_stack->replaceAll(m_after, m_afterActive); }

private:
    LayerStack* m_stack;
    QList<Layer> m_before;
    QList<Layer> m_after;
    int m_beforeActive;
    int m_afterActive;
};

} // namespace

EditorDocument::EditorDocument() {
    m_undo.setUndoLimit(0);
}

void EditorDocument::setColors(const QColor& primary, const QColor& secondary) {
    if (primary.isValid()) m_primary = primary;
    if (secondary.isValid()) m_secondary = secondary;
}

void EditorDocument::setBrushSize(int size) {
    m_brushSize = qBound(1, size, kMaxBrushSize);
}

QRect EditorDocument::selectionPixelRect() const {
    if (!m_hasSelection) return QRect();
    const QRectF bounds = m_selectionPath.isEmpty() ? m_selection.normalized()
                                                     : m_selectionPath.boundingRect();
    return bounds.toAlignedRect().intersected(QRect(QPoint(0, 0), m_stack.size()));
}

void EditorDocument::setSelection(const QRectF& rect) {
    if (rect.isEmpty() || rect.width() < 1.0 || rect.height() < 1.0) {
        clearSelection();
        return;
    }
    const QRectF clamped = clampedRect(rect, m_stack.size());
    if (clamped.isEmpty()) {
        clearSelection();
        return;
    }
    m_selectionPath = SelectionShape::rectPath(clamped);
    m_selection = clamped;
    m_selectionIsPolygon = false;
    m_hasSelection = !m_selection.isEmpty();
}

void EditorDocument::setSelectionPolygon(const QVector<QPointF>& points) {
    assignSelectionPath(SelectionShape::polygonPath(points), true);
}

void EditorDocument::assignSelectionPath(const QPainterPath& raw, bool polygon) {
    const QPainterPath path = SelectionShape::clipped(raw, m_stack.size());
    const QRectF bounds = path.boundingRect().normalized();
    if (path.isEmpty() || bounds.isEmpty()) {
        clearSelection();
        return;
    }
    m_selectionPath = path;
    m_selection = bounds;
    m_selectionIsPolygon = polygon;
    m_hasSelection = true;
}

void EditorDocument::clearSelection() {
    m_hasSelection = false;
    m_selection = QRectF();
    m_selectionPath = QPainterPath();
    m_selectionIsPolygon = false;
}

bool EditorDocument::createNew(const QSize& size, const QColor& background, QString& error) {
    if (size.width() < 1 || size.height() < 1 ||
        size.width() > 100000 || size.height() > 100000) {
        error = QStringLiteral("Invalid canvas size.");
        return false;
    }
    if (!background.isValid()) {
        error = QStringLiteral("Invalid background color.");
        return false;
    }
    m_editOpen = false;
    m_editBefore.clear();
    m_editDirty.clear();
    m_transactionDepth = 0;
    m_batch = BatchSnapshot();
    m_undo.clear();
    Layer layer;
    layer.name = QStringLiteral("Layer 1");
    layer.image = QImage(size, QImage::Format_ARGB32_Premultiplied);
    layer.image.fill(Qt::transparent);
    m_stack.replaceAll({layer}, 0);
    m_stack.addBackgroundLayer(background);
    m_undo.clear();
    m_undo.setClean();
    m_path.clear();
    clearSelection();
    m_imageClipboard = QImage();
    m_layerClipboard.clear();
    m_primary = QColor(Qt::black);
    m_secondary = QColor(Qt::white);
    m_brushSize = 4;
    m_brushStyle = BrushStyle::Round;
    m_shapeStyle = ShapeStyle::Outline;
    return true;
}

bool EditorDocument::openFile(const QString& path, bool hideBackground, QString& error) {
    if (path.isEmpty()) {
        error = QStringLiteral("A file path is required.");
        return false;
    }
    LayerStack loaded;
    if (path.endsWith(QLatin1String(".wpa"), Qt::CaseInsensitive)) {
        const auto res = loaded.loadProject(path);
        if (!res.ok) {
            error = QStringLiteral("Could not open project: %1").arg(res.error);
            return false;
        }
        m_stack.replaceAll(loaded.layers(), loaded.activeIndex());
        if (!m_stack.hasBackground())
            m_stack.addBackgroundLayer(Qt::white);
    } else {
        QImage img;
        if (!loadFlatImage(path, img, error))
            return false;
        Layer layer;
        layer.name = QStringLiteral("Background");
        layer.image = img;
        loaded.addLayer(0, layer);
        m_stack.replaceAll(loaded.layers(), loaded.activeIndex());
        m_stack.addBackgroundLayer(Qt::white);
        if (hideBackground) {
            const int bg = m_stack.backgroundIndex();
            if (bg >= 0) m_stack.setLayerVisible(bg, false);
        }
    }
    m_editOpen = false;
    m_editBefore.clear();
    m_editDirty.clear();
    m_transactionDepth = 0;
    m_batch = BatchSnapshot();
    m_undo.clear();
    m_undo.setClean();
    m_path = path;
    clearSelection();
    m_imageClipboard = QImage();
    m_layerClipboard.clear();
    return true;
}

bool EditorDocument::saveAs(const QString& path, bool overwrite, QString& error) {
    if (!saveOverwriteCheck(path, overwrite, error))
        return false;
    if (!path.endsWith(QLatin1String(".wpa"), Qt::CaseInsensitive)) {
        if (!exportImage(path, overwrite, error))
            return false;
        m_path = path;
        m_undo.setClean();
        return true;
    }
    const auto res = m_stack.saveProject(path);
    if (!res.ok) {
        error = QStringLiteral("Could not save project: %1").arg(res.error);
        return false;
    }
    m_path = path;
    m_undo.setClean();
    return true;
}

bool EditorDocument::exportImage(const QString& path, bool overwrite, QString& error) {
    if (!saveOverwriteCheck(path, overwrite, error))
        return false;
    const QImage flat = m_stack.composite();
    if (flat.isNull()) {
        error = QStringLiteral("Nothing to export.");
        return false;
    }
    const bool pngLike = path.endsWith(QLatin1String(".png"), Qt::CaseInsensitive);
    QImage out = flat;
    if (!pngLike) {
        out = QImage(flat.size(), QImage::Format_RGB32);
        out.fill(m_stack.exportBackdrop());
        QPainter p(&out);
        p.drawImage(0, 0, flat);
        p.end();
    }
    QImageWriter writer(path);
    if (!writer.write(out)) {
        error = QStringLiteral("Could not save image: %1").arg(writer.errorString());
        return false;
    }
    return true;
}

QImage EditorDocument::composite() const {
    return m_stack.composite();
}

QImage EditorDocument::renderPreview(int maxWidth, int maxHeight, int layerIndex) const {
    QImage img;
    if (layerIndex >= 0) {
        if (layerIndex >= m_stack.count()) return QImage();
        const Layer& l = m_stack.layerAt(layerIndex);
        if (l.isBackground) {
            img = QImage(m_stack.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(l.backgroundColor);
        } else if (l.isFolder) {
            return QImage();
        } else {
            img = l.image;
        }
    } else {
        img = m_stack.composite();
    }
    if (img.isNull()) return img;
    if (maxWidth > 0 || maxHeight > 0) {
        qreal scale = 1.0;
        if (maxWidth > 0 && img.width() > 0)
            scale = qMin(scale, qreal(maxWidth) / img.width());
        if (maxHeight > 0 && img.height() > 0)
            scale = qMin(scale, qreal(maxHeight) / img.height());
        if (scale < 1.0) {
            const QSize target(qMax(1, qRound(img.width() * scale)),
                               qMax(1, qRound(img.height() * scale)));
            img = img.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
    }
    return img;
}

QJsonArray EditorDocument::layersState() const {
    QJsonArray arr;
    for (int i = 0; i < m_stack.count(); ++i)
        arr.append(layerState(i));
    return arr;
}

QJsonObject EditorDocument::layerState(int index) const {
    QJsonObject o;
    if (index < 0 || index >= m_stack.count()) return o;
    const Layer& l = m_stack.layerAt(index);
    o.insert(QStringLiteral("index"), index);
    o.insert(QStringLiteral("name"), l.name);
    QString type = QStringLiteral("layer");
    if (l.isBackground) type = QStringLiteral("background");
    else if (l.isFolder) type = QStringLiteral("folder");
    o.insert(QStringLiteral("type"), type);
    o.insert(QStringLiteral("visible"), l.visible);
    o.insert(QStringLiteral("effective_visible"), m_stack.isEffectivelyVisible(index));
    o.insert(QStringLiteral("hidden_by_folder"), m_stack.isInsideHiddenFolder(index));
    o.insert(QStringLiteral("folded"), l.folded);
    o.insert(QStringLiteral("child_count"), l.isFolder ? l.childCount : 0);
    o.insert(QStringLiteral("depth"), m_stack.depthOf(index));
    o.insert(QStringLiteral("drawable"), m_stack.isDrawable(index));
    o.insert(QStringLiteral("active"), index == m_stack.activeIndex());
    if (l.isBackground) {
        o.insert(QStringLiteral("background_color"), colorString(l.backgroundColor));
    } else if (l.isFolder) {
        o.insert(QStringLiteral("image_size"), QJsonValue());
    } else {
        QJsonObject sz;
        sz.insert(QStringLiteral("width"), l.image.width());
        sz.insert(QStringLiteral("height"), l.image.height());
        o.insert(QStringLiteral("image_size"), sz);
    }
    return o;
}

QJsonObject EditorDocument::state() const {
    QJsonObject o;
    o.insert(QStringLiteral("document"), m_id);
    o.insert(QStringLiteral("path"), m_path.isEmpty() ? QJsonValue() : QJsonValue(m_path));
    const QSize sz = m_stack.size();
    QJsonObject size;
    size.insert(QStringLiteral("width"), sz.width());
    size.insert(QStringLiteral("height"), sz.height());
    o.insert(QStringLiteral("size"), size);
    o.insert(QStringLiteral("width"), sz.width());
    o.insert(QStringLiteral("height"), sz.height());
    o.insert(QStringLiteral("dirty"), isDirty());
    o.insert(QStringLiteral("active_layer"), m_stack.activeIndex());
    o.insert(QStringLiteral("layers"), layersState());
    QJsonObject selection;
    if (m_hasSelection) {
        selection = rectJson(m_selection);
        selection.insert(QStringLiteral("kind"),
                         m_selectionIsPolygon ? QStringLiteral("polygon")
                                              : QStringLiteral("rectangle"));
        if (m_selectionIsPolygon) {
            QJsonArray pts;
            for (const QPointF& p : SelectionShape::points(m_selectionPath)) {
                QJsonArray pt;
                pt.append(p.x());
                pt.append(p.y());
                pts.append(pt);
            }
            selection.insert(QStringLiteral("points"), pts);
        }
    }
    o.insert(QStringLiteral("selection"),
             m_hasSelection ? QJsonValue(selection) : QJsonValue());
    QJsonObject colors;
    colors.insert(QStringLiteral("primary"), colorString(m_primary));
    colors.insert(QStringLiteral("secondary"), colorString(m_secondary));
    o.insert(QStringLiteral("colors"), colors);
    o.insert(QStringLiteral("brush_size"), m_brushSize);
    o.insert(QStringLiteral("brush_style"), brushStyleName(m_brushStyle));
    o.insert(QStringLiteral("shape_style"), shapeStyleName(m_shapeStyle));
    QJsonObject undo;
    undo.insert(QStringLiteral("index"), m_undo.index());
    undo.insert(QStringLiteral("count"), m_undo.count());
    undo.insert(QStringLiteral("clean_index"), m_undo.cleanIndex());
    undo.insert(QStringLiteral("can_undo"), m_undo.canUndo());
    undo.insert(QStringLiteral("can_redo"), m_undo.canRedo());
    undo.insert(QStringLiteral("undo_text"), m_undo.undoText());
    undo.insert(QStringLiteral("redo_text"), m_undo.redoText());
    o.insert(QStringLiteral("undo"), undo);
    if (!m_imageClipboard.isNull()) {
        QJsonObject clip;
        clip.insert(QStringLiteral("width"), m_imageClipboard.width());
        clip.insert(QStringLiteral("height"), m_imageClipboard.height());
        o.insert(QStringLiteral("image_clipboard"), clip);
    } else {
        o.insert(QStringLiteral("image_clipboard"), QJsonValue());
    }
    o.insert(QStringLiteral("layer_clipboard_count"), m_layerClipboard.size());
    o.insert(QStringLiteral("batch_active"), m_transactionDepth > 0);
    return o;
}

bool EditorDocument::undo(int steps, QString& error) {
    if (m_transactionDepth > 0) {
        error = QStringLiteral("Cannot undo while a batch is open.");
        return false;
    }
    if (steps < 1) steps = 1;
    if (!m_undo.canUndo()) {
        error = QStringLiteral("Nothing to undo.");
        return false;
    }
    for (int i = 0; i < steps && m_undo.canUndo(); ++i)
        m_undo.undo();
    return true;
}

bool EditorDocument::redo(int steps, QString& error) {
    if (m_transactionDepth > 0) {
        error = QStringLiteral("Cannot redo while a batch is open.");
        return false;
    }
    if (steps < 1) steps = 1;
    if (!m_undo.canRedo()) {
        error = QStringLiteral("Nothing to redo.");
        return false;
    }
    for (int i = 0; i < steps && m_undo.canRedo(); ++i)
        m_undo.redo();
    return true;
}

bool EditorDocument::beginBatch(QString& error) {
    if (m_transactionDepth > 0) {
        error = QStringLiteral("Nested batches are not supported.");
        return false;
    }
    if (m_editOpen) {
        error = QStringLiteral("An edit session is already open.");
        return false;
    }
    m_batch.layers = m_stack.layers();
    m_batch.active = m_stack.activeIndex();
    m_batch.hasSelection = m_hasSelection;
    m_batch.selection = m_selection;
    m_batch.selectionPath = m_selectionPath;
    m_batch.selectionIsPolygon = m_selectionIsPolygon;
    m_batch.imageClipboard = m_imageClipboard;
    m_batch.layerClipboard = m_layerClipboard;
    m_batch.valid = true;
    m_batchChanged = false;
    m_transactionDepth = 1;
    return true;
}

bool EditorDocument::commitBatch(const QString& label, QString& error) {
    if (m_transactionDepth == 0) {
        error = QStringLiteral("No batch is open.");
        return false;
    }
    m_transactionDepth = 0;
    if (m_batchChanged) {
        m_undo.push(new BatchCommand(&m_stack, m_batch.layers, m_batch.active, label));
    }
    m_batch = BatchSnapshot();
    m_batchChanged = false;
    return true;
}

void EditorDocument::rollbackBatch() {
    if (!m_batch.valid) {
        m_transactionDepth = 0;
        m_batchChanged = false;
        return;
    }
    m_stack.replaceAll(m_batch.layers, m_batch.active);
    m_hasSelection = m_batch.hasSelection;
    m_selection = m_batch.selection;
    m_selectionPath = m_batch.selectionPath;
    m_selectionIsPolygon = m_batch.selectionIsPolygon;
    m_imageClipboard = m_batch.imageClipboard;
    m_layerClipboard = m_batch.layerClipboard;
    m_editOpen = false;
    m_editBefore.clear();
    m_editDirty.clear();
    m_transactionDepth = 0;
    m_batch = BatchSnapshot();
    m_batchChanged = false;
}

void EditorDocument::beginEdit(int layerIndex) {
    if (m_editOpen) commitEdit(QStringLiteral("Edit"));
    if (layerIndex < 0 || layerIndex >= m_stack.count()) return;
    m_editOpen = true;
    m_editBefore.clear();
    m_editDirty.clear();
    m_editBefore.insert(layerIndex, m_stack.layerAt(layerIndex).image);
}

void EditorDocument::markDirty(int layer, const QRect& rect) {
    if (!m_editOpen || layer < 0 || layer >= m_stack.count()) return;
    const QRect r = alignedClampedRect(rect, m_stack.size());
    if (r.isEmpty()) return;
    m_editDirty[layer] = m_editDirty.value(layer).united(r);
}

void EditorDocument::commitEdit(const QString& text) {
    if (!m_editOpen) return;
    m_editOpen = false;
    QVector<Commands::PaintPatch> patches;
    for (auto it = m_editBefore.constBegin(); it != m_editBefore.constEnd(); ++it) {
        const int layer = it.key();
        if (layer < 0 || layer >= m_stack.count()) continue;
        const QRect d = m_editDirty.value(layer);
        if (d.isEmpty()) continue;
        const QImage beforeR = it.value().copy(d);
        const QImage afterR = m_stack.layerAt(layer).image.copy(d);
        if (beforeR == afterR) continue;
        Commands::PaintPatch patch;
        patch.layer = layer;
        patch.pos = d.topLeft();
        patch.before = beforeR;
        patch.after = afterR;
        patches.append(patch);
    }
    m_editBefore.clear();
    m_editDirty.clear();
    if (patches.isEmpty()) return;
    if (m_transactionDepth == 0)
        m_undo.push(Commands::makePaint(&m_stack, patches, text));
    else
        m_batchChanged = true;
}

void EditorDocument::revertEdit() {
    if (!m_editOpen) return;
    m_editOpen = false;
    for (auto it = m_editBefore.constBegin(); it != m_editBefore.constEnd(); ++it) {
        if (it.key() >= 0 && it.key() < m_stack.count())
            m_stack.layerAt(it.key()).image = it.value();
    }
    m_editBefore.clear();
    m_editDirty.clear();
}

bool EditorDocument::mutateLayers(const QString& text,
                                  const std::function<bool(QString&)>& mutate,
                                  QString& error) {
    const QList<Layer> before = m_stack.layers();
    const int beforeActive = m_stack.activeIndex();
    if (!mutate(error)) {
        m_stack.replaceAll(before, beforeActive);
        return false;
    }
    if (m_transactionDepth == 0)
        m_undo.push(Commands::makeLayerList(&m_stack, before, beforeActive, text));
    else
        m_batchChanged = true;
    return true;
}

bool EditorDocument::resolveLayer(int requested, bool requireDrawable, int& out,
                                  QString& error) const {
    if (m_stack.count() == 0) {
        error = QStringLiteral("The document has no layers.");
        return false;
    }
    int index = requested;
    if (index < 0) {
        index = m_stack.activeIndex();
        if (requireDrawable && !m_stack.isDrawable(index))
            index = m_stack.drawableIndex();
    }
    if (index < 0 || index >= m_stack.count()) {
        error = QStringLiteral("Layer index out of range: %1").arg(requested);
        return false;
    }
    if (requireDrawable && !m_stack.isDrawable(index)) {
        error = QStringLiteral("Layer %1 is not drawable.").arg(index);
        return false;
    }
    out = index;
    return true;
}

void EditorDocument::eraseRegion(int layer, const QRect& rect) {
    QPainter p(&m_stack.layerAt(layer).image);
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.fillRect(rect.intersected(imageRect()), Qt::transparent);
}

bool EditorDocument::addLayer(const QString& name, int index, const QImage& image,
                              QString& error) {
    Layer layer;
    layer.name = m_stack.nextName(name.isEmpty() ? QStringLiteral("Layer") : name);
    if (image.isNull()) {
        layer.image = QImage(m_stack.size(), QImage::Format_ARGB32_Premultiplied);
        layer.image.fill(Qt::transparent);
    } else {
        layer.image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    int at = -1;
    return mutateLayers(QStringLiteral("Add layer"), [&](QString& err) {
        if (index < 0 || index > m_stack.count()) {
            const LayerStack::NewEntrySpot spot = m_stack.newEntrySpot(
                NewLayerPlacement::AboveSelected, m_stack.activeIndex(), false);
            if (index >= 0 && index != m_stack.count()) {
                err = QStringLiteral("Layer index out of range: %1").arg(index);
                return false;
            }
            at = m_stack.addLayer(spot, layer);
        } else {
            at = m_stack.addLayer(index, layer);
        }
        if (at < 0) {
            err = QStringLiteral("Could not add layer.");
            return false;
        }
        m_stack.setActiveIndex(at);
        return true;
    }, error);
}

bool EditorDocument::addFolder(const QString& name, int index, bool folded, QString& error) {
    Layer folder;
    folder.name = m_stack.nextName(name.isEmpty() ? QStringLiteral("Group") : name);
    folder.isFolder = true;
    folder.folded = folded;
    int at = -1;
    return mutateLayers(QStringLiteral("Add group"), [&](QString& err) {
        if (index < 0) {
            const LayerStack::NewEntrySpot spot = m_stack.newEntrySpot(
                NewLayerPlacement::AboveSelected, m_stack.activeIndex(), false);
            at = m_stack.addLayer(spot, folder);
        } else if (index <= m_stack.count()) {
            at = m_stack.addLayer(index, folder);
        } else {
            err = QStringLiteral("Layer index out of range: %1").arg(index);
            return false;
        }
        if (at < 0) {
            err = QStringLiteral("Could not add group.");
            return false;
        }
        m_stack.setActiveIndex(at);
        return true;
    }, error);
}

bool EditorDocument::removeLayers(const QList<int>& indices, QString& error) {
    if (indices.isEmpty()) {
        error = QStringLiteral("At least one layer index is required.");
        return false;
    }
    if (!m_stack.canRemoveAny(indices)) {
        error = QStringLiteral("That layer selection cannot be removed.");
        return false;
    }
    if (!mutateLayers(QStringLiteral("Remove layers"), [&](QString& err) {
            if (!m_stack.removeSpans(indices)) {
                err = QStringLiteral("Could not remove the selected layers.");
                return false;
            }
            return true;
        }, error))
        return false;
    clearSelection();
    return true;
}

bool EditorDocument::duplicateLayer(int index, QString& error) {
    if (index < 0 || index >= m_stack.count() ||
        m_stack.layerAt(index).isBackground) {
        error = QStringLiteral("Layer index out of range or not duplicable.");
        return false;
    }
    return mutateLayers(QStringLiteral("Duplicate layer"), [&](QString& err) {
        Layer copy = m_stack.layerAt(index);
        copy.name = m_stack.nextName(copy.name);
        if (copy.isFolder) {
            copy.childCount = 0;
            copy.folded = false;
            copy.image = QImage();
        }
        const int at = m_stack.addLayer(index, copy);
        if (at < 0) {
            err = QStringLiteral("Could not duplicate the layer.");
            return false;
        }
        m_stack.setActiveIndex(at);
        return true;
    }, error);
}

bool EditorDocument::copyLayers(const QList<int>& indices, bool cut, QString& error) {
    const QList<QList<int>> runs = m_stack.resolveSelection(indices);
    if (runs.isEmpty()) {
        error = QStringLiteral("No layers selected to copy.");
        return false;
    }
    m_layerClipboard.clear();
    for (const QList<int>& run : runs) {
        for (int index : run) {
            const Layer& l = m_stack.layerAt(index);
            if (!l.isBackground && !l.isFolder)
                m_layerClipboard.append(l);
        }
    }
    if (m_layerClipboard.isEmpty()) {
        error = QStringLiteral("Only paintable layers can be copied.");
        return false;
    }
    if (cut) {
        if (!removeLayers(indices, error))
            return false;
    }
    return true;
}

bool EditorDocument::pasteLayers(bool above, int anchor, QString& error) {
    if (m_layerClipboard.isEmpty()) {
        error = QStringLiteral("The layer clipboard is empty.");
        return false;
    }
    int atAnchor = anchor;
    if (atAnchor < 0) atAnchor = m_stack.activeIndex();
    if (atAnchor < 0 || atAnchor >= m_stack.count()) {
        error = QStringLiteral("Layer anchor out of range.");
        return false;
    }
    const int at = above ? atAnchor : atAnchor + 1;
    return mutateLayers(above ? QStringLiteral("Paste layers above")
                              : QStringLiteral("Paste layers below"),
                        [&](QString& err) {
        int first = -1;
        for (int k = 0; k < m_layerClipboard.size(); ++k) {
            Layer copy = m_layerClipboard.at(k);
            copy.isBackground = false;
            copy.isFolder = false;
            copy.childCount = 0;
            copy.name = m_stack.nextName(copy.name);
            const int at2 = qBound(0, at + k, m_stack.count());
            const int placed = m_stack.addLayer(at2, copy);
            if (placed < 0) {
                err = QStringLiteral("Could not paste layer.");
                return false;
            }
            if (first < 0) first = placed;
        }
        if (first >= 0) m_stack.setActiveIndex(first);
        return true;
    }, error);
}

bool EditorDocument::renameLayer(int index, const QString& name, QString& error) {
    if (index < 0 || index >= m_stack.count() || m_stack.layerAt(index).isBackground) {
        error = QStringLiteral("Layer index out of range or not renameable.");
        return false;
    }
    if (name.trimmed().isEmpty()) {
        error = QStringLiteral("Layer name cannot be empty.");
        return false;
    }
    return mutateLayers(QStringLiteral("Rename layer"), [&](QString& err) {
        Q_UNUSED(err);
        m_stack.renameLayer(index, name);
        return true;
    }, error);
}

bool EditorDocument::setLayerVisible(int index, bool visible, QString& error) {
    if (index < 0 || index >= m_stack.count()) {
        error = QStringLiteral("Layer index out of range.");
        return false;
    }
    return mutateLayers(visible ? QStringLiteral("Show layer") : QStringLiteral("Hide layer"),
                        [&](QString& err) {
        Q_UNUSED(err);
        m_stack.setLayerVisible(index, visible);
        return true;
    }, error);
}

bool EditorDocument::setLayerFolded(int index, bool folded, QString& error) {
    if (!m_stack.isFolder(index)) {
        error = QStringLiteral("Layer %1 is not a folder.").arg(index);
        return false;
    }
    return mutateLayers(QStringLiteral("Fold group"), [&](QString& err) {
        Q_UNUSED(err);
        m_stack.setFolded(index, folded);
        return true;
    }, error);
}

bool EditorDocument::setActiveLayer(int index, QString& error) {
    if (index < 0 || index >= m_stack.count()) {
        error = QStringLiteral("Layer index out of range.");
        return false;
    }
    m_stack.setActiveIndex(index);
    return true;
}

bool EditorDocument::moveLayer(int from, int count, int to, bool intoFolder,
                               QString& error) {
    if (from < 0 || from >= m_stack.count()) {
        error = QStringLiteral("Layer index out of range.");
        return false;
    }
    if (count <= 0) count = m_stack.spanOf(from).size();
    if (!m_stack.canMoveSpan(from, count, to, intoFolder)) {
        error = QStringLiteral("A layer cannot be moved there.");
        return false;
    }
    return mutateLayers(intoFolder ? QStringLiteral("Move into group")
                                   : QStringLiteral("Move layer"),
                        [&](QString& err) {
        const int landed = m_stack.moveSpan(from, count, to, intoFolder);
        if (landed < 0) {
            err = QStringLiteral("A layer cannot be moved there.");
            return false;
        }
        m_stack.setActiveIndex(landed);
        return true;
    }, error);
}

bool EditorDocument::groupLayers(const QList<int>& indices, bool folded, QString& error) {
    if (indices.isEmpty()) {
        error = QStringLiteral("At least one layer index is required.");
        return false;
    }
    return mutateLayers(QStringLiteral("Group layers"), [&](QString& err) {
        const int at = m_stack.groupInto(indices, folded);
        if (at < 0) {
            err = QStringLiteral("That layer selection cannot be grouped.");
            return false;
        }
        m_stack.setActiveIndex(at);
        return true;
    }, error);
}

bool EditorDocument::ungroupLayer(int index, QString& error) {
    if (!m_stack.isFolder(index)) {
        error = QStringLiteral("Layer %1 is not a folder.").arg(index);
        return false;
    }
    return mutateLayers(QStringLiteral("Ungroup"), [&](QString& err) {
        if (!m_stack.ungroup(index)) {
            err = QStringLiteral("Could not ungroup that folder.");
            return false;
        }
        return true;
    }, error);
}

bool EditorDocument::mergeDown(int index, QString& error) {
    if (index < 0 || index >= m_stack.count() ||
        !m_stack.canMergeDown(index)) {
        error = QStringLiteral("That layer cannot be merged down.");
        return false;
    }
    return mutateLayers(QStringLiteral("Merge down"), [&](QString& err) {
        if (m_stack.mergeDown(index) < 0) {
            err = QStringLiteral("That layer cannot be merged down.");
            return false;
        }
        return true;
    }, error);
}

bool EditorDocument::mergeSelected(const QList<int>& indices, QString& error) {
    if (!m_stack.canMergeSelection(indices)) {
        error = QStringLiteral("Those layers cannot be merged.");
        return false;
    }
    return mutateLayers(QStringLiteral("Merge layers"), [&](QString& err) {
        if (m_stack.mergeSelected(indices) < 0) {
            err = QStringLiteral("Those layers cannot be merged.");
            return false;
        }
        return true;
    }, error);
}

bool EditorDocument::setBackgroundColor(const QColor& color, QString& error) {
    if (!color.isValid()) {
        error = QStringLiteral("Invalid color.");
        return false;
    }
    const int bg = m_stack.backgroundIndex();
    if (bg < 0) {
        error = QStringLiteral("The document has no background layer.");
        return false;
    }
    return mutateLayers(QStringLiteral("Set background color"), [&](QString& err) {
        Q_UNUSED(err);
        m_stack.setBackgroundColor(bg, color);
        return true;
    }, error);
}

bool EditorDocument::drawStroke(const QVector<QPointF>& points, ToolId tool,
                                BrushStyle style, int width, const QColor& color,
                                int layer, QString& error) {
    if (points.isEmpty()) {
        error = QStringLiteral("At least one point is required.");
        return false;
    }
    if (!color.isValid()) {
        error = QStringLiteral("Invalid color.");
        return false;
    }
    if (tool != ToolId::Pencil && tool != ToolId::Brush && tool != ToolId::Eraser) {
        error = QStringLiteral("Stroke tool must be pencil, brush, or eraser.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(layer, true, target, error))
        return false;
    const QString label = tool == ToolId::Pencil ? QStringLiteral("Pencil")
                        : tool == ToolId::Eraser ? QStringLiteral("Eraser")
                                                 : QStringLiteral("Brush");
    beginEdit(target);
    const QRect dirty = RasterOps::drawStroke(m_stack.layerAt(target).image, points,
                                              tool, style, width, color);
    if (dirty.isEmpty()) {
        revertEdit();
        return true;
    }
    markDirty(target, dirty);
    commitEdit(label);
    return true;
}

bool EditorDocument::fillAt(const QPointF& point, const QColor& color, int tolerance,
                            int layer, QString& error) {
    if (!color.isValid()) {
        error = QStringLiteral("Invalid color.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(layer, true, target, error))
        return false;
    const QPoint seed = point.toPoint();
    if (!imageRect().contains(seed)) {
        error = QStringLiteral("Fill point is outside the canvas.");
        return false;
    }
    beginEdit(target);
    QImage& img = m_stack.layerAt(target).image;
    if (Draw::floodFill(img, seed, color, qBound(0, tolerance, 255))) {
        markDirty(target, imageRect());
        commitEdit(QStringLiteral("Fill"));
    } else {
        revertEdit();
    }
    return true;
}

bool EditorDocument::drawShape(const RasterOps::ShapeSpec& spec, int layer,
                               QString& error) {
    if (spec.shape < ToolId::ShapeLine || spec.shape > ToolId::ShapePointingArrow) {
        error = QStringLiteral("Not a shape tool.");
        return false;
    }
    RasterOps::ShapeSpec s = spec;
    if (s.rect.isNull() && (s.from != QPointF() || s.to != QPointF()))
        s.rect = QRectF(s.from, s.to).normalized();
    if (s.shape == ToolId::ShapeCurve) {
        if (s.from.isNull() && s.to.isNull() && !s.rect.isNull()) {
            s.from = s.rect.topLeft();
            s.to = s.rect.bottomRight();
        }
        if (s.from == s.to) {
            error = QStringLiteral("Curve requires distinct from and to points.");
            return false;
        }
    } else if (s.rect.isNull()) {
        error = QStringLiteral("Shape requires a rect or from/to points.");
        return false;
    }
    if (s.shape == ToolId::ShapePointingArrow && s.from.isNull() && s.to.isNull()) {
        s.from = s.rect.topLeft();
        s.to = s.rect.bottomRight();
    }
    if (!s.penColor.isValid()) s.penColor = m_primary;
    if (!s.fillColor.isValid()) s.fillColor = m_secondary;
    if (s.penWidth <= 0) s.penWidth = m_brushSize;
    int target = -1;
    if (!resolveLayer(layer, true, target, error))
        return false;
    beginEdit(target);
    const QRect dirty = RasterOps::drawShape(m_stack.layerAt(target).image, s);
    if (dirty.isEmpty()) {
        revertEdit();
        return true;
    }
    markDirty(target, dirty);
    commitEdit(ShapeKit::shapeName(s.shape));
    return true;
}

bool EditorDocument::drawText(const RasterOps::TextSpec& spec, int layer,
                              QString& error) {
    if (spec.text.isEmpty()) {
        error = QStringLiteral("Text cannot be empty.");
        return false;
    }
    if (spec.rect.isEmpty()) {
        error = QStringLiteral("Text requires a non-empty rect.");
        return false;
    }
    if (!spec.color.isValid()) {
        error = QStringLiteral("Invalid text color.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(layer, true, target, error))
        return false;
    beginEdit(target);
    const QRect dirty = RasterOps::drawText(m_stack.layerAt(target).image, spec);
    if (dirty.isEmpty()) {
        revertEdit();
        return true;
    }
    markDirty(target, dirty);
    commitEdit(QStringLiteral("Text"));
    return true;
}

bool EditorDocument::pickColor(const QPointF& point, QColor& color, QString& error) {
    const QImage comp = m_stack.composite();
    if (comp.isNull()) {
        error = QStringLiteral("The document is empty.");
        return false;
    }
    const QPoint pt = point.toPoint();
    if (!comp.rect().contains(pt)) {
        error = QStringLiteral("Point is outside the canvas.");
        return false;
    }
    color = comp.pixelColor(pt);
    if (color.alpha() < 255) {
        const qreal a = color.alphaF();
        color.setRedF(color.redF() + (1.0 - a));
        color.setGreenF(color.greenF() + (1.0 - a));
        color.setBlueF(color.blueF() + (1.0 - a));
        color.setAlpha(255);
    }
    return true;
}

bool EditorDocument::copySelectionImage(QImage& out, QString& error) {
    if (!m_hasSelection) {
        error = QStringLiteral("There is no active selection.");
        return false;
    }
    const QRect sel = selectionPixelRect();
    if (sel.isEmpty()) {
        error = QStringLiteral("The active selection is empty.");
        return false;
    }
    const QImage comp = m_stack.composite();
    out = comp.copy(sel);
    if (m_selectionIsPolygon)
        SelectionShape::maskImage(out, m_selectionPath, sel.topLeft());
    m_imageClipboard = out;
    return true;
}

bool EditorDocument::cutSelection(QString& error) {
    QImage copied;
    if (!copySelectionImage(copied, error))
        return false;
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    const QRect sel = selectionPixelRect();
    beginEdit(target);
    if (m_selectionIsPolygon)
        SelectionShape::erase(m_stack.layerAt(target).image, m_selectionPath);
    else
        eraseRegion(target, sel);
    markDirty(target, sel);
    commitEdit(QStringLiteral("Cut selection"));
    return true;
}

bool EditorDocument::deleteSelection(QString& error) {
    if (!m_hasSelection) {
        error = QStringLiteral("There is no active selection.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    const QRect sel = selectionPixelRect();
    beginEdit(target);
    if (m_selectionIsPolygon)
        SelectionShape::erase(m_stack.layerAt(target).image, m_selectionPath);
    else
        eraseRegion(target, sel);
    markDirty(target, sel);
    commitEdit(QStringLiteral("Delete selection"));
    return true;
}

bool EditorDocument::fillSelection(const QColor& color, QString& error) {
    if (!color.isValid()) {
        error = QStringLiteral("Invalid color.");
        return false;
    }
    if (!m_hasSelection) {
        error = QStringLiteral("There is no active selection.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    const QRect sel = selectionPixelRect();
    beginEdit(target);
    if (m_selectionIsPolygon) {
        SelectionShape::fill(m_stack.layerAt(target).image, m_selectionPath, color);
    } else {
        QPainter p(&m_stack.layerAt(target).image);
        p.fillRect(sel, color);
        p.end();
    }
    markDirty(target, sel);
    commitEdit(QStringLiteral("Fill selection"));
    return true;
}

bool EditorDocument::moveSelection(const QPointF& delta, QString& error) {
    if (!m_hasSelection) {
        error = QStringLiteral("There is no active selection.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    const QRect sel = selectionPixelRect();
    if (sel.isEmpty()) {
        error = QStringLiteral("The active selection is empty.");
        return false;
    }
    const QPoint offset = delta.toPoint();
    if (offset.isNull()) return true;
    QImage& img = m_stack.layerAt(target).image;
    QImage piece = img.copy(sel);
    if (m_selectionIsPolygon)
        SelectionShape::maskImage(piece, m_selectionPath, sel.topLeft());
    const QPoint destPos = sel.topLeft() + offset;
    const QPainterPath movedPath = m_selectionPath.translated(offset);
    beginEdit(target);
    if (m_selectionIsPolygon)
        SelectionShape::erase(img, m_selectionPath);
    else
        eraseRegion(target, sel);
    Draw::blit(img, piece, destPos);
    markDirty(target, sel.united(QRect(destPos, piece.size())));
    commitEdit(QStringLiteral("Move selection"));
    assignSelectionPath(movedPath, m_selectionIsPolygon);
    return true;
}

bool EditorDocument::transformSelection(const QSize& targetSize, int rotateDegrees,
                                        const QString& flip, bool invert,
                                        QString& error) {
    if (!m_hasSelection) {
        error = QStringLiteral("There is no active selection.");
        return false;
    }
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    const QRect sel = selectionPixelRect();
    if (sel.isEmpty()) {
        error = QStringLiteral("The active selection is empty.");
        return false;
    }
    const QString flipMode = flip.trimmed().toLower();
    if (!flipMode.isEmpty() && flipMode != QLatin1String("horizontal") &&
        flipMode != QLatin1String("vertical")) {
        error = QStringLiteral("flip must be 'horizontal' or 'vertical'.");
        return false;
    }
    if (targetSize.width() < 0 || targetSize.height() < 0) {
        error = QStringLiteral("Target size must be non-negative.");
        return false;
    }
    if ((targetSize.width() == 0) != (targetSize.height() == 0)) {
        error = QStringLiteral("Both target width and height are required.");
        return false;
    }
    QImage& img = m_stack.layerAt(target).image;
    QImage piece = img.copy(sel);
    if (m_selectionIsPolygon)
        SelectionShape::maskImage(piece, m_selectionPath, sel.topLeft());
    const QPointF center = QRectF(sel).center();
    QTransform pathTransform;
    pathTransform.translate(center.x(), center.y());
    if (flipMode == QLatin1String("horizontal"))
        pathTransform.scale(-1.0, 1.0);
    else if (flipMode == QLatin1String("vertical"))
        pathTransform.scale(1.0, -1.0);
    if (rotateDegrees != 0)
        pathTransform.rotate(rotateDegrees);
    if (!targetSize.isEmpty() && targetSize != piece.size())
        pathTransform.scale(qreal(targetSize.width()) / qreal(piece.width()),
                            qreal(targetSize.height()) / qreal(piece.height()));
    pathTransform.translate(-center.x(), -center.y());
    if (!targetSize.isEmpty() && targetSize != piece.size())
        piece = piece.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (rotateDegrees != 0)
        piece = Draw::rotateImage(piece, rotateDegrees);
    if (flipMode == QLatin1String("horizontal"))
        piece = Draw::flipImage(piece, Qt::Horizontal);
    else if (flipMode == QLatin1String("vertical"))
        piece = Draw::flipImage(piece, Qt::Vertical);
    if (invert)
        piece = Draw::invertImage(piece);
    const QPainterPath transformedPath = pathTransform.map(m_selectionPath);
    const QPointF pos = center - QPointF(piece.width(), piece.height()) / 2.0;
    const QPoint dest = pos.toPoint();
    beginEdit(target);
    if (m_selectionIsPolygon)
        SelectionShape::erase(img, m_selectionPath);
    else
        eraseRegion(target, sel);
    Draw::blit(img, piece, dest);
    markDirty(target, sel.united(QRect(dest, piece.size())));
    commitEdit(QStringLiteral("Transform selection"));
    assignSelectionPath(transformedPath, m_selectionIsPolygon);
    return true;
}

bool EditorDocument::pasteImage(const QImage& image, const QPointF& at, bool newLayer,
                                QString& error) {
    if (image.isNull()) {
        error = QStringLiteral("Image is empty.");
        return false;
    }
    const QImage src = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QPoint pos = at.toPoint();
    if (newLayer) {
        const bool ownBatch = m_transactionDepth == 0;
        if (ownBatch) {
            if (!beginBatch(error))
                return false;
        }
        const QSize doc = m_stack.size();
        const QSize want(qMax(doc.width(), qMax(0, pos.x()) + src.width()),
                         qMax(doc.height(), qMax(0, pos.y()) + src.height()));
        if (want != doc && !resizeCanvas(want, 0, 0, error)) {
            if (ownBatch) rollbackBatch();
            return false;
        }
        const QSize current = m_stack.size();
        QImage layerImage(current, QImage::Format_ARGB32_Premultiplied);
        layerImage.fill(Qt::transparent);
        Draw::blit(layerImage, src, pos);
        if (!addLayer(QStringLiteral("Layer"), -1, layerImage, error)) {
            if (ownBatch) rollbackBatch();
            return false;
        }
        if (ownBatch) {
            if (!commitBatch(QStringLiteral("Place image"), error)) {
                rollbackBatch();
                return false;
            }
        }
        setSelection(QRectF(QPointF(pos), QSizeF(src.size())));
        return true;
    }
    int target = -1;
    if (!resolveLayer(-1, true, target, error))
        return false;
    beginEdit(target);
    Draw::blit(m_stack.layerAt(target).image, src, pos);
    markDirty(target, QRect(pos, src.size()));
    commitEdit(QStringLiteral("Paste image"));
    setSelection(QRectF(QPointF(pos), QSizeF(src.size())));
    return true;
}

bool EditorDocument::pasteClipboard(const QPointF& at, bool newLayer, QString& error) {
    if (m_imageClipboard.isNull()) {
        error = QStringLiteral("The image clipboard is empty.");
        return false;
    }
    return pasteImage(m_imageClipboard, at, newLayer, error);
}

bool EditorDocument::cropCanvas(const QRectF& rect, QString& error) {
    const QRect r = rect.normalized().toAlignedRect().intersected(imageRect());
    if (r.width() < 1 || r.height() < 1) {
        error = QStringLiteral("Crop rectangle is empty or outside the canvas.");
        return false;
    }
    if (r == imageRect()) {
        clearSelection();
        return true;
    }
    clearSelection();
    return mutateLayers(QStringLiteral("Crop"), [&](QString& err) {
        QList<Layer> after;
        for (int i = 0; i < m_stack.count(); ++i) {
            Layer l = m_stack.layerAt(i);
            if (!l.isBackground)
                l.image = l.image.copy(r);
            after.append(l);
        }
        Q_UNUSED(err);
        m_stack.replaceAll(after, m_stack.activeIndex());
        return true;
    }, error);
}

bool EditorDocument::resizeCanvas(const QSize& size, int offsetX, int offsetY,
                                  QString& error) {
    if (size.width() < 1 || size.height() < 1 ||
        size.width() > 100000 || size.height() > 100000) {
        error = QStringLiteral("Invalid canvas size.");
        return false;
    }
    if (size == m_stack.size() && offsetX == 0 && offsetY == 0)
        return true;
    clearSelection();
    return mutateLayers(QStringLiteral("Resize canvas"), [&](QString& err) {
        QList<Layer> after;
        for (int i = 0; i < m_stack.count(); ++i) {
            Layer l = m_stack.layerAt(i);
            if (!l.isBackground && !l.isFolder) {
                QImage out(size, QImage::Format_ARGB32_Premultiplied);
                out.fill(Qt::transparent);
                QPainter p(&out);
                p.drawImage(-offsetX, -offsetY, l.image);
                p.end();
                l.image = out;
            }
            after.append(l);
        }
        Q_UNUSED(err);
        m_stack.replaceAll(after, m_stack.activeIndex());
        return true;
    }, error);
}

bool EditorDocument::rotateCanvas(qreal degrees, QString& error) {
    if (degrees == 0.0) return true;
    clearSelection();
    return mutateLayers(QStringLiteral("Rotate canvas"), [&](QString& err) {
        QList<Layer> after;
        for (int i = 0; i < m_stack.count(); ++i) {
            Layer l = m_stack.layerAt(i);
            if (!l.isBackground && !l.isFolder)
                l.image = Draw::rotateImage(l.image, degrees);
            after.append(l);
        }
        Q_UNUSED(err);
        m_stack.replaceAll(after, m_stack.activeIndex());
        return true;
    }, error);
}

bool EditorDocument::flipCanvas(const QString& orientation, QString& error) {
    const QString mode = orientation.trimmed().toLower();
    Qt::Orientation dir;
    if (mode == QLatin1String("horizontal")) dir = Qt::Horizontal;
    else if (mode == QLatin1String("vertical")) dir = Qt::Vertical;
    else {
        error = QStringLiteral("orientation must be 'horizontal' or 'vertical'.");
        return false;
    }
    clearSelection();
    const QString label = dir == Qt::Horizontal ? QStringLiteral("Flip horizontal")
                                                : QStringLiteral("Flip vertical");
    return mutateLayers(label, [&](QString& err) {
        QList<Layer> after;
        for (int i = 0; i < m_stack.count(); ++i) {
            Layer l = m_stack.layerAt(i);
            if (!l.isBackground && !l.isFolder)
                l.image = Draw::flipImage(l.image, dir);
            after.append(l);
        }
        Q_UNUSED(err);
        m_stack.replaceAll(after, m_stack.activeIndex());
        return true;
    }, error);
}

bool EditorDocument::invertCanvas(QString& error) {
    clearSelection();
    return mutateLayers(QStringLiteral("Invert colors"), [&](QString& err) {
        QList<Layer> after;
        for (int i = 0; i < m_stack.count(); ++i) {
            Layer l = m_stack.layerAt(i);
            if (l.isBackground) {
                const QColor c = l.backgroundColor;
                l.backgroundColor = QColor(255 - c.red(), 255 - c.green(),
                                           255 - c.blue(), c.alpha());
            } else if (!l.isFolder) {
                l.image = Draw::invertImage(l.image);
            }
            after.append(l);
        }
        Q_UNUSED(err);
        m_stack.replaceAll(after, m_stack.activeIndex());
        return true;
    }, error);
}
