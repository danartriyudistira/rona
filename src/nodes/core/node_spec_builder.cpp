#include "nodes/core/node_spec_builder.h"

namespace rona::core {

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
                        std::vector<NodePortSpec> inputs, std::vector<NodePortSpec> outputs,
                        std::vector<NodeParamSpec> params) {
    // Every visual module without an existing node-level opacity control gets a generic
    // Alpha slider (0..1). The renderer post-multiplies the node output alpha by it, so any
    // generator/effect can be faded or made transparent without per-node plumbing.
    const bool skipAlpha =
        type == "output" || type == "clip_output" || type == "frame" ||
        type == "container" || type == "transform" || type == "animation_transform" ||
        type == "blend" || type == "svg" || type == "media.video" ||
        type == "media_clip" || type == "switcher";
    if (!skipAlpha) {
        bool hasAlpha = false;
        for (const NodeParamSpec& p : params)
            if (p.key == "alpha") hasAlpha = true;
        if (!hasAlpha) params.push_back(floatParam("alpha", "Alpha", 0.0f, 1.0f, 1.0f));
    }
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
                       std::vector<NodePortSpec> inputs, std::vector<NodePortSpec> outputs,
                       std::vector<NodeParamSpec> params) {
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


} // namespace rona::core
