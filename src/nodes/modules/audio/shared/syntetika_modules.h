#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/audio/shared/instrument_dsp.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

// ============================================================================
// 1A. EuclideanSequencer (ported from Syntetika-Studio/Source/EuclideanSequencer.{h,cpp})
// ============================================================================

inline constexpr int kNumEuclideanRings = 4;
inline constexpr int kEuclideanMaxSteps = 32;

struct EuclideanRingConfig {
    int steps = 16;     // 0..32
    int onsets = 4;     // 0..32
    int rotation = 0;   // -16..16
    float offset = 0.0f;// -0.25..0.25
    int pitch = 0;      // 0..127
};

struct EuclideanSequencerConfig {
    int preset_state = 0; // 0..3 (matches defaultStates[4][4][3] in EuclideanSequencer.cpp)
    bool play_short_notes = false;
    uint32_t seed = 1;
    std::array<EuclideanRingConfig, kNumEuclideanRings> rings{};

    EuclideanSequencerConfig();
};

class EuclideanSequencerEngine {
public:
    EuclideanSequencerEngine();

    void configure(const EuclideanSequencerConfig& cfg);
    const EuclideanSequencerConfig& config() const { return config_; }

    /// Exact bucket algorithm from `EuclideanSequencerRing::GetEuclideanRhythm` (lines 955-1009).
    static std::string getEuclideanRhythm(int pulses, int steps, int rotation);

    /// Apply one of Syntetika-Studio's 4 initial states (`0..3`).
    void applyInitialState(int state);

    /// Randomize all 4 rings deterministically from `seed`.
    void randomize(uint32_t seed);

    /// Returns step value (0.0 or 0.5..1.0) on ring `ringIdx` at `stepIdx`.
    float ringStepValue(int ringIdx, int stepIdx) const;

    /// Evaluates `[startTick, endTick)` at 960 PPQ across all 4 concentric rings.
    void evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                           std::vector<ScheduledMidiEvent>& outMidi, float& outModLevel);

    float lastModOutput() const { return last_mod_output_; }

private:
    EuclideanSequencerConfig config_{};
    std::array<std::array<float, kEuclideanMaxSteps>, kNumEuclideanRings> ring_steps_{};
    uint64_t last_evaluated_tick_ = 0;
    bool has_last_tick_ = false;
    float last_mod_output_ = 0.0f;

    void rebuildRings();
};

EuclideanSequencerConfig euclideanSequencerConfigFromJson(const json& params);

// ============================================================================
// 1B. M185Sequencer (ported from Syntetika-Studio/Source/M185Sequencer.{h,cpp})
// ============================================================================

inline constexpr int kNumM185Steps = 8;

enum class M185GateType : uint8_t {
    Repeat = 0,
    Once = 1,
    Hold = 2,
    Rest = 3,
};

struct M185Step {
    int pitch = 48;
    int pulse_count = 2; // 0..8
    M185GateType gate = M185GateType::Repeat;
};

struct M185SequencerConfig {
    DrumStepInterval interval = DrumStepInterval::Interval_16n;
    std::string preset = "acid_303";
    SequencerScale scale = SequencerScale::Minor;
    int root_note = 0; // 0..11
    int octave = 3;    // 1..6
    uint32_t seed = 1;
    bool has_custom_steps = false;
    std::array<M185Step, kNumM185Steps> steps{};

    M185SequencerConfig();
};

class M185SequencerEngine {
public:
    M185SequencerEngine();

    void configure(const M185SequencerConfig& cfg);
    const M185SequencerConfig& config() const { return config_; }

    int totalPulses() const;
    void applyPreset(const std::string& presetName, uint32_t seed);

    /// Evaluates `[startTick, endTick)` at 960 PPQ using M185's Repeat/Once/Hold/Rest gate logic.
    void evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                           std::vector<ScheduledMidiEvent>& outMidi, int& outStageIdx,
                           float& outModLevel);

    int activeStageIndex(double beat) const;
    float lastModOutput() const { return last_mod_output_; }

