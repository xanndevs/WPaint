#include "Tool.h"

#include "CanvasView.h"
#include "DrawingUtils.h"
#include "LayerStack.h"
#include "Settings.h"
#include "Theme.h"

#include <QColorDialog>
#include <QFontComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSpinBox>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>
#include <cmath>

// =====================================================================
// ShapeKit
// =====================================================================

namespace ShapeKit {

// An n-gon mapped onto the drag rect exactly. Inscribing it in a circle of the
// shorter side (what this used to do) left it floating in the middle of a wide
// box and never touching the edges, so a pentagon ignored the area it was being
// drawn in while every other shape obeyed it. The vertices are laid out on a
// unit circle, then x and y are scaled independently so the polygon's own
// bounding box lands on the rect: the shape stretches with the drag instead of
// keeping a fixed aspect.
static QPolygonF regularPolygon(const QRectF& r, int sides, qreal rotationDeg) {
    QPolygonF unit;
    for (int i = 0; i < sides; ++i) {
        const qreal ang = qDegreesToRadians(rotationDeg + qreal(i) * 360.0 / sides - 90.0);
        unit << QPointF(std::cos(ang), std::sin(ang));
    }
    qreal minX = unit.first().x(), maxX = minX;
    qreal minY = unit.first().y(), maxY = minY;
    for (const QPointF& p : unit) {
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
    }
    const qreal sx = maxX - minX;
    const qreal sy = maxY - minY;
    QPolygonF pts;
    for (const QPointF& p : unit) {
        const qreal fx = sx > 0.0 ? (p.x() - minX) / sx : 0.5;
        const qreal fy = sy > 0.0 ? (p.y() - minY) / sy : 0.5;
        pts << QPointF(r.left() + fx * r.width(), r.top() + fy * r.height());
    }
    return pts;
}

// A pointing arrow is a straight shaft from the press point to the release
// point with a solid head on the far end; the tip is the release point. The
// head's width follows the stroke (a head narrower than its own shaft reads as
// a line running through a blob) and its length is capped by the shaft, so a
// short drag gives a small head rather than a back-turned one. `baseOut` is
// where the head starts, which is where the shaft has to stop.
static QPolygonF arrowHead(const QPointF& from, const QPointF& to, qreal width,
                           QPointF& baseOut) {
    QPolygonF pts;
    baseOut = to;
    const qreal dx = to.x() - from.x();
    const qreal dy = to.y() - from.y();
    const qreal len = std::hypot(dx, dy);
    if (len < 1e-6) return pts;
    const qreal ux = dx / len;
    const qreal uy = dy / len;
    // qMin rather than qBound: the ceiling is the shaft length, so the two are
    // not independent bounds and cannot be handed to qBound in that order.
    const qreal head = qMin(qMax(qreal(3.0) * width, qreal(6.0)), len * 0.75);
    const qreal half = qMax(qreal(1.4) * width, qreal(2.5));
    const QPointF base = to - QPointF(ux, uy) * head;
    const QPointF n(-uy, ux); // unit normal, one of the two head flanks
    baseOut = base;
    pts << base + n * half << to << base - n * half;
    return pts;
}

QPainterPath path(Shape shape, const QRectF& r, const QPainterPath& curve) {
    if (shape == Shape::ShapeCurve)
        return curve;
    QPainterPath p;
    const QPointF tl = r.topLeft();
    const QPointF br = r.bottomRight();
    const QPointF c = r.center();
    switch (shape) {
    case Shape::ShapeLine:
    case Shape::ShapePointingArrow:
        p.moveTo(tl);
        p.lineTo(br);
        break;
    case Shape::ShapeRect:
        p.addRect(r);
        break;
    case Shape::ShapeRounded:
        p.addRoundedRect(r, qMax(r.width(), 1.0) * 0.2, qMax(r.height(), 1.0) * 0.2);
        break;
    case Shape::ShapeEllipse:
        p.addEllipse(r);
        break;
    case Shape::ShapeTriangle: {
        QPolygonF pts;
        pts << QPointF(c.x(), tl.y()) << br << QPointF(tl.x(), br.y());
        p.addPolygon(pts);
        p.closeSubpath();
        break;
    }
    case Shape::ShapeRightTriangle: {
        QPolygonF pts;
        pts << tl << QPointF(br.x(), tl.y()) << QPointF(tl.x(), br.y());
        p.addPolygon(pts);
        p.closeSubpath();
        break;
    }
    case Shape::ShapeDiamond: {
        QPolygonF pts;
        pts << QPointF(c.x(), tl.y()) << QPointF(br.x(), c.y())
            << QPointF(c.x(), br.y()) << QPointF(tl.x(), c.y());
        p.addPolygon(pts);
        p.closeSubpath();
        break;
    }
    case Shape::ShapePentagon:
        p.addPolygon(regularPolygon(r, 5, 0));
        p.closeSubpath();
        break;
    case Shape::ShapeArrow: {
        const qreal w = r.width();
        const qreal h = r.height();
        const qreal tail = tl.x() + w * 0.62;
        const qreal th = qMax<qreal>(h * 0.28, 2.0);
        QPolygonF pts;
        pts << QPointF(tl.x(), c.y() - th / 2)
            << QPointF(tail, c.y() - th / 2)
            << QPointF(tail, tl.y())
            << QPointF(br.x(), c.y())
            << QPointF(tail, br.y())
            << QPointF(tail, c.y() + th / 2)
            << QPointF(tl.x(), c.y() + th / 2);
        p.addPolygon(pts);
        p.closeSubpath();
        break;
    }
    default:
        break;
    }
    return p;
}

void cubicControls(const QPointF& a, const QPointF& b,
                   const QPointF& p1, bool p1Valid,
                   const QPointF& p2, bool p2Valid,
                   QPointF& c1, QPointF& c2) {
    if (!p1Valid) { c1 = a; c2 = b; return; } // no anchor: keep the baseline straight
    if (!p2Valid) {
        // single bend through p1 at t = 0.5 with c2 pinned to the far end
        c1 = (8.0 * p1 - a - 4.0 * b) / 3.0;
        c2 = b;
        return;
    }
    // two bends: pass through p1 at t = 1/3 and p2 at t = 2/3
    c1 = 3.0 * p1 - 1.5 * p2 - (5.0 / 6.0) * a + (1.0 / 3.0) * b;
    c2 = (27.0 * p1 - 8.0 * a - b - 12.0 * c1) / 6.0;
}

void draw(QPainter& p, Shape shape, const QRectF& r, ShapeStyle style,
          const QPen& pen, const QBrush& brush, const QPainterPath& curve,
          const QPointF& from, const QPointF& to) {
    if (shape == Shape::ShapeLine || shape == Shape::ShapeCurve ||
        shape == Shape::ShapePointingArrow) {
        // Lines are always stroked (fill has no area). Use the explicit
        // endpoint path when supplied; it follows the cursor in every
        // quadrant, unlike the bounding-box diagonal.
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const QPainterPath fp = curve.isEmpty() ? path(shape, r, curve) : curve;
        if (shape == Shape::ShapePointingArrow) {
            // The head is a filled triangle in the shaft's own colour, drawn
            // over the stroke: stroking it instead would read as an open
            // chevron, which is what the toolbar icon for the block arrow
            // looks like, not a point.
            QPointF base;
            const QPolygonF head = arrowHead(from, to, pen.widthF(), base);
            if (head.isEmpty()) {
                p.drawPath(fp);
                return;
            }
            // The shaft stops where the head starts. Running it on to the tip
            // buried it under the head at thin widths -- invisible -- but at
            // thick ones the shaft was wider than the head and poked out past
            // both flanks, which is what made it look like a line struck
            // through a blob.
            p.drawLine(from, base);
            p.setPen(Qt::NoPen);
            p.setBrush(pen.color());
            p.drawPolygon(head);
            return;
        }
        p.drawPath(fp);
        return;
    }
    const QPainterPath path_ = path(shape, r, curve);
    switch (style) {
    case ShapeStyle::Outline:
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        break;
    case ShapeStyle::Fill:
        p.setPen(Qt::NoPen);
        p.setBrush(brush);
        break;
    case ShapeStyle::OutlineFill:
        p.setPen(pen);
        p.setBrush(brush);
        break;
    }
    p.drawPath(path_);
}

QString shapeName(Shape shape) {
    switch (shape) {
    case Shape::ShapeLine: return QObject::tr("Line");
    case Shape::ShapeCurve: return QObject::tr("Curve");
    case Shape::ShapeRect: return QObject::tr("Rectangle");
    case Shape::ShapeRounded: return QObject::tr("Rounded rectangle");
    case Shape::ShapeEllipse: return QObject::tr("Ellipse");
    case Shape::ShapeTriangle: return QObject::tr("Triangle");
    case Shape::ShapeRightTriangle: return QObject::tr("Right triangle");
    case Shape::ShapeDiamond: return QObject::tr("Diamond");
    case Shape::ShapePentagon: return QObject::tr("Pentagon");
    case Shape::ShapeArrow: return QObject::tr("Arrow");
    case Shape::ShapePointingArrow: return QObject::tr("Pointing arrow");
    default: return QObject::tr("Shape");
    }
}

} // namespace ShapeKit

