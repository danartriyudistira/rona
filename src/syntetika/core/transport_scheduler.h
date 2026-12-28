#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace syntetika::core {

/// Transport boundary command kinds. The scheduler only orders/executes boundary timing;
/// the owner (SessionController / Timeline) decides what each command means.
enum class TransportEventKind {
    Launch,       ///< launch a clip/cell on `layerId` (target = column/slot)
    LaunchColumn, ///< launch a column (target = column)
    Stop,         ///< stop a layer or placement (target = optional id)
    Clear,        ///< clear/eject a layer (target = optional id)
    Seek,         ///< seek transport (atBeat carries the target beat)
    TimelineStart,///< start a Timeline placement (placementId/clipId/tick carry identity)
    TimelineStop  ///< stop a Timeline placement at its end boundary
};

struct TransportEvent {
    uint64_t id = 0;
    double atBeat = 0.0;
    TransportEventKind kind = TransportEventKind::Launch;
    int layerId = -1;
    int target = -1;
    // Timeline boundary identity (0 for Session events). layerId above stores the layer row.
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    uint64_t placementLayerId = 0;
    int64_t tick = 0;
};

struct DueTransportEvent {
    TransportEvent event;
    /// Sample offset inside the current audio block where the boundary falls.
    int offsetSamples = 0;
};

/// Pure, allocation-free-on-collect transport boundary scheduler contract (G2.2).
/// Single authoritative queue: commands are scheduled in absolute beats, deduplicated per
/// (kind, layerId, target) so re-queueing the same action replaces its boundary instead of
/// executing twice. `collectDue` is called once per audio block with the block's absolute
/// beat range and returns due events sorted by beat/time with sample offsets.
class TransportScheduler {
public:
    uint64_t schedule(TransportEventKind kind, double atBeat, int layerId = -1,
                      int target = -1, uint64_t placementId = 0, uint64_t clipId = 0,
                      uint64_t placementLayerId = 0, int64_t tick = 0) {
        if (!std::isfinite(atBeat)) atBeat = 0.0;
        for (TransportEvent& event : events_) {
            if (event.kind == kind && event.layerId == layerId && event.target == target &&
                event.placementId == placementId && event.clipId == clipId &&
                event.placementLayerId == placementLayerId && event.tick == tick) {
                event.atBeat = std::max(0.0, atBeat);
                return event.id;
            }
        }
        TransportEvent event;
        event.id = nextId_++;
        event.atBeat = std::max(0.0, atBeat);
        event.kind = kind;
        event.layerId = layerId;
        event.target = target;
        event.placementId = placementId;
        event.clipId = clipId;
        event.placementLayerId = placementLayerId;
        event.tick = tick;
        events_.push_back(event);
        return event.id;
    }

    bool cancel(uint64_t id) {
        const auto it = std::find_if(events_.begin(), events_.end(),
                                     [id](const TransportEvent& e) { return e.id == id; });
        if (it == events_.end()) return false;
        events_.erase(it);
        return true;
    }

    /// Cancels all pending events of `kind` (for layerId >= 0, only that layer).
    size_t cancelPending(TransportEventKind kind, int layerId = -1) {
        const size_t before = events_.size();
        events_.erase(std::remove_if(events_.begin(), events_.end(),
                                     [&](const TransportEvent& e) {
                                         return e.kind == kind &&
                                                (layerId < 0 || e.layerId == layerId);
                                     }),
                      events_.end());
        return before - events_.size();
    }

    /// Shifts every pending boundary by `deltaBeats` (e.g. tempo/resync or loop wrap).
    void shiftPending(double deltaBeats) {
        if (!std::isfinite(deltaBeats)) return;
        for (TransportEvent& event : events_)
            event.atBeat = std::max(0.0, event.atBeat + deltaBeats);
    }

    void clear() { events_.clear(); }
    bool empty() const { return events_.empty(); }
    size_t size() const { return events_.size(); }
    const std::vector<TransportEvent>& pending() const { return events_; }

    /// Real-time variant of collectDue: writes due events into caller storage without
    /// allocating (audio-thread safe). Returns the number written. If `capacity` is smaller
    /// than the number of due events, the remaining due events stay queued for the next call
    /// instead of being dropped.
    size_t collectDueInto(double blockStartBeat, double blockBeats, int blockFrames,
                          bool paused, DueTransportEvent* out, size_t capacity) {
        if (paused || blockFrames <= 0 || capacity == 0 || !out || events_.empty()) return 0;
        if (!std::isfinite(blockStartBeat)) blockStartBeat = 0.0;
        if (!std::isfinite(blockBeats) || blockBeats <= 0.0) blockBeats = 0.0;
        const double blockEnd = blockStartBeat + blockBeats;
        std::sort(events_.begin(), events_.end(), [](const TransportEvent& a,
                                                     const TransportEvent& b) {
            if (a.atBeat != b.atBeat) return a.atBeat < b.atBeat;
            return a.id < b.id;
        });
        constexpr double kEps = 1e-9;
        size_t count = 0;
        size_t kept = 0;
        for (size_t i = 0; i < events_.size(); ++i) {
            const TransportEvent& event = events_[i];
            const bool fire = blockBeats <= 0.0 ? event.atBeat <= blockStartBeat + kEps
                                                : event.atBeat < blockEnd - kEps;
            if (!fire || count >= capacity) {
                events_[kept++] = event;
                continue;
            }
            DueTransportEvent due;
            due.event = event;
            if (blockBeats <= 0.0 || event.atBeat <= blockStartBeat) {
                due.offsetSamples = 0;
            } else {
                const double ratio = (event.atBeat - blockStartBeat) / blockBeats;
                const long long offset = std::llround(ratio * static_cast<double>(blockFrames));
                due.offsetSamples =
                    static_cast<int>(std::clamp<long long>(offset, 0, blockFrames - 1));
            }
            out[count++] = due;
        }
        events_.resize(kept);
        return count;
    }

    /// Collects and removes every event due in [blockStartBeat, blockStartBeat + blockBeats).
    /// Events already in the past (overdue) are returned with offsetSamples = 0 (catch-up).
    /// When paused, nothing is consumed and no event is emitted.
    std::vector<DueTransportEvent> collectDue(double blockStartBeat, double blockBeats,
                                              int blockFrames, bool paused = false) {
        std::vector<DueTransportEvent> due;
        if (paused || blockFrames <= 0 || events_.empty()) return due;
        due.resize(events_.size());
        const size_t count =
            collectDueInto(blockStartBeat, blockBeats, blockFrames, paused, due.data(),
                           due.size());
        due.resize(count);
        return due;
    }

private:
    std::vector<TransportEvent> events_;
    uint64_t nextId_ = 1;
};

} // namespace syntetika::core
