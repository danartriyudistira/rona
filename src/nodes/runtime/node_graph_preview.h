#pragma once

#include <QImage>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "nodes/core/node_graph.h"

namespace rona::render {

/// Reusable offline renderer for one cooked clip. Owns a private VisualRenderPool so
/// frame-by-frame bake jobs do not contend with the Node Editor's shared preview pool and
/// do not thrash its cached plan. Call `render` sequentially from one worker thread.
class NodeGraphFrameRenderer {
public:
    NodeGraphFrameRenderer();
    ~NodeGraphFrameRenderer();
    NodeGraphFrameRenderer(const NodeGraphFrameRenderer&) = delete;
    NodeGraphFrameRenderer& operator=(const NodeGraphFrameRenderer&) = delete;

    /// Renders the final graph output (same visual pipeline as `rona_nodes`, without
    /// per-node card images) with transparency preserved (ARGB32_Premultiplied, no black
    /// flood) for HAP Alpha cooking. Returns false when no visual output was produced.
    bool render(const core::CompiledGraph& compiled, uint64_t graphVersion, double time,
                double beat, int width, int height, QImage& output);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Renders a compiled node graph at preview size through the same visual pipeline as the
/// `rona_nodes` output source. Fills `output` with the final graph picture and `nodeImages`
/// with the picture produced by every visual node (keyed by node id), flattened over black
/// so editor cards match the composition output. Returns false when no visual node rendered.
bool renderNodeGraphPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                            double time, double beat, int width, int height, QImage& output,
                            std::unordered_map<uint32_t, QImage>& nodeImages);

/// Scene metadata matching the rendered `render3d` image (camera of the active render
/// node), returned for interactive 3D camera/light editor windows.
struct Preview3DScene {
    bool valid = false;
    uint32_t renderNodeId = 0;
    float cameraPos[3] = {0.0f, 0.0f, 4.0f};
    float cameraTarget[3] = {0.0f, 0.0f, 0.0f};
    float fovDeg = 45.0f;
    float nearZ = 0.1f;
    float farZ = 100.0f;
};

/// Renders one `render3d` node (selected by `preferredRenderNodeId`, or the first render3d
/// node in the graph) at `width` x `height` and returns the matching scene metadata. The
/// rendered image keeps the node's alpha (not flattened to black).
bool renderScene3DPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                          double time, double beat, int width, int height,
                          uint32_t preferredRenderNodeId, QImage& output,
                          Preview3DScene& scene);

} // namespace rona::render