// =====================================================================
// Stroke tool (pencil / brush / eraser)
// =====================================================================

class StrokeTool : public Tool {
public:
    enum Kind { Pencil, Brush, Eraser };
    StrokeTool(Kind k, ToolId id, const QString& name)
        : m_kind(k), m_id(id), m_name(name) {}

    ToolId id() const override { return m_id; }
    QString name() const override { return m_name; }
    bool supportsBrushSize() const override { return true; }
    Qt::CursorShape cursor() const override { return Qt::CrossCursor; }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton && ev->button() != Qt::RightButton) return;
        m_button = ev->button();
        m_last = c->toImage(ev->position());
        c->beginEdit(c->activeLayerIndex());
        paintAt(c, m_last, m_last);
    }

    void mouseMove(CanvasView* c, QMouseEvent* ev) override {
        const QPointF cur = c->toImage(ev->position());
        if (ev->buttons() & m_button) {
            paintAt(c, m_last, cur);
            m_last = cur;
        }
    }

    void mouseRelease(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() == m_button) {
            const QPointF cur = c->toImage(ev->position());
            paintAt(c, m_last, cur);
            m_last = cur;
            c->commitEdit(m_name);
        }
        m_button = Qt::NoButton;
    }

    Qt::MouseButton gestureButton() const override { return m_button; }

    void keyPress(CanvasView* c, QKeyEvent* ev) override {
        if (ev->key() == Qt::Key_Escape && m_button != Qt::NoButton) {
            cancelGesture(c);
            ev->accept();
        }
    }

    bool cancelGesture(CanvasView* c) override {
        if (m_button == Qt::NoButton) return false;
        m_button = Qt::NoButton;
        // Undo the pixels this stroke already laid down and close the session
        // without ever pushing an undo entry.
        c->revertActiveEdit();
        c->requestRepaint();
        return true;
    }

