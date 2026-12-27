#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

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

} // namespace rona::core
