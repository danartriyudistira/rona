#pragma once

#include <cstdint>

namespace rona::render {

/// Provider-owned transport state for one Timeline placement lifecycle. ClipLane providers
/// publish timing on start/seek/loop/play and retire it on stop; host code resolves the state
/// by placement id (also for Studio program snapshots) instead of reading placement fields
/// from LayerRuntime.
struct TimelineLaneState {
    uint64_t layerId = 0;
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    int layerIndex = -1;
    int64_t clipStartTick = 0;
    double clipOffsetSeconds = 0.0;
    int64_t seekSerial = 0;
    bool placementLoop = false;
    bool active = false;
    bool playing = false;
    bool paused = false;
};

bool timelineLaneStateForPlacement(uint64_t placementId, TimelineLaneState& out);
void setTimelineLaneState(const TimelineLaneState& state);
void clearAllTimelineLaneStates();

} // namespace rona::render