private:
    void paintAt(CanvasView* c, const QPointF& from, const QPointF& to) {
        QImage& img = c->layerImage(c->activeLayerIndex());
        const bool right = m_button == Qt::RightButton;
        const QColor color = right ? c->secondary() : c->primary();
        const int w = qMax(1, c->brushSize());
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, m_kind != Pencil);

        // How far beyond the from/to bounding box this brush can actually paint.
        // The dirty box has to cover that much, otherwise commitEdit snapshots
        // the wrong "before" region and undo restores only part of the stroke,
        // leaving the remainder behind as artifacts.
        qreal reach = w / 2.0;

        if (m_kind == Eraser) {
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            QPen pen(Qt::SolidPattern);
            pen.setWidth(w);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            p.setPen(pen);
            p.drawLine(from, to);
            if (w == 1)
                p.drawPoint(to);
        } else if (m_kind == Brush && c->brushStyle() == BrushStyle::Spray) {
            reach = sprayReach(w);
            spray(p, to, w, color);
        } else if (m_kind == Brush && c->brushStyle() == BrushStyle::Calligraphy) {
            reach = calligraphyReach(w);
            calligraphy(p, from, to, w, color);
        } else {
            QPen pen(color);
            pen.setWidth(w);
            pen.setJoinStyle(Qt::RoundJoin);
            if (m_kind == Pencil) {
                pen.setCapStyle(Qt::FlatCap);
            } else {
                pen.setCapStyle(c->brushStyle() == BrushStyle::Square ? Qt::FlatCap
                                                                      : Qt::RoundCap);
            }
            p.setPen(pen);
            p.drawLine(from, to);
            p.drawPoint(to);
        }

        const int pad = qCeil(reach) + 2;
        const QRect dirty = QRectF(from, to).normalized()
                                .adjusted(-pad, -pad, pad, pad)
                                .toAlignedRect()
                                .intersected(QRect(QPoint(0, 0), img.size()));
        c->markDirty(c->activeLayerIndex(), dirty);
        c->requestRepaint();
    }

    // Spray geometry, shared by the dab loop and the dirty-rect calculation so
    // the two can never disagree about how far the spray reaches.
    static qreal sprayRadius(int w) { return qMax(2.0, std::ceil(w * 1.6)); }
    static qreal sprayDotRadius(qreal radius) { return qMax(0.5, radius * 0.18); }
    static qreal sprayReach(int w) {
        const qreal radius = sprayRadius(w);
        return radius + sprayDotRadius(radius);
    }

    // A rotated ellipse reaches sqrt(hw^2 + hh^2) from its centre, not hw.
    static qreal calligraphyReach(int w) {
        const qreal hw = w / 2.0;
        const qreal hh = qMax(1.0, w * 0.35);
        return std::sqrt(hw * hw + hh * hh);
    }

    void spray(QPainter& p, const QPointF& at, int w, const QColor& color) {
        QColor col = color;
        col.setAlpha(90);
        p.setPen(Qt::NoPen);
        p.setBrush(col);
        const qreal radius = sprayRadius(w);
        const qreal dotR = sprayDotRadius(radius);
        const int n = w * 5 + 4;
        for (int i = 0; i < n; ++i) {
            const qreal ang = QRandomGenerator::global()->generateDouble() * 2 * M_PI;
            const qreal rr = QRandomGenerator::global()->generateDouble() * radius;
            const QPointF pt = at + QPointF(rr * std::cos(ang), rr * std::sin(ang));
            p.drawEllipse(pt, dotR, dotR);
        }
    }

    void calligraphy(QPainter& p, const QPointF& from, const QPointF& to,
                     int w, const QColor& color) {
        const QLineF seg(from, to);
        const qreal steps = qMax<qreal>(1, seg.length() / (qMax(w, 2) * 0.4));
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        const qreal hw = w / 2.0;
        const qreal hh = qMax(1.0, w * 0.35);
        for (int i = 0; i <= steps; ++i) {
            const QPointF pt = seg.pointAt(i / steps);
            p.save();
            p.translate(pt);
            p.rotate(45);
            p.drawEllipse(QPointF(0, 0), hw, hh);
            p.restore();
        }
    }

    Kind m_kind;
    ToolId m_id;
    QString m_name;
    QPointF m_last;
    Qt::MouseButton m_button = Qt::NoButton;
};

// =====================================================================
// Fill tool
// =====================================================================

class FillTool : public Tool {
public:
    ToolId id() const override { return ToolId::Fill; }
    QString name() const override { return QObject::tr("Fill"); }
    Qt::CursorShape cursor() const override { return Qt::CrossCursor; }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton && ev->button() != Qt::RightButton) return;
        const int layer = c->activeLayerIndex();
        const QPoint seed = c->toImage(ev->position()).toPoint();
        const QImage& imgRef = c->layerImage(layer);
        if (seed.x() < 0 || seed.y() < 0 || seed.x() >= imgRef.width() ||
            seed.y() >= imgRef.height())
            return;
        const bool right = ev->button() == Qt::RightButton;
        const QColor color = right ? c->secondary() : c->primary();
        c->beginEdit(layer);
        QImage img = imgRef; // detaches below inside floodFill
        if (Draw::floodFill(img, seed, color, kTolerance))
            c->layerImage(layer) = img;
        c->markDirty(layer, QRect(QPoint(0, 0), imgRef.size()));
        c->commitEdit(name());
    }

    static constexpr int kTolerance = 32; // ~12.5%; configurable assumption
};

// =====================================================================
// Eyedropper tool
// =====================================================================

