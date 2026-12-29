#pragma once

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QVector>

namespace SelectionShape {

QPainterPath rectPath(const QRectF& rect);
QPainterPath polygonPath(const QVector<QPointF>& points);
QPainterPath clipped(const QPainterPath& path, const QSize& imageSize);
QVector<QPointF> points(const QPainterPath& path);

QImage mask(const QPainterPath& path, const QRect& bounds);
void maskImage(QImage& image, const QPainterPath& path, const QPoint& origin);
void erase(QImage& image, const QPainterPath& path);
void fill(QImage& image, const QPainterPath& path, const QColor& color);

} // namespace SelectionShape
