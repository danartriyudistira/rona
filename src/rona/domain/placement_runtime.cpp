#include "rona/domain/placement_runtime.h"

#include <algorithm>

#include "rona/domain/instance_key.h"
#include "rona/domain/model.h"

namespace rona::core {
namespace {

int resolveLayerIndex(const Composition& composition, const TimelinePlaybackEvent& event) {
    if (event.layerIndex >= 0 &&
        event.layerIndex < static_cast<int>(composition.layers.size()) &&
        composition.layers[static_cast<size_t>(event.layerIndex)].id == event.layerId)
        return event.layerIndex;
    for (size_t i = 0; i < composition.layers.size(); ++i)
        if (composition.layers[i].id == event.layerId) return static_cast<int>(i);
    return -1;
}

const Placement* findPlacementInTimeline(const Timeline& timeline, uint64_t placementId) {
    for (const Placement& placement : timeline.placements)
        if (placement.id == placementId) return &placement;
    return nullptr;
}

const Placement* findPlacement(const Composition& composition, uint64_t pageId,
                               uint64_t placementId) {
    // Match the page that owns the event first; a page switch can deliver old-page tail
    // and new-page start events in the same batch before the composition mirror moves.
    if (pageId != 0) {
        for (const TimelinePage& page : composition.timeline_pages) {
            if (page.id != pageId) continue;
            if (const Placement* found = findPlacementInTimeline(page.timeline, placementId))
                return found;
            break;
        }
    }
    if (const Placement* found = findPlacementInTimeline(composition.timeline, placementId))
        return found;
    for (const TimelinePage& page : composition.timeline_pages) {
        if (page.id == pageId) continue;
        if (const Placement* found = findPlacementInTimeline(page.timeline, placementId))
            return found;
    }
    return nullptr;
}

const Clip* findClip(const Composition& composition, uint64_t clipId) {
    const auto it = composition.clips.find(clipId);
    return it != composition.clips.end() ? &it->second : nullptr;
}

} // namespace

bool ClipLaneRegistry::registerProvider(const std::string& provider, ClipLaneFactory factory) {
    if (provider.empty() || !factory) return false;
    providers_[provider] = std::move(factory);
    return true;
}

bool ClipLaneRegistry::hasProvider(const std::string& provider) const {
    return providers_.find(provider) != providers_.end();
}

std::unique_ptr<ClipLane> ClipLaneRegistry::create(const std::string& provider,
                                                   const ClipRuntimePlan& plan,
                                                   uint64_t placementId) const {
    const auto it = providers_.find(provider);
    if (it == providers_.end() || !it->second) return nullptr;
    return it->second(plan, placementId);
}

std::vector<std::string> ClipLaneRegistry::providers() const {
    std::vector<std::string> out;
    out.reserve(providers_.size());
    for (const auto& [key, factory] : providers_) {
        (void)factory;
        out.push_back(key);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void PlacementRuntimeService::stopLanes(ActivePlacement& active) {
    for (LaneInstance& instance : active.lanes)
        if (instance.lane) instance.lane->stop();
    active.lanes.clear();
}

TransportContext PlacementRuntimeService::makeContext(const ActivePlacement& active,
                                                      const PlaybackTick& playback,
                                                      int64_t songTick, int layerIndex) {
    TransportContext ctx;
    ctx.pageId = playback.pageId;
    ctx.placementId = active.placementId;
    ctx.clipId = active.clipId;
    ctx.layerId = active.layerId;
    ctx.instanceKey = active.instanceKey;
    ctx.layerIndex = layerIndex;
    ctx.songTick = songTick;
    ctx.clipTick = active.placementClipStartTick;
    const double bpm = playback.bpm > 1.0 ? playback.bpm : 120.0;
    ctx.bpm = bpm;
    ctx.clipSeconds = timelineTicksToSeconds(active.placementClipStartTick, bpm);
    ctx.localBeat = timelineTicksToBeat(active.placementClipStartTick);
    ctx.playing = playback.playing;
    ctx.paused = playback.paused;
    ctx.loop = playback.loop.enabled && playback.loop.endTick > playback.loop.startTick;
    ctx.placementLoop = active.placementLoop;
    ctx.seekSerial = active.seekSerial;
    return ctx;
}

void PlacementRuntimeService::reset() {
    for (auto& [layerId, active] : active_) {
        (void)layerId;
        stopLanes(active);
    }
    active_.clear();
}

void PlacementRuntimeService::releaseLayer(uint64_t layerId) {
    auto it = active_.find(layerId);
    if (it == active_.end()) return;
    stopLanes(it->second);
    active_.erase(it);
}

bool PlacementRuntimeService::hasActivePlacement(uint64_t layerId) const {
    return active_.find(layerId) != active_.end();
}

uint64_t PlacementRuntimeService::activePlacementId(uint64_t layerId) const {
    const auto it = active_.find(layerId);
    return it != active_.end() ? it->second.placementId : 0;
}

bool PlacementRuntimeService::activeContext(uint64_t layerId, TransportContext& out) const {
    const auto it = active_.find(layerId);
    if (it == active_.end()) return false;
    out = it->second.context;
    return true;
}

std::vector<uint64_t> PlacementRuntimeService::activeLayerIds() const {
    std::vector<uint64_t> out;
    out.reserve(active_.size());
    for (const auto& [layerId, active] : active_) {
        (void)active;
        out.push_back(layerId);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<PlacementRuntimeChange> PlacementRuntimeService::apply(
    const Composition& composition, const std::vector<TimelinePlaybackEvent>& events,
    const PlaybackTick& playback, ClipLaneRegistry* lanes,
    const std::function<bool(uint64_t)>& layerOverridden) {
    std::vector<PlacementRuntimeChange> changes;
    if (events.empty()) return changes;

    for (const TimelinePlaybackEvent& event : events) {
        if (event.kind == TimelinePlaybackEvent::Kind::Looped) {
            PlacementRuntimeChange change;
            change.kind = PlacementRuntimeChange::Kind::Looped;
            change.layerIndex = -1;
            change.context.songTick = event.tick;
            change.context.pageId = playback.pageId;
            changes.push_back(std::move(change));
            continue;
        }
        if (event.kind == TimelinePlaybackEvent::Kind::PageSwitched) {
            PlacementRuntimeChange change;
            change.kind = PlacementRuntimeChange::Kind::PageSwitched;
            change.layerIndex = -1;
            change.fromPageId = event.fromPageId;
            change.toPageId = event.toPageId;
            change.context.pageId = event.toPageId;
            change.context.songTick = event.tick;
            changes.push_back(std::move(change));
            continue;
        }
        const int layerIndex = resolveLayerIndex(composition, event);
        if (layerIndex < 0) continue;

        bool startAsNew = event.kind == TimelinePlaybackEvent::Kind::Started;
        if (event.kind == TimelinePlaybackEvent::Kind::Seeked) {
            // A Session override released the runtime lane while the Timeline player kept
            // this placement active. On seek back into it, recreate the lanes and report
            // Started so the host reclaims the layer.
            const auto current = active_.find(event.layerId);
            if (current == active_.end() || current->second.placementId != event.placementId)
                startAsNew = true;
        }
        if (startAsNew) {
            // A manual Session launch owns an overridden layer until its next boundary.
            if (layerOverridden && layerOverridden(event.layerId)) continue;

            auto existing = active_.find(event.layerId);
            if (existing != active_.end()) {
                stopLanes(existing->second);
                active_.erase(existing);
            }

            ActivePlacement active;
            active.placementId = event.placementId;
            active.clipId = event.clipId;
            active.layerId = event.layerId;
            active.layerIndex = layerIndex;
            active.instanceKey = placementInstanceKey(event.placementId);
            const Placement* placement =
                findPlacement(composition, playback.pageId, event.placementId);
            int64_t clipStartTick = event.clipTick;
            if (clipStartTick == 0 && placement) {
                clipStartTick = placement->offsetTick +
                                std::max<int64_t>(0, event.tick - placement->startTick);
            }
            active.placementClipStartTick = clipStartTick;
            active.placementLoop = placement ? placement->loop : false;
            active.seekSerial = 0;
            if (const Clip* clip = findClip(composition, event.clipId)) {
                active.plan = compileClipRuntimePlan(composition, *clip);
            } else {
                active.plan.clipId = event.clipId;
            }
            if (lanes) {
                for (const ClipLaneSpec& spec : active.plan.lanes) {
                    std::unique_ptr<ClipLane> lane =
                        lanes->create(spec.provider, active.plan, event.placementId);
                    if (lane)
                        active.lanes.push_back(
                            LaneInstance{spec.provider, std::move(lane)});
                }
            }
            const TransportContext ctx =
                makeContext(active, playback, event.tick, layerIndex);
            active.context = ctx;
            for (LaneInstance& instance : active.lanes) {
                if (!instance.lane) continue;
                instance.lane->setLoop(playback.loop, active.placementLoop);
                instance.lane->start(ctx);
                instance.lane->setPlaying(playback.playing);
            }

            PlacementRuntimeChange change;
            change.kind = PlacementRuntimeChange::Kind::Started;
            change.placementId = active.placementId;
            change.clipId = active.clipId;
            change.layerId = active.layerId;
            change.layerIndex = layerIndex;
            change.instanceKey = active.instanceKey;
            change.placementClipStartTick = active.placementClipStartTick;
            change.placementLoop = active.placementLoop;
            change.seekSerial = 0;
            change.context = ctx;
            change.plan = active.plan;
            changes.push_back(std::move(change));
            active_.insert_or_assign(event.layerId, std::move(active));
        } else if (event.kind == TimelinePlaybackEvent::Kind::Seeked) {
            auto it = active_.find(event.layerId);
            if (it == active_.end() || it->second.placementId != event.placementId) continue;
            ActivePlacement& active = it->second;
            const Placement* placement =
                findPlacement(composition, playback.pageId, event.placementId);
            int64_t clipStartTick = event.clipTick;
            bool placementLoop = active.placementLoop;
            if (placement) {
                if (clipStartTick == 0)
                    clipStartTick = placement->offsetTick +
                                    std::max<int64_t>(0, event.tick - placement->startTick);
                placementLoop = placement->loop;
            }
            active.placementClipStartTick = clipStartTick;
            active.placementLoop = placementLoop;
            active.seekSerial++;
            const TransportContext ctx =
                makeContext(active, playback, event.tick, layerIndex);
            active.context = ctx;
            for (LaneInstance& instance : active.lanes) {
                if (!instance.lane) continue;
                instance.lane->setLoop(playback.loop, active.placementLoop);
                instance.lane->seek(ctx);
            }

            PlacementRuntimeChange change;
            change.kind = PlacementRuntimeChange::Kind::Seeked;
            change.placementId = active.placementId;
            change.clipId = active.clipId;
            change.layerId = active.layerId;
            change.layerIndex = layerIndex;
            change.instanceKey = active.instanceKey;
            change.placementClipStartTick = clipStartTick;
            change.placementLoop = placementLoop;
            change.seekSerial = active.seekSerial;
            change.context = ctx;
            change.plan = active.plan;
            changes.push_back(std::move(change));
        } else if (event.kind == TimelinePlaybackEvent::Kind::Stopped) {
            auto it = active_.find(event.layerId);
            if (it == active_.end()) continue;
            if (it->second.placementId != event.placementId) continue; // Session override won
            ActivePlacement& active = it->second;
            stopLanes(active);
            PlacementRuntimeChange change;
            change.kind = PlacementRuntimeChange::Kind::Stopped;
            change.placementId = active.placementId;
            change.clipId = active.clipId;
            change.layerId = active.layerId;
            change.layerIndex = layerIndex;
            change.instanceKey = active.instanceKey;
            change.context = makeContext(active, playback, event.tick, layerIndex);
            changes.push_back(std::move(change));
            active_.erase(it);
        }
    }
    return changes;
}

} // namespace rona::core
