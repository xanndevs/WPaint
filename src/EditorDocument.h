#pragma once

#include "LayerStack.h"
#include "RasterOps.h"
#include "ToolTypes.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QUndoStack>
#include <functional>

class EditorDocument {
public:
    EditorDocument();

    void setId(const QString& id) { m_id = id; }
    QString id() const { return m_id; }
    QString path() const { return m_path; }
    bool isDirty() const { return !m_undo.isClean(); }

    LayerStack& stack() { return m_stack; }
    const LayerStack& stack() const { return m_stack; }
    QUndoStack& undoStack() { return m_undo; }
    const QUndoStack& undoStack() const { return m_undo; }

    QColor primary() const { return m_primary; }
    QColor secondary() const { return m_secondary; }
    void setColors(const QColor& primary, const QColor& secondary);
    int brushSize() const { return m_brushSize; }
    void setBrushSize(int size);
    BrushStyle brushStyle() const { return m_brushStyle; }
    void setBrushStyle(BrushStyle style) { m_brushStyle = style; }
    ShapeStyle shapeStyle() const { return m_shapeStyle; }
    void setShapeStyle(ShapeStyle style) { m_shapeStyle = style; }

    bool hasSelection() const { return m_hasSelection; }
    QRectF selection() const { return m_selection; }
    const QPainterPath& selectionPath() const { return m_selectionPath; }
    bool selectionIsPolygon() const { return m_selectionIsPolygon; }
    QRect selectionPixelRect() const;
    void setSelection(const QRectF& rect);
    void setSelectionPolygon(const QVector<QPointF>& points);
    void clearSelection();

    bool createNew(const QSize& size, const QColor& background, QString& error);
    bool openFile(const QString& path, bool hideBackground, QString& error);
    bool saveAs(const QString& path, bool overwrite, QString& error);
    bool exportImage(const QString& path, bool overwrite, QString& error);
    QImage composite() const;
    QImage renderPreview(int maxWidth, int maxHeight, int layerIndex) const;

    QJsonObject state() const;
    QJsonArray layersState() const;
    QJsonObject layerState(int index) const;

    bool undo(int steps, QString& error);
    bool redo(int steps, QString& error);
    bool beginBatch(QString& error);
    bool commitBatch(const QString& label, QString& error);
    void rollbackBatch();
    bool inBatch() const { return m_transactionDepth > 0; }

    bool addLayer(const QString& name, int index, const QImage& image, QString& error);
    bool addFolder(const QString& name, int index, bool folded, QString& error);
    bool removeLayers(const QList<int>& indices, QString& error);
    bool duplicateLayer(int index, QString& error);
    bool copyLayers(const QList<int>& indices, bool cut, QString& error);
    bool pasteLayers(bool above, int anchor, QString& error);
    bool renameLayer(int index, const QString& name, QString& error);
    bool setLayerVisible(int index, bool visible, QString& error);
    bool setLayerFolded(int index, bool folded, QString& error);
    bool setActiveLayer(int index, QString& error);
    bool moveLayer(int from, int count, int to, bool intoFolder, QString& error);
    bool groupLayers(const QList<int>& indices, bool folded, QString& error);
    bool ungroupLayer(int index, QString& error);
    bool mergeDown(int index, QString& error);
    bool mergeSelected(const QList<int>& indices, QString& error);
    bool setBackgroundColor(const QColor& color, QString& error);

    bool drawStroke(const QVector<QPointF>& points, ToolId tool, BrushStyle style,
                    int width, const QColor& color, int layer, QString& error);
    bool fillAt(const QPointF& point, const QColor& color, int tolerance, int layer,
                QString& error);
    bool drawShape(const RasterOps::ShapeSpec& spec, int layer, QString& error);
    bool drawText(const RasterOps::TextSpec& spec, int layer, QString& error);
    bool pickColor(const QPointF& point, QColor& color, QString& error);

    bool copySelectionImage(QImage& out, QString& error);
    bool cutSelection(QString& error);
    bool deleteSelection(QString& error);
    bool fillSelection(const QColor& color, QString& error);
    bool moveSelection(const QPointF& delta, QString& error);
    bool transformSelection(const QSize& targetSize, int rotateDegrees,
                            const QString& flip, bool invert, QString& error);
    bool pasteImage(const QImage& image, const QPointF& at, bool newLayer,
                    QString& error);
    bool pasteClipboard(const QPointF& at, bool newLayer, QString& error);

    bool cropCanvas(const QRectF& rect, QString& error);
    bool resizeCanvas(const QSize& size, int offsetX, int offsetY, QString& error);
    bool rotateCanvas(qreal degrees, QString& error);
    bool flipCanvas(const QString& orientation, QString& error);
    bool invertCanvas(QString& error);

private:
    struct BatchSnapshot {
        QList<Layer> layers;
        int active = 0;
        bool hasSelection = false;
        QRectF selection;
        QPainterPath selectionPath;
        bool selectionIsPolygon = false;
        QImage imageClipboard;
        QList<Layer> layerClipboard;
        bool valid = false;
    };

    void beginEdit(int layerIndex);
    void markDirty(int layer, const QRect& rect);
    void commitEdit(const QString& text);
    void revertEdit();
    bool mutateLayers(const QString& text, const std::function<bool(QString&)>& mutate,
                      QString& error);
    bool resolveLayer(int requested, bool requireDrawable, int& out, QString& error) const;
    void assignSelectionPath(const QPainterPath& path, bool polygon);
    void eraseRegion(int layer, const QRect& rect);
    QRect imageRect() const { return QRect(QPoint(0, 0), m_stack.size()); }

    QString m_id;
    QString m_path;
    LayerStack m_stack;
    QUndoStack m_undo;
    QColor m_primary = QColor(Qt::black);
    QColor m_secondary = QColor(Qt::white);
    int m_brushSize = 4;
    BrushStyle m_brushStyle = BrushStyle::Round;
    ShapeStyle m_shapeStyle = ShapeStyle::Outline;
    bool m_hasSelection = false;
    QRectF m_selection;
    QPainterPath m_selectionPath;
    bool m_selectionIsPolygon = false;
    QImage m_imageClipboard;
    QList<Layer> m_layerClipboard;

    bool m_editOpen = false;
    QHash<int, QImage> m_editBefore;
    QHash<int, QRect> m_editDirty;

    int m_transactionDepth = 0;
    bool m_batchChanged = false;
    BatchSnapshot m_batch;
};