class EyedropperTool : public Tool {
public:
    ToolId id() const override { return ToolId::Eyedropper; }
    QString name() const override { return QObject::tr("Eyedropper"); }
    Qt::CursorShape cursor() const override { return Qt::CrossCursor; }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton && ev->button() != Qt::RightButton) return;
        QImage comp = c->composite();
        if (comp.isNull()) return;
        const QPoint pt = c->toImage(ev->position()).toPoint();
        if (pt.x() < 0 || pt.y() < 0 || pt.x() >= comp.width() || pt.y() >= comp.height())
            return;
        QColor col = comp.pixelColor(pt);
        if (col.alpha() < 255) {
            // Sample as it appears against white (MS Paint has no real
            // transparency; composite visually over white).
            const qreal a = col.alphaF();
            col.setRedF(col.redF() + (1 - a));
            col.setGreenF(col.greenF() + (1 - a));
            col.setBlueF(col.blueF() + (1 - a));
            col.setAlpha(255);
        }
        const bool primary = ev->button() == Qt::LeftButton;
        emit c->colorPicked(col, primary);
    }
};

// =====================================================================
// Select tool
// =====================================================================

class SelectTool : public Tool {
public:
    ToolId id() const override { return ToolId::Select; }
    QString name() const override { return QObject::tr("Select"); }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton) return;
        const QPointF img = c->toImage(ev->position());
        const bool ctrl = (ev->modifiers() & Qt::ControlModifier);

        if (c->floatingActive() && !c->hasSelection())
            c->weldFloating();

        if (c->hasSelection() && c->selection().contains(img) && !ctrl) {
            if (c->floatingActive()) {
                c->beginFloatDrag(ev->position());
            } else {
                // Do not cut the pixels out on a plain click: wait until the
                // press actually moves into a drag. A click-and-release then
                // leaves the selection (and the layer) exactly as it found it.
                m_pressInsideSelection = true;
                m_pressDragStarted = false;
                m_pressWidget = ev->position();
            }
        } else {
            if (c->floatingActive())
                c->weldFloating();
            c->beginSelectionDrag(img);
        }
    }

    void mouseMove(CanvasView* c, QMouseEvent* ev) override {
        if (!(ev->buttons() & Qt::LeftButton)) return;
        if (c->isFloatDragging()) {
            c->moveFloatDrag(ev->position());
        } else if (m_pressInsideSelection) {
            if (!m_pressDragStarted && ev->position() != m_pressWidget) {
                m_pressDragStarted = true;
                c->liftSelection();
                if (c->floatingActive())
                    c->beginFloatDrag(m_pressWidget);
            }
            if (c->isFloatDragging())
                c->moveFloatDrag(ev->position());
        } else {
            c->updateSelectionDrag(c->toImage(ev->position()));
        }
    }

    void mouseRelease(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton) return;
        if (c->isFloatDragging()) {
            c->endFloatDrag();
        } else if (!m_pressInsideSelection) {
            c->endSelectionDrag();
        }
        m_pressInsideSelection = false;
        m_pressDragStarted = false;
    }

    void keyPress(CanvasView* c, QKeyEvent* ev) override {
        if (ev->key() == Qt::Key_Escape) {
            m_pressInsideSelection = false;
            m_pressDragStarted = false;
            if (c->floatingActive())
                c->cancelFloatingLift();
            else if (c->hasActiveObject())
                c->clearActiveObject();
            else
                c->clearSelection();
            ev->accept();
        }
    }

private:
    bool m_pressInsideSelection = false;
    bool m_pressDragStarted = false;
    QPointF m_pressWidget;
};

// =====================================================================
// Crop tool
// =====================================================================

class CropTool : public Tool {
public:
    ToolId id() const override { return ToolId::Crop; }
    QString name() const override { return QObject::tr("Crop"); }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton) return;
        if (c->floatingActive())
            c->weldFloating();
        if (c->hasSelection()) {
            c->cropTo(c->selection());
            c->clearSelection();
            return;
        }
        c->beginSelectionDrag(c->toImage(ev->position()));
    }

    void mouseMove(CanvasView* c, QMouseEvent* ev) override {
        if (ev->buttons() & Qt::LeftButton)
            c->updateSelectionDrag(c->toImage(ev->position()));
    }

    void mouseRelease(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton) return;
        const QRectF sel = c->selectionDragLive();
        c->clearSelection();
        if (sel.width() >= 2 && sel.height() >= 2)
            c->cropTo(sel);
    }

    void keyPress(CanvasView* c, QKeyEvent* ev) override {
        if (ev->key() == Qt::Key_Escape) {
            c->clearSelection();
            ev->accept();
        }
    }
};

// =====================================================================
// Magnify tool
// =====================================================================

// Click to zoom in around the click, right-click to zoom back out. Each click
// is a discrete step of the same 1.25x the zoom keys and the wheel use, but
// anchored on the clicked pixel so the point under the cursor stays put.
class MagnifyTool : public Tool {
public:
    ToolId id() const override { return ToolId::Magnify; }
    QString name() const override { return QObject::tr("Magnify"); }
    Qt::CursorShape cursor() const override { return Qt::CrossCursor; }

    void mousePress(CanvasView* c, QMouseEvent* ev) override { step(c, ev); }

    // Two fast clicks arrive as press + double-click, so the zoom step has to
    // live in both or every second click is swallowed.
    void mouseDoubleClick(CanvasView* c, QMouseEvent* ev) override { step(c, ev); }

private:
    void step(CanvasView* c, QMouseEvent* ev) {
        if (ev->button() == Qt::LeftButton)
            c->zoomAt(ev->position().toPoint(), 1.25);
        else if (ev->button() == Qt::RightButton)
            c->zoomAt(ev->position().toPoint(), 1.0 / 1.25);
    }
};

// =====================================================================
// Shape tool
// =====================================================================

ShapeTool::ShapeTool() : m_shape(ToolId::ShapeRect) {}

