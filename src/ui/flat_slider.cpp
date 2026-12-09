#include "ui/flat_slider.h"

#include <QMouseEvent>
#include <QStyle>

namespace rona::ui {

FlatSlider::FlatSlider(Qt::Orientation orientation, QWidget* parent)
    : QSlider(orientation, parent) {
    setCursor(Qt::PointingHandCursor);
}

void FlatSlider::setValueFromPosition(qreal position) {
    const int extent = orientation() == Qt::Horizontal ? width() : height();
    const int pos = static_cast<int>(position);
    const int value = style()->sliderValueFromPosition(minimum(), maximum(), pos, extent,
                                                       orientation() == Qt::Vertical);
    setValue(value);
}

void FlatSlider::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QSlider::mousePressEvent(event);
        return;
    }
    setSliderDown(true);
    setValueFromPosition(orientation() == Qt::Horizontal ? event->position().x()
                                                         : event->position().y());
    event->accept();
}

void FlatSlider::mouseMoveEvent(QMouseEvent* event) {
    if (isSliderDown() && (event->buttons() & Qt::LeftButton)) {
        setValueFromPosition(orientation() == Qt::Horizontal ? event->position().x()
                                                             : event->position().y());
        event->accept();
        return;
    }
    QSlider::mouseMoveEvent(event);
}

void FlatSlider::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && isSliderDown()) {
        setSliderDown(false);
        event->accept();
        return;
    }
    QSlider::mouseReleaseEvent(event);
}

} // namespace rona::ui
