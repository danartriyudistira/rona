#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

using json = nlohmann::json;

enum class NodePortType {
    Texture,
    Audio,
    Float,
    Midi,
    Mesh,
    Material,
    Geometry,
    Camera,
    Light,
    Timeline,
    Voxels,
    Points,
    Branches,
    Sdf
};
enum class NodeDomain { Visual, Audio };

/// Operator family shown in the Node Editor picker, menus and card footer. Visual modules
/// are split into sources and FX, audio modules into instruments and FX, shared control /
/// I/O modules live under Utility, and MIDI generators/FX keep their own group.
enum class NodeCategory { VisualSource, VisualEffect, Visual3D, AudioInstrument, AudioEffect, Utility, Midi };

struct NodePortSpec {
    std::string name;
    NodePortType type = NodePortType::Float;
};

struct NodeParamSpec {
    enum class Type { Float, Color, Choice, Bool, Text };
    std::string key;
    std::string label;
    Type type = Type::Float;
    float minimum = 0.0f;
    float maximum = 1.0f;
    float default_value = 0.0f;
    bool default_bool = false;
    std::string default_text;
    std::vector<std::string> choices;
};

struct NodeTypeSpec {
    std::string type;
    std::string label;
    NodeDomain domain = NodeDomain::Visual;
    NodeCategory category = NodeCategory::VisualSource;
    std::vector<NodePortSpec> inputs;
    std::vector<NodePortSpec> outputs;
    std::vector<NodeParamSpec> params;
    /// Temporarily hidden from palettes and source pickers. Legacy graphs can still look
    /// the spec up with findNodeType() so saved projects keep parsing and compiling.
    bool hidden = false;
    /// Optional declarative add-on visual source renderer key (e.g. "grid"). Empty for
    /// built-in node types.
    std::string renderer;
};

/// All node types available to Rona Nodes. Kept in core so the editor, renderer and audio
/// runtime agree without duplicating metadata.
const std::vector<NodeTypeSpec>& nodeTypeSpecs();
const NodeTypeSpec* findNodeType(const std::string& type);

/// Runtime switch for the standalone 3D engine. When disabled, 3D modules are hidden from
/// palettes and render3d becomes a no-op; legacy graphs containing 3D nodes still compile.
bool engine3DEnabled();
void setEngine3DEnabled(bool enabled);

/// Runtime switch for the MIDI DAW foundation (MIDI clips, internal instruments, VST
/// instruments and DAW MIDI/instrument node modules). When disabled those palette modules
/// are hidden and the DAW audio runtime stays silent; video, audio FX and 3D still work.
bool midiDawEnabled();
void setMidiDawEnabled(bool enabled);
/// True for MIDI DAW-only node types (MIDI sequencing/routing and instrument modules).
/// Basic audio generators (oscillator/noise) and media.audio stay part of the always-on
/// audio mixer foundation even when the MIDI DAW toggle is off.
bool isMidiDawNodeType(const std::string& type);

/// Short label for a category ("VIS", "VFX", "INST", "AFX", "UTIL", "MIDI"), shared by
/// the picker and the node cards so both always agree.
const char* nodeCategoryLabel(NodeCategory category);

/// Builds the default parameter object for a node type.
json defaultParams(const NodeTypeSpec& spec);


struct NodeGraphNode {
    uint32_t id = 0;
    std::string type;
    float x = 0.0f;
    float y = 0.0f;
    /// Editor-only size. Zero means the type's compact default.
    float width = 0.0f;
    float height = 0.0f;
    json params = json::object();
    /// Structured, type-specific content (MIDI notes, audio-loop markers, ...).
    json data = json::object();
    bool operator==(const NodeGraphNode&) const = default;
};

/// Stable text form of a port type used by Container boundary port definitions.
const char* nodePortTypeName(NodePortType type);
NodePortType nodePortTypeFromName(const std::string& name);

/// One exposed boundary port of a Container node. `node` and `port` identify the internal
/// child node/port the boundary is wired to: an input forwards the outer cable into the
/// internal input port, an output exports the internal output port to outer consumers.
struct ContainerPortBinding {
    std::string name;
    NodePortType type = NodePortType::Texture;
    uint32_t node = 0;
    std::string port;
};

bool isContainerType(const std::string& type);
std::vector<ContainerPortBinding> containerPortBindings(const NodeGraphNode& node,
                                                         bool outputs);
/// Effective ports of any node (Container nodes expose their dynamic boundary ports).
std::vector<NodePortSpec> nodeInputPorts(const NodeGraphNode& node);
std::vector<NodePortSpec> nodeOutputPorts(const NodeGraphNode& node);

struct NodeGraphCable {
    uint32_t from = 0;
    std::string from_port;
    uint32_t to = 0;
    std::string to_port;
    bool operator==(const NodeGraphCable&) const = default;
};

struct NodeGraphView {
    float pan_x = 0.0f;
    float pan_y = 0.0f;
    float zoom = 1.0f;
    bool operator==(const NodeGraphView&) const = default;
};

