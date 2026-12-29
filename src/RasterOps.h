#pragma once

#include "ToolTypes.h"

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

namespace RasterOps {

struct ShapeSpec {
    ToolId shape = ToolId::ShapeRect;
    ShapeStyle style = ShapeStyle::Outline;
    qreal penWidth = 1.0;
    QColor penColor = QColor(Qt::black);
    QColor fillColor = QColor(Qt::white);
    QRectF rect;
    QPointF from;
    QPointF to;
    bool hasBend1 = false;
    bool hasBend2 = false;
    QPointF bend1;
    QPointF bend2;
};

struct TextSpec {
    QRectF rect;
    QString text;
    QString fontFamily;
    int pointSize = 12;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    QColor color = QColor(Qt::black);
    bool html = false;
    QString align = QStringLiteral("left");
};

QRect drawStroke(QImage& img, const QVector<QPointF>& points, ToolId tool,
                 BrushStyle style, int width, const QColor& color);
QRect drawShape(QImage& img, const ShapeSpec& spec);
QRect drawText(QImage& img, const TextSpec& spec);
QPainterPath shapePath(const ShapeSpec& spec);
QRect shapeBounds(const ShapeSpec& spec, const QSize& imageSize);

} // namespace RasterOps
