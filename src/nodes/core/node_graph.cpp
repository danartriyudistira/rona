#include "nodes/core/node_graph.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <queue>
#include <sstream>
#include <unordered_set>

namespace rona::core {
namespace {

NodeParamSpec floatParam(const char* key, const char* label, float minimum, float maximum,
                         float value) {
    NodeParamSpec p;
    p.key = key;
    p.label = label;
    p.type = NodeParamSpec::Type::Float;
    p.minimum = minimum;
    p.maximum = maximum;
    p.default_value = value;
    return p;
}

NodeParamSpec boolParam(const char* key, const char* label, bool value) {
    NodeParamSpec p;
    p.key = key;
    p.label = label;
    p.type = NodeParamSpec::Type::Bool;
    p.default_bool = value;
    return p;
}

NodeParamSpec textParam(const char* key, const char* label, const char* value) {
    NodeParamSpec p;
    p.key = key;
    p.label = label;
    p.type = NodeParamSpec::Type::Text;
    p.default_text = value;
    return p;
}

NodeParamSpec colorParam(const char* key, const char* label, const char* value) {
    NodeParamSpec p;
    p.key = key;
    p.label = label;
    p.type = NodeParamSpec::Type::Color;
    p.default_text = value;
    return p;
}

NodeParamSpec choiceParam(const char* key, const char* label, std::vector<std::string> choices,
                          const char* value) {
    NodeParamSpec p;
    p.key = key;
    p.label = label;
    p.type = NodeParamSpec::Type::Choice;
    p.choices = std::move(choices);
    p.default_text = value;
    return p;
}

NodeTypeSpec visualNode(std::string type, std::string label,
                        std::vector<NodePortSpec> inputs,
                        std::vector<NodePortSpec> outputs = {{"out", NodePortType::Texture}},
                        std::vector<NodeParamSpec> params = {}) {
    for (const NodeParamSpec& p : params) {
        if (p.type != NodeParamSpec::Type::Float) continue;
        bool alreadyPresent = false;
        for (const NodePortSpec& port : inputs) {
            if (port.name == p.key) {
                alreadyPresent = true;
                break;
            }
        }
        if (!alreadyPresent) inputs.push_back(NodePortSpec{p.key, NodePortType::Float});
    }
    NodeTypeSpec spec;
    spec.type = std::move(type);
    spec.label = std::move(label);
    spec.domain = NodeDomain::Visual;
    spec.category = NodeCategory::VisualSource;
    spec.inputs = std::move(inputs);
    spec.outputs = std::move(outputs);
    spec.params = std::move(params);
    return spec;
}

NodeTypeSpec audioNode(std::string type, std::string label,
                       std::vector<NodePortSpec> inputs,
                       std::vector<NodePortSpec> outputs = {{"out", NodePortType::Audio}},
                       std::vector<NodeParamSpec> params = {}) {
    NodeTypeSpec spec;
    spec.type = std::move(type);
    spec.label = std::move(label);
    spec.domain = NodeDomain::Audio;
    spec.category = NodeCategory::AudioEffect;
    spec.inputs = std::move(inputs);
    spec.outputs = std::move(outputs);
    spec.params = std::move(params);
    return spec;
}

std::vector<NodeTypeSpec> buildNodeTypes() {
    std::vector<NodeTypeSpec> out;

    out.push_back(visualNode("solid", "Solid", {},
                             {{"out", NodePortType::Texture}},
                             {colorParam("color", "Color", "#80FFD2")}));
    out.push_back(visualNode(
        "gradient", "Gradient", {},
        {{"out", NodePortType::Texture}},
        {colorParam("color_a", "Color A", "#101314"), colorParam("color_b", "Color B", "#80FFD2"),
         floatParam("angle", "Angle", 0.0f, 360.0f, 0.0f)}));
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
        "transform", "Transform", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("pos_x", "Position X", -100.0f, 100.0f, 0.0f),
         floatParam("pos_y", "Position Y", -100.0f, 100.0f, 0.0f),
         floatParam("scale", "Scale", 0.0f, 400.0f, 100.0f),
         floatParam("rotation", "Rotation", -180.0f, 180.0f, 0.0f)}));
    out.push_back(visualNode(
        "animation_transform", "Animation Transform", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("pos_x", "Position X", -100.0f, 100.0f, 0.0f),
         floatParam("pos_y", "Position Y", -100.0f, 100.0f, 0.0f),
         floatParam("scale", "Scale", 0.0f, 400.0f, 100.0f),
         floatParam("rotation", "Rotation", -180.0f, 180.0f, 0.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f)}));
    out.push_back(visualNode(
        "blend", "Blend",
        {{"a", NodePortType::Texture}, {"b", NodePortType::Texture},
         {"mask", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Mode", {"normal", "add", "screen", "multiply"}, "normal"),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         choiceParam("mask_scope", "Mask Scope", {"output", "blend"}, "output"),
         choiceParam("mask_shape", "Mask Shape", {"none", "circle", "rect", "linear"}, "none"),
         floatParam("mask_x", "Mask X", -100.0f, 100.0f, 0.0f),
         floatParam("mask_y", "Mask Y", -100.0f, 100.0f, 0.0f),
         floatParam("mask_size", "Mask Size", 0.0f, 200.0f, 50.0f),
         floatParam("mask_feather", "Mask Feather", 0.0f, 100.0f, 20.0f),
         floatParam("mask_angle", "Mask Angle", 0.0f, 360.0f, 0.0f),
         boolParam("mask_invert", "Invert Mask", false),
         choiceParam("mask_channel", "Mask Channel", {"auto", "luma", "alpha"}, "auto"),
         choiceParam("mask_fit", "Mask Fit", {"stretch", "cover", "contain"}, "stretch")}));
    out.push_back(visualNode(
        "bright_contrast", "Bright.Contrast", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("brightness", "Brightness", -1.0f, 1.0f, 0.0f),
         floatParam("contrast", "Contrast", 0.0f, 2.0f, 1.0f),
         floatParam("saturation", "Saturation", 0.0f, 2.0f, 1.0f),
         floatParam("hue", "Hue", -180.0f, 180.0f, 0.0f)}));
    out.push_back(visualNode(
        "colorize", "Colorize", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {colorParam("color", "Tint", "#80FFD2"),
         floatParam("amount", "Amount", 0.0f, 1.0f, 0.65f),
         floatParam("brightness", "Brightness", 0.0f, 2.0f, 1.0f)}));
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
         textParam("font", "Font", "Segoe UI"),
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
         boolParam("invert", "Invert", false)}));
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
        "fx_glitch", "Visual FX (Glitch / Halftone)",
        {{"in", NodePortType::Texture},
         {"amount", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Effect Mode",
                     {"rgb_glitch", "slice_glitch", "halftone", "ripple", "twirl", "bloom"},
                     "rgb_glitch"),
         floatParam("amount", "Amount / Intensity", 0.0f, 1.0f, 0.45f),
         floatParam("frequency", "Slice / Dot Density", 2.0f, 64.0f, 16.0f),
         floatParam("speed", "Animation Speed", 0.0f, 4.0f, 1.0f),
         floatParam("mix", "Dry / Wet Mix", 0.0f, 1.0f, 1.0f)}));
    out.push_back(visualNode(
        "trails", "Feedback Trails / Tunnel",
        {{"in", NodePortType::Texture},
         {"decay", NodePortType::Float},
         {"zoom", NodePortType::Float},
         {"rotation", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Feedback Mode",
                     {"infinite_tunnel", "motion_trails", "spiral_vortex", "rgb_echo"},
                     "infinite_tunnel"),
         floatParam("decay", "Trail Decay", 0.1f, 0.96f, 0.78f),
         floatParam("echoes", "Echo Steps", 2.0f, 12.0f, 6.0f),
         floatParam("zoom", "Step Zoom (%)", 70.0f, 130.0f, 92.0f),
         floatParam("rotation", "Step Rotation (deg)", -45.0f, 45.0f, 8.0f),
         floatParam("shift_x", "Drift X (%)", -25.0f, 25.0f, 0.0f),
         floatParam("shift_y", "Drift Y (%)", -25.0f, 25.0f, 0.0f)}));
    out.push_back(visualNode(
        "kaleidoscope", "Kaleidoscope / Symmetry",
        {{"in", NodePortType::Texture},
         {"segments", NodePortType::Float},
         {"angle", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Symmetry Mode",
                     {"radial_kaleido", "quad_mirror", "octa_star", "diamond_grid"},
                     "radial_kaleido"),
         floatParam("segments", "Mirror Folds (N)", 2.0f, 24.0f, 6.0f),
         floatParam("angle", "Angle Offset", 0.0f, 360.0f, 0.0f),
         floatParam("speed", "Rotation Speed", 0.0f, 3.0f, 0.4f),
         floatParam("zoom", "Tile Zoom (%)", 50.0f, 250.0f, 110.0f)}));
    out.push_back(visualNode(
        "cloner", "Cloner (Radial / Linear / Brick)",
        {{"in", NodePortType::Texture},
         {"clones", NodePortType::Float},
         {"spread", NodePortType::Float},
         {"angle", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Cloner Layout",
                     {"radial_ring", "linear_stack", "brick_grid", "mirror_tiles"},
                     "radial_ring"),
         floatParam("clones", "Clones / Columns", 1.0f, 16.0f, 6.0f),
         floatParam("rows", "Rows (Grid)", 1.0f, 12.0f, 3.0f),
         floatParam("scale", "Clone Scale (%)", 15.0f, 200.0f, 70.0f),
         floatParam("spread", "Spread / Radius (%)", 0.0f, 100.0f, 60.0f),
         floatParam("angle", "Angle (deg)", -180.0f, 180.0f, 0.0f),
         floatParam("speed", "Orbit / Scroll Speed", -2.0f, 2.0f, 0.35f),
         boolParam("orient", "Align To Ring", true)}));
    out.push_back(visualNode(
        "audio_displace", "Audio Displace & Spectrum",
        {{"in", NodePortType::Texture},
         {"audio", NodePortType::Audio},
         {"amount", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Audio Visual Mode",
                     {"scanline_displace", "radial_shockwave", "radial_eq_bars",
                      "waterfall_spectrum"},
                     "scanline_displace"),
         floatParam("amount", "Displace / Gain", 0.0f, 1.5f, 0.55f),
         floatParam("bands", "Frequency Bands", 8.0f, 64.0f, 28.0f),
         floatParam("speed", "Wave Speed", 0.0f, 4.0f, 1.0f),
         colorParam("color_a", "Low Band Color", "#80FFD2"),
         colorParam("color_b", "High Band Color", "#FF2E93"),
         floatParam("mix", "Overlay / Mix", 0.0f, 1.0f, 1.0f)}));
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
        {floatParam("blobs", "Blob Count", 2.0f, 14.0f, 7.0f),
         floatParam("radius", "Blob Radius", 0.1f, 1.0f, 0.45f),
         floatParam("threshold", "Isosurface Threshold", 0.2f, 0.9f, 0.52f),
         floatParam("spread", "Orbit Spread", 0.1f, 1.0f, 0.55f),
         floatParam("pulse", "Beat Pulse", 0.0f, 1.0f, 0.30f),
         floatParam("speed", "Flow Speed", 0.0f, 3.0f, 0.85f),
         boolParam("outline_only", "Contour Rings Only", false),
         colorParam("color_a", "Core Color", "#80FFD2"),
         colorParam("color_b", "Rim Color", "#B18CFF"),
         floatParam("backdrop_opacity", "Backdrop Alpha", 0.0f, 1.0f, 0.0f)}));
    out.push_back(visualNode(
        "color_map", "Color Ramp & Luma/Chroma Key",
        {{"in", NodePortType::Texture},
         {"threshold", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Grading / Key Mode",
                     {"gradient_map", "duotone_neon", "luma_key", "chroma_key", "solarize"},
                     "gradient_map"),
         colorParam("shadow_color", "Shadow Color", "#0A0D14"),
         colorParam("mid_color", "Midtone Color", "#B18CFF"),
         colorParam("highlight_color", "Highlight Color", "#80FFD2"),
         colorParam("key_color", "Chroma Key Color", "#00FF00"),
         floatParam("threshold", "Key Threshold / Bias", 0.0f, 1.0f, 0.35f),
         floatParam("softness", "Edge Feather", 0.01f, 0.5f, 0.15f),
         boolParam("invert", "Invert Map / Key", false),
         floatParam("mix", "Dry / Wet Mix", 0.0f, 1.0f, 1.0f)}));
    out.push_back(visualNode(
        "drop_shadow", "Drop Shadow", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("offset_x", "Offset X (%)", -50.0f, 50.0f, 3.0f),
         floatParam("offset_y", "Offset Y (%)", -50.0f, 50.0f, 4.0f),
         floatParam("blur", "Blur (%)", 0.0f, 30.0f, 4.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 0.65f),
         floatParam("red", "Shadow R", 0.0f, 1.0f, 0.0f),
         floatParam("green", "Shadow G", 0.0f, 1.0f, 0.0f),
         floatParam("blue", "Shadow B", 0.0f, 1.0f, 0.0f)}));
    out.push_back(visualNode(
        "switcher", "Beat Switcher / 4-Layer Stack",
        {{"in1", NodePortType::Texture},
         {"in2", NodePortType::Texture},
         {"in3", NodePortType::Texture},
         {"in4", NodePortType::Texture},
         {"select", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Routing Mode",
                     {"bpm_cycle", "manual_select", "stack_4_add", "stack_4_screen",
                      "quad_split"},
                     "bpm_cycle"),
         floatParam("division", "Beats per Switch", 0.25f, 16.0f, 2.0f),
         floatParam("transition", "Crossfade Smoothness", 0.0f, 1.0f, 0.35f),
         floatParam("select", "Manual Input (1..4)", 1.0f, 4.0f, 1.0f),
         floatParam("opacity", "Master Opacity", 0.0f, 1.0f, 1.0f)}));
    out.push_back(visualNode("output", "Output", {{"in", NodePortType::Texture}},
                             {{"out", NodePortType::Texture}}));

    // --- Particle / point-cloud 3D pipeline (Sparks / SwarmMotion style) -------------
    // The ports travel as Texture bundles so the compiler keeps strict type checking and
    // bypass rewiring, while the renderer carries a `ParticleState` payload internally.
    out.push_back(visualNode(
        "points_generator", "Points Generator", {{"texture", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {choiceParam("shape", "Distribution",
                     {"sphere", "sphere_volume", "box", "disk", "ring", "spiral", "helix",
                      "grid", "texture"},
                     "sphere"),
         floatParam("count", "Count", 16.0f, 6000.0f, 1400.0f),
         floatParam("radius", "Radius", 0.1f, 4.0f, 1.45f),
         floatParam("spread", "Spread", 0.0f, 2.0f, 0.35f),
         floatParam("size", "Point Size", 0.2f, 5.0f, 1.0f),
         floatParam("thickness", "Thickness", 0.01f, 1.0f, 0.18f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f),
         colorParam("color_a", "Color A", "#FFE08A"),
         colorParam("color_b", "Color B", "#FF7A1A")}));
    out.push_back(visualNode(
        "particle_simulate", "Particle Simulate", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("lifetime", "Lifetime (s)", 0.2f, 30.0f, 4.5f),
         floatParam("speed", "Emit Speed", 0.0f, 8.0f, 0.65f),
         floatParam("spread", "Velocity Spread", 0.0f, 2.0f, 0.55f),
         floatParam("gravity", "Gravity", -5.0f, 5.0f, 0.12f),
         floatParam("turbulence", "Turbulence", 0.0f, 5.0f, 0.55f),
         floatParam("turb_scale", "Turbulence Scale", 0.05f, 4.0f, 0.85f),
         floatParam("air_resistance", "Air Resistance", 0.0f, 4.0f, 0.28f),
         floatParam("swirl", "Swirl", 0.0f, 5.0f, 0.7f),
         floatParam("time_scale", "Time Scale", 0.0f, 4.0f, 1.0f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f),
         floatParam("size", "Size Scale", 0.2f, 4.0f, 1.0f)}));
    out.push_back(visualNode(
        "orbit_camera", "Orbit Camera", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("yaw", "Yaw (deg)", -180.0f, 180.0f, 28.0f),
         floatParam("pitch", "Pitch (deg)", -85.0f, 85.0f, 18.0f),
         floatParam("roll", "Roll (deg)", -180.0f, 180.0f, 0.0f),
         floatParam("distance", "Distance", 0.8f, 16.0f, 4.2f),
         floatParam("fov", "Field of View", 20.0f, 120.0f, 55.0f),
         floatParam("zoom", "Zoom", 0.2f, 4.0f, 1.0f),
         floatParam("auto_orbit", "Auto Orbit (deg/s)", -180.0f, 180.0f, 14.0f),
         floatParam("target_x", "Target X", -4.0f, 4.0f, 0.0f),
         floatParam("target_y", "Target Y", -4.0f, 4.0f, 0.0f),
         floatParam("target_z", "Target Z", -4.0f, 4.0f, 0.0f)}));
    out.push_back(visualNode(
        "particle_render", "Particle Render",
        {{"in", NodePortType::Texture},
         {"camera", NodePortType::Texture},
         {"sprite", NodePortType::Texture},
         {"gradient", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("size", "Point Size", 0.5f, 30.0f, 4.2f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("glow", "Glow", 0.0f, 1.0f, 0.65f),
         floatParam("depth_fade", "Depth Fade", 0.0f, 1.0f, 0.65f),
         floatParam("size_over_life", "Size over Life", -1.0f, 1.0f, -0.45f),
         floatParam("lifetime_fade", "Fade over Life", 0.0f, 1.0f, 0.7f),
         floatParam("frames", "Atlas Frames", 1.0f, 16.0f, 1.0f),
         floatParam("background_opacity", "Backdrop Opacity", 0.0f, 1.0f, 1.0f),
         boolParam("additive", "Additive Blend", true),
         boolParam("depth_sort", "Depth Sort", true),
         boolParam("use_sprite", "Use Sprite Texture", true),
         colorParam("color_a", "Birth Color", "#FFF4D6"),
         colorParam("color_b", "Mid Color", "#FFB020"),
         colorParam("color_c", "Death Color", "#FF2D55"),
         colorParam("background", "Background", "#05070B")}));

    // Control / utility nodes. They live in the audio domain so they can modulate audio
    // parameters too, and the visual evaluator computes them before the live-audio fast
    // path so they work in visual-only patches as well.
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
        "oscillator", "Oscillator",
        {{"freq", NodePortType::Float}, {"gain", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {choiceParam("wave", "Wave", {"sine", "saw", "square"}, "sine"),
         floatParam("freq", "Frequency", 20.0f, 4000.0f, 220.0f),
         floatParam("gain", "Gain", 0.0f, 1.0f, 0.4f)}));
    out.push_back(audioNode("audio_noise", "Noise (Audio)", {},
                            {{"out", NodePortType::Audio}},
                            {floatParam("gain", "Gain", 0.0f, 1.0f, 0.15f)}));
    out.push_back(audioNode(
        "filter", "Filter", {{"in", NodePortType::Audio}, {"cutoff", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {floatParam("cutoff", "Cutoff", 40.0f, 12000.0f, 1400.0f)}));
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
    out.push_back(audioNode(
        "gain", "Gain / Pan", {{"in", NodePortType::Audio}, {"gain", NodePortType::Float},
                               {"pan", NodePortType::Float}},
        {{"out", NodePortType::Audio}},
        {floatParam("gain", "Gain", 0.0f, 1.0f, 1.0f),
         floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f)}));
    out.push_back(audioNode("audio_output", "Audio Output", {{"in", NodePortType::Audio}},
                            {{"out", NodePortType::Audio}},
                            {floatParam("gain", "Gain", 0.0f, 1.0f, 1.0f),
                             floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f)}));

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
        "drum_player", "Drum Player",
        {{"in", NodePortType::Midi},
         {"speed_mod", NodePortType::Float},
         {"pan_mod", NodePortType::Float},
         {"start_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {floatParam("vol", "Volume (vol)", 0.0f, 2.0f, 1.0f),
         floatParam("speed", "Speed", 0.2f, 3.0f, 1.0f),
         floatParam("speed_rnd", "Speed Rnd", 0.0f, 0.2f, 0.0f),
         floatParam("kit_seed", "808Kit Shuffle Seed", 0.0f, 64.0f, 0.0f),
         floatParam("pan", "Pan", -1.0f, 1.0f, 0.0f),
         floatParam("widen", "Stereo Widen (samples)", -150.0f, 150.0f, 0.0f),
         floatParam("start", "Start Offset", 0.0f, 0.9f, 0.0f),
         boolParam("use_envelope", "Envelope", false),
         floatParam("env_ms", "View ms (Envelope)", 10.0f, 2000.0f, 200.0f),
         boolParam("mono", "Mono Output", false),
         boolParam("single_voice", "Single Voice (Choke All)", false),
         boolParam("full_vel", "Full Velocity", false)}));
    out.push_back(audioNode(
        "bouncing_balls", "Bouncing Balls (Physics MIDI)",
        {},
        {{"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {floatParam("balls", "Ball Count", 1.0f, 8.0f, 4.0f),
         floatParam("gravity", "Gravity", 0.2f, 4.0f, 1.25f),
         floatParam("bounciness", "Bounciness (Restitution)", 0.30f, 0.96f, 0.78f),
         choiceParam("scale", "Scale",
                     {"pentatonic", "minor", "major", "dorian", "pelog", "slendro", "chromatic"},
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
                      "pelog", "slendro", "chromatic"},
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
                      "pelog", "slendro", "chromatic", "custom"},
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
        "synth", "Poly / Acid Synth",
        {{"in", NodePortType::Midi},
         {"cutoff", NodePortType::Float},
         {"reso", NodePortType::Float},
         {"env_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("wave", "Wave",
                     {"saw", "square", "sine", "triangle", "super_saw", "fm_bell"}, "saw"),
         floatParam("sub_gain", "Sub Osc (-1 Oct)", 0.0f, 1.0f, 0.35f),
         floatParam("detune", "Detune / Unison", 0.0f, 1.0f, 0.18f),
         floatParam("cutoff", "Filter Cutoff (Hz)", 60.0f, 12000.0f, 2200.0f),
         floatParam("resonance", "Resonance", 0.0f, 0.95f, 0.35f),
         floatParam("env_mod", "Filter Env Depth", 0.0f, 1.0f, 0.55f),
         floatParam("attack", "Attack", 0.001f, 2.0f, 0.01f),
         floatParam("decay", "Decay", 0.01f, 2.0f, 0.22f),
         floatParam("sustain", "Sustain", 0.0f, 1.0f, 0.45f),
         floatParam("release", "Release", 0.001f, 4.0f, 0.18f),
         floatParam("glide", "Glide / Portamento", 0.0f, 0.5f, 0.02f),
         floatParam("drive", "Analog Drive", 0.0f, 1.0f, 0.20f),
         floatParam("gain", "Gain", 0.0f, 1.0f, 0.3f)}));
    out.push_back(audioNode(
        "drum_synth", "Drum Machine",
        {{"in", NodePortType::Midi},
         {"pitch_mod", NodePortType::Float},
         {"decay_mod", NodePortType::Float},
         {"drive_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("kit", "Drum Kit",
                     {"analog_808", "punch_909", "industrial", "gamelan_perc"}, "analog_808"),
         floatParam("tune", "Tune (semitones)", -12.0f, 12.0f, 0.0f),
         floatParam("kick_punch", "Kick Punch", 0.0f, 1.0f, 0.70f),
         floatParam("snare_snap", "Snare Snap", 0.0f, 1.0f, 0.65f),
         floatParam("hat_decay", "Hi-Hat Decay", 0.05f, 1.0f, 0.35f),
         floatParam("decay", "Global Decay", 0.2f, 2.5f, 1.0f),
         floatParam("drive", "Saturation Drive", 0.0f, 1.0f, 0.25f),
         floatParam("gain", "Gain", 0.0f, 1.0f, 0.65f)}));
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
                      "pelog", "slendro", "chromatic"},
                     "minor"),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         floatParam("octave", "Octave", 1.0f, 6.0f, 3.0f),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f)}));
    out.back().category = NodeCategory::Midi;
    out.push_back(audioNode(
        "bassline_generator", "Bassline Generator",
        {{"tone_mod", NodePortType::Float},
         {"reso_mod", NodePortType::Float},
         {"drive_mod", NodePortType::Float}},
        {{"audio", NodePortType::Audio},
         {"midi", NodePortType::Midi},
         {"mod", NodePortType::Float}},
        {choiceParam("genre", "Genre / Kick-Bass Style",
                     {"tech_house", "techno", "melodic_techno", "dubstep", "drum_and_bass",
                      "trance", "afro_house", "hard_dance"},
                     "tech_house"),
         floatParam("kick_hz", "Kick Fundamental Hz (0=Auto)", 0.0f, 120.0f, 0.0f),
         floatParam("root_note", "Root Note (0=C..11=B)", 0.0f, 11.0f, 0.0f),
         choiceParam("scale", "Scale",
                     {"minor", "major", "dorian", "phrygian", "pentatonic", "blues",
                      "pelog", "slendro", "chromatic"},
                     "minor"),
         floatParam("bars", "Loop Bars", 1.0f, 4.0f, 1.0f),
         floatParam("density", "Density", 0.0f, 1.0f, 0.5f),
         floatParam("variation", "Variation / Fills", 0.0f, 1.0f, 0.25f),
         floatParam("octave_jump", "Octave / Fifth Jumps", 0.0f, 1.0f, 0.45f),
         floatParam("swing", "Swing", 0.0f, 0.5f, 0.0f),
         floatParam("gate", "Note Length / Gate", 0.25f, 1.75f, 1.0f),
         floatParam("sidechain", "Kick Duck / Sidechain", 0.0f, 1.0f, 0.55f),
         floatParam("tone", "Tone / Brightness", 0.0f, 1.0f, 0.5f),
         floatParam("drive", "Drive / Distortion", 0.0f, 1.0f, 0.35f),
         floatParam("resonance", "Filter Resonance", 0.0f, 0.95f, 0.35f),
         floatParam("sub_level", "Sub Osc Level", 0.0f, 1.0f, 0.5f),
         floatParam("mid_level", "Mid Osc Level", 0.0f, 1.0f, 0.5f),
         floatParam("decay", "Amp / Filter Decay (s)", 0.04f, 1.2f, 0.30f),
         floatParam("release", "Release (s)", 0.01f, 1.0f, 0.18f),
         floatParam("gain", "Output Gain", 0.0f, 1.5f, 0.65f),
         floatParam("seed", "Seed", 1.0f, 9999.0f, 1.0f),
         floatParam("channel", "MIDI Channel", 1.0f, 16.0f, 1.0f)}));
    out.push_back(audioNode(
        "karplus_strong", "Karplus-Strong Pluck",
        {{"in", NodePortType::Midi},
         {"audio_in", NodePortType::Audio},
         {"feedback_mod", NodePortType::Float},
         {"filter_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("source_type", "Exciter Source",
                     {"mix", "sin", "noise", "saw", "input"}, "mix"),
         floatParam("filter", "String Damping (filter)", 0.05f, 3.0f, 1.0f),
         floatParam("feedback", "Sustain (feedback)", 0.80f, 0.9995f, 0.985f),
         boolParam("invert", "Invert Polarity (Hollow)", false),
         floatParam("exciter_freq", "Exciter Freq (Hz)", 20.0f, 1000.0f, 140.0f),
         floatParam("exciter_attack", "Exciter Attack (ms)", 0.5f, 50.0f, 2.0f),
         floatParam("exciter_decay", "Exciter Decay (ms)", 1.0f, 100.0f, 6.0f),
         floatParam("excitation", "Continuous Excitation", 0.0f, 0.25f, 0.0f),
         floatParam("pitch_tone", "Pitch Tone Scaling", -2.0f, 2.0f, 0.0f),
         floatParam("gain", "Gain", 0.0f, 1.5f, 0.75f)}));
    out.push_back(audioNode(
        "model_d", "Model D Synth",
        {{"in", NodePortType::Midi},
         {"cutoff", NodePortType::Float},
         {"reso", NodePortType::Float},
         {"drive", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("osc1_wave", "Osc 1 Wave", {"saw", "square", "triangle", "sine"}, "saw"),
         floatParam("osc1_oct", "Osc 1 Octave", -2.0f, 2.0f, 0.0f),
         floatParam("osc1_vol", "Osc 1 Level", 0.0f, 1.0f, 0.85f),
         choiceParam("osc2_wave", "Osc 2 Wave", {"saw", "square", "triangle", "sine"}, "saw"),
         floatParam("osc2_oct", "Osc 2 Octave", -2.0f, 2.0f, 0.0f),
         floatParam("osc2_detune", "Osc 2 Detune (cents)", -50.0f, 50.0f, 7.0f),
         floatParam("osc2_vol", "Osc 2 Level", 0.0f, 1.0f, 0.65f),
         choiceParam("osc3_wave", "Osc 3 Wave", {"saw", "square", "triangle", "sine"}, "square"),
         floatParam("osc3_oct", "Osc 3 Octave", -2.0f, 2.0f, -1.0f),
         floatParam("osc3_detune", "Osc 3 Detune (cents)", -50.0f, 50.0f, -9.0f),
         floatParam("osc3_vol", "Osc 3 Level", 0.0f, 1.0f, 0.55f),
         floatParam("noise", "Pink Noise Level", 0.0f, 1.0f, 0.04f),
         choiceParam("filter_mode", "Moog Ladder Mode",
                     {"lowpass", "bandpass", "highpass"}, "lowpass"),
         floatParam("cutoff", "Ladder Cutoff (Hz)", 20.0f, 12000.0f, 1600.0f),
         floatParam("resonance", "Ladder Resonance", 0.0f, 0.96f, 0.35f),
         floatParam("filter_drive", "Ladder Drive", 0.0f, 1.0f, 0.25f),
         floatParam("filter_env", "Filter Env Amount", 0.0f, 1.0f, 0.60f),
         floatParam("kbd_track", "Filter Key Track", 0.0f, 1.0f, 0.40f),
         floatParam("attack", "Attack", 0.001f, 2.0f, 0.005f),
         floatParam("decay", "Decay", 0.01f, 2.0f, 0.24f),
         floatParam("sustain", "Sustain", 0.0f, 1.0f, 0.50f),
         floatParam("release", "Release", 0.005f, 4.0f, 0.20f),
         floatParam("gain", "Gain", 0.0f, 1.5f, 0.65f)}));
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
        "metallic", "Metallic Resonator",
        {{"in", NodePortType::Midi},
         {"decay_mod", NodePortType::Float},
         {"hardness_mod", NodePortType::Float},
         {"inharm_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("material", "Modal Material",
                     {"gamelan_bronze", "tibetan_bowl", "tubular_bell", "kalimba_tine",
                      "steel_plate"},
                     "gamelan_bronze"),
         floatParam("inharmonicity", "Inharmonicity", 0.0f, 1.0f, 0.45f),
         floatParam("strike_hardness", "Strike Hardness", 0.0f, 1.0f, 0.65f),
         floatParam("decay", "Modal Decay (s)", 0.1f, 6.0f, 1.6f),
         floatParam("damping", "High-Mode Damping", 0.0f, 1.0f, 0.35f),
         floatParam("detune", "Ombak Shimmer Detune", 0.0f, 1.0f, 0.18f),
         floatParam("gain", "Gain", 0.0f, 1.5f, 0.75f)}));
    out.push_back(audioNode(
        "wavetable", "Wavetable Synth",
        {{"in", NodePortType::Midi},
         {"pos_mod", NodePortType::Float},
         {"warp_mod", NodePortType::Float},
         {"cutoff_mod", NodePortType::Float}},
        {{"out", NodePortType::Audio},
         {"env", NodePortType::Float}},
        {choiceParam("table", "Wavetable Bank",
                     {"basic_shapes", "formant_vocal", "pwm_pulse", "fm_metallic",
                      "harmonic_organ", "digital_grit"},
                     "basic_shapes"),
         floatParam("wave_pos", "Wave Morph Pos", 0.0f, 1.0f, 0.35f),
         floatParam("warp", "Phase Warp / Bend", -1.0f, 1.0f, 0.0f),
         floatParam("unison", "Unison Voices", 1.0f, 4.0f, 2.0f),
         floatParam("detune", "Unison Detune", 0.0f, 1.0f, 0.22f),
         floatParam("cutoff", "SVF Cutoff (Hz)", 40.0f, 12000.0f, 2800.0f),
         floatParam("resonance", "SVF Resonance", 0.0f, 0.95f, 0.30f),
         floatParam("env_mod", "Filter Env Depth", 0.0f, 1.0f, 0.50f),
         floatParam("attack", "Attack", 0.001f, 2.0f, 0.008f),
         floatParam("decay", "Decay", 0.01f, 2.0f, 0.25f),
         floatParam("sustain", "Sustain", 0.0f, 1.0f, 0.55f),
         floatParam("release", "Release", 0.005f, 4.0f, 0.22f),
         floatParam("gain", "Gain", 0.0f, 1.5f, 0.65f)}));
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
    out.push_back(audioNode(
        "midi_out", "MIDI Out", {{"notes", NodePortType::Midi}}, {},
        {floatParam("channel", "Channel", 1.0f, 16.0f, 1.0f),
         floatParam("offset_ms", "Offset (ms)", -50.0f, 50.0f, 0.0f)}));
    out.back().category = NodeCategory::Midi;
    out.push_back(audioNode("midi_clock_out", "MIDI Clock Out", {}, {}, {}));
    out.back().category = NodeCategory::Midi;

    out.push_back(visualNode(
        "frame", "Group Frame", {}, {},
        {textParam("title", "Title", "Group"),
         colorParam("color", "Color", "#3A7F6E"),
         textParam("comment", "Comment", "")}));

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
                   {"timer", "math_op", "envelope", "lfo", "audio_output", "audio_analyze",
                    "output", "frame"});

    return out;
}

