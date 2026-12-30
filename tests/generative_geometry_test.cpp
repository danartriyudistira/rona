#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "nodes/core/node_graph.h"
#include "nodes/core/node_registry.h"
#include "nodes/modules/visual/3d/generative_geometry.h"

using namespace rona::generative;

namespace {

bool verticesValid(const TriangleMesh& mesh) {
    for (uint32_t idx : mesh.indices)
        if (idx >= mesh.positions.size()) return false;
    return true;
}

} // namespace

TEST_CASE("Voxelize turns a base mesh into a solid voxel grid and point cloud") {
    const TriangleMesh box = makeUnitBoxMesh();
    REQUIRE(box.vertexCount() == 24);
    REQUIRE(box.triangleCount() == 12);

    const VoxelGrid solid = voxelizeMesh(box, 8, true, 1.5f);
    REQUIRE_FALSE(solid.empty());
    CHECK(solid.sourceSize == Catch::Approx(1.5f));
    CHECK(solid.nx >= 8);
    CHECK(solid.ny >= 8);
    CHECK(solid.nz >= 8);
    CHECK(solid.solidCount() > 300);
    // Padded border stays empty so flood-fill can reach the exterior.
    CHECK_FALSE(solid.isSolid(0, 0, 0));
    CHECK_FALSE(solid.isSolid(solid.nx - 1, solid.ny - 1, solid.nz - 1));
    // A voxel center near the middle of the box is filled.
    CHECK(solid.isSolidAt({0.0f, 0.0f, 0.0f}));

    const VoxelGrid shell = voxelizeMesh(box, 8, false, 1.0f);
    REQUIRE_FALSE(shell.empty());
    CHECK(shell.solidCount() > 0);
    CHECK(shell.solidCount() < solid.solidCount());
    CHECK_FALSE(shell.isSolidAt({0.0f, 0.0f, 0.0f}));

    const PointCloud points = voxelGridPoints(solid, 2, 0.25f, 7u);
    REQUIRE_FALSE(points.points.empty());
    CHECK(points.sourceSize == Catch::Approx(1.5f));
    CHECK(points.points.size() <= solid.solidCount());
    for (const Vec3& p : points.points) {
        CHECK(std::isfinite(p.x));
        CHECK(std::fabs(p.x) <= 0.75f);
        CHECK(std::fabs(p.y) <= 0.75f);
        CHECK(std::fabs(p.z) <= 0.75f);
    }
}

TEST_CASE("Space colonization grows a branching skeleton inside the voxel cloud") {
    const TriangleMesh box = makeUnitBoxMesh();
    const VoxelGrid grid = voxelizeMesh(box, 8, true, 1.0f);
    const PointCloud cloud = voxelGridPoints(grid, 1, 0.0f, 3u);
    REQUIRE(cloud.points.size() > 50);

    const BranchSkeleton skeleton =
        spaceColonization(cloud, {-0.3f, -0.3f, -0.3f}, 0.06f, 0.28f, 0.09f, 220, 120);
    REQUIRE(skeleton.nodes.size() > 5);
    CHECK(skeleton.nodes.size() <= 220);
    CHECK(skeleton.nodes.front().parent == -1);
    for (size_t i = 1; i < skeleton.nodes.size(); ++i) {
        CHECK(skeleton.nodes[i].parent >= 0);
        CHECK(skeleton.nodes[i].parent < static_cast<int>(i));
        CHECK(length(skeleton.nodes[i].position - skeleton.nodes.front().position) < 2.0f);
    }

    const SdfField field = skeletonToSdf(skeleton, 24, 0.06f, 0.01f);
    REQUIRE_FALSE(field.empty());
    const float minValue =
        *std::min_element(field.values.begin(), field.values.end());
    const float maxValue =
        *std::max_element(field.values.begin(), field.values.end());
    CHECK(minValue < 0.0f);
    CHECK(maxValue > 0.0f);
    CHECK(field.sample(skeleton.nodes.front().position) < 0.05f);

    TriangleMesh mesh = sdfToMesh(field, 0.0f);
    REQUIRE(mesh.vertexCount() > 10);
    REQUIRE(mesh.triangleCount() > 10);
    CHECK(verticesValid(mesh));
    CHECK(mesh.positions.size() == mesh.normals.size());
    CHECK(mesh.positions.size() == mesh.uvs.size());
    bool hasNonZeroNormal = false;
    for (const Vec3& n : mesh.normals)
        if (length(n) > 0.5f) hasNonZeroNormal = true;
    CHECK(hasNonZeroNormal);

    TriangleMesh ao = applySdfAmbientOcclusion(mesh, field, 0.15f, 1.0f, 6);
    REQUIRE(ao.ao.size() == ao.positions.size());
    float minAo = 1.0f;
    float maxAo = 1.0f;
    for (float v : ao.ao) {
        CHECK(v >= 0.05f);
        CHECK(v <= 1.0f);
        minAo = std::min(minAo, v);
        maxAo = std::max(maxAo, v);
    }
    CHECK(minAo < 0.999f);
    CHECK(maxAo <= 1.0f);

    const VoxelGrid occ = voxelizeMesh(ao, 16, true, 1.0f);
    TriangleMesh voxelAo = applyVoxelAmbientOcclusion(mesh, occ, 0.12f, 1.0f, 6);
    REQUIRE(voxelAo.ao.size() == voxelAo.positions.size());
    for (float v : voxelAo.ao) {
        CHECK(v >= 0.05f);
        CHECK(v <= 1.0f);
    }
}

