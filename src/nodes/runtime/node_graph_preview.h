#pragma once

#include <QImage>

#include <cstdint>
#include <unordered_map>

#include "nodes/core/node_graph.h"

namespace rona::render {

/// Renders a compiled node graph at preview size through the same visual pipeline as the
/// `rona_nodes` output source. Fills `output` with the final graph picture and `nodeImages`
/// with the picture produced by every visual node (keyed by node id), flattened over black
/// so editor cards match the composition output. Returns false when no visual node rendered.
bool renderNodeGraphPreview(const core::CompiledGraph& compiled, uint64_t graphVersion,
                            double time, double beat, int width, int height, QImage& output,
                            std::unordered_map<uint32_t, QImage>& nodeImages);

} // namespace rona::render