float jsonFloat(const json& object, const char* key, float fallback) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) return fallback;
    return it->get<float>();
}

std::string jsonString(const json& object, const char* key, const std::string& fallback) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

uint32_t jsonUInt(const json& object, const char* key, uint32_t fallback) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer()) return fallback;
    const long long value = it->get<long long>();
    return value > 0 ? static_cast<uint32_t>(value) : fallback;
}

} // namespace

const std::vector<NodeTypeSpec>& nodeTypeSpecs() {
    static const std::vector<NodeTypeSpec> types = buildNodeTypes();
    return types;
}

const NodeTypeSpec* findNodeType(const std::string& type) {
    for (const NodeTypeSpec& spec : nodeTypeSpecs())
        if (spec.type == type) return &spec;
    return nullptr;
}

const char* nodeCategoryLabel(NodeCategory category) {
    switch (category) {
        case NodeCategory::VisualSource: return "VIS";
        case NodeCategory::VisualEffect: return "VFX";
        case NodeCategory::AudioInstrument: return "INST";
        case NodeCategory::AudioEffect: return "AFX";
        case NodeCategory::Utility: return "UTIL";
        case NodeCategory::Midi: return "MIDI";
    }
    return "VIS";
}

json defaultParams(const NodeTypeSpec& spec) {
    json params = json::object();
    for (const NodeParamSpec& param : spec.params) {
        switch (param.type) {
            case NodeParamSpec::Type::Float: params[param.key] = param.default_value; break;
            case NodeParamSpec::Type::Color:
            case NodeParamSpec::Type::Choice: params[param.key] = param.default_text; break;
            case NodeParamSpec::Type::Bool: params[param.key] = param.default_bool; break;
            case NodeParamSpec::Type::Text: params[param.key] = param.default_text; break;
        }
    }
    return params;
}

