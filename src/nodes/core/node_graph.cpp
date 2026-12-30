#include "nodes/core/node_graph.h"
#include "nodes/core/node_registry.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <optional>
#include <queue>
#include <sstream>
#include <unordered_set>

namespace rona::core {
namespace {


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

namespace {

std::atomic<bool>& engine3DEnabledFlag() {
    static std::atomic<bool> flag{true};
    return flag;
}

std::atomic<bool>& midiDawEnabledFlag() {
    static std::atomic<bool> flag{true};
    return flag;
}

const std::vector<NodeTypeSpec>& visibleNodeSpecs(bool include3D, bool includeDaw) {
    static const std::vector<NodeTypeSpec> all = [] {
        std::vector<NodeTypeSpec> out;
        for (const NodeTypeSpec& spec : NodeRegistry::instance().specs()) {
            if (!spec.hidden) out.push_back(spec);
        }
        return out;
    }();
    static const std::vector<NodeTypeSpec> without3D = [] {
        std::vector<NodeTypeSpec> out;
        for (const NodeTypeSpec& spec : NodeRegistry::instance().specs()) {
            if (!spec.hidden && spec.category != NodeCategory::Visual3D) out.push_back(spec);
        }
        return out;
    }();
    static const std::vector<NodeTypeSpec> withoutDaw = [] {
        std::vector<NodeTypeSpec> out;
        for (const NodeTypeSpec& spec : NodeRegistry::instance().specs()) {
            if (!spec.hidden && !isMidiDawNodeType(spec.type)) out.push_back(spec);
        }
        return out;
    }();
    static const std::vector<NodeTypeSpec> without3DAndDaw = [] {
        std::vector<NodeTypeSpec> out;
        for (const NodeTypeSpec& spec : NodeRegistry::instance().specs()) {
            if (!spec.hidden && spec.category != NodeCategory::Visual3D &&
                !isMidiDawNodeType(spec.type))
                out.push_back(spec);
        }
        return out;
    }();
    if (include3D && includeDaw) return all;
    if (include3D) return withoutDaw;
    if (includeDaw) return without3D;
    return without3DAndDaw;
}

} // namespace

bool engine3DEnabled() { return engine3DEnabledFlag().load(std::memory_order_relaxed); }
bool midiDawEnabled() { return midiDawEnabledFlag().load(std::memory_order_relaxed); }

void setEngine3DEnabled(bool enabled) {
    engine3DEnabledFlag().store(enabled, std::memory_order_relaxed);
}

void setMidiDawEnabled(bool enabled) {
    midiDawEnabledFlag().store(enabled, std::memory_order_relaxed);
}

bool isMidiDawNodeType(const std::string& type) {
    const NodeTypeSpec* spec = findNodeType(type);
    if (!spec) return false;
    if (spec->category == NodeCategory::Midi) return true;
    if (spec->category != NodeCategory::AudioInstrument) return false;
    // Oscillator, Noise (Audio) and media.audio are basic audio-mixer sources/lanes, not
    // MIDI-DAW instruments; keep them available when MIDI DAW is disabled.
    return type != "oscillator" && type != "audio_noise" && type != "media.audio";
}

const std::vector<NodeTypeSpec>& nodeTypeSpecs() {
    return visibleNodeSpecs(engine3DEnabled(), midiDawEnabled());
}

const NodeTypeSpec* findNodeType(const std::string& type) {
    return NodeRegistry::instance().find(type);
}

const char* nodeCategoryLabel(NodeCategory category) {
    switch (category) {
        case NodeCategory::VisualSource: return "VIS";
        case NodeCategory::VisualEffect: return "VFX";
        case NodeCategory::Visual3D: return "3D";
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

namespace {

std::string lowerAscii(std::string text) {
    for (char& c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

} // namespace

const char* nodePortTypeName(NodePortType type) {
    switch (type) {
        case NodePortType::Texture: return "Texture";
        case NodePortType::Audio: return "Audio";
        case NodePortType::Float: return "Float";
        case NodePortType::Midi: return "Midi";
        case NodePortType::Mesh: return "Mesh";
        case NodePortType::Material: return "Material";
        case NodePortType::Geometry: return "Geometry";
        case NodePortType::Camera: return "Camera";
        case NodePortType::Light: return "Light";
        case NodePortType::Timeline: return "Timeline";
        case NodePortType::Voxels: return "Voxels";
        case NodePortType::Points: return "Points";
        case NodePortType::Branches: return "Branches";
        case NodePortType::Sdf: return "Sdf";
    }
    return "Texture";
}

NodePortType nodePortTypeFromName(const std::string& name) {
    const std::string key = lowerAscii(name);
    if (key == "audio") return NodePortType::Audio;
    if (key == "float") return NodePortType::Float;
    if (key == "midi") return NodePortType::Midi;
    if (key == "mesh") return NodePortType::Mesh;
    if (key == "material") return NodePortType::Material;
    if (key == "geometry") return NodePortType::Geometry;
    if (key == "camera") return NodePortType::Camera;
    if (key == "light") return NodePortType::Light;
    if (key == "timeline") return NodePortType::Timeline;
    if (key == "voxels") return NodePortType::Voxels;
    if (key == "points") return NodePortType::Points;
    if (key == "branches") return NodePortType::Branches;
    if (key == "sdf") return NodePortType::Sdf;
    return NodePortType::Texture;
}

bool isContainerType(const std::string& type) { return type == "container"; }

std::vector<ContainerPortBinding> containerPortBindings(const NodeGraphNode& node,
                                                         bool outputs) {
    std::vector<ContainerPortBinding> result;
    if (!isContainerType(node.type) || !node.data.is_object()) return result;
    const char* key = outputs ? "outputs" : "inputs";
    const auto arrayIt = node.data.find(key);
    if (arrayIt == node.data.end() || !arrayIt->is_array()) return result;
    for (const json& item : *arrayIt) {
        if (!item.is_object()) continue;
        ContainerPortBinding binding;
        binding.name = jsonString(item, "name", std::string());
        if (binding.name.empty()) continue;
        binding.type = nodePortTypeFromName(jsonString(item, "type", "Texture"));
        uint32_t refNode = jsonUInt(item, "node", 0);
        if (refNode == 0) refNode = jsonUInt(item, outputs ? "source_node" : "target_node", 0);
        binding.node = refNode;
        binding.port = jsonString(item, "port", std::string());
        if (binding.port.empty())
            binding.port = jsonString(item, outputs ? "source_port" : "target_port", std::string());
        result.push_back(std::move(binding));
    }
    return result;
}

std::vector<NodePortSpec> nodeInputPorts(const NodeGraphNode& node) {
    if (isContainerType(node.type)) {
        std::vector<NodePortSpec> out;
        for (const ContainerPortBinding& binding : containerPortBindings(node, false))
            out.push_back(NodePortSpec{binding.name, binding.type});
        return out;
    }
    if (const NodeTypeSpec* spec = findNodeType(node.type)) return spec->inputs;
    return {};
}

std::vector<NodePortSpec> nodeOutputPorts(const NodeGraphNode& node) {
    if (isContainerType(node.type)) {
        std::vector<NodePortSpec> out;
        for (const ContainerPortBinding& binding : containerPortBindings(node, true))
            out.push_back(NodePortSpec{binding.name, binding.type});
        return out;
    }
    if (const NodeTypeSpec* spec = findNodeType(node.type)) return spec->outputs;
    return {};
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

namespace {

void collectGraphNodeMaxId(const json& graphJson, uint32_t& maxId) {
    if (!graphJson.is_object()) return;
    const auto nodesIt = graphJson.find("nodes");
    if (nodesIt == graphJson.end() || !nodesIt->is_array()) return;
    for (const json& item : *nodesIt) {
        if (!item.is_object()) continue;
        const auto idIt = item.find("id");
        if (idIt != item.end() && idIt->is_number_integer()) {
            const long long id = idIt->get<long long>();
            if (id > 0) maxId = std::max(maxId, static_cast<uint32_t>(id));
        }
        const auto dataIt = item.find("data");
        if (dataIt == item.end() || !dataIt->is_object()) continue;
        const auto graphIt = dataIt->find("graph");
        if (graphIt != dataIt->end() && graphIt->is_object())
            collectGraphNodeMaxId(*graphIt, maxId);
    }
}

} // namespace

uint32_t NodeGraph::nextNodeId() const {
    uint32_t maxId = 0;
    for (const NodeGraphNode& node : nodes) {
        maxId = std::max(maxId, node.id);
        if (!isContainerType(node.type) || !node.data.is_object()) continue;
        const auto graphIt = node.data.find("graph");
        if (graphIt != node.data.end() && graphIt->is_object())
            collectGraphNodeMaxId(*graphIt, maxId);
    }
    return maxId + 1;
}

NodeGraph NodeGraph::createDefault() {
    NodeGraph graph;
    NodeGraphNode field;
    field.id = 1;
    field.type = "color_field";
    field.x = 80.0f;
    field.y = 80.0f;
    if (const NodeTypeSpec* spec = findNodeType("color_field"))
        field.params = defaultParams(*spec);
    else
        field.params = json{{"mode", "solid"}, {"color", "#80FFD2"}};
    // Default clip graph pipeline: source (color_field) -> transform -> output. The
    // transform node mirrors the Clip panel transform so both panels edit one pipeline.
    NodeGraphNode transform;
    transform.id = 3;
    transform.type = "transform";
    transform.x = 240.0f;
    transform.y = 90.0f;
    if (const NodeTypeSpec* spec = findNodeType("transform"))
        transform.params = defaultParams(*spec);
    transform.data = json{{"clip_transform", true}};
    NodeGraphNode output;
    output.id = 2;
    output.type = "output";
    output.x = 400.0f;
    output.y = 120.0f;
    graph.nodes = {field, transform, output};
    graph.cables.push_back(NodeGraphCable{1, "out", 3, "in"});
    graph.cables.push_back(NodeGraphCable{3, "out", 2, "in"});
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

bool nodeIsDirectlyTimeDependent(const NodeGraphNode& node) {
    const json& params = node.params;
    if (node.type == "lfo" || node.type == "envelope" || node.type == "oscillator" ||
        node.type == "audio_noise" || node.type == "midi_in" ||
        node.type == "timer" || node.type == "math_op" ||
        node.type == "time_slider" || node.type == "fft_audio" ||
        node.type == "bassline_generator" ||
        node.type == "points_generator" || node.type == "particle_simulate" ||
        node.type == "orbit_camera" || node.type == "particle_render" ||
        node.type == "particle_life" ||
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
        return true;
    }
    if (node.type == "color_field") {
        const auto it = params.find("mode");
        const std::string mode =
            it != params.end() && it->is_string() ? it->get<std::string>() : "solid";
        if (mode == "checker") return !paramIsStaticSpeed(params, "speed");
        return false;
    }
    if (node.type == "solid" || node.type == "gradient" || node.type == "shape" ||
        node.type == "testcard" || node.type == "image" || node.type == "blend" ||
        node.type == "transform" || node.type == "color_map" ||
        node.type == "drop_shadow" || node.type == "output" ||
        node.type == "frame") {
        return false;
    }
    if (node.type == "container") {
        if (node.data.is_object() && node.data.value("bypass", false)) return false;
        if (!node.data.is_object()) return false;
        const auto graphIt = node.data.find("graph");
        if (graphIt == node.data.end() || !graphIt->is_object()) return false;
        const NodeGraph nested = NodeGraph::fromJson(*graphIt);
        return !nodeGraphIsStatic(nested);
    }
    if (node.type == "animation_transform") {
        if (node.data.is_object()) {
            const auto animIt = node.data.find("animation");
            if (animIt != node.data.end() && nodeAnimationActive(nodeAnimationFromJson(*animIt)))
                return true;
        }
        return false;
    }
    if (node.type == "checker" || node.type == "pattern" || node.type == "noise") {
        return !paramIsStaticSpeed(params, "speed");
    }
    if (node.type == "text") {
        const auto it = params.find("motion");
        const std::string motion =
            it != params.end() && it->is_string() ? it->get<std::string>() : "none";
        return motion != "none";
    }
    if (node.type == "hypercube") {
        if (!paramIsStaticSpeed(params, "speed")) return true;
        const auto it = params.find("bpm_sync");
        if (it != params.end() && it->is_boolean() && it->get<bool>()) return true;
        return false;
    }
    // strobe, particle morph and anything unknown are time dependent.
    return true;
}

bool nodeGraphIsStatic(const NodeGraph& graph) {
    for (const NodeGraphNode& node : graph.nodes) {
        if (nodeIsDirectlyTimeDependent(node)) return false;
    }
    return true;
}

bool compileNodeGraph(const NodeGraph& graph, CompiledGraph& out, std::string* error) {
    if (error) error->clear();
    out = CompiledGraph{};

    // 1. Validate the whole hierarchy first: IDs are globally unique across every Container
    //    level, node types are known, and each nested graph is parsed once for expansion.
    std::unordered_set<uint32_t> globalIds;
    std::unordered_map<uint32_t, NodeGraph> childGraphs;
    std::function<bool(const NodeGraph&, int)> collectHierarchy =
        [&](const NodeGraph& level, int depth) -> bool {
        if (depth > 64) {
            if (error) *error = "container nesting too deep";
            return false;
        }
        for (const NodeGraphNode& node : level.nodes) {
            if (node.id == 0) {
                if (error) *error = "node id 0";
                return false;
            }
            if (!globalIds.insert(node.id).second) {
                if (error) *error = "duplicate node id " + std::to_string(node.id);
                return false;
            }
            if (!findNodeType(node.type)) {
                if (error) *error = "unknown node type " + node.type;
                return false;
            }
            if (!isContainerType(node.type)) continue;
            NodeGraph child;
            if (node.data.is_object()) {
                const auto graphIt = node.data.find("graph");
                if (graphIt != node.data.end() && graphIt->is_object())
                    child = NodeGraph::fromJson(*graphIt);
            }
            const uint32_t childId = node.id;
            childGraphs.emplace(childId, child);
            if (!collectHierarchy(childGraphs.at(childId), depth + 1)) return false;
        }
        return true;
    };
    if (!collectHierarchy(graph, 0)) return false;

    enum class ResolveStatus { Ok, Drop, Invalid };
    struct Endpoint {
        uint32_t node = 0;
        std::string port;
    };
    auto portTypeOf = [](const std::vector<NodePortSpec>& ports, const std::string& name,
                         NodePortType* type) {
        for (const NodePortSpec& port : ports) {
            if (port.name == name) {
                if (type) *type = port.type;
                return true;
            }
        }
        return false;
    };
    auto isBypassedContainer = [](const NodeGraphNode* node) {
        return node && isContainerType(node->type) && node->data.is_object() &&
               node->data.value("bypass", false);
    };

    std::function<ResolveStatus(const NodeGraph&, uint32_t, const std::string&, bool, bool,
                                Endpoint&)>
        resolveEndpoint;
    std::function<ResolveStatus(const NodeGraph&, uint32_t, const std::string&, bool,
                                Endpoint&)>
        resolveSourceAtLevel;

    resolveEndpoint = [&](const NodeGraph& level, uint32_t nodeId, const std::string& port,
                          bool output, bool rootLevel, Endpoint& endpoint) -> ResolveStatus {
        const NodeGraphNode* node = level.findNode(nodeId);
        if (!node) return ResolveStatus::Invalid;
        if (isContainerType(node->type)) {
            if (isBypassedContainer(node) && output)
                return resolveSourceAtLevel(level, nodeId, port, rootLevel, endpoint);
            const std::vector<ContainerPortBinding> bindings =
                containerPortBindings(*node, output);
            const ContainerPortBinding* binding = nullptr;
            for (const ContainerPortBinding& candidate : bindings)
                if (candidate.name == port) {
                    binding = &candidate;
                    break;
                }
            if (!binding) return ResolveStatus::Invalid;
            if (binding->node == 0 || binding->port.empty()) return ResolveStatus::Invalid;
            const auto childIt = childGraphs.find(nodeId);
            if (childIt == childGraphs.end()) return ResolveStatus::Invalid;
            return resolveEndpoint(childIt->second, binding->node, binding->port, output, false,
                                   endpoint);
        }
        if (!rootLevel && node->type == "output") {
            if (!output) return ResolveStatus::Drop; // internal visual sink
            // A nested Output node is a pass-through: expose what feeds its `in` port.
            const NodeGraphCable* incoming = nullptr;
            for (const NodeGraphCable& cable : level.cables) {
                if (cable.to == nodeId && cable.to_port == "in") {
                    incoming = &cable;
                    break;
                }
            }
            if (!incoming) return ResolveStatus::Drop;
            return resolveSourceAtLevel(level, incoming->from, incoming->from_port, rootLevel,
                                        endpoint);
        }
        endpoint = Endpoint{nodeId, port};
        return ResolveStatus::Ok;
    };

    resolveSourceAtLevel = [&](const NodeGraph& level, uint32_t nodeId, const std::string& port,
                               bool rootLevel, Endpoint& endpoint) -> ResolveStatus {
        const NodeGraphNode* node = level.findNode(nodeId);
        if (!node) return ResolveStatus::Invalid;
        if (isBypassedContainer(node)) {
            // A bypassed Container passes a matching outer input straight through to its
            // output; nested children do not execute.
            NodePortType outType = NodePortType::Float;
            bool outFound = false;
            const std::vector<NodePortSpec> outPorts = nodeOutputPorts(*node);
            outFound = portTypeOf(outPorts, port, &outType);
            if (!outFound) return ResolveStatus::Invalid;
            const std::vector<NodePortSpec> inPorts = nodeInputPorts(*node);
            std::string match;
            for (const NodePortSpec& candidate : inPorts) {
                if (candidate.name == port && candidate.type == outType) {
                    match = candidate.name;
                    break;
                }
            }
            if (match.empty()) {
                for (const NodePortSpec& candidate : inPorts) {
                    if (candidate.type == outType) {
                        match = candidate.name;
                        break;
                    }
                }
            }
            if (match.empty()) return ResolveStatus::Drop;
            const NodeGraphCable* incoming = nullptr;
            for (const NodeGraphCable& cable : level.cables) {
                if (cable.to == nodeId && cable.to_port == match) {
                    incoming = &cable;
                    break;
                }
            }
            if (!incoming) return ResolveStatus::Drop;
            return resolveSourceAtLevel(level, incoming->from, incoming->from_port, rootLevel,
                                        endpoint);
        }
        return resolveEndpoint(level, nodeId, port, true, rootLevel, endpoint);
    };

    NodeGraph flat;
    flat.version = graph.version;
    flat.view = graph.view;

    std::function<bool(const NodeGraph&, bool, int)> emitGraph =
        [&](const NodeGraph& level, bool rootLevel, int depth) -> bool {
        if (depth > 64) {
            if (error) *error = "container nesting too deep";
            return false;
        }
        // Emit ordinary nodes of this level. Internal Output sinks are kept out of the
        // flattened graph; boundary mappings resolve through their input instead.
        for (const NodeGraphNode& node : level.nodes) {
            if (isContainerType(node.type)) continue;
            if (!rootLevel && node.type == "output") continue;
            flat.nodes.push_back(node);
        }
        // Recurse into active Container children.
        for (const NodeGraphNode& node : level.nodes) {
            if (!isContainerType(node.type) || isBypassedContainer(&node)) continue;
            const auto childIt = childGraphs.find(node.id);
            if (childIt == childGraphs.end()) continue;
            if (!emitGraph(childIt->second, false, depth + 1)) return false;
        }
        // Rewrite this level's cables through Container boundaries and nested Output
        // pass-throughs before handing them to the flat graph compiler.
        for (const NodeGraphCable& cable : level.cables) {
            const NodeGraphNode* fromNode = level.findNode(cable.from);
            const NodeGraphNode* toNode = level.findNode(cable.to);
            if (!fromNode || !toNode) {
                if (error) *error = "cable references a missing node";
                return false;
            }
            NodePortType fromType = NodePortType::Float;
            NodePortType toType = NodePortType::Float;
            if (!portTypeOf(nodeOutputPorts(*fromNode), cable.from_port, &fromType)) {
                if (error) *error = "cable references a missing port";
                return false;
            }
            if (!portTypeOf(nodeInputPorts(*toNode), cable.to_port, &toType)) {
                if (error) *error = "cable references a missing port";
                return false;
            }
            if (fromType != toType) {
                if (error) *error = "cable type mismatch";
                return false;
            }
            if (isBypassedContainer(toNode)) continue; // input consumed by pass-through only
            Endpoint source;
            Endpoint target;
            const ResolveStatus sourceStatus =
                resolveSourceAtLevel(level, cable.from, cable.from_port, rootLevel, source);
            if (sourceStatus == ResolveStatus::Invalid) {
                if (error)
                    *error = "container output port is not mapped: " +
                             std::to_string(cable.from) + "/" + cable.from_port;
                return false;
            }
            if (sourceStatus == ResolveStatus::Drop) continue;
            const ResolveStatus targetStatus = resolveEndpoint(level, cable.to, cable.to_port,
                                                               false, rootLevel, target);
            if (targetStatus == ResolveStatus::Invalid) {
                if (error)
                    *error = "container input port is not mapped: " +
                             std::to_string(cable.to) + "/" + cable.to_port;
                return false;
            }
            if (targetStatus == ResolveStatus::Drop) continue;
            flat.cables.push_back(
                NodeGraphCable{source.node, source.port, target.node, target.port});
        }
        return true;
    };
    if (!emitGraph(graph, true, 0)) return false;

    out.graph = std::move(flat);
    const NodeGraph& compiledGraph = out.graph;
    for (size_t i = 0; i < compiledGraph.nodes.size(); ++i) {
        const NodeGraphNode& node = compiledGraph.nodes[i];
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
    rawCables.reserve(compiledGraph.cables.size());
    for (const NodeGraphCable& cable : compiledGraph.cables) {
        const auto fromIt = out.index_by_id.find(cable.from);
        const auto toIt = out.index_by_id.find(cable.to);
        if (fromIt == out.index_by_id.end() || toIt == out.index_by_id.end()) {
            if (error) *error = "cable references a missing node";
            return false;
        }
        const NodeGraphNode& fromNode = compiledGraph.nodes[fromIt->second];
        const NodeGraphNode& toNode = compiledGraph.nodes[toIt->second];
        NodePortType fromType = NodePortType::Float;
        NodePortType toType = NodePortType::Float;
        if (!portTypeOf(nodeOutputPorts(fromNode), cable.from_port, &fromType) ||
            !portTypeOf(nodeInputPorts(toNode), cable.to_port, &toType)) {
            if (error) *error = "cable references a missing port";
            return false;
        }
        if (fromType != toType) {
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

    const NodeGraph& graphRef = compiledGraph;
    const size_t nodeCount = graphRef.nodes.size();
    out.bypassed.assign(nodeCount, 0);
    for (size_t i = 0; i < nodeCount; ++i) {
        const NodeGraphNode& node = graphRef.nodes[i];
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
        incoming[portKey(graphRef.nodes[cable.to].id, cable.to_port)] = {cable.from, cable.from_port};
    }
    auto resolveSource = [&](size_t source, std::string sourcePort) -> std::optional<size_t> {
        for (size_t guard = 0; guard <= nodeCount; ++guard) {
            if (source >= nodeCount) return std::nullopt;
            if (!out.bypassed[source]) return source;
            const NodeGraphNode& node = graphRef.nodes[source];
            if (node.type == "output") return std::nullopt; // bypassed sink = empty
            const std::vector<NodePortSpec> outputs = nodeOutputPorts(node);
            const std::vector<NodePortSpec> inputs = nodeInputPorts(node);
            NodePortType outputType = NodePortType::Float;
            bool outputFound = false;
            for (const NodePortSpec& p : outputs) {
                if (p.name == sourcePort) {
                    outputType = p.type;
                    outputFound = true;
                    break;
                }
            }
            if (!outputFound) return std::nullopt;
            std::string inputName;
            for (const NodePortSpec& p : inputs) {
                if (p.name == "in" && p.type == outputType) {
                    inputName = p.name;
                    break;
                }
            }
            if (inputName.empty()) {
                for (const NodePortSpec& p : inputs) {
                    if (p.name == "a" && p.type == outputType) {
                        inputName = p.name;
                        break;
                    }
                }
            }
            if (inputName.empty()) {
                for (const NodePortSpec& p : inputs) {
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
    if (out.order.size() != graphRef.nodes.size()) {
        if (error) *error = "graph contains a cycle";
        return false;
    }
    return true;
}

} // namespace rona::core
