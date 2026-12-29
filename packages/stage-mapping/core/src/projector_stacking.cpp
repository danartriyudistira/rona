#include "stage_mapping/projector_stacking.h"

namespace rona::stage {

StackingResult autoAlignProjectorStack(StageProject& project, uint64_t nowMs) {
    (void)project;
    (void)nowMs;
    return StackingResult{false, false,
                          "Camera-based projector stacking is Phase 2 (opt-in) and not "
                          "implemented in this build; manual fine-tune remains editable."};
}

bool applyManualFineTune(StageProject& project, const ProjectorFineTune& adjustment) {
    if (project.projectorStacking.locked) return false;
    if (adjustment.displayId == 0) return false;
    for (ProjectorFineTune& stored : project.projectorStacking.fineTune) {
        if (stored.displayId == adjustment.displayId) {
            stored = adjustment;
            return true;
        }
    }
    project.projectorStacking.fineTune.push_back(adjustment);
    return true;
}

ProjectorFineTune storedFineTune(const StageProject& project, uint64_t displayId) {
    for (const ProjectorFineTune& tune : project.projectorStacking.fineTune)
        if (tune.displayId == displayId) return tune;
    ProjectorFineTune neutral;
    neutral.displayId = displayId;
    return neutral;
}

} // namespace rona::stage