NodeGraph NodeGraph::fromJson(const json& value, std::string* error) {
    NodeGraph graph;
    if (error) error->clear();
    if (!value.is_object()) {
        if (error) *error = "graph must be an object";
        return graph;
    }
    if (const auto it = value.find("version"); it != value.end() && it->is_number_integer())
        graph.version = it->get<int>();
    if (const auto it = value.find("nodes"); it != value.end() && it->is_array()) {
        for (const json& item : *it) {
            if (!item.is_object()) continue;
            NodeGraphNode node;
            node.id = jsonUInt(item, "id", 0);
            node.type = jsonString(item, "type", std::string());
            // Projects saved while the node was called "typography" keep working.
            if (node.type == "typography") node.type = "text";
            if (node.type == "drumsequencer") node.type = "drum_sequencer";
            if (node.type == "drumplayer") node.type = "drum_player";
            if (node.type == "euclideansequencer") node.type = "euclidean_sequencer";
            if (node.type == "m185sequencer") node.type = "m185_sequencer";
            if (node.type == "karplusstrong") node.type = "karplus_strong";
            if (node.type == "modeld") node.type = "model_d";
            if (node.type == "livegranulator") node.type = "granulator";
            if (node.type == "freeverb") node.type = "reverb";
            if (node.type == "multitapdelay") node.type = "multitap_delay";
            node.x = jsonFloat(item, "x", 0.0f);
            node.y = jsonFloat(item, "y", 0.0f);
            node.width = jsonFloat(item, "width", 0.0f);
            node.height = jsonFloat(item, "height", 0.0f);
            if (const auto params = item.find("params");
                params != item.end() && params->is_object())
                node.params = *params;
            else
                node.params = json::object();
            // Pre-scope Blend mask projects stored the old default channel "luma" and had no
            // mask_scope key; upgrade them to the new "auto" default so shape alpha masks
            // work immediately. New projects include mask_scope and keep explicit choices.
            if (node.type == "blend" && node.params.is_object() &&
                node.params.find("mask_scope") == node.params.end()) {
                const auto channel = node.params.find("mask_channel");
                if (channel != node.params.end() && channel->is_string() &&
                    channel->get<std::string>() == "luma")
                    node.params["mask_channel"] = "auto";
            }
            if (const auto data = item.find("data"); data != item.end() && data->is_object())
                node.data = *data;
            else
                node.data = json::object();
            if (const NodeTypeSpec* spec = findNodeType(node.type)) {
                const json defaults = defaultParams(*spec);
                for (const NodeParamSpec& param : spec->params) {
                    if (!node.params.contains(param.key) && defaults.contains(param.key))
                        node.params[param.key] = defaults[param.key];
                }
            }
            if (node.id != 0 && !node.type.empty()) graph.nodes.push_back(std::move(node));
        }
    }
    if (const auto items = value.find("exposed"); items != value.end() && items->is_array()) {
        for (const json& item : *items) {
            if (!item.is_object()) continue;
            NodeGraphExposed entry;
            entry.node = jsonUInt(item, "node", 0);
            entry.key = jsonString(item, "key", std::string());
            if (entry.node == 0 || entry.key.empty()) continue;
            // Drop references to nodes or parameters that no longer exist.
            const NodeGraphNode* node = graph.findNode(entry.node);
            if (!node) continue;
            const NodeTypeSpec* spec = findNodeType(node->type);
            bool known = false;
            if (spec)
                for (const NodeParamSpec& param : spec->params)
                    if (param.key == entry.key) known = true;
            if (!known) continue;
            graph.exposed.push_back(std::move(entry));
        }
    }
    if (const auto view = value.find("view"); view != value.end() && view->is_object()) {
        graph.view.pan_x = jsonFloat(*view, "pan_x", 0.0f);
        graph.view.pan_y = jsonFloat(*view, "pan_y", 0.0f);
        graph.view.zoom = std::clamp(jsonFloat(*view, "zoom", 1.0f), 0.25f, 2.5f);
    }
    if (const auto it = value.find("cables"); it != value.end() && it->is_array()) {
        for (const json& item : *it) {
            if (!item.is_object()) continue;
            NodeGraphCable cable;
            cable.from = jsonUInt(item, "from", 0);
            cable.from_port = jsonString(item, "from_port", std::string());
            cable.to = jsonUInt(item, "to", 0);
            cable.to_port = jsonString(item, "to_port", std::string());
            if (cable.from != 0 && cable.to != 0) graph.cables.push_back(std::move(cable));
        }
    }
    return graph;
}