TEST_CASE("Generative geometry 3D node specs wire into a valid pipeline graph") {
    using namespace rona::core;
    struct Expected {
        const char* type;
        NodePortType inputType;
        const char* inputPort;
        NodePortType outputType;
    };
    const Expected expected[] = {
        {"voxelize", NodePortType::Mesh, "mesh", NodePortType::Voxels},
        {"voxel_points", NodePortType::Voxels, "voxels", NodePortType::Points},
        {"space_colonization", NodePortType::Points, "points", NodePortType::Branches},
        {"branch_sdf", NodePortType::Branches, "branches", NodePortType::Sdf},
        {"sdf_mesh", NodePortType::Sdf, "sdf", NodePortType::Mesh},
        {"mesh_ao", NodePortType::Mesh, "mesh", NodePortType::Mesh},
    };
    for (const Expected& e : expected) {
        const NodeTypeSpec* spec = findNodeType(e.type);
        REQUIRE(spec != nullptr);
        CHECK(spec->category == NodeCategory::Visual3D);
        CHECK(spec->domain == NodeDomain::Visual);
        bool hasInput = false;
        for (const NodePortSpec& p : spec->inputs)
            if (p.name == e.inputPort && p.type == e.inputType) hasInput = true;
        CHECK(hasInput);
        REQUIRE_FALSE(spec->outputs.empty());
        CHECK(spec->outputs.front().type == e.outputType);
    }

    NodeGraph g;
    auto add = [&g](const char* type) -> uint32_t {
        const NodeTypeSpec* spec = findNodeType(type);
        if (!spec) return 0;
        NodeGraphNode n;
        n.id = g.nextNodeId();
        n.type = type;
        n.params = defaultParams(*spec);
        g.nodes.push_back(std::move(n));
        return g.nodes.back().id;
    };
    const uint32_t mesh = add("mesh_primitive");
    const uint32_t voxelize = add("voxelize");
    const uint32_t points = add("voxel_points");
    const uint32_t colony = add("space_colonization");
    const uint32_t sdf = add("branch_sdf");
    const uint32_t sdfMesh = add("sdf_mesh");
    const uint32_t ao = add("mesh_ao");
    const uint32_t geo = add("geo3d");
    const uint32_t render = add("render3d");
    const uint32_t output = add("output");
    REQUIRE((mesh && voxelize && points && colony && sdf && sdfMesh && ao && geo && render &&
             output));
    g.cables = {
        {mesh, "out", voxelize, "mesh"},
        {voxelize, "out", points, "voxels"},
        {points, "out", colony, "points"},
        {colony, "out", sdf, "branches"},
        {sdf, "out", sdfMesh, "sdf"},
        {sdfMesh, "out", ao, "mesh"},
        {ao, "out", geo, "mesh"},
        {geo, "out", render, "geo1"},
        {render, "out", output, "in"},
    };
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(g, compiled, &error));
    CHECK(error.empty());
    CHECK(compiled.order.size() == g.nodes.size());
}
