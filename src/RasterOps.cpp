#include "RasterOps.h"

#include "ShapeKit.h"

#include <QAbstractTextDocumentLayout>
#include <QFont>
#include <QLineF>
#include <QPainter>
#include <QRandomGenerator>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QtMath>
#include <cmath>

namespace RasterOps {

namespace {

qreal sprayRadius(int w) { return qMax(2.0, std::ceil(w * 1.6)); }
qreal sprayDotRadius(qreal radius) { return qMax(0.5, radius * 0.18); }
qreal sprayReach(int w) {
    const qreal radius = sprayRadius(w);
    return radius + sprayDotRadius(radius);
}

qreal calligraphyReach(int w) {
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

QPen shapePen(const ShapeSpec& spec) {
    QPen pen(spec.penColor);
    pen.setWidth(qMax(1, qRound(spec.penWidth)));
    pen.setCapStyle(Qt::SquareCap);
    pen.setJoinStyle(Qt::MiterJoin);
    return pen;
}

} // namespace

QRect drawStroke(QImage& img, const QVector<QPointF>& points, ToolId tool,
                 BrushStyle style, int width, const QColor& color) {
    if (img.isNull() || points.isEmpty()) return QRect();
    if (tool != ToolId::Pencil && tool != ToolId::Brush && tool != ToolId::Eraser)
        tool = ToolId::Brush;
    const int w = qBound(1, width, kMaxBrushSize);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, tool != ToolId::Pencil);

    qreal reach = w / 2.0;
    if (tool == ToolId::Eraser) {
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        QPen pen(Qt::SolidPattern);
        pen.setWidth(w);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
    } else if (tool == ToolId::Brush && style == BrushStyle::Spray) {
        reach = sprayReach(w);
    } else if (tool == ToolId::Brush && style == BrushStyle::Calligraphy) {
        reach = calligraphyReach(w);
    } else {
        QPen pen(color);
        pen.setWidth(w);
        pen.setJoinStyle(Qt::RoundJoin);
        if (tool == ToolId::Pencil)
            pen.setCapStyle(Qt::FlatCap);
        else
            pen.setCapStyle(style == BrushStyle::Square ? Qt::FlatCap : Qt::RoundCap);
        p.setPen(pen);
    }

    QRect dirtyRect;
    auto paintAt = [&](const QPointF& from, const QPointF& to) {
        const bool eraser = tool == ToolId::Eraser;
        if (eraser) {
            p.drawLine(from, to);
            if (w == 1) p.drawPoint(to);
        } else if (tool == ToolId::Brush && style == BrushStyle::Spray) {
            spray(p, to, w, color);
        } else if (tool == ToolId::Brush && style == BrushStyle::Calligraphy) {
            calligraphy(p, from, to, w, color);
        } else {
            p.drawLine(from, to);
            p.drawPoint(to);
        }
        const int pad = qCeil(reach) + 2;
        const QRect dirty = QRectF(from, to).normalized()
                                .adjusted(-pad, -pad, pad, pad)
                                .toAlignedRect()
                                .intersected(QRect(QPoint(0, 0), img.size()));
        dirtyRect = dirtyRect.united(dirty);
    };

    QPointF last = points.first();
    paintAt(last, last);
    for (int i = 1; i < points.size(); ++i) {
        const QPointF cur = points.at(i);
        paintAt(last, cur);
        last = cur;
    }
    p.end();
    return dirtyRect;
}

QPainterPath shapePath(const ShapeSpec& spec) {
    const QRectF r = spec.rect.isNull() ? QRectF(spec.from, spec.to).normalized()
                                        : spec.rect.normalized();
    if (spec.shape != ToolId::ShapeCurve)
        return ShapeKit::path(spec.shape, r, QPainterPath());
    QPainterPath curve;
    QPointF c1, c2;
    ShapeKit::cubicControls(spec.from, spec.to, spec.bend1, spec.hasBend1,
                            spec.bend2, spec.hasBend2, c1, c2);
    curve.moveTo(spec.from);
    curve.cubicTo(c1, c2, spec.to);
    return curve;
}

QRect shapeBounds(const ShapeSpec& spec, const QSize& imageSize) {
    const QPainterPath path = shapePath(spec);
    QRectF base = path.boundingRect();
    if (spec.shape == ToolId::ShapePointingArrow) {
        const QLineF shaft(spec.from, spec.to);
        const qreal half = qMax(qreal(1.4) * qMax(1, qRound(spec.penWidth)), qreal(2.5));
        base = base.united(QRectF(spec.to - QPointF(half, half), spec.to + QPointF(half, half)));
        Q_UNUSED(shaft);
    }
    const qreal halo = qCeil(qMax(1, qRound(spec.penWidth)) / 2.0) + 2.0;
    return base.adjusted(-halo, -halo, halo, halo).toAlignedRect()
        .intersected(QRect(QPoint(0, 0), imageSize));
}

QRect drawShape(QImage& img, const ShapeSpec& spec) {
    if (img.isNull()) return QRect();
    const QRect region = shapeBounds(spec, img.size());
    if (region.isEmpty()) return QRect();
    const QRectF r = spec.rect.isNull() ? QRectF(spec.from, spec.to).normalized()
                                        : spec.rect.normalized();
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPainterPath path = shapePath(spec);
    const QPainterPath curve = spec.shape == ToolId::ShapeCurve ? path : QPainterPath();
    ShapeKit::draw(p, spec.shape, r, spec.style, shapePen(spec),
                   QBrush(spec.fillColor), curve, spec.from, spec.to);
    p.end();
    return region;
}

QRect drawText(QImage& img, const TextSpec& spec) {
    if (img.isNull() || spec.rect.isEmpty() || spec.text.isEmpty()) return QRect();
    const QRect box = spec.rect.normalized().toAlignedRect()
                          .intersected(QRect(QPoint(0, 0), img.size()));
    if (box.isEmpty()) return QRect();

    QFont font(spec.fontFamily.isEmpty() ? QStringLiteral("Sans Serif") : spec.fontFamily);
    font.setPointSize(qMax(1, spec.pointSize));
    font.setBold(spec.bold);
    font.setItalic(spec.italic);
    font.setUnderline(spec.underline);

    QTextDocument doc;
    doc.setDefaultFont(font);
    if (spec.html) {
        doc.setHtml(spec.text);
    } else {
        doc.setPlainText(spec.text);
        QTextCursor cursor(&doc);
        cursor.select(QTextCursor::Document);
        QTextCharFormat format;
        format.setFont(font);
        format.setForeground(spec.color);
        format.setFontUnderline(spec.underline);
        cursor.mergeCharFormat(format);
        Qt::Alignment align = Qt::AlignLeft;
        if (spec.align.compare(QLatin1String("center"), Qt::CaseInsensitive) == 0)
            align = Qt::AlignHCenter;
        else if (spec.align.compare(QLatin1String("right"), Qt::CaseInsensitive) == 0)
            align = Qt::AlignRight;
        if (align != Qt::AlignLeft) {
            QTextBlockFormat block;
            block.setAlignment(align);
            cursor.select(QTextCursor::Document);
            cursor.mergeBlockFormat(block);
        }
    }
    doc.setPageSize(QSizeF(box.size()));

    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.translate(box.topLeft());
    p.setPen(spec.color);
    doc.drawContents(&p, QRectF(QPointF(0, 0), QSizeF(box.size())));
    p.end();
    return box.adjusted(-2, -2, 2, 2).intersected(QRect(QPoint(0, 0), img.size()));
}

} // namespace RasterOps
