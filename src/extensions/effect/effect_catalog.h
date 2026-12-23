#pragma once

#include <string>
#include <vector>

#include "rona/domain/model.h"

namespace rona::core {

/// One numeric parameter of an effect. Effect parameters are floats so they share the
/// modulation system with clip and node parameters.
struct EffectParamSpec {
    std::string key;
    std::string label;
    float minimum = 0.0f;
    float maximum = 1.0f;
    float default_value = 0.0f;
};

/// A named starting point of an effect, shown under the effect in the browser ("Blur ->
/// Soft"). Presets only replace values, the effect kind stays the same.
struct EffectPresetSpec {
    std::string id;
    std::string name;
    std::map<std::string, float> values;
};

/// Everything the UI and the renderer need to know about an effect kind. `kind` is also the
/// shader variant selected by the Rona FX filter.
struct EffectSpec {
    std::string kind;
    std::string label;
    std::string category; ///< "Color", "Blur", "Distort", ...
    std::vector<EffectParamSpec> params;
    std::vector<EffectPresetSpec> presets;
};

const std::vector<EffectSpec>& effectSpecs();
const EffectSpec* findEffectSpec(const std::string& kind);

/// A ready-to-add effect instance: every parameter at its default (or the preset value),
/// enabled, full mix.
Effect makeEffect(const EffectSpec& spec, const std::string& presetId = std::string());

} // namespace rona::core
