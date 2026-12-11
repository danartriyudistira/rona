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
