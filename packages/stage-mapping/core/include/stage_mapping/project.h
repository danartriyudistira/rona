#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "stage_mapping/types.h"

namespace rona::stage {

struct ProjectResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
};

/// Serializes a StageProject to the `.rsm` JSON contract. Never throws.
nlohmann::json projectToJson(const StageProject& project);

/// Parses a `.rsm` JSON document. Returns false and fills `error` on malformed input;
/// unknown source kinds or invalid references are reported by validateProject().
bool projectFromJson(const nlohmann::json& json, StageProject& out, std::string* error = nullptr);

/// Atomic write: temp file next to destination, then rename.
ProjectResult saveRsm(const std::string& path, const StageProject& project);

/// Read + parse + normalize + validate. `out` is only replaced on success.
ProjectResult loadRsm(const std::string& path, StageProject& out);

/// Resolve a `.rsm` reference stored in `.rona` relative to the `.rona` file directory.
std::string resolveRsmPath(const std::string& ronaProjectPath, const std::string& rsmReference);

/// Suggest a relative `.rsm` reference for storing inside `.rona` when both paths share a
/// directory tree; otherwise returns the absolute path unchanged.
std::string referencePathForRona(const std::string& ronaProjectPath, const std::string& rsmPath);

/// Update display definitions from an enumerated topology: existing displays keep their
/// stable ID (matched by name/index), new monitors are appended enabled, missing monitors
/// are kept (disabled) so saved slices never lose their target display.
void syncDisplayTopology(StageProject& project, const std::vector<DisplayDef>& topology);

/// Screen patching helpers (Resolume/WATCHOUT-style right-click Output Device):
/// - Virtual Output keeps the screen's current resolution.
/// - Spout / NDI set output name (defaults to the screen name).
/// - Display assigns a physical monitor (geometry/size/index) and returns any other
///   Display screen that was using that monitor back to Virtual Output, because one
///   physical output can only belong to one screen.
bool patchScreenVirtual(StageProject& project, uint64_t screenId);
bool patchScreenStream(StageProject& project, uint64_t screenId, ScreenOutputType type,
                       const std::string& streamName = {});
bool patchScreenDisplay(StageProject& project, uint64_t screenId, const DisplayDef& display);

/// Native Stage-space footprint of `screen` on `stage` (normalized 0..1 Stage coordinates,
/// unrotated rect; may be < 1 when Stage is larger than Display or > 1 when smaller).
RectF screenStageRect(const ScreenDef& screen, const StageDef& stage);

/// Four Stage-UV corners (TL, TR, BR, BL) of `screen` on `stage`, including `stageRotationDeg`.
std::array<Point2f, 4> screenStageCorners(const ScreenDef& screen, const StageDef& stage);

/// Remaps every slice owned by `screenId` from the Display's previous Stage rect/rotation
/// into its current `screenStageRect` / `stageRotationDeg`, keeping relative sub-slices intact.
void syncScreenSlicesToStageTransform(StageProject& project, uint64_t screenId,
                                      const RectF& oldStageRect, float oldRotationDeg);

/// Snaps all slices owned by `screenId` (creating one if none exists) to match the Display's
/// exact native footprint and rotation on the active Stage.
void matchScreenSlicesToDisplay(StageProject& project, uint64_t screenId);

} // namespace rona::stage
