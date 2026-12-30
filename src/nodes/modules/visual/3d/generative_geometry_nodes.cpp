#include "nodes/modules/visual/3d/generative_geometry_nodes.h"

#include "nodes/core/node_spec_builder.h"

namespace rona::core {

void registerGenerativeGeometryNodeSpecs(std::vector<NodeTypeSpec>& out) {
    out.push_back(visualNode(
        "voxelize", "3D Voxelize",
        {{"mesh", NodePortType::Mesh}},
        {{"out", NodePortType::Voxels}},
        {floatParam("resolution", "Resolution", 4.0f, 64.0f, 32.0f),
         boolParam("fill", "Fill Interior", true)}));

    out.push_back(visualNode(
        "voxel_points", "Voxel Points",
        {{"voxels", NodePortType::Voxels}},
        {{"out", NodePortType::Points}},
        {floatParam("stride", "Point Stride", 1.0f, 8.0f, 2.0f),
         floatParam("jitter", "Jitter", 0.0f, 1.0f, 0.0f),
         floatParam("seed", "Seed", 0.0f, 999.0f, 7.0f)}));

    out.push_back(visualNode(
        "space_colonization", "Space Colonization",
        {{"points", NodePortType::Points}},
        {{"out", NodePortType::Branches}},
        {floatParam("root_x", "Root X", -1.0f, 1.0f, 0.0f),
         floatParam("root_y", "Root Y", -1.0f, 1.0f, -0.42f),
         floatParam("root_z", "Root Z", -1.0f, 1.0f, 0.0f),
         floatParam("step", "Step Size", 0.005f, 0.2f, 0.025f),
         floatParam("influence", "Influence Radius", 0.02f, 0.8f, 0.18f),
         floatParam("kill", "Kill Distance", 0.01f, 0.5f, 0.055f),
         floatParam("max_nodes", "Max Nodes", 50.0f, 2000.0f, 900.0f)}));

    out.push_back(visualNode(
        "branch_sdf", "Branches to SDF",
        {{"branches", NodePortType::Branches}},
        {{"out", NodePortType::Sdf}},
        {floatParam("resolution", "Resolution", 8.0f, 64.0f, 36.0f),
         floatParam("radius", "Branch Radius", 0.005f, 0.1f, 0.025f),
         floatParam("smoothness", "Smooth Blend", 0.0f, 0.05f, 0.008f)}));

    out.push_back(visualNode(
        "sdf_mesh", "SDF to 3D Mesh",
        {{"sdf", NodePortType::Sdf}},
        {{"out", NodePortType::Mesh}},
        {floatParam("iso", "Iso Level", -0.05f, 0.05f, 0.0f)}));

    out.push_back(visualNode(
        "mesh_ao", "Mesh Ambient Occlusion",
        {{"mesh", NodePortType::Mesh}},
        {{"out", NodePortType::Mesh}},
        {floatParam("strength", "AO Strength", 0.0f, 2.0f, 1.0f),
         floatParam("radius", "AO Radius", 0.01f, 0.5f, 0.12f),
         floatParam("samples", "AO Samples", 2.0f, 16.0f, 6.0f)}));
}

} // namespace rona::core
