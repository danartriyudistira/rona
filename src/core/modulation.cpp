#include "core/modulation.h"

#include "core/effect_catalog.h"
#include "core/model.h"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace rona::core {
namespace {

float clampRange(float value, float low, float high) {
    if (high < low) std::swap(low, high);
    return std::clamp(value, low, high);
}

float fraction(float value) {
    if (!std::isfinite(value)) return 0.0f;
    return value - std::floor(value);
}

float wave01(ModShape shape, float phase) {
    const float f = fraction(phase);
    switch (shape) {
    case ModShape::Sine:
        return 0.5f + 0.5f * std::sin(f * 6.28318530718f);
    case ModShape::Saw:
        return f;
    case ModShape::Triangle:
        return 1.0f - std::fabs(2.0f * f - 1.0f);
    case ModShape::Square:
        return f < 0.5f ? 1.0f : 0.0f;
    case ModShape::Random: {
        uint32_t x = static_cast<uint32_t>(std::floor(phase)) * 747796405u + 2891336453u;
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        return static_cast<float>(x & 0xFFFFu) / 65535.0f;
    }
    }
    return 0.0f;
}

constexpr std::pair<const char*, ModMode> kModes[] = {
    {"basic", ModMode::Basic},
    {"timeline", ModMode::Timeline},
    {"bpm_sync", ModMode::BpmSync},
    {"envelope", ModMode::Envelope},
    {"external_fft", ModMode::ExternalFft},
    {"composition_fft", ModMode::CompositionFft},
    {"clip_fft", ModMode::ClipFft},
    {"dashboard", ModMode::Dashboard},
    {"external_control", ModMode::ExternalControl},
    {"clip_position", ModMode::ClipPosition},
    {"crossfader_phase", ModMode::CrossfaderPhase},
};
constexpr std::pair<const char*, ModShape> kShapes[] = {
    {"sine", ModShape::Sine},
    {"saw", ModShape::Saw},
    {"triangle", ModShape::Triangle},
    {"square", ModShape::Square},
    {"random", ModShape::Random},
};
constexpr std::pair<const char*, EnvelopeShape> kEnvelopes[] = {
    {"ar", EnvelopeShape::Ar},
    {"adsr", EnvelopeShape::Adsr},
};
constexpr std::pair<const char*, ModPolarity> kPolarities[] = {
    {"bipolar", ModPolarity::Bipolar},
    {"unipolar", ModPolarity::Unipolar},
};
constexpr std::pair<const char*, ExternalKind> kExternals[] = {
    {"midi", ExternalKind::Midi},
    {"osc", ExternalKind::Osc},
    {"dmx", ExternalKind::Dmx},
};

template <typename Table, typename Value>
const char* nameOf(const Table& table, Value value) {
    for (const auto& entry : table)
        if (entry.second == value) return entry.first;
    return table[0].first;
}

template <typename Table, typename Value>
Value valueOf(const Table& table, const std::string& name, Value fallback) {
    for (const auto& entry : table)
        if (name == entry.first) return entry.second;
    return fallback;
}

template <typename T>
T getOr(const json& j, const char* key, T fallback) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    return it->get<T>();
}

} // namespace

const char* toString(ModMode mode) { return nameOf(kModes, mode); }
const char* toString(ModShape shape) { return nameOf(kShapes, shape); }
const char* toString(EnvelopeShape shape) { return nameOf(kEnvelopes, shape); }
const char* toString(ModPolarity polarity) { return nameOf(kPolarities, polarity); }
const char* toString(ExternalKind kind) { return nameOf(kExternals, kind); }

ModMode modModeFrom(const std::string& value) { return valueOf(kModes, value, ModMode::Basic); }
ModShape modShapeFrom(const std::string& value) {
    return valueOf(kShapes, value, ModShape::Sine);
}
EnvelopeShape envelopeShapeFrom(const std::string& value) {
    return valueOf(kEnvelopes, value, EnvelopeShape::Ar);
}
ModPolarity modPolarityFrom(const std::string& value) {
    return valueOf(kPolarities, value, ModPolarity::Bipolar);
}
ExternalKind externalKindFrom(const std::string& value) {
    return valueOf(kExternals, value, ExternalKind::Midi);
}

float envelopeValue(const ModConfig& config, double elapsed) {
    if (elapsed < 0.0) return 0.0f;

    const double attack = std::max(0.001, static_cast<double>(config.attack));
    const double decay = std::max(0.001, static_cast<double>(config.decay));
    const double release = std::max(0.001, static_cast<double>(config.release));
    const double sustain = std::clamp(static_cast<double>(config.sustain), 0.0, 1.0);

    double t = elapsed;
    if (t < attack) return static_cast<float>(t / attack);

    if (config.envelope == EnvelopeShape::Ar) {
        t -= attack;
        if (t < release) return static_cast<float>(1.0 - t / release);
        return 0.0f;
    }

    t -= attack;
    if (t < decay) return static_cast<float>(1.0 - (1.0 - sustain) * (t / decay));
    t -= decay;
    if (t < release) return static_cast<float>(sustain * (1.0 - t / release));
    return 0.0f;
}

