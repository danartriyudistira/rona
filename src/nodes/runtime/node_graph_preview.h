#pragma once

#include <QImage>

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "nodes/core/node_graph.h"

namespace rona::render {

/// Renders a compiled node graph at preview size through the same visual pipeline as the
/// `rona_nodes` output source. Fills `output` with the final graph picture and `nodeImages`
/// with the picture produced by every visual node (keyed by node id), flattened over black
/// so editor cards match the composition output. Returns false when no visual node rendered.
bool renderNodeGraphPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                            double time, double beat, int width, int height, QImage& output,
                            std::unordered_map<uint32_t, QImage>& nodeImages);

/// One pickable 3D scene element exposed to the Node Editor scene viewport.
struct Preview3DObject {
    uint32_t nodeId = 0;
    int kind = 0; ///< 0 = geometry, 1 = light, 2 = camera
    float center[3] = {0.0f, 0.0f, 0.0f};
    float radius = 0.5f;
};

/// Scene metadata matching the rendered `render3d` image, used for click picking in the
/// Node Editor's interactive Scene Viewport.
struct Preview3DScene {
    bool valid = false;
    uint32_t renderNodeId = 0;
    float cameraPos[3] = {0.0f, 0.0f, 4.0f};
    float cameraTarget[3] = {0.0f, 0.0f, 0.0f};
    float fovDeg = 45.0f;
    float nearZ = 0.1f;
    float farZ = 100.0f;
    std::vector<Preview3DObject> objects;
};

/// Renders one `render3d` node (selected by `preferredRenderNodeId`, or the first render3d
/// node in the graph) at `width` x `height` and returns the matching scene metadata for
/// interactive picking. The rendered image keeps the node's alpha (not flattened to black).
bool renderScene3DPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                          double time, double beat, int width, int height,
                          uint32_t preferredRenderNodeId, QImage& output,
                          Preview3DScene& scene);

} // namespace rona::render
