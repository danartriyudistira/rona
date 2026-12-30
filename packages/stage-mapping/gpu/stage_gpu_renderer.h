#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "stage_mapping/compositor.h"
#include "stage_mapping/types.h"

namespace rona::stage {

enum class StageGpuView {
    Stage,         ///< Stage composition preview (Stage tab + Input tab background)
    ScreenPreview, ///< Selected Screen preview (Output tab)
    ScreenOutput,  ///< Clean full-window output (StageOutputWindow)
};

/// libobs GPU implementation of the Stage -> Input -> Output pipeline.
///
/// The headless `StageProject` remains the source of truth; this adapter compiles it to
/// libobs `gs_effect` passes and renders on the libobs graphics thread (inside obs_display
/// callbacks). UI transforms only push a new scene snapshot and mark the revision dirty;
/// no pixel work happens on the Qt thread. The CPU `StageCompositor` stays as fallback.
class StageGpuRenderer {
public:
    StageGpuRenderer();
    ~StageGpuRenderer();
    StageGpuRenderer(const StageGpuRenderer&) = delete;
    StageGpuRenderer& operator=(const StageGpuRenderer&) = delete;

    /// Starts/reuses libobs. Returns false when GPU rendering cannot run (build without
    /// libobs or runtime startup failure); the editor then keeps using the CPU renderer.
    bool start(std::string* error = nullptr);
    bool available() const;

    /// UI thread: publish a new immutable scene snapshot (project + source frame refs).
    void setScene(StageProject project,
                  std::map<uint64_t, std::shared_ptr<const Image>> sourceFrames,
                  std::shared_ptr<const Image> baseFrame,
                  std::map<uint64_t, TestPatternMode> screenModes = {});

    /// UI thread: queue a transparent RGBA overlay (gizmos, handles, text) for a canvas key.
    void setOverlay(const std::string& key, int width, int height, uint64_t version,
                    std::vector<uint8_t> rgba);
    void clearOverlay(const std::string& key);

    /// libobs graphics thread (inside an obs_display draw callback): render / present the
    /// requested view. `insetPx` is the letterbox inset for preview canvases (physical px).
    void drawView(const std::string& overlayKey, StageGpuView view, uint64_t screenId,
                  int viewW, int viewH, float insetPx);

    /// Optional synchronous readback for diagnostics/selftests (enters graphics itself).
    bool readScreenImage(uint64_t screenId, Image& out);

    double measuredFps() const;
    /// UI thread: last rendered Stage composition stats (same semantics as the CPU path).
    CompositeStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rona::stage
