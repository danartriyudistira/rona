#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "nodes/modules/midi/midi_sequencer.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

// ============================================================================
// 1. Metallic Resonator (ported from Infinite/src/audio/dsp/MetallicResonator.h)
// ============================================================================

enum class MetallicMaterial : uint8_t {
    GamelanBronze = 0,
    TibetanBowl = 1,
    TubularBell = 2,
    KalimbaTine = 3,
    SteelPlate = 4,
};

struct MetallicResonatorConfig {
    MetallicMaterial material = MetallicMaterial::GamelanBronze;
    float inharmonicity = 0.45f;   // 0.0 .. 1.0
    float strike_hardness = 0.65f; // 0.0 .. 1.0
    float decay = 1.6f;            // 0.1 .. 6.0 s
    float damping = 0.35f;         // 0.0 .. 1.0 high-partial damping
    float detune = 0.18f;          // 0.0 .. 1.0 beating shimmer
    float gain = 0.75f;            // 0.0 .. 1.5
};

class MetallicResonatorEngine {
public:
    static constexpr size_t kMaxVoices = 6;
    static constexpr size_t kNumPartials = 8;

    void configure(const MetallicResonatorConfig& cfg) { config_ = cfg; }
    const MetallicResonatorConfig& config() const { return config_; }

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    float renderSample(float sampleRate, float decayMod = 0.0f, float hardnessMod = 0.0f,
                       float inharmMod = 0.0f);

    float lastEnvelope() const { return last_env_; }

private:
    struct Voice {
        bool active = false;
        uint8_t note = 60;
        float velocity = 1.0f;
        double elapsed_s = 0.0;
        std::array<double, kNumPartials> phases{};
        std::array<float, kNumPartials> envs{};
    };

    MetallicResonatorConfig config_{};
    std::array<Voice, kMaxVoices> voices_{};
    uint32_t rng_ = 0x8F4C2A91u;
    float last_env_ = 0.0f;
};

MetallicResonatorConfig metallicResonatorConfigFromJson(const json& params);

// ============================================================================
// 2. Wavetable Synth (ported from Infinite/src/nodes/WavetableSynthCore.h)
// ============================================================================

enum class WavetableBankKind : uint8_t {
    BasicShapes = 0,
    FormantVocal = 1,
    PwmPulse = 2,
    FmMetallic = 3,
    HarmonicOrgan = 4,
    DigitalGrit = 5,
};

struct WavetableSynthConfig {
    WavetableBankKind table = WavetableBankKind::BasicShapes;
    float wave_pos = 0.35f;   // 0.0 .. 1.0 continuous frame morph position
    float warp = 0.0f;        // -1.0 .. 1.0 phase bend / asymmetry warp
    int unison = 2;           // 1 .. 4 voices per note
    float detune = 0.22f;     // 0.0 .. 1.0 unison spread
    float cutoff = 2800.0f;   // 40 .. 12000 Hz SVF filter
    float resonance = 0.30f;  // 0.0 .. 0.95
    float env_mod = 0.50f;    // 0.0 .. 1.0
    float attack = 0.008f;
    float decay = 0.25f;
    float sustain = 0.55f;
    float release = 0.22f;
    float gain = 0.65f;
};

class WavetableSynthEngine {
public:
    static constexpr size_t kMaxVoices = 6;

    void configure(const WavetableSynthConfig& cfg) { config_ = cfg; }
    const WavetableSynthConfig& config() const { return config_; }

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    float renderSample(float sampleRate, float posMod = 0.0f, float warpMod = 0.0f,
                       float cutoffMod = 0.0f);

    /// Evaluates a single morphed wavetable sample at phase in [0..1), framePos in [0..1], warp in [-1..1].
    static float sampleWavetable(WavetableBankKind bank, double phase, float framePos, float warp);

    float lastEnvelope() const { return last_env_; }

private:
    struct Voice {
        bool active = false;
        bool gate = false;
        uint8_t note = 60;
        float velocity = 1.0f;
        std::array<double, 4> unison_phases{};
        float amp_env = 0.0f;
        float filt_env = 0.0f;
        int amp_stage = 0;
        int filt_stage = 0;
        float svf_low = 0.0f;
        float svf_band = 0.0f;
    };

    WavetableSynthConfig config_{};
    std::array<Voice, kMaxVoices> voices_{};
    float last_env_ = 0.0f;
};

WavetableSynthConfig wavetableSynthConfigFromJson(const json& params);

// ============================================================================
// 3. Transient Shaper (ported from Infinite/src/audio/dsp/TransientShaperKernel.h)
// ============================================================================

struct TransientShaperConfig {
    float attack = 0.45f;     // -1.0 .. 1.0 (boost or soften drum attack punch)
    float sustain = 0.15f;    // -1.0 .. 1.0 (tighten or lengthen drum room tail)
    float speed = 1.0f;       // 0.2 .. 3.0 detector speed
    bool clip_guard = true;   // soft tanh ceiling protection
    float gain = 1.0f;        // 0.0 .. 2.0
};

class TransientShaperEngine {
public:
    void configure(const TransientShaperConfig& cfg) { config_ = cfg; }
    const TransientShaperConfig& config() const { return config_; }

    void processStereoSample(float sampleRate, float inL, float inR, float& outL, float& outR,
                             float attackMod = 0.0f, float sustainMod = 0.0f);

    float lastTransientEnv() const { return last_transient_; }

private:
    TransientShaperConfig config_{};
    float fast_env_ = 0.0f;
    float slow_env_ = 0.0f;
    float tail_env_ = 0.0f;
    float smooth_gain_ = 1.0f;
    float last_transient_ = 0.0f;
};

TransientShaperConfig transientShaperConfigFromJson(const json& params);

// ============================================================================
// 4. Audio Analyze (ported from Infinite/src/nodes/AnalyzeNodes.h)
// ============================================================================

enum class AnalyzeOutputMode : uint8_t {
    Onset = 0,
    SubBass = 1,
    Mid = 2,
    High = 3,
    FullRms = 4,
};

struct AudioAnalyzeConfig {
    AnalyzeOutputMode mode = AnalyzeOutputMode::Onset;
    float sensitivity = 1.6f; // 0.2 .. 4.0
    float smoothing = 0.65f;  // 0.0 .. 0.98
};

class AudioAnalyzeEngine {
public:
    void configure(const AudioAnalyzeConfig& cfg) { config_ = cfg; }
    const AudioAnalyzeConfig& config() const { return config_; }

    /// Processes one stereo frame and returns the selected Float modulation output in [0..1].
    float processSample(float sampleRate, float inL, float inR);

    float subBassLevel() const { return sub_env_; }
    float midLevel() const { return mid_env_; }
    float highLevel() const { return high_env_; }
    float onsetLevel() const { return onset_env_; }
    float rmsLevel() const { return rms_env_; }

private:
    AudioAnalyzeConfig config_{};
    float lp_sub_ = 0.0f;
    float lp_mid_ = 0.0f;
    float fast_abs_ = 0.0f;
    float slow_abs_ = 0.0f;
    float sub_env_ = 0.0f;
    float mid_env_ = 0.0f;
    float high_env_ = 0.0f;
    float onset_env_ = 0.0f;
    float rms_env_ = 0.0f;
};

AudioAnalyzeConfig audioAnalyzeConfigFromJson(const json& params);

} // namespace rona::core
