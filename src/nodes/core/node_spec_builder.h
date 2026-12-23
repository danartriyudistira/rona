#pragma once

#include <string>
#include <vector>

#include "nodes/core/node_graph.h"

namespace rona::core {

/// Small builders shared by node module spec files. `visualNode` auto-exposes every Float
/// parameter as a modulation input port, matching the Node Editor parameter pins.
NodeParamSpec floatParam(const char* key, const char* label, float minimum, float maximum,
                         float value);
NodeParamSpec boolParam(const char* key, const char* label, bool value);
NodeParamSpec textParam(const char* key, const char* label, const char* value);
NodeParamSpec colorParam(const char* key, const char* label, const char* value);
NodeParamSpec choiceParam(const char* key, const char* label, std::vector<std::string> choices,
                          const char* value);
NodeTypeSpec visualNode(std::string type, std::string label, std::vector<NodePortSpec> inputs,
                        std::vector<NodePortSpec> outputs = {{"out", NodePortType::Texture}},
                        std::vector<NodeParamSpec> params = {});
NodeTypeSpec audioNode(std::string type, std::string label, std::vector<NodePortSpec> inputs,
                       std::vector<NodePortSpec> outputs = {{"out", NodePortType::Audio}},
                       std::vector<NodeParamSpec> params = {});

} // namespace rona::core
