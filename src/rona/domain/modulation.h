#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace rona::core {

using json = nlohmann::json;

/// Modulation mode exposed on every parameter slider (Resolume-style dropdown, with an
/// Envelope engine replacing the LFO).
enum class ModMode {
    Basic,
    Timeline,
    BpmSync,
    Envelope,
    ExternalFft,
    CompositionFft,
    ClipFft,
    Dashboard,
    ExternalControl,
    ClipPosition,
    CrossfaderPhase,
};

enum class ModShape { Sine, Saw, Triangle, Square, Random };
enum class EnvelopeShape { Ar, Adsr };
enum class ModPolarity { Bipolar, Unipolar };
enum class ExternalKind { Midi, Osc, Dmx };

/// Everything needed to reproduce a slider: range, base value and the active modulation.
struct ModConfig {
    ModMode mode = ModMode::Basic;

    float base = 0.0f;
    float min = 0.0f;
    float max = 1.0f;
    /// Modulation destination range (the draggable handles); defaults to [min, max].
    float modMin = 0.0f;
    float modMax = 1.0f;
    float depth = 1.0f;
    ModPolarity polarity = ModPolarity::Unipolar;

    // Timeline
    float start = 0.0f; ///< 0..1, progress window start
    float end = 1.0f;   ///< 0..1, progress window end
    bool pingPong = false;
    /// Window length for Timeline mode on clips without a media duration (seconds).
    float timelineSeconds = 4.0f;

    // BPM sync
    float beats = 1.0f; ///< cycle length in beats
    ModShape shape = ModShape::Sine;
    float phase = 0.0f; ///< 0..1 offset

    // Envelope
    EnvelopeShape envelope = EnvelopeShape::Ar;
    float attack = 0.05f;
    float decay = 0.15f;
    float sustain = 0.7f;
    float release = 0.25f;
    bool retrigger = true;

    // FFT
    int band = 1; ///< 0 low, 1 mid, 2 high
    float gain = 1.0f;
    /// Legacy FFT smoothing value kept for project round-trip compatibility. The analyzer
    /// applies a fixed musical attack/release envelope; the old per-slider Smoothing control
    /// was removed because it was never consumed by evaluateModulation().
    float smoothing = 0.8f;

    // Dashboard
    int dashboard = 0; ///< 0..7

    // External control
    ExternalKind external = ExternalKind::Midi;
    int midiChannel = 0;
    int midiCc = 0;
    std::string oscAddress = "/rona/slider";
    int dmxChannel = 1;

    /// UI state: modulation drawer expanded.
    bool drawer_open = false;

    bool operator==(const ModConfig&) const = default;
};

/// Runtime inputs for the modulation engine. This is the adapter boundary: sources that
/// are not wired yet simply stay at their defaults (0), so evaluation stays deterministic.
struct ModContext {
    double time = 0.0;
    double beat = 0.0;
    float clipProgress = 0.0f;    ///< 0..1 for the clip that owns the slider
    float crossfaderPhase = 0.5f; ///< 0..1 from the global A/B crossfader
    double envelopeElapsed = -1.0; ///< seconds since trigger, < 0 when not running
    std::array<float, 3> externalFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> compositionFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> clipFft{0.0f, 0.0f, 0.0f};
    std::array<float, 8> dashboard{};
    float externalControl = 0.0f; ///< 0..1 from MIDI/OSC/DMX
};

/// Global lock-free resolver registered by the platform runtime (`ExternalControlHub`) so every
/// `ModContext` on both the UI thread and 60 fps D3D11 render thread resolves per-slider
/// MIDI CC, UDP OSC, and Art-Net DMX512 values automatically.
using ExternalControlResolver = float (*)(const ModConfig& config);
void setExternalControlResolver(ExternalControlResolver resolver);

/// Parses a binary Open Sound Control (OSC 1.0) message or `#bundle` packet into `(address, floatValue)` pairs.
bool parseOscPacket(const uint8_t* data, size_t size,
                    std::vector<std::pair<std::string, float>>& outMessages);

/// Parses a binary Art-Net `OpDmx` (`0x5000`) UDP packet and points `outChannels` at its DMX512 payload (`1..512` bytes).
bool parseArtNetDmxPacket(const uint8_t* data, size_t size, uint16_t& outUniverse,
                          const uint8_t*& outChannels, size_t& outChannelCount);

/// Deterministic effective value, clamped to [min, max].
float evaluateModulation(const ModConfig& config, const ModContext& context);

/// Migrates legacy/default modulation ranges (saved as 0..1 because the parameter range was
/// not persisted yet) to the parameter's real `[minimum, maximum]`, and clamps the
/// modulation handles inside that range.
void normalizeModConfigRange(ModConfig& config, float minimum, float maximum);

/// `evaluateModulation` after `normalizeModConfigRange`; for call sites that know the
/// parameter's real range and may receive older projects with default 0..1 bounds.
float evaluateModulationInRange(const ModConfig& config, float minimum, float maximum,
                                const ModContext& context);

/// Evaluates an effect parameter (`Param`), applying its `mod_config` over `[min, max]`
/// when modulated, or returning `param.value` in Basic mode.
struct Param;
struct Effect;
float evaluateParam(const Param& param, float minimum, float maximum,
                    const ModContext& context);
std::vector<Effect> evaluateEffectChain(const std::vector<Effect>& effects,
                                        const ModContext& context);

/// Envelope value 0..1 for `elapsed` seconds since trigger.
float envelopeValue(const ModConfig& config, double elapsed);

const char* toString(ModMode mode);
const char* toString(ModShape shape);
const char* toString(EnvelopeShape shape);
const char* toString(ModPolarity polarity);
const char* toString(ExternalKind kind);

ModMode modModeFrom(const std::string& value);
ModShape modShapeFrom(const std::string& value);
EnvelopeShape envelopeShapeFrom(const std::string& value);
ModPolarity modPolarityFrom(const std::string& value);
ExternalKind externalKindFrom(const std::string& value);

void to_json(json& j, const ModConfig& config);
void from_json(const json& j, ModConfig& config);

} // namespace rona::core
