#include "ui/mini_fader.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "ui/layout_metrics.h"
#include "ui/theme.h"

namespace rona::ui {

MiniFader::MiniFader(Role role, QWidget* parent) : QWidget(parent), role_(role) {
    setFixedHeight(metrics::kStripControlHeight);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    switch (role_) {
        case Role::Master: setToolTip(QStringLiteral("Layer master")); break;
        case Role::Audio: setToolTip(QStringLiteral("Audio volume")); break;
        case Role::Video: setToolTip(QStringLiteral("Video opacity")); break;
    }
}

void MiniFader::setValueSilent(int value) {
    value = std::clamp(value, 0, 100);
    if (value_ == value) return;
    value_ = value;
    update();
}

void MiniFader::setFromY(int y) {
    constexpr int kHandle = 22;
    const int travel = metrics::kStripControlHeight - kHandle;
    const float t = 1.0f - std::clamp(static_cast<float>(y - kHandle / 2), 0.0f,
                                      static_cast<float>(travel)) /
                               static_cast<float>(travel);
    const int next = std::clamp(static_cast<int>(std::lround(t * 100.0f)), 0, 100);
    if (next == value_) return;
    value_ = next;
    update();
    emit valueChanged(value_);
}

int MiniFader::handleTop() const {
    constexpr int kHandle = 22;
    return static_cast<int>(std::lround((100 - value_) / 100.0 * (height() - kHandle)));
}

QColor MiniFader::handleColor() const {
    QColor base;
    switch (role_) {
        case Role::Master: base = token("fader.master"); break;
        case Role::Audio: base = token("fader.audio"); break;
        case Role::Video: base = token("fader.video"); break;
    }
    if (role_ == Role::Master && value_ < 100) base = token("fader.masterLow");
    if (hover_ || dragging_) base = base.lighter(118);
    return base;
}

void MiniFader::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(rect(), token("fader.track"));

    const QRect handle(0, handleTop(), width(), 22);
    const QColor hc = handleColor();
    painter.fillRect(handle, hc);

    QFont font = painter.font();
    font.setPixelSize(metrics::kFontSm);
    font.setWeight(QFont::Normal);
    painter.setFont(font);
    const QColor textCol =
        (qGray(hc.rgb()) < 110 && qGray(token("text.primary").rgb()) < 110)
            ? token("text.onAccent")
            : token("text.primary");
    painter.setPen(textCol);
    const QChar letter = role_ == Role::Master ? QChar('M')
                         : role_ == Role::Audio ? QChar('A')
                                                : QChar('V');
    painter.drawText(handle, Qt::AlignCenter, QString(letter));
}

void MiniFader::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    emit pressed();
    dragging_ = true;
    setFromY(static_cast<int>(event->position().y()));
    update();
}

void MiniFader::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    setFromY(static_cast<int>(event->position().y()));
}

void MiniFader::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    dragging_ = false;
    update();
}

void MiniFader::mouseDoubleClickEvent(QMouseEvent* event) {
    event->accept();
    setValueSilent(100);
    emit valueChanged(100);
}

void MiniFader::wheelEvent(QWheelEvent* event) {
    const int step = (event->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    const int direction = event->angleDelta().y() > 0 ? 1 : -1;
    const int next = std::clamp(value_ + direction * step, 0, 100);
    if (next != value_) {
        setValueSilent(next);
        emit valueChanged(value_);
    }
    event->accept();
}

void MiniFader::enterEvent(QEnterEvent* event) {
    hover_ = true;
    update();
    QWidget::enterEvent(event);
}

void MiniFader::leaveEvent(QEvent* event) {
    hover_ = false;
    update();
    QWidget::leaveEvent(event);
}

} // namespace rona::ui
