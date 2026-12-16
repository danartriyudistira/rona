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

    bool empty() const { return notes.empty(); }
    bool operator==(const MidiClipData&) const = default;
};

/// Instrument assigned to a Layer ("Layer = Track"): all MIDI Clips on this layer trigger
/// this single shared instrument instance without reloading on clip switches.
struct LayerInstrumentSpec {
    /// "none", "drum_player", "drum_synth", "model_d", "wavetable",
    /// "poly_synth", "karplus_strong", "metallic", or "vst"
    std::string kind = "none";
    std::string plugin_path; ///< filesystem path to .vst3 or .dll when kind == "vst"
    std::string plugin_name; ///< display name of loaded VST plugin
    std::string plugin_uid;  ///< optional VST3 class UID hex string
    json params = json::object(); ///< built-in engine params or indexed VST param overrides
    std::string state_b64;   ///< Base64 binary chunk state for VST preset persistence
    bool bypass = false;
    float gain = 1.0f;       ///< 0..2 linear instrument output trim
    int midi_channel = 0;    ///< 0 = Omni, 1..16 = specific MIDI channel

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

void to_json(json& j, const MidiClipNote& v);
void from_json(const json& j, MidiClipNote& v);
void to_json(json& j, const MidiClipData& v);
void from_json(const json& j, MidiClipData& v);
void to_json(json& j, const LayerInstrumentSpec& v);
void from_json(const json& j, LayerInstrumentSpec& v);
void to_json(json& j, const LayerAudioFxSpec& v);
void from_json(const json& j, LayerAudioFxSpec& v);

} // namespace rona::core
