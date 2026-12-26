#pragma once

#include <QPointF>
#include <QWidget>
#include <functional>

#include "rona/domain/transform.h"

struct obs_display;

class QContextMenuEvent;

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

    /// Draw `source()` itself (fitted into the widget) instead of the composition canvas.
    /// Used by the interactive window so the page is visible while it receives input.
    void setDrawSourceOnly(bool on) { drawSourceOnly_ = on; }
    bool drawSourceOnly() const { return drawSourceOnly_; }

    /// Forward mouse, wheel and keyboard input to `source` (an obs_source_t*).
    /// The widget does not own the reference. Pass nullptr to stop forwarding.
    /// Use for interactive sources such as Browser.
    void setInteractionSource(void* source);
    void* interactionSource() const { return interaction_; }

    /// When true the interaction source is assumed to be drawn fitted (letterboxed)
    /// inside this widget, so pointer coordinates are mapped inside the drawn area.
    void setInteractionFitted(bool fitted) { interactionFitted_ = fitted; }

    /// Called for every input event this widget forwards, with coordinates already
    /// mapped into the source. Used by the interact window to record a take.
    using InputRecorder = std::function<void(const char* type, int x, int y, int button,
                                             int delta)>;
    void setInputRecorder(InputRecorder recorder) { recorder_ = std::move(recorder); }

    /// Optional wheel hook for sources Rona can scroll directly (served HTML pages).
    /// Receives the wheel delta; return true when it consumed the event.
    using WheelHandler = std::function<bool(int deltaY)>;
    void setWheelHandler(WheelHandler handler) { wheelHandler_ = std::move(handler); }

    /// OBS-style transform editing: the preview monitor hit-tests and drags the selected
    /// clip. Coordinates are handed over in composition pixels.
    using TransformHandler = std::function<void(const QPointF&, Qt::KeyboardModifiers,
                                                Qt::MouseButton)>;
    void setTransformEditing(bool enabled);
    bool transformEditing() const { return transformEditing_; }
    void setCompositionSize(int width, int height);
    void setTransformHandlers(TransformHandler press, TransformHandler move,
                              TransformHandler release);
    bool mapToComposition(const QPoint& point, float& x, float& y) const;

    /// How the canvas is presented inside this monitor. Fit by default; the composition
    /// itself is never affected by a monitor's size or mode.
    void setFitMode(rona::core::FitMode mode);
    /// View zoom on top of the fit mode (mouse wheel). 1 = the fit mode's own scale.
    void setZoom(float zoom, float panX = 0.0f, float panY = 0.0f);
    void resetZoom();
    float zoom() const { return zoom_; }
    rona::core::FitMode fitMode() const { return fitMode_; }
    /// Canvas destination inside the widget, in the given size's pixels.
    rona::core::FitRegion canvasRegion(float viewW, float viewH) const;

    /// Draw the taken program snapshot instead of the live edit canvas.
    void setProgramCanvas(bool program) { programCanvas_ = program; }
    bool programCanvas() const { return programCanvas_; }
    /// Live-mode preview: show only the clip being edited, in canvas space.
    void setSelectionCanvas(bool selection) { selectionCanvas_ = selection; }
    bool selectionCanvas() const { return selectionCanvas_; }

    /// 90% safe-area guide, drawn on the edit monitor together with the canvas frame.
    void setShowSafeArea(bool on);
    bool showSafeArea() const { return showSafeArea_; }

    /// Display background (0xAARRGGBB). Outputs use pure black; monitors keep the panel tone.
    void setBackgroundColor(uint32_t argb);
    /// Recreate the libobs swap chain after a layout change moved the widget. A stale
    /// display keeps its old window size and renders clipped/offset frames.
    void restartDisplay();
    /// Pause/resume presenting the libobs swap chain while the composition is idle.
    /// MainWindow re-syncs this state every UI tick (active clips, preview selection or
    /// Studio program), so a dock move can never leave an active monitor black.
    void setDisplayPaused(bool paused);
    bool displayPaused() const { return displayPaused_; }

    /// Called when the fit mode changes (the header label follows it).
    using FitModeCallback = std::function<void()>;
    void setOnFitModeChanged(FitModeCallback callback) { fitModeChanged_ = std::move(callback); }

    /// The preview monitor uses its right-click fit menu for the selected clip's resize
    /// mode instead of the monitor's own presentation.
    void setClipTransformMenu(bool on) { clipTransformMenu_ = on; }
    /// Off for the composition monitor: its right-click menu must not offer Fit/Fill/etc.
    void setMonitorFitMenu(bool on) { monitorFitMenu_ = on; }
    void setClipFitModeProvider(std::function<rona::core::FitMode()> provider) {
        clipFitProvider_ = std::move(provider);
    }
    void setOnClipFitMode(std::function<void(rona::core::FitMode)> callback) {
        clipFitSetter_ = std::move(callback);
    }

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    /// libobs paints this native window itself (WA_PaintOnScreen). On macOS Qt 6 otherwise
    /// calls QWidget::paintEngine() on every expose and logs a warning; returning null keeps
    /// the same behaviour silently.
    QPaintEngine* paintEngine() const override { return nullptr; }
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void ensureDisplay();
    void releaseDisplay();
    void updateViewSize();
    static void drawCallback(void* param, uint32_t cx, uint32_t cy);

    bool mapToSource(const QPoint& point, int32_t& x, int32_t& y) const;
    void sendButton(QMouseEvent* event, bool up);
    void sendKey(QKeyEvent* event, bool up);

    obs_display* display_ = nullptr;
    /// Native window the current libobs display was created for. restartDisplay() only
    /// recreates the swap chain when this actually changes; a dock move/resize keeps the
    /// same NSView and just re-syncs the size (no destroy/create flash).
    WId displayWinId_ = 0;
    bool restartScheduled_ = false;
    bool displayPaused_ = false;
    void* source_ = nullptr;
    void* interaction_ = nullptr;
    bool interactionFitted_ = true;
    InputRecorder recorder_;
    WheelHandler wheelHandler_;
    bool pointerInside_ = false;

    // Transform editing (preview monitor only).
    bool transformEditing_ = false;
    int compW_ = 0;
    int compH_ = 0;
    bool drawSourceOnly_ = false;
    /// Backbuffer size in device pixels, kept in sync by resize/show (the draw callback runs
    /// on libobs's graphics thread and must not query Qt).
    int viewW_ = 0;
    int viewH_ = 0;
    int fitLogW_ = 0;
    int fitLogH_ = 0;
    int fitLogCanvasW_ = 0;
    int fitLogCanvasH_ = 0;
    bool showSafeArea_ = false;
    uint32_t background_ = 0xFF101014u;
    FitModeCallback fitModeChanged_;
    bool clipTransformMenu_ = false;
    bool monitorFitMenu_ = true;
    std::function<rona::core::FitMode()> clipFitProvider_;
    std::function<void(rona::core::FitMode)> clipFitSetter_;
    rona::core::FitMode fitMode_ = rona::core::FitMode::Fit;
    float zoom_ = 1.0f;
    float panX_ = 0.0f;
    float panY_ = 0.0f;
    bool panning_ = false;
    QPoint panStartPos_;
    float panStartX_ = 0.0f;
    float panStartY_ = 0.0f;
    bool programCanvas_ = false;
    bool selectionCanvas_ = false;
    TransformHandler transformPress_;
    TransformHandler transformMove_;
    TransformHandler transformRelease_;
};

} // namespace rona