private:
    M185SequencerConfig config_{};
    uint64_t last_evaluated_tick_ = 0;
    bool has_last_tick_ = false;
    float last_mod_output_ = 0.0f;
};

M185SequencerConfig m185SequencerConfigFromJson(const json& params,
                                                const json& nodeData = json::object());

// ============================================================================
// 2A. KarplusStrong (ported from Syntetika-Studio/Source/KarplusStrongVoice.{h,cpp})
// ============================================================================

enum class KarplusSourceType : uint8_t {
    Sin = 0,
    Noise = 1,
    Mix = 2,
    Saw = 3,
    Input = 4,
};

struct KarplusStrongConfig {
    KarplusSourceType source_type = KarplusSourceType::Mix;
    float filter = 1.0f;          // 0.05 .. 3.0
    float feedback = 0.985f;      // 0.80 .. 0.9999
    bool invert = false;          // hollow half-wavelength mode (+12 st pitch compensation)
    float exciter_freq = 140.0f;  // 20 .. 1000 Hz
    float exciter_attack_ms = 2.0f;
    float exciter_decay_ms = 6.0f;
    float excitation = 0.0f;      // 0.0 .. 0.25 continuous excitation
    float pitch_tone = 0.0f;      // -2.0 .. 2.0
    float gain = 0.75f;           // 0.0 .. 1.5
};

class KarplusStrongEngine {
public:
    static constexpr size_t kMaxVoices = 6;
    static constexpr size_t kDelayBufferSize = 4096;

    KarplusStrongEngine();

    void configure(const KarplusStrongConfig& cfg) { config_ = cfg; }
    const KarplusStrongConfig& config() const { return config_; }

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    float renderSample(float sampleRate, float audioIn = 0.0f, float feedbackMod = 0.0f,
                       float filterMod = 0.0f);

    float lastEnvelope() const { return last_env_; }

private:
    struct Voice {
        bool active = false;
        bool gate = false;
        uint8_t note = 60;
        float velocity = 1.0f;
        double elapsed_ms = 0.0;
        double stop_elapsed_ms = 0.0;
        float osc_phase = 1.5707963f; // FPI / 2 from KarplusStrongVoice.cpp line 217
        float filtered_sample = 0.0f;
        int write_pos = 0;
        std::array<float, kDelayBufferSize> buffer{};
    };

    KarplusStrongConfig config_{};
    std::array<Voice, kMaxVoices> voices_{};
    uint32_t rng_ = 0x73616D70u;
    float last_env_ = 0.0f;
};

KarplusStrongConfig karplusStrongConfigFromJson(const json& params);

// ============================================================================
// 2B. ModelDSynth & 4-Pole Moog LadderFilter (Syntetika-Studio ModelDVoice & LadderFilter)
// ============================================================================

enum class LadderFilterMode : uint8_t {
    Lowpass = 0,
    Bandpass = 1,
    Highpass = 2,
};

/// 4-Pole Non-Linear Moog Ladder Filter ported from `Syntetika-Studio/Source/LadderFilter.cpp`.
class MoogLadderFilter {
public:
    void clear();
    void setParams(float cutoffHz, float resonance, float drive, float sampleRate,
                   LadderFilterMode mode = LadderFilterMode::Lowpass);
    float process(float in);

private:
    std::array<float, 4> stage_{};
    float cutoff_ = 1000.0f;
    float resonance_ = 0.2f;
    float drive_ = 0.0f;
    float sample_rate_ = 48000.0f;
    float g_ = 0.1f;
    float g_correct_ = 1.0f;
    LadderFilterMode mode_ = LadderFilterMode::Lowpass;
};