QString ShapeTool::name() const { return ShapeKit::shapeName(m_shape); }

void ShapeTool::setShape(ToolId shape) {
    if (shape == m_shape) return;
    m_shape = shape;
    resetGesture();
}

void ShapeTool::mousePress(CanvasView* c, QMouseEvent* ev) {
    if (ev->button() != Qt::LeftButton && ev->button() != Qt::RightButton) return;
    const QPointF p = c->toImage(ev->position());
    if (c->hasActiveObject())
        c->bakeActiveObject(); // finalize the previous shape before a new one
    if (m_shape == ToolId::ShapeCurve) {
        if (m_bendArm != 0) {
            m_bending = true;
            if (m_bendArm == 1)
                m_c1 = p;
            else
                m_c2 = p;
            c->requestRepaint();
            return;
        }
        if (m_active)
            commitGesture(c);
        // Set only after committing, so the shape being finished keeps the
        // colours of the button that started it.
        m_button = ev->button();
        m_active = true;
        m_bendArm = 0;
        m_c1 = m_c2 = QPointF();
        m_anchor = m_a = m_b = p;
    } else {
        if (m_active)
            commitGesture(c);
        m_button = ev->button();
        m_active = true;
        m_anchor = m_a = m_b = p;
    }
    c->requestRepaint();
}

// Shift squares the drag off its longer side -- for the endpoint shapes (line,
// curve, pointing arrow) that is the same rule as snapping the angle to 45
// degrees, since a square box can only span a diagonal. Alt puts the anchor in
// the middle, so the shape grows to every side of the press point instead of
// only right and down. Photoshop's convention, and the two compose: Alt+Shift
// gives a square centred on the anchor.
void ShapeTool::dragBox(const QPointF& raw, Qt::KeyboardModifiers mods, QPointF& c0,
                        QPointF& c1) const {
    const QPointF d = raw - m_anchor;
    // Shift squares the drag off its longer side, on the drag vector rather than
    // on the finished box -- with Alt that is the difference between a square
    // hanging off the anchor and a square centred on it.
    QPointF v = d;
    if (mods.testFlag(Qt::ShiftModifier)) {
        const qreal side = qMax(qAbs(d.x()), qAbs(d.y()));
        v = QPointF(d.x() < 0.0 ? -side : side, d.y() < 0.0 ? -side : side);
    }
    if (mods.testFlag(Qt::AltModifier)) {
        c0 = m_anchor - v;
        c1 = m_anchor + v;
    } else {
        c0 = m_anchor;
        c1 = m_anchor + v;
    }
}

void ShapeTool::mouseMove(CanvasView* c, QMouseEvent* ev) {
    const QPointF p = c->toImage(ev->position());
    if (m_bending) {
        if (m_bendArm == 1)
            m_c1 = p;
        else if (m_bendArm == 2)
            m_c2 = p;
    } else if (m_active) {
        dragBox(p, ev->modifiers(), m_a, m_b);
    } else if (m_bendArm != 0) {
        if (m_bendArm == 1) m_c1 = p;
        else m_c2 = p;
    }
    c->requestRepaint();
}

void ShapeTool::mouseRelease(CanvasView* c, QMouseEvent* ev) {
    if (ev->button() != m_button) return;
    if (m_bending) {
        m_bending = false;
        if (m_shape == ToolId::ShapeCurve) {
            if (m_bendArm == 1) {
                m_bendArm = 2;
            } else if (m_bendArm == 2) {
                commitGesture(c);
            }
        }
    } else if (m_shape == ToolId::ShapeCurve) {
        if (m_active && !m_bendArm) {
            m_bendArm = 1; // arm the first bend
        }
    } else if (m_active) {
        commitGesture(c);
    }
    c->requestRepaint();
}

void ShapeTool::keyPress(CanvasView* c, QKeyEvent* ev) {
    if (ev->key() == Qt::Key_Escape) {
        if (m_bending) { m_bending = false; m_bendArm = 0; }
        else if (m_active) { resetGesture(); }
        else if (m_bendArm) { m_bendArm = 0; }
        else if (c->hasActiveObject()) { c->clearActiveObject(); }
        m_c1 = m_c2 = QPointF();
        c->requestRepaint();
        ev->accept();
    }
}

void ShapeTool::onDeactivate(CanvasView* c) {
    if (m_active)
        commitGesture(c);
    else if (m_bendArm)
        resetGesture();
}

void ShapeTool::paintOverlay(QPainter& p, CanvasView* c) const {
    if (!m_active) return;
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPen pen = makePen(c);
    if (m_shape == ToolId::ShapeCurve) {
        const QPainterPath path = curvePath();
        if (!path.isEmpty())
            ShapeKit::draw(p, m_shape, QRectF(), m_style, pen, fillColor(c), path,
                           m_a, m_b);
    } else if (m_shape == ToolId::ShapeLine ||
               m_shape == ToolId::ShapePointingArrow) {
        QPainterPath path;
        path.moveTo(m_a);
        path.lineTo(m_b);
        ShapeKit::draw(p, m_shape, QRectF(), m_style, pen, fillColor(c), path,
                       m_a, m_b);
    } else {
        const QRectF r = QRectF(m_a, m_b).normalized();
        if (r.width() < 0.5 && r.height() < 0.5) return;
        ShapeKit::draw(p, m_shape, r, m_style, pen, fillColor(c), QPainterPath(),
                       m_a, m_b);
    }

    // boundary guide: dashed box around the shape being painted
    const QRectF guide = QRectF(m_a, m_b).normalized();
    QPen bp(Theme::tokens().handleOutline, 1, Qt::DashLine);
    bp.setCosmetic(true);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(bp);
    p.setBrush(Qt::NoBrush);
    p.drawRect(guide);
}

