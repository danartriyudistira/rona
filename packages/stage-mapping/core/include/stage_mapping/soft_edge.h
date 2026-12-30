#pragma once

#include <map>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Soft-edge widths for one slice, in normalized slice UV space (left, right, top, bottom).
struct SoftEdgeWidths {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};

using SoftEdgeMap = std::map<uint64_t, SoftEdgeWidths>;

/// Paul Bourke edge-blend ramp, matching Resolume's Power/Luminance behavior: two
/// overlapping slices sum to one when luminance is 0.5.
/// Adapted from openVJ (GPL-3.0-or-later) output mapping.
float softEdgeRamp(float x, float power, float luminance);

/// Computes Resolume/openVJ-style automatic soft-edge widths from overlaps between
/// enabled slices' input regions on enabled screens. A slice with `blend.autoOverlap`
/// gets a fade on the side(s) facing an overlapping slice; slices showing the same area
/// or fully containing another do not blend (same rules as openVJ's `OutputSetup::soft_edges`).
SoftEdgeMap computeSoftEdgeWidths(const StageProject& project);

} // namespace rona::stage
