#pragma once

#include <string>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Phase 2 status for camera-based projector stacking. The contract is intentionally a
/// stub: configuration + manual fine-tune lock already round-trip through `.rsm`, while
/// automatic marker alignment is gated behind an explicit future opt-in.
struct StackingResult {
    bool implemented = false;
    bool applied = false;
    std::string message;
};

/// Returns `implemented = false`; auto-align is Phase 2 and never runs implicitly.
StackingResult autoAlignProjectorStack(StageProject& project, uint64_t nowMs = 0);

/// Applies manual fine-tune when the configuration is unlocked. When locked, the stored
/// values are the source of truth and updates are rejected so rig vibrations / auto
/// exposure cannot silently overwrite a tuned stacking.
bool applyManualFineTune(StageProject& project, const ProjectorFineTune& adjustment);

/// Looks up the stored fine-tune for a display, or returns neutral values.
ProjectorFineTune storedFineTune(const StageProject& project, uint64_t displayId);

} // namespace rona::stage
