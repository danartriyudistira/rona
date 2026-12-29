#include "rona/domain/timeline_playback.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "rona/domain/model.h"

namespace rona::core {

SongClock::SongClock(int ppq, double bpm, int sampleRate)
    : ppq_(std::max(1, ppq)),
      bpm_(bpm > 1.0 ? bpm : 120.0),
      sampleRate_(sampleRate >= 8000 ? sampleRate : 48000) {}

void SongClock::setBpm(double bpm) {
    if (bpm > 1.0 && std::isfinite(bpm)) bpm_ = bpm;
}

void SongClock::setSampleRate(int sampleRate) {
    if (sampleRate >= 8000) sampleRate_ = sampleRate;
}

void SongClock::setLoop(const TimelineLoop& loop) {
    loop_ = loop;
    if (loop_.endTick < loop_.startTick) loop_.endTick = loop_.startTick;
}

int64_t SongClock::tick() const {
    return static_cast<int64_t>(std::floor(positionTicks_ + 1e-6));
}

double SongClock::seconds() const { return elapsedSeconds_; }

double SongClock::ticksPerSecond() const {
    return bpm_ / 60.0 * static_cast<double>(ppq_);
}

double SongClock::ticksPerFrame() const {
    return ticksPerSecond() / static_cast<double>(sampleRate_);
}

double SongClock::secondsPerTick() const {
    return 1.0 / ticksPerSecond();
}

double SongClock::ticksToBeats(double ticks) const {
    return ticks / static_cast<double>(ppq_);
}

double SongClock::ticksToSeconds(double ticks) const {
    return ticks / ticksPerSecond();
}

void SongClock::seekTick(int64_t target) {
    if (target < 0) target = 0;
    if (loop_.enabled && loop_.endTick > loop_.startTick && target >= loop_.endTick) {
        const int64_t length = loop_.endTick - loop_.startTick;
        target = loop_.startTick + (target - loop_.startTick) % length;
    }
    positionTicks_ = static_cast<double>(target);
    elapsedSeconds_ = ticksToSeconds(positionTicks_);
}

int64_t SongClock::advanceFrames(int frames, int* wrapped) {
    if (wrapped) *wrapped = 0;
    if (!playing_ || frames <= 0) return tick();
    return advanceTicks(static_cast<double>(frames) * ticksPerFrame(), wrapped);
}

int64_t SongClock::advanceTicks(double deltaTicks, int* wrapped) {
    if (wrapped) *wrapped = 0;
    if (!playing_ || !(deltaTicks > 0.0) || !std::isfinite(deltaTicks)) return tick();
    positionTicks_ += deltaTicks;
    elapsedSeconds_ += ticksToSeconds(deltaTicks);
    if (loop_.enabled && loop_.endTick > loop_.startTick &&
        positionTicks_ >= static_cast<double>(loop_.endTick)) {
        const double start = static_cast<double>(loop_.startTick);
        const double length = static_cast<double>(loop_.endTick - loop_.startTick);
        const double over = positionTicks_ - static_cast<double>(loop_.endTick);
        const int loops = 1 + static_cast<int>(std::floor(over / length));
        if (wrapped) *wrapped = loops;
        positionTicks_ = start + std::fmod(over, length);
        if (positionTicks_ >= static_cast<double>(loop_.endTick)) positionTicks_ = start;
    }
    return tick();
}

void TimelinePlayer::configure(const Composition& composition) {
    std::vector<uint64_t> layerIds;
    layerIds.reserve(composition.layers.size());
    for (const Layer& layer : composition.layers) layerIds.push_back(layer.id);
    configureTimeline(composition.timeline, layerIds);
}

void TimelinePlayer::configureTimeline(const Timeline& timeline,
                                       const std::vector<uint64_t>& layerIds) {
    timeline_ = timeline;
    loop_ = timeline_.loop;
    sorted_.clear();
    all_.clear();
    layerOrder_ = layerIds;
    overriddenLayers_.clear();
    active_.clear();
    tick_ = 0;
    seeded_ = false;
    for (const Placement& placement : timeline_.placements) {
        int layerIndex = -1;
        for (size_t i = 0; i < layerIds.size(); ++i)
            if (layerIds[i] == placement.layerId) {
                layerIndex = static_cast<int>(i);
                break;
            }
        if (layerIndex < 0) continue;
        all_.push_back(PlacementInfo{placement, layerIndex});
    }
    rebuildSorted();
}

void TimelinePlayer::rebuildSorted() {
    sorted_ = all_;
    std::stable_sort(sorted_.begin(), sorted_.end(),
                     [](const PlacementInfo& a, const PlacementInfo& b) {
                         if (a.placement.startTick != b.placement.startTick)
                             return a.placement.startTick < b.placement.startTick;
                         if (a.layerIndex != b.layerIndex) return a.layerIndex < b.layerIndex;
                         return a.placement.id < b.placement.id;
                     });
}

const TimelinePlayer::PlacementInfo* TimelinePlayer::infoFor(uint64_t placementId) const {
    for (const PlacementInfo& info : all_)
        if (info.placement.id == placementId) return &info;
    return nullptr;
}

TimelinePlaybackEvent TimelinePlayer::eventFor(const PlacementInfo& info,
                                               TimelinePlaybackEvent::Kind kind,
                                               int64_t tick) const {
    TimelinePlaybackEvent event;
    event.kind = kind;
    event.placementId = info.placement.id;
    event.clipId = info.placement.clipId;
    event.layerId = info.placement.layerId;
    event.layerIndex = info.layerIndex;
    event.tick = tick;
    event.clipTick = info.placement.offsetTick +
                     std::max<int64_t>(0, tick - info.placement.startTick);
    return event;
}

std::vector<uint64_t> TimelinePlayer::activePlacementIds() const { return active_; }

bool TimelinePlayer::isActive(uint64_t placementId) const {
    return std::find(active_.begin(), active_.end(), placementId) != active_.end();
}

TimelineSnapshot TimelinePlayer::snapshot() const {
    TimelineSnapshot snapshot;
    snapshot.songTick = tick_;
    for (uint64_t id : active_) {
        const PlacementInfo* info = infoFor(id);
        if (!info) continue;
        const Placement& p = info->placement;
        TimelineSnapshotEntry entry;
        entry.placementId = p.id;
        entry.clipId = p.clipId;
        entry.layerId = p.layerId;
        entry.layerIndex = static_cast<size_t>(std::max(0, info->layerIndex));
        entry.startTick = p.startTick;
        entry.lengthTicks = p.lengthTicks;
        entry.offsetTick = p.offsetTick;
        entry.localTick = tick_ - p.startTick;
        entry.clipTick = p.offsetTick + entry.localTick;
        entry.loop = p.loop;
        entry.label = p.label;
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

void TimelinePlayer::overrideLayer(uint64_t layerId) {
    if (layerId == 0) return;
    if (!isLayerOverridden(layerId)) overriddenLayers_.push_back(layerId);
}

void TimelinePlayer::clearLayerOverride(uint64_t layerId) {
    overriddenLayers_.erase(
        std::remove(overriddenLayers_.begin(), overriddenLayers_.end(), layerId),
        overriddenLayers_.end());
}

bool TimelinePlayer::isLayerOverridden(uint64_t layerId) const {
    return std::find(overriddenLayers_.begin(), overriddenLayers_.end(), layerId) !=
           overriddenLayers_.end();
}

std::vector<TimelinePlaybackEvent> TimelinePlayer::seek(int64_t tick) {
    std::vector<TimelinePlaybackEvent> events;
    if (tick < 0) tick = 0;
    if (loop_.enabled && loop_.endTick > loop_.startTick && tick >= loop_.endTick) {
        const int64_t length = loop_.endTick - loop_.startTick;
        tick = loop_.startTick + (tick - loop_.startTick) % length;
    }
    std::set<uint64_t> oldActive(active_.begin(), active_.end());
    std::vector<uint64_t> next;
    for (const PlacementInfo& info : sorted_) {
        const Placement& p = info.placement;
        if (tick >= p.startTick && tick < p.endTick()) next.push_back(p.id);
    }
    std::sort(next.begin(), next.end());
    overriddenLayers_.clear();
    tick_ = tick;
    seeded_ = true;
    active_.clear();
    // Stop anything that was sounding at the previous position before starting new ones.
    if (!oldActive.empty()) {
        for (const PlacementInfo& info : sorted_) {
            if (!oldActive.count(info.placement.id)) continue;
            if (std::find(next.begin(), next.end(), info.placement.id) != next.end()) continue;
            events.push_back(eventFor(info, TimelinePlaybackEvent::Kind::Stopped, tick));
        }
    }
    active_ = next;
    for (const PlacementInfo& info : sorted_) {
        if (std::find(active_.begin(), active_.end(), info.placement.id) == active_.end())
            continue;
        const bool wasActive = oldActive.count(info.placement.id) > 0;
        events.push_back(eventFor(info,
                                  wasActive ? TimelinePlaybackEvent::Kind::Seeked
                                            : TimelinePlaybackEvent::Kind::Started,
                                  tick));
    }
    return events;
}

namespace {

std::vector<uint64_t> activeAt(const std::vector<TimelinePlayer::PlacementInfo>& sorted,
                               int64_t tick) {
    std::vector<uint64_t> out;
    for (const auto& info : sorted) {
        const Placement& p = info.placement;
        if (tick >= p.startTick && tick < p.endTick()) out.push_back(p.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::vector<TimelinePlaybackEvent> TimelinePlayer::advanceTo(int64_t newTick,
                                                             bool wrapAtLoop,
                                                             bool allowStartsAtEnd) {
    if (newTick < tick_) return seek(newTick);
    std::vector<TimelinePlaybackEvent> events;
    if (!seeded_) {
        events = seek(tick_);
        if (newTick <= tick_) return events;
    }
    if (newTick == tick_) return events;

    const auto runSegment = [&](int64_t from, int64_t to, bool allowStartsAtEnd) {
        if (to < from) return;
        std::set<int64_t> boundaries;
        for (const PlacementInfo& info : sorted_) {
            const Placement& p = info.placement;
            if (p.startTick > from && p.startTick <= to) boundaries.insert(p.startTick);
            if (p.endTick() > from && p.endTick() <= to) boundaries.insert(p.endTick());
        }
        for (int64_t boundary : boundaries) {
            // Any placement boundary on an overridden layer hands control back to Timeline.
            // Collect first so multiple layers with a boundary at the same tick all release
            // their override in this pass (erasing while iterating would skip the rest).
            std::vector<uint64_t> releaseLayers;
            for (uint64_t layerId : overriddenLayers_) {
                for (const PlacementInfo& info : sorted_) {
                    if (info.placement.layerId != layerId) continue;
                    if (info.placement.startTick == boundary ||
                        info.placement.endTick() == boundary) {
                        releaseLayers.push_back(layerId);
                        break;
                    }
                }
            }
            for (uint64_t layerId : releaseLayers) clearLayerOverride(layerId);
            std::vector<uint64_t> now = activeAt(sorted_, boundary);
            if (!allowStartsAtEnd && boundary == to) {
                // Loop end is exclusive: placements starting exactly at loop end belong to
                // the next pass and must not start here.
                now.erase(std::remove_if(now.begin(), now.end(),
                                         [&](uint64_t id) {
                                             const PlacementInfo* info = infoFor(id);
                                             return info &&
                                                    info->placement.startTick == boundary;
                                         }),
                          now.end());
            }
            std::set<uint64_t> nowSet(now.begin(), now.end());
            std::set<uint64_t> oldSet(active_.begin(), active_.end());
            // Stopped: active before boundary, not sounding at boundary.
            for (const PlacementInfo& info : sorted_) {
                const uint64_t id = info.placement.id;
                if (!oldSet.count(id) || nowSet.count(id)) continue;
                if (isLayerOverridden(info.placement.layerId)) continue;
                events.push_back(eventFor(info, TimelinePlaybackEvent::Kind::Stopped, boundary));
            }
            // Started: sounding at boundary, not active before.
            for (const PlacementInfo& info : sorted_) {
                const uint64_t id = info.placement.id;
                if (!nowSet.count(id) || oldSet.count(id)) continue;
                if (isLayerOverridden(info.placement.layerId)) continue;
                events.push_back(eventFor(info, TimelinePlaybackEvent::Kind::Started, boundary));
            }
            // Keep state in sync for non-overridden layers; overridden layers keep their
            // previous active set so clearing the override emits the correct transition.
            std::vector<uint64_t> next;
            for (uint64_t id : active_) {
                const PlacementInfo* info = infoFor(id);
                if (info && isLayerOverridden(info->placement.layerId)) next.push_back(id);
            }
            for (uint64_t id : now) {
                const PlacementInfo* info = infoFor(id);
                if (info && isLayerOverridden(info->placement.layerId)) continue;
                next.push_back(id);
            }
            std::sort(next.begin(), next.end());
            active_ = std::move(next);
        }
        tick_ = to;
    };

    if (wrapAtLoop && loop_.enabled && loop_.endTick > loop_.startTick &&
        newTick >= loop_.endTick) {
        runSegment(tick_, loop_.endTick, false);
        // End of loop: stop every sounding placement, then announce the wrap.
        for (uint64_t id : active_) {
            const PlacementInfo* info = infoFor(id);
            if (!info) continue;
            if (isLayerOverridden(info->placement.layerId)) continue;
            events.push_back(eventFor(*info, TimelinePlaybackEvent::Kind::Stopped,
                                      loop_.endTick));
        }
        active_.clear();
        overriddenLayers_.clear();
        const int64_t length = loop_.endTick - loop_.startTick;
        const int64_t remaining = newTick - loop_.endTick;
        const int64_t wrappedTick = loop_.startTick + remaining % length;
        TimelinePlaybackEvent looped;
        looped.kind = TimelinePlaybackEvent::Kind::Looped;
        looped.tick = loop_.startTick;
        events.push_back(looped);
        tick_ = loop_.startTick;
        // Seed placements already sounding at loop start (e.g. startTick == loop.startTick).
        active_ = activeAt(sorted_, loop_.startTick);
        for (const PlacementInfo& info : sorted_) {
            if (std::find(active_.begin(), active_.end(), info.placement.id) == active_.end())
                continue;
            events.push_back(eventFor(info, TimelinePlaybackEvent::Kind::Started,
                                      loop_.startTick));
        }
        runSegment(loop_.startTick, wrappedTick, true);
    } else {
        runSegment(tick_, newTick, allowStartsAtEnd);
    }
    return events;
}

int firstBoundaryOffsetFrames(double blockStartTicks, int blockFrames,
                              double ticksPerFrame, int64_t boundaryTick) {
    if (blockFrames <= 0 || !(ticksPerFrame > 0.0) || !std::isfinite(ticksPerFrame)) return -1;
    const double start = blockStartTicks;
    const double boundary = static_cast<double>(boundaryTick);
    if (boundary <= start + 1e-9) return -1;
    const double end = start + ticksPerFrame * static_cast<double>(blockFrames);
    if (boundary > end + 1e-9) return -1;
    const double offset = (boundary - start) / ticksPerFrame;
    const long long rounded = std::llround(offset);
    return static_cast<int>(std::clamp<long long>(rounded, 0, blockFrames - 1));
}

std::vector<TimelinePlaybackEvent> TimelinePlayer::stop(int64_t resetTick) {
    std::vector<TimelinePlaybackEvent> events;
    for (uint64_t id : active_) {
        const PlacementInfo* info = infoFor(id);
        if (info) events.push_back(eventFor(*info, TimelinePlaybackEvent::Kind::Stopped, tick_));
    }
    active_.clear();
    overriddenLayers_.clear();
    tick_ = std::max<int64_t>(0, resetTick);
    seeded_ = false;
    return events;
}

void TimelinePlayback::configure(const Composition& composition) {
    layerIds_.clear();
    layerIds_.reserve(composition.layers.size());
    for (const Layer& layer : composition.layers) layerIds_.push_back(layer.id);
    pages_.clear();
    if (!composition.timeline_pages.empty()) {
        pages_.reserve(composition.timeline_pages.size());
        for (const TimelinePage& page : composition.timeline_pages)
            pages_.push_back(PageEntry{page.id, page.timeline});
        if (!findPage(composition.active_timeline_id))
            pageId_ = pages_.front().id;
        else
            pageId_ = composition.active_timeline_id;
    } else {
        pageId_ = 0;
    }
    const Timeline& timeline =
        pages_.empty() ? composition.timeline : findPage(pageId_)->timeline;
    clock_.setBpm(static_cast<double>(composition.bpm));
    clock_.setLoop(timeline.loop);
    player_.configureTimeline(timeline, layerIds_);
    player_.setLoop(timeline.loop);
    clock_.pause();
    clock_.seekTick(0);
    seeded_ = false;
    scrubbing_ = false;
    playBeforeScrub_ = false;
    pendingPageId_ = 0;
    pendingBoundaryTick_ = 0;
}

const TimelinePlayback::PageEntry* TimelinePlayback::findPage(uint64_t pageId) const {
    if (pageId == 0) return nullptr;
    for (const PageEntry& page : pages_)
        if (page.id == pageId) return &page;
    return nullptr;
}

bool TimelinePlayback::hasPage(uint64_t pageId) const {
    if (pages_.empty()) return pageId == 0;
    return findPage(pageId) != nullptr;
}

std::vector<uint64_t> TimelinePlayback::pageIds() const {
    std::vector<uint64_t> out;
    out.reserve(pages_.size());
    for (const PageEntry& page : pages_) out.push_back(page.id);
    return out;
}

int64_t TimelinePlayback::pageStartTick(const Timeline& timeline) {
    if (timeline.loop.enabled && timeline.loop.endTick > timeline.loop.startTick)
        return timeline.loop.startTick;
    return 0;
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::performPageSwitch(
    uint64_t targetPageId, int64_t atTick, bool quantized, bool advanceOld) {
    std::vector<TimelinePlaybackEvent> events;
    const PageEntry* target = findPage(targetPageId);
    if (!target) return events;
    const uint64_t fromId = pageId_;
    const bool playingNow = clock_.playing();
    if (advanceOld && atTick > player_.tick()) {
        // Advance the old page to the switch boundary without wrapping it: a switch at
        // loop end must emit only tail boundaries and then Stopped, never Looped/Started.
        auto oldEvents = player_.advanceTo(atTick, false);
        events.insert(events.end(), oldEvents.begin(), oldEvents.end());
    }
    auto stopped = player_.stop(atTick);
    events.insert(events.end(), stopped.begin(), stopped.end());

    TimelinePlaybackEvent switched;
    switched.kind = TimelinePlaybackEvent::Kind::PageSwitched;
    switched.tick = atTick;
    switched.fromPageId = fromId;
    switched.toPageId = targetPageId;
    switched.newPageTick = pageStartTick(target->timeline);
    switched.quantized = quantized;
    events.push_back(switched);

    pageId_ = targetPageId;
    pendingPageId_ = 0;
    pendingBoundaryTick_ = 0;
    player_.configureTimeline(target->timeline, layerIds_);
    player_.setLoop(target->timeline.loop);
    clock_.setLoop(target->timeline.loop);
    clock_.seekTick(switched.newPageTick);
    seeded_ = false;
    if (playingNow) {
        auto reseeded = player_.seek(switched.newPageTick);
        events.insert(events.end(), reseeded.begin(), reseeded.end());
        seeded_ = true;
    } else {
        (void)player_.stop(switched.newPageTick); // silent reposition to page start
    }
    return events;
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::requestPageSwitch(uint64_t targetId,
                                                                       bool quantized) {
    if (!findPage(targetId)) return {};
    if (targetId == pageId_) {
        // Choosing the already-active page cancels a queued switch instead of leaving it
        // pending to fire at the next bar boundary.
        cancelPendingPageSwitch();
        return {};
    }
    if (quantized && clock_.playing() && !scrubbing_) {
        const int64_t tick = player_.tick();
        const int64_t barTicks = static_cast<int64_t>(kTimelinePpq) * 4;
        int64_t boundary = (std::max<int64_t>(0, tick) / barTicks + 1) * barTicks;
        const TimelineLoop oldLoop = player_.loop();
        if (oldLoop.enabled && oldLoop.endTick > oldLoop.startTick &&
            oldLoop.endTick > tick && oldLoop.endTick < boundary)
            boundary = oldLoop.endTick;
        pendingPageId_ = targetId;
        pendingBoundaryTick_ = boundary;
        return {};
    }
    return performPageSwitch(targetId, player_.tick(), quantized && clock_.playing(), false);
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::switchPage(uint64_t targetId) {
    return requestPageSwitch(targetId, false);
}

void TimelinePlayback::setBpm(double bpm) { clock_.setBpm(bpm); }

void TimelinePlayback::setSampleRate(int sampleRate) { clock_.setSampleRate(sampleRate); }

void TimelinePlayback::setLoop(const TimelineLoop& loop) {
    clock_.setLoop(loop);
    player_.setLoop(loop);
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::play() {
    if (scrubbing_ || clock_.playing()) return {};
    const TimelineLoop loop = player_.loop();
    if (!loop.enabled) {
        const int64_t duration = player_.durationTicks();
        if (duration > 0 && clock_.tick() >= duration) {
            clock_.seekTick(0);
            seeded_ = false;
        }
    }
    clock_.play();
    if (seeded_) return {};
    seeded_ = true;
    return player_.seek(clock_.tick());
}

void TimelinePlayback::pause() {
    if (clock_.playing()) clock_.pause();
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::stop() {
    const TimelineLoop loop = player_.loop();
    const int64_t resetTick = loop.enabled && loop.endTick > loop.startTick ? loop.startTick : 0;
    auto events = player_.stop(resetTick);
    clock_.seekTick(resetTick);
    clock_.pause();
    seeded_ = false;
    scrubbing_ = false;
    playBeforeScrub_ = false;
    pendingPageId_ = 0;
    pendingBoundaryTick_ = 0;
    return events;
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::seek(int64_t tick) {
    pendingPageId_ = 0;
    pendingBoundaryTick_ = 0;
    clock_.seekTick(tick);
    seeded_ = true;
    return player_.seek(clock_.tick());
}

void TimelinePlayback::beginScrub() {
    if (scrubbing_) return;
    playBeforeScrub_ = clock_.playing();
    if (clock_.playing()) clock_.pause();
    scrubbing_ = true;
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::scrubTo(int64_t tick) {
    if (!scrubbing_) beginScrub();
    pendingPageId_ = 0;
    pendingBoundaryTick_ = 0;
    clock_.seekTick(tick);
    seeded_ = true;
    return player_.seek(clock_.tick());
}

void TimelinePlayback::endScrub() {
    if (!scrubbing_) return;
    scrubbing_ = false;
    if (playBeforeScrub_) clock_.play();
    playBeforeScrub_ = false;
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::advanceTicks(double deltaTicks, int* wrapped) {
    if (wrapped) *wrapped = 0;
    if (!clock_.playing() || !(deltaTicks > 0.0) || !std::isfinite(deltaTicks)) return {};
    int localWrapped = 0;
    int64_t newTick = clock_.advanceTicks(deltaTicks, &localWrapped);
    if (pendingPageId_ != 0 && (newTick >= pendingBoundaryTick_ || localWrapped > 0)) {
        const uint64_t target = pendingPageId_;
        const int64_t boundary = pendingBoundaryTick_;
        if (wrapped) *wrapped = 0;
        return performPageSwitch(target, boundary, true, true);
    }
    const TimelineLoop loop = player_.loop();
    const int64_t duration = player_.durationTicks();
    // A queued quantized page switch may target a bar past the current page's duration;
    // keep the clock running until that boundary instead of pausing at the end first.
    if (pendingPageId_ == 0 && !loop.enabled && duration > 0 && newTick >= duration) {
        clock_.seekTick(duration);
        clock_.pause();
        newTick = duration;
    }
    if (wrapped) *wrapped = localWrapped;
    std::vector<TimelinePlaybackEvent> events;
    if (localWrapped > 0) {
        // Advance through the tail of the final block up to loop end with wrap suppressed
        // so placements that start or stop in that tail emit their boundaries first.
        if (player_.tick() < loop.endTick) {
            auto tail = player_.advanceTo(loop.endTick, false, false);
            events.insert(events.end(), tail.begin(), tail.end());
        }
        // Loop wrap stops every active placement at loop end, clears overrides, announces
        // Looped, then seeds the placements active at the wrapped tick.
        auto stopped = player_.stop(loop.endTick);
        events.insert(events.end(), stopped.begin(), stopped.end());
        TimelinePlaybackEvent looped;
        looped.kind = TimelinePlaybackEvent::Kind::Looped;
        looped.tick = loop.startTick;
        events.push_back(looped);
        auto reseeded = player_.seek(newTick);
        events.insert(events.end(), reseeded.begin(), reseeded.end());
        seeded_ = true;
        return events;
    }
    if (newTick < player_.tick()) {
        auto reseeded = player_.seek(newTick);
        events.insert(events.end(), reseeded.begin(), reseeded.end());
        seeded_ = true;
        return events;
    }
    seeded_ = true;
    return player_.advanceTo(newTick);
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::advanceBeats(double deltaBeats, int* wrapped) {
    return advanceTicks(deltaBeats * static_cast<double>(kTimelinePpq), wrapped);
}

std::vector<TimelinePlaybackEvent> TimelinePlayback::advanceFrames(int frames, int* wrapped) {
    if (wrapped) *wrapped = 0;
    if (frames <= 0) return {};
    return advanceTicks(static_cast<double>(frames) * clock_.ticksPerFrame(), wrapped);
}

void TimelinePlayback::overrideLayer(uint64_t layerId) { player_.overrideLayer(layerId); }

void TimelinePlayback::clearLayerOverride(uint64_t layerId) {
    player_.clearLayerOverride(layerId);
}

} // namespace rona::core
