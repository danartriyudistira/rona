#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

using json = nlohmann::json;

/// A single note in a clip-level MIDI Clip (beats from clip start, 0..length_beats).
struct MidiClipNote {
    int pitch = 60;         ///< MIDI note number 0..127
    double start = 0.0;     ///< onset in beats from clip start
    double length = 0.25;   ///< duration in beats (> 0)
    float velocity = 0.80f; ///< normalized velocity 0.01..1.0
    float chance = 1.0f;    ///< probability 0..1 (1.0 = always plays)

    bool operator==(const MidiClipNote&) const = default;
};

/// One keyframe of a per-clip Synth Macro envelope. `beat` is clip-local (0..length_beats),
/// `value` is normalized 0..1 across the macro's binding range (so envelopes stay valid even
/// when the same clip is auditioned with a different macro range).
struct MidiMacroKeyframe {
    double beat = 0.0;
    float value = 0.5f;

    bool operator==(const MidiMacroKeyframe&) const = default;
};

/// Timeline automation envelope for one Synth Macro parameter, stored inside the Clip's MIDI
/// data. Keyframes are sorted by beat and linearly interpolated; before the first keyframe the
/// first value holds, after the last the last value holds (wrapped per loop pass at playback).
struct MidiMacroEnvelope {
    std::string key; ///< Synth Macro binding key, e.g. "cutoff", "resonance", "drive"
    std::vector<MidiMacroKeyframe> keyframes;

    bool empty() const { return keyframes.empty(); }
    bool operator==(const MidiMacroEnvelope&) const = default;
};

/// Clip-level MIDI pattern shared by:
///  1. The DAW Layer/Track Instrument (Built-in Synth/Drum or VSTi, no Node Editor required),
///  2. The `MIDI Clip` dock panel (Piano Roll & Drum Grid views + Nota Generative/Transform tools),
///  3. The `MIDI In` ("midi_in") module inside the Node Editor when used on a `rona_nodes` clip.
struct MidiClipData {
    std::vector<MidiClipNote> notes;
    float length_beats = 4.0f;   ///< loop length in beats (e.g. 4, 8, 16, 32)
    int grid_division = 4;       ///< steps per beat: 1=1/4, 2=1/8, 3=1/8T, 4=1/16, 6=1/16T, 8=1/32
    bool scale_enabled = true;
    int scale_root = 0;          ///< 0=C, 1=C#, ..., 11=B
    int scale_mode = 1;          ///< index into MidiScaleCatalog (0=Major, 1=Minor, ...)
    bool fold_scale = false;     ///< fold piano roll rows to in-scale / occupied pitches
    int view_mode = 0;           ///< 0 = Piano Roll, 1 = Drum Grid ("The Grid IS the MIDI Clip")
    bool mute_media_audio = false; ///< mute underlying video/audio media track when playing hybrid AV clip
    /// Per-clip Synth Macro automation envelopes (only serialized when non-empty). Each clip
    /// can therefore give the layer's shared instrument a different sound.
    std::vector<MidiMacroEnvelope> synth_macro_envelopes;

    bool empty() const { return notes.empty() && synth_macro_envelopes.empty(); }
    bool operator==(const MidiClipData&) const = default;
};

/// Sort/clamp an envelope's keyframes into a valid monotonic curve. Duplicate beats collapse
/// to the last value written by the editor.
inline void normalizeMidiMacroEnvelope(MidiMacroEnvelope& envelope, float lengthBeats) {
    const double maxBeat = std::max(1.0, static_cast<double>(lengthBeats));
    for (MidiMacroKeyframe& kf : envelope.keyframes) {
        if (!std::isfinite(kf.beat)) kf.beat = 0.0;
        kf.beat = std::clamp(kf.beat, 0.0, maxBeat);
        if (!std::isfinite(kf.value)) kf.value = 0.5f;
        kf.value = std::clamp(kf.value, 0.0f, 1.0f);
    }
    std::stable_sort(envelope.keyframes.begin(), envelope.keyframes.end(),
                     [](const MidiMacroKeyframe& a, const MidiMacroKeyframe& b) {
                         return a.beat < b.beat;
                     });
    std::vector<MidiMacroKeyframe> merged;
    merged.reserve(envelope.keyframes.size());
    for (const MidiMacroKeyframe& kf : envelope.keyframes) {
        if (!merged.empty() && std::fabs(merged.back().beat - kf.beat) < 1e-4) {
            merged.back() = kf;
        } else {
            merged.push_back(kf);
        }
    }
    envelope.keyframes = std::move(merged);
}

