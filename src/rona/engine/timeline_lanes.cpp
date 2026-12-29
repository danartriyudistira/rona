#include "rona/engine/timeline_lanes.h"

#include <memory>

#include "rona/engine/audio_engine.h"

namespace rona::render {
namespace {

/// MIDI clip lane (`midi.clip`): keeps the layer MIDI clip playhead locked to the
/// placement's clip-local beat. Started (mid-placement entry/loop) and Seeked reposition the
/// existing LayerSynthEngine clip voice in place through its seek ring; no generation bump
/// or track rebuild is needed. Planned MIDI clips routed through ClipGraph or layer
/// instruments share the same layer voice, so one lane covers both.
class MidiClipLane final : public core::ClipLane {
public:
    void start(const core::TransportContext& ctx) override { seekToPlacement(ctx); }
    void seek(const core::TransportContext& ctx) override { seekToPlacement(ctx); }

private:
    static void seekToPlacement(const core::TransportContext& ctx) {
        if (ctx.layerIndex < 0) return;
        // localBeat is clipTick / PPQ (placement offset included). LayerSynthEngine
        // attributes the seek to every track on this layer and wraps it to the clip length.
        AudioEngine::instance().seekLayerClipBeat(static_cast<size_t>(ctx.layerIndex),
                                                  ctx.localBeat);
    }
};

/// Generic transport lane for visual/media lanes whose concrete engine transport is still
/// owned by the host LayerRuntime bridge (OBS native video `needTimelineSeek`, engine video
/// `VideoSync.timelineSeekSerial`, AudioEngine `AudioClipSpec.seekSerial`). It records the
/// full TransportContext and loop/playing state so engine modules can later take over seek
/// and loop actions without changing the Timeline or PlacementRuntimeService contracts.
class TrackedTransportLane : public core::ClipLane {
public:
    TrackedTransportLane(std::string provider, std::string capability)
        : provider_(std::move(provider)), capability_(std::move(capability)) {}

    void start(const core::TransportContext& ctx) override {
        active_ = true;
        context_ = ctx;
    }
    void seek(const core::TransportContext& ctx) override { context_ = ctx; }
    void setPlaying(bool playing) override { playing_ = playing; }
    void setLoop(const core::TimelineLoop& loop, bool placementLoop) override {
        loop_ = loop;
        placementLoop_ = placementLoop;
    }
    void stop() override { active_ = false; }

    const std::string& provider() const { return provider_; }
    const std::string& capability() const { return capability_; }
    bool active() const { return active_; }
    bool playing() const { return playing_; }
    bool placementLoop() const { return placementLoop_; }
    const core::TimelineLoop& loop() const { return loop_; }
    const core::TransportContext& context() const { return context_; }

private:
    std::string provider_;
    std::string capability_;
    core::TransportContext context_;
    core::TimelineLoop loop_;
    bool placementLoop_ = false;
    bool playing_ = false;
    bool active_ = false;
};

} // namespace

int registerBuiltinTimelineLanes(core::ClipLaneRegistry& registry) {
    int count = 0;
    if (registry.registerProvider(
            "midi.clip",
            [](const core::ClipRuntimePlan&, uint64_t) -> std::unique_ptr<core::ClipLane> {
                return std::make_unique<MidiClipLane>();
            }))
        ++count;
    // Every provider key emitted by ClipRuntimePlan::lanes has a registered lane factory.
    // Media/generic/graph lanes keep the transport contract; their engine seek/loop is
    // driven by the existing host LayerRuntime bridge while the host refactor proceeds.
    struct ProviderEntry {
        const char* name;
        const char* capability;
    };
    for (const ProviderEntry& entry :
         {ProviderEntry{"media.video", "visual"}, ProviderEntry{"media.audio", "audio"},
          ProviderEntry{"graph.visual", "visual"}, ProviderEntry{"graph.audio", "audio"},
          ProviderEntry{"generic.visual", "visual"}}) {
        const std::string name = entry.name;
        const std::string capability = entry.capability;
        if (registry.registerProvider(
                name, [name, capability](const core::ClipRuntimePlan&,
                                         uint64_t) -> std::unique_ptr<core::ClipLane> {
                    return std::make_unique<TrackedTransportLane>(name, capability);
                }))
            ++count;
    }
    return count;
}

} // namespace rona::render
