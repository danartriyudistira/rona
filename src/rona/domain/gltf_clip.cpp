#include "rona/domain/gltf_clip.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace rona::core {
namespace {

NodeGraphNode makeNode(NodeGraph& graph, uint32_t id, const char* type, float x, float y) {
    NodeGraphNode node;
    node.id = id;
    node.type = type;
    node.x = x;
    node.y = y;
    if (const NodeTypeSpec* spec = findNodeType(type)) node.params = defaultParams(*spec);
    graph.nodes.push_back(std::move(node));
    return graph.nodes.back();
}

void setParam(NodeGraph& graph, uint32_t id, const char* key, const json& value) {
    if (NodeGraphNode* node = graph.findNode(id)) node->params[key] = value;
}

} // namespace

bool isGltfAssetPath(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == "glb" || ext == "gltf";
}

Clip makeGltf3DClip(const std::string& assetPath, uint32_t width, uint32_t height, float bpm) {
    Clip clip;
    std::filesystem::path filePath(assetPath);
    clip.name = filePath.stem().string();
    if (clip.name.empty()) clip.name = "glTF 3D";

    NodeGraph graph;
    graph.version = 1;
    constexpr uint32_t kGltf = 1;
    constexpr uint32_t kGeo = 2;
    constexpr uint32_t kCamera = 3;
    constexpr uint32_t kKeyLight = 4;
    constexpr uint32_t kFillLight = 5;
    constexpr uint32_t kRender = 6;
    constexpr uint32_t kOutput = 7;
    constexpr uint32_t kEnvironment = 8;

    if (findNodeType("gltf_mesh")) {
        makeNode(graph, kGltf, "gltf_mesh", 40.0f, 40.0f);
        setParam(graph, kGltf, "path", assetPath);
        setParam(graph, kGltf, "animation", 0.0f);
        setParam(graph, kGltf, "anim_speed", 1.0f);
    }
    makeNode(graph, kGeo, "geo3d", 340.0f, 80.0f);
    setParam(graph, kGeo, "rot_x", -10.0f);
    setParam(graph, kGeo, "rot_y", 24.0f);

    makeNode(graph, kCamera, "camera3d", 40.0f, 300.0f);
    setParam(graph, kCamera, "pos_y", 0.8f);
    setParam(graph, kCamera, "pos_z", 3.8f);
    setParam(graph, kCamera, "fov", 42.0f);

    makeNode(graph, kKeyLight, "light3d", 320.0f, 330.0f);
    setParam(graph, kKeyLight, "type", std::string("directional"));
    setParam(graph, kKeyLight, "color", std::string("#FFFFFF"));
    setParam(graph, kKeyLight, "intensity", 2.2f);
    setParam(graph, kKeyLight, "dir_x", -0.35f);
    setParam(graph, kKeyLight, "dir_y", -0.9f);
    setParam(graph, kKeyLight, "dir_z", -0.6f);

    makeNode(graph, kFillLight, "light3d", 320.0f, 510.0f);
    setParam(graph, kFillLight, "type", std::string("point"));
    setParam(graph, kFillLight, "color", std::string("#80FFD2"));
    setParam(graph, kFillLight, "intensity", 1.8f);
    setParam(graph, kFillLight, "pos_x", -2.2f);
    setParam(graph, kFillLight, "pos_y", 1.4f);
    setParam(graph, kFillLight, "pos_z", 2.2f);

    makeNode(graph, kRender, "render3d", 640.0f, 150.0f);
    // Transparent background by default: the 3D object composites over the composition
    // / layer below instead of carrying an opaque dark plate.
    setParam(graph, kRender, "clear_color", std::string("#000000"));
    setParam(graph, kRender, "clear_alpha", 0.0f);
    setParam(graph, kRender, "environment_background", false);
    setParam(graph, kRender, "ambient", 0.22f);
    setParam(graph, kRender, "exposure", 1.05f);
    setParam(graph, kRender, "shadows", true);
    setParam(graph, kRender, "tone_map", std::string("aces"));

    makeNode(graph, kEnvironment, "color_field", 40.0f, 520.0f);
    setParam(graph, kEnvironment, "mode", std::string("gradient"));
    setParam(graph, kEnvironment, "color_a", std::string("#050810"));
    setParam(graph, kEnvironment, "color_b", std::string("#16324A"));
    setParam(graph, kEnvironment, "angle", 90.0f);

    makeNode(graph, kOutput, "output", 940.0f, 160.0f);

    graph.cables = {
        NodeGraphCable{kGltf, "out", kGeo, "mesh"},
        NodeGraphCable{kGltf, "material", kGeo, "material"},
        NodeGraphCable{kGeo, "out", kRender, "geo1"},
        NodeGraphCable{kCamera, "out", kRender, "camera"},
        NodeGraphCable{kKeyLight, "out", kRender, "light1"},
        NodeGraphCable{kFillLight, "out", kRender, "light2"},
        NodeGraphCable{kEnvironment, "out", kRender, "environment"},
        NodeGraphCable{kRender, "out", kOutput, "in"},
    };
    graph.setExposed(kGltf, "animation", true);
    graph.setExposed(kGltf, "emission", true);
    graph.setExposed(kRender, "exposure", true);
    // Publish the 3D object's full transform (location, rotation, scale) as Clip panel
    // sliders so the dropped glTF can be positioned without opening the Node Editor.
    for (const char* key : {"pos_x", "pos_y", "pos_z", "rot_x", "rot_y", "rot_z",
                            "scale", "scale_x", "scale_y", "scale_z"}) {
        graph.setExposed(kGeo, key, true);
    }

    json settings{{"graph", graph.toJson()},
                  {"width", width},
                  {"height", height},
                  {"bpm", bpm},
                  {"speed_percent", 100}};
    clip.source = json{{"id", "rona_nodes"},
                       {"type", "obs"},
                       {"label", "glTF 3D"},
                       {"settings", std::move(settings)}};
    ensureClipTransformNode(clip);
    return clip;
}

} // namespace rona::core
