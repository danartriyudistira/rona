#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

enum class SequencerMode : uint8_t {
    Drum = 0,
    Bassline = 1,
    Melody = 2,
    Experimental = 3
};

enum class SequencerScale : uint8_t {
    Chromatic = 0,
    Major = 1,
    Minor = 2,
    Dorian = 3,
    Phrygian = 4,
    PentatonicMinor = 5,
    Blues = 6,
    Pelog = 7,
    Slendro = 8,
    Custom = 9,
    PelogBem = 10,
    PelogBarang = 11
};

/// High-precision PPQ transport context (default 960 PPQ).
struct ClockContext {
    double bpm = 120.0;
    uint32_t ppq = 960;
    uint64_t current_tick = 0;
    uint32_t step_index = 0;
    float bar_phase = 0.0f;
    bool is_playing = true;
    float swing_amount = 0.0f;
};

/// Per-step evaluated generative signal.
struct StepSignal {
    bool active = false;
    bool trigger = false;
    uint8_t ratchet_count = 1;       ///< 1..8 sub-hits
    float pitch_normalized = 0.5f;   ///< 0.0..1.0 before scale quantizer
    int16_t midi_note = 60;          ///< 0..127 quantized MIDI note
    float velocity = 0.8f;           ///< 0.0..1.0
    uint32_t gate_ticks = 120;       ///< duration in PPQ ticks
    int32_t micro_offset_ticks = 0;  ///< signed micro-timing offset in PPQ ticks
    float mod_value = 0.0f;          ///< 0.0..1.0 or -1.0..1.0 step modulation signal
};

/// Scheduled MIDI event with PPQ tick timestamp and voice_id tracking.
struct ScheduledMidiEvent {
    enum class Type : uint8_t {
        NoteOn = 0,
        NoteOff = 1,
        ControlChange = 2,
        PitchBend = 3,
        ClockPulse = 4
    };

    uint64_t execute_tick = 0;
    Type type = Type::NoteOn;
    uint8_t channel = 0;    ///< 0..15
    uint8_t data1 = 0;      ///< note or CC number (0..127)
    uint8_t data2 = 0;      ///< velocity or CC value (0..127)
    uint32_t voice_id = 0;  ///< unique voice identifier for NoteOff pairing
};

/// Control / modulation output packet (in-graph Float + throttled MIDI CC).
struct ModulationPacket {
    uint32_t param_hash = 0;
    float value = 0.0f;
    uint8_t midi_cc = 74;
    uint8_t midi_channel = 0;
};

/// Complete parameter configuration for the Multi-Mode MIDI Sequencer.
struct SequencerConfig {
    SequencerMode mode = SequencerMode::Drum;
    SequencerScale scale = SequencerScale::Minor;
    int root_note = 0;           ///< 0..11 (C..B)
    uint16_t custom_scale_mask = 0x0AB5; ///< 12-bit semitone mask for Custom scale
    uint32_t seed = 1;
    uint8_t midi_channel = 0;    ///< 0..15
    uint8_t midi_cc = 74;        ///< 0..127 (e.g. 74 filter cutoff)

    // Step lengths (Experimental mode allows polymetric independent lengths)
    uint32_t steps = 16;         ///< 1..32 rhythm loop length
    uint32_t pitch_steps = 16;   ///< 1..32 pitch loop length
    uint32_t mod_steps = 16;     ///< 1..32 modulation loop length
    int32_t rotation = 0;        ///< 0..31 step cycle rotation

    // 2D Spatial Density & Fill Map
    float pad_x = 0.55f;         ///< 0.0..1.0 rhythmic density
    float pad_y = 0.35f;         ///< 0.0..1.0 fill / accent / ratchet intensity

    // Generative probability, ratchet & swing
    float probability = 0.85f;   ///< 0.0..1.0 step trigger probability
    uint8_t max_ratchet = 4;     ///< 1..8 maximum ratchet subdivision
    float swing = 0.0f;          ///< 0.0..0.75 swing amount

    // Bounded randomization ranges (Min..Max)
    int16_t pitch_min = 36;      ///< 0..127
    int16_t pitch_max = 72;      ///< 0..127
    float vel_min = 0.45f;       ///< 0.0..1.0
    float vel_max = 0.95f;       ///< 0.0..1.0
    float gate_min = 0.25f;      ///< 0.05..1.0 (fraction of step duration)
    float gate_max = 0.80f;      ///< 0.05..1.0 (fraction of step duration)
    int32_t micro_min = -15;     ///< -240..0 ticks
    int32_t micro_max = 15;      ///< 0..240 ticks

