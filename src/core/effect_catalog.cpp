#include "core/effect_catalog.h"

namespace rona::core {
namespace {

EffectParamSpec param(const char* key, const char* label, float minimum, float maximum,
                      float fallback) {
    return EffectParamSpec{key, label, minimum, maximum, fallback};
}

EffectPresetSpec preset(const char* id, const char* name,
                        std::map<std::string, float> values) {
    return EffectPresetSpec{id, name, std::move(values)};
}

} // namespace

const std::vector<EffectSpec>& effectSpecs() {
    static const std::vector<EffectSpec> specs = [] {
        std::vector<EffectSpec> out;

        EffectSpec color;
        color.kind = "bright_contrast";
        color.label = "Bright.Contrast";
        color.category = "Color";
        color.params = {
            param("brightness", "Brightness", -1.0f, 1.0f, 0.0f),
            param("contrast", "Contrast", 0.0f, 2.0f, 1.0f),
            param("saturation", "Saturation", 0.0f, 2.0f, 1.0f),
            param("hue", "Hue", -180.0f, 180.0f, 0.0f),
        };
        color.presets = {
            preset("punchy", "Punchy",
                   {{"brightness", 0.04f}, {"contrast", 1.3f}, {"saturation", 1.2f}}),
            preset("mono", "Mono", {{"saturation", 0.0f}, {"contrast", 1.15f}}),
            preset("faded", "Faded",
                   {{"brightness", 0.12f}, {"contrast", 0.75f}, {"saturation", 0.6f}}),
        };
        out.push_back(color);

        EffectSpec blur;
        blur.kind = "blur";
        blur.label = "Blur";
        blur.category = "Blur";
        blur.params = {param("radius", "Radius", 0.0f, 48.0f, 8.0f)};
        blur.presets = {
            preset("tight", "Tight", {{"radius", 2.0f}}),
            preset("soft", "Soft", {{"radius", 9.0f}}),
            preset("wide", "Wide", {{"radius", 24.0f}}),
        };
        out.push_back(blur);

        EffectSpec bloom;
        bloom.kind = "bloom";
        bloom.label = "Bloom";
        bloom.category = "Blur";
        bloom.params = {
            param("threshold", "Threshold", 0.0f, 1.5f, 0.62f),
            param("intensity", "Intensity", 0.0f, 3.0f, 0.9f),
            param("radius", "Radius", 0.0f, 64.0f, 18.0f),
        };
        bloom.presets = {
            preset("subtle", "Subtle",
                   {{"threshold", 0.75f}, {"intensity", 0.6f}, {"radius", 12.0f}}),
            preset("heavy", "Heavy",
                   {{"threshold", 0.45f}, {"intensity", 1.8f}, {"radius", 28.0f}}),
            preset("dream", "Dream",
                   {{"threshold", 0.3f}, {"intensity", 1.2f}, {"radius", 40.0f}}),
        };
        out.push_back(bloom);

        EffectSpec rgb;
        rgb.kind = "rgb_delay";
        rgb.label = "Delay RGB";
        rgb.category = "Color";
        rgb.params = {
            param("offset_x", "Offset X", -80.0f, 80.0f, 6.0f),
            param("offset_y", "Offset Y", -80.0f, 80.0f, 0.0f),
            param("amount", "Amount", 0.0f, 1.0f, 1.0f),
        };
        rgb.presets = {
            preset("subtle", "Subtle", {{"offset_x", 3.0f}}),
            preset("wide", "Wide", {{"offset_x", 18.0f}, {"offset_y", 4.0f}}),
            preset("split", "Split", {{"offset_x", 34.0f}, {"offset_y", -10.0f}}),
        };
        out.push_back(rgb);

        EffectSpec displace;
        displace.kind = "displace";
        displace.label = "Displace";
        displace.category = "Distort";
        displace.params = {
            param("amount", "Amount", 0.0f, 0.15f, 0.02f),
            param("scale", "Scale", 0.5f, 30.0f, 4.0f),
            param("speed", "Speed", 0.0f, 3.0f, 0.3f),
            param("angle", "Angle", 0.0f, 360.0f, 0.0f),
        };
        displace.presets = {
            preset("ripple", "Ripple",
                   {{"amount", 0.015f}, {"scale", 8.0f}, {"speed", 0.6f}}),
            preset("waves", "Waves",
                   {{"amount", 0.03f}, {"scale", 2.5f}, {"speed", 0.25f}}),
            preset("glitch", "Glitch",
                   {{"amount", 0.06f}, {"scale", 20.0f}, {"speed", 1.4f}}),
        };
        out.push_back(displace);

        EffectSpec colorize;
        colorize.kind = "colorize";
        colorize.label = "Colorize";
        colorize.category = "Color";
        colorize.params = {
            param("hue", "Hue", 0.0f, 360.0f, 180.0f),
            param("saturation", "Saturation", 0.0f, 1.5f, 0.85f),
            param("strength", "Strength", 0.0f, 1.0f, 0.7f),
        };
        colorize.presets = {
            preset("warm", "Warm",
                   {{"hue", 28.0f}, {"saturation", 0.9f}, {"strength", 0.75f}}),
            preset("cold", "Cold",
                   {{"hue", 205.0f}, {"saturation", 0.8f}, {"strength", 0.7f}}),
            preset("duotone", "Duotone",
                   {{"hue", 300.0f}, {"saturation", 0.45f}, {"strength", 1.0f}}),
        };
        out.push_back(colorize);

        EffectSpec mirror;
        mirror.kind = "mirror";
        mirror.label = "Mirror";
        mirror.category = "Geometry";
        mirror.params = {
            param("x", "X", 0.0f, 1.0f, 0.5f),
            param("y", "Y", 0.0f, 1.0f, 0.5f),
            param("horizontal", "Horizontal", 0.0f, 1.0f, 1.0f),
            param("vertical", "Vertical", 0.0f, 1.0f, 0.0f),
            param("in_out", "In / Out", 0.0f, 1.0f, 0.0f),
            param("angle", "Angle", -180.0f, 180.0f, 0.0f),
            param("shift", "Slide", -1.0f, 1.0f, 0.0f),
        };
        mirror.presets = {
            preset("horizontal", "Horizontal",
                   {{"horizontal", 1.0f}, {"vertical", 0.0f}, {"angle", 0.0f}}),
            preset("vertical", "Vertical",
                   {{"horizontal", 0.0f}, {"vertical", 1.0f}, {"angle", 0.0f}}),
            preset("quad", "Quad Mirror",
                   {{"horizontal", 1.0f}, {"vertical", 1.0f}, {"angle", 0.0f}}),
            preset("diagonal", "Diagonal 45°",
                   {{"horizontal", 1.0f}, {"vertical", 0.0f}, {"angle", 45.0f}}),
            preset("diamond", "Diamond Quad",
                   {{"horizontal", 1.0f}, {"vertical", 1.0f}, {"angle", 45.0f}}),
        };
        out.push_back(mirror);

        EffectSpec cloner;
        cloner.kind = "cloner";
        cloner.label = "Cloner";
        cloner.category = "Geometry";
        cloner.params = {
            param("mode", "Mode (0=Grid 1=Linear 2=Radial)", 0.0f, 2.0f, 0.0f),
            param("clones", "Clones / Columns", 1.0f, 16.0f, 3.0f),
            param("rows", "Rows / Depth", 1.0f, 16.0f, 3.0f),
            param("scale", "Clone Scale", 0.15f, 2.5f, 1.0f),
            param("spread", "Spread / Radius", 0.0f, 1.0f, 0.0f),
            param("angle", "Angle", -180.0f, 180.0f, 0.0f),
            param("speed", "Speed", -2.0f, 2.0f, 0.0f),
            param("mirror_edges", "Mirror Tiles", 0.0f, 1.0f, 0.0f),
        };
        cloner.presets = {
            preset("grid_3x3", "Grid 3x3",
                   {{"mode", 0.0f}, {"clones", 3.0f}, {"rows", 3.0f}, {"scale", 1.0f}, {"spread", 0.0f}}),
            preset("mirror_grid", "Mirror Tile 4x4",
                   {{"mode", 0.0f}, {"clones", 4.0f}, {"rows", 4.0f}, {"scale", 1.0f}, {"mirror_edges", 1.0f}}),
            preset("brick_wall", "Brick Wall Scroll",
                   {{"mode", 0.0f}, {"clones", 4.0f}, {"rows", 4.0f}, {"scale", 1.0f}, {"spread", 0.5f}, {"speed", 0.35f}}),
            preset("linear_stack", "Linear Echo Stack",
                   {{"mode", 1.0f}, {"clones", 6.0f}, {"rows", 4.0f}, {"scale", 0.72f}, {"spread", 0.55f}, {"angle", 18.0f}}),
            preset("radial_ring", "Radial Ring 8",
                   {{"mode", 2.0f}, {"clones", 8.0f}, {"rows", 2.0f}, {"scale", 0.85f}, {"spread", 0.65f}, {"speed", 0.30f}}),
            preset("radial_12", "Radial Mandala 12",
                   {{"mode", 2.0f}, {"clones", 12.0f}, {"rows", 2.0f}, {"scale", 0.75f}, {"spread", 0.75f}, {"speed", -0.25f}}),
        };
        out.push_back(cloner);

        EffectSpec kaleidoscope;
        kaleidoscope.kind = "kaleidoscope";
        kaleidoscope.label = "Kaleidoscope";
        kaleidoscope.category = "Geometry";
        kaleidoscope.params = {
            param("angles", "Angles", 1.0f, 32.0f, 6.0f),
            param("rotation", "Rotation", -180.0f, 180.0f, 0.0f),
            param("zoom", "Zoom", 0.25f, 3.0f, 1.0f),
            param("source_angle", "Source Angle", -180.0f, 180.0f, 0.0f),
            param("speed", "Spin Speed", -2.0f, 2.0f, 0.20f),
            param("center_x", "Center X", 0.0f, 1.0f, 0.5f),
            param("center_y", "Center Y", 0.0f, 1.0f, 0.5f),
        };
        kaleidoscope.presets = {
            preset("hex_prism", "Hex Prism (6)",
                   {{"angles", 6.0f}, {"zoom", 1.0f}, {"speed", 0.20f}}),
            preset("octa_mandala", "Octa Mandala (8)",
                   {{"angles", 8.0f}, {"zoom", 1.15f}, {"source_angle", 30.0f}, {"speed", 0.18f}}),
            preset("crystal_12", "Crystal Star (12)",
                   {{"angles", 12.0f}, {"zoom", 0.85f}, {"speed", 0.32f}}),
            preset("tri_tunnel", "Triangle Tunnel (3)",
                   {{"angles", 3.0f}, {"zoom", 0.68f}, {"speed", 0.40f}}),
            preset("static_diamond", "Static Diamond (4)",
                   {{"angles", 4.0f}, {"rotation", 45.0f}, {"zoom", 1.0f}, {"speed", 0.0f}}),
        };
        out.push_back(kaleidoscope);

        return out;
    }();
    return specs;
}

const EffectSpec* findEffectSpec(const std::string& kind) {
    for (const EffectSpec& spec : effectSpecs())
        if (spec.kind == kind) return &spec;
    return nullptr;
}

Effect makeEffect(const EffectSpec& spec, const std::string& presetId) {
    Effect effect;
    effect.kind = spec.kind;
    effect.enabled = true;
    effect.mix.value = 1.0f;
    for (const EffectParamSpec& p : spec.params) {
        effect.params[p.key].value = p.default_value;
    }
    for (const EffectPresetSpec& entry : spec.presets) {
        if (entry.id != presetId) continue;
        for (const auto& [key, value] : entry.values) {
            if (effect.params.count(key)) effect.params[key].value = value;
        }
        break;
    }
    return effect;
}

} // namespace rona::core
