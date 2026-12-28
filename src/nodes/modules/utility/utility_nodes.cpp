#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerUtilityNodeSpecs(std::vector<NodeTypeSpec>& out) {
    out.push_back(visualNode("output", "Output", {{"in", NodePortType::Texture}},
                             {{"out", NodePortType::Texture}}));
    // Clip-composition sink: accepts a video lane chain and an audio lane chain. The host
    // reads these two inputs as the clip outputs (unlike the single-texture `output` above).
    out.push_back(visualNode(
        "clip_output", "Clip Output",
        {{"video", NodePortType::Texture},
         {"audio", NodePortType::Audio},
         {"midi", NodePortType::Midi}},
        {}, {}));
    // Simple audio sum used when a clip has both media audio and a clip instrument lane.
    out.push_back(audioNode(
        "audio_mix", "Audio Mix",
        {{"a", NodePortType::Audio}, {"b", NodePortType::Audio}},
        {{"out", NodePortType::Audio}},
        {floatParam("a_gain", "A Gain", 0.0f, 2.0f, 1.0f),
         floatParam("b_gain", "B Gain", 0.0f, 2.0f, 1.0f)}));

    // --- Particle / point-cloud 3D pipeline (Sparks / SwarmMotion style) -------------
    // The ports travel as Texture bundles so the compiler keeps strict type checking and
    // bypass rewiring, while the renderer carries a `ParticleState` payload internally.

    out.push_back(audioNode(
        "timer", "Timer", {}, {{"out", NodePortType::Float}},
        {choiceParam("mode", "Mode", {"seconds", "beats", "pingpong"}, "seconds"),
         floatParam("speed", "Speed", -20.0f, 20.0f, 1.0f),
         floatParam("offset", "Offset", -1000.0f, 1000.0f, 0.0f),
         floatParam("length", "Loop Length (s)", 0.1f, 120.0f, 4.0f)}));

    out.push_back(audioNode(
        "math_op", "Math / Vector",
        {{"a", NodePortType::Float}, {"b", NodePortType::Float}},
        {{"out", NodePortType::Float}},
        {choiceParam("op", "Operation",
                     {"add", "subtract", "multiply", "divide", "pow", "min", "max", "sin",
                      "cos", "abs", "fract", "floor", "sqrt", "negate"},
                     "add"),
         floatParam("a", "A", -1000.0f, 1000.0f, 0.0f),
         floatParam("b", "B", -1000.0f, 1000.0f, 1.0f),
         floatParam("bias", "Bias", -100.0f, 100.0f, 0.0f),
         floatParam("scale", "Scale", -100.0f, 100.0f, 1.0f)}));

    out.push_back(audioNode(
        "envelope", "Envelope", {},
        {{"out", NodePortType::Float}},
        {floatParam("attack", "Attack", 0.001f, 2.0f, 0.01f),
         floatParam("decay", "Decay", 0.001f, 4.0f, 0.18f),
         floatParam("sustain", "Sustain", 0.0f, 1.0f, 0.65f),
         floatParam("release", "Release", 0.001f, 4.0f, 0.25f),
         floatParam("beats", "Beats/Trigger", 0.25f, 16.0f, 1.0f)}));

    out.push_back(audioNode(
        "lfo", "LFO", {},
        {{"out", NodePortType::Float}},
        {choiceParam("wave", "Wave", {"sine", "saw", "square"}, "sine"),
         floatParam("rate", "Rate", 0.05f, 20.0f, 0.5f),
         floatParam("depth", "Depth", 0.0f, 1.0f, 1.0f)}));

    // Animated 0..1 slider source: sweeps a target parameter across its range over time
    // (beats or seconds). `drive=direct` maps 0..1 onto the target parameter's full
    // [min,max] range; `modulate` keeps the additive around-base behaviour used by LFO.
    out.push_back(audioNode(
        "time_slider", "Time Slider", {},
        {{"out", NodePortType::Float}},
        {choiceParam("drive", "Drive Mode", {"direct", "modulate"}, "direct"),
         choiceParam("sync", "Timebase", {"beats", "seconds"}, "beats"),
         floatParam("beats", "Cycle (beats)", 0.25f, 64.0f, 4.0f),
         floatParam("seconds", "Cycle (s)", 0.05f, 120.0f, 4.0f),
         choiceParam("wave", "Curve", {"pingpong", "ramp", "sine", "square"}, "pingpong"),
         floatParam("phase", "Phase", 0.0f, 1.0f, 0.0f),
         floatParam("min", "Min", 0.0f, 1.0f, 0.0f),
         floatParam("max", "Max", 0.0f, 1.0f, 1.0f)}));

    // FFT follower/trigger reading the live audio engine's Low/Mid/High bands without
    // requiring an audio cable. `respond=trigger` emits a decaying pulse on threshold
    // crossings; `direct` follows the band level; `gate` is a binary threshold output.
    out.push_back(audioNode(
        "fft_audio", "FFT Audio", {},
        {{"out", NodePortType::Float}},
        {choiceParam("drive", "Drive Mode", {"direct", "modulate"}, "direct"),
         choiceParam("source", "Source", {"master", "clip"}, "master"),
         choiceParam("band", "Band", {"low", "mid", "high", "full"}, "low"),
         choiceParam("respond", "Response", {"direct", "trigger", "gate"}, "direct"),
         floatParam("gain", "Gain", 0.0f, 4.0f, 1.5f),
         floatParam("threshold", "Threshold", 0.0f, 1.0f, 0.25f),
         floatParam("attack", "Attack (s)", 0.001f, 1.0f, 0.02f),
         floatParam("decay", "Decay (s)", 0.01f, 4.0f, 0.25f)}));

    out.push_back(audioNode("audio_output", "Audio Output", {{"in", NodePortType::Audio}},
                            {{"out", NodePortType::Audio}},
                            {floatParam("gain", "Gain", 0.0f, 1.0f, 1.0f),
                             floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f)}));

    out.push_back(audioNode(
        "audio_analyze", "Audio Analyze",
        {{"in", NodePortType::Audio}},
        {{"out", NodePortType::Float}},
        {choiceParam("band", "Extracted Signal",
                     {"onset", "sub_bass", "mid", "high", "rms"}, "onset"),
         floatParam("sensitivity", "Sensitivity", 0.2f, 4.0f, 1.6f),
         floatParam("smoothing", "Release Smoothing", 0.0f, 0.98f, 0.65f)}));
    // Audio Loop is intentionally not exposed yet: it has no source/path input and no
    // runtime AudioOp implementation. Keeping it out of the palette avoids a node that
    // appears valid but silently produces no audio.

    out.push_back(visualNode(
        "frame", "Group Frame", {}, {},
        {textParam("title", "Title", "Group"),
         colorParam("color", "Color", "#3A7F6E"),
         textParam("comment", "Comment", "")}));

    // Nested Container COMP: owns a child NodeGraph in data["graph"], exposes dynamic
    // In/Out boundary ports from data["inputs"] / data["outputs"], and persists its bounds,
    // collapse state and flags like any other editor node.
    out.push_back(visualNode(
        "container", "Container", {}, {},
        {textParam("title", "Title", "Container"),
         colorParam("color", "Color", "#4DA3FF")}));

    // Refined picker taxonomy: sources vs FX, audio instruments vs audio FX, shared utility.
    auto assignCategory = [&out](NodeCategory category, std::initializer_list<const char*> types) {
        for (const char* type : types) {
            for (NodeTypeSpec& spec : out) {
                if (spec.type == type) {
                    spec.category = category;
                    break;
                }
            }
        }
    };
    assignCategory(NodeCategory::VisualEffect,
                   {"transform", "animation_transform", "blend", "bright_contrast", "colorize",
                    "fx_glitch", "trails", "kaleidoscope", "cloner", "audio_displace",
                    "color_map", "drop_shadow", "switcher"});
    assignCategory(NodeCategory::AudioInstrument,
                   {"oscillator", "audio_noise", "drum_player", "synth", "drum_synth",
                    "bassline_generator", "karplus_strong", "model_d", "metallic", "wavetable"});
    assignCategory(NodeCategory::AudioEffect,
                   {"filter", "gain", "granulator", "stutter", "reverb", "multitap_delay",
                    "pumper", "transient_shaper"});
    assignCategory(NodeCategory::Utility,
                   {"timer", "math_op", "envelope", "lfo", "time_slider", "fft_audio",
                    "audio_output", "audio_mix", "audio_analyze", "output", "frame",
                    "container"});

}

} // namespace rona::core
