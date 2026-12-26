#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace rona::core {

/// One Synth Macro control (the 5 controls shown in the MIDI Clip panel's SYNTH MACROS strip).
/// Shared by the panel UI, clip-envelope editor, project serialization and the audio engine so
/// every layer agrees on the key, display label and real-value range for each instrument kind.
struct MidiMacroBinding {
    const char* key = "";
    const char* label = "";
    float minVal = 0.0f;
    float maxVal = 1.0f;
    float defVal = 0.5f;
    bool logarithmic = false;
    bool integer = false;
};

using MidiMacroBindingTable = std::array<MidiMacroBinding, 5>;

/// Returns the 5 Synth Macro bindings for a built-in instrument kind, or nullptr for
/// instruments without Synth Macros (none / node / vst / midi_out).
inline const MidiMacroBindingTable* midiMacroBindings(const std::string& instrumentKind) {
    static const MidiMacroBindingTable kPolySynth = {{
        {"cutoff", "Cutoff", 80.0f, 12000.0f, 2200.0f, true, false},
        {"resonance", "Reso", 0.0f, 0.92f, 0.35f, false, false},
        {"env_mod", "Env Mod", 0.0f, 1.0f, 0.55f, false, false},
        {"release", "Release", 0.01f, 2.0f, 0.18f, false, false},
        {"drive", "Drive", 0.0f, 1.0f, 0.20f, false, false},
    }};
    static const MidiMacroBindingTable kModelD = {{
        {"cutoff", "Cutoff", 60.0f, 12000.0f, 1600.0f, true, false},
        {"resonance", "Reso", 0.0f, 0.94f, 0.35f, false, false},
        {"filter_env", "Filt Env", 0.0f, 1.0f, 0.60f, false, false},
        {"release", "Release", 0.01f, 2.0f, 0.20f, false, false},
        {"filter_drive", "Drive", 0.0f, 1.0f, 0.25f, false, false},
    }};
    static const MidiMacroBindingTable kWavetable = {{
        {"wave_pos", "Wave Pos", 0.0f, 1.0f, 0.35f, false, false},
        {"cutoff", "Cutoff", 80.0f, 12000.0f, 2800.0f, true, false},
        {"resonance", "Reso", 0.0f, 0.92f, 0.30f, false, false},
        {"warp", "Warp", -1.0f, 1.0f, 0.0f, false, false},
        {"release", "Release", 0.01f, 2.0f, 0.22f, false, false},
    }};
    static const MidiMacroBindingTable kDrumPlayer = {{
        {"speed", "Pitch/Spd", 0.4f, 2.0f, 1.0f, false, false},
        {"widen", "Widen", -150.0f, 150.0f, 0.0f, false, true},
        {"start", "Trim", 0.0f, 0.6f, 0.0f, false, false},
        {"kit_seed", "Kit Seed", 0.0f, 64.0f, 0.0f, false, true},
        {"vol", "Level", 0.0f, 1.8f, 1.0f, false, false},
    }};
    static const MidiMacroBindingTable kDrumSynth = {{
        {"tune", "Tune (st)", -12.0f, 12.0f, 0.0f, false, false},
        {"kick_punch", "Punch", 0.0f, 1.0f, 0.70f, false, false},
        {"snare_snap", "Snap", 0.0f, 1.0f, 0.65f, false, false},
        {"decay", "Decay", 0.2f, 2.4f, 1.0f, false, false},
        {"drive", "Drive", 0.0f, 1.0f, 0.25f, false, false},
    }};
    static const MidiMacroBindingTable kKarplus = {{
        {"feedback", "Sustain", 0.82f, 0.999f, 0.985f, false, false},
        {"filter", "Tone", 0.08f, 3.0f, 1.0f, false, false},
        {"exciter_freq", "Body Hz", 40.0f, 800.0f, 140.0f, true, false},
        {"excitation", "Bow/Drone", 0.0f, 0.25f, 0.0f, false, false},
        {"pitch_tone", "Key Track", -2.0f, 2.0f, 0.0f, false, false},
    }};
    static const MidiMacroBindingTable kMetallic = {{
        {"decay", "Decay (s)", 0.15f, 5.0f, 1.6f, false, false},
        {"inharmonicity", "Inharm", 0.0f, 1.0f, 0.45f, false, false},
        {"strike_hardness", "Hardness", 0.0f, 1.0f, 0.65f, false, false},
        {"damping", "Damping", 0.0f, 1.0f, 0.35f, false, false},
        {"detune", "Shimmer", 0.0f, 1.0f, 0.18f, false, false},
    }};
    if (instrumentKind == "poly_synth") return &kPolySynth;
    if (instrumentKind == "model_d") return &kModelD;
    if (instrumentKind == "wavetable") return &kWavetable;
    if (instrumentKind == "drum_player") return &kDrumPlayer;
    if (instrumentKind == "drum_synth") return &kDrumSynth;
    if (instrumentKind == "karplus_strong") return &kKarplus;
    if (instrumentKind == "metallic") return &kMetallic;
    return nullptr;
}

/// Maps a normalized envelope value [0..1] onto the macro's real parameter range.
inline float midiMacroNormToReal(const MidiMacroBinding& binding, float normalized) {
    const float norm = std::clamp(normalized, 0.0f, 1.0f);
    float real = 0.0f;
    if (binding.logarithmic && binding.minVal > 0.0f && binding.maxVal > binding.minVal) {
        real = binding.minVal * std::pow(binding.maxVal / binding.minVal, norm);
    } else {
        real = binding.minVal + (binding.maxVal - binding.minVal) * norm;
    }
    if (binding.integer) real = std::round(real);
    return std::clamp(real, binding.minVal, binding.maxVal);
}

/// Inverse of midiMacroNormToReal: real macro value -> normalized slider/envelope value.
inline float midiMacroRealToNorm(const MidiMacroBinding& binding, float realValue) {
    const float value = std::clamp(realValue, binding.minVal, binding.maxVal);
    if (binding.logarithmic && binding.minVal > 0.0f && binding.maxVal > binding.minVal) {
        return std::clamp(std::log(value / binding.minVal) /
                              std::log(binding.maxVal / binding.minVal),
                          0.0f, 1.0f);
    }
    const float span = binding.maxVal - binding.minVal;
    if (span <= 1e-6f) return 0.0f;
    return std::clamp((value - binding.minVal) / span, 0.0f, 1.0f);
}

/// Slot index (0..4) of a macro key within the instrument's binding table, or -1.
inline int midiMacroSlotIndex(const std::string& instrumentKind, const std::string& key) {
    const MidiMacroBindingTable* table = midiMacroBindings(instrumentKind);
    if (!table) return -1;
    for (size_t i = 0; i < table->size(); ++i) {
        if (key == (*table)[i].key) return static_cast<int>(i);
    }
    return -1;
}

} // namespace rona::core
