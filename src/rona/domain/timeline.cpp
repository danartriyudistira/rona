#include "rona/domain/timeline.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "rona/domain/clip_index.h"
#include "rona/domain/model.h"

namespace rona::core {
namespace {

template <typename T>
T getOr(const json& j, const char* key, T fallback) {
    if (!j.is_object()) return fallback;
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    try {
        return it->get<T>();
    } catch (...) {
        return fallback;
    }
}

bool layerExists(const Composition& comp, uint64_t layerId) {
    for (const Layer& layer : comp.layers)
        if (layer.id == layerId && layerId != 0) return true;
    return false;
}

int findLayerRow(const Composition& comp, uint64_t layerId) {
    for (size_t i = 0; i < comp.layers.size(); ++i)
        if (layerId != 0 && comp.layers[i].id == layerId) return static_cast<int>(i);
    return -1;
}

} // namespace

// --- JSON -----------------------------------------------------------------

void to_json(json& j, const TimelineMarker& v) {
    j = json{{"id", v.id}, {"tick", v.tick}, {"name", v.name}, {"color", v.color}};
}

void from_json(const json& j, TimelineMarker& v) {
    v = TimelineMarker{};
    if (!j.is_object()) return;
    v.id = getOr<uint64_t>(j, "id", 0);
    v.tick = getOr<int64_t>(j, "tick", 0);
    v.name = getOr<std::string>(j, "name", std::string());
    v.color = getOr<int>(j, "color", 0);
}

void to_json(json& j, const TimelineLoop& v) {
    j = json{{"enabled", v.enabled}, {"start_tick", v.startTick}, {"end_tick", v.endTick}};
}

void from_json(const json& j, TimelineLoop& v) {
    v = TimelineLoop{};
    if (!j.is_object()) return;
    v.enabled = getOr<bool>(j, "enabled", false);
    v.startTick = getOr<int64_t>(j, "start_tick", 0);
    v.endTick = getOr<int64_t>(j, "end_tick", 0);
}

void to_json(json& j, const Placement& v) {
    j = json{{"id", v.id},
             {"clip_id", v.clipId},
             {"layer_id", v.layerId},
             {"start_tick", v.startTick},
             {"length_ticks", v.lengthTicks},
             {"offset_tick", v.offsetTick},
             {"loop", v.loop},
             {"label", v.label}};
}

void from_json(const json& j, Placement& v) {
    v = Placement{};
    if (!j.is_object()) return;
    v.id = getOr<uint64_t>(j, "id", 0);
    v.clipId = getOr<uint64_t>(j, "clip_id", 0);
    v.layerId = getOr<uint64_t>(j, "layer_id", 0);
    v.startTick = getOr<int64_t>(j, "start_tick", 0);
    v.lengthTicks = getOr<int64_t>(j, "length_ticks", 0);
    v.offsetTick = getOr<int64_t>(j, "offset_tick", 0);
    v.loop = getOr<bool>(j, "loop", false);
    v.label = getOr<std::string>(j, "label", std::string());
}

void to_json(json& j, const Timeline& v) {
    j = json{{"version", v.version},
             {"ppq", v.ppq},
             {"loop", v.loop},
             {"markers", v.markers},
             {"placements", v.placements}};
}

void from_json(const json& j, Timeline& v) {
    v = Timeline{};
    if (!j.is_object()) return;
    v.version = getOr<int>(j, "version", kTimelineVersion);
    v.ppq = getOr<int>(j, "ppq", kTimelinePpq);
    if (const auto it = j.find("loop"); it != j.end() && it->is_object())
        v.loop = it->get<TimelineLoop>();
    if (const auto it = j.find("markers"); it != j.end() && it->is_array())
        for (const json& item : *it)
            if (item.is_object()) v.markers.push_back(item.get<TimelineMarker>());
    if (const auto it = j.find("placements"); it != j.end() && it->is_array())
        for (const json& item : *it)
            if (item.is_object()) v.placements.push_back(item.get<Placement>());
}

int64_t Timeline::durationTicks() const {
    int64_t duration = 0;
    for (const Placement& placement : placements)
        duration = std::max(duration, placement.endTick());
    return duration;
}

// --- Geometry / validation ------------------------------------------------

bool timelineRangesOverlap(int64_t aStart, int64_t aLength, int64_t bStart, int64_t bLength) {
    if (aLength <= 0 || bLength <= 0) return false;
    const int64_t aEnd = aStart + aLength;
    const int64_t bEnd = bStart + bLength;
    return aStart < bEnd && bStart < aEnd;
}

bool placementOverlaps(const Placement& a, const Placement& b) {
    if (a.layerId == 0 || a.layerId != b.layerId) return false;
    return timelineRangesOverlap(a.startTick, a.lengthTicks, b.startTick, b.lengthTicks);
}

bool placementConflicts(const Timeline& timeline, const Placement& candidate,
                        uint64_t ignorePlacementId) {
    for (const Placement& existing : timeline.placements) {
        if (existing.id != 0 && existing.id == ignorePlacementId) continue;
        if (placementOverlaps(existing, candidate)) return true;
    }
    return false;
}

bool validateTimeline(const Timeline& timeline, const Composition& composition,
                      std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (timeline.version != kTimelineVersion)
        return fail("unsupported timeline version " + std::to_string(timeline.version));
    if (timeline.ppq != kTimelinePpq)
        return fail("unsupported timeline ppq " + std::to_string(timeline.ppq));
    if (timeline.loop.enabled &&
        (timeline.loop.startTick < 0 || timeline.loop.endTick <= timeline.loop.startTick))
        return fail("invalid timeline loop range");

    std::unordered_set<uint64_t> markerIds;
    for (const TimelineMarker& marker : timeline.markers) {
        if (marker.id == 0) return fail("timeline marker has id 0");
        if (!markerIds.insert(marker.id).second)
            return fail("duplicate timeline marker id " + std::to_string(marker.id));
        if (marker.tick < 0) return fail("timeline marker has negative tick");
    }

    std::unordered_set<uint64_t> placementIds;
    for (const Placement& placement : timeline.placements) {
        if (placement.id == 0) return fail("timeline placement has id 0");
        if (!placementIds.insert(placement.id).second)
            return fail("duplicate timeline placement id " + std::to_string(placement.id));
        if (placement.clipId == 0 || !composition.clips.count(placement.clipId))
            return fail("placement " + std::to_string(placement.id) +
                        " references missing clip " + std::to_string(placement.clipId));
        if (placement.layerId == 0 || !layerExists(composition, placement.layerId))
            return fail("placement " + std::to_string(placement.id) +
                        " references missing layer " + std::to_string(placement.layerId));
        if (placement.startTick < 0) return fail("placement has negative start tick");
        if (placement.lengthTicks <= 0) return fail("placement has non-positive length");
        if (placement.offsetTick < 0) return fail("placement has negative offset tick");
    }
    for (size_t i = 0; i < timeline.placements.size(); ++i) {
        for (size_t j = i + 1; j < timeline.placements.size(); ++j) {
            if (placementOverlaps(timeline.placements[i], timeline.placements[j]))
                return fail("placements " + std::to_string(timeline.placements[i].id) + " and " +
                            std::to_string(timeline.placements[j].id) + " overlap on layer " +
                            std::to_string(timeline.placements[i].layerId));
        }
    }
    return true;
}

size_t buildClipPool(Composition& composition) {
    size_t added = 0;
    auto add = [&](const Clip& clip) {
        if (clip.id == 0) return;
        if (composition.clips.emplace(clip.id, clip).second) ++added;
    };
    for (const Layer& layer : composition.layers)
        for (const auto& slot : layer.clips)
            if (slot) add(*slot);
    for (const Deck& deck : composition.decks)
        for (const auto& row : deck.clips)
            for (const auto& slot : row)
                if (slot) add(*slot);
    return added;
}

void repairTimeline(Timeline& timeline, Composition& composition,
                    std::vector<std::string>* log) {
    auto note = [&](const std::string& message) {
        if (log) log->push_back(message);
    };
    if (timeline.version != kTimelineVersion) {
        note("timeline: version " + std::to_string(timeline.version) + " -> " +
             std::to_string(kTimelineVersion));
        timeline.version = kTimelineVersion;
    }
    if (timeline.ppq != kTimelinePpq) {
        note("timeline: ppq " + std::to_string(timeline.ppq) + " -> " +
             std::to_string(kTimelinePpq));
        timeline.ppq = kTimelinePpq;
    }

    ensureLayerIds(composition);
    buildClipPool(composition);

    uint64_t maxId = composition.next_id > 0 ? composition.next_id - 1 : 0;
    auto bump = [&](uint64_t id) {
        if (id > maxId) maxId = id;
    };
    for (const auto& [id, clip] : composition.clips) {
        (void)clip;
        bump(id);
    }
    for (const TimelineMarker& marker : timeline.markers) bump(marker.id);
    for (const Placement& placement : timeline.placements) bump(placement.id);
    uint64_t next = maxId + 1;
    auto assignId = [&](uint64_t& id, std::unordered_set<uint64_t>& used) {
        if (id == 0 || !used.insert(id).second) {
            id = next++;
            while (used.count(id)) ++next;
            used.insert(id);
        }
    };

    // Markers.
    {
        std::unordered_set<uint64_t> used;
        std::vector<TimelineMarker> kept;
        kept.reserve(timeline.markers.size());
        for (TimelineMarker marker : timeline.markers) {
            assignId(marker.id, used);
            if (marker.tick < 0) {
                note("timeline marker " + std::to_string(marker.id) + ": tick < 0 -> 0");
                marker.tick = 0;
            }
            kept.push_back(std::move(marker));
        }
        std::stable_sort(kept.begin(), kept.end(),
                         [](const TimelineMarker& a, const TimelineMarker& b) {
                             return a.tick != b.tick ? a.tick < b.tick : a.id < b.id;
                         });
        timeline.markers = std::move(kept);
    }

    // Loop.
    if (timeline.loop.startTick < 0) {
        note("timeline loop: start tick < 0 -> 0");
        timeline.loop.startTick = 0;
    }
    if (timeline.loop.enabled && timeline.loop.endTick <= timeline.loop.startTick) {
        note("timeline loop: end tick repaired");
        timeline.loop.endTick = timeline.loop.startTick + kTimelinePpq * 4;
    }
    if (timeline.loop.endTick < timeline.loop.startTick) timeline.loop.endTick = timeline.loop.startTick;

    // Placements: ids, references, ticks, overlap.
    std::unordered_set<uint64_t> usedPlacementIds;
    std::vector<Placement> sorted;
    sorted.reserve(timeline.placements.size());
    for (Placement placement : timeline.placements) {
        assignId(placement.id, usedPlacementIds);
        if (placement.clipId == 0 || !composition.clips.count(placement.clipId)) {
            note("timeline placement " + std::to_string(placement.id) +
                 ": missing clip " + std::to_string(placement.clipId) + " dropped");
            continue;
        }
        if (placement.layerId == 0 || !layerExists(composition, placement.layerId)) {
            note("timeline placement " + std::to_string(placement.id) +
                 ": missing layer " + std::to_string(placement.layerId) + " dropped");
            continue;
        }
        if (placement.startTick < 0) {
            note("timeline placement " + std::to_string(placement.id) + ": start tick < 0 -> 0");
            placement.startTick = 0;
        }
        if (placement.offsetTick < 0) {
            note("timeline placement " + std::to_string(placement.id) + ": offset tick < 0 -> 0");
            placement.offsetTick = 0;
        }
        if (placement.lengthTicks <= 0) {
            note("timeline placement " + std::to_string(placement.id) +
                 ": non-positive length dropped");
            continue;
        }
        sorted.push_back(std::move(placement));
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const Placement& a, const Placement& b) {
        if (a.layerId != b.layerId) return a.layerId < b.layerId;
        if (a.startTick != b.startTick) return a.startTick < b.startTick;
        return a.id < b.id;
    });
    std::unordered_map<uint64_t, int64_t> lastEndByLayer;
    std::vector<Placement> kept;
    kept.reserve(sorted.size());
    for (Placement placement : sorted) {
        const int64_t lastEnd = lastEndByLayer[placement.layerId];
        if (lastEnd > 0 && placement.startTick < lastEnd) {
            note("timeline placement " + std::to_string(placement.id) +
                 ": overlaps on layer " + std::to_string(placement.layerId) + " dropped");
            continue;
        }
        lastEndByLayer[placement.layerId] = placement.endTick();
        kept.push_back(std::move(placement));
    }
    // Final order: song order (start tick) then layer id/placement id, convenient for UI.
    std::stable_sort(kept.begin(), kept.end(), [](const Placement& a, const Placement& b) {
        if (a.startTick != b.startTick) return a.startTick < b.startTick;
        if (a.layerId != b.layerId) return a.layerId < b.layerId;
        return a.id < b.id;
    });
    timeline.placements = std::move(kept);
    composition.next_id = std::max(composition.next_id, next);
}