inline void normalizeMidiClipMacroEnvelopes(MidiClipData& data) {
    std::vector<MidiMacroEnvelope> cleaned;
    cleaned.reserve(data.synth_macro_envelopes.size());
    for (MidiMacroEnvelope& env : data.synth_macro_envelopes) {
        normalizeMidiMacroEnvelope(env, data.length_beats);
        if (env.key.empty()) continue;
        // Keep the last duplicate key (if a malformed project carries two entries).
        bool replaced = false;
        for (MidiMacroEnvelope& existing : cleaned) {
            if (existing.key == env.key) {
                existing = env;
                replaced = true;
                break;
            }
        }
        if (!replaced) cleaned.push_back(std::move(env));
    }
    data.synth_macro_envelopes = std::move(cleaned);
}

inline const MidiMacroEnvelope* findMidiMacroEnvelope(const MidiClipData& data,
                                                      const std::string& key) {
    for (const MidiMacroEnvelope& env : data.synth_macro_envelopes)
        if (env.key == key) return &env;
    return nullptr;
}

inline MidiMacroEnvelope* findMidiMacroEnvelope(MidiClipData& data, const std::string& key) {
    for (MidiMacroEnvelope& env : data.synth_macro_envelopes)
        if (env.key == key) return &env;
    return nullptr;
}

inline MidiMacroEnvelope& ensureMidiMacroEnvelope(MidiClipData& data, const std::string& key) {
    if (MidiMacroEnvelope* existing = findMidiMacroEnvelope(data, key)) return *existing;
    MidiMacroEnvelope created;
    created.key = key;
    data.synth_macro_envelopes.push_back(std::move(created));
    return data.synth_macro_envelopes.back();
}

/// Piecewise-linear envelope evaluation at clip-local beat. Returns normalized 0..1.
inline float midiMacroEnvelopeValue(const MidiMacroEnvelope& envelope, double beat) {
    const auto& points = envelope.keyframes;
    if (points.empty()) return 0.5f;
    if (beat <= points.front().beat) return std::clamp(points.front().value, 0.0f, 1.0f);
    for (size_t i = 1; i < points.size(); ++i) {
        if (beat <= points[i].beat) {
            const double span = points[i].beat - points[i - 1].beat;
            if (span <= 1e-9) return std::clamp(points[i].value, 0.0f, 1.0f);
            const float t = static_cast<float>((beat - points[i - 1].beat) / span);
            return std::clamp(points[i - 1].value +
                                  (points[i].value - points[i - 1].value) * t,
                              0.0f, 1.0f);
        }
    }
    return std::clamp(points.back().value, 0.0f, 1.0f);
}

/// Instrument assigned to a Layer ("Layer = Track"): all MIDI Clips on this layer trigger
/// this single shared instrument instance without reloading on clip switches.
struct LayerInstrumentSpec {
    /// "none", "drum_player", "drum_synth", "model_d", "wavetable",
    /// "poly_synth", "karplus_strong", "metallic", "vst", or "node"
    std::string kind = "none";
    std::string plugin_path; ///< filesystem path to .vst3 or .dll when kind == "vst"
    std::string plugin_name; ///< display name of loaded VST plugin
    std::string plugin_uid;  ///< optional VST3 class UID hex string
    json params = json::object(); ///< built-in engine params or indexed VST param overrides
    std::string state_b64;   ///< Base64 binary chunk state for VST preset persistence
    bool bypass = false;
    float gain = 1.0f;       ///< 0..2 linear instrument output trim
    int midi_channel = 0;    ///< 0 = Omni, 1..16 = specific MIDI input channel
    /// Parallel External MIDI Out (independent of the sound instrument above): every note
    /// from this Layer's MIDI Clips is also sent to the selected WinMM output device.
    bool midi_out_enabled = false;
    std::string midi_out_device; ///< empty / "default" = first available MIDI output
    int midi_out_channel = 0;    ///< 0 = Auto (Ch 1, or Ch 10 on Drum Grid), 1..16 explicit
    /// Timing compensation in milliseconds: positive delays external MIDI (use when the
    /// hardware sounds early relative to RONA's audio output); -200..200.
    float midi_out_offset_ms = 0.0f;

