#pragma once

#include <QSize>
#include <QWidget>

#include "rona/domain/transform.h"

class QScreen;

namespace rona {

class PreviewDisplay;

/// A clean program output: the taken program canvas drawn on one monitor. It starts as a
/// normal framed window and can expand to a frameless fullscreen output. No gizmo, no guides,
/// no interaction; the canvas keeps its own resolution.
class OutputWindow : public QWidget {
    Q_OBJECT

public:
    OutputWindow(void* source, int compW, int compH, QWidget* parent = nullptr);

    /// Opens on `screen`, either fullscreen (frameless) or as a framed window at the canvas
    /// aspect. `windowSize` empty means "pick a sensible size for the screen".
    void openOn(QScreen* screen, bool fullscreen, const QSize& windowSize = QSize());
    void setFullscreen(bool on);
    bool fullscreen() const { return requestedFullscreen_; }

    void setFitMode(rona::core::FitMode mode);
    rona::core::FitMode fitMode() const;
    PreviewDisplay* display() const { return display_; }
    QScreen* targetScreen() const { return screen_; }

signals:
    void closed();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    QSize windowedSizeFor(QScreen* screen) const;
    void applyWindowGeometry();

    PreviewDisplay* display_ = nullptr;
    QScreen* screen_ = nullptr;
    int compW_ = 16;
    int compH_ = 9;
    bool requestedFullscreen_ = false;
    QRect windowGeometry_;
};

} // namespace rona