bool NodeGraph::isExposed(uint32_t node, const std::string& key) const {
    for (const NodeGraphExposed& entry : exposed)
        if (entry.node == node && entry.key == key) return true;
    return false;
}

void NodeGraph::setExposed(uint32_t node, const std::string& key, bool expose) {
    if (node == 0 || key.empty()) return;
    if (expose) {
        if (!isExposed(node, key)) exposed.push_back(NodeGraphExposed{node, key});
        return;
    }
    exposed.erase(std::remove_if(exposed.begin(), exposed.end(),
                                 [&](const NodeGraphExposed& entry) {
                                     return entry.node == node && entry.key == key;
                                 }),
                  exposed.end());
}

json NodeGraph::toJson() const {
    json nodesJson = json::array();
    for (const NodeGraphNode& node : nodes) {
        nodesJson.push_back(json{{"id", node.id},
                                 {"type", node.type},
                                 {"x", node.x},
                                 {"y", node.y},
                                 {"width", node.width},
                                 {"height", node.height},
                                 {"params", node.params},
                                 {"data", node.data}});
    }
    json cablesJson = json::array();
    for (const NodeGraphCable& cable : cables) {
        cablesJson.push_back(json{{"from", cable.from},
                                  {"from_port", cable.from_port},
                                  {"to", cable.to},
                                  {"to_port", cable.to_port}});
    }
    json exposedJson = json::array();
    for (const NodeGraphExposed& entry : exposed)
        exposedJson.push_back(json{{"node", entry.node}, {"key", entry.key}});
    json viewJson = json{{"pan_x", view.pan_x},
                         {"pan_y", view.pan_y},
                         {"zoom", view.zoom}};
    return json{{"version", version},
                {"nodes", nodesJson},
                {"cables", cablesJson},
                {"exposed", std::move(exposedJson)},
                {"view", std::move(viewJson)}};
}

