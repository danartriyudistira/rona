#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerMidiNodeSpecs(std::vector<NodeTypeSpec>& out) {
    out.push_back(audioNode(
        "drum_sequencer", "Drum Sequencer",
        {{"pulse", NodePortType::Midi}},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float},
         {"step", NodePortType::Float}},
        {choiceParam("pattern_style", "Groove / Genre",
                     {"syntetika_808", "four_on_floor", "breakbeat", "trap_hat",
                      "gamelan_ketawang", "rock_pop", "funk_breaks", "hip_hop",
                      "electronic", "latin_caribbean", "brazil", "mena_arabic",
                      "india_tabla", "africa_world", "jazz_swing", "custom_grid"},
                     "syntetika_808"),
         choiceParam("groove_part", "Arrangement Part (A/B/C)",
                     {"part_a", "part_b", "part_c"}, "part_a"),
         choiceParam("step_interval", "Step Interval",
                     {"4n", "4nt", "8n", "8nt", "16n", "16nt", "32n", "32nt", "64n"}, "16n"),
         floatParam("measures", "Measures", 1.0f, 4.0f, 1.0f),
         floatParam("rows", "Rows (Pads)", 1.0f, 16.0f, 8.0f),
         choiceParam("velocity_type", "Velocity Type", {"ghost", "normal", "accent"}, "normal"),
         floatParam("vel", "Strength / Vel", 0.05f, 1.0f, 0.8f),
         floatParam("r_den", "Random Density (r den)", 0.0f, 1.0f, 0.25f),
         floatParam("r_amt", "Random Amount (r amt)", 0.0f, 1.0f, 1.0f),
         floatParam("swing", "Swing", 0.0f, 0.65f, 0.0f),
         floatParam("shift", "Step Shift (< / >)", -16.0f, 16.0f, 0.0f),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "bouncing_balls", "Bouncing Balls (Physics MIDI)",
        {},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {floatParam("balls", "Ball Count", 1.0f, 8.0f, 4.0f),
         floatParam("gravity", "Gravity", 0.2f, 4.0f, 1.25f),
         floatParam("bounciness", "Bounciness (Restitution)", 0.30f, 0.96f, 0.78f),
         choiceParam("scale", "Scale",
                     {"pentatonic", "minor", "major", "dorian", "pelog", "pelog_bem",
                      "pelog_barang", "slendro", "chromatic"},
                     "pentatonic"),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         floatParam("octave", "Base Octave", 2.0f, 6.0f, 3.0f),
         boolParam("drum_mode", "Drum Pad Mode (0..7)", false),
         floatParam("sync_bars", "Reset Cycle (Bars)", 1.0f, 8.0f, 4.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "chorder", "Chorder (Harmony)",
        {{"in", NodePortType::Midi}},
        {{"midi", NodePortType::Midi}},
        {choiceParam("chord_type", "Chord Voicing",
                     {"triad", "seventh", "ninth", "sus4", "power_5th", "octave_stack",
                      "gamelan_kempyung"},
                     "triad"),
         choiceParam("scale", "Diatonic Scale",
                     {"minor", "major", "dorian", "phrygian", "pentatonic", "blues",
                      "pelog", "pelog_bem", "pelog_barang", "slendro", "chromatic"},
                     "minor"),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         floatParam("inversion", "Inversion (0..3)", 0.0f, 3.0f, 0.0f),
         floatParam("strum", "Strum Spread (ticks)", 0.0f, 120.0f, 0.0f),
         floatParam("vel_scale", "Voice Velocity Decay", 0.50f, 1.15f, 0.88f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "arpeggiator", "Arpeggiator",
        {{"in", NodePortType::Midi}},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {choiceParam("mode", "Arp Direction",
                     {"up", "down", "up_down", "random", "as_played", "chord_pulse"}, "up"),
         choiceParam("interval", "Arp Rate",
                     {"8n", "8nt", "16n", "16nt", "32n"}, "16n"),
         floatParam("octaves", "Octave Range", 1.0f, 4.0f, 2.0f),
         floatParam("gate", "Note Gate", 0.10f, 0.98f, 0.65f),
         floatParam("swing", "Swing", 0.0f, 0.65f, 0.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "note_echo", "Note Echo & Ratchet",
        {{"in", NodePortType::Midi}},
        {{"midi", NodePortType::Midi}},
        {floatParam("echoes", "MIDI Echo Repeats", 0.0f, 8.0f, 3.0f),
         choiceParam("interval", "Echo Delay Grid",
                     {"4n", "8n", "8nt", "16n", "16nt", "32n"}, "8nt"),
         floatParam("vel_decay", "Echo Velocity Decay", 0.20f, 0.95f, 0.68f),
         floatParam("pitch_shift", "Echo Pitch Shift (st)", -12.0f, 12.0f, 0.0f),
         floatParam("ratchet", "Ratchet Subdivisions", 1.0f, 6.0f, 1.0f),
         floatParam("chance", "Note Probability", 0.0f, 1.0f, 1.0f),
         floatParam("humanize", "Humanize Timing/Vel", 0.0f, 1.0f, 0.08f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "sequencer", "Multi-Mode Sequencer",
        {{"pad_x", NodePortType::Float},
         {"pad_y", NodePortType::Float},
         {"rate_mod", NodePortType::Float},
         {"pitch_mod", NodePortType::Float}},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float},
         {"audio", NodePortType::Audio}},
        {choiceParam("mode", "Mode", {"drum", "bassline", "melody", "experimental"}, "drum"),
         choiceParam("scale", "Scale",
                     {"minor", "major", "dorian", "phrygian", "pentatonic", "blues",
                      "pelog", "pelog_bem", "pelog_barang", "slendro", "chromatic", "custom"},
                     "minor"),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         floatParam("steps", "Steps", 1.0f, 32.0f, 16.0f),
         floatParam("pitch_steps", "Pitch Steps (Poly)", 1.0f, 32.0f, 16.0f),
         floatParam("mod_steps", "Mod Steps (Poly)", 1.0f, 32.0f, 16.0f),
         floatParam("rotation", "Cycle / Rotation", 0.0f, 31.0f, 0.0f),
         floatParam("pad_x", "2D Density (X)", 0.0f, 1.0f, 0.55f),
         floatParam("pad_y", "2D Fill / Accent (Y)", 0.0f, 1.0f, 0.35f),
         floatParam("probability", "Probability", 0.0f, 1.0f, 0.85f),
         floatParam("ratchet", "Max Ratchet", 1.0f, 8.0f, 2.0f),
         floatParam("swing", "Swing", 0.0f, 0.75f, 0.0f),
         floatParam("pitch_min", "Pitch Min", 0.0f, 127.0f, 36.0f),
         floatParam("pitch_max", "Pitch Max", 0.0f, 127.0f, 72.0f),
         floatParam("vel_min", "Velocity Min", 0.0f, 1.0f, 0.45f),
         floatParam("vel_max", "Velocity Max", 0.0f, 1.0f, 0.95f),
         floatParam("gate_min", "Gate Min", 0.05f, 1.0f, 0.25f),
         floatParam("gate_max", "Gate Max", 0.05f, 1.0f, 0.80f),
         floatParam("micro_timing", "Micro-Timing (ticks)", 0.0f, 120.0f, 12.0f),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f),
         boolParam("lock_rhythm", "Lock Rhythm", false),
         boolParam("lock_pitch", "Lock Pitch", false),
         boolParam("lock_mod", "Lock Modulation", false),
         boolParam("bipolar_mod", "Bipolar Mod (-1..1)", false),
         floatParam("channel", "MIDI Channel", 1.0f, 16.0f, 1.0f),
         floatParam("midi_cc", "Mod MIDI CC", 0.0f, 127.0f, 74.0f),
         floatParam("gain", "Preview Gain", 0.0f, 1.0f, 0.35f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "midi_in", "MIDI In", {},
        {{"midi", NodePortType::Midi},
         {"env", NodePortType::Float},
         {"pitch", NodePortType::Float}},
        {choiceParam("source", "MIDI Source", {"clip_and_hw", "clip", "hardware"}, "clip_and_hw"),
         floatParam("channel", "MIDI Channel (0=All)", 0.0f, 16.0f, 0.0f),
         floatParam("transpose", "Transpose (st)", -24.0f, 24.0f, 0.0f),
         floatParam("vel_gain", "Velocity Scale", 0.1f, 2.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "midi_layer", "MIDI Layer", {},
        {{"midi", NodePortType::Midi},
         {"env", NodePortType::Float},
         {"pitch", NodePortType::Float}},
        {floatParam("transpose", "Transpose (st)", -24.0f, 24.0f, 0.0f),
         floatParam("vel_gain", "Velocity Scale", 0.1f, 2.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "midi_clip", "Midi Clip", {},
        {{"midi", NodePortType::Midi}, {"audio", NodePortType::Audio}},
        {floatParam("length_beats", "Length (beats)", 1.0f, 64.0f, 4.0f),
         floatParam("gain", "Preview gain", 0.0f, 1.0f, 0.35f),
         choiceParam("wave", "Preview wave", {"sine", "saw", "square"}, "sine")}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "euclidean_sequencer", "Euclidean Sequencer",
        {},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {floatParam("steps0", "Ring 0 Steps", 0.0f, 32.0f, 4.0f),
         floatParam("onsets0", "Ring 0 Onsets", 0.0f, 32.0f, 4.0f),
         floatParam("rotation0", "Ring 0 Rotation", -16.0f, 16.0f, 0.0f),
         floatParam("offset0", "Ring 0 Offset", -0.25f, 0.25f, 0.0f),
         floatParam("note0", "Ring 0 Pitch/Pad", 0.0f, 127.0f, 0.0f),
         floatParam("steps1", "Ring 1 Steps", 0.0f, 32.0f, 12.0f),
         floatParam("onsets1", "Ring 1 Onsets", 0.0f, 32.0f, 2.0f),
         floatParam("rotation1", "Ring 1 Rotation", -16.0f, 16.0f, 3.0f),
         floatParam("offset1", "Ring 1 Offset", -0.25f, 0.25f, 0.0f),
         floatParam("note1", "Ring 1 Pitch/Pad", 0.0f, 127.0f, 1.0f),
         floatParam("steps2", "Ring 2 Steps", 0.0f, 32.0f, 8.0f),
         floatParam("onsets2", "Ring 2 Onsets", 0.0f, 32.0f, 4.0f),
         floatParam("rotation2", "Ring 2 Rotation", -16.0f, 16.0f, 1.0f),
         floatParam("offset2", "Ring 2 Offset", -0.25f, 0.25f, 0.0f),
         floatParam("note2", "Ring 2 Pitch/Pad", 0.0f, 127.0f, 2.0f),
         floatParam("steps3", "Ring 3 Steps", 0.0f, 32.0f, 10.0f),
         floatParam("onsets3", "Ring 3 Onsets", 0.0f, 32.0f, 2.0f),
         floatParam("rotation3", "Ring 3 Rotation", -16.0f, 16.0f, 2.0f),
         floatParam("offset3", "Ring 3 Offset", -0.25f, 0.25f, 0.0f),
         floatParam("note3", "Ring 3 Pitch/Pad", 0.0f, 127.0f, 3.0f),
         boolParam("short_notes", "Short Notes (16n)", false),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "m185_sequencer", "M185 Sequencer",
        {},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {choiceParam("preset", "M185 Pattern",
                     {"acid_303", "berlin_arp", "gamelan_balungan", "poly_odd", "custom"},
                     "acid_303"),
         choiceParam("interval", "Pulse Interval",
                     {"4n", "4nt", "8n", "8nt", "16n", "16nt", "32n"}, "16n"),
         choiceParam("scale", "Scale",
                     {"minor", "major", "dorian", "phrygian", "pentatonic", "blues",
                      "pelog", "pelog_bem", "pelog_barang", "slendro", "chromatic"},
                     "minor"),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         floatParam("octave", "Octave", 1.0f, 6.0f, 3.0f),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode(
        "midi_out", "MIDI Out", {{"notes", NodePortType::Midi}}, {},
        {floatParam("channel", "Channel", 1.0f, 16.0f, 1.0f),
         floatParam("offset_ms", "Offset (ms)", -50.0f, 50.0f, 0.0f)}));
    out.back().category = NodeCategory::Midi;

    out.push_back(audioNode("midi_clock_out", "MIDI Clock Out", {}, {}, {}));
    out.back().category = NodeCategory::Midi;

}

} // namespace rona::core