QColor ShapeTool::outlineColor(CanvasView* c) const {
    return m_button == Qt::RightButton ? c->secondary() : c->primary();
}

QColor ShapeTool::fillColor(CanvasView* c) const {
    return m_button == Qt::RightButton ? c->primary() : c->secondary();
}

QPen ShapeTool::makePen(CanvasView* c) const {
    QPen pen(outlineColor(c));
    pen.setWidth(qMax(1, c->brushSize()));
    pen.setCapStyle(Qt::SquareCap);
    pen.setJoinStyle(Qt::MiterJoin);
    return pen;
}

QPainterPath ShapeTool::curvePath() const {
    QPainterPath path;
    if (!m_active || m_shape != ToolId::ShapeCurve) return path;
    path.moveTo(m_a);
    // An anchor is "live" as soon as its drag starts, so the curve bends
    // while the mouse is down and stays frozen at the last seen shape while
    // resting. Unset anchors never degenerate to an origin pull.
    const bool p1 = m_bendArm >= 2 || m_bending;
    const bool p2 = m_bendArm >= 2 && m_bending;
    QPointF c1, c2;
    ShapeKit::cubicControls(m_a, m_b, m_c1, p1, m_c2, p2, c1, c2);
    path.cubicTo(c1, c2, m_b);
    return path;
}

void ShapeTool::resetGesture() {
    m_active = false;
    m_bending = false;
    m_bendArm = 0;
    m_button = Qt::NoButton;
    m_anchor = QPointF();
    m_c1 = m_c2 = QPointF();
}

bool ShapeTool::cancelGesture(CanvasView* c) {
    if (m_button == Qt::NoButton) return false;
    const bool had = m_active || m_bending || m_bendArm != 0;
    resetGesture();
    c->requestRepaint();
    return had;
}

void ShapeTool::commitGesture(CanvasView* c) {
    if (!m_active && m_bendArm == 0 && !m_bending) return;
    const int layer = c->activeLayerIndex();
    const QRectF r = QRectF(m_a, m_b).normalized();
    QPen pen = makePen(c);
    c->attachShapeObject(layer, m_shape, m_style, pen.width(), pen.color(),
                         fillColor(c), r, m_a, m_b, m_c1, m_c2);
    resetGesture();
    c->requestRepaint();
}

// =====================================================================
// Text tool
// =====================================================================

class TextFormatBar;
class TextTool : public Tool {
public:
    ToolId id() const override { return ToolId::Text; }
    QString name() const override { return QObject::tr("Text"); }

    ~TextTool() override = default;

    void onDeactivate(CanvasView* c) override { commitForced(c, false); }
    void onZoomChanged(CanvasView* c) override { commitForced(c, false); }

    void mousePress(CanvasView* c, QMouseEvent* ev) override {
        if (ev->button() != Qt::LeftButton) return;
        if (m_editing) {
            commitForced(c, true);
            return;
        }
        c->beginSelectionDrag(c->toImage(ev->position()));
    }

    void mouseMove(CanvasView* c, QMouseEvent* ev) override {
        if (!m_editing && (ev->buttons() & Qt::LeftButton))
            c->updateSelectionDrag(c->toImage(ev->position()));
    }

    void mouseRelease(CanvasView* c, QMouseEvent* ev) override {
        if (m_editing) return;
        if (ev->button() != Qt::LeftButton) return;
        const QRectF r = c->selectionDragLive();
        c->clearSelection();
        const QRect box = r.normalized().toAlignedRect();
        if (box.width() >= 8 && box.height() >= 8)
            openOverlay(c, box);
    }

    void keyPress(CanvasView* c, QKeyEvent* ev) override {
        if (ev->key() == Qt::Key_Escape && m_editing) {
            cancelForced(c);
            ev->accept();
        } else if ((ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter) &&
                   (ev->modifiers() & Qt::ControlModifier) && m_editing) {
            commitForced(c, true);
            ev->accept();
        }
    }

    bool editing() const { return m_editing; }

private:
    friend class TextFormatBar;
    void commitForced(CanvasView*, bool paint);
    void cancelForced(CanvasView*);
    void openOverlay(CanvasView* c, const QRect& boxImageRect);
    void repositionBar(CanvasView* c);

    bool m_editing = false;
    QTextEdit* m_overlay = nullptr;
    TextFormatBar* m_bar = nullptr;
    QRect m_boxImage;
    QColor m_textColor;
};

