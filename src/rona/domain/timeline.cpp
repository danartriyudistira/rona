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

void to_json(json& j, const TimelinePage& v) {
    j = json{{"id", v.id},
             {"name", v.name},
             {"color", v.color},
             {"timeline", v.timeline}};
}

void from_json(const json& j, TimelinePage& v) {
    v = TimelinePage{};
    if (!j.is_object()) return;
    v.id = getOr<uint64_t>(j, "id", 0);
    v.name = getOr<std::string>(j, "name", std::string());
    v.color = getOr<int>(j, "color", 0);
    if (const auto it = j.find("timeline"); it != j.end() && it->is_object())
        v.timeline = it->get<Timeline>();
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

bool clipAllowedOnLayer(const Composition& composition, uint64_t clipId, uint64_t layerId) {
    if (clipId == 0 || layerId == 0) return false;
    bool assigned = false;
    bool matches = false;
    for (const Layer& layer : composition.layers) {
        for (const auto& slot : layer.clips) {
            if (!slot || slot->id != clipId) continue;
            assigned = true;
            if (layer.id == layerId) matches = true;
        }
    }
    for (const Deck& deck : composition.decks) {
        for (size_t li = 0; li < deck.clips.size() && li < composition.layers.size(); ++li) {
            if (composition.layers[li].id != layerId) continue;
            for (const auto& slot : deck.clips[li]) {
                if (!slot || slot->id != clipId) continue;
                assigned = true;
                matches = true;
            }
        }
    }
    return !assigned || matches;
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
        if (!clipAllowedOnLayer(composition, placement.clipId, placement.layerId))
            return fail("placement " + std::to_string(placement.id) + " clip " +
                        std::to_string(placement.clipId) + " is locked to another layer");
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
        if (!clipAllowedOnLayer(composition, placement.clipId, placement.layerId)) {
            note("timeline placement " + std::to_string(placement.id) + " clip " +
                 std::to_string(placement.clipId) + " locked to another layer dropped");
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

// --- Multi-timeline pages --------------------------------------------------

namespace {

uint64_t maxGlobalId(const Composition& composition) {
    uint64_t maxId = composition.next_id > 0 ? composition.next_id - 1 : 0;
    auto bump = [&](uint64_t id) {
        if (id > maxId) maxId = id;
    };
    for (const auto& [id, clip] : composition.clips) {
        (void)clip;
        bump(id);
    }
    for (const TimelineMarker& marker : composition.timeline.markers) bump(marker.id);
    for (const Placement& placement : composition.timeline.placements) bump(placement.id);
    for (const TimelinePage& page : composition.timeline_pages) {
        bump(page.id);
        for (const TimelineMarker& marker : page.timeline.markers) bump(marker.id);
        for (const Placement& placement : page.timeline.placements) bump(placement.id);
    }
    return maxId;
}

uint64_t allocateGlobalId(Composition& composition) {
    const uint64_t id = maxGlobalId(composition) + 1;
    composition.next_id = std::max(composition.next_id, id + 1);
    return id;
}

} // namespace

TimelinePage* findTimelinePage(Composition& composition, uint64_t pageId) {
    if (pageId == 0) return nullptr;
    for (TimelinePage& page : composition.timeline_pages)
        if (page.id == pageId) return &page;
    return nullptr;
}

const TimelinePage* findTimelinePage(const Composition& composition, uint64_t pageId) {
    if (pageId == 0) return nullptr;
    for (const TimelinePage& page : composition.timeline_pages)
        if (page.id == pageId) return &page;
    return nullptr;
}

TimelinePage* activeTimelinePage(Composition& composition) {
    return findTimelinePage(composition, composition.active_timeline_id);
}

const TimelinePage* activeTimelinePage(const Composition& composition) {
    return findTimelinePage(composition, composition.active_timeline_id);
}

Timeline& activeTimeline(Composition& composition) {
    if (TimelinePage* page = activeTimelinePage(composition)) return page->timeline;
    return composition.timeline;
}

const Timeline& activeTimeline(const Composition& composition) {
    if (const TimelinePage* page = activeTimelinePage(composition)) return page->timeline;
    return composition.timeline;
}

void commitActiveTimeline(Composition& composition) {
    if (TimelinePage* page = activeTimelinePage(composition))
        page->timeline = composition.timeline;
}

void syncActiveTimeline(Composition& composition) {
    if (composition.timeline_pages.empty()) return;
    if (const TimelinePage* page = activeTimelinePage(composition)) {
        composition.timeline = page->timeline;
        return;
    }
    composition.active_timeline_id = composition.timeline_pages.front().id;
    composition.timeline = composition.timeline_pages.front().timeline;
}

uint64_t ensureTimelinePages(Composition& composition) {
    if (composition.timeline_pages.empty()) {
        TimelinePage page;
        page.id = allocateGlobalId(composition);
        page.name = "Timeline 1";
        page.timeline = composition.timeline;
        composition.timeline_pages.push_back(std::move(page));
        composition.active_timeline_id = composition.timeline_pages.front().id;
        return composition.active_timeline_id;
    }
    commitActiveTimeline(composition);
    bool found = false;
    for (const TimelinePage& page : composition.timeline_pages) {
        if (page.id == composition.active_timeline_id) {
            found = true;
            break;
        }
    }
    if (!found) composition.active_timeline_id = composition.timeline_pages.front().id;
    syncActiveTimeline(composition);
    return composition.active_timeline_id;
}

bool validateTimelinePages(const Composition& composition, std::string* error) {
    if (error) error->clear();
    if (composition.timeline_pages.empty()) return true;
    std::unordered_set<uint64_t> pageIds;
    for (const TimelinePage& page : composition.timeline_pages) {
        if (page.id == 0) {
            if (error) *error = "timeline page has id 0";
            return false;
        }
        if (!pageIds.insert(page.id).second) {
            if (error) *error = "duplicate timeline page id " + std::to_string(page.id);
            return false;
        }
    }
    if (composition.active_timeline_id == 0 ||
        !pageIds.count(composition.active_timeline_id)) {
        if (error) *error = "active timeline page is missing";
        return false;
    }
    for (const TimelinePage& page : composition.timeline_pages) {
        std::string pageError;
        if (!validateTimeline(page.timeline, composition, &pageError)) {
            if (error) *error = "page " + std::to_string(page.id) + ": " + pageError;
            return false;
        }
    }
    return true;
}

void repairTimelinePages(Composition& composition, std::vector<std::string>* log) {
    auto note = [&](const std::string& message) {
        if (log) log->push_back(message);
    };
    if (composition.timeline_pages.empty()) {
        TimelinePage page;
        page.id = allocateGlobalId(composition);
        page.name = "Timeline 1";
        page.timeline = composition.timeline;
        composition.timeline_pages.push_back(std::move(page));
        composition.active_timeline_id = composition.timeline_pages.front().id;
        note("timeline pages: migrated single timeline into page " +
             std::to_string(composition.active_timeline_id));
    }
    std::unordered_set<uint64_t> usedPageIds;
    for (TimelinePage& page : composition.timeline_pages) {
        if (page.id == 0 || usedPageIds.count(page.id)) {
            const uint64_t old = page.id;
            page.id = allocateGlobalId(composition);
            note("timeline page id " + std::to_string(old) + " -> " +
                 std::to_string(page.id));
        }
        usedPageIds.insert(page.id);
    }
    for (size_t i = 0; i < composition.timeline_pages.size(); ++i) {
        TimelinePage& page = composition.timeline_pages[i];
        if (page.name.empty()) page.name = "Timeline " + std::to_string(i + 1);
    }
    if (!usedPageIds.count(composition.active_timeline_id)) {
        const uint64_t old = composition.active_timeline_id;
        composition.active_timeline_id = composition.timeline_pages.front().id;
        note("timeline active page " + std::to_string(old) + " -> " +
             std::to_string(composition.active_timeline_id));
    }

    ensureLayerIds(composition);
    buildClipPool(composition);
    for (TimelinePage& page : composition.timeline_pages) {
        std::vector<std::string> pageLog;
        repairTimeline(page.timeline, composition, &pageLog);
        for (size_t i = 0; i < pageLog.size(); ++i)
            note("page " + std::to_string(page.id) + ": " + pageLog[i]);
    }

    // Enforce global uniqueness of placement/marker ids across pages after per-page repair
    // (a page copied from disk could carry ids that exist in another page).
    std::unordered_set<uint64_t> markerIds;
    std::unordered_set<uint64_t> placementIds;
    uint64_t nextId = std::max(maxGlobalId(composition) + 1,
                               composition.next_id > 0 ? composition.next_id : 1);
    for (TimelinePage& page : composition.timeline_pages) {
        for (TimelineMarker& marker : page.timeline.markers) {
            if (!markerIds.insert(marker.id).second) {
                marker.id = nextId++;
                markerIds.insert(marker.id);
                note("page " + std::to_string(page.id) + ": moved marker id to " +
                     std::to_string(marker.id));
            }
        }
        for (Placement& placement : page.timeline.placements) {
            if (!placementIds.insert(placement.id).second) {
                placement.id = nextId++;
                placementIds.insert(placement.id);
                note("page " + std::to_string(page.id) + ": moved placement id to " +
                     std::to_string(placement.id));
            }
        }
    }
    composition.next_id = std::max(composition.next_id, nextId);
    syncActiveTimeline(composition);
}

bool setActiveTimelinePage(Composition& composition, uint64_t pageId) {
    if (!findTimelinePage(composition, pageId)) return false;
    commitActiveTimeline(composition);
    composition.active_timeline_id = pageId;
    syncActiveTimeline(composition);
    return true;
}

uint64_t addTimelinePage(Composition& composition, const std::string& name, int color) {
    ensureTimelinePages(composition);
    TimelinePage page;
    page.id = allocateGlobalId(composition);
    page.name = name.empty()
                    ? "Timeline " + std::to_string(composition.timeline_pages.size() + 1)
                    : name;
    page.color = color;
    const uint64_t id = page.id;
    composition.timeline_pages.push_back(std::move(page));
    composition.active_timeline_id = id;
    syncActiveTimeline(composition);
    return id;
}

uint64_t duplicateTimelinePage(Composition& composition, uint64_t sourcePageId,
                               const std::string& name) {
    ensureTimelinePages(composition);
    if (sourcePageId == 0) sourcePageId = composition.active_timeline_id;
    int sourceIndex = -1;
    for (size_t i = 0; i < composition.timeline_pages.size(); ++i) {
        if (composition.timeline_pages[i].id == sourcePageId) {
            sourceIndex = static_cast<int>(i);
            break;
        }
    }
    if (sourceIndex < 0) return 0;
    TimelinePage copy = composition.timeline_pages[static_cast<size_t>(sourceIndex)];
    uint64_t nextId = maxGlobalId(composition) + 1;
    copy.id = nextId++;
    copy.name = name.empty() ? copy.name + " Copy" : name;
    for (TimelineMarker& marker : copy.timeline.markers) marker.id = nextId++;
    for (Placement& placement : copy.timeline.placements) placement.id = nextId++;
    const uint64_t id = copy.id;
    composition.next_id = std::max(composition.next_id, nextId);
    composition.timeline_pages.insert(
        composition.timeline_pages.begin() + sourceIndex + 1, std::move(copy));
    composition.active_timeline_id = id;
    syncActiveTimeline(composition);
    return id;
}

bool renameTimelinePage(Composition& composition, uint64_t pageId, const std::string& name) {
    if (name.empty()) return false;
    TimelinePage* page = findTimelinePage(composition, pageId);
    if (!page) return false;
    page->name = name;
    return true;
}

bool removeTimelinePage(Composition& composition, uint64_t pageId) {
    if (composition.timeline_pages.size() <= 1) return false;
    int index = -1;
    for (size_t i = 0; i < composition.timeline_pages.size(); ++i) {
        if (composition.timeline_pages[i].id == pageId) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return false;
    const bool removingActive = composition.active_timeline_id == pageId;
    commitActiveTimeline(composition);
    composition.timeline_pages.erase(composition.timeline_pages.begin() + index);
    if (removingActive) {
        const int nextIndex =
            std::clamp(index, 0, static_cast<int>(composition.timeline_pages.size()) - 1);
        composition.active_timeline_id =
            composition.timeline_pages[static_cast<size_t>(nextIndex)].id;
        syncActiveTimeline(composition);
    }
    return true;
}

bool moveTimelinePage(Composition& composition, uint64_t pageId, int newIndex) {
    int index = -1;
    for (size_t i = 0; i < composition.timeline_pages.size(); ++i) {
        if (composition.timeline_pages[i].id == pageId) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return false;
    const int target = std::clamp(newIndex, 0,
                                  static_cast<int>(composition.timeline_pages.size()) - 1);
    if (target == index) return false;
    TimelinePage page = std::move(composition.timeline_pages[static_cast<size_t>(index)]);
    composition.timeline_pages.erase(composition.timeline_pages.begin() + index);
    composition.timeline_pages.insert(composition.timeline_pages.begin() + target,
                                      std::move(page));
    return true;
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


// --- v0.3 M4 edit commands -------------------------------------------------

namespace {

void sortTimelinePlacements(Timeline& timeline) {
    std::stable_sort(timeline.placements.begin(), timeline.placements.end(),
                     [](const Placement& a, const Placement& b) {
                         if (a.startTick != b.startTick) return a.startTick < b.startTick;
                         if (a.layerId != b.layerId) return a.layerId < b.layerId;
                         return a.id < b.id;
                     });
}

uint64_t nextPlacementId(const Timeline& timeline, const Composition& composition) {
    uint64_t maxId = 0;
    for (const Placement& p : timeline.placements) maxId = std::max(maxId, p.id);
    for (const auto& [id, clip] : composition.clips) {
        (void)clip;
        maxId = std::max(maxId, id);
    }
    if (composition.next_id > 0) maxId = std::max(maxId, composition.next_id - 1);
    return maxId + 1;
}

Placement* findEditablePlacement(Timeline& timeline, uint64_t placementId) {
    if (placementId == 0) return nullptr;
    for (Placement& p : timeline.placements)
        if (p.id == placementId) return &p;
    return nullptr;
}

TimelineEditResult editFail(const std::string& message) {
    TimelineEditResult result;
    result.ok = false;
    result.error = message;
    return result;
}

TimelineEditResult editOk(uint64_t placementId, uint64_t newPlacementId = 0) {
    TimelineEditResult result;
    result.ok = true;
    result.placementId = placementId;
    result.newPlacementId = newPlacementId;
    return result;
}

bool validPlacementForEdit(const Composition& composition, const Placement& p,
                           std::string* error) {
    if (p.layerId == 0 || !layerExists(composition, p.layerId)) {
        if (error) *error = "placement references a missing layer";
        return false;
    }
    if (p.clipId == 0 || !composition.clips.count(p.clipId)) {
        if (error) *error = "placement references a missing clip";
        return false;
    }
    if (!clipAllowedOnLayer(composition, p.clipId, p.layerId)) {
        if (error) *error = "clip is locked to another layer";
        return false;
    }
    if (p.startTick < 0) {
        if (error) *error = "placement has negative start tick";
        return false;
    }
    if (p.lengthTicks <= 0) {
        if (error) *error = "placement length must be positive";
        return false;
    }
    if (p.offsetTick < 0) {
        if (error) *error = "placement has negative offset tick";
        return false;
    }
    return true;
}

} // namespace

int64_t timelineSnapTick(int64_t tick, int64_t stepTicks) {
    if (stepTicks <= 0) return tick;
    const int64_t half = stepTicks / 2;
    if (tick >= 0) return ((tick + half) / stepTicks) * stepTicks;
    return -(((-tick + half) / stepTicks) * stepTicks);
}

TimelineEditResult timelineMovePlacement(Timeline& timeline, const Composition& composition,
                                         uint64_t placementId, uint64_t layerId,
                                         int64_t startTick, int64_t snapTicks) {
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    startTick = timelineSnapTick(startTick, snapTicks);
    if (startTick < 0) return editFail("start tick must be >= 0");
    if (layerId == 0 || !layerExists(composition, layerId))
        return editFail("target layer not found");
    if (!clipAllowedOnLayer(composition, p->clipId, layerId))
        return editFail("clip is locked to another layer");
    Placement candidate = *p;
    candidate.layerId = layerId;
    candidate.startTick = startTick;
    if (placementConflicts(timeline, candidate, placementId))
        return editFail("placement overlaps another placement on the layer");
    p->layerId = layerId;
    p->startTick = startTick;
    sortTimelinePlacements(timeline);
    return editOk(placementId);
}

TimelineEditResult timelineTrimPlacementStart(Timeline& timeline, const Composition& composition,
                                              uint64_t placementId, int64_t newStartTick,
                                              int64_t snapTicks) {
    (void)composition;
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    newStartTick = timelineSnapTick(newStartTick, snapTicks);
    if (newStartTick < 0) return editFail("start tick must be >= 0");
    const int64_t delta = newStartTick - p->startTick;
    const int64_t newOffset = p->offsetTick + delta;
    const int64_t newLength = p->lengthTicks - delta;
    if (newOffset < 0) return editFail("trim head would move offset before 0");
    if (newLength <= 0) return editFail("trim head would leave non-positive length");
    Placement candidate = *p;
    candidate.startTick = newStartTick;
    candidate.offsetTick = newOffset;
    candidate.lengthTicks = newLength;
    if (placementConflicts(timeline, candidate, placementId))
        return editFail("trimmed placement overlaps another placement on the layer");
    *p = candidate;
    sortTimelinePlacements(timeline);
    return editOk(placementId);
}

TimelineEditResult timelineTrimPlacementEnd(Timeline& timeline, const Composition& composition,
                                            uint64_t placementId, int64_t newEndTick,
                                            int64_t snapTicks) {
    (void)composition;
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    newEndTick = timelineSnapTick(newEndTick, snapTicks);
    if (newEndTick <= p->startTick) return editFail("end tick must be after start tick");
    Placement candidate = *p;
    candidate.lengthTicks = newEndTick - p->startTick;
    if (placementConflicts(timeline, candidate, placementId))
        return editFail("trimmed placement overlaps another placement on the layer");
    p->lengthTicks = candidate.lengthTicks;
    sortTimelinePlacements(timeline);
    return editOk(placementId);
}

TimelineEditResult timelineLoopExtendPlacement(Timeline& timeline,
                                               const Composition& composition,
                                               uint64_t placementId, int64_t newEndTick,
                                               bool loopable, int64_t snapTicks) {
    (void)composition;
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    newEndTick = timelineSnapTick(newEndTick, snapTicks);
    if (newEndTick <= p->startTick) return editFail("end tick must be after start tick");
    const bool extending = newEndTick > p->endTick();
    if (extending && !loopable) return editFail("source clip cannot loop-extend");
    Placement candidate = *p;
    candidate.lengthTicks = newEndTick - p->startTick;
    if (extending) candidate.loop = true;
    if (placementConflicts(timeline, candidate, placementId))
        return editFail("loop-extended placement overlaps another placement on the layer");
    *p = candidate;
    sortTimelinePlacements(timeline);
    return editOk(placementId);
}

TimelineEditResult timelineSplitPlacement(Timeline& timeline, const Composition& composition,
                                          uint64_t placementId, int64_t splitTick,
                                          int64_t snapTicks) {
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    splitTick = timelineSnapTick(splitTick, snapTicks);
    if (splitTick <= p->startTick || splitTick >= p->endTick())
        return editFail("split tick must be strictly inside the placement");
    const Placement left = *p;
    Placement right = left;
    right.id = nextPlacementId(timeline, composition);
    right.startTick = splitTick;
    right.lengthTicks = left.endTick() - splitTick;
    right.offsetTick = left.offsetTick + (splitTick - left.startTick);
    p->lengthTicks = splitTick - left.startTick;
    timeline.placements.push_back(right);
    sortTimelinePlacements(timeline);
    return editOk(placementId, right.id);
}

TimelineEditResult timelineDuplicatePlacement(Timeline& timeline, const Composition& composition,
                                              uint64_t placementId, int64_t startTick,
                                              int64_t snapTicks, uint64_t layerId) {
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    startTick = timelineSnapTick(startTick, snapTicks);
    if (startTick < 0) return editFail("start tick must be >= 0");
    Placement copy = *p;
    copy.id = nextPlacementId(timeline, composition);
    copy.startTick = startTick;
    if (layerId != 0) {
        if (!layerExists(composition, layerId)) return editFail("target layer not found");
        copy.layerId = layerId;
    }
    std::string error;
    if (!validPlacementForEdit(composition, copy, &error)) return editFail(error);
    if (placementConflicts(timeline, copy, copy.id))
        return editFail("duplicate overlaps another placement on the layer");
    timeline.placements.push_back(copy);
    sortTimelinePlacements(timeline);
    return editOk(placementId, copy.id);
}

bool timelineDeletePlacement(Timeline& timeline, uint64_t placementId) {
    if (placementId == 0) return false;
    const auto before = timeline.placements.size();
    timeline.placements.erase(
        std::remove_if(timeline.placements.begin(), timeline.placements.end(),
                       [placementId](const Placement& p) { return p.id == placementId; }),
        timeline.placements.end());
    return timeline.placements.size() != before;
}

TimelineEditResult timelineNudgePlacement(Timeline& timeline, const Composition& composition,
                                          uint64_t placementId, int64_t deltaTicks,
                                          int64_t snapTicks) {
    Placement* p = findEditablePlacement(timeline, placementId);
    if (!p) return editFail("placement not found");
    int64_t target = p->startTick + deltaTicks;
    if (snapTicks > 0) target = timelineSnapTick(target, snapTicks);
    return timelineMovePlacement(timeline, composition, placementId, p->layerId, target, 0);
}

TimelineEditResult timelineApplyPlacementEdits(Timeline& timeline,
                                               const Composition& composition,
                                               const std::vector<Placement>& edited) {
    if (edited.empty()) return editFail("no placement edits");
    std::unordered_map<uint64_t, Placement> replacements;
    for (const Placement& p : edited) {
        if (p.id == 0 || !findEditablePlacement(timeline, p.id))
            return editFail("placement not found");
        if (!replacements.emplace(p.id, p).second)
            return editFail("duplicate placement id in edit batch");
        std::string error;
        if (!validPlacementForEdit(composition, p, &error)) return editFail(error);
    }
    std::vector<Placement> next = timeline.placements;
    for (Placement& p : next) {
        if (const auto it = replacements.find(p.id); it != replacements.end())
            p = it->second;
    }
    for (size_t i = 0; i < next.size(); ++i) {
        for (size_t j = i + 1; j < next.size(); ++j) {
            if (next[i].layerId != next[j].layerId) continue;
            if (timelineRangesOverlap(next[i].startTick, next[i].lengthTicks,
                                      next[j].startTick, next[j].lengthTicks))
                return editFail("placement overlaps another placement on the layer");
        }
    }
    timeline.placements = std::move(next);
    sortTimelinePlacements(timeline);
    return editOk(edited.front().id);
}

} // namespace rona::core
