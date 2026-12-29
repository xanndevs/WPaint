#include "ShapeKit.h"

#include <QObject>
#include <QPolygonF>
#include <QtMath>
#include <cmath>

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
