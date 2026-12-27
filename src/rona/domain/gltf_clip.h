#pragma once

#include <cstdint>
#include <string>

#include "rona/domain/model.h"

namespace rona::core {

/// Builds a node-composition 3D clip for a dropped glTF/GLB asset:
/// gltf_mesh -> geo3d (material), camera3d + 2 lights + gradient environment -> render3d ->
/// canonical transform -> output. The clip id stays 0; the grid assigns it on placement.
Clip makeGltf3DClip(const std::string& assetPath, uint32_t width, uint32_t height, float bpm);

/// True for .glb / .gltf file paths (case-insensitive).
bool isGltfAssetPath(const std::string& path);

} // namespace rona::core