struct ModelDSynthConfig {
    SynthWave osc1_wave = SynthWave::Saw;
    SynthWave osc2_wave = SynthWave::Saw;
    SynthWave osc3_wave = SynthWave::Square;
    int osc1_oct = 0;         // -2..2
    int osc2_oct = 0;         // -2..2
    int osc3_oct = -1;        // -2..2
    float osc2_detune = 7.0f; // -50..50 cents
    float osc3_detune = -9.0f;// -50..50 cents
    float osc1_vol = 0.85f;
    float osc2_vol = 0.65f;
    float osc3_vol = 0.55f;
    float noise_amount = 0.04f;
    LadderFilterMode filter_mode = LadderFilterMode::Lowpass;
    float cutoff = 1600.0f;
    float resonance = 0.35f;
    float filter_drive = 0.25f;
    float filter_env = 0.60f;
    float kbd_track = 0.40f;
    float attack = 0.005f;
    float decay = 0.24f;
    float sustain = 0.50f;
    float release = 0.20f;
    float gain = 0.65f;
};

class ModelDSynthEngine {
public:
    static constexpr size_t kMaxVoices = 6;

    void configure(const ModelDSynthConfig& cfg) { config_ = cfg; }
    const ModelDSynthConfig& config() const { return config_; }

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    float renderSample(float sampleRate, float cutoffMod = 0.0f, float resoMod = 0.0f,
                       float driveMod = 0.0f);

    float lastEnvelope() const { return last_env_; }

private:
    struct Voice {
        bool active = false;
        bool gate = false;
        uint8_t note = 60;
        float velocity = 1.0f;
        double phase1 = 0.0;
        double phase2 = 0.0;
        double phase3 = 0.0;
        float amp_env = 0.0f;
        float filt_env = 0.0f;
        int amp_stage = 0;
        int filt_stage = 0;
        MoogLadderFilter filter;
    };

    float nextPinkNoise();

    ModelDSynthConfig config_{};
    std::array<Voice, kMaxVoices> voices_{};
    std::array<float, 4> pink_state_{};
    uint32_t rng_ = 0x31415926u;
    float last_env_ = 0.0f;
};

ModelDSynthConfig modelDSynthConfigFromJson(const json& params);

// ============================================================================
// 2C. LiveGranulator (ported from Syntetika-Studio/Source/Granulator.cpp)
// ============================================================================

struct LiveGranulatorConfig {
    float grain_length_ms = 65.0f;   // 10 .. 400 ms
    float grain_overlap = 8.0f;      // 1 .. 16
    float speed = 1.0f;              // -2.0 .. 3.0
    float pos_randomize_ms = 25.0f;  // 0 .. 500 ms
    float speed_randomize = 0.04f;   // 0 .. 1.0
    float spacing_randomize = 0.35f; // 0 .. 1.0
    bool octaves = false;            // shimmer +5th / -4th grain pitch shifts
    float width = 0.85f;             // 0 .. 1.0 stereo grain spread
    bool freeze = false;             // freeze rolling buffer capture
    float dry_wet = 0.75f;           // 0 .. 1.0
};

class LiveGranulatorEngine {
public:
    static constexpr size_t kMaxGrains = 16;
    static constexpr size_t kBufferFrames = 96000; // 2 seconds at 48 kHz

    LiveGranulatorEngine();

    void configure(const LiveGranulatorConfig& cfg) { config_ = cfg; }
    const LiveGranulatorConfig& config() const { return config_; }

    void processStereoSample(float sampleRate, float inL, float inR, float& outL, float& outR,
                             float speedMod = 0.0f, float lengthMod = 0.0f, float posMod = 0.0f);

    float lastEnvelope() const { return last_env_; }

private:
    struct Grain {
        bool active = false;
        double pos = 0.0;
        float speed_mult = 1.0f;
        double start_time_ms = 0.0;
        double end_time_ms = 0.0;
        double inv_duration_ms = 1.0;
        float vol = 1.0f;
        float stereo_pan = 0.0f;
    };

