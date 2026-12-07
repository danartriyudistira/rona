#pragma once

#include <QWidget>
#include <functional>

struct obs_display;

namespace rona {

/// A native child window that libobs renders into, the standalone equivalent of
/// OBS's OBSQTDisplay. Paint is done by libobs on its graphics thread; Qt only owns
/// the window handle.
class PreviewDisplay : public QWidget {
    Q_OBJECT

public:
    explicit PreviewDisplay(QWidget* parent = nullptr);
    ~PreviewDisplay() override;

    /// The source to draw. Pass an obs_source_t*, or nullptr to draw nothing.
    void setSource(void* source);
    void* source() const { return source_; }

    /// Forward mouse, wheel and keyboard input to `source` (an obs_source_t*).
    /// The widget does not own the reference. Pass nullptr to stop forwarding.
    /// Use for interactive sources such as Browser.
    void setInteractionSource(void* source);
    void* interactionSource() const { return interaction_; }

    /// When true the interaction source is assumed to be drawn fitted (letterboxed)
    /// inside this widget, so pointer coordinates are mapped inside the drawn area.
    void setInteractionFitted(bool fitted) { interactionFitted_ = fitted; }

    /// Only the monitors that own the composition viewport should report their size.
    /// Secondary windows (the interact window) must not: they would change how every
    /// other display fits the composition.
    void setDrivesOutputSize(bool drives) { drivesOutputSize_ = drives; }

    /// Called for every input event this widget forwards, with coordinates already
    /// mapped into the source. Used by the interact window to record a take.
    using InputRecorder = std::function<void(const char* type, int x, int y, int button,
                                             int delta)>;
    void setInputRecorder(InputRecorder recorder) { recorder_ = std::move(recorder); }

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void ensureDisplay();
    void releaseDisplay();
    static void drawCallback(void* param, uint32_t cx, uint32_t cy);

    bool mapToSource(const QPoint& point, int32_t& x, int32_t& y) const;
    void sendButton(QMouseEvent* event, bool up);
    void sendKey(QKeyEvent* event, bool up);

    obs_display* display_ = nullptr;
    void* source_ = nullptr;
    void* interaction_ = nullptr;
    bool interactionFitted_ = true;
    bool drivesOutputSize_ = true;
    InputRecorder recorder_;
    bool pointerInside_ = false;
};

} // namespace rona
