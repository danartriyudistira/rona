#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "nodes/modules/midi/midi_clip_data.h"

namespace rona::core {

enum class MidiClipBlend : uint8_t {
    Replace = 0,
    Add = 1,
};

// --- Musical Scales (Diatonic + Pentatonic + Indonesian Pelog/Slendro) -----

int midiClipScaleCount();
const char* midiClipKeyName(int root);
const char* midiClipScaleName(int scaleIndex);
std::vector<int> midiClipScaleDegrees(int scaleIndex);
bool isPitchInMidiClipScale(int pitch, int root, int scaleIndex);
int snapPitchToMidiClipScale(int pitch, int root, int scaleIndex);
int degreeOfMidiClipPitch(const std::vector<int>& degrees, int root, int pitch);
int pitchAtMidiClipDegree(const std::vector<int>& degrees, int root, int degree);

/// Clamps notes to [0, lengthBeats), drops invalid notes, and sorts by (start, pitch).
std::vector<MidiClipNote> tidyMidiClipNotes(const std::vector<MidiClipNote>& notes,
                                            double lengthBeats);

/// Trims overlapping notes on the exact same pitch so NoteOn/NoteOff never collide.
std::vector<MidiClipNote> deoverlapMidiClipNotes(const std::vector<MidiClipNote>& notes,
                                                 double lengthBeats);

// --- 1. Random MIDI Part Generator (Bassline / Pad Voice-Led / Melody Motif) -

enum class MidiPartKind : uint8_t {
    Bassline = 0,
    Pad = 1,
    Melody = 2,
};

struct MidiGenreInfo {
    const char* id = "";
    const char* name = "";
};

const std::vector<MidiGenreInfo>& midiPartGenres();

/// Kick/bass style library for the MIDI Clip bassline generator. Each style follows the
/// genre balance rules: bass above a deep kick, mid-focused techno drive, rolling melodic
/// ostinato, half-time dubstep, octave-split drum & bass, offbeat trance, syncopated afro
/// house, and distorted hard dance.
const std::vector<MidiGenreInfo>& midiBassStyles();

struct MidiPartGenOptions {
    MidiPartKind part = MidiPartKind::Bassline;
    std::string genre_a = "house";
    std::string genre_b; ///< optional second genre to blend with `mix`
    double mix = 0.5;    ///< 0 = Genre A, 1 = Genre B
    std::string bass_style; ///< kick/bass style id from midiBassStyles(); empty = Genre A/B
    int root = 0;        ///< 0..11 (C..B)
    int scale_index = 1; ///< 0..N-1 (1 = Natural Minor)
    double density = 0.5;
    double variation = 0.25;
    int octave = 0;      ///< -1, 0, +1
    int length_bars = 0; ///< 0 = fill `lengthBeats`
};

std::vector<MidiClipNote> generateMidiPart(double lengthBeats, int beatsPerBar,
                                           const MidiPartGenOptions& options, uint32_t seed);

// --- 2. Random Drum Pattern Generator (Role Mapping + Genre A/B + 4-Bar Fill) -

struct DrumPadVoice {
    int note = 36;
    std::string name;

    bool operator==(const DrumPadVoice&) const = default;
};

enum class DrumVoiceRole : uint8_t {
    Kick = 0,
    Snare,
    Clap,
    Rim,
    ClosedHat,
    OpenHat,
    Tom,
    Perc,
    Crash
};

struct DrumPatternGenOptions {
    std::string genre_a = "house";
    std::string genre_b;
    double mix = 0.5;
    bool alternate_bars = false;
    double density = 0.5;
    double variation = 0.25;
};

/// Returns default 16 drum pad voices (compatible with 808kit DrumPlayer 0..15 or GM 36..51).
std::vector<DrumPadVoice> defaultDrumPadVoices(bool zeroBasedPads = false);

std::vector<MidiClipNote> generateDrumPattern(const std::vector<DrumPadVoice>& voices,
                                              double lengthBeats, int beatsPerBar,
                                              const DrumPatternGenOptions& options, uint32_t seed);

// --- 3. Piano Roll Generative & Transform Tools (Selection-Scoped) ----------

enum class MidiClipToolId : uint8_t {
    // Generators
    GenSeed = 0,      ///< Learns intervals, lengths & gaps from existing notes in clip
    GenEuclidean,     ///< Dual-Euclidean pulses + accents
    GenStacks,        ///< Diatonic chord voicings (Close, Open, Drop-2, Spread, Power)
    GenRhythm,        ///< Metric-weighted downbeat-guarded rhythm generator
    // Transforms
    TxRecombine,      ///< Separate Pitch & Rhythm: PartialShuffle / Rotate / Reverse / Mirror in chunks
    TxOrnament,       ///< Grace, Trill, Mordent, Turn, Flam, Roll/Ratchet
    TxArpeggiate,     ///< Up, Down, Up-Down, Converge, Diverge, Random, Chord
    TxConnect,        ///< Fill gaps with diatonic passing notes
    TxStrum,          ///< Guitar-style chord tension roll
    TxQuantize,       ///< Partial Quantize + Swing + Humanize
    TxVelocityShaper, ///< Periodic dynamic shaper + random humanize + blend
};

struct MidiClipToolParams {
    int mode = 0;         ///< Sub-mode / style / voicing / ornament type
    double rate = 0.25;   ///< Step duration in beats (e.g. 0.25 = 1/16)
    double amount = 0.65; ///< Primary amount / density / blend (0..1)
    double secondary = 0.25; ///< Variation / swing / tension / gate (0..2 or -1..1)
    double gate = 0.85;   ///< Gate multiplier (0.05..2.0)
    int steps = 16;       ///< Steps / voices / octaves / chunk size
    int pulses = 5;       ///< Euclidean pulses / accents / range
    int rotation = 0;     ///< Rotation / interval / transpose
    int pitch = 60;       ///< Target pitch for single-note generators
    bool in_scale = true;
};

struct MidiClipToolContext {
    double length_beats = 4.0;
    double grid_beats = 0.25;
    bool scale_on = true;
    int scale_root = 0;
    int scale_index = 1;
    uint32_t seed = 1;
};

/// Applies `tool` to `clipNotes`. When `selectedIndices` is non-empty, only those notes are
/// transformed/read while unselected notes remain untouched.
std::vector<MidiClipNote> applyMidiClipTool(MidiClipToolId tool,
                                            const std::vector<MidiClipNote>& clipNotes,
                                            const std::vector<size_t>& selectedIndices,
                                            const MidiClipToolParams& params,
                                            const MidiClipToolContext& ctx,
                                            MidiClipBlend blend = MidiClipBlend::Replace);

} // namespace rona::core
