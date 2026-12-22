#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "nodes/modules/audio/sequencer/drum_sequencer.h"
#include "nodes/modules/midi/midi_sequencer.h"
#include "rona/domain/types.h"

namespace rona::core {

using json = nlohmann::json;

// ============================================================================
// 1. ChorderEngine ("chorder": MIDI in -> Diatonic/Modal Chord MIDI out)
// ============================================================================

enum class ChordType : uint8_t {
    Triad = 0,
    Seventh = 1,
    Ninth = 2,
    Sus4 = 3,
    Power5th = 4,
    OctaveStack = 5,
    GamelanKempyung = 6,
};

struct ChorderConfig {
    ChordType chord_type = ChordType::Triad;
    SequencerScale scale = SequencerScale::Minor;
    int root_note = 0;      // 0..11
    int inversion = 0;      // 0..3
    int strum_ticks = 0;    // 0..120 ticks spread across chord tones
    float vel_scale = 0.88f;// 0.5 .. 1.15 upper-voice velocity scaling
};

class ChorderEngine {
public:
    void configure(const ChorderConfig& cfg) { config_ = cfg; }
    const ChorderConfig& config() const { return config_; }

    /// Expands incoming `inEvents` across `[startTick, endTick)` into chord NoteOn/NoteOff events.
    void processBlock(uint64_t startTick, uint64_t endTick,
                      const std::vector<ScheduledMidiEvent>& inEvents,
                      std::vector<ScheduledMidiEvent>& outEvents);

    /// Computes up to 5 MIDI pitches for `baseNote` under `config_`.
    int buildChordPitches(uint8_t baseNote, std::array<uint8_t, 5>& outPitches) const;

private:
    struct PendingStrumEvent {
        ScheduledMidiEvent ev;
    };
    struct ActiveChordMap {
        bool active = false;
        uint8_t input_note = 0;
        uint8_t count = 0;
        std::array<uint8_t, 5> pitches{};
    };

    ChorderConfig config_{};
    std::array<ActiveChordMap, 16> active_chords_{};
    std::vector<ScheduledMidiEvent> delayed_queue_;
};

ChorderConfig chorderConfigFromJson(const json& params);

// ============================================================================
// 2. ArpeggiatorEngine ("arpeggiator": MIDI in -> Tempo-Synced Arp MIDI out)
// ============================================================================

enum class ArpMode : uint8_t {
    Up = 0,
    Down = 1,
    UpDown = 2,
    Random = 3,
    AsPlayed = 4,
    ChordPulse = 5,
};

struct ArpeggiatorConfig {
    ArpMode mode = ArpMode::Up;
    DrumStepInterval interval = DrumStepInterval::Interval_16n;
    int octaves = 2;       // 1..4
    float gate = 0.65f;    // 0.10 .. 0.98
    float swing = 0.0f;    // 0.0 .. 0.65
};

class ArpeggiatorEngine {
public:
    void configure(const ArpeggiatorConfig& cfg) { config_ = cfg; }
    const ArpeggiatorConfig& config() const { return config_; }

    void reset();

    void processBlock(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                      const std::vector<ScheduledMidiEvent>& inEvents,
                      std::vector<ScheduledMidiEvent>& outEvents, float& outModLevel);

private:
    struct HeldNote {
        uint8_t pitch = 60;
        uint8_t velocity = 100;
        uint64_t expire_tick = 0; // minimum latch so short step-sequencer gates still arpeggiate
        bool physically_held = false;
    };

    ArpeggiatorConfig config_{};
    std::vector<HeldNote> held_;
    std::vector<ScheduledMidiEvent> pending_offs_;
    uint64_t last_evaluated_tick_ = 0;
    bool has_last_tick_ = false;
    uint32_t arp_step_counter_ = 0;
    float last_mod_ = 0.0f;
};

ArpeggiatorConfig arpeggiatorConfigFromJson(const json& params);

// ============================================================================
// 3. NoteEchoEngine ("note_echo": MIDI Echo + Subdivision Ratchet + Humanize/Chance)
// ============================================================================

struct NoteEchoConfig {
    int echoes = 3;                                              // 0..8
    DrumStepInterval interval = DrumStepInterval::Interval_8nt;  // delay grid
    float vel_decay = 0.68f;                                     // 0.20 .. 0.95
    int pitch_shift = 0;                                         // -12 .. +12 semitones per echo
    int ratchet = 1;                                             // 1..6 subdivisions
    float chance = 1.0f;                                         // 0.0 .. 1.0 probability gate
    float humanize = 0.08f;                                      // 0.0 .. 1.0 micro-timing/vel jitter
};

class NoteEchoEngine {
public:
    void configure(const NoteEchoConfig& cfg) { config_ = cfg; }
    const NoteEchoConfig& config() const { return config_; }

    void reset() { scheduled_queue_.clear(); }

    void processBlock(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                      const std::vector<ScheduledMidiEvent>& inEvents,
                      std::vector<ScheduledMidiEvent>& outEvents);

private:
    NoteEchoConfig config_{};
    std::vector<ScheduledMidiEvent> scheduled_queue_;
    uint32_t rng_ = 0x4E4F5445u;
};

NoteEchoConfig noteEchoConfigFromJson(const json& params);

// ============================================================================
// 4. BouncingBallsEngine ("bouncing_balls": Physics Gravity MIDI Generator)
// ============================================================================

inline constexpr int kMaxBouncingBalls = 8;

struct BouncingBallsConfig {
    int num_balls = 4;                         // 1..8
    float gravity = 1.25f;                     // 0.2 .. 4.0
    float bounciness = 0.78f;                  // 0.30 .. 0.96 coefficient of restitution
    SequencerScale scale = SequencerScale::PentatonicMinor;
    int root_note = 0;                         // 0..11
    int octave = 3;                            // 2..6
    bool drum_mode = false;                    // true -> trigger drum pads 0..7
    int sync_bars = 4;                         // 1..8 bars per drop cycle
};

class BouncingBallsEngine {
public:
    BouncingBallsEngine();

    void configure(const BouncingBallsConfig& cfg);
    const BouncingBallsConfig& config() const { return config_; }

    void resetBalls();

    /// Evaluates physics integration across `[startTick, endTick)` at 960 PPQ and emits NoteOn/Offs.
    void evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                           std::vector<ScheduledMidiEvent>& outEvents, float& outModLevel);

    /// Analytic ball height in [0..1] at `beat` for UI canvas visualization.
    float ballHeightAtBeat(int ballIdx, double beat) const;

private:
    struct BallState {
        float y = 1.0f;
        float vy = 0.0f;
    };

    uint8_t pitchForBall(int ballIdx) const;

    BouncingBallsConfig config_{};
    std::array<BallState, kMaxBouncingBalls> balls_{};
    std::vector<ScheduledMidiEvent> pending_offs_;
    uint64_t last_evaluated_tick_ = 0;
    uint64_t last_cycle_index_ = UINT64_MAX;
    bool has_last_tick_ = false;
    float last_mod_ = 0.0f;
};

BouncingBallsConfig bouncingBallsConfigFromJson(const json& params);

} // namespace rona::core