class TextFormatBar : public QWidget {
public:
    TextFormatBar(TextTool* tool, CanvasView* canvas, QWidget* parent)
        : QWidget(parent), m_tool(tool), m_canvas(canvas) {
        setObjectName("TextFormatBar");
        setAttribute(Qt::WA_DeleteOnClose);
        const auto& t = Theme::tokens();
        auto* lay = new QHBoxLayout(this);
        lay->setContentsMargins(t.gap, t.gap, t.gap, t.gap);
        lay->setSpacing(t.gap);

        m_fonts = new QFontComboBox(this);
        m_fonts->setMaximumWidth(t.textFontComboW);
        lay->addWidget(m_fonts);

        m_size = new QSpinBox(this);
        m_size->setRange(6, 400);
        m_size->setValue(t.textDefaultPoint);
        m_size->setMaximumWidth(t.textSizeSpinW);
        lay->addWidget(m_size);

        m_bold = makeToggle(QObject::tr("B"));
        m_italic = makeToggle(QObject::tr("I"));
        m_underline = makeToggle(QObject::tr("U"));
        m_bold->setFont(QFont(font().family(), font().pointSize(), QFont::Bold));
        m_italic->setFont(QFont(font().family(), font().pointSize(), -1, true));
        m_underline->setFont(QFont(font().family(), font().pointSize(), -1, false));
        m_underline->setFont(m_underline->font());
        m_underline->setText(QObject::tr("U"));
        lay->addWidget(m_bold);
        lay->addWidget(m_italic);
        lay->addWidget(m_underline);

        m_color = new QPushButton(this);
        m_color->setFixedSize(t.textColorBtn, t.textColorBtn);
        m_color->setCursor(Qt::PointingHandCursor);
        lay->addWidget(m_color);

        auto* commit = new QPushButton(QObject::tr("OK"), this);
        commit->setFixedWidth(t.textAbcBtnW);
        lay->addWidget(commit);
        auto* cancel = new QPushButton(QObject::tr("Cancel"), this);
        cancel->setFixedWidth(t.textCancelBtnW);
        lay->addWidget(cancel);

        connect(m_fonts, &QFontComboBox::currentFontChanged, this,
                &TextFormatBar::applyFormat);
        connect(m_size, qOverload<int>(&QSpinBox::valueChanged), this,
                &TextFormatBar::applyFormat);
        connect(m_bold, &QToolButton::clicked, this, &TextFormatBar::applyFormat);
        connect(m_italic, &QToolButton::clicked, this, &TextFormatBar::applyFormat);
        connect(m_underline, &QToolButton::clicked, this, &TextFormatBar::applyFormat);
        connect(m_color, &QPushButton::clicked, this, [this]() {
            const QColor col = QColorDialog::getColor(currentColor(), this, tr("Text color"));
            if (col.isValid()) {
                m_tool->m_textColor = col;
                const auto& tk = Theme::tokens();
                m_color->setStyleSheet(
                    QStringLiteral("background:%1; border:1px solid %2; border-radius:%3px;")
                        .arg(m_tool->m_textColor.name(),
                             tk.controlStrokeSecondary.name())
                        .arg(tk.radiusSm));
                applyFormat();
            }
        });
        connect(commit, &QPushButton::clicked, this, [this]() {
            m_tool->commitForced(m_canvas, true);
        });
        connect(cancel, &QPushButton::clicked, this, [this]() {
            m_tool->cancelForced(m_canvas);
        });

        applyFormat();
        setVisible(true);
    }

    QColor currentColor() const { return m_tool->m_textColor; }

private:
    QToolButton* makeToggle(const QString& text) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setCheckable(true);
        const int size = Theme::tokens().textToggleSize;
        b->setFixedSize(size, size);
        b->setProperty("wpFlat", 1);
        return b;
    }

    void applyFormat() {
        QTextEdit* ov = m_tool->m_overlay;
        if (!ov) return;
        QFont f = m_fonts->currentFont();
        f.setPointSize(m_size->value());
        f.setBold(m_bold->isChecked());
        f.setItalic(m_italic->isChecked());
        f.setUnderline(m_underline->isChecked());
        ov->selectAll();
        ov->setCurrentFont(f);
        if (m_tool->m_textColor.isValid()) {
            ov->setTextColor(m_tool->m_textColor);
            ov->selectAll();
            ov->setTextColor(m_tool->m_textColor);
        }
        ov->setFocus();
    }

    TextTool* m_tool;
    CanvasView* m_canvas;
    QFontComboBox* m_fonts;
    QSpinBox* m_size;
    QToolButton* m_bold, *m_italic, *m_underline;
    QPushButton* m_color;
};

void TextTool::openOverlay(CanvasView* c, const QRect& boxImageRect) {
    m_boxImage = boxImageRect;
    m_textColor = c->primary();
    m_editing = true;

    const QRectF boxW = c->fromImage(QRectF(m_boxImage));
    const QRect boxWidget = boxW.toAlignedRect();

    const auto& t = Theme::tokens();
    m_overlay = new QTextEdit(c);
    m_overlay->setFrameShape(QFrame::NoFrame);
    m_overlay->setObjectName("TextOverlay");
    m_overlay->setStyleSheet(
        QStringLiteral("QTextEdit#TextOverlay{background:transparent;"
                       "border:1.5px dashed %1;border-radius:0px;}")
            .arg(t.textTertiary.name()));
    m_overlay->setAttribute(Qt::WA_TransparentForMouseEvents, false);
    m_overlay->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_overlay->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_overlay->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_overlay->setPlaceholderText(QObject::tr("Text"));
    QFont f;
    f.setPointSize(t.textDefaultPoint);
    m_overlay->setFont(f);
    m_overlay->setTextColor(m_textColor);
    m_overlay->setGeometry(boxWidget);
    m_overlay->show();
    m_overlay->setFocus();

    m_bar = new TextFormatBar(this, c, c);
    // position above the box inside the canvas widget's coordinate space
    const QRect barGeo(0, 0, t.textFormatBarW, t.textFormatBarH);
    const int margin = t.gap;
    const int gapY = t.pad;
    const int barX = qBound(margin, boxWidget.left(),
                            c->width() - barGeo.width() - margin);
    const int barY = boxWidget.top() - barGeo.height() - gapY;
    m_bar->setGeometry(barX,
                       barY >= margin ? barY
                                      : qMax(margin, boxWidget.bottom() + gapY),
                       barGeo.width(), barGeo.height());
    m_bar->show();
    m_bar->raise();

    c->update();
}