TimelineSnapshot timelineSnapshot(const Composition& composition, int64_t songTick) {
    TimelineSnapshot snapshot;
    snapshot.songTick = songTick;
    for (const Placement& placement : composition.timeline.placements) {
        if (songTick < placement.startTick || songTick >= placement.endTick()) continue;
        const int row = findLayerRow(composition, placement.layerId);
        if (row < 0) continue;
        TimelineSnapshotEntry entry;
        entry.placementId = placement.id;
        entry.clipId = placement.clipId;
        entry.layerId = placement.layerId;
        entry.layerIndex = static_cast<size_t>(row);
        entry.startTick = placement.startTick;
        entry.lengthTicks = placement.lengthTicks;
        entry.offsetTick = placement.offsetTick;
        entry.localTick = songTick - placement.startTick;
        entry.clipTick = placement.offsetTick + entry.localTick;
        entry.loop = placement.loop;
        entry.label = placement.label;
        snapshot.active.push_back(std::move(entry));
    }
    std::sort(snapshot.active.begin(), snapshot.active.end(),
              [](const TimelineSnapshotEntry& a, const TimelineSnapshotEntry& b) {
                  if (a.layerIndex != b.layerIndex) return a.layerIndex < b.layerIndex;
                  if (a.startTick != b.startTick) return a.startTick < b.startTick;
                  return a.placementId < b.placementId;
              });
    return snapshot;
}

} // namespace rona::core
