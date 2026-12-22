#include "nodes/modules/utility/audio_utility_runtime.h"

#include <algorithm>
#include <cmath>

#include "nodes/modules/utility/utility_control.h"

namespace rona::nodes {
namespace {

float jsonNumber(const core::json& params, const char* key, float fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    return it != params.end() && it->is_number() ? it->get<float>() : fallback;
}

std::string jsonText(const core::json& params, const char* key, const char* fallback) {
    if (!params.is_object()) return fallback;
    const auto it = params.find(key);
    return it != params.end() && it->is_string() ? it->get<std::string>()
                                                 : std::string(fallback);
}

render::WaveKind parseWave(const core::json& params, const char* key) {
    const std::string wave = jsonText(params, key, "sine");
    if (wave == "square") return render::WaveKind::Square;
    if (wave == "saw") return render::WaveKind::Saw;
    return render::WaveKind::Sine;
}

float waveform(render::WaveKind kind, double phase) {
    const double wrapped = phase - std::floor(phase);
    if (kind == render::WaveKind::Square) return wrapped < 0.5 ? 1.0f : -1.0f;
    if (kind == render::WaveKind::Saw) return static_cast<float>(wrapped * 2.0 - 1.0);
    return static_cast<float>(std::sin(wrapped * 2.0 * 3.14159265358979));
}

} // namespace

bool prepareAudioUtilityOp(const std::string& type, const core::json& params,
                           const std::function<int(const char*)>& resolveInput,
                           render::AudioNodeState& state, render::PreparedAudioOp& op) {
    if (type == "lfo") {
        op.kind = render::AudioOpKind::Lfo;
        op.wave = parseWave(params, "wave");
        op.p0 = jsonNumber(params, "rate", 0.5f);
        op.p1 = jsonNumber(params, "depth", 1.0f);
        return true;
    }
    if (type == "envelope") {
        op.kind = render::AudioOpKind::Envelope;
        op.p0 = std::max(0.125f, jsonNumber(params, "beats", 1.0f));
        op.p1 = std::max(0.001f, jsonNumber(params, "attack", 0.01f));
        op.p2 = std::max(0.001f, jsonNumber(params, "decay", 0.18f));
        op.p3 = std::clamp(jsonNumber(params, "sustain", 0.65f), 0.0f, 1.0f);
        return true;
    }
    if (type == "audio_analyze") {
        op.kind = render::AudioOpKind::AudioAnalyze;
        render::AudioNodeState::ensure(state.audioAnalyze)
            .configure(core::audioAnalyzeConfigFromJson(params));
        op.inPort = resolveInput("in");
        return true;
    }
    if (type == "audio_output") {
        op.kind = render::AudioOpKind::AudioOutput;
        op.p0 = jsonNumber(params, "gain", 1.0f);
        op.p1 = jsonNumber(params, "pan", 0.0f);
        op.inPort = resolveInput("in");
        op.modPortA = resolveInput("gain");
        op.modPortB = resolveInput("pan");
        return true;
    }
    return false;
}

float renderLfoSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                      double invSampleRate) {
    state.phase += static_cast<double>(op.p0) * invSampleRate;
    state.phase -= std::floor(state.phase);
    return waveform(op.wave, state.phase) * op.p1;
}

float renderEnvelopeSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                           float dt, float beat) {
    const double interval = static_cast<double>(op.p0);
    const int trigger = static_cast<int>(std::floor(beat / interval));
    if (trigger != state.lastTrigger) {
        state.lastTrigger = trigger;
        state.envelopeTime = 0.0;
    }
    state.envelopeTime += dt;
    const float attack = op.p1;
    const float decay = op.p2;
    const float sustain = op.p3;
    const double t = state.envelopeTime;
    if (t < attack)
        state.envelope = static_cast<float>(t / attack);
    else if (t < attack + decay) {
        const float u = static_cast<float>((t - attack) / decay);
        state.envelope = 1.0f + (sustain - 1.0f) * u;
    } else {
        state.envelope = sustain;
    }
    return state.envelope;
}

float renderAudioAnalyzeSample(render::AudioNodeState& state, const render::PreparedAudioOp& op,
                               const std::vector<float>& values,
                               const std::vector<float>& valuesRight, float sampleRate) {
    const float inL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
    const float inR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inL;
    if (!state.audioAnalyze) return 0.0f;
    return state.audioAnalyze->processSample(sampleRate, inL, inR);
}

void renderAudioOutputSample(const render::PreparedAudioOp& op,
                             const std::vector<float>& values,
                             const std::vector<float>& valuesRight, float& mixLeft,
                             float& mixRight, float& outLeft, float& outRight) {
    const float inputL = op.inPort >= 0 ? values[static_cast<size_t>(op.inPort)] : 0.0f;
    const float inputR = op.inPort >= 0 ? valuesRight[static_cast<size_t>(op.inPort)] : inputL;
    const float gainMod = op.modPortA >= 0 ? values[static_cast<size_t>(op.modPortA)] : 1.0f;
    const float panMod = op.modPortB >= 0 ? values[static_cast<size_t>(op.modPortB)] : 0.0f;
    const float gain = op.p0 * std::clamp(gainMod, 0.0f, 1.0f);
    const float pan = std::clamp(op.p1 + panMod, -1.0f, 1.0f);
    outLeft = inputL * gain;
    outRight = inputR * gain;
    mixLeft += outLeft * (pan > 0.0f ? 1.0f - pan : 1.0f);
    mixRight += outRight * (pan < 0.0f ? 1.0f + pan : 1.0f);
}

} // namespace rona::nodes
