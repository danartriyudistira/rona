#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "nodes/modules/midi/midi_sequencer.h"
#include "nodes/modules/audio/shared/syntetika_modules.h"

namespace rona::core {

using json = nlohmann::json;

/// Eight genre profiles derived from kick/bass balancing practice:
///  - Tech House: deep 40 Hz kick, syncopated bass sits above it.
///  - Techno: 50-60 Hz kick with rumble, bass thin/mid-focused, strong duck.
///  - Melodic Techno: rolling 16th ostinato spread across octaves, kick owns sub.
///  - Dubstep: half-time, sustained growl + big sub, quieter/ducked kick.
///  - Drum & Bass: two-step kick, octave-split sub + mid bass around it.
///  - Trance / Psytrance: short half-beat kick with offbeat rolling bass.
///  - Afro House: short kick paired with syncopated sustained bass, soft duck.
///  - Hard Dance: kick owns lows, distorted mid/high bass and hard ducking.
enum class BasslineGenre : uint8_t {
    TechHouse = 0,
    Techno,
    MelodicTechno,
    Dubstep,
    DrumAndBass,
    Trance,
    AfroHouse,
    HardDance
};

struct BasslineConfig {
    BasslineGenre genre = BasslineGenre::TechHouse;
    float kick_hz = 0.0f;       ///< 0 = use the genre's default kick fundamental
    int root_note = 0;          ///< 0..11 (C..B)
    SequencerScale scale = SequencerScale::Minor;
    uint16_t custom_scale_mask = 0x0AB5u; ///< 12-bit semitone mask when scale == Custom
    int bars = 1;               ///< 1..4 loop length
    float density = 0.5f;       ///< 0..1 pattern density
    float variation = 0.25f;    ///< 0..1 variation / pickup fills
    float octave_jump = 0.45f;  ///< 0..1 octave / fifth jump amount
    float swing = 0.0f;         ///< 0..0.5 on odd 16ths
    float gate = 1.0f;          ///< 0.25..1.75 note length scale
    float sidechain = 0.55f;    ///< 0..1; 0.55 = genre default
    float tone = 0.5f;          ///< 0..1 filter brightness around genre base
    float drive = 0.35f;        ///< 0..1 saturation around genre base
    float resonance = 0.35f;    ///< 0..0.95 filter resonance
    float sub_level = 0.5f;     ///< 0..1 sub oscillator level around genre base
    float mid_level = 0.5f;     ///< 0..1 mid oscillator level around genre base
    float decay = 0.30f;        ///< 0.04..1.2 amp/filter decay
    float release = 0.18f;      ///< 0.01..1.0 amp release
    float gain = 0.65f;         ///< 0..1.5 output level
    uint32_t seed = 1;
    uint8_t midi_channel = 0;   ///< 0..15
};

struct BasslineNote {
    double start = 0.0;   ///< beats from loop start
    double length = 0.25; ///< beats
    int pitch = 36;
    float velocity = 0.8f;
};

BasslineGenre parseBasslineGenre(const std::string& text);
const char* basslineGenreId(BasslineGenre genre);
const char* basslineGenreName(BasslineGenre genre);
BasslineConfig basslineConfigFromJson(const nlohmann::json& params);

/// Self-contained bassline generator: deterministic genre-aware note pattern + built-in
/// bass voice (Model D ladder synth) with kick-coupled sidechain ducking, sub/mid balance
/// and optional wobble. Pattern events are emitted as MIDI for external synths too.
class BasslineGeneratorEngine {
public:
    void configure(const BasslineConfig& config);
    const BasslineConfig& config() const { return config_; }
    const std::vector<BasslineNote>& notes() const { return notes_; }
    double loopBeats() const { return loopBeats_; }

    /// Appends NoteOn/NoteOff events whose ticks fall inside [startTick, endTick).
    /// `out` is not cleared, so callers can reuse their scratch vector.
    void evaluateTickRange(uint64_t startTick, uint64_t endTick, uint32_t ppq,
                           std::vector<ScheduledMidiEvent>& out, float& modOut) const;

    void triggerEvent(const ScheduledMidiEvent& ev);
    void allNotesOff();

    /// Renders one sample for the built-in voice at `beat` (for sidechain/wobble timing).
    float renderSample(float sampleRate, float beat, float toneMod = 0.0f,
                       float resoMod = 0.0f, float driveMod = 0.0f);

    float lastEnvelope() const { return lastEnvelope_; }
    float duckGainAtBeat(double beat) const;
    float basePitchHz() const;
    float kickFundamentalHz() const { return kickHz_; }

private:
    void buildPattern();
    void configureVoice();

    BasslineConfig config_{};
    std::vector<BasslineNote> notes_;
    double loopBeats_ = 4.0;
    int basePitch_ = 36;
    float kickHz_ = 40.0f;
    std::array<uint8_t, 16> kickMask_{};
    float duckAmount_ = 0.55f;
    float duckRecovery_ = 0.32f;
    float wobbleCycles_ = 0.0f;
    float wobbleDepth_ = 0.0f;
    float postDrive_ = 0.0f;
    float lastEnvelope_ = 0.0f;
    ModelDSynthEngine voice_;
};

} // namespace rona::core
