#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerVisualFxNodeSpecs(std::vector<NodeTypeSpec>& out) {
    out.push_back(visualNode(
        "transform", "Transform", {{"in", NodePortType::Texture}},
        {{"out", NodePortType::Texture}},
        {floatParam("pos_x", "Position X", -200.0f, 200.0f, 0.0f),
         floatParam("pos_y", "Position Y", -200.0f, 200.0f, 0.0f),
         floatParam("scale", "Scale", 0.0f, 400.0f, 100.0f),
         floatParam("rotation", "Rotation", -180.0f, 180.0f, 0.0f),
         floatParam("scale_x", "Scale W", 0.0f, 400.0f, 100.0f),
         floatParam("scale_y", "Scale H", 0.0f, 400.0f, 100.0f),
         floatParam("anchor_x", "Anchor X", -1.0f, 1.0f, 0.0f),
         floatParam("anchor_y", "Anchor Y", -1.0f, 1.0f, 0.0f)}));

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
        "comic_ink", "Comic Ink & Halftone",
        {{"in", NodePortType::Texture},
         {"amount", NodePortType::Float}},
        {{"out", NodePortType::Texture}},
        {choiceParam("mode", "Print Style",
                     {"comic_ink", "ben_day_only", "acid_posterize"}, "comic_ink"),
         floatParam("amount", "Amount", 0.0f, 1.0f, 0.85f),
         floatParam("posterize", "Posterize Levels", 2.0f, 8.0f, 4.0f),
         floatParam("ink", "Ink Outline", 0.0f, 1.0f, 0.75f),
         floatParam("edge_width", "Edge Width", 0.5f, 6.0f, 1.5f),
         floatParam("halftone", "Ben-Day Dots", 0.0f, 1.0f, 0.55f),
         floatParam("dot_size", "Dot Spacing", 3.0f, 24.0f, 7.0f),
         floatParam("misregistration", "RGB Offset", 0.0f, 20.0f, 4.0f),
         colorParam("ink_color", "Ink Color", "#08080A"),
         colorParam("rim_color", "Neon Rim", "#FF2E93"),
         colorParam("tint_a", "Shadow Tint", "#120A2A"),
         colorParam("tint_b", "Highlight Tint", "#FFE600"),
         floatParam("threshold", "Ink Threshold", 0.05f, 0.6f, 0.22f)}));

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

}

} // namespace rona::core
