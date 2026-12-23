#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "nodes/core/node_graph.h"
#include "nodes/runtime/audio_runtime.h"

namespace rona::nodes {

/// Registers the bassline generator's MIDI stage and configures its built-in voice. Called
/// once per graph version from the audio runtime plan builder.
void configureBasslineRuntime(const core::json& params, size_t index,
                              render::AudioNodeState& state, render::PreparedAudioPlan& plan);

/// Fills the PreparedAudioOp descriptor for a bassline generator node.
void prepareBasslineAudioOp(size_t index, int tonePort, int resoPort, int drivePort,
                            render::PreparedAudioOp& op);

/// Evaluates the bassline pattern for [startTick, endTick), appending MIDI events.
float evaluateBasslineMidiStage(render::AudioNodeState& state,
                                std::vector<core::ScheduledMidiEvent>& out, uint64_t startTick,
                                uint64_t endTick, uint32_t ppq);

/// Renders one sample of the built-in bassline voice, triggering scheduled events at
/// `sampleIndex` and reading optional tone/reso/drive modulation from `values`.
float renderBasslineSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                           const std::vector<float>& values, float sampleRate, float beat,
                           size_t sampleIndex);

/// Telemetry modulation value for visual reactivity.
float basslineTelemetry(const render::AudioNodeState& state, float fallback);

} // namespace rona::nodes
