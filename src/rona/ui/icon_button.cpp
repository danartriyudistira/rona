#include "rona/ui/icon_button.h"

#include <QPainter>
#include <QPainterPath>

#include <cmath>

#include "rona/ui/theme.h"

namespace rona::ui {

IconButton::IconButton(Icon icon, QWidget* parent) : QAbstractButton(parent), icon_(icon) {
    setFixedSize(12, 12);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::NoFocus);
}

void IconButton::setIconKind(Icon icon) {
    if (icon_ == icon) return;
    icon_ = icon;
    update();
}

void IconButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor colour = isDown() ? token("accent")
                          : hover_ ? token("text.primary")
                                   : token("text.dim");
    QPen pen(colour, 1.4);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    const QRectF r = rect().adjusted(1.5, 1.5, -1.5, -1.5);
    switch (icon_) {
        case Icon::Gear: {
            painter.drawEllipse(r.center(), 3.0, 3.0);
            for (int i = 0; i < 6; ++i) {
                const double a = i * 3.14159265 / 3.0;
                painter.drawLine(QPointF(r.center().x() + std::cos(a) * 4.2,
                                         r.center().y() + std::sin(a) * 4.2),
                                 QPointF(r.center().x() + std::cos(a) * 5.4,
                                         r.center().y() + std::sin(a) * 5.4));
            }
            break;
        }
        case Icon::Shuffle: {
            painter.drawLine(QPointF(1.5, 3.0), QPointF(9.5, 9.0));
            painter.drawLine(QPointF(1.5, 9.0), QPointF(9.5, 3.0));
            painter.drawLine(QPointF(7.0, 3.0), QPointF(10.0, 3.0));
            painter.drawLine(QPointF(10.0, 3.0), QPointF(10.0, 6.0));
            painter.drawLine(QPointF(7.0, 9.0), QPointF(10.0, 9.0));
            painter.drawLine(QPointF(10.0, 9.0), QPointF(10.0, 6.0));
            break;
        }
        case Icon::Previous: {
            QPolygonF triangle;
            triangle << QPointF(9.5, 2.5) << QPointF(9.5, 9.5) << QPointF(3.5, 6.0);
            painter.setBrush(colour);
            painter.drawPolygon(triangle);
            painter.drawLine(QPointF(2.0, 2.5), QPointF(2.0, 9.5));
            break;
        }
        case Icon::Play: {
            QPolygonF triangle;
            triangle << QPointF(3.0, 2.0) << QPointF(10.0, 6.0) << QPointF(3.0, 10.0);
            painter.setBrush(colour);
            painter.drawPolygon(triangle);
            break;
        }
        case Icon::Pause: {
            painter.setBrush(colour);
            painter.setPen(Qt::NoPen);
            painter.drawRect(QRectF(3.0, 2.0, 2.2, 8.0));
            painter.drawRect(QRectF(6.8, 2.0, 2.2, 8.0));
            break;
        }
        case Icon::Next: {
            QPolygonF triangle;
            triangle << QPointF(2.5, 2.5) << QPointF(2.5, 9.5) << QPointF(8.5, 6.0);
            painter.setBrush(colour);
            painter.drawPolygon(triangle);
            painter.drawLine(QPointF(10.0, 2.5), QPointF(10.0, 9.5));
            break;
        }
    }
}

void IconButton::enterEvent(QEnterEvent* event) {
    hover_ = true;
    update();
    QAbstractButton::enterEvent(event);
}

void IconButton::leaveEvent(QEvent* event) {
    hover_ = false;
    update();
    QAbstractButton::leaveEvent(event);
}

} // namespace rona::ui