    float nextSignedRand();
    void spawnGrain(double sampleRate, float effLengthMs, float effSpeed, float effPosRandMs);

    LiveGranulatorConfig config_{};
    std::vector<float> buf_left_;
    std::vector<float> buf_right_;
    size_t write_pos_ = 0;
    std::array<Grain, kMaxGrains> grains_{};
    size_t next_grain_idx_ = 0;
    double elapsed_ms_ = 0.0;
    double next_spawn_ms_ = 0.0;
    double fallback_osc_phase_ = 0.0;
    float hp_left_ = 0.0f;
    float hp_right_ = 0.0f;
    uint32_t rng_ = 0x517CC1B7u;
    float last_env_ = 0.0f;
};

LiveGranulatorConfig liveGranulatorConfigFromJson(const json& params);

// ============================================================================
// 3A. Stutter (ported from Syntetika-Studio/Source/Stutter.cpp)
// ============================================================================

struct StutterConfig {
    DrumStepInterval interval = DrumStepInterval::Interval_16n;
    bool free_mode = false;
    float free_ms = 75.0f;      // 10 .. 500 ms
    bool engage = false;        // manual stutter engage
    bool auto_stutter = true;   // beat-synced automatic stutter fills
    float auto_chance = 0.35f;  // 0 .. 1.0
    float speed_start = 1.0f;   // -2.0 .. 2.0 (negative = reverse stutter)
    float speed_end = 1.0f;     // -2.0 .. 2.0 (pitch dive / rise)
    bool fade_stutter = false;
    float wet = 1.0f;           // 0 .. 1.0
};

class StutterEngine {
public:
    static constexpr size_t kBufferFrames = 96000; // 2 seconds at 48 kHz
    static constexpr int kWraparoundBlendSamples = 64;

    StutterEngine();

    void configure(const StutterConfig& cfg) { config_ = cfg; }
    const StutterConfig& config() const { return config_; }

    void processStereoSample(float sampleRate, double bpm, double beat, float inL, float inR,
                             float& outL, float& outR, float triggerMod = 0.0f,
                             float speedMod = 0.0f);

    bool isStuttering() const { return stuttering_; }
    float lastEnvelope() const { return blend_; }

private:
    float readStutterWithWraparound(int pos, int stutterLen, const std::vector<float>& buf) const;

    StutterConfig config_{};
    std::vector<float> record_left_;
    std::vector<float> record_right_;
    std::vector<float> stutter_left_;
    std::vector<float> stutter_right_;
    size_t write_pos_ = 0;
    int capture_length_ = 24000;
    bool stuttering_ = false;
    bool auto_active_ = false;
    int last_beat_step_ = -1;
    double stutter_pos_ = 0.0;
    double stutter_elapsed_s_ = 0.0;
    float blend_ = 0.0f;
};

StutterConfig stutterConfigFromJson(const json& params);

// ============================================================================
// 3B. FreeverbStereo (ported from Syntetika-Studio/Source/FreeverbEffect.cpp)
// ============================================================================

struct FreeverbConfig {
    float room_size = 0.75f; // 0.1 .. 1.0
    float damp = 40.0f;      // 0 .. 100
    float width = 85.0f;     // 0 .. 100
    float wet = 0.35f;       // 0 .. 1.0
    float dry = 0.85f;       // 0 .. 1.0
    bool freeze = false;
};

class FreeverbEngine {
public:
    static constexpr int kNumCombs = 8;
    static constexpr int kNumAllpasses = 4;

    FreeverbEngine();

    void configure(const FreeverbConfig& cfg);
    const FreeverbConfig& config() const { return config_; }

    void processStereoSample(float inL, float inR, float& outL, float& outR,
                             float roomMod = 0.0f, float wetMod = 0.0f);

private:
    struct CombFilter {
        std::vector<float> buffer;
        int idx = 0;
        float filter_store = 0.0f;

