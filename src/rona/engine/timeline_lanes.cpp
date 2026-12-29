#include "rona/engine/timeline_lanes.h"

#include <memory>
#include <mutex>
#include <unordered_map>

#include "rona/engine/audio_engine.h"
#include "rona/engine/timeline_lane_state.h"

namespace rona::render {
namespace {

std::mutex& laneStateMutex() {
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<uint64_t, TimelineLaneState>& laneStates() {
    static std::unordered_map<uint64_t, TimelineLaneState> states;
    return states;
}

/// One provider lane for every ClipRuntimePlan lane. Providers own the Timeline transport
/// state for their placement and push Timeline actions (offset/loop/seek serial) into the
/// AudioEngine; MIDI providers additionally seek the layer's MIDI voice directly.
class TimelineTransportLane final : public core::ClipLane {
public:
    explicit TimelineTransportLane(bool midiSeek) : midiSeek_(midiSeek) {}

    void start(const core::TransportContext& ctx) override {
        ctx_ = ctx;
        active_ = true;
        placementLoop_ = ctx.placementLoop;
        publishState();
        if (midiSeek_) seekMidi(ctx);
        pushAudioState();
    }

    void seek(const core::TransportContext& ctx) override {
        ctx_ = ctx;
        placementLoop_ = ctx.placementLoop;
        publishState();
        if (midiSeek_) seekMidi(ctx);
        pushAudioState();
    }

    void setLoop(const core::TimelineLoop&, bool placementLoop) override {
        // PlacementRuntimeService calls setLoop immediately before start()/seek(); the
        // following call publishes one consistent context instead of a transient one.
        placementLoop_ = placementLoop;
    }

    void stop() override {
        active_ = false;
        // Keep the retired placement timing in both maps for a Studio program snapshot.
        if (ctx_.placementId != 0 && ctx_.clipId != 0) {
            AudioEngine::instance().setTimelineClipState(ctx_.placementId, ctx_.clipId, 0, false,
                                                         0, false);
        }
    }

private:
    void publishState() {
        if (ctx_.placementId == 0) return;
        TimelineLaneState state;
        state.placementId = ctx_.placementId;
        state.clipId = ctx_.clipId;
        state.clipStartTick = ctx_.clipTick;
        state.seekSerial = ctx_.seekSerial;
        state.placementLoop = placementLoop_;
        setTimelineLaneState(state);
    }

    void pushAudioState() {
        if (midiSeek_) return;
        if (!active_ || ctx_.placementId == 0 || ctx_.clipId == 0) return;
        AudioEngine::instance().setTimelineClipState(ctx_.placementId, ctx_.clipId,
                                                     ctx_.clipTick, placementLoop_,
                                                     ctx_.seekSerial, true);
    }

    void seekMidi(const core::TransportContext& ctx) {
        if (ctx.layerIndex < 0) return;
        AudioEngine::instance().seekLayerClipBeat(static_cast<size_t>(ctx.layerIndex),
                                                  ctx.localBeat);
    }

    core::TransportContext ctx_;
    bool placementLoop_ = false;
    bool midiSeek_ = false;
    bool active_ = false;
};

} // namespace

bool timelineLaneStateForPlacement(uint64_t placementId, TimelineLaneState& out) {
    if (placementId == 0) return false;
    std::lock_guard<std::mutex> lock(laneStateMutex());
    const auto it = laneStates().find(placementId);
    if (it == laneStates().end()) return false;
    out = it->second;
    return true;
}

void setTimelineLaneState(const TimelineLaneState& state) {
    if (state.placementId == 0) return;
    std::lock_guard<std::mutex> lock(laneStateMutex());
    laneStates()[state.placementId] = state;
}

void clearAllTimelineLaneStates() {
    std::lock_guard<std::mutex> lock(laneStateMutex());
    laneStates().clear();
}

int registerBuiltinTimelineLanes(core::ClipLaneRegistry& registry) {
    int count = 0;
    auto addProvider = [&](const char* name, bool midiSeek) {
        const std::string provider = name;
        if (registry.registerProvider(
                provider, [midiSeek](const core::ClipRuntimePlan&,
                                     uint64_t) -> std::unique_ptr<core::ClipLane> {
                    return std::make_unique<TimelineTransportLane>(midiSeek);
                }))
            ++count;
    };
    // Every provider key emitted by ClipRuntimePlan::lanes has a registered lane factory.
    addProvider("midi.clip", true);
    addProvider("media.video", false);
    addProvider("media.audio", false);
    addProvider("graph.visual", false);
    addProvider("graph.audio", false);
    addProvider("generic.visual", false);
    return count;
}

} // namespace rona::render
