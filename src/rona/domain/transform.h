#pragma once

#include <cstdint>

#include "rona/domain/model.h"

namespace rona::core {

/// Placement of one clip's source inside the composition, in composition pixels.
///
/// Resize / Box W/H produce the base fit (`w`, `h`); the transform scales that result and
/// moves its centre. Rotation is applied by the renderer around the item's anchor.
struct TransformRect {
    float cx = 0.0f; ///< centre x in composition pixels
    float cy = 0.0f; ///< centre y in composition pixels
    float w = 0.0f;  ///< displayed width
    float h = 0.0f;  ///< displayed height
    float rotation = 0.0f; ///< degrees, clockwise
};

enum class TransformHandle : int {
    None = 0,
    Move,
    NW,
    N,
    NE,
    E,
    SE,
    S,
    SW,
    W,
};

struct TransformPoint {
    float x = 0.0f;
    float y = 0.0f;
};

/// How a canvas is presented inside a view (a monitor, an output window).
enum class FitMode : int {
    Fit = 0,      ///< whole canvas visible, letterbox/pillarbox bars
    Fill = 1,     ///< canvas covers the view, edges cropped
    Stretch = 2,  ///< canvas fills the view exactly; the only mode that changes aspect
    OneToOne = 3, ///< canvas pixels map 1:1 to view pixels, centred and possibly cropped
};

/// Destination rectangle of the canvas inside a view, in view pixels. Origin top-left.
/// Fill and OneToOne can extend outside the view (negative x/y, larger w/h); the caller
/// clips the drawing.
struct FitRegion {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool valid() const { return w > 0.0f && h > 0.0f; }
};

/// The single source of truth for canvas presentation. Used by the renderer, the monitor
/// hit-testing and (later) the output windows, so they can never disagree.
FitRegion fitRegion(float canvasW, float canvasH, float viewW, float viewH, FitMode mode);

/// English label for the UI ("Fit", "Fill", "1:1", "Stretch").
const char* fitModeName(FitMode mode);

/// The transform subset of a clip, without the source JSON/modulation. The render thread
/// computes geometry from this each frame instead of copying a whole Clip.
struct ClipGeometry {
    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float scale_x = 100.0f;
    float scale_y = 100.0f;
    float rotation_z = 0.0f;
    int width = 0;
    int height = 0;
    int resize_mode = 1;
};

/// Base fit of `sourceW x sourceH` inside `compW x compH` for the clip's resize mode and
/// box, then the clip's scale and position applied. Rotation is stored, not baked in.
TransformRect clipItemRect(const ClipGeometry& geometry, float compW, float compH,
                           float sourceW, float sourceH);
TransformRect clipItemRect(const Clip& clip, float compW, float compH, float sourceW,
                           float sourceH);

/// The fitted size before the clip's scale, so a scale drag can convert a pixel size back
/// into a percentage.
void clipBaseSize(const ClipGeometry& geometry, float compW, float compH, float sourceW,
                  float sourceH, float& width, float& height);
void clipBaseSize(const Clip& clip, float compW, float compH, float sourceW, float sourceH,
                  float& width, float& height);

/// Applies a scale drag: `pointer` is the cursor in composition pixels. The opposite
/// corner/edge stays fixed; `keepAspect` (Shift) preserves the rect's aspect ratio.
TransformRect scaleRect(const TransformRect& rect, TransformHandle handle, float pointerX,
                        float pointerY, bool keepAspect, bool fromCenter);

/// Centre of a handle in composition pixels (`Move` returns the rect centre).
TransformPoint handlePosition(const TransformRect& rect, TransformHandle handle);

/// Handle under a composition-space point, or `Move` when the point is inside the rect.
/// `tolerance` is in composition pixels (callers scale it from screen pixels).
TransformHandle hitTest(const TransformRect& rect, float x, float y, float tolerance);

/// Offset that pulls the rect's edges or centre onto the canvas edges, centre, or thirds.
struct SnapOffset {
    float dx = 0.0f;
    float dy = 0.0f;
    bool snappedX = false;
    bool snappedY = false;
};
SnapOffset snapOffset(const TransformRect& rect, float compW, float compH, float threshold);

/// Handles in the order the gizmo draws them (corners and edges, without Move).
constexpr TransformHandle kTransformHandles[] = {
    TransformHandle::NW, TransformHandle::N,  TransformHandle::NE, TransformHandle::E,
    TransformHandle::SE, TransformHandle::S,  TransformHandle::SW, TransformHandle::W,
};

} // namespace rona::core
