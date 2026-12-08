#pragma once

#include <cstdint>

#include "core/model.h"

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

/// Base fit of `sourceW x sourceH` inside `compW x compH` for the clip's resize mode and
/// box, then the clip's scale and position applied. Rotation is stored, not baked in.
TransformRect clipItemRect(const Clip& clip, float compW, float compH, float sourceW,
                           float sourceH);

/// The fitted size before the clip's scale, so a scale drag can convert a pixel size back
/// into a percentage.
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
