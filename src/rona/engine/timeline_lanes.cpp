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
/// state for their layer and push Timeline actions (offset, loop, seek serial) into the
/// AudioEngine; MIDI providers additionally seek the layer's MIDI voice directly.
class TimelineTransportLane final : public core::ClipLane {
public:
    TimelineTransportLane(std::string provider, std::string capability, bool midiSeek)
        : provider_(std::move(provider)), capability_(std::move(capability)), midiSeek_(midiSeek) {}

    void start(const core::TransportContext& ctx) override {
        ctx_ = ctx;
        active_ = true;
        playing_ = ctx.playing;
        paused_ = ctx.paused;
        placementLoop_ = ctx.placementLoop;
        publishState();
        if (midiSeek_)
            seekMidi(ctx);
        pushAudioState();
    }

    void seek(const core::TransportContext& ctx) override {
        ctx_ = ctx;
        playing_ = ctx.playing;
        paused_ = ctx.paused;
        placementLoop_ = ctx.placementLoop;
        publishState();
        if (midiSeek_)
            seekMidi(ctx);
        pushAudioState();
    }

    void setPlaying(bool playing) override {
        playing_ = playing;
        paused_ = !playing;
        publishState();
    }

    void setLoop(const core::TimelineLoop& loop, bool placementLoop) override {
        loop_ = loop;
        placementLoop_ = placementLoop;
        if (!active_) return;
        ctx_.placementLoop = placementLoop;
        ctx_.loop = loop.enabled && loop.endTick > loop.startTick;
        publishState();
        pushAudioState();
    }

    void stop() override {
        active_ = false;
        // Keep the retired placement timing available for a Studio program snapshot that
        // may still be playing this placement after the live Timeline stopped.
        publishState();
        if (ctx_.placementId != 0 && ctx_.clipId != 0) {
            AudioEngine::instance().setTimelineClipState(ctx_.placementId, ctx_.clipId, 0.0,
                                                         false, 0, false);
        }
    }

    const std::string& provider() const { return provider_; }
    const std::string& capability() const { return capability_; }
    bool active() const { return active_; }
    bool playing() const { return playing_; }
    bool placementLoop() const { return placementLoop_; }
    const core::TimelineLoop& loop() const { return loop_; }
    const core::TransportContext& context() const { return ctx_; }

private:
    void publishState() {
        if (ctx_.placementId == 0) return;
        TimelineLaneState state;
        state.layerId = ctx_.layerId;
        state.placementId = ctx_.placementId;
        state.clipId = ctx_.clipId;
        state.layerIndex = ctx_.layerIndex;
        state.clipStartTick = ctx_.clipTick;
        state.clipOffsetSeconds = ctx_.clipSeconds;
        state.seekSerial = ctx_.seekSerial;
        state.placementLoop = placementLoop_;
        state.active = active_;
        state.playing = playing_;
        state.paused = paused_;
        setTimelineLaneState(state);
    }

    void pushAudioState() {
        if (midiSeek_) return;
        if (!active_ || ctx_.placementId == 0 || ctx_.clipId == 0) return;
        AudioEngine::instance().setTimelineClipState(ctx_.placementId, ctx_.clipId,
                                                     ctx_.clipSeconds, placementLoop_,
                                                     ctx_.seekSerial, true);
    }

    void seekMidi(const core::TransportContext& ctx) {
        if (ctx.layerIndex < 0) return;
        AudioEngine::instance().seekLayerClipBeat(static_cast<size_t>(ctx.layerIndex),
                                                  ctx.localBeat);
    }

    std::string provider_;
    std::string capability_;
    bool midiSeek_ = false;
    core::TransportContext ctx_;
    core::TimelineLoop loop_;
    bool placementLoop_ = false;
    bool playing_ = false;
    bool paused_ = false;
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
    auto addProvider = [&](const char* name, const char* capability, bool midiSeek) {
        const std::string provider = name;
        const std::string cap = capability;
        if (registry.registerProvider(
                provider, [provider, cap, midiSeek](const core::ClipRuntimePlan&,
                                                    uint64_t) -> std::unique_ptr<core::ClipLane> {
                    return std::make_unique<TimelineTransportLane>(provider, cap, midiSeek);
                }))
            ++count;
    };
    // Every provider key emitted by ClipRuntimePlan::lanes has a registered lane factory.
    addProvider("midi.clip", "midi", true);
    addProvider("media.video", "visual", false);
    addProvider("media.audio", "audio", false);
    addProvider("graph.visual", "visual", false);
    addProvider("graph.audio", "audio", false);
    addProvider("generic.visual", "visual", false);
    return count;
}

} // namespace rona::render