void TextTool::commitForced(CanvasView* c, bool paint) {
    if (!m_editing) return;
    QTextEdit* ov = m_overlay;
    TextFormatBar* bar = m_bar;
    m_overlay = nullptr;
    m_bar = nullptr;
    m_editing = false;

    const QRect box = m_boxImage & QRect(QPoint(0, 0), c->imageSize());
    const QString html = ov->toHtml();
    const QFont font = ov->font();
    ov->deleteLater();
    if (bar) bar->deleteLater();

    if (!paint || box.isEmpty() || html.trimmed().isEmpty()) {
        c->update();
        return;
    }
    // WYSIWYG: the text box lives in widget pixels, the layer in image pixels.
    // Render the document scaled by 1/zoom so it lands at the same size seen
    // on screen.
    QTextDocument doc;
    doc.setHtml(html);
    doc.setDefaultFont(font);
    doc.setPageSize(QSizeF(box.width() * c->zoom(), box.height() * c->zoom()));

    const int layer = c->activeLayerIndex();
    c->beginEdit(layer);
    QPainter p(&c->layerImage(layer));
    p.setRenderHint(QPainter::TextAntialiasing, Settings::smoothText());
    const qreal s = 1.0 / c->zoom();
    p.translate(box.left(), box.top());
    p.scale(s, s);
    p.setPen(m_textColor);
    doc.drawContents(&p, QRectF(0, 0, box.width() * c->zoom(), box.height() * c->zoom()));
    p.end();
    c->markDirty(layer, box.adjusted(-2, -2, 2, 2));
    c->commitEdit(name());
    c->clearSelection();
    c->update();
}

void TextTool::cancelForced(CanvasView* c) {
    if (!m_editing) return;
    if (m_overlay) m_overlay->deleteLater();
    if (m_bar) m_bar->deleteLater();
    m_overlay = nullptr;
    m_bar = nullptr;
    m_editing = false;
    c->update();
}

// =====================================================================
// Tool registry
// =====================================================================

namespace ToolRegistry {

static const QList<Spec> g_specs = {
    {ToolId::Select, QObject::tr("Select"), "select", false},
    {ToolId::Crop, QObject::tr("Crop"), "crop", false},
    {ToolId::Magnify, QObject::tr("Magnify"), "magnify", false},
    {ToolId::Pencil, QObject::tr("Pencil"), "pencil", true},
    {ToolId::Fill, QObject::tr("Fill"), "fill", false},
    {ToolId::Eraser, QObject::tr("Eraser"), "eraser", true},
    {ToolId::Eyedropper, QObject::tr("Eyedropper"), "eyedropper", false},
    {ToolId::Text, QObject::tr("Text"), "text", false},
    {ToolId::Brush, QObject::tr("Brush"), "brush", true},
    {ToolId::ShapeLine, QObject::tr("Line"), "shape-line", true, true},
    {ToolId::ShapeCurve, QObject::tr("Curve"), "shape-curve", true, true},
    {ToolId::ShapeRect, QObject::tr("Rectangle"), "shape-rect", true, true},
    {ToolId::ShapeRounded, QObject::tr("Rounded rectangle"), "shape-rounded", true, true},
    {ToolId::ShapeEllipse, QObject::tr("Ellipse"), "shape-ellipse", true, true},
    {ToolId::ShapeTriangle, QObject::tr("Triangle"), "shape-triangle", true, true},
    {ToolId::ShapeRightTriangle, QObject::tr("Right triangle"), "shape-rtriangle", true, true},
    {ToolId::ShapeDiamond, QObject::tr("Diamond"), "shape-diamond", true, true},
    {ToolId::ShapePentagon, QObject::tr("Pentagon"), "shape-pentagon", true, true},
    {ToolId::ShapeArrow, QObject::tr("Arrow"), "shape-arrow", true, true},
    {ToolId::ShapePointingArrow, QObject::tr("Pointing arrow"),
     "shape-pointing-arrow", true, true},
};

const QList<Spec>& specs() { return g_specs; }

const Spec& spec(ToolId id) {
    for (const Spec& s : g_specs)
        if (s.id == id) return s;
    return g_specs.first();
}

QString clusterName(ToolId id) {
    if (id == ToolId::Select) return QObject::tr("Selection");
    if (id == ToolId::Crop || id == ToolId::Magnify) return QObject::tr("Image");
    if (id >= ToolId::Pencil && id <= ToolId::Text) return QObject::tr("Tools");
    if (id == ToolId::Brush) return QObject::tr("Brushes");
    if (id >= ToolId::ShapeLine) return QObject::tr("Shapes");
    return QObject::tr("Tools");
}

Tool* create(ToolId id) {
    static QHash<ToolId, Tool*> cache;
    static ShapeTool* shapeTool = nullptr;

    if (id >= ToolId::ShapeLine) {
        if (!shapeTool) shapeTool = new ShapeTool();
        if (shapeTool->shape() != id) shapeTool->setShape(id);
        return shapeTool;
    }
    if (cache.contains(id)) return cache.value(id);
    Tool* tool = nullptr;
    switch (id) {
    case ToolId::Select: tool = new SelectTool(); break;
    case ToolId::Pencil: tool = new StrokeTool(StrokeTool::Pencil, id, QObject::tr("Pencil")); break;
    case ToolId::Brush: tool = new StrokeTool(StrokeTool::Brush, id, QObject::tr("Brush")); break;
    case ToolId::Eraser: tool = new StrokeTool(StrokeTool::Eraser, id, QObject::tr("Eraser")); break;
    case ToolId::Fill: tool = new FillTool(); break;
    case ToolId::Eyedropper: tool = new EyedropperTool(); break;
    case ToolId::Text: tool = new TextTool(); break;
    case ToolId::Crop: tool = new CropTool(); break;
    case ToolId::Magnify: tool = new MagnifyTool(); break;
    default: return nullptr;
    }
    cache.insert(id, tool);
    return tool;
}

} // namespace ToolRegistry