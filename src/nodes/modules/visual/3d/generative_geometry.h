#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

namespace rona::generative {

/// Pure CPU generative-geometry pipeline used by the 3D Node Editor modules:
/// base mesh -> voxel grid -> point cloud -> space-colonization branches -> SDF ->
/// surface-nets mesh -> baked per-vertex ambient occlusion.
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

inline Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(const Vec3& v) { return std::sqrt(dot(v, v)); }
inline Vec3 normalize(const Vec3& v) {
    const float len = length(v);
    return len > 1e-8f ? v * (1.0f / len) : Vec3{};
}

struct TriangleMesh {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    std::vector<float> ao;
    std::vector<uint32_t> indices;
    float sourceSize = 1.0f;

    size_t vertexCount() const { return positions.size(); }
    size_t triangleCount() const { return indices.size() / 3; }
};

struct VoxelGrid {
    int nx = 0;
    int ny = 0;
    int nz = 0;
    Vec3 origin{};
    float cell = 0.0f;
    std::vector<uint8_t> solid;
    float sourceSize = 1.0f;

    bool empty() const { return nx <= 0 || ny <= 0 || nz <= 0 || cell <= 0.0f; }
    bool isSolid(int x, int y, int z) const;
    bool isSolidAt(const Vec3& p) const;
    Vec3 center(int x, int y, int z) const;
    size_t solidCount() const;
};

struct PointCloud {
    std::vector<Vec3> points;
    float sourceSize = 1.0f;
};

struct BranchSkeleton {
    struct Node {
        Vec3 position{};
        int parent = -1;
    };
    std::vector<Node> nodes;
    float sourceSize = 1.0f;
};

/// Signed distance field sampled on a regular grid (negative = inside).
struct SdfField {
    int nx = 0;
    int ny = 0;
    int nz = 0;
    Vec3 origin{};
    float cell = 0.0f;
    std::vector<float> values;
    float sourceSize = 1.0f;

    bool empty() const { return nx <= 0 || ny <= 0 || nz <= 0 || cell <= 0.0f; }
    float sample(const Vec3& p) const;
};

/// Axis-aligned box [-0.5, 0.5]^3 with flat-shaded faces; useful for tests/previews.
TriangleMesh makeUnitBoxMesh();

/// Solid/shell voxelization of a triangle mesh. The longest mesh axis is fitted to
/// `resolution` cells; the grid carries a one-cell empty border for flood fill.
VoxelGrid voxelizeMesh(const TriangleMesh& mesh, int resolution, bool fillInterior = true,
                       float sourceSize = 1.0f);

/// Samples the solid voxels into point attractors. `stride` > 1 takes every Nth voxel on
/// each axis; `jitter` adds deterministic sub-voxel offset.
PointCloud voxelGridPoints(const VoxelGrid& grid, int stride = 1, float jitter = 0.0f,
                           uint32_t seed = 7u);

/// Runions-style space colonization growing from `root` toward the point cloud.
BranchSkeleton spaceColonization(const PointCloud& points, const Vec3& root, float step,
                                 float influence, float kill, int maxNodes = 900,
                                 int maxIterations = 160);

/// Union of capsules around every branch segment converted to a smooth signed distance field.
SdfField skeletonToSdf(const BranchSkeleton& skeleton, int resolution, float radius,
                       float smoothness = 0.008f);

/// Surface-nets extraction from a signed distance field (negative inside). Triangulated,
/// normals from the SDF gradient, winding oriented outward.
TriangleMesh sdfToMesh(const SdfField& field, float iso = 0.0f);

/// IQ-style sampled occlusion along each vertex normal using the SDF.
TriangleMesh applySdfAmbientOcclusion(const TriangleMesh& mesh, const SdfField& field,
                                      float radius, float strength, int samples = 6);

/// Fallback AO for arbitrary meshes using a solid voxel grid as the occluder.
TriangleMesh applyVoxelAmbientOcclusion(const TriangleMesh& mesh, const VoxelGrid& grid,
                                        float radius, float strength, int samples = 6);

void recomputeNormals(TriangleMesh& mesh);

} // namespace rona::generative
