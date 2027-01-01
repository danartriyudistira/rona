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

/// Overlap between two enabled Displays on the active Stage (Tab Input).
struct DisplayOverlapInfo {
    uint64_t screenA = 0;
    uint64_t screenB = 0;
    /// Axis-aligned intersection rectangle in normalized Stage coordinates.
    RectF stageRect{};
    /// Intersection dimensions in Stage pixels.
    float overlapWidthPx = 0.0f;
    float overlapHeightPx = 0.0f;
    /// True when one Display nearly covers the other (projector stack / unpositioned copy)
    /// rather than a side/top edge overlap.
    bool fullStack = false;
    /// Primary blend axis for partial overlaps: true = horizontal (left/right), false = vertical.
    bool horizontal = true;
    /// Recommended edge-blend fraction (0..0.5) of each Display's overlapping side.
    float recommendedFractionA = 0.0f;
    float recommendedFractionB = 0.0f;
    /// True when slices on both Displays already have soft-edge blending enabled across
    /// the overlapping side.
    bool blendConfigured = false;
};

/// Detects all pairwise Display overlaps on the active Stage so Tab Input can highlight
/// overlapping zones and suggest enabling Edge Blending.
std::vector<DisplayOverlapInfo> detectDisplayOverlaps(const StageProject& project);

/// Enables automatic soft-edge blending (`autoOverlap = true`) on slices of overlapping
/// Displays (filtered to pairs involving `screenId` when non-zero, or all overlapping pairs
/// when `screenId == 0`). Returns true if any slice was updated.
bool applyRecommendedEdgeBlend(StageProject& project, uint64_t screenId = 0);

} // namespace rona::stage