const NodeGraphNode* NodeGraph::findNode(uint32_t id) const {
    for (const NodeGraphNode& node : nodes)
        if (node.id == id) return &node;
    return nullptr;
}

NodeGraphNode* NodeGraph::findNode(uint32_t id) {
    for (NodeGraphNode& node : nodes)
        if (node.id == id) return &node;
    return nullptr;
}

uint32_t NodeGraph::nextNodeId() const {
    uint32_t maxId = 0;
    for (const NodeGraphNode& node : nodes) maxId = std::max(maxId, node.id);
    return maxId + 1;
}

NodeGraph NodeGraph::createDefault() {
    NodeGraph graph;
    NodeGraphNode solid;
    solid.id = 1;
    solid.type = "solid";
    solid.x = 80.0f;
    solid.y = 80.0f;
    solid.params = json{{"color", "#80FFD2"}};
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    output.x = 400.0f;
    output.y = 120.0f;
    graph.nodes = {solid, output};
    graph.cables.push_back(NodeGraphCable{1, "out", 2, "in"});
    return graph;
}

namespace {

NodeGraphNode makeDefaultNode(uint32_t id, const char* type, float x, float y) {
    NodeGraphNode node;
    node.id = id;
    node.type = type;
    node.x = x;
    node.y = y;
    if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
    return node;
}

bool isMidiConsumerType(const std::string& type) {
    return type == "synth" || type == "drum_synth" || type == "drum_player" ||
           type == "model_d" || type == "wavetable" || type == "karplus_strong" ||
           type == "metallic" || type == "chorder" || type == "arpeggiator" ||
           type == "note_echo";
}

} // namespace

