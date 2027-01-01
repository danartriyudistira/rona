#include "rona/domain/platform_sources.h"
#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerVisualSourceNodeSpecs(std::vector<NodeTypeSpec>& out) {
    // Unified fill module: one node can render a solid color, a linear gradient or a
    // checkerboard. Legacy solid/gradient/checker nodes stay loadable (hidden from the
    // palette) so old projects keep rendering unchanged.
    out.push_back(visualNode(
        "color_field", "Solid / Gradient / Checker", {},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Mode", {"solid", "gradient", "checker"}, "solid"),
         colorParam("color", "Color", "#80FFD2"),
         colorParam("color_a", "Color A", "#101314"),
         colorParam("color_b", "Color B", "#80FFD2"),
         floatParam("angle", "Angle", 0.0f, 360.0f, 0.0f),
         floatParam("cells", "Cells", 2.0f, 64.0f, 8.0f),
         floatParam("offset", "Offset", 0.0f, 1.0f, 0.0f),
         floatParam("speed", "Scroll", 0.0f, 4.0f, 0.0f)}));
    out.push_back(visualNode("solid", "Solid", {},
                             {{"out", NodePortType::Texture}},
                             {colorParam("color", "Color", "#80FFD2")}));
    out.back().hidden = true;

    // AV node-composition sources: one video lane and/or one audio lane, wired into
    // ClipOutput and sharing the clip transport owned by the host runtime.
    out.push_back(visualNode(
        "media.video", "Media Video", {{"timeline", NodePortType::Timeline}},
        {{"out", NodePortType::Texture}},
        {textParam("asset", "Asset", ""),
         floatParam("in_point", "Trim In (s)", -1.0f, 600.0f, -1.0f),
         floatParam("out_point", "Trim Out (s)", -1.0f, 600.0f, -1.0f),
         floatParam("cue_point", "Cue (s)", -1.0f, 600.0f, -1.0f),
         choiceParam("play_mode", "Play Mode",
                     {"loop", "bounce", "random", "once_clear", "once_hold"}, "loop"),
         choiceParam("direction", "Direction",
                     {"forward", "reverse", "pause", "random_direction"}, "forward"),
         choiceParam("transport_mode", "Transport", {"timeline", "bpm", "manual"},
                     "timeline"),
         floatParam("speed", "Speed", 0.01f,2.0f,1.0f),
         floatParam("bpm_multiplier", "BPM Multiplier", 0.0f, 2.0f, 1.0f),
         floatParam("beat_loop", "Beat Loop", 0.0f, 5.0f, 0.0f),
         floatParam("beats", "Beats", 0.25f, 64.0f, 4.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("pitch", "Pitch", 0.25f, 4.0f, 1.0f),
         floatParam("stretch_mode", "Stretch Mode", 0.0f, 2.0f, 0.0f),
         floatParam("av_offset_ms", "A/V Offset (ms)", -200.0f, 200.0f, 0.0f),
         floatParam("offset_seconds", "Lane Offset (s)", 0.0f, 600.0f, 0.0f)}));

    out.push_back(audioNode(
        "media.audio", "Media Audio", {},
        {{"out", NodePortType::Audio}, {"timeline", NodePortType::Timeline}},
        {textParam("asset", "Asset", ""),
         floatParam("in_point", "Trim In (s)", -1.0f, 600.0f, -1.0f),
         floatParam("out_point", "Trim Out (s)", -1.0f, 600.0f, -1.0f),
         floatParam("cue_point", "Cue (s)", -1.0f, 600.0f, -1.0f),
         choiceParam("play_mode", "Play Mode",
                     {"loop", "bounce", "random", "once_clear", "once_hold"}, "loop"),
         choiceParam("direction", "Direction",
                     {"forward", "reverse", "pause", "random_direction"}, "forward"),
         choiceParam("transport_mode", "Transport", {"timeline", "bpm", "manual"},
                     "timeline"),
         floatParam("speed", "Speed", 0.01f, 2.0f, 1.0f),
         floatParam("bpm_multiplier", "BPM Multiplier", 0.0f, 2.0f, 1.0f),
         floatParam("beat_loop", "Beat Loop", 0.0f, 5.0f, 0.0f),
         floatParam("beats", "Beats", 0.25f, 64.0f, 4.0f),
         floatParam("volume_db", "Volume (dB)", -60.0f, 12.0f, 0.0f),
         floatParam("sample_gain_db", "Audio Gain (dB)", -60.0f, 24.0f, 0.0f),
         floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f),
         floatParam("pitch", "Pitch", 0.25f, 4.0f, 1.0f),
         floatParam("stretch_mode", "Stretch Mode", 0.0f, 2.0f, 0.0f),
         floatParam("av_offset_ms", "A/V Offset (ms)", -200.0f, 200.0f, 0.0f),
         floatParam("offset_seconds", "Lane Offset (s)", 0.0f, 600.0f, 0.0f),
         boolParam("muted", "Muted", false)}));

    // Node-backed media clip wrapper: authored by RONA's "Convert to Node" bridge (legacy
    // single-wrapper graphs stay loadable; new conversions use media.video + media.audio).
    // Trimming, loop, tempo and orientation live as node parameters; the host executes
    // the media runtime behind this node while the graph can be edited in the Node Editor.
    out.push_back(visualNode(
        "media_clip", "Media Clip", {}, {{"out", NodePortType::Texture}},
        {textParam("asset", "Asset", ""),
         floatParam("in_point", "Trim In (s)", -1.0f, 600.0f, -1.0f),
         floatParam("out_point", "Trim Out (s)", -1.0f, 600.0f, -1.0f),
         floatParam("cue_point", "Cue (s)", -1.0f, 600.0f, -1.0f),
         choiceParam("play_mode", "Play Mode",
                     {"loop", "bounce", "random", "once_clear", "once_hold"}, "loop"),
         choiceParam("direction", "Direction",
                     {"forward", "reverse", "pause", "random_direction"}, "forward"),
         choiceParam("transport_mode", "Transport", {"timeline", "bpm", "manual"},
                     "timeline"),
         floatParam("speed", "Speed", 0.01f, 2.0f, 1.0f),
         floatParam("bpm_multiplier", "BPM Multiplier", 0.0f, 2.0f, 1.0f),
         floatParam("beat_loop", "Beat Loop", 0.0f, 5.0f, 0.0f),
         floatParam("beats", "Beats", 0.25f, 64.0f, 4.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("volume_db", "Volume (dB)", -60.0f, 12.0f, 0.0f),
         floatParam("sample_gain_db", "Audio Gain (dB)", -60.0f, 24.0f, 0.0f),
         floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f),
         floatParam("pitch", "Pitch", 0.25f, 4.0f, 1.0f),
         floatParam("stretch_mode", "Stretch Mode", 0.0f, 2.0f, 0.0f),
         floatParam("av_offset_ms", "A/V Offset (ms)", -200.0f, 200.0f, 0.0f)}));

    out.push_back(visualNode(
        "gradient", "Gradient", {},
        {{"out", NodePortType::Texture}},
        {colorParam("color_a", "Color A", "#101314"), colorParam("color_b", "Color B", "#80FFD2"),
         floatParam("angle", "Angle", 0.0f, 360.0f, 0.0f)}));
    out.back().hidden = true;

    out.push_back(visualNode(
        "noise", "Noise", {},
        {{"out", NodePortType::Texture}},
        {colorParam("tint", "Tint", "#FFFFFF"), floatParam("scale", "Scale", 0.2f, 8.0f, 1.0f),
         floatParam("speed", "Speed", 0.0f, 4.0f, 0.2f)}));

    out.push_back(visualNode(
        "shape", "Shape", {},
        {{"out", NodePortType::Texture}},
        {choiceParam("shape", "Shape", {"circle", "rect"}, "circle"),
         colorParam("color", "Color", "#80FFD2"), floatParam("size", "Size", 0.02f, 1.0f, 0.5f)}));

    out.push_back(visualNode(
        "image", "Image", {}, {{"out", NodePortType::Texture}},
        {choiceParam("fit", "Fit", {"cover", "contain", "stretch"}, "cover")}));

    out.push_back(visualNode(
        "svg", "SVG", {}, {{"out", NodePortType::Texture}},
        {choiceParam("fit", "Fit", {"cover", "contain", "stretch"}, "contain"),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f)}));

    out.push_back(visualNode(
        "particle_morph", "Particle Morph",
        {{"a", NodePortType::Texture}, {"b", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("particles", "Particles", 500.0f, 30000.0f, 5000.0f),
         floatParam("size", "Grain size", 0.6f, 9.0f, 2.2f),
         floatParam("blow", "Blow strength", 0.0f, 100.0f, 80.0f),
         floatParam("kick", "Kick speed", 0.0f, 100.0f, 99.0f),
         floatParam("gather", "Gather speed", 0.0f, 100.0f, 33.0f),
         floatParam("depth", "Depth", 0.0f, 100.0f, 80.0f),
         floatParam("angle", "Line angle", 0.0f, 360.0f, 99.0f),
         choiceParam("travel", "Travel", {"nearest", "new_place"}, "nearest"),
         floatParam("speed", "Cycle speed", 0.02f, 1.0f, 0.16f),
         floatParam("glow", "Glow", 0.0f, 1.0f, 0.45f),
         boolParam("trackers", "Trackers", true),
         boolParam("hairline", "Hairline", true),
         boolParam("planes", "Planes", true),
         boolParam("lines", "Lines", true),
         boolParam("ruler", "Ruler", false),
         choiceParam("density", "Tracker density", {"sparse", "dense"}, "dense"),
         colorParam("tint", "Tint", "#FFFFFF"),
         colorParam("backdrop", "Backdrop", "#000000"),
         floatParam("backdrop_opacity", "Backdrop alpha", 0.0f, 1.0f, 0.0f),
         floatParam("seed", "Seed", 0.0f, 99.0f, 7.0f)}));
    out.back().hidden = true; // hidden while the particle renderer is rebuilt



    out.push_back(visualNode(
        "hypercube", "Hyper Cube", {}, {{"out", NodePortType::Texture}},
        {floatParam("rot3d_x", "3D X", -360.0f, 360.0f, 190.0f),
         floatParam("rot3d_y", "3D Y", -360.0f, 360.0f, -70.0f),
         floatParam("rot3d_z", "3D Z", -360.0f, 360.0f, 160.0f),
         floatParam("hyper_x", "Hyper X", 0.0f, 720.0f, 180.0f),
         floatParam("hyper_y", "Hyper Y", 0.0f, 720.0f, 490.0f),
         floatParam("hyper_z", "Hyper Z", 0.0f, 720.0f, 120.0f),
         floatParam("speed", "Speed", 0.0f, 4.0f, 1.0f),
         floatParam("distance", "Distance", 1.0f, 12.0f, 4.2f),
         floatParam("scale", "Scale", 10.0f, 200.0f, 100.0f),
         floatParam("line_width", "Line width", 0.2f, 8.0f, 2.0f),
         floatParam("face_alpha", "Face alpha", 0.0f, 1.0f, 0.73f),
         floatParam("glow", "Glow", 0.0f, 1.0f, 0.45f),
         boolParam("edges", "Edges", true),
         boolParam("faces", "Faces", true),
         boolParam("dots", "Vertex dots", false),
         boolParam("bpm_sync", "BPM sync", false),
         colorParam("color", "Color", "#5DFF00"),
         colorParam("backdrop", "Backdrop", "#000000"),
         floatParam("backdrop_opacity", "Backdrop alpha", 0.0f, 1.0f, 0.0f)}));

    out.push_back(visualNode(
        "text", "Text", {}, {{"out", NodePortType::Texture}},
        {textParam("text", "Text", "RONA"),
         textParam("font", "Font", rona::platform_sources::kDefaultUiFont),
         floatParam("size", "Size", 10.0f, 400.0f, 140.0f),
         floatParam("weight", "Weight", 100.0f, 900.0f, 700.0f),
         floatParam("tracking", "Tracking", -50.0f, 200.0f, 0.0f),
         floatParam("leading", "Leading", 0.6f, 2.0f, 1.05f),
         choiceParam("align", "Align", {"left", "center", "right"}, "center"),
         colorParam("fill", "Fill", "#FFFFFF"),
         choiceParam("motion", "Motion",
                     {"none", "stagger", "typewriter", "wave", "jitter", "marquee", "flip",
                      "orbit"},
                     "none"),
         floatParam("speed", "Speed", 0.05f, 3.0f, 0.6f),
         floatParam("stagger", "Stagger", 0.0f, 1.0f, 0.35f),
         floatParam("amount", "Amount", 0.0f, 100.0f, 40.0f),
         boolParam("bpm_sync", "BPM sync", false)}));

    out.push_back(visualNode(
        "checker", "Checker", {}, {{"out", NodePortType::Texture}},
        {colorParam("color_a", "Color A", "#0E1012"),
         colorParam("color_b", "Color B", "#80FFD2"),
         floatParam("cells", "Cells", 2.0f, 64.0f, 8.0f),
         floatParam("offset", "Offset", 0.0f, 1.0f, 0.0f),
         floatParam("speed", "Scroll", 0.0f, 4.0f, 0.0f)}));
    out.back().hidden = true;

    out.push_back(visualNode(
        "testcard", "Test Card", {}, {{"out", NodePortType::Texture}},
        {colorParam("line", "Line", "#80FFD2"),
         colorParam("background", "Background", "#0A0B0C"),
         boolParam("bars", "Color bars", true),
         boolParam("grid", "Grid", true),
         boolParam("circles", "Circles", true)}));

    out.push_back(visualNode(
        "pattern", "Pattern", {}, {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Mode", {"lines", "rings", "spiral"}, "lines"),
         colorParam("color", "Color", "#80FFD2"),
         colorParam("background", "Background", "#000000"),
         floatParam("backdrop_opacity", "Backdrop alpha", 0.0f, 1.0f, 0.0f),
         floatParam("count", "Count", 1.0f, 96.0f, 18.0f),
         floatParam("thickness", "Thickness", 0.002f, 0.12f, 0.02f),
         floatParam("angle", "Angle", 0.0f, 360.0f, 45.0f),
         floatParam("speed", "Rotation", 0.0f, 2.0f, 0.05f),
         floatParam("spacing", "Spacing", 0.005f, 0.5f, 0.08f)}));

    out.push_back(visualNode(
        "strobe", "Strobe", {}, {{"out", NodePortType::Texture}},
        {colorParam("color", "Color", "#FFFFFF"),
         colorParam("background", "Background", "#000000"),
         floatParam("division", "Beats per flash", 1.0f, 16.0f, 1.0f),
         floatParam("duty", "Duty", 0.05f, 0.95f, 0.25f),
         floatParam("fade", "Softness", 0.0f, 1.0f, 0.15f),
         boolParam("invert", "Invert", false),
         floatParam("background_opacity", "Background Alpha", 0.0f, 1.0f, 1.0f)}));

    // Native real-time spectrum analyzer inspired by the audioMotion-analyzer feature set
    // (octave/log bands, dB scale, smoothing, peak hold, LED bars, mirror, radial, gradients).
    // Implemented natively on RONA's PFFFT + lock-free master audio tap: no browser/CEF,
    // no JavaScript runtime and no per-frame allocations on the audio thread.
    out.push_back(visualNode(
        "audio_analyzer", "Audio Analyzer",
        {},
        {{"out", NodePortType::Texture}, {"frequency", NodePortType::Float}},
        {choiceParam("style", "Analyzer Style", {"bars", "octave", "line", "radial"}, "bars"),
         choiceParam("output_band", "Frequency Output",
                     {"low", "low_mid", "mid", "high", "level"}, "low"),
         floatParam("bands", "Band Count", 8.0f, 96.0f, 48.0f),
         floatParam("min_freq", "Min Frequency (Hz)", 20.0f, 1000.0f, 20.0f),
         floatParam("max_freq", "Max Frequency (Hz)", 1000.0f, 22000.0f, 20000.0f),
         floatParam("min_db", "Min dB", -110.0f, -40.0f, -85.0f),
         floatParam("max_db", "Max dB", -50.0f, 0.0f, -25.0f),
         floatParam("sensitivity", "Sensitivity", 0.25f, 4.0f, 1.0f),
         floatParam("smoothing", "Smoothing", 0.0f, 0.95f, 0.72f),
         boolParam("peaks", "Peak Hold", true),
         boolParam("led", "LED Bars", false),
         choiceParam("mirror", "Mirror", {"none", "center", "right"}, "none"),
         choiceParam("gradient", "Gradient",
                     {"prism", "classic", "orangered", "rainbow", "steelblue", "custom"},
                     "prism"),
         colorParam("color_a", "Custom Low Color", "#FF2E93"),
         colorParam("color_b", "Custom High Color", "#80FFD2"),
         colorParam("background", "Background", "#07090B"),
         floatParam("background_opacity", "Background Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("bar_gap", "Bar Gap", 0.0f, 0.6f, 0.12f),
         floatParam("line_width", "Line Width", 0.5f, 8.0f, 2.0f)}));

    out.push_back(visualNode(
        "audio_ribbon", "Audio Ribbon / Lissajous",
        {{"audio", NodePortType::Audio},
         {"amp", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Render Mode", {"ribbon_3d", "lissajous_xy", "harmonic_waves"},
                     "ribbon_3d"),
         colorParam("color_a", "Primary Color", "#80FFD2"),
         colorParam("color_b", "Secondary Color", "#B18CFF"),
         floatParam("layers", "Ribbon Layers", 1.0f, 12.0f, 5.0f),
         floatParam("amp", "Amplitude / Spread", 0.1f, 3.0f, 1.0f),
         floatParam("thickness", "Line Width", 0.5f, 8.0f, 2.2f),
         floatParam("speed", "Phase Speed", 0.0f, 4.0f, 1.0f),
         floatParam("glow", "Neon Glow", 0.0f, 1.0f, 0.55f),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f),
         colorParam("background", "Background", "#08090C")}));
    out.back().hidden = true; // heavy audio-ribbon visual is hidden while it is rebuilt

    out.push_back(visualNode(
        "reaction_diffusion", "Reaction Diffusion",
        {{"feed", NodePortType::Float},
         {"kill", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("preset", "Pattern Regime",
                     {"coral_maze", "mitosis_cells", "worms_stripes", "pulsing_solitons"},
                     "coral_maze"),
         colorParam("color_a", "Cell Color", "#80FFD2"),
         colorParam("color_b", "Substrate Color", "#101318"),
         floatParam("feed", "Feed Rate (F)", 0.01f, 0.10f, 0.055f),
         floatParam("kill", "Kill Rate (k)", 0.03f, 0.08f, 0.062f),
         floatParam("scale", "Cellular Scale", 0.5f, 6.0f, 2.2f),
         floatParam("speed", "Growth Speed", 0.0f, 4.0f, 1.0f),
         floatParam("sharpness", "Edge Sharpness", 0.1f, 1.0f, 0.65f),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f)}));

    out.push_back(visualNode(
        "voronoi", "Voronoi / Plexus Network",
        {{"pulse", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Topology Mode",
                     {"plexus_voronoi", "voronoi_cells", "plexus_only", "delaunay_mesh"},
                     "plexus_voronoi"),
         colorParam("color", "Line / Cell Color", "#80FFD2"),
         colorParam("accent", "Node Accent Color", "#FF9F0A"),
         floatParam("points", "Seed Points", 6.0f, 64.0f, 24.0f),
         floatParam("reach", "Plexus Reach", 0.08f, 0.65f, 0.28f),
         floatParam("pulse", "Beat Expansion", 0.0f, 1.0f, 0.25f),
         floatParam("speed", "Drift Speed", 0.0f, 3.0f, 0.65f),
         floatParam("line_width", "Line Width", 0.5f, 6.0f, 1.6f),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f),
         colorParam("background", "Background", "#08090C")}));

    out.push_back(visualNode(
        "parametric_3d", "Parametric 3D (Torus Knot / Ocean)",
        {{"morph", NodePortType::Float},
         {"scale", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("shape", "3D Geometry",
                     {"torus_knot", "gerstner_ocean", "mobius_strip", "supershape_3d"},
                     "torus_knot"),
         floatParam("p_wind", "Winding P / Freq X", 1.0f, 9.0f, 3.0f),
         floatParam("q_wind", "Winding Q / Freq Z", 1.0f, 11.0f, 5.0f),
         floatParam("morph", "Morph / Wave Height", 0.0f, 1.0f, 0.45f),
         floatParam("rot_x", "Tilt X (deg)", -180.0f, 180.0f, 35.0f),
         floatParam("rot_y", "Turn Y (deg)", -180.0f, 180.0f, 25.0f),
         floatParam("speed", "Spin / Wave Speed", 0.0f, 3.0f, 0.8f),
         floatParam("scale", "Scale (%)", 20.0f, 200.0f, 100.0f),
         floatParam("line_width", "Wireframe Width", 0.5f, 6.0f, 1.8f),
         colorParam("color", "Primary Wire Color", "#80FFD2"),
         colorParam("secondary_color", "Depth Color", "#B18CFF"),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f),
         colorParam("background", "Background", "#08090C")}));

    out.push_back(visualNode(
        "lsystem", "L-System Fractal & Superformula",
        {{"growth", NodePortType::Float},
         {"angle", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Generative Rule",
                     {"fractal_tree", "lightning_arc", "crystal_snowflake",
                      "gielis_supershape"},
                     "fractal_tree"),
         floatParam("iterations", "Recursion Depth / Lobes", 1.0f, 7.0f, 5.0f),
         floatParam("angle", "Branch Angle / N1", 5.0f, 120.0f, 28.0f),
         floatParam("growth", "Growth / Morph", 0.1f, 1.5f, 0.85f),
         floatParam("symmetry", "Radial Symmetry", 1.0f, 12.0f, 4.0f),
         floatParam("speed", "Wind / Morph Speed", 0.0f, 3.0f, 0.65f),
         floatParam("line_width", "Stroke Width", 0.5f, 6.0f, 1.8f),
         colorParam("color", "Trunk / Core Color", "#80FFD2"),
         colorParam("tip_color", "Branch Tip Color", "#FF9F0A"),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f),
         colorParam("background", "Background", "#08090C")}));

    out.push_back(visualNode(
        "metaballs", "Metaballs / Liquid Blobs",
        {{"pulse", NodePortType::Float},
         {"spread", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("style", "Material / Style",
                     {"classic", "liquid_chrome", "ink_splatter", "chrome_splatter"},
                     "classic"),
         floatParam("blobs", "Blob Count", 2.0f, 14.0f, 7.0f),
         floatParam("radius", "Blob Radius", 0.1f, 1.0f, 0.45f),
         floatParam("threshold", "Isosurface Threshold", 0.2f, 0.9f, 0.52f),
         floatParam("spread", "Orbit Spread", 0.1f, 1.0f, 0.55f),
         floatParam("pulse", "Beat Pulse", 0.0f, 1.0f, 0.30f),
         floatParam("speed", "Flow Speed", 0.0f, 3.0f, 0.85f),
         boolParam("outline_only", "Contour Rings Only", false),
         colorParam("color_a", "Core Color", "#80FFD2"),
         colorParam("color_b", "Rim Color", "#B18CFF"),
         colorParam("accent", "Chrome Accent", "#FFE600"),
         colorParam("splat_color", "Ink Splatter Color", "#FF2E93"),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f)}));

    out.push_back(visualNode(
        "pop_pattern", "Pop Pattern",
        {{"color_a_tex", NodePortType::Texture},
         {"color_b_tex", NodePortType::Texture},
         {"color_c_tex", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Pattern Mode",
                     {"comic_sunburst", "seigaiha_waves", "hazard_stripes",
                      "radial_city_bokeh", "warped_op_grid"},
                     "comic_sunburst"),
         choiceParam("color_a_mode", "Primary Source", {"solid", "texture"}, "solid"),
         colorParam("color_a", "Primary Color", "#FFE600"),
         choiceParam("color_b_mode", "Secondary Source", {"solid", "texture"}, "solid"),
         colorParam("color_b", "Secondary Color", "#FF2E93"),
         choiceParam("color_c_mode", "Accent Source", {"solid", "texture"}, "solid"),
         colorParam("color_c", "Accent Color", "#2B6BFF"),
         colorParam("ink_color", "Ink Color", "#0A0A0C"),
         colorParam("background", "Background", "#0A0A0C"),
         floatParam("density", "Density / Rays", 2.0f, 48.0f, 18.0f),
         floatParam("speed", "Animation Speed", 0.0f, 4.0f, 0.25f),
         floatParam("angle", "Angle", 0.0f, 360.0f, 0.0f),
         floatParam("warp", "Warp / Distortion", 0.0f, 1.0f, 0.35f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 1.0f)}));
    out.push_back(visualNode(
        "sticker_cutout", "Sticker Cutout",
        {{"color_a_tex", NodePortType::Texture}, {"color_b_tex", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Layout Mode", {"grid", "random", "aligned"}, "grid"),
         colorParam("color_a", "Sticker Fill", "#FFE600"),
         colorParam("color_b", "Sticker Border", "#B18CFF"),
         colorParam("background", "Backdrop", "#0A0A0C"),
         colorParam("ink", "Ink / Edge Highlight", "#0A0A0C"),
         floatParam("spacing", "Spacing Between Stickers", 10.0f, 100.0f, 20.0f),
         floatParam("size", "Sticker Size", 20.0f, 200.0f, 30.0f),
         floatParam("variation", "Size Variation %", 0.0f, 60.0f, 0.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f)}));
    out.push_back(visualNode(
        "collage_patchwork", "Collage Patchwork",
        {{"color_a_tex", NodePortType::Texture}, {"color_b_tex", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Arrangement", {"grid", "random", "brick", "organic"}, "grid"),
         colorParam("color_a", "Patch Fill", "#80FFD2"),
         colorParam("color_b", "Patch Border", "#B18CFF"),
         colorParam("background", "Backdrop", "#0A0A0C"),
         colorParam("ink", "Seam Highlight", "#0A0A0C"),
         floatParam("gridSize", "Patch Size", 20.0f, 200.0f, 40.0f),
         floatParam("variation", "Size Variation %", 0.0f, 50.0f, 15.0f),
         floatParam("rotation", "Overall Rotation (°)", 0.0f, 360.0f, 0.0f),
         floatParam("spacing", "Patch Spacing", 1.0f, 30.0f, 5.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f)}));
    out.push_back(visualNode(
        "diagram_hud", "Diagram HUD",
        {},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Display Mode", {"resolution", "colour_swatch", "frame_info"}, "resolution"),
         floatParam("width", "Canvas Width", 64.0f, 1920.0f, 192.0f),
         floatParam("height", "Canvas Height", 64.0f, 1080.0f, 192.0f),
         floatParam("fontSize", "Font Size", 8.0f, 100.0f, 18.0f),
         floatParam("padding", "Padding", 4.0f, 100.0f, 12.0f),
         boolParam("showResolution", "Show Resolution", true),
         boolParam("showAspect", "Show Aspect Ratio", true),
         boolParam("showFPS", "Show FPS", false),
         boolParam("showNodeCount", "Show Node Count", false)}));

}

} // namespace rona::core
