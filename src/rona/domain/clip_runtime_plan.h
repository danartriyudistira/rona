#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rona/domain/model.h"

namespace rona::core {

/// Capability-driven runtime plan compiled from a Clip/ClipGraph. The Timeline, preview
/// panel and scheduler consume this generic plan instead of branching on clip source ids
/// or file extensions; future node/graph types only need to produce the same plan shape.
struct ClipRuntimePlan {
    uint64_t clipId = 0;
    bool hasVisual = false;
    bool hasAudio = false;
    bool hasMidi = false;
    bool loopable = true;
    bool timelineDriven = false; ///< graph carries a Timeline driver link/cable
    std::vector<std::string> audioAssets;
    std::vector<std::string> videoAssets;
    std::string previewAudioAsset; ///< first file-backed audio lane (waveform overlay)
    float midiLengthBeats = 0.0f;
    double durationSeconds = 0.0;
    int64_t durationTicks = 0;
};

/// Compiles the current clip (legacy fields or canonical ClipGraph, via the existing
/// ClipGraph adapters) into a ClipRuntimePlan. Pure data: no Qt/OBS/audio engine deps.
ClipRuntimePlan compileClipRuntimePlan(const Composition& composition, const Clip& clip);

/// Small capability helper used by the Timeline panel/model to classify preview kind
/// without inspecting source ids or extensions at the UI layer.
bool clipPlanIsMidiOnly(const ClipRuntimePlan& plan);
bool clipPlanIsAudioOnly(const ClipRuntimePlan& plan);

} // namespace rona::core
