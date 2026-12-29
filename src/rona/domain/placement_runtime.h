#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "rona/domain/clip_runtime_plan.h"
#include "rona/domain/timeline.h"
#include "rona/domain/timeline_playback.h"

namespace rona::core {

struct Composition;

/// Transport position and state passed to every ClipLane. Pure data; no engine types.
struct TransportContext {
    uint64_t pageId = 0;
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    uint64_t layerId = 0;
    uint64_t instanceKey = 0;
    int layerIndex = -1;
    int64_t songTick = 0;
    int64_t clipTick = 0;
    double clipSeconds = 0.0;
    double localBeat = 0.0;
    double bpm = 120.0;
    bool playing = false;
    bool paused = false;
    bool loop = false;          ///< Timeline loop region active
    bool placementLoop = false; ///< Placement.loop (loop-extend inside placement)
    int64_t seekSerial = 0;     ///< Monotonic per placement; heightens only on Seeked
};

/// Snapshot of host transport state for one PlacementRuntimeService::apply() call.
struct PlaybackTick {
    uint64_t pageId = 0;
    int64_t songTick = 0;
    double bpm = 120.0;
    bool playing = false;
    bool paused = false;
    TimelineLoop loop;

    static PlaybackTick fromPlayback(const TimelinePlayback& playback, uint64_t pageId = 0) {
        PlaybackTick tick;
        tick.pageId = pageId != 0 ? pageId : playback.pageId();
        tick.songTick = playback.tick();
        tick.bpm = playback.bpm();
        tick.playing = playback.playing();
        tick.paused = !playback.playing();
        tick.loop = playback.loop();
        return tick;
    }
};

/// One runtime lane for a clip placement. Providers implement only the operations their
/// capability needs; default methods are no-ops. `start` enters the active set,
/// `seek` moves inside an already-active placement without rebuilding/restarting.
class ClipLane {
public:
    virtual ~ClipLane() = default;
    virtual void start(const TransportContext& ctx) { (void)ctx; }
    virtual void seek(const TransportContext& ctx) { (void)ctx; }
    virtual void setPlaying(bool playing) { (void)playing; }
    virtual void stop() {}
    virtual void setLoop(const TimelineLoop& loop, bool placementLoop) {
        (void)loop;
        (void)placementLoop;
    }
};

/// Factory seam for engine/node modules. The Timeline never names concrete clip types;
/// it creates lanes by the provider key compiled into ClipRuntimePlan::lanes.
using ClipLaneFactory =
    std::function<std::unique_ptr<ClipLane>(const ClipRuntimePlan& plan, uint64_t placementId)>;

class ClipLaneRegistry {
public:
    bool registerProvider(const std::string& provider, ClipLaneFactory factory);
    bool hasProvider(const std::string& provider) const;
    std::unique_ptr<ClipLane> create(const std::string& provider, const ClipRuntimePlan& plan,
                                     uint64_t placementId) const;
    std::vector<std::string> providers() const;

private:
    std::unordered_map<std::string, ClipLaneFactory> providers_;
};

/// Generic runtime change emitted after applying Timeline playback events. Host UI/runtime
/// maps this onto LayerRuntime/render/audio state without inspecting clip types.
struct PlacementRuntimeChange {
    enum class Kind { Started, Seeked, Stopped, Looped, PageSwitched };
    Kind kind = Kind::Started;
    uint64_t placementId = 0;
    uint64_t clipId = 0;
    uint64_t layerId = 0;
    int layerIndex = -1;
    uint64_t instanceKey = 0;
    int64_t placementClipStartTick = 0;
    bool placementLoop = false;
    int64_t seekSerial = 0;
    uint64_t fromPageId = 0;
    uint64_t toPageId = 0;
    TransportContext context;
    ClipRuntimePlan plan;
};

/// Headless placement state machine and ClipLane dispatcher. It is the single place that
/// turns TimelinePlayer events into Started/Seeked/Stopped runtime state and lane calls:
/// - Started creates lanes from ClipRuntimePlan.lanes and calls start(ctx).
/// - Seeked bumps seekSerial and calls seek(ctx) on the SAME lanes (no restart/rebuild).
/// - Stopped calls stop() and releases lanes.
/// The host remains responsible for scheduling/rendering and owns the concrete providers.
class PlacementRuntimeService {
public:
    /// Stops and clears every active placement/lane.
    void reset();
    /// Stops lanes and clears state for one layer (e.g. when Session takes ownership).
    void releaseLayer(uint64_t layerId);

    std::vector<PlacementRuntimeChange> apply(
        const Composition& composition, const std::vector<TimelinePlaybackEvent>& events,
        const PlaybackTick& playback, ClipLaneRegistry* lanes = nullptr,
        const std::function<bool(uint64_t)>& layerOverridden = {});

    bool hasActivePlacement(uint64_t layerId) const;
    uint64_t activePlacementId(uint64_t layerId) const;
    /// Latest TransportContext of the active placement on `layerId` (updated on Started and
    /// Seeked). Hosts read Timeline clip tick/seek serial/loop from this service-owned state
    /// instead of duplicating placement bookkeeping in engine layer runtime structs.
    bool activeContext(uint64_t layerId, TransportContext& out) const;
    size_t activeCount() const { return active_.size(); }
    std::vector<uint64_t> activeLayerIds() const;

private:
    struct LaneInstance {
        std::string provider;
        std::unique_ptr<ClipLane> lane;
    };
    struct ActivePlacement {
        uint64_t placementId = 0;
        uint64_t clipId = 0;
        uint64_t layerId = 0;
        int layerIndex = -1;
        uint64_t instanceKey = 0;
        int64_t placementClipStartTick = 0;
        bool placementLoop = false;
        int64_t seekSerial = 0;
        TransportContext context; ///< latest context delivered to the lane providers
        ClipRuntimePlan plan;
        std::vector<LaneInstance> lanes;
    };

    static TransportContext makeContext(const ActivePlacement& active,
                                        const PlaybackTick& playback, int64_t songTick,
                                        int layerIndex);
    static void stopLanes(ActivePlacement& active);

    std::unordered_map<uint64_t, ActivePlacement> active_; ///< keyed by layerId
};

} // namespace rona::core
