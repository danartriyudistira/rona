#pragma once

#include <cstdint>
#include <string>

#include "core/transform.h"

namespace rona::render {

/// Registers Rona's own libobs source types. Call once, after ObsHost::start().
void registerSources();

/// Returns the live OBS source for `clipId` with an added reference, or nullptr when the
/// clip has no source yet (not triggered). The caller must release it with
/// obs_source_release. `preview` is kept for API compatibility; the clip preview context no
/// longer exists.
void* acquireSource(uint64_t clipId, bool preview = false);

/// Registers a keyframe-dense proxy for a clip and switches any live source to it.
void setProxy(uint64_t clipId, const std::string& path);

/// Drops every registered proxy (used before a project replaces all clips).
void clearProxies();

/// Renders the composition for this frame (once per video frame, cached) and draws it into
/// `region` inside a `viewW x viewH` view. `program` selects the taken snapshot (what the
/// audience sees) instead of the live edit canvas. Returns false when there is no project.
bool drawCompositionFrame(const rona::core::FitRegion& region, int viewW, int viewH,
                          bool program);

/// Draws the transform gizmo for the clip being edited, on top of the frame. `region` is the
/// canvas area returned by drawCompositionFrame; the overlay works in view pixels.
void drawTransformOverlay(const rona::core::FitRegion& region, int viewW, int viewH);

/// Thin frame around the canvas (plus an optional 90% safe area), for the edit monitor.
void drawCanvasGuide(const rona::core::FitRegion& region, int viewW, int viewH, bool safeArea);

} // namespace rona::render
