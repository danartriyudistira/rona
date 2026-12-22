#pragma once

#include <functional>
#include <string>
#include <vector>

#include "nodes/core/node_graph.h"
#include "nodes/runtime/audio_runtime.h"

namespace rona::nodes {

/// Configures the audio utility operators that live in the Utility category:
/// `lfo`, `envelope`, `audio_analyze`, `audio_output`. Returns false for other node types.
bool prepareAudioUtilityOp(const std::string& type, const core::json& params,
                           const std::function<int(const char*)>& resolveInput,
                           render::AudioNodeState& state, render::PreparedAudioOp& op);

float renderLfoSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                      double invSampleRate);
float renderEnvelopeSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                           float dt, float beat);
float renderAudioAnalyzeSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                               const std::vector<float>& values,
                               const std::vector<float>& valuesRight, float sampleRate);
void renderAudioOutputSample(const render::PreparedAudioOp& op,
                             const std::vector<float>& values,
                             const std::vector<float>& valuesRight, float& mixLeft,
                             float& mixRight, float& outLeft, float& outRight);

} // namespace rona::nodes
