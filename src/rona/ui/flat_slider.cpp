#include "rona/ui/flat_slider.h"

#include <QMouseEvent>
#include <QStyle>

#include <algorithm>
#include <cmath>

namespace rona::ui {

FlatSlider::FlatSlider(Qt::Orientation orientation, QWidget* parent)
    : QSlider(orientation, parent) {
    setCursor(Qt::PointingHandCursor);
    // The QSS groove is 20 px tall; ask Qt for that much room so compact grids cannot
    // squeeze the bar into a thin line.
    setMinimumHeight(20);
}

void FlatSlider::setValueFromPosition(qreal position) {
    const int extent = std::max(1, orientation() == Qt::Horizontal ? width() : height());
    const double ratio = std::clamp(static_cast<double>(position) / extent, 0.0, 1.0);
    const double t = (orientation() == Qt::Vertical) ? (1.0 - ratio) : ratio;
    const int span = maximum() - minimum();
    const int next = minimum() + static_cast<int>(std::lround(span * t));
    setValue(std::clamp(next, minimum(), maximum()));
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
