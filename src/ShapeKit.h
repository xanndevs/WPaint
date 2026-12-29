#pragma once

#include "ToolTypes.h"

#include <QBrush>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QString>

namespace ShapeKit {

using Shape = ToolId;

QPainterPath path(Shape shape, const QRectF& rect, const QPainterPath& curve);

void cubicControls(const QPointF& a, const QPointF& b,
                   const QPointF& p1, bool p1Valid,
                   const QPointF& p2, bool p2Valid,
                   QPointF& c1, QPointF& c2);

void draw(QPainter& p, Shape shape, const QRectF& rect, ShapeStyle style,
          const QPen& pen, const QBrush& brush, const QPainterPath& curve,
          const QPointF& from, const QPointF& to);

QString shapeName(Shape shape);

} // namespace ShapeKit
