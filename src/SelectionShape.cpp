#include "SelectionShape.h"

#include <QPainter>
#include <QPolygonF>

namespace SelectionShape {

QPainterPath rectPath(const QRectF& rect) {
    QPainterPath path;
    path.addRect(rect.normalized());
    path.closeSubpath();
    return path;
}

QPainterPath polygonPath(const QVector<QPointF>& points) {
    QPainterPath path;
    if (points.size() < 3) return path;
    QVector<QPointF> clean;
    clean.reserve(points.size());
    for (const QPointF& p : points) {
        if (clean.isEmpty() || clean.last() != p)
            clean.append(p);
    }
    if (clean.size() > 1 && clean.first() == clean.last())
        clean.removeLast();
    if (clean.size() < 3) return path;
    path.moveTo(clean.first());
    for (int i = 1; i < clean.size(); ++i)
        path.lineTo(clean.at(i));
    path.closeSubpath();
    return path;
}

QPainterPath clipped(const QPainterPath& path, const QSize& imageSize) {
    if (path.isEmpty() || imageSize.isEmpty()) return QPainterPath();
    QPainterPath bounds;
    bounds.addRect(QRectF(QPointF(0, 0), QSizeF(imageSize)));
    QPainterPath result = path.intersected(bounds);
    return result;
}

QVector<QPointF> points(const QPainterPath& path) {
    QVector<QPointF> out;
    if (path.isEmpty()) return out;
    const QPolygonF poly = path.toFillPolygon();
    out.reserve(poly.size());
    for (const QPointF& p : poly)
        out.append(p);
    if (out.size() > 1 && out.first() == out.last())
        out.removeLast();
    return out;
}

QImage mask(const QPainterPath& path, const QRect& bounds) {
    if (path.isEmpty() || bounds.isEmpty()) return QImage();
    QImage out(bounds.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.translate(-bounds.topLeft());
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawPath(path);
    p.end();
    return out;
}

void maskImage(QImage& image, const QPainterPath& path, const QPoint& origin) {
    if (image.isNull() || path.isEmpty()) return;
    const QImage m = mask(path, QRect(origin, image.size()));
    if (m.isNull()) return;
    QPainter p(&image);
    p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    p.drawImage(0, 0, m);
    p.end();
}

void erase(QImage& image, const QPainterPath& path) {
    if (image.isNull() || path.isEmpty()) return;
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setClipPath(path);
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.fillRect(QRectF(QPointF(0, 0), QSizeF(image.size())), Qt::transparent);
    p.end();
}

void fill(QImage& image, const QPainterPath& path, const QColor& color) {
    if (image.isNull() || path.isEmpty() || !color.isValid()) return;
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setClipPath(path);
    p.fillRect(QRectF(QPointF(0, 0), QSizeF(image.size())), color);
    p.end();
}

} // namespace SelectionShape