NodeGraph createNodeInstrumentGraph() {
    NodeGraph graph;
    graph.nodes = {makeDefaultNode(1, "midi_layer", 60.0f, 60.0f),
                   makeDefaultNode(2, "synth", 330.0f, 60.0f),
                   makeDefaultNode(3, "audio_output", 600.0f, 60.0f)};
    graph.cables = {NodeGraphCable{1, "midi", 2, "in"}, NodeGraphCable{2, "out", 3, "in"}};
    return graph;
}

bool ensureMidiLayerNode(NodeGraph& graph) {
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type == "midi_layer") return false;
    }
    float leftX = 60.0f;
    if (!graph.nodes.empty()) {
        float minX = graph.nodes.front().x;
        for (const NodeGraphNode& node : graph.nodes) minX = std::min(minX, node.x);
        leftX = std::max(20.0f, minX - 280.0f);
    }
    const uint32_t midiLayerId = graph.nextNodeId();
    NodeGraphNode midiLayer = makeDefaultNode(midiLayerId, "midi_layer", leftX, 60.0f);

    auto hasInputCable = [&](uint32_t nodeId, const std::string& port) {
        return std::any_of(graph.cables.begin(), graph.cables.end(),
                           [&](const NodeGraphCable& c) {
                               return c.to == nodeId && c.to_port == port;
                           });
    };

    uint32_t unconnectedConsumer = 0;
    uint32_t anyConsumer = 0;
    uint32_t audioOutputId = 0;
    for (const NodeGraphNode& node : graph.nodes) {
        if (isMidiConsumerType(node.type)) {
            if (anyConsumer == 0) anyConsumer = node.id;
            if (unconnectedConsumer == 0 && !hasInputCable(node.id, "in"))
                unconnectedConsumer = node.id;
        }
        if (node.type == "audio_output" && audioOutputId == 0) audioOutputId = node.id;
    }

    graph.nodes.push_back(midiLayer);
    uint32_t targetConsumer = unconnectedConsumer != 0 ? unconnectedConsumer : anyConsumer;
    if (targetConsumer != 0) {
        if (!hasInputCable(targetConsumer, "in"))
            graph.cables.push_back(
                NodeGraphCable{midiLayerId, "midi", targetConsumer, "in"});
        if (audioOutputId == 0) {
            const uint32_t outId = graph.nextNodeId();
            float maxX = leftX;
            for (const NodeGraphNode& node : graph.nodes) maxX = std::max(maxX, node.x);
            graph.nodes.push_back(
                makeDefaultNode(outId, "audio_output", maxX + 280.0f, 60.0f));
            graph.cables.push_back(NodeGraphCable{targetConsumer, "out", outId, "in"});
        }
    } else {
        const float synthX = leftX + 280.0f;
        const uint32_t synthId = graph.nextNodeId();
        graph.nodes.push_back(makeDefaultNode(synthId, "synth", synthX, 60.0f));
        const uint32_t outId = graph.nextNodeId();
        graph.nodes.push_back(
            makeDefaultNode(outId, "audio_output", synthX + 280.0f, 60.0f));
        graph.cables.push_back(NodeGraphCable{midiLayerId, "midi", synthId, "in"});
        graph.cables.push_back(NodeGraphCable{synthId, "out", outId, "in"});
    }
    return true;
}

