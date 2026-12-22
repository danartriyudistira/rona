#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerAudioFxNodeSpecs(std::vector<NodeTypeSpec>& out) {
    out.push_back(audioNode(
        "filter", "Filter", {{"in", NodePortType::Audio}, {"cutoff", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {floatParam("cutoff", "Cutoff", 40.0f, 12000.0f, 1400.0f)}));

    out.push_back(audioNode(
        "gain", "Gain / Pan", {{"in", NodePortType::Audio}, {"gain", NodePortType::Float},
                               {"pan", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {floatParam("gain", "Gain", 0.0f, 1.0f, 1.0f),
         floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f)}));

    out.push_back(audioNode(
        "granulator", "Live Granulator",
        {{"in", NodePortType::Audio},
         {"speed_mod", NodePortType::Float},
         {"length_mod", NodePortType::Float},
         {"pos_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {floatParam("grain_length", "Grain Length (ms)", 10.0f, 400.0f, 65.0f),
         floatParam("overlap", "Grain Overlap", 1.0f, 16.0f, 8.0f),
         floatParam("speed", "Grain Speed", -2.0f, 3.0f, 1.0f),
         floatParam("pos_rnd", "Pos Randomize (ms)", 0.0f, 500.0f, 25.0f),
         floatParam("speed_rnd", "Speed Randomize", 0.0f, 1.0f, 0.04f),
         floatParam("spacing_rnd", "Spacing Randomize", 0.0f, 1.0f, 0.35f),
         boolParam("octaves", "Octave / Fifth Shimmer", false),
         floatParam("width", "Stereo Width", 0.0f, 1.0f, 0.85f),
         boolParam("freeze", "Freeze Buffer", false),
         floatParam("wet", "Dry / Wet Mix", 0.0f, 1.0f, 0.75f)}));

    out.push_back(audioNode(
        "stutter", "Beat Stutter",
        {{"in", NodePortType::Audio},
         {"trigger", NodePortType::Float},
         {"speed_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("interval", "Stutter Grid",
                     {"4n", "8n", "8nt", "16n", "16nt", "32n", "64n", "free"}, "16n"),
         boolParam("engage", "Engage (Manual Hold)", false),
         boolParam("auto_stutter", "Auto Beat Stutter", true),
         floatParam("chance", "Auto Chance", 0.0f, 1.0f, 0.35f),
         floatParam("speed_start", "Speed Start (-=Rev)", -2.0f, 2.0f, 1.0f),
         floatParam("speed_end", "Speed End (Dive/Rise)", -2.0f, 2.0f, 1.0f),
         boolParam("fade", "Fade Each Repeat", false),
         floatParam("free_ms", "Free Length (ms)", 10.0f, 500.0f, 75.0f),
         floatParam("wet", "Wet Blend", 0.0f, 1.0f, 1.0f)}));

    out.push_back(audioNode(
        "reverb", "Freeverb Stereo",
        {{"in", NodePortType::Audio},
         {"room_mod", NodePortType::Float},
         {"wet_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {floatParam("room_size", "Room Size", 0.1f, 1.0f, 0.75f),
         floatParam("damp", "Damping (%)", 0.0f, 100.0f, 40.0f),
         floatParam("width", "Stereo Width (%)", 0.0f, 100.0f, 85.0f),
         floatParam("wet", "Wet Level", 0.0f, 1.0f, 0.35f),
         floatParam("dry", "Dry Level", 0.0f, 1.0f, 0.85f),
         boolParam("freeze", "Freeze Tail", false)}));

    out.push_back(audioNode(
        "multitap_delay", "Multitap Delay",
        {{"in", NodePortType::Audio},
         {"time_mod", NodePortType::Float},
         {"feedback_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {choiceParam("sync_mode", "Timing Mode", {"bpm_sync", "free_ms"}, "bpm_sync"),
         choiceParam("interval", "Tap Division", {"4n", "8n", "8nt", "16n", "16nt"}, "8n"),
         floatParam("delay_ms", "Free Delay (ms)", 20.0f, 2000.0f, 375.0f),
         floatParam("taps", "Active Taps", 1.0f, 4.0f, 4.0f),
         floatParam("feedback", "Feedback", 0.0f, 0.93f, 0.48f),
         floatParam("damp_hz", "Feedback Damp (Hz)", 400.0f, 12000.0f, 4200.0f),
         floatParam("spread", "Ping-Pong Spread", 0.0f, 1.0f, 0.75f),
         floatParam("wet", "Wet Level", 0.0f, 1.0f, 0.45f),
         floatParam("dry", "Dry Level", 0.0f, 1.0f, 0.90f)}));

    out.push_back(audioNode(
        "pumper", "Sidechain Pumper",
        {{"in", NodePortType::Audio},
         {"amount_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("interval", "Pump Interval", {"1n", "2n", "4n", "8n", "16n", "32n"}, "4n"),
         floatParam("amount", "Duck Amount", 0.0f, 1.0f, 0.80f),
         floatParam("length", "Recovery Length", 0.05f, 0.95f, 0.45f),
         floatParam("attack", "Duck Attack", 0.005f, 0.45f, 0.05f),
         floatParam("curve", "Recovery Curve", -1.0f, 1.0f, -0.45f)}));

    out.push_back(audioNode(
        "transient_shaper", "Transient Shaper",
        {{"in", NodePortType::Audio},
         {"attack_mod", NodePortType::Float},
         {"sustain_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {floatParam("attack", "Attack Punch (-/+)", -1.0f, 1.0f, 0.45f),
         floatParam("sustain", "Sustain Tail (-/+)", -1.0f, 1.0f, 0.15f),
         floatParam("speed", "Detector Speed", 0.2f, 3.0f, 1.0f),
         boolParam("clip_guard", "Soft Clip Guard", true),
         floatParam("gain", "Output Gain", 0.0f, 2.0f, 1.0f)}));

}

} // namespace rona::core
