#pragma once

#include <cstdint>
#include <string>

#include "rona/domain/transform.h"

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

/// Mutes a clip's native audio without touching its video. Called when the clip stops
/// being the active clip of any output layer, so audio cannot outlive a clip switch.
void silenceClip(uint64_t clipId);

/// Queues `silenceClip` for the OBS video thread. Safe to call from the UI thread: it only
/// appends to a small list under the mix mutex, so it can never block on an OBS source
/// mutex or decoder restart.
void queueSilenceClip(uint64_t clipId);

/// Which frame a monitor shows: the live composition, the taken program, or an isolated view
/// of the clip being edited (Live mode preview).
enum class CanvasKind { Composition = 0, Program = 1, Selection = 2 };

/// Renders the requested canvas for this frame (cached per video frame) and draws it into
/// `region` inside a `viewW x viewH` view. Returns false when there is nothing to show.
bool drawCompositionFrame(const rona::core::FitRegion& region, int viewW, int viewH,
                          CanvasKind kind);
/// True while the composition canvas is the cached empty black frame (nothing active).
/// Monitors use it to pause their swap chains and CoreAnimation commits while idle.
bool compositionCanvasIdle();

/// Renders the requested canvas for this frame (cached per video frame) and returns the
/// finished GS texture as an opaque pointer, or nullptr. Must be called with the libobs
/// graphics context active; the texture is owned by the renderer.
void* renderCanvasTexture(CanvasKind kind, int previewWidth = 0);

/// Renders a single live OBS source (e.g. a browser page) fitted into `region` inside a
/// `viewW x viewH` view. Used by the interactive window, which shows the source itself
/// rather than a composition canvas.
bool drawSourceFrame(void* source, const rona::core::FitRegion& region, int viewW, int viewH);

/// Draws the transform gizmo for the clip being edited, on top of the frame. `region` is the
/// canvas area returned by drawCompositionFrame; the overlay works in view pixels. With
/// `requireSource` the gizmo is skipped when the clip has no live source (selection preview).
void drawTransformOverlay(const rona::core::FitRegion& region, int viewW, int viewH,
                          bool requireSource = false);

/// Thin frame around the canvas (plus an optional 90% safe area), for the edit monitor.
void drawCanvasGuide(const rona::core::FitRegion& region, int viewW, int viewH, bool safeArea);

} // namespace rona::render