float evaluateModulation(const ModConfig& config, const ModContext& context) {
    if (config.mode == ModMode::Basic) return clampRange(config.base, config.min, config.max);

    float signal = 0.0f; // 0..1, converted by polarity below
    switch (config.mode) {
    case ModMode::Basic:
        break;
    case ModMode::Timeline:
    case ModMode::ClipPosition: {
        float low = config.start;
        float high = config.end;
        if (low > high) std::swap(low, high);
        const float span = std::max(0.0001f, high - low);
        float progress = (context.clipProgress - low) / span;
        progress = std::clamp(progress, 0.0f, 1.0f);
        if (config.pingPong) progress = 1.0f - std::fabs(2.0f * progress - 1.0f);
        signal = progress;
        break;
    }
    case ModMode::CrossfaderPhase: {
        float low = config.start;
        float high = config.end;
        if (low > high) std::swap(low, high);
        const float span = std::max(0.0001f, high - low);
        float progress = (context.crossfaderPhase - low) / span;
        progress = std::clamp(progress, 0.0f, 1.0f);
        if (config.pingPong) progress = 1.0f - std::fabs(2.0f * progress - 1.0f);
        signal = progress;
        break;
    }
    case ModMode::BpmSync: {
        const float beats = std::max(0.0001f, config.beats);
        const float phase = static_cast<float>(context.beat / beats) + config.phase;
        signal = wave01(config.shape, phase);
        break;
    }
    case ModMode::Envelope:
        signal = envelopeValue(config, context.envelopeElapsed);
        break;
    case ModMode::ExternalFft:
    case ModMode::CompositionFft:
    case ModMode::ClipFft: {
        const int band = std::clamp(config.band, 0, 2);
        const auto& bands = config.mode == ModMode::ExternalFft
                                ? context.externalFft
                                : (config.mode == ModMode::CompositionFft
                                       ? context.compositionFft
                                       : context.clipFft);
        signal = std::clamp(bands[band] * config.gain, 0.0f, 1.0f);
        break;
    }
    case ModMode::Dashboard: {
        const int index = std::clamp(config.dashboard, 0, 7);
        signal = std::clamp(context.dashboard[index], 0.0f, 1.0f);
        break;
    }
    case ModMode::ExternalControl:
        signal = std::clamp(context.externalControl, 0.0f, 1.0f);
        break;
    }

    if (config.mode == ModMode::Dashboard || config.mode == ModMode::ExternalControl) {
        // Direct 0..1 control sources map linearly across [modMin, modMax] so a dashboard
        // dial or MIDI CC at 0..1 sweeps the full range regardless of where base was left.
        const float low = std::min(config.modMin, config.modMax);
        const float high = std::max(config.modMin, config.modMax);
        const float span = high - low;
        float mapped = low + span * signal * std::clamp(config.depth, -1.0f, 1.0f);
        if (config.depth < 0.0f)
            mapped = high + span * signal * std::clamp(config.depth, -1.0f, 0.0f);
        return clampRange(mapped, config.min, config.max);
    }

    float value = config.base;
    if (config.polarity == ModPolarity::Bipolar) {
        const float signedSignal = signal * 2.0f - 1.0f;
        value += config.depth * (config.max - config.min) * 0.5f * signedSignal;
    } else {
        value += config.depth * (config.max - config.min) * signal;
    }
    value = clampRange(value, config.min, config.max);
    return clampRange(value, config.modMin, config.modMax);
}

float evaluateParam(const Param& param, float minimum, float maximum,
                    const ModContext& context) {
    if (param.mod_config.mode == ModMode::Basic)
        return clampRange(param.value, minimum, maximum);
    ModConfig cfg = param.mod_config;
    cfg.base = param.value;
    const bool hadDefaultBounds =
        (cfg.min == cfg.max) ||
        (cfg.min == 0.0f && cfg.max == 1.0f && (minimum != 0.0f || maximum != 1.0f));
    if (hadDefaultBounds) {
        const bool modWasDefault = (cfg.modMin == 0.0f && cfg.modMax == 1.0f);
        cfg.min = minimum;
        cfg.max = maximum;
        if (modWasDefault) {
            cfg.modMin = minimum;
            cfg.modMax = maximum;
        }
    }
    if (cfg.modMin == cfg.modMax) {
        cfg.modMin = cfg.min;
        cfg.modMax = cfg.max;
    }
    return evaluateModulation(cfg, context);
}