bool syncSvgDocumentsFromFiles(json& graphJson) {
    json parsed;
    json* graph = &graphJson;
    const bool serialized = graphJson.is_string();
    if (serialized) {
        parsed = json::parse(graphJson.get<std::string>(), nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return false;
        graph = &parsed;
    }
    if (!graph->is_object()) return false;
    auto nodesIt = graph->find("nodes");
    if (nodesIt == graph->end() || !nodesIt->is_array()) return false;

    bool changed = false;
    for (json& node : *nodesIt) {
        if (!node.is_object()) continue;
        const auto typeIt = node.find("type");
        if (typeIt == node.end() || !typeIt->is_string() ||
            typeIt->get<std::string>() != "svg")
            continue;
        auto dataIt = node.find("data");
        if (dataIt == node.end() || !dataIt->is_object()) continue;
        const auto pathIt = dataIt->find("svg_path");
        if (pathIt == dataIt->end() || !pathIt->is_string()) continue;
        const std::string path = pathIt->get<std::string>();
        if (path.empty()) continue;

        std::ifstream file(path, std::ios::binary);
        if (!file) continue;
        std::ostringstream buffer;
        buffer << file.rdbuf();
        const std::string document = buffer.str();
        if (document.empty() || document.find("<svg") == std::string::npos) continue;

        const auto currentIt = dataIt->find("svg_document");
        if (currentIt != dataIt->end() && currentIt->is_string() &&
            currentIt->get<std::string>() == document)
            continue;
        (*dataIt)["svg_document"] = document;
        changed = true;
    }
    if (changed && serialized) graphJson = graph->dump();
    return changed;
}

namespace {

bool isNodeAnimationProperty(const std::string& key) {
    return key == "x" || key == "y" || key == "scale" || key == "rotation" ||
           key == "opacity";
}

double nodeEasing(double u, const std::string& easing) {
    u = std::clamp(u, 0.0, 1.0);
    std::string kind;
    kind.reserve(easing.size());
    for (char c : easing) {
        if (c == '_' || c == '-' || c == ' ') continue;
        kind.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (kind == "linear") return u;
    if (kind == "easing" || kind == "easein") return u * u * u;
    if (kind == "easeout") {
        const double inv = 1.0 - u;
        return 1.0 - inv * inv * inv;
    }
    if (kind == "hold" || kind == "step" || kind == "stepped") return 0.0;
    // "ease", "easeinout", and unknown names use a smooth cubic in-out.
    return u < 0.5 ? 4.0 * u * u * u : 1.0 - std::pow(-2.0 * u + 2.0, 3.0) * 0.5;
}

std::string nodeEasingName(const json& keyframe, const NodeKeyframe& out) {
    for (const char* field : {"e", "easing"}) {
        const auto it = keyframe.find(field);
        if (it != keyframe.end() && it->is_string()) return it->get<std::string>();
    }
    return out.easing;
}

} // namespace

bool nodeAnimationIsProperty(const std::string& property) {
    return isNodeAnimationProperty(property);
}

double nodeAnimationDefaultValue(const std::string& property) {
    if (property == "scale") return 100.0;
    if (property == "opacity") return 100.0;
    return 0.0;
}

bool nodeAnimationActive(const NodeAnimation& animation) {
    for (const NodeAnimationTrack& track : animation.tracks)
        if (!track.keys.empty()) return true;
    return false;
}

bool nodeAnimationHasTrack(const NodeAnimation& animation, const std::string& property) {
    for (const NodeAnimationTrack& track : animation.tracks)
        if (track.property == property && !track.keys.empty()) return true;
    return false;
}

NodeAnimation nodeAnimationFromJson(const json& value) {
    NodeAnimation animation;
    if (!value.is_object()) return animation;
    if (const auto it = value.find("duration"); it != value.end() && it->is_number())
        animation.duration = std::clamp(it->get<double>(), 0.05, 600.0);
    if (const auto it = value.find("loop"); it != value.end() && it->is_boolean())
        animation.loop = it->get<bool>();
    const auto tracksIt = value.find("tracks");
    if (tracksIt == value.end() || !tracksIt->is_object()) return animation;
    for (auto it = tracksIt->begin(); it != tracksIt->end(); ++it) {
        const std::string property = it.key();
        if (!isNodeAnimationProperty(property) || !it.value().is_array()) continue;
        NodeAnimationTrack track;
        track.property = property;
        for (const json& item : it.value()) {
            if (!item.is_object()) continue;
            NodeKeyframe key;
            if (const auto t = item.find("t"); t != item.end() && t->is_number())
                key.time = t->get<double>();
            else if (const auto t2 = item.find("time"); t2 != item.end() && t2->is_number())
                key.time = t2->get<double>();
            key.time = std::max(0.0, key.time);
            if (const auto v = item.find("v"); v != item.end() && v->is_number())
                key.value = v->get<double>();
            else if (const auto v2 = item.find("value"); v2 != item.end() && v2->is_number())
                key.value = v2->get<double>();
            key.easing = nodeEasingName(item, key);
            track.keys.push_back(std::move(key));
        }
        if (track.keys.empty()) continue;
        std::stable_sort(track.keys.begin(), track.keys.end(),
                         [](const NodeKeyframe& a, const NodeKeyframe& b) {
                             return a.time < b.time;
                         });
        animation.tracks.push_back(std::move(track));
    }
    return animation;
}

json nodeAnimationToJson(const NodeAnimation& animation) {
    json tracks = json::object();
    for (const NodeAnimationTrack& track : animation.tracks) {
        if (!isNodeAnimationProperty(track.property) || track.keys.empty()) continue;
        std::vector<NodeKeyframe> sorted = track.keys;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const NodeKeyframe& a, const NodeKeyframe& b) {
                             return a.time < b.time;
                         });
        json keys = json::array();
        for (const NodeKeyframe& key : sorted)
            keys.push_back(json{{"t", key.time}, {"v", key.value}, {"e", key.easing}});
        tracks[track.property] = std::move(keys);
    }
    if (tracks.empty()) return json::object();
    return json{{"duration", std::clamp(animation.duration, 0.05, 600.0)},
                {"loop", animation.loop},
                {"tracks", std::move(tracks)}};
}

NodeAnimationValues evaluateNodeAnimation(const NodeAnimation& animation, double time) {
    NodeAnimationValues values;
    if (!nodeAnimationActive(animation)) return values;
    const double duration = animation.duration > 0.001 ? animation.duration : 2.0;
    double t = time;
    if (animation.loop) {
        t = std::fmod(t, duration);
        if (t < 0.0) t += duration;
    } else {
        t = std::clamp(t, 0.0, duration);
    }

    for (const NodeAnimationTrack& track : animation.tracks) {
        if (!isNodeAnimationProperty(track.property) || track.keys.empty()) continue;
        // Keys are normally sorted, but tolerate unsorted edits while a keyframe is dragged.
        const NodeKeyframe* prev = nullptr;
        const NodeKeyframe* next = nullptr;
        const NodeKeyframe* earliest = &track.keys.front();
        for (const NodeKeyframe& key : track.keys) {
            if (key.time < earliest->time) earliest = &key;
            if (key.time <= t && (!prev || key.time >= prev->time)) prev = &key;
            if (key.time > t && (!next || key.time < next->time)) next = &key;
        }
        const NodeKeyframe* from = prev ? prev : earliest;
        double numeric = from ? from->value : 0.0;
        if (from && next && next->time > from->time) {
            const double eased =
                nodeEasing((t - from->time) / (next->time - from->time), from->easing);
            numeric = from->value + (next->value - from->value) * eased;
        }
        if (track.property == "x") values.x = numeric;
        else if (track.property == "y") values.y = numeric;
        else if (track.property == "scale") values.scale = numeric;
        else if (track.property == "rotation") values.rotation = numeric;
        else if (track.property == "opacity") values.opacity = numeric;
    }
    return values;
}

namespace {

bool paramIsStaticSpeed(const json& params, const char* key) {
    const auto it = params.find(key);
    return it == params.end() || !it->is_number() || it->get<float>() <= 0.0001f;
}

} // namespace