/// A node parameter surfaced in the clip panel ("parameter stream"). The graph stores the
/// reference only: the node type owns the range, the clip owns base value and modulation.
struct NodeGraphExposed {
    uint32_t node = 0;
    std::string key;
    bool operator==(const NodeGraphExposed&) const = default;
};

struct NodeGraph {
    int version = 1;
    std::vector<NodeGraphNode> nodes;
    std::vector<NodeGraphCable> cables;
    /// Parameters the user chose to control from the clip panel.
    std::vector<NodeGraphExposed> exposed;
    /// Editor viewport, persisted with the patch so a project reopens where it was left.
    NodeGraphView view;

    bool operator==(const NodeGraph&) const = default;

    static NodeGraph fromJson(const json& value, std::string* error = nullptr);
    json toJson() const;
    const NodeGraphNode* findNode(uint32_t id) const;
    NodeGraphNode* findNode(uint32_t id);
    uint32_t nextNodeId() const;
    bool isExposed(uint32_t node, const std::string& key) const;
    void setExposed(uint32_t node, const std::string& key, bool exposed);
    /// A new graph with a Solid and an Output node, so a fresh source renders something.
    static NodeGraph createDefault();
};

/// Refreshes SVG nodes' `svg_document` from their `svg_path` live file, so projects keep
/// the latest edits made in the external SVG editor. Accepts a graph JSON object or a
/// serialized graph string. Returns true when at least one document changed.
bool syncSvgDocumentsFromFiles(json& graphJson);

/// --- Animation Transform node keyframes --------------------------------
/// Stored in `NodeGraphNode::data["animation"]` on an `animation_transform` node. Time is
/// in seconds on the global composition clock, matching the rest of the node renderer.
struct NodeKeyframe {
    double time = 0.0;
    double value = 0.0;
    std::string easing = "easeInOut"; ///< easing for the segment starting here
    bool operator==(const NodeKeyframe&) const = default;
};

struct NodeAnimationTrack {
    std::string property; ///< x, y, scale, rotation, opacity
    std::vector<NodeKeyframe> keys;
    bool operator==(const NodeAnimationTrack&) const = default;
};

struct NodeAnimation {
    double duration = 2.0; ///< one loop window in seconds
    bool loop = true;
    std::vector<NodeAnimationTrack> tracks;
    bool operator==(const NodeAnimation&) const = default;
};

/// Evaluated transform values for the Animation Transform node at one instant.
struct NodeAnimationValues {
    double x = 0.0;       ///< percent of node frame width
    double y = 0.0;       ///< percent of node frame height
    double scale = 100.0; ///< percent
    double rotation = 0.0; ///< degrees
    double opacity = 100.0; ///< percent
};

NodeAnimation nodeAnimationFromJson(const json& value);
json nodeAnimationToJson(const NodeAnimation& animation);
bool nodeAnimationActive(const NodeAnimation& animation);
bool nodeAnimationHasTrack(const NodeAnimation& animation, const std::string& property);
bool nodeAnimationIsProperty(const std::string& property);
double nodeAnimationDefaultValue(const std::string& property);
NodeAnimationValues evaluateNodeAnimation(const NodeAnimation& animation, double time);

/// Compiled view of a graph: validated cables and a topological evaluation order.
struct CompiledGraph {
    NodeGraph graph;
    std::vector<size_t> order; ///< node indices in dependency order
    std::unordered_map<uint32_t, size_t> index_by_id;
    /// to node index -> input port -> source node index (bypass chains already resolved)
    std::unordered_map<size_t, std::unordered_map<std::string, size_t>> inputs;
    /// node indices with data["bypass"]=true; renderers skip them (cables are rewired
    /// through the bypassed node at compile time).
    std::vector<uint8_t> bypassed;
};

/// True when the compiled graph marks node `index` as bypassed.
inline bool compiledNodeBypassed(const CompiledGraph& graph, size_t index) {
    return index < graph.bypassed.size() && graph.bypassed[index] != 0;
}

bool compileNodeGraph(const NodeGraph& graph, CompiledGraph& out, std::string* error = nullptr);

/// Minimal audio-only Node Instrument graph: MIDI Layer -> Synth -> Audio Output.
NodeGraph createNodeInstrumentGraph();

/// Adds a MIDI Layer node to an existing graph and auto-wires it to a synth / Audio Output
/// when those are missing or unconnected. Returns true when the graph changed.
bool ensureMidiLayerNode(NodeGraph& graph);

/// True when this node's own output can change over time (dynamic generator, audio/MIDI
/// modulation, active keyframes, or an unknown node type). Used both for whole-graph
/// static detection and for per-node visual cache invalidation.
bool nodeIsDirectlyTimeDependent(const NodeGraphNode& node);

/// True when the graph's picture cannot change over time (static generators and effects
/// only). Used by the renderer to keep one frame instead of re-rasterising it every tick.
bool nodeGraphIsStatic(const NodeGraph& graph);

} // namespace rona::core