    bool active() const { return !bypass && !kind.empty() && kind != "none"; }
    bool operator==(const LayerInstrumentSpec&) const = default;
};

/// Optional Layer-level Audio FX ("Layer Audio Strip"): processes BOTH the Layer Instrument
/// output and any audio/video media playing on this layer before hitting Layer Volume/Bus/Master.
struct LayerAudioFxSpec {
    /// "none", "reverb", "multitap_delay", "pumper", "stutter", "granulator",
    /// "transient_shaper", or "vst"
    std::string kind = "none";
    std::string plugin_path;
    std::string plugin_name;
    std::string plugin_uid;
    json params = json::object();
    std::string state_b64;
    bool enabled = true;
    float mix = 1.0f;

    bool active() const { return enabled && !kind.empty() && kind != "none"; }
    bool operator==(const LayerAudioFxSpec&) const = default;
};

/// True when a Clip's `source` JSON represents a pure DAW MIDI Clip (no video texture).
inline bool isPureMidiClipSource(const json& source) {
    if (!source.is_object()) return false;
    const std::string type = source.value("type", std::string());
    if (type == "midi_clip") return true;
    const std::string id = source.value("id", std::string());
    return id == "rona_midi_clip";
}

inline json makePureMidiClipSource() {
    return json{{"type", "midi_clip"}, {"id", "rona_midi_clip"}};
}

/// Deterministic per-loop-pass probability check for `MidiClipNote::chance` (`[0..1]`).
/// Pure function of `(passIndex, noteIndex, pitch)` so `NoteOn` and `NoteOff` across blocks agree 100%.
inline bool midiClipNotePassesChance(float chance, long long passIndex, size_t noteIndex, int pitch) {
    if (chance >= 0.999f) return true;
    if (chance <= 0.001f) return false;
    uint64_t z = static_cast<uint64_t>(passIndex) * 0x9E3779B97F4A7C15ULL ^
                 (static_cast<uint64_t>(noteIndex) * 0xBF58476D1CE4E5B9ULL) ^
                 (static_cast<uint64_t>(pitch & 0xFF) * 0x94D049BB133111EBULL) ^
                 0x517CC1B727220A95ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31);
    const float u = static_cast<float>((z >> 40) & 0xFFFFFFULL) * (1.0f / 16777216.0f);
    return u < chance;
}

/// Maps General MIDI Drum pitches (35..57) onto Rona's 16 `drum_player` pad indices (0..15).
inline int gmDrumToPad16(int rawPitch) {
    if (rawPitch < 35) return std::clamp(rawPitch, 0, 127);
    switch (rawPitch) {
    case 35: return 4;
    case 36: return 0;
    case 37: return 10;
    case 38: return 5;
    case 39: return 1;
    case 40: return 13;
    case 41: case 43: return 8;
    case 42: return 2;
    case 44: return 6;
    case 45: case 47: case 48: case 50: return 12;
    case 46: return 3;
    case 49: case 52: case 55: case 57: return 11;
    case 51: case 53: case 59: return 14;
    default: return 7;
    }
}