std::vector<Effect> evaluateEffectChain(const std::vector<Effect>& effects,
                                        const ModContext& context) {
    std::vector<Effect> out = effects;
    for (Effect& effect : out) {
        if (!effect.enabled) continue;
        effect.mix.value = evaluateParam(effect.mix, 0.0f, 1.0f, context);
        const EffectSpec* spec = findEffectSpec(effect.kind);
        if (!spec) continue;
        for (const EffectParamSpec& pSpec : spec->params) {
            auto it = effect.params.find(pSpec.key);
            if (it == effect.params.end()) continue;
            it->second.value =
                evaluateParam(it->second, pSpec.minimum, pSpec.maximum, context);
        }
    }
    return out;
}

void to_json(json& j, const ModConfig& config) {
    j = json{{"mode", toString(config.mode)},
             {"base", config.base},
             {"min", config.min},
             {"max", config.max},
             {"mod_min", config.modMin},
             {"mod_max", config.modMax},
             {"depth", config.depth},
             {"polarity", toString(config.polarity)},
             {"timeline_start", config.start},
             {"timeline_end", config.end},
             {"timeline_ping_pong", config.pingPong},
             {"timeline_seconds", config.timelineSeconds},
             {"bpm_beats", config.beats},
             {"bpm_shape", toString(config.shape)},
             {"bpm_phase", config.phase},
             {"envelope_shape", toString(config.envelope)},
             {"envelope_attack", config.attack},
             {"envelope_decay", config.decay},
             {"envelope_sustain", config.sustain},
             {"envelope_release", config.release},
             {"envelope_retrigger", config.retrigger},
             {"fft_band", config.band},
             {"fft_gain", config.gain},
             {"fft_smoothing", config.smoothing},
             {"dashboard", config.dashboard},
             {"external_kind", toString(config.external)},
             {"midi_channel", config.midiChannel},
             {"midi_cc", config.midiCc},
             {"osc_address", config.oscAddress},
             {"dmx_channel", config.dmxChannel},
             {"drawer_open", config.drawer_open}};
}

void from_json(const json& j, ModConfig& config) {
    config = ModConfig{};
    if (!j.is_object()) return;
    config.mode = modModeFrom(getOr<std::string>(j, "mode", "basic"));
    config.base = getOr<float>(j, "base", 0.0f);
    config.min = getOr<float>(j, "min", 0.0f);
    config.max = getOr<float>(j, "max", 1.0f);
    config.modMin = getOr<float>(j, "mod_min", config.min);
    config.modMax = getOr<float>(j, "mod_max", config.max);
    config.depth = getOr<float>(j, "depth", 1.0f);
    config.polarity = modPolarityFrom(getOr<std::string>(j, "polarity", "unipolar"));
    config.start = getOr<float>(j, "timeline_start", 0.0f);
    config.end = getOr<float>(j, "timeline_end", 1.0f);
    config.pingPong = getOr<bool>(j, "timeline_ping_pong", false);
    config.timelineSeconds = std::max(0.1f, getOr<float>(j, "timeline_seconds", 4.0f));
    config.beats = getOr<float>(j, "bpm_beats", 1.0f);
    config.shape = modShapeFrom(getOr<std::string>(j, "bpm_shape", "sine"));
    config.phase = getOr<float>(j, "bpm_phase", 0.0f);
    config.envelope = envelopeShapeFrom(getOr<std::string>(j, "envelope_shape", "ar"));
    config.attack = getOr<float>(j, "envelope_attack", 0.05f);
    config.decay = getOr<float>(j, "envelope_decay", 0.15f);
    config.sustain = getOr<float>(j, "envelope_sustain", 0.7f);
    config.release = getOr<float>(j, "envelope_release", 0.25f);
    config.retrigger = getOr<bool>(j, "envelope_retrigger", true);
    config.band = getOr<int>(j, "fft_band", 1);
    config.gain = getOr<float>(j, "fft_gain", 1.0f);
    config.smoothing = getOr<float>(j, "fft_smoothing", 0.8f);
    config.dashboard = getOr<int>(j, "dashboard", 0);
    config.external = externalKindFrom(getOr<std::string>(j, "external_kind", "midi"));
    config.midiChannel = getOr<int>(j, "midi_channel", 0);
    config.midiCc = getOr<int>(j, "midi_cc", 0);
    config.oscAddress = getOr<std::string>(j, "osc_address", "/rona/slider");
    config.dmxChannel = getOr<int>(j, "dmx_channel", 1);
    config.drawer_open = getOr<bool>(j, "drawer_open", false);
}

} // namespace rona::core