    // Lock / Freeze per path
    bool lock_rhythm = false;
    bool lock_pitch = false;
    bool lock_mod = false;
    bool bipolar_mod = false;    ///< false: 0..1, true: -1..1

    // CC throttling interval in PPQ ticks (default 24 ticks = 1/40 beat)
    uint32_t cc_throttle_ticks = 24;
};

SequencerMode parseSequencerMode(const std::string& text);
const char* sequencerModeName(SequencerMode mode);
SequencerScale parseSequencerScale(const std::string& text);
const char* sequencerScaleName(SequencerScale scale);
SequencerConfig sequencerConfigFromJson(const nlohmann::json& params);

/// Harmonic & scale quantizer (supports Western modes + Pelog, Slendro, and Custom masks).
int16_t quantizePitchToScale(float pitchNormalized, int16_t minNote, int16_t maxNote,
                             int rootNote, SequencerScale scale,
                             uint16_t customMask = 0x0AB5);

/// Deterministic, zero-allocation Multi-Mode MIDI Sequencer core engine.
class MidiSequencerEngine {
public:
    static constexpr size_t kMaxSteps = 32;
    static constexpr size_t kMaxActiveVoices = 32;
    static constexpr size_t kMaxPendingEvents = 128;

    MidiSequencerEngine();

    /// Updates configuration, regenerating unlocked pattern lanes when mode/seed/params change
    /// while preserving any locked lane (lock_rhythm, lock_pitch, lock_mod) and keeping
    /// transport and active NoteOff tracking intact.
    void configure(const SequencerConfig& config);

    const SequencerConfig& config() const { return config_; }

    /// Evaluates one step signal for `stepIndex` under the current pattern.
    StepSignal stepAt(uint32_t stepIndex) const;

    /// Evaluates the tick range `[startTick, endTick)` without dynamic allocation.
    /// Appends scheduled MIDI events (NoteOn, NoteOff, throttled ControlChange) into `outEvents`
    /// (up to `maxEvents`) and updates `outMod` with the latest control signal.
    size_t evaluateTickRange(const ClockContext& clock, uint64_t startTick, uint64_t endTick,
                             ScheduledMidiEvent* outEvents, size_t maxEvents,
                             ModulationPacket* outMod = nullptr);

    /// Emits immediate NoteOff events for all currently active voices (e.g. on transport stop,
    /// mode switch cleanup, or reset).
    size_t flushActiveNotes(uint64_t currentTick, ScheduledMidiEvent* outEvents, size_t maxEvents);

    /// Number of currently sounding voices (NoteOn sent, NoteOff not yet executed).
    size_t activeVoiceCount() const;

    /// Evaluates the continuous modulation output at a given beat position (for visual nodes).
    float evaluateModulationAtBeat(double beat) const;

private:
    struct ActiveVoice {
        bool active = false;
        uint32_t voice_id = 0;
        uint8_t channel = 0;
        uint8_t note = 0;
        uint64_t off_tick = 0;
    };

    struct PatternLanes {
        bool valid = false;
        std::array<bool, kMaxSteps> active{};
        std::array<float, kMaxSteps> trigger_roll{};
        std::array<uint8_t, kMaxSteps> ratchet{};
        std::array<int32_t, kMaxSteps> micro_offset{};
        std::array<float, kMaxSteps> gate_ratio{};
        std::array<float, kMaxSteps> velocity{};
        std::array<float, kMaxSteps> pitch_norm{};
        std::array<int16_t, kMaxSteps> midi_note{};
        std::array<float, kMaxSteps> mod_lane{};
    };

    void regenerateLanes(bool forceAll = false);
    void scheduleStepEvents(const ClockContext& clock, uint32_t stepIdx, uint64_t stepTick,
                            uint32_t stepDurationTicks);
    void enqueuePendingEvent(const ScheduledMidiEvent& ev);
    void registerVoiceOn(uint32_t voiceId, uint8_t channel, uint8_t note, uint64_t offTick,
                         uint64_t nowTick);

    SequencerConfig config_{};
    bool initialized_ = false;
    PatternLanes current_{};
    std::array<PatternLanes, 4> mode_snapshots_{};

    std::array<ActiveVoice, kMaxActiveVoices> voices_{};
    std::array<ScheduledMidiEvent, kMaxPendingEvents> pending_{};
    size_t pending_count_ = 0;

    uint32_t next_voice_id_ = 1;
    uint64_t last_evaluated_tick_ = 0;
    bool has_last_tick_ = false;
    uint64_t last_cc_tick_ = 0;
    uint8_t last_cc_value_ = 255;
    float current_mod_value_ = 0.0f;
};

} // namespace rona::core