/// Maps Rona's 16 Drum Grid pad indices (0..15) onto standard General MIDI Drum notes (35..56)
/// so VST3/VST2 Drum Plugins, `drum_synth`, and External MIDI Out trigger the expected kit pieces.
inline int pad16ToGmDrum(int padIndex) {
    switch (padIndex) {
    case 0: return 36;  // Kick 1 (C1)
    case 1: return 39;  // Clap (D#1)
    case 2: return 42;  // Closed Hi-Hat (F#1)
    case 3: return 46;  // Open Hi-Hat (A#1)
    case 4: return 35;  // Sub / Acoustic Kick (B0)
    case 5: return 38;  // Snare 1 (D1)
    case 6: return 44;  // Pedal Hi-Hat (G#1)
    case 7: return 56;  // Cowbell / Perc (G#2)
    case 8: return 41;  // Low Tom (F1)
    case 9: return 37;  // Side Stick / Rim (C#1)
    case 10: return 37; // Clave / Rim (C#1)
    case 11: return 49; // Crash Cymbal (C#2)
    case 12: return 45; // Mid Tom (A1)
    case 13: return 40; // Electric Snare (E1)
    case 14: return 51; // Ride Cymbal (D#2)
    case 15: return 50; // High Tom (D2)
    default: return std::clamp(padIndex, 0, 127);
    }
}

/// Bidirectional drum pitch mapper between `drum_player` (0..15 pads) and GM Drum instruments
/// (`drum_synth`, `vst`, `midi_out`) when `viewMode == 1` (Drum Grid).
inline int mapMidiClipPitchForInstrument(int rawPitch, int viewMode,
                                         const std::string& instrumentKind) {
    if (instrumentKind == "drum_player") {
        return gmDrumToPad16(rawPitch);
    }
    if (viewMode == 1 && rawPitch >= 0 && rawPitch < 16 &&
        (instrumentKind == "drum_synth" || instrumentKind == "vst" ||
         instrumentKind == "midi_out")) {
        return pad16ToGmDrum(rawPitch);
    }
    return std::clamp(rawPitch, 0, 127);
}

/// Ableton/Bitwig-style `×2 Duplicate Loop`: doubles `length_beats` (up to `maxBeats`) and copies
/// all notes in `[0, L)` into `[L, 2L)`.
inline MidiClipData duplicateMidiClipLoop(const MidiClipData& src, float maxBeats = 64.0f) {
    MidiClipData out = src;
    const double curLen = std::max(0.5, static_cast<double>(src.length_beats));
    if (curLen * 2.0 > static_cast<double>(maxBeats) + 1e-4) return out;
    out.length_beats = static_cast<float>(curLen * 2.0);
    out.notes.reserve(src.notes.size() * 2);
    for (const MidiClipNote& n : src.notes) {
        if (n.start >= 0.0 && n.start < curLen) {
            MidiClipNote copy = n;
            copy.start += curLen;
            copy.length = std::min(copy.length, curLen * 2.0 - copy.start);
            out.notes.push_back(copy);
        }
    }
    // Mirror Synth Macro envelopes into the second loop pass as well.
    for (MidiMacroEnvelope& env : out.synth_macro_envelopes) {
        const std::vector<MidiMacroKeyframe> firstPass = env.keyframes;
        for (const MidiMacroKeyframe& kf : firstPass) {
            if (kf.beat >= 0.0 && kf.beat < curLen) {
                MidiMacroKeyframe copy = kf;
                copy.beat += curLen;
                env.keyframes.push_back(copy);
            }
        }
        normalizeMidiMacroEnvelope(env, out.length_beats);
    }
    return out;
}

void to_json(json& j, const MidiMacroKeyframe& v);
void from_json(const json& j, MidiMacroKeyframe& v);
void to_json(json& j, const MidiMacroEnvelope& v);
void from_json(const json& j, MidiMacroEnvelope& v);
void to_json(json& j, const MidiClipNote& v);
void from_json(const json& j, MidiClipNote& v);
void to_json(json& j, const MidiClipData& v);
void from_json(const json& j, MidiClipData& v);
void to_json(json& j, const LayerInstrumentSpec& v);
void from_json(const json& j, LayerInstrumentSpec& v);
void to_json(json& j, const LayerAudioFxSpec& v);
void from_json(const json& j, LayerAudioFxSpec& v);

} // namespace rona::core
