#pragma once

#include <QWidget>

#include "core/transform.h"

class QScreen;

namespace rona {

class PreviewDisplay;

/// A clean program output: the composition canvas drawn full screen on one monitor.
/// It has no gizmo, no guides and no interaction; the canvas keeps its own resolution and
/// the window only decides where and how large it is shown.
class OutputWindow : public QWidget {
    Q_OBJECT

public:
    OutputWindow(void* source, int compW, int compH, QWidget* parent = nullptr);

    void openOn(QScreen* screen);
    void setFitMode(rona::core::FitMode mode);
    rona::core::FitMode fitMode() const;
    PreviewDisplay* display() const { return display_; }
    QScreen* targetScreen() const { return screen_; }

signals:
    void closed();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    PreviewDisplay* display_ = nullptr;
    QScreen* screen_ = nullptr;
};

} // namespace rona
