#pragma once

#include <QAbstractButton>

namespace rona::ui {

/// A 12 x 12 icon button painted with QPainter (no image assets).
class IconButton : public QAbstractButton {
    Q_OBJECT

public:
    enum class Icon { Gear, Shuffle, Previous, Play, Pause, Next };

    IconButton(Icon icon, QWidget* parent = nullptr);

    void setIconKind(Icon icon);
    QSize sizeHint() const override { return QSize(12, 12); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    Icon icon_;
    bool hover_ = false;
};

} // namespace rona::ui
