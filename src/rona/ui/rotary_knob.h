#pragma once

#include <QWidget>

namespace rona::ui {

/// A compact rotary knob (DAW-style), used for the 8 global Dashboard macro links.
/// Vertical drag changes the value (up = increase), Shift drag is fine, double-click resets,
/// and the mouse wheel steps by 1%. Paints a 270° sweep with a pointer and a value readout.
class RotaryKnob : public QWidget {
    Q_OBJECT

public:
    explicit RotaryKnob(QWidget* parent = nullptr);

    void setRange(int minimum, int maximum);
    void setValue(int value);
    int value() const { return value_; }
    void setTitle(const QString& title);

signals:
    void valueChanged(int value);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void applyFromDrag(int y, int startValue, bool fine);

    int minimum_ = 0;
    int maximum_ = 1000;
    int value_ = 0;
    int defaultValue_ = 0;
    QString title_;

    bool dragging_ = false;
    int dragStartY_ = 0;
    int dragStartValue_ = 0;
};

} // namespace rona::ui
