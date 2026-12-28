#include "ColorDialog.h"
#include "Theme.h"

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QSpinBox>
#include <QVBoxLayout>

#include <functional>

// Interactive SV (saturation/value) square + hue bar. Keeps its own HSV and
// reports changes through a plain callback (no Qt meta-object needed).
class RgbHsvPicker : public QWidget {
public:
    explicit RgbHsvPicker(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        const auto& t = Theme::tokens();
        setFixedSize(t.colorPickerSide + t.gap * 2,
                     t.colorPickerSide + t.colorPickerHueH + t.gap * 2 + t.pad);
        m_h = 0;
        m_s = 0;
        m_v = 255;
    }

    std::function<void(const QColor&)> onChanged;

    QColor color() const {
        return QColor::fromHsv(m_h, m_s, m_v);
    }

    void setColor(const QColor& c) {
        m_h = qBound(0, c.hsvHue() < 0 ? 0 : c.hsvHue(), 359);
        m_s = qBound(0, c.hsvSaturation(), 255);
        m_v = qBound(0, c.value(), 255);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& t = Theme::tokens();
        const int side = t.colorPickerSide;
        const int hueH = t.colorPickerHueH;
        const int pad = t.gap;
        const int hueTop = side + t.pad * 2;
        const QRectF sv(pad, pad, side, side);

        QLinearGradient horiz(sv.topLeft(), sv.topRight());
        horiz.setColorAt(0.0, Qt::white);
        horiz.setColorAt(1.0, QColor::fromHsv(m_h, 255, 255));
        p.fillRect(sv, horiz);

        QLinearGradient vert(sv.topLeft(), sv.bottomLeft());
        vert.setColorAt(0.0, QColor(0, 0, 0, 0));
        vert.setColorAt(1.0, QColor(0, 0, 0, 255));
        p.fillRect(sv, vert);

        p.setPen(QPen(t.canvasBorder, 1));
        p.drawRect(sv);

        const QPointF sx(sv.left() + side * (m_s / 255.0),
                         sv.top() + side * (1.0 - m_v / 255.0));
        const qreal handleR = t.gap + 1;
        p.setPen(QPen(t.handle, 1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(sx, handleR, handleR);
        p.setPen(QPen(t.handleOutline, 1));
        p.drawEllipse(sx, handleR + 0.5, handleR + 0.5);

        const QRectF hueBar(pad, hueTop, side, hueH);
        QLinearGradient hueGrad(hueBar.topLeft(), hueBar.topRight());
        for (int i = 0; i <= 6; ++i) {
            const int deg = i * 60;
            hueGrad.setColorAt(i / 6.0, QColor::fromHsv(deg, 255, 255));
        }
        p.fillRect(hueBar, hueGrad);
        p.setPen(QPen(t.canvasBorder, 1));
        p.drawRect(hueBar);

        const qreal hx = hueBar.left() + side * (m_h / 359.0);
        p.setPen(QPen(t.handle, 1));
        p.drawLine(QPointF(hx, hueBar.top()), QPointF(hx, hueBar.bottom()));
        p.setPen(QPen(t.handleOutline, 1));
        p.drawLine(QPointF(hx + 1, hueBar.top() + 1),
                   QPointF(hx + 1, hueBar.bottom() - 1));
    }

    void mousePressEvent(QMouseEvent* ev) override {
        setCursor(Qt::CrossCursor);
        pick(ev->pos());
        ev->accept();
    }

    void mouseMoveEvent(QMouseEvent* ev) override {
        if (ev->buttons() & Qt::LeftButton)
            pick(ev->pos());
        ev->accept();
    }

    void mouseReleaseEvent(QMouseEvent* ev) override {
        setCursor(Qt::ArrowCursor);
        ev->accept();
    }

private:
    void pick(const QPoint& pos) {
        const auto& t = Theme::tokens();
        const int side = t.colorPickerSide;
        const int hueH = t.colorPickerHueH;
        const int pad = t.gap;
        const int hueTop = side + t.pad * 2;
        // hue bar
        if (pos.y() >= hueTop && pos.y() <= hueTop + hueH) {
            const int h = qBound(0, int((pos.x() - pad) * 360.0 / side), 359);
            m_h = h;
            update();
            if (onChanged)
                onChanged(color());
            return;
        }
        // sv square
        if (pos.x() >= pad && pos.x() < pad + side &&
            pos.y() >= pad && pos.y() < pad + side) {
            const double x = qBound(0.0, (pos.x() - pad) / double(side), 1.0);
            const double y = qBound(0.0, (pos.y() - pad) / double(side), 1.0);
            m_s = int(x * 255);
            m_v = int((1.0 - y) * 255);
            update();
            if (onChanged)
                onChanged(color());
        }
    }

    int m_h;
    int m_s;
    int m_v;
};

ColorDialog::ColorDialog(const QColor& initial, QWidget* parent)
    : QDialog(parent), m_color(initial.isValid() ? initial : QColor("#000000")) {
    setWindowTitle(tr("Edit Colors"));
    setModal(true);
    const auto& t = Theme::tokens();
    setMinimumWidth(t.colorDialogMinW);

    m_picker = new RgbHsvPicker(this);
    m_picker->setColor(m_color);

    m_swatch = new QLabel(this);
    m_swatch->setObjectName("ColorSwatch");
    m_swatch->setFixedSize(t.colorSwatchW, t.colorSwatchH);
    m_swatch->setStyleSheet(QStringLiteral("background:%1;border:1px solid %2;")
                                .arg(m_color.name(), t.canvasBorder.name()));

    auto* hexLabel = new QLabel(tr("Hex:"), this);
    m_hex = new QLineEdit(m_color.name(), this);
    m_hex->setFixedWidth(t.hexFieldW);

    m_r = new QSpinBox(this);
    m_g = new QSpinBox(this);
    m_b = new QSpinBox(this);
    m_h = new QSpinBox(this);
    m_s = new QSpinBox(this);
    m_v = new QSpinBox(this);
    for (QSpinBox* sb : {m_r, m_g, m_b, m_s, m_v}) {
        sb->setRange(0, 255);
        sb->setFixedWidth(t.spinFieldW);
    }
    m_h->setRange(0, 359);
    m_h->setFixedWidth(t.spinFieldW);

    const QColor c0 = m_color;
    m_r->setValue(c0.red());
    m_g->setValue(c0.green());
    m_b->setValue(c0.blue());
    m_h->setValue(c0.hsvHue() < 0 ? 0 : c0.hsvHue());
    m_s->setValue(c0.hsvSaturation());
    m_v->setValue(c0.value());

    auto* rgbBox = new QGroupBox(tr("RGB"), this);
    auto* rgbLayout = new QGridLayout(rgbBox);
    rgbLayout->addWidget(new QLabel("Red", rgbBox), 0, 0);
    rgbLayout->addWidget(m_r, 0, 1);
    rgbLayout->addWidget(new QLabel("Green", rgbBox), 1, 0);
    rgbLayout->addWidget(m_g, 1, 1);
    rgbLayout->addWidget(new QLabel("Blue", rgbBox), 2, 0);
    rgbLayout->addWidget(m_b, 2, 1);

    auto* hsvBox = new QGroupBox(tr("HSV"), this);
    auto* hsvLayout = new QGridLayout(hsvBox);
    hsvLayout->addWidget(new QLabel(tr("Hue"), hsvBox), 0, 0);
    hsvLayout->addWidget(m_h, 0, 1);
    hsvLayout->addWidget(new QLabel(tr("Sat."), hsvBox), 1, 0);
    hsvLayout->addWidget(m_s, 1, 1);
    hsvLayout->addWidget(new QLabel(tr("Value"), hsvBox), 2, 0);
    hsvLayout->addWidget(m_v, 2, 1);

    auto* previewRow = new QHBoxLayout;
    previewRow->addWidget(m_swatch);
    previewRow->addWidget(hexLabel);
    previewRow->addWidget(m_hex, 1);
    previewRow->addStretch(1);

    auto* leftCol = new QVBoxLayout;
    leftCol->addLayout(previewRow);
    auto* boxRow = new QHBoxLayout;
    boxRow->addWidget(rgbBox);
    boxRow->addWidget(hsvBox);
    boxRow->addStretch(1);
    leftCol->addLayout(boxRow);
    leftCol->addStretch(1);

    auto* body = new QHBoxLayout;
    body->addWidget(m_picker);
    body->addSpacing(12);
    body->addLayout(leftCol, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok |
                                             QDialogButtonBox::Cancel,
                                         this);
    connect(buttons, &QDialogButtonBox::accepted, [this] {
        m_color = m_picker->color();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &ColorDialog::reject);

    auto* root = new QVBoxLayout(this);
    root->addLayout(body);
    root->addWidget(buttons);

    m_picker->onChanged = [this](const QColor&) { syncFromPicker(); };

    auto spinToPicker = [this] {
        if (m_updating) return;
        QColor c;
        if (sender() == m_h || sender() == m_s || sender() == m_v)
            c = QColor::fromHsv(m_h->value(), m_s->value(), m_v->value());
        else
            c = QColor(m_r->value(), m_g->value(), m_b->value());
        m_updating = true;
        m_picker->setColor(c);
        m_updating = false;
        syncFromPicker();
    };
    for (QSpinBox* sb : {m_r, m_g, m_b, m_h, m_s, m_v})
        connect(sb, qOverload<int>(&QSpinBox::valueChanged), this, spinToPicker);

    connect(m_hex, &QLineEdit::editingFinished, this, [this] {
        const QColor c(m_hex->text());
        if (c.isValid()) {
            m_updating = true;
            m_picker->setColor(c);
            m_updating = false;
            syncFromPicker();
        }
    });

    syncFromPicker();
}

void ColorDialog::syncFromPicker() {
    if (m_updating) return;
    m_updating = true;
    const QColor c = m_picker->color();
    m_r->setValue(c.red());
    m_g->setValue(c.green());
    m_b->setValue(c.blue());
    m_h->setValue(c.hsvHue() < 0 ? 0 : c.hsvHue());
    m_s->setValue(c.hsvSaturation());
    m_v->setValue(c.value());
    m_hex->setText(c.name().toUpper());
    const auto& t = Theme::tokens();
    m_swatch->setStyleSheet(QStringLiteral("background:%1;border:1px solid %2;")
                                .arg(c.name(), t.canvasBorder.name()));
    m_updating = false;
}

void ColorDialog::syncToPicker() {
    m_updating = true;
    m_picker->setColor(m_color);
    m_updating = false;
    syncFromPicker();
}