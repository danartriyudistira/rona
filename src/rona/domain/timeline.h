#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "types.h"

namespace rona::core {

using json = nlohmann::json;

struct Composition;
struct Clip;
struct Layer;

/// Timeline time is stored as integer ticks. 1 beat (quarter note) = 1920 ticks.
inline constexpr int kTimelinePpq = 1920;
inline constexpr int kTimelineVersion = 1;

inline constexpr double timelineTicksToBeat(int64_t ticks) {
    return static_cast<double>(ticks) / static_cast<double>(kTimelinePpq);
}

inline constexpr int64_t timelineBeatToTicks(double beat) {
    return static_cast<int64_t>(beat * static_cast<double>(kTimelinePpq) +
                                (beat >= 0.0 ? 0.5 : -0.5));
}

/// Beat-linear mapping from Timeline ticks to media seconds at a given project BPM.
inline double timelineTicksToSeconds(int64_t ticks, double bpm) {
    if (!(bpm > 1.0) || !std::isfinite(bpm)) bpm = 120.0;
    return timelineTicksToBeat(ticks) * 60.0 / bpm;
}

/// Effective play mode for a clip driven by a Timeline placement. A looping placement
/// loop-extends the media for the whole placement length regardless of the clip's own mode.
inline PlayMode timelineEffectivePlayMode(PlayMode clipMode, bool placementLoop) {
    return placementLoop ? PlayMode::Loop : clipMode;
}

struct TimelineMarker {
    uint64_t id = 0;
    int64_t tick = 0;
    std::string name;
    int color = 0;

    bool operator==(const TimelineMarker&) const = default;
};

struct TimelineLoop {
    bool enabled = false;
    int64_t startTick = 0;
    int64_t endTick = 0;

    bool operator==(const TimelineLoop&) const = default;
};

/// One Timeline instance of a clip. `clipId` refers to a clip in the composition pool
/// (`Composition::clips`), `layerId` to a stable `Layer::id`.
struct Placement {
    uint64_t id = 0;
    uint64_t clipId = 0;
    uint64_t layerId = 0;
    int64_t startTick = 0;
    int64_t lengthTicks = 0;
    int64_t offsetTick = 0;
    bool loop = false;
    std::string label;

    int64_t endTick() const { return startTick + lengthTicks; }
    bool operator==(const Placement&) const = default;
};

struct Timeline {
    int version = kTimelineVersion;
    int ppq = kTimelinePpq;
    TimelineLoop loop;
    std::vector<TimelineMarker> markers;
    std::vector<Placement> placements;

    bool empty() const {
        return placements.empty() && markers.empty() && !loop.enabled;
    }
    /// Song duration = end of the latest placement (0 when empty).
    int64_t durationTicks() const;
    bool operator==(const Timeline&) const = default;
};

void to_json(json& j, const TimelineMarker& v);
void from_json(const json& j, TimelineMarker& v);
void to_json(json& j, const TimelineLoop& v);
void from_json(const json& j, TimelineLoop& v);
void to_json(json& j, const Placement& v);
void from_json(const json& j, Placement& v);
void to_json(json& j, const Timeline& v);
void from_json(const json& j, Timeline& v);

/// One named Timeline sequence (page/tab). Pages share Composition::clips (pool) and
/// Composition::layers; each page owns placements/markers/loop. Order in
/// Composition::timeline_pages is the tab order.
struct TimelinePage {
    uint64_t id = 0;
    std::string name;
    int color = 0;
    Timeline timeline;

