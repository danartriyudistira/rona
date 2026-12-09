#pragma once

#include <QSlider>

namespace rona::ui {

/// A QSlider that behaves like a Resolume parameter bar: clicking anywhere on the track
/// jumps the value there and the same press can be dragged, instead of page-stepping from
/// the groove and requiring a grab of the thin handle.
class FlatSlider : public QSlider {
    Q_OBJECT

public:
    explicit FlatSlider(Qt::Orientation orientation, QWidget* parent = nullptr);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void setValueFromPosition(qreal position);
};

} // namespace rona::ui
