#pragma once

#include <QWidget>

namespace rona::ui {

/// Vertical M/A/V fader: a full-height track with a 20 x 22 px handle that carries the
/// letter, matching the measured Resolume strip. Wheel, drag and double-click reset.
class MiniFader : public QWidget {
    Q_OBJECT

public:
    enum class Role { Master, Audio, Video };

    explicit MiniFader(Role role, QWidget* parent = nullptr);

    int value() const { return value_; }
    void setValueSilent(int value);
    QSize sizeHint() const override { return QSize(20, 67); }

signals:
    void valueChanged(int value);
    void pressed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void setFromY(int y);
    int handleTop() const;
    QColor handleColor() const;

    Role role_;
    int value_ = 100;
    bool dragging_ = false;
    bool hover_ = false;
};

} // namespace rona::ui
