#pragma once

#include <vector>

#include "nodes/core/node_graph.h"

namespace rona::core {

/// Registers the generative 3D geometry node family (voxelization, voxel points,
/// space colonization, branch SDF, SDF meshing and baked ambient occlusion).
void registerGenerativeGeometryNodeSpecs(std::vector<NodeTypeSpec>& out);

} // namespace rona::core