bool nodeGraphIsStatic(const NodeGraph& graph) {
    for (const NodeGraphNode& node : graph.nodes) {
        const json& params = node.params;
        if (node.type == "lfo" || node.type == "envelope" || node.type == "oscillator" ||
            node.type == "audio_noise" || node.type == "midi_in" ||
            node.type == "timer" || node.type == "math_op" ||
            node.type == "bassline_generator" ||
            node.type == "points_generator" || node.type == "particle_simulate" ||
            node.type == "orbit_camera" || node.type == "particle_render" ||
            node.type == "midi_layer" || node.type == "midi_clip" ||
            node.type == "sequencer" ||
            node.type == "drum_sequencer" || node.type == "drum_player" ||
            node.type == "euclidean_sequencer" || node.type == "m185_sequencer" ||
            node.type == "karplus_strong" || node.type == "model_d" || node.type == "granulator" ||
            node.type == "stutter" || node.type == "reverb" || node.type == "multitap_delay" ||
            node.type == "pumper" || node.type == "metallic" || node.type == "wavetable" ||
            node.type == "transient_shaper" || node.type == "audio_analyze" ||
            node.type == "bouncing_balls" || node.type == "chorder" ||
            node.type == "arpeggiator" || node.type == "note_echo" ||
            node.type == "synth" || node.type == "drum_synth" || node.type == "audio_loop") {
            return false;
        }
        if (node.type == "solid" || node.type == "gradient" || node.type == "shape" ||
            node.type == "testcard" || node.type == "image" || node.type == "blend" ||
            node.type == "transform" || node.type == "color_map" ||
            node.type == "drop_shadow" || node.type == "output" ||
            node.type == "frame") {
            continue;
        }
        if (node.type == "animation_transform") {
            if (node.data.is_object()) {
                const auto animIt = node.data.find("animation");
                if (animIt != node.data.end() &&
                    nodeAnimationActive(nodeAnimationFromJson(*animIt)))
                    return false;
            }
            continue;
        }
        if (node.type == "checker" || node.type == "pattern" || node.type == "noise") {
            if (!paramIsStaticSpeed(params, "speed")) return false;
            continue;
        }
        if (node.type == "text") {
            const auto it = params.find("motion");
            const std::string motion =
                it != params.end() && it->is_string() ? it->get<std::string>() : "none";
            if (motion != "none") return false;
            continue;
        }
        if (node.type == "hypercube") {
            if (!paramIsStaticSpeed(params, "speed")) return false;
            const auto it = params.find("bpm_sync");
            if (it != params.end() && it->is_boolean() && it->get<bool>()) return false;
            continue;
        }
        // strobe, particle morph and anything unknown are time dependent.
        return false;
    }
    return true;
}

bool compileNodeGraph(const NodeGraph& graph, CompiledGraph& out, std::string* error) {
    if (error) error->clear();
    out = CompiledGraph{};
    out.graph = graph;

    std::unordered_set<uint32_t> ids;
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        const NodeGraphNode& node = graph.nodes[i];
        if (node.id == 0) {
            if (error) *error = "node id 0";
            return false;
        }
        if (!ids.insert(node.id).second) {
            if (error) *error = "duplicate node id " + std::to_string(node.id);
            return false;
        }
        if (!findNodeType(node.type)) {
            if (error) *error = "unknown node type " + node.type;
            return false;
        }
        out.index_by_id[node.id] = i;
    }

    struct RawCable {
        size_t from = 0;
        std::string from_port;
        size_t to = 0;
        std::string to_port;
    };
    std::unordered_set<std::string> occupiedInputs;
    std::vector<RawCable> rawCables;
    rawCables.reserve(graph.cables.size());
    for (const NodeGraphCable& cable : graph.cables) {
        const auto fromIt = out.index_by_id.find(cable.from);
        const auto toIt = out.index_by_id.find(cable.to);
        if (fromIt == out.index_by_id.end() || toIt == out.index_by_id.end()) {
            if (error) *error = "cable references a missing node";
            return false;
        }
        const NodeGraphNode& fromNode = graph.nodes[fromIt->second];
        const NodeGraphNode& toNode = graph.nodes[toIt->second];
        const NodeTypeSpec* fromSpec = findNodeType(fromNode.type);
        const NodeTypeSpec* toSpec = findNodeType(toNode.type);
        const NodePortSpec* fromPort = nullptr;
        for (const NodePortSpec& port : fromSpec->outputs)
            if (port.name == cable.from_port) fromPort = &port;
        const NodePortSpec* toPort = nullptr;
        for (const NodePortSpec& port : toSpec->inputs)
            if (port.name == cable.to_port) toPort = &port;
        if (!fromPort || !toPort) {
            if (error) *error = "cable references a missing port";
            return false;
        }
        if (fromPort->type != toPort->type) {
            if (error) *error = "cable type mismatch";
            return false;
        }
        const std::string inputKey =
            std::to_string(cable.to) + "/" + cable.to_port;
        if (!occupiedInputs.insert(inputKey).second) {
            if (error) *error = "input already connected: " + inputKey;
            return false;
        }
        rawCables.push_back({fromIt->second, cable.from_port, toIt->second, cable.to_port});
    }

    const size_t nodeCount = graph.nodes.size();
    out.bypassed.assign(nodeCount, 0);
    for (size_t i = 0; i < nodeCount; ++i) {
        const NodeGraphNode& node = graph.nodes[i];
        if (node.type != "frame" && node.data.is_object() &&
            node.data.value("bypass", false))
            out.bypassed[i] = 1;
    }
    auto portKey = [](uint32_t nodeId, const std::string& port) {
        std::string key = std::to_string(nodeId);
        key.push_back('\x1f');
        key += port;
        return key;
    };
    std::unordered_map<std::string, std::pair<size_t, std::string>> incoming;
    incoming.reserve(rawCables.size());
    for (const RawCable& cable : rawCables) {
        incoming[portKey(graph.nodes[cable.to].id, cable.to_port)] = {cable.from, cable.from_port};
    }
    auto resolveSource = [&](size_t source, std::string sourcePort) -> std::optional<size_t> {
        for (size_t guard = 0; guard <= nodeCount; ++guard) {
            if (source >= nodeCount) return std::nullopt;
            if (!out.bypassed[source]) return source;
            const NodeGraphNode& node = graph.nodes[source];
            if (node.type == "output") return std::nullopt; // bypassed sink = empty
            const NodeTypeSpec* spec = findNodeType(node.type);
            if (!spec) return std::nullopt;
            NodePortType outputType = NodePortType::Float;
            bool outputFound = false;
            for (const NodePortSpec& p : spec->outputs) {
                if (p.name == sourcePort) {
                    outputType = p.type;
                    outputFound = true;
                    break;
                }
            }
            if (!outputFound) return std::nullopt;
            std::string inputName;
            for (const NodePortSpec& p : spec->inputs) {
                if (p.name == "in" && p.type == outputType) {
                    inputName = p.name;
                    break;
                }
            }
            if (inputName.empty()) {
                for (const NodePortSpec& p : spec->inputs) {
                    if (p.name == "a" && p.type == outputType) {
                        inputName = p.name;
                        break;
                    }
                }
            }
            if (inputName.empty()) {
                for (const NodePortSpec& p : spec->inputs) {
                    if (p.type == outputType) {
                        inputName = p.name;
                        break;
                    }
                }
            }
            if (inputName.empty()) return std::nullopt; // bypassed generator = empty
            const auto it = incoming.find(portKey(node.id, inputName));
            if (it == incoming.end()) return std::nullopt;
            source = it->second.first;
            sourcePort = it->second.second;
        }
        return std::nullopt;
    };

    std::vector<int> indegree(nodeCount, 0);
    std::vector<std::vector<size_t>> edges(nodeCount);
    for (const RawCable& cable : rawCables) {
        const std::optional<size_t> source = resolveSource(cable.from, cable.from_port);
        if (!source) continue;
        out.inputs[cable.to][cable.to_port] = *source;
        edges[*source].push_back(cable.to);
        ++indegree[cable.to];
    }

    std::queue<size_t> ready;
    for (size_t i = 0; i < indegree.size(); ++i)
        if (indegree[i] == 0) ready.push(i);
    while (!ready.empty()) {
        const size_t index = ready.front();
        ready.pop();
        out.order.push_back(index);
        for (size_t next : edges[index])
            if (--indegree[next] == 0) ready.push(next);
    }
    if (out.order.size() != graph.nodes.size()) {
        if (error) *error = "graph contains a cycle";
        return false;
    }
    return true;
}

} // namespace rona::core
