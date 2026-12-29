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

} // namespace

int registerBuiltinTimelineLanes(core::ClipLaneRegistry& registry) {
    int count = 0;
    if (registry.registerProvider(
            "midi.clip",
            [](const core::ClipRuntimePlan&, uint64_t) -> std::unique_ptr<core::ClipLane> {
                return std::make_unique<MidiClipLane>();
            }))
        ++count;
    return count;
}

} // namespace rona::render