    bool operator==(const TimelinePage&) const = default;
};

void to_json(json& j, const TimelinePage& v);
void from_json(const json& j, TimelinePage& v);

/// Half-open overlap test: [start, end).
bool timelineRangesOverlap(int64_t aStart, int64_t aLength, int64_t bStart, int64_t bLength);
/// True when both placements sit on the same layerId and their tick ranges intersect.
bool placementOverlaps(const Placement& a, const Placement& b);
/// True when `candidate` collides with any placement on its layer (excluding ignoreId).
bool placementConflicts(const Timeline& timeline, const Placement& candidate,
                        uint64_t ignorePlacementId = 0);

/// Structural + referential validation. Returns false and fills `error` on the first
/// problem: unsupported ppq/version, zero/duplicate ids, missing pool clip or layer,
/// invalid ticks, overlap on the same layer, or invalid loop range.
bool validateTimeline(const Timeline& timeline, const Composition& composition,
                      std::string* error = nullptr);

/// True when `clipId` may be placed on `layerId`. A clip that lives in Session/deck slots
/// belongs to those layer(s) and cannot be placed on another layer; a pool-only clip with
/// no slot membership is allowed anywhere until assigned.
bool clipAllowedOnLayer(const Composition& composition, uint64_t clipId, uint64_t layerId);

/// Deterministic repair used by project load and before saving a v3 project:
/// - assigns missing layer ids (`ensureLayerIds`) and adds grid/deck clips to the pool,
/// - assigns unique non-zero marker/placement ids from `Composition.next_id`,
/// - clamps invalid ticks, removes orphans and later overlapping placements,
/// - clamps loop ticks and sorts markers/placements.
/// Optional `log` receives one human-readable line per repair/drop.
void repairTimeline(Timeline& timeline, Composition& composition,
                    std::vector<std::string>* log = nullptr);

/// Copies every clip definition from Session layers/decks into `Composition::clips` (keyed
/// by clip id). Existing pool entries are kept. Returns the number of added clips.
size_t buildClipPool(Composition& composition);

// --- Multi-timeline pages (additive; single-page projects stay compatible). ---
// Invariants when timeline_pages is non-empty: active_timeline_id names an existing page,
// and Composition::timeline mirrors the active page timeline. Helper functions below keep
// the mirror consistent; UI/runtime edits should use commit/sync around page switches.

TimelinePage* findTimelinePage(Composition& composition, uint64_t pageId);
const TimelinePage* findTimelinePage(const Composition& composition, uint64_t pageId);
TimelinePage* activeTimelinePage(Composition& composition);
const TimelinePage* activeTimelinePage(const Composition& composition);
/// Active page timeline when pages exist, otherwise the legacy Composition::timeline.
Timeline& activeTimeline(Composition& composition);
const Timeline& activeTimeline(const Composition& composition);
/// Commits Composition::timeline edits into the active page (no-op without pages).
void commitActiveTimeline(Composition& composition);
/// Copies the active page timeline into Composition::timeline (no-op without pages).
void syncActiveTimeline(Composition& composition);
/// Migrates a legacy single timeline into page 1 when pages are empty. Returns active id.
uint64_t ensureTimelinePages(Composition& composition);
/// Validates page ids/active id and each page timeline; pages empty = legacy single page.
bool validateTimelinePages(const Composition& composition, std::string* error = nullptr);
/// Repairs page ids/names/active id and every page timeline (shared pool/layer ids), then
/// syncs the active mirror. Empty pages migrate legacy Composition::timeline into page 1.
void repairTimelinePages(Composition& composition, std::vector<std::string>* log = nullptr);
/// Switches the active page (commits current mirror first, then syncs new page mirror).
bool setActiveTimelinePage(Composition& composition, uint64_t pageId);
/// Adds a new empty page with a fresh id, makes it active and returns its id.
uint64_t addTimelinePage(Composition& composition, const std::string& name = {},
                         int color = 0);
/// Deep-copies a page (placements/markers get fresh global ids), inserts after the source
/// page, makes the copy active and returns its id (0 if source is missing).
uint64_t duplicateTimelinePage(Composition& composition, uint64_t sourcePageId,
                               const std::string& name = {});
/// Renames a page; rejects empty names/missing pages.
bool renameTimelinePage(Composition& composition, uint64_t pageId, const std::string& name);
/// Removes a page; at least one page always remains. Active page moves to a neighbor when
/// the active page is removed. Returns false when the page is missing or is the last page.
bool removeTimelinePage(Composition& composition, uint64_t pageId);
/// Moves a page to a new tab index (clamped); returns false when the page is missing or the
/// resulting index is unchanged.
bool moveTimelinePage(Composition& composition, uint64_t pageId, int newIndex);

/// One active placement at a song tick (pure data for scheduler/UI/scrub).
struct TimelineSnapshotEntry {
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    uint64_t layerId = 0;
    size_t layerIndex = 0;
    int64_t startTick = 0;
    int64_t lengthTicks = 0;
    int64_t offsetTick = 0;
    int64_t localTick = 0; ///< songTick - startTick
    int64_t clipTick = 0;  ///< offsetTick + localTick (before loop wrap)
    bool loop = false;
    std::string label;
};

struct TimelineSnapshot {
    int64_t songTick = 0;
    std::vector<TimelineSnapshotEntry> active;
};

/// Pure snapshot for `songTick`: placements where startTick <= tick < endTick, resolved to
/// their display layer row and sorted by layer row then start tick.
TimelineSnapshot timelineSnapshot(const Composition& composition, int64_t songTick);

// --- v0.3 M4 edit commands (pure model; UI editing remains behind kTimelineFeatureEnabled) ---

struct TimelineEditResult {
    bool ok = false;
    std::string error;
    uint64_t placementId = 0;       ///< affected placement (or new placement for split/duplicate)
    uint64_t newPlacementId = 0;    ///< second half / duplicate id when relevant
};

/// Snaps `tick` to the nearest multiple of `stepTicks` (no-op when stepTicks <= 0).
int64_t timelineSnapTick(int64_t tick, int64_t stepTicks);

/// Move a placement to another layer/start tick. Rejects negative ticks and same-layer
/// overlaps (half-open ranges).
TimelineEditResult timelineMovePlacement(Timeline& timeline, const Composition& composition,
                                         uint64_t placementId, uint64_t layerId,
                                         int64_t startTick, int64_t snapTicks = 0);
/// Trim the head: start moves to `newStartTick` (snapped) and `offsetTick`/`lengthTicks`
/// are adjusted by the delta. Rejects offset < 0, non-positive length and overlaps.
TimelineEditResult timelineTrimPlacementStart(Timeline& timeline, const Composition& composition,
                                              uint64_t placementId, int64_t newStartTick,
                                              int64_t snapTicks = 0);
/// Trim the tail: end moves to `newEndTick` (snapped). Rejects end <= start and overlaps.
TimelineEditResult timelineTrimPlacementEnd(Timeline& timeline, const Composition& composition,
                                            uint64_t placementId, int64_t newEndTick,
                                            int64_t snapTicks = 0);
/// Loop-extend the tail: allowed only when `loopable` is true (source can loop). Extending
/// past the current end sets `loop = true`. Rejects non-loopable sources, end <= start and
/// overlaps.
TimelineEditResult timelineLoopExtendPlacement(Timeline& timeline,
                                               const Composition& composition,
                                               uint64_t placementId, int64_t newEndTick,
                                               bool loopable, int64_t snapTicks = 0);
/// Split at `splitTick` (snapped). Returns the new right-hand placement id; the right half
/// starts at splitTick with offset advanced by the left length.
TimelineEditResult timelineSplitPlacement(Timeline& timeline, const Composition& composition,
                                          uint64_t placementId, int64_t splitTick,
                                          int64_t snapTicks = 0);
/// Duplicate a placement at `startTick` (snapped), optionally on another layer. Rejects
/// overlaps; the new placement gets a fresh id.
TimelineEditResult timelineDuplicatePlacement(Timeline& timeline, const Composition& composition,
                                              uint64_t placementId, int64_t startTick,
                                              int64_t snapTicks = 0, uint64_t layerId = 0);
/// Delete a placement without ripple (the pool clip stays). Returns true when found.
bool timelineDeletePlacement(Timeline& timeline, uint64_t placementId);
/// Move by `deltaTicks` then snap (when snapTicks > 0). Rejects negative result/overlap.
TimelineEditResult timelineNudgePlacement(Timeline& timeline, const Composition& composition,
                                          uint64_t placementId, int64_t deltaTicks,
                                          int64_t snapTicks = 0);

/// Atomically applies edits to existing placements (all-or-nothing). Every edited placement
/// must match an existing id, stay valid, and the resulting timeline must not overlap.
TimelineEditResult timelineApplyPlacementEdits(Timeline& timeline,
                                               const Composition& composition,
                                               const std::vector<Placement>& edited);

} // namespace rona::core
