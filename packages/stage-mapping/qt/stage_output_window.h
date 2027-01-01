#pragma once

#include <QImage>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>

#include "stage_gpu_display.h"
#include "stage_mapping/types.h"

class QScreen;

namespace rona::stage {

class StageGpuRenderer;

/// Clean live output for one mapped display. Top-level and independent from any editor
/// layout so closing/hiding the editor (or RONA's UI) never darkens the output.
///
/// The window hosts a libobs obs_display and presents the screen `gs_texture_t` directly
/// (same path as RONA's output windows); Render Info is a GPU-composited overlay texture.
class StageOutputWindow : public QWidget {
public:
    explicit StageOutputWindow(uint64_t displayId, QWidget* parent = nullptr);
    ~StageOutputWindow() override;

    uint64_t displayId() const { return displayId_; }
    void setGpuBackend(std::shared_ptr<StageGpuRenderer> gpu, uint64_t screenId);
    bool gpuActive() const { return static_cast<bool>(gpu_); }
    /// CPU fallback frame path (ignored when the libobs GPU backend is active).
    void setStageFrame(Image frame);
    void clearFrame();
    void update();
    void openOnScreen(QScreen* screen, bool fullscreen);
    void setDisplayName(const QString& name);
    /// WATCHOUT-style Render Info overlay drawn on top of the output.
    void setRenderInfo(bool enabled, const QString& caption = QString());
    /// Screen pixel size shown in the Render Info overlay.
    void setGpuResolution(int width, int height);
    double measuredFps() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    void ensureGpuDisplay();
    void rebuildGpuOverlay();
    uint64_t displayId_ = 0;
    QImage image_;
    bool fullscreen_ = false;
    bool renderInfo_ = false;
    QString renderInfoCaption_;
    int resolutionW_ = 0;
    int resolutionH_ = 0;
    mutable std::mutex frameTimesMutex_;
    std::deque<qint64> frameTimesNs_;
    std::shared_ptr<StageGpuRenderer> gpu_;
    StageGpuDisplay gpuDisplay_;
    uint64_t gpuScreenId_ = 0;
    std::string gpuOverlayKey_;
    uint64_t overlayVersion_ = 0;
    unsigned long long gpuWinId_ = 0;
};

} // namespace rona::stage
