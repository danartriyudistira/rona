#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerParticleNodeSpecs(std::vector<NodeTypeSpec>& out) {
    // Particle pipeline nodes are temporarily hidden from the palette while their CPU/GPU
    // render path is rebuilt; legacy graphs still resolve the specs for compatibility.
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
    out.back().hidden = true;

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
    out.back().hidden = true;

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
    out.back().hidden = true;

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
    out.back().hidden = true;

    // Standalone GPU-ready/CPU-reference Particle Life source: self-contained stateful
    // simulation + renderer on one node (no point-cloud chain needed). Kept visible as its
    // own visual source while the older hidden particle pipeline nodes await their GPU
    // backend rebuild.
    out.push_back(visualNode(
        "particle_life", "Particle Life",
        {}, {{"out", NodePortType::Texture}},
        {floatParam("count", "Particles", 80.0f, 1600.0f, 800.0f),
         floatParam("types", "Types", 2.0f, 10.0f, 5.0f),
         floatParam("speed", "Speed", 0.1f, 3.0f, 1.0f),
         floatParam("damping", "Damping", 0.5f, 0.99f, 0.88f),
         floatParam("repulsion", "Repulsion Radius", 0.005f, 0.08f, 0.03f),
         floatParam("interaction", "Interaction Radius", 0.02f, 0.3f, 0.15f),
         floatParam("density_limit", "Density Limit", 0.0f, 8.0f, 6.0f),
         floatParam("force_scale", "Force Scale", 0.1f, 4.0f, 2.0f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f),
         floatParam("size", "Point Size", 0.5f, 16.0f, 3.0f),
         floatParam("opacity", "Opacity", 0.0f, 1.0f, 1.0f),
         floatParam("glow", "Glow", 0.0f, 1.0f, 0.55f),
         boolParam("additive", "Additive Blend", true),
         floatParam("background_opacity", "Backdrop Opacity", 0.0f, 1.0f, 0.0f),
         colorParam("background", "Background", "#05070B")}));

    // Control / utility nodes. They live in the audio domain so they can modulate audio
    // parameters too, and the visual evaluator computes them before the live-audio fast
    // path so they work in visual-only patches as well.

}

} // namespace rona::core
