#include "nodes/modules/audio/instrument/bassline_generator/bassline_runtime.h"

#include "nodes/modules/audio/instrument/bassline_generator/bassline_generator.h"

namespace rona::nodes {

void configureBasslineRuntime(const core::json& params, size_t index,
                              render::AudioNodeState& state, render::PreparedAudioPlan& plan) {
    render::AudioNodeState::ensure(state.bassline).configure(core::basslineConfigFromJson(params));
    render::PreparedMidiStage stage;
    stage.index = index;
    stage.kind = render::MidiStageKind::Bassline;
    stage.inPort = -1;
    stage.swing = 0.0f;
    plan.midiStages.push_back(stage);
}

void prepareBasslineAudioOp(size_t index, int tonePort, int resoPort, int drivePort,
                            render::PreparedAudioOp& op) {
    op.index = index;
    op.kind = render::AudioOpKind::Bassline;
    op.modPortA = tonePort;
    op.modPortB = resoPort;
    op.modPortC = drivePort;
}

float evaluateBasslineMidiStage(render::AudioNodeState& state,
                                std::vector<core::ScheduledMidiEvent>& out, uint64_t startTick,
                                uint64_t endTick, uint32_t ppq) {
    float modOut = state.seqModOut;
    if (state.bassline) state.bassline->evaluateTickRange(startTick, endTick, ppq, out, modOut);
    state.seqModOut = modOut;
    return modOut;
}

float renderBasslineSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                           const std::vector<float>& values, float sampleRate, float beat,
                           size_t sampleIndex) {
    if (!state.bassline) return 0.0f;
    while (state.midiEventCursor < state.midiBlockEventCount &&
           state.midiBlockEvents[state.midiEventCursor].sample_offset <= sampleIndex) {
        state.bassline->triggerEvent(state.midiBlockEvents[state.midiEventCursor].event);
        ++state.midiEventCursor;
    }
    const float toneMod =
        op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 0.0f;
    const float resoMod =
        op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
    const float driveMod =
        op.modPortC >= 0 ? values[static_cast<size_t>(op.modPortC)] : 0.0f;
    const float sample =
        state.bassline->renderSample(sampleRate, beat, toneMod, resoMod, driveMod);
    state.seqModOut = state.bassline->lastEnvelope();
    return sample;
}

float basslineTelemetry(const render::AudioNodeState& state, float fallback) {
    return state.bassline ? state.bassline->lastEnvelope() : fallback;
}

} // namespace rona::nodes
