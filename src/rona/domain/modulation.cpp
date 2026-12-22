#include "rona/domain/modulation.h"

#include "extensions/effect/effect_catalog.h"
#include "rona/domain/model.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <nlohmann/json.hpp>

namespace rona::core {
namespace {

std::atomic<ExternalControlResolver> g_externalResolver{nullptr};

uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

float readBeFloat32(const uint8_t* p) {
    const uint32_t bits = readBe32(p);
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return std::isfinite(out) ? out : 0.0f;
}

size_t oscPad4(size_t pos) {
    return (pos + 3u) & ~static_cast<size_t>(3u);
}

bool readOscString(const uint8_t* data, size_t size, size_t& pos, std::string& out) {
    if (pos >= size) return false;
    size_t nul = pos;
    while (nul < size && data[nul] != 0) ++nul;
    if (nul >= size) return false;
    out.assign(reinterpret_cast<const char*>(data + pos), nul - pos);
    pos = oscPad4(nul + 1);
    return pos <= size;
}

bool parseOscSingle(const uint8_t* data, size_t size,
                    std::vector<std::pair<std::string, float>>& outMessages, int depth) {
    if (!data || size < 4 || depth > 4) return false;
    if (size >= 16 && std::memcmp(data, "#bundle\0", 8) == 0) {
        size_t pos = 16;
        bool any = false;
        while (pos + 4 <= size) {
            const uint32_t elemSize = readBe32(data + pos);
            pos += 4;
            if (elemSize == 0 || pos + elemSize > size) break;
            if (parseOscSingle(data + pos, elemSize, outMessages, depth + 1)) any = true;
            pos += elemSize;
        }
        return any;
    }

    size_t pos = 0;
    std::string address;
    if (!readOscString(data, size, pos, address) || address.empty() || address[0] != '/')
        return false;

    std::string tags;
    if (pos >= size) {
        outMessages.emplace_back(std::move(address), 1.0f);
        return true;
    }
    if (!readOscString(data, size, pos, tags) || tags.empty() || tags[0] != ',')
        return false;

    bool extracted = false;
    for (size_t ti = 1; ti < tags.size(); ++ti) {
        const char t = tags[ti];
        if (t == 'f') {
            if (pos + 4 > size) return false;
            const float v = readBeFloat32(data + pos);
            pos += 4;
            if (!extracted) {
                outMessages.emplace_back(address, v);
                extracted = true;
            }
        } else if (t == 'i') {
            if (pos + 4 > size) return false;
            const int32_t iv = static_cast<int32_t>(readBe32(data + pos));
            pos += 4;
            if (!extracted) {
                const float fv = (iv > 1 && iv <= 127) ? (static_cast<float>(iv) / 127.0f)
                                                       : static_cast<float>(iv);
                outMessages.emplace_back(address, fv);
                extracted = true;
            }
        } else if (t == 'd') {
            if (pos + 8 > size) return false;
            const uint64_t hi = readBe32(data + pos);
            const uint64_t lo = readBe32(data + pos + 4);
            const uint64_t bits = (hi << 32) | lo;
            double dv = 0.0;
            std::memcpy(&dv, &bits, sizeof(dv));
            pos += 8;
            if (!extracted) {
                outMessages.emplace_back(address, std::isfinite(dv) ? static_cast<float>(dv) : 0.0f);
                extracted = true;
            }
        } else if (t == 'T') {
            if (!extracted) {
                outMessages.emplace_back(address, 1.0f);
                extracted = true;
            }
        } else if (t == 'F' || t == 'N') {
            if (!extracted) {
                outMessages.emplace_back(address, 0.0f);
                extracted = true;
            }
        } else if (t == 's') {
            std::string dummy;
            if (!readOscString(data, size, pos, dummy)) return false;
        } else if (t == 'b') {
            if (pos + 4 > size) return false;
            const uint32_t bLen = readBe32(data + pos);
            pos = oscPad4(pos + 4 + static_cast<size_t>(bLen));
            if (pos > size) return false;
        }
    }
    return extracted;
}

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

void normalizeModConfigRange(ModConfig& config, float minimum, float maximum) {
    if (minimum > maximum) std::swap(minimum, maximum);
    const bool unitRange = (minimum == 0.0f && maximum == 1.0f);
    const bool defaultBounds =
        (config.min == config.max) ||
        (config.min == 0.0f && config.max == 1.0f && !unitRange);
    if (defaultBounds) {
        const bool defaultHandles =
            (config.modMin == config.modMax) ||
            (config.modMin == 0.0f && config.modMax == 1.0f);
        config.min = minimum;
        config.max = maximum;
        if (defaultHandles) {
            config.modMin = minimum;
            config.modMax = maximum;
        }
    } else {
        if (config.min > config.max) std::swap(config.min, config.max);
        if (config.modMin == config.modMax ||
            (config.modMin == 0.0f && config.modMax == 1.0f && !unitRange &&
             (config.min != 0.0f || config.max != 1.0f))) {
            config.modMin = config.min;
            config.modMax = config.max;
        }
    }
    if (config.modMin > config.modMax) std::swap(config.modMin, config.modMax);
    config.modMin = clampRange(config.modMin, config.min, config.max);
    config.modMax = clampRange(config.modMax, config.min, config.max);
}

float evaluateModulation(const ModConfig& config, const ModContext& context) {
    if (config.mode == ModMode::Basic) return clampRange(config.base, config.min, config.max);

    float signal = 0.0f; // 0..1, converted by polarity below
    switch (config.mode) {
    case ModMode::Basic:
        break;
    case ModMode::Timeline: {
        // Timeline is the composition clock: it cycles over the slider's own window
        // (`timelineSeconds`) from global time, so the slider moves even when the clip is
        // only selected/previewed or has no media playhead. Clip-synced progress lives in
        // ClipPosition below.
        const double window =
            config.timelineSeconds > 0.05f ? static_cast<double>(config.timelineSeconds) : 4.0;
        double phase = context.time / window;
        phase -= std::floor(phase);
        float low = config.start;
        float high = config.end;
        if (low > high) std::swap(low, high);
        const float span = std::max(0.0001f, high - low);
        float progress = (static_cast<float>(phase) - low) / span;
        progress = std::clamp(progress, 0.0f, 1.0f);
        if (config.pingPong) progress = 1.0f - std::fabs(2.0f * progress - 1.0f);
        signal = progress;
        break;
    }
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
    case ModMode::ExternalControl: {
        ExternalControlResolver fn = g_externalResolver.load(std::memory_order_relaxed);
        const float raw = fn ? fn(config) : context.externalControl;
        signal = std::clamp(raw, 0.0f, 1.0f);
        break;
    }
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

    if (config.mode == ModMode::Timeline || config.mode == ModMode::BpmSync ||
        config.mode == ModMode::ExternalFft || config.mode == ModMode::CompositionFft ||
        config.mode == ModMode::ClipFft) {
        // Timeline, BPM Sync and the 0..1 FFT sources sweep the modulation range itself
        // (handles modMin..modMax), independent of the base handle, so they visibly move
        // across the slider even when the base sits at the top or bottom. Bipolar centres
        // the sweep around the midpoint.
        const float low = std::min(config.modMin, config.modMax);
        const float high = std::max(config.modMin, config.modMax);
        const float span = high - low;
        const float depth = std::clamp(config.depth, -1.0f, 1.0f);
        float mapped = 0.0f;
        if (config.polarity == ModPolarity::Bipolar) {
            const float signedSignal = signal * 2.0f - 1.0f;
            mapped = low + span * (0.5f + 0.5f * depth * signedSignal);
        } else if (depth < 0.0f) {
            mapped = high + span * signal * depth;
        } else {
            mapped = low + span * signal * depth;
        }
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

float evaluateModulationInRange(const ModConfig& config, float minimum, float maximum,
                                const ModContext& context) {
    ModConfig normalized = config;
    normalizeModConfigRange(normalized, minimum, maximum);
    return evaluateModulation(normalized, context);
}

void setExternalControlResolver(ExternalControlResolver resolver) {
    g_externalResolver.store(resolver, std::memory_order_relaxed);
}

bool parseOscPacket(const uint8_t* data, size_t size,
                    std::vector<std::pair<std::string, float>>& outMessages) {
    return parseOscSingle(data, size, outMessages, 0);
}

bool parseArtNetDmxPacket(const uint8_t* data, size_t size, uint16_t& outUniverse,
                          const uint8_t*& outChannels, size_t& outChannelCount) {
    // Art-Net header: "Art-Net\0" (8 bytes), OpCode LE 0x5000 (2 bytes), ProtVer BE >= 14 (2 bytes),
    // Sequence (1), Physical (1), SubUni/Net LE (2 bytes), Length BE (2 bytes) = 18-byte header
    if (!data || size < 18) return false;
    if (std::memcmp(data, "Art-Net\0", 8) != 0) return false;
    const uint16_t opCode =
        static_cast<uint16_t>(data[8]) | (static_cast<uint16_t>(data[9]) << 8);
    if (opCode != 0x5000u) return false; // OpDmx
    const uint16_t protVer =
        (static_cast<uint16_t>(data[10]) << 8) | static_cast<uint16_t>(data[11]);
    if (protVer < 14u) return false;
    outUniverse = static_cast<uint16_t>(data[14]) | (static_cast<uint16_t>(data[15] & 0x7Fu) << 8);
    const uint16_t dmxLen =
        (static_cast<uint16_t>(data[16]) << 8) | static_cast<uint16_t>(data[17]);
    const size_t avail = size - 18;
    outChannelCount = std::min<size_t>({static_cast<size_t>(dmxLen), avail, 512u});
    if (outChannelCount == 0) return false;
    outChannels = data + 18;
    return true;
}

float evaluateParam(const Param& param, float minimum, float maximum,
                    const ModContext& context) {
    if (param.mod_config.mode == ModMode::Basic)
        return clampRange(param.value, minimum, maximum);
    ModConfig cfg = param.mod_config;
    cfg.base = param.value;
    normalizeModConfigRange(cfg, minimum, maximum);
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
