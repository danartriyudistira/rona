#pragma once

#include <array>
#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

#include "nodes/modules/midi/midi_sequencer.h"

namespace rona::core {

/// Sample-positioned MIDI event within an audio block `[0, blockFrames)`.
struct SampleMidiEvent {
    uint32_t sample_offset = 0;
    ScheduledMidiEvent event{};
};

// ============================================================================
// 1. Poly / Acid Synth Engine ("synth")
// ============================================================================

enum class SynthWave : uint8_t {
    Saw = 0,
    Square = 1,
    Sine = 2,
    Triangle = 3,
    SuperSaw = 4,
    FmBell = 5
};

struct PolySynthConfig {
    SynthWave wave = SynthWave::Saw;
    float sub_gain = 0.35f;      ///< 0..1 (-1 octave sub-oscillator)
    float detune = 0.18f;        ///< 0..1 unison / detune spread
    float cutoff = 2200.0f;      ///< 60..12000 Hz base low-pass cutoff
    float resonance = 0.35f;     ///< 0..0.95 SVF resonance
    float env_mod = 0.55f;       ///< 0..1 filter envelope modulation depth
    float attack = 0.008f;       ///< 0.001..2.0 s
    float decay = 0.22f;         ///< 0.01..2.0 s
    float sustain = 0.45f;       ///< 0..1
    float release = 0.18f;       ///< 0.005..4.0 s
    float glide = 0.02f;         ///< 0..0.5 s portamento time
    float drive = 0.20f;         ///< 0..1 analog soft-clip drive
    float gain = 0.45f;          ///< 0..1 output level
};

SynthWave parseSynthWave(const std::string& text);
PolySynthConfig polySynthConfigFromJson(const nlohmann::json& params);

class PolySynthEngine {
public:
    static constexpr size_t kMaxVoices = 8;

    void configure(const PolySynthConfig& cfg) { config_ = cfg; }
    const PolySynthConfig& config() const { return config_; }

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    /// Renders one audio sample at `sampleRate`, applying optional external modulation
    /// (`cutoffMod`, `resoMod`, `envMod` in `-1..1`).
    float renderSample(float sampleRate, float cutoffMod = 0.0f, float resoMod = 0.0f,
                       float envMod = 0.0f);

    /// Renders a block of `frames` samples with sample-accurate MIDI event triggering.
    void renderBlock(float sampleRate, const SampleMidiEvent* events, size_t eventCount,
                     float* outSamples, size_t frames, float cutoffMod = 0.0f,
                     float resoMod = 0.0f, float envMod = 0.0f);

    float lastEnvelope() const { return last_env_; }
    size_t activeVoiceCount() const;

private:
    enum class EnvStage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };

    struct Voice {
        bool active = false;
        uint32_t voice_id = 0;
        uint8_t note = 60;
        float current_freq = 261.63f;
        float target_freq = 261.63f;
        float velocity = 0.8f;
        double phase1 = 0.0;
        double phase2 = 0.0;
        double sub_phase = 0.0;
        EnvStage stage = EnvStage::Idle;
        float amp_env = 0.0f;
        float filt_env = 0.0f;
        float svf_low = 0.0f;
        float svf_band = 0.0f;
    };

    PolySynthConfig config_{};
    std::array<Voice, kMaxVoices> voices_{};
    float cc_cutoff_norm_ = 0.5f;
    bool has_cc_cutoff_ = false;
    float last_note_freq_ = 261.63f;
    float last_env_ = 0.0f;
};

// ============================================================================
// 2. 8-Voice Drum Machine / Synth Engine ("drum_synth")
// ============================================================================

enum class DrumKitKind : uint8_t {
    Analog808 = 0,
    Punch909 = 1,
    Industrial = 2,
    GamelanPerc = 3
};

struct DrumSynthConfig {
    DrumKitKind kit = DrumKitKind::Analog808;
    float tune = 0.0f;         ///< -12..+12 semitones
    float kick_punch = 0.70f;  ///< 0..1 pitch envelope punch
    float snare_snap = 0.65f;  ///< 0..1 snare noise snap
    float hat_decay = 0.35f;   ///< 0.05..1.0 hat decay
    float decay = 1.0f;        ///< 0.2..2.5 global decay scale
    float drive = 0.25f;       ///< 0..1 saturation
    float gain = 0.65f;        ///< 0..1 master gain
};

DrumKitKind parseDrumKitKind(const std::string& text);
DrumSynthConfig drumSynthConfigFromJson(const nlohmann::json& params);

class DrumSynthEngine {
public:
    static constexpr size_t kNumPads = 8;

    void configure(const DrumSynthConfig& cfg) { config_ = cfg; }
    const DrumSynthConfig& config() const { return config_; }

    /// Maps any MIDI note to one of the 8 drum pads (0=Kick, 1=Snare, 2=CH, 3=OH, 4=Clap,
    /// 5=Tom, 6=Rim, 7=Cymbal).
    static int padForMidiNote(int note);

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    float renderSample(float sampleRate, float pitchMod = 0.0f, float decayMod = 0.0f,
                       float driveMod = 0.0f);

    void renderBlock(float sampleRate, const SampleMidiEvent* events, size_t eventCount,
                     float* outSamples, size_t frames, float pitchMod = 0.0f,
                     float decayMod = 0.0f, float driveMod = 0.0f);

    float lastEnvelope() const { return last_env_; }
    float padEnvelope(size_t padIndex) const {
        return padIndex < kNumPads ? pads_[padIndex].amp_env : 0.0f;
    }

private:
    struct PadVoice {
        bool active = false;
        float velocity = 0.8f;
        float amp_env = 0.0f;
        float pitch_env = 0.0f;
        float noise_env = 0.0f;
        float elapsed = 0.0f;
        double phaseA = 0.0;
        double phaseB = 0.0;
        double metal_phases[6] = {};
        float bp_state1 = 0.0f;
        float bp_state2 = 0.0f;
    };

    float nextNoise();

    DrumSynthConfig config_{};
    std::array<PadVoice, kNumPads> pads_{};
    uint32_t rng_ = 0x9E3779B9u;
    float lp_out_ = 0.0f;
    float last_env_ = 0.0f;
};

} // namespace rona::core
