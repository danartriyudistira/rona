#include "rona/ui/rotary_knob.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "rona/ui/theme.h"

namespace rona::ui {

RotaryKnob::RotaryKnob(QWidget* parent) : QWidget(parent) {
    setFixedSize(54, 68);
    setCursor(Qt::SizeVerCursor);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover, true);
}

void RotaryKnob::setRange(int minimum, int maximum) {
    if (maximum <= minimum) maximum = minimum + 1;
    minimum_ = minimum;
    maximum_ = maximum;
    value_ = std::clamp(value_, minimum_, maximum_);
    defaultValue_ = minimum_;
    update();
}

void RotaryKnob::setValue(int value) {
    const int clamped = std::clamp(value, minimum_, maximum_);
    if (clamped == value_) return;
    value_ = clamped;
    update();
}

void RotaryKnob::setTitle(const QString& title) {
    if (title_ == title) return;
    title_ = title;
    update();
}

void RotaryKnob::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor accent = token("accent");
    const QColor text = token("text.primary");
    const QColor dim = token("text.dim");
    const QColor track = ui::themedColor("#1E1E24");

    // Knob body (top 48 px of the widget).
    const QRectF body(QRectF(3.0, 3.0, width() - 6.0, 48.0));
    const QPointF center = body.center();
    const double radius = body.width() * 0.40;
    const double tipRadius = radius * 0.82;
    const double ratio = (maximum_ == minimum_)
                             ? 0.0
                             : static_cast<double>(value_ - minimum_) /
                                   static_cast<double>(maximum_ - minimum_);

    // Track ring.
    QPen trackPen(track, 4.0);
    trackPen.setCapStyle(Qt::RoundCap);
    p.setPen(trackPen);
    p.setBrush(ui::themedColor("#141418"));
    p.drawEllipse(center, radius, radius);

    // Filled sweep (270°, from 225° to 495°).
    const double sweepDeg = ratio * 270.0;
    if (sweepDeg > 0.5) {
        QPainterPath arc;
        arc.arcMoveTo(center.x() - radius, center.y() - radius, radius * 2.0, radius * 2.0, 225.0);
        arc.arcTo(center.x() - radius, center.y() - radius, radius * 2.0, radius * 2.0, 225.0,
                  sweepDeg);
        QPen fillPen(accent, 4.0);
        fillPen.setCapStyle(Qt::RoundCap);
        p.setPen(fillPen);
        p.setBrush(Qt::NoBrush);
        p.drawPath(arc);
    }

    // Pointer.
    const double angleDeg = 225.0 + ratio * 270.0;
    const double rad = angleDeg * 3.14159265358979323846 / 180.0;
    const QPointF tip(center.x() + std::cos(rad) * tipRadius,
                      center.y() - std::sin(rad) * tipRadius);
    p.setPen(QPen(accent.lighter(120), 2.2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(center, tip);

    // Value text inside the knob.
    QFont valFont = p.font();
    valFont.setPixelSize(9);
    valFont.setBold(true);
    p.setFont(valFont);
    const int percent = static_cast<int>(std::lround(ratio * 100.0));
    p.setPen(text);
    p.drawText(QRectF(center.x() - radius * 0.62, center.y() - 7.0, radius * 1.24, 14.0),
               Qt::AlignCenter, QStringLiteral("%1").arg(percent));

    // Title + value below the knob.
    QFont titleFont = p.font();
    titleFont.setPixelSize(8);
    titleFont.setBold(false);
    p.setFont(titleFont);
    p.setPen(dim);
    const QFontMetrics fm(titleFont);
    const QString title = fm.elidedText(title_, Qt::ElideRight, width() - 4);
    p.drawText(QRectF(0.0, body.bottom() - 1.0, width(), 14.0), Qt::AlignHCenter | Qt::AlignTop,
               title);
}

void RotaryKnob::applyFromDrag(int y, int startValue, bool fine) {
    const double travel = fine ? 1200.0 : 150.0;
    const int delta = startValue - y; // up = positive
    const double span = static_cast<double>(maximum_ - minimum_);
    const double step = span / travel;
    const int next = std::clamp(startValue + static_cast<int>(std::lround(delta * step)),
                                minimum_, maximum_);
    if (next == value_) return;
    value_ = next;
    update();
    emit valueChanged(value_);
}

void RotaryKnob::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    dragging_ = true;
    dragStartY_ = static_cast<int>(event->position().y());
    dragStartValue_ = value_;
    event->accept();
}

void RotaryKnob::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    const bool fine = (event->modifiers() & Qt::ShiftModifier) != 0;
    applyFromDrag(static_cast<int>(event->position().y()), dragStartValue_, fine);
}

void RotaryKnob::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) dragging_ = false;
}

void RotaryKnob::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    value_ = defaultValue_;
    update();
    emit valueChanged(value_);
}

void RotaryKnob::wheelEvent(QWheelEvent* event) {
    const int delta = event->angleDelta().y();
    if (delta == 0) return;
    const bool fine = (event->modifiers() & Qt::ShiftModifier) != 0;
    const int step = fine ? 1 : 10;
    const int next = std::clamp(value_ + (delta > 0 ? step : -step), minimum_, maximum_);
    if (next == value_) return;
    value_ = next;
    update();
    emit valueChanged(value_);
    event->accept();
}

} // namespace rona::ui