        float process(float input, float feedback, float damp1, float damp2) {
            const float output = buffer[static_cast<size_t>(idx)];
            filter_store = output * damp2 + filter_store * damp1;
            buffer[static_cast<size_t>(idx)] = input + filter_store * feedback;
            if (++idx >= static_cast<int>(buffer.size())) idx = 0;
            return output;
        }
    };

    struct AllpassFilter {
        std::vector<float> buffer;
        int idx = 0;

        float process(float input) {
            const float bufOut = buffer[static_cast<size_t>(idx)];
            const float output = -input + bufOut;
            buffer[static_cast<size_t>(idx)] = input + bufOut * 0.5f;
            if (++idx >= static_cast<int>(buffer.size())) idx = 0;
            return output;
        }
    };

    FreeverbConfig config_{};
    std::array<CombFilter, kNumCombs> combs_l_{};
    std::array<CombFilter, kNumCombs> combs_r_{};
    std::array<AllpassFilter, kNumAllpasses> allpass_l_{};
    std::array<AllpassFilter, kNumAllpasses> allpass_r_{};
};

FreeverbConfig freeverbConfigFromJson(const json& params);

// ============================================================================
// 3C. MultitapDelay (ported from Syntetika-Studio/Source/MultitapDelay.cpp)
// ============================================================================

struct MultitapDelayConfig {
    bool bpm_sync = true;
    DrumStepInterval interval = DrumStepInterval::Interval_8n;
    float delay_ms = 375.0f;  // 20 .. 2000 ms
    int num_taps = 4;         // 1 .. 4
    float feedback = 0.48f;   // 0 .. 0.95
    float damp_hz = 4200.0f;  // 400 .. 12000 Hz
    float spread = 0.75f;     // 0 .. 1.0 stereo ping-pong spread
    float wet = 0.45f;        // 0 .. 1.0
    float dry = 0.90f;        // 0 .. 1.0
};

class MultitapDelayEngine {
public:
    static constexpr size_t kMaxDelayFrames = 192000; // 4 seconds at 48 kHz

    MultitapDelayEngine();

    void configure(const MultitapDelayConfig& cfg) { config_ = cfg; }
    const MultitapDelayConfig& config() const { return config_; }

    void processStereoSample(float sampleRate, double bpm, float inL, float inR, float& outL,
                             float& outR, float timeMod = 0.0f, float feedbackMod = 0.0f);

private:
    MultitapDelayConfig config_{};
    std::vector<float> buf_left_;
    std::vector<float> buf_right_;
    size_t write_pos_ = 0;
    float lp_left_ = 0.0f;
    float lp_right_ = 0.0f;
};

MultitapDelayConfig multitapDelayConfigFromJson(const json& params);

// ============================================================================
// 3D. Pumper (ported from Syntetika-Studio/Source/Pumper.cpp)
// ============================================================================

struct PumperConfig {
    DrumStepInterval interval = DrumStepInterval::Interval_4n;
    float amount = 0.80f;  // 0 .. 1.0 ducking depth
    float length = 0.45f;  // 0.05 .. 0.95 pump recovery length
    float attack = 0.05f;  // 0.01 .. 0.50 ducking attack fraction
    float curve = -0.45f;  // -1.0 .. 1.0 recovery curve shape
};

class PumperEngine {
public:
    void configure(const PumperConfig& cfg) { config_ = cfg; }
    const PumperConfig& config() const { return config_; }

    void processStereoSample(double beat, float inL, float inR, float& outL, float& outR,
                             float amountMod = 0.0f);

    /// Evaluates the Pumper ducking envelope at `beat` in [0..1] (1.0 = un-ducked, 1-amount = ducked).
    float evaluateAtBeat(double beat, float amountMod = 0.0f) const;

    float lastValue() const { return last_value_; }

private:
    PumperConfig config_{};
    float last_value_ = 1.0f;
};

PumperConfig pumperConfigFromJson(const json& params);

} // namespace rona::core
