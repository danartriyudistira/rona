#include "nodes/modules/visual/3d/generative_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rona::generative {
namespace {

float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }

float smin(float a, float b, float k) {
    if (k <= 1e-6f) return std::min(a, b);
    const float h = clampf(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    return b * (1.0f - h) + a * h - k * h * (1.0f - h);
}

void boundsOf(const std::vector<Vec3>& points, Vec3& mn, Vec3& mx) {
    if (points.empty()) {
        mn = mx = Vec3{};
        return;
    }
    mn = mx = points.front();
    for (const Vec3& p : points) {
        mn.x = std::min(mn.x, p.x);
        mn.y = std::min(mn.y, p.y);
        mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x);
        mx.y = std::max(mx.y, p.y);
        mx.z = std::max(mx.z, p.z);
    }
}

float pointSegmentDistance(const Vec3& p, const Vec3& a, const Vec3& b) {
    const Vec3 ab = b - a;
    const float len2 = dot(ab, ab);
    if (len2 <= 1e-12f) return length(p - a);
    const float t = clampf(dot(p - a, ab) / len2, 0.0f, 1.0f);
    return length(p - (a + ab * t));
}

/// Separating-axis triangle / AABB overlap test. Triangle vertices are relative to the
/// box centre and the box is axis-aligned with half extents `h`.
bool triangleBoxOverlap(const Vec3& v0, const Vec3& v1, const Vec3& v2, const Vec3& h) {
    const Vec3 tri[3] = {v0, v1, v2};
    float mn[3], mx[3];
    for (int axis = 0; axis < 3; ++axis) {
        const float a = axis == 0 ? tri[0].x : (axis == 1 ? tri[0].y : tri[0].z);
        const float b = axis == 0 ? tri[1].x : (axis == 1 ? tri[1].y : tri[1].z);
        const float c = axis == 0 ? tri[2].x : (axis == 1 ? tri[2].y : tri[2].z);
        mn[axis] = std::min({a, b, c});
        mx[axis] = std::max({a, b, c});
        const float he = axis == 0 ? h.x : (axis == 1 ? h.y : h.z);
        if (mn[axis] > he || mx[axis] < -he) return false;
    }
    const Vec3 e0 = v1 - v0;
    const Vec3 e1 = v2 - v1;
    const Vec3 e2 = v0 - v2;
    const Vec3 normal = cross(e0, e1);
    if (length(normal) > 1e-10f) {
        const float d = dot(normal, v0);
        const float radius = h.x * std::fabs(normal.x) + h.y * std::fabs(normal.y) +
                             h.z * std::fabs(normal.z);
        if (std::fabs(d) > radius) return false;
    }
    const Vec3 edges[3] = {e0, e1, e2};
    const Vec3 boxAxes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const Vec3& edge : edges) {
        if (dot(edge, edge) < 1e-14f) continue;
        for (const Vec3& boxAxis : boxAxes) {
            const Vec3 axis = cross(edge, boxAxis);
            if (dot(axis, axis) < 1e-12f) continue;
            float pmin = std::numeric_limits<float>::max();
            float pmax = -std::numeric_limits<float>::max();
            for (const Vec3& v : tri) {
                const float p = dot(v, axis);
                pmin = std::min(pmin, p);
                pmax = std::max(pmax, p);
            }
            const float radius = h.x * std::fabs(axis.x) + h.y * std::fabs(axis.y) +
                                 h.z * std::fabs(axis.z);
            if (pmin > radius || pmax < -radius) return false;
        }
    }
    return true;
}

uint64_t cellKey(int x, int y, int z) {
    const uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(x + 32768)) & 0x1FFFFF;
    const uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(y + 32768)) & 0x1FFFFF;
    const uint64_t uz = static_cast<uint64_t>(static_cast<uint32_t>(z + 32768)) & 0x1FFFFF;
    return ux | (uy << 21) | (uz << 42);
}

Vec3 sdfGradient(const SdfField& field, const Vec3& p) {
    if (field.empty()) return {0.0f, 1.0f, 0.0f};
    const float e = field.cell * 0.5f;
    const float dx = field.sample({p.x + e, p.y, p.z}) - field.sample({p.x - e, p.y, p.z});
    const float dy = field.sample({p.x, p.y + e, p.z}) - field.sample({p.x, p.y - e, p.z});
    const float dz = field.sample({p.x, p.y, p.z + e}) - field.sample({p.x, p.y, p.z - e});
    const Vec3 g = normalize({dx, dy, dz});
    return (length(g) > 0.5f) ? g : Vec3{0.0f, 1.0f, 0.0f};
}

} // namespace

bool VoxelGrid::isSolid(int x, int y, int z) const {
    if (empty() || x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) return false;
    return solid[static_cast<size_t>(x) +
                 static_cast<size_t>(nx) *
                     (static_cast<size_t>(y) + static_cast<size_t>(ny) * static_cast<size_t>(z))] != 0;
}

Vec3 VoxelGrid::center(int x, int y, int z) const {
    return {origin.x + (static_cast<float>(x) + 0.5f) * cell,
            origin.y + (static_cast<float>(y) + 0.5f) * cell,
            origin.z + (static_cast<float>(z) + 0.5f) * cell};
}

bool VoxelGrid::isSolidAt(const Vec3& p) const {
    if (empty()) return false;
    const int x = static_cast<int>(std::floor((p.x - origin.x) / cell));
    const int y = static_cast<int>(std::floor((p.y - origin.y) / cell));
    const int z = static_cast<int>(std::floor((p.z - origin.z) / cell));
    return isSolid(x, y, z);
}

size_t VoxelGrid::solidCount() const {
    size_t count = 0;
    for (uint8_t v : solid) count += v ? 1u : 0u;
    return count;
}

float SdfField::sample(const Vec3& p) const {
    if (empty() || values.size() != static_cast<size_t>(nx) * static_cast<size_t>(ny) *
                                       static_cast<size_t>(nz))
        return 1.0f;
    const float maxX = origin.x + static_cast<float>(nx - 1) * cell;
    const float maxY = origin.y + static_cast<float>(ny - 1) * cell;
    const float maxZ = origin.z + static_cast<float>(nz - 1) * cell;
    const float ox = std::max({0.0f, origin.x - p.x, p.x - maxX});
    const float oy = std::max({0.0f, origin.y - p.y, p.y - maxY});
    const float oz = std::max({0.0f, origin.z - p.z, p.z - maxZ});
    if (ox > 0.0f || oy > 0.0f || oz > 0.0f) {
        const Vec3 q{clampf(p.x, origin.x, maxX), clampf(p.y, origin.y, maxY),
                     clampf(p.z, origin.z, maxZ)};
        const float inside = sample(q);
        return inside + std::sqrt(ox * ox + oy * oy + oz * oz);
    }
    const float gx = (p.x - origin.x) / cell;
    const float gy = (p.y - origin.y) / cell;
    const float gz = (p.z - origin.z) / cell;
    const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, nx - 2);
    const int y0 = std::clamp(static_cast<int>(std::floor(gy)), 0, ny - 2);
    const int z0 = std::clamp(static_cast<int>(std::floor(gz)), 0, nz - 2);
    const float fx = clampf(gx - static_cast<float>(x0), 0.0f, 1.0f);
    const float fy = clampf(gy - static_cast<float>(y0), 0.0f, 1.0f);
    const float fz = clampf(gz - static_cast<float>(z0), 0.0f, 1.0f);
    auto at = [&](int x, int y, int z) {
        return values[static_cast<size_t>(x) +
                      static_cast<size_t>(nx) *
                          (static_cast<size_t>(y) + static_cast<size_t>(ny) *
                                                        static_cast<size_t>(z))];
    };
    const float c000 = at(x0, y0, z0);
    const float c100 = at(x0 + 1, y0, z0);
    const float c010 = at(x0, y0 + 1, z0);
    const float c110 = at(x0 + 1, y0 + 1, z0);
    const float c001 = at(x0, y0, z0 + 1);
    const float c101 = at(x0 + 1, y0, z0 + 1);
    const float c011 = at(x0, y0 + 1, z0 + 1);
    const float c111 = at(x0 + 1, y0 + 1, z0 + 1);
    const float c00 = c000 + (c100 - c000) * fx;
    const float c10 = c010 + (c110 - c010) * fx;
    const float c01 = c001 + (c101 - c001) * fx;
    const float c11 = c011 + (c111 - c011) * fx;
    const float c0 = c00 + (c10 - c00) * fy;
    const float c1 = c01 + (c11 - c01) * fy;
    return c0 + (c1 - c0) * fz;
}

TriangleMesh makeUnitBoxMesh() {
    TriangleMesh m;
    m.sourceSize = 1.0f;
    const float h = 0.5f;
    auto face = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
        const uint32_t base = static_cast<uint32_t>(m.positions.size());
        for (const Vec3* p : {&a, &b, &c, &d}) {
            m.positions.push_back(*p);
            m.normals.push_back(n);
            m.ao.push_back(1.0f);
        }
        m.uvs.push_back({0.0f, 1.0f});
        m.uvs.push_back({1.0f, 1.0f});
        m.uvs.push_back({1.0f, 0.0f});
        m.uvs.push_back({0.0f, 0.0f});
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    face({h, -h, -h}, {h, h, -h}, {h, h, h}, {h, -h, h}, {1, 0, 0});
    face({-h, -h, h}, {-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-1, 0, 0});
    face({-h, h, -h}, {-h, h, h}, {h, h, h}, {h, h, -h}, {0, 1, 0});
    face({-h, -h, h}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {0, -1, 0});
    face({-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}, {0, 0, 1});
    face({h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}, {0, 0, -1});
    return m;
}

void recomputeNormals(TriangleMesh& mesh) {
    mesh.normals.assign(mesh.positions.size(), Vec3{});
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        if (ia >= mesh.positions.size() || ib >= mesh.positions.size() ||
            ic >= mesh.positions.size())
            continue;
        const Vec3 n = cross(mesh.positions[ib] - mesh.positions[ia],
                             mesh.positions[ic] - mesh.positions[ia]);
        mesh.normals[ia] = mesh.normals[ia] + n;
        mesh.normals[ib] = mesh.normals[ib] + n;
        mesh.normals[ic] = mesh.normals[ic] + n;
    }
    for (Vec3& n : mesh.normals) n = normalize(n);
    if (mesh.uvs.size() != mesh.positions.size()) mesh.uvs.assign(mesh.positions.size(), {});
    if (mesh.ao.size() != mesh.positions.size()) mesh.ao.assign(mesh.positions.size(), 1.0f);
}

VoxelGrid voxelizeMesh(const TriangleMesh& mesh, int resolution, bool fillInterior,
                       float sourceSize) {
    VoxelGrid grid;
    grid.sourceSize = sourceSize;
    if (mesh.positions.empty() || mesh.indices.size() < 3) return grid;
    resolution = std::clamp(resolution, 4, 64);
    Vec3 mn, mx;
    boundsOf(mesh.positions, mn, mx);
    const Vec3 size = mx - mn;
    const float maxExtent = std::max({size.x, size.y, size.z});
    if (maxExtent <= 1e-5f) return grid;
    const float cell = maxExtent / static_cast<float>(resolution);
    grid.cell = cell;
    grid.nx = std::max(3, static_cast<int>(std::ceil(size.x / cell)) + 2);
    grid.ny = std::max(3, static_cast<int>(std::ceil(size.y / cell)) + 2);
    grid.nz = std::max(3, static_cast<int>(std::ceil(size.z / cell)) + 2);
    grid.origin = {mn.x - cell, mn.y - cell, mn.z - cell};
    const size_t total = static_cast<size_t>(grid.nx) * static_cast<size_t>(grid.ny) *
                         static_cast<size_t>(grid.nz);
    grid.solid.assign(total, 0);
    auto indexOf = [&](int x, int y, int z) -> size_t {
        return static_cast<size_t>(x) +
               static_cast<size_t>(grid.nx) *
                   (static_cast<size_t>(y) + static_cast<size_t>(grid.ny) * static_cast<size_t>(z));
    };

    const Vec3 half{cell * 0.5f, cell * 0.5f, cell * 0.5f};
    for (size_t ti = 0; ti + 2 < mesh.indices.size(); ti += 3) {
        const uint32_t i0 = mesh.indices[ti], i1 = mesh.indices[ti + 1], i2 = mesh.indices[ti + 2];
        if (i0 >= mesh.positions.size() || i1 >= mesh.positions.size() ||
            i2 >= mesh.positions.size())
            continue;
        const Vec3 a = mesh.positions[i0], b = mesh.positions[i1], c = mesh.positions[i2];
        const float minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
        const float minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
        const float minZ = std::min({a.z, b.z, c.z}), maxZ = std::max({a.z, b.z, c.z});
        // Include both cells when a triangle coordinate lies exactly on a cell boundary
        // (the closed-box overlap test accepts touching).
        auto cellStart = [&](float v, float origin, int count) {
            return std::clamp(
                static_cast<int>(std::floor((v - origin) / cell - 1e-4f)), 0, count - 1);
        };
        auto cellEnd = [&](float v, float origin, int count) {
            return std::clamp(
                static_cast<int>(std::floor((v - origin) / cell + 1e-4f)), 0, count - 1);
        };
        const int x0 = cellStart(minX, grid.origin.x, grid.nx);
        const int x1 = cellEnd(maxX, grid.origin.x, grid.nx);
        const int y0 = cellStart(minY, grid.origin.y, grid.ny);
        const int y1 = cellEnd(maxY, grid.origin.y, grid.ny);
        const int z0 = cellStart(minZ, grid.origin.z, grid.nz);
        const int z1 = cellEnd(maxZ, grid.origin.z, grid.nz);
        for (int z = z0; z <= z1; ++z) {
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const Vec3 center = grid.center(x, y, z);
                    if (triangleBoxOverlap(a - center, b - center, c - center, half))
                        grid.solid[indexOf(x, y, z)] = 1;
                }
            }
        }
    }

    // The outermost one-cell ring is always outside the mesh. Triangle/AABB tests use
    // touching-as-overlap, so a triangle lying exactly on the bbox boundary can mark a
    // border cell; clear the ring before flood fill so the exterior is always connected.
    for (int z = 0; z < grid.nz; ++z) {
        for (int y = 0; y < grid.ny; ++y) {
            for (int x = 0; x < grid.nx; ++x) {
                if (x == 0 || y == 0 || z == 0 || x == grid.nx - 1 || y == grid.ny - 1 ||
                    z == grid.nz - 1)
                    grid.solid[indexOf(x, y, z)] = 0;
            }
        }
    }

    // Flood fill all empty cells reachable from the padded border; the rest is interior.
    std::vector<uint8_t> exterior(total, 0);
    std::vector<uint32_t> stack;
    stack.reserve(total / 4 + 16);
    auto pushExterior = [&](int x, int y, int z) {
        const size_t idx = indexOf(x, y, z);
        if (grid.solid[idx] || exterior[idx]) return;
        exterior[idx] = 1;
        stack.push_back(static_cast<uint32_t>(idx));
    };
    for (int z = 0; z < grid.nz; ++z) {
        for (int y = 0; y < grid.ny; ++y) {
            pushExterior(0, y, z);
            pushExterior(grid.nx - 1, y, z);
        }
    }
    for (int z = 0; z < grid.nz; ++z) {
        for (int x = 0; x < grid.nx; ++x) {
            pushExterior(x, 0, z);
            pushExterior(x, grid.ny - 1, z);
        }
    }
    for (int y = 0; y < grid.ny; ++y) {
        for (int x = 0; x < grid.nx; ++x) {
            pushExterior(x, y, 0);
            pushExterior(x, y, grid.nz - 1);
        }
    }
    const size_t nx = static_cast<size_t>(grid.nx);
    const size_t ny = static_cast<size_t>(grid.ny);
    while (!stack.empty()) {
        const uint32_t packed = stack.back();
        stack.pop_back();
        const int x = static_cast<int>(packed % nx);
        const int y = static_cast<int>((packed / nx) % ny);
        const int z = static_cast<int>(packed / (nx * ny));
        if (x > 0) pushExterior(x - 1, y, z);
        if (x + 1 < grid.nx) pushExterior(x + 1, y, z);
        if (y > 0) pushExterior(x, y - 1, z);
        if (y + 1 < grid.ny) pushExterior(x, y + 1, z);
        if (z > 0) pushExterior(x, y, z - 1);
        if (z + 1 < grid.nz) pushExterior(x, y, z + 1);
    }
    if (fillInterior) {
        for (size_t i = 0; i < total; ++i)
            grid.solid[i] = exterior[i] ? 0 : 1;
    }
    return grid;
}

PointCloud voxelGridPoints(const VoxelGrid& grid, int stride, float jitter, uint32_t seed) {
    PointCloud cloud;
    cloud.sourceSize = grid.sourceSize;
    if (grid.empty()) return cloud;
    stride = std::clamp(stride, 1, 16);
    jitter = clampf(jitter, 0.0f, 1.0f);
    for (int z = 0; z < grid.nz; ++z) {
        if (z % stride != 0) continue;
        for (int y = 0; y < grid.ny; ++y) {
            if (y % stride != 0) continue;
            for (int x = 0; x < grid.nx; ++x) {
                if (x % stride != 0 || !grid.isSolid(x, y, z)) continue;
                Vec3 p = grid.center(x, y, z);
                if (jitter > 0.0f) {
                    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^
                                 static_cast<uint32_t>(y) * 19349663u ^
                                 static_cast<uint32_t>(z) * 83492791u ^ (seed * 2654435761u);
                    auto nextRand = [&]() {
                        h = h * 1664525u + 1013904223u;
                        return (static_cast<float>(h & 0xFFFFu) / 65535.0f) - 0.5f;
                    };
                    const float amp = grid.cell * 0.4f * jitter;
                    p.x += nextRand() * amp;
                    p.y += nextRand() * amp;
                    p.z += nextRand() * amp;
                }
                cloud.points.push_back(p);
            }
        }
    }
    constexpr size_t kMaxPoints = 12000;
    if (cloud.points.size() > kMaxPoints) {
        std::vector<Vec3> sampled;
        sampled.reserve(kMaxPoints);
        const double step = static_cast<double>(cloud.points.size()) /
                            static_cast<double>(kMaxPoints);
        for (size_t i = 0; i < kMaxPoints; ++i) {
            const size_t idx = std::min(cloud.points.size() - 1,
                                        static_cast<size_t>(static_cast<double>(i) * step));
            sampled.push_back(cloud.points[idx]);
        }
        cloud.points = std::move(sampled);
    }
    return cloud;
}

BranchSkeleton spaceColonization(const PointCloud& points, const Vec3& root, float step,
                                 float influence, float kill, int maxNodes,
                                 int maxIterations) {
    BranchSkeleton skeleton;
    skeleton.sourceSize = points.sourceSize;
    step = clampf(step, 0.001f, 0.5f);
    influence = clampf(influence, step, 2.0f);
    kill = clampf(kill, step * 0.25f, influence);
    maxNodes = std::clamp(maxNodes, 8, 4000);
    maxIterations = std::clamp(maxIterations, 1, 400);
    if (points.points.empty()) return skeleton;

    skeleton.nodes.push_back({root, -1});
    std::vector<uint8_t> alive(points.points.size(), 1);
    size_t aliveCount = points.points.size();
    std::unordered_map<uint64_t, std::vector<int>> treeGrid;
    treeGrid.reserve(static_cast<size_t>(maxNodes) * 2);

    for (int iteration = 0; iteration < maxIterations && aliveCount > 0; ++iteration) {
        if (static_cast<int>(skeleton.nodes.size()) >= maxNodes) break;
        const float gridSize = std::max(influence, 1e-4f);
        treeGrid.clear();
        for (int i = 0; i < static_cast<int>(skeleton.nodes.size()); ++i) {
            const Vec3 p = skeleton.nodes[static_cast<size_t>(i)].position;
            const int cx = static_cast<int>(std::floor(p.x / gridSize));
            const int cy = static_cast<int>(std::floor(p.y / gridSize));
            const int cz = static_cast<int>(std::floor(p.z / gridSize));
            treeGrid[cellKey(cx, cy, cz)].push_back(i);
        }
        const float influence2 = influence * influence;
        const float kill2 = kill * kill;
        std::vector<Vec3> dirs(skeleton.nodes.size(), Vec3{});
        std::vector<int> counts(skeleton.nodes.size(), 0);
        for (size_t ai = 0; ai < points.points.size(); ++ai) {
            if (!alive[ai]) continue;
            const Vec3 a = points.points[ai];
            const int cx = static_cast<int>(std::floor(a.x / gridSize));
            const int cy = static_cast<int>(std::floor(a.y / gridSize));
            const int cz = static_cast<int>(std::floor(a.z / gridSize));
            int best = -1;
            float bestD2 = influence2;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        auto it = treeGrid.find(cellKey(cx + dx, cy + dy, cz + dz));
                        if (it == treeGrid.end()) continue;
                        for (int ni : it->second) {
                            const Vec3 delta = a - skeleton.nodes[static_cast<size_t>(ni)].position;
                            const float d2 = dot(delta, delta);
                            if (d2 < bestD2) {
                                bestD2 = d2;
                                best = ni;
                            }
                        }
                    }
                }
            }
            if (best < 0) continue;
            if (bestD2 <= kill2) {
                alive[ai] = 0;
                --aliveCount;
                continue;
            }
            const Vec3 delta = a - skeleton.nodes[static_cast<size_t>(best)].position;
            dirs[static_cast<size_t>(best)] = dirs[static_cast<size_t>(best)] + normalize(delta);
            ++counts[static_cast<size_t>(best)];
        }
        int added = 0;
        const size_t oldCount = skeleton.nodes.size();
        for (size_t i = 0; i < oldCount && static_cast<int>(skeleton.nodes.size()) < maxNodes;
             ++i) {
            if (counts[i] <= 0) continue;
            const Vec3 dir = normalize(dirs[i]);
            if (length(dir) < 1e-5f) continue;
            const Vec3 nextPos = skeleton.nodes[i].position + dir * step;
            skeleton.nodes.push_back({nextPos, static_cast<int>(i)});
            ++added;
        }
        if (added == 0) break;
    }
    return skeleton;
}

SdfField skeletonToSdf(const BranchSkeleton& skeleton, int resolution, float radius,
                       float smoothness) {
    SdfField field;
    field.sourceSize = skeleton.sourceSize;
    if (skeleton.nodes.empty()) return field;
    resolution = std::clamp(resolution, 8, 64);
    radius = clampf(radius, 0.002f, 2.0f);
    smoothness = clampf(smoothness, 0.0f, 1.0f);
    std::vector<Vec3> positions;
    positions.reserve(skeleton.nodes.size());
    for (const auto& n : skeleton.nodes) positions.push_back(n.position);
    Vec3 mn, mx;
    boundsOf(positions, mn, mx);
    const Vec3 size = mx - mn;
    const float longest = std::max({size.x, size.y, size.z, radius * 2.0f});
    const float margin = std::max(radius * 2.5f, longest * 0.06f);
    mn = mn - Vec3{margin, margin, margin};
    mx = mx + Vec3{margin, margin, margin};
    const Vec3 padded = mx - mn;
    const float maxDimension = std::max({padded.x, padded.y, padded.z});
    const float cell = maxDimension / static_cast<float>(resolution);
    field.cell = cell;
    field.origin = mn;
    field.nx = std::max(2, static_cast<int>(std::ceil(padded.x / cell)) + 1);
    field.ny = std::max(2, static_cast<int>(std::ceil(padded.y / cell)) + 1);
    field.nz = std::max(2, static_cast<int>(std::ceil(padded.z / cell)) + 1);
    const size_t total = static_cast<size_t>(field.nx) * static_cast<size_t>(field.ny) *
                         static_cast<size_t>(field.nz);
    field.values.resize(total, 0.0f);

    struct Segment {
        Vec3 a;
        Vec3 b;
        bool pointOnly = false;
    };
    std::vector<Segment> segments;
    segments.reserve(skeleton.nodes.size());
    for (size_t i = 0; i < skeleton.nodes.size(); ++i) {
        const auto& node = skeleton.nodes[i];
        if (node.parent >= 0 && node.parent < static_cast<int>(skeleton.nodes.size())) {
            segments.push_back({skeleton.nodes[static_cast<size_t>(node.parent)].position,
                                node.position, false});
        } else {
            segments.push_back({node.position, node.position, true});
        }
    }
    size_t write = 0;
    for (int z = 0; z < field.nz; ++z) {
        const float pz = field.origin.z + static_cast<float>(z) * cell;
        for (int y = 0; y < field.ny; ++y) {
            const float py = field.origin.y + static_cast<float>(y) * cell;
            for (int x = 0; x < field.nx; ++x) {
                const Vec3 p{field.origin.x + static_cast<float>(x) * cell, py, pz};
                float d = std::numeric_limits<float>::max();
                for (const Segment& seg : segments) {
                    const float value =
                        seg.pointOnly ? length(p - seg.a) - radius
                                      : pointSegmentDistance(p, seg.a, seg.b) - radius;
                    d = (d == std::numeric_limits<float>::max())
                            ? value
                            : (smoothness > 1e-6f ? smin(d, value, smoothness)
                                                  : std::min(d, value));
                }
                field.values[write++] = d;
            }
        }
    }
    return field;
}

TriangleMesh sdfToMesh(const SdfField& field, float iso) {
    TriangleMesh mesh;
    mesh.sourceSize = field.sourceSize;
    if (field.empty() || field.values.size() != static_cast<size_t>(field.nx) *
                                                      static_cast<size_t>(field.ny) *
                                                      static_cast<size_t>(field.nz))
        return mesh;
    const int nx = field.nx, ny = field.ny, nz = field.nz;
    const int cxCount = nx - 1, cyCount = ny - 1, czCount = nz - 1;
    if (cxCount <= 0 || cyCount <= 0 || czCount <= 0) return mesh;
    auto valueAt = [&](int x, int y, int z) -> float {
        return field.values[static_cast<size_t>(x) +
                            static_cast<size_t>(nx) *
                                (static_cast<size_t>(y) + static_cast<size_t>(ny) *
                                                              static_cast<size_t>(z))];
    };
    auto cellVertexIndex = [&](int x, int y, int z) -> int {
        return static_cast<int>(static_cast<size_t>(x) +
                                static_cast<size_t>(cxCount) *
                                    (static_cast<size_t>(y) + static_cast<size_t>(cyCount) *
                                                                  static_cast<size_t>(z)));
    };
    std::vector<int> cellVertices(static_cast<size_t>(cxCount) * static_cast<size_t>(cyCount) *
                                      static_cast<size_t>(czCount),
                                  -1);
    static constexpr int kCornerX[8] = {0, 1, 0, 1, 0, 1, 0, 1};
    static constexpr int kCornerY[8] = {0, 0, 1, 1, 0, 0, 1, 1};
    static constexpr int kCornerZ[8] = {0, 0, 0, 0, 1, 1, 1, 1};
    static constexpr int kEdgeA[12] = {0, 2, 4, 6, 0, 1, 4, 5, 0, 1, 2, 3};
    static constexpr int kEdgeB[12] = {1, 3, 5, 7, 2, 3, 6, 7, 4, 5, 6, 7};

    for (int z = 0; z < czCount; ++z) {
        for (int y = 0; y < cyCount; ++y) {
            for (int x = 0; x < cxCount; ++x) {
                float vals[8];
                int mask = 0;
                for (int c = 0; c < 8; ++c) {
                    vals[c] = valueAt(x + kCornerX[c], y + kCornerY[c], z + kCornerZ[c]);
                    if (vals[c] < iso) mask |= (1 << c);
                }
                if (mask == 0 || mask == 255) continue;
                Vec3 sum{};
                int crossings = 0;
                for (int e = 0; e < 12; ++e) {
                    const int ca = kEdgeA[e], cb = kEdgeB[e];
                    const bool ina = vals[ca] < iso;
                    const bool inb = vals[cb] < iso;
                    if (ina == inb) continue;
                    const float denom = vals[cb] - vals[ca];
                    const float t = std::fabs(denom) > 1e-8f
                                        ? clampf((iso - vals[ca]) / denom, 0.0f, 1.0f)
                                        : 0.5f;
                    const Vec3 pa{static_cast<float>(x + kCornerX[ca]),
                                  static_cast<float>(y + kCornerY[ca]),
                                  static_cast<float>(z + kCornerZ[ca])};
                    const Vec3 pb{static_cast<float>(x + kCornerX[cb]),
                                  static_cast<float>(y + kCornerY[cb]),
                                  static_cast<float>(z + kCornerZ[cb])};
                    sum = sum + (pa + (pb - pa) * t);
                    ++crossings;
                }
                if (crossings == 0) continue;
                const Vec3 local = sum * (1.0f / static_cast<float>(crossings));
                const Vec3 world = field.origin +
                                   Vec3{local.x * field.cell, local.y * field.cell,
                                        local.z * field.cell};
                const int vertexIndex = static_cast<int>(mesh.positions.size());
                cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z))] = vertexIndex;
                mesh.positions.push_back(world);
                mesh.normals.push_back(sdfGradient(field, world));
                mesh.uvs.push_back({0.0f, 0.0f});
                mesh.ao.push_back(1.0f);
            }
        }
    }
    if (mesh.positions.empty()) return mesh;

    auto addQuad = [&](int ca, int cb, int cc, int cd) {
        if (ca < 0 || cb < 0 || cc < 0 || cd < 0) return;
        Vec3 a = mesh.positions[static_cast<size_t>(ca)];
        Vec3 b = mesh.positions[static_cast<size_t>(cb)];
        Vec3 c = mesh.positions[static_cast<size_t>(cc)];
        Vec3 d = mesh.positions[static_cast<size_t>(cd)];
        Vec3 n = cross(c - a, d - b);
        if (dot(n, n) < 1e-14f) {
            n = cross(b - a, c - a);
            if (dot(n, n) < 1e-14f) return;
        }
        const Vec3 centroid = (a + b + c + d) * 0.25f;
        const Vec3 g = sdfGradient(field, centroid);
        if (dot(n, g) < 0.0f) {
            std::swap(b, d);
            std::swap(cb, cd);
        }
        mesh.indices.insert(mesh.indices.end(),
                            {static_cast<uint32_t>(ca), static_cast<uint32_t>(cb),
                             static_cast<uint32_t>(cc), static_cast<uint32_t>(ca),
                             static_cast<uint32_t>(cc), static_cast<uint32_t>(cd)});
    };

    // X-directed grid edges: four surrounding cells in the YZ plane.
    for (int z = 1; z < nz - 1; ++z) {
        for (int y = 1; y < ny - 1; ++y) {
            for (int x = 0; x < nx - 1; ++x) {
                if ((valueAt(x, y, z) < iso) == (valueAt(x + 1, y, z) < iso)) continue;
                addQuad(cellVertices[static_cast<size_t>(cellVertexIndex(x, y - 1, z - 1))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z - 1))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y - 1, z))]);
            }
        }
    }
    // Y-directed grid edges: four surrounding cells in the XZ plane.
    for (int z = 1; z < nz - 1; ++z) {
        for (int y = 0; y < ny - 1; ++y) {
            for (int x = 1; x < nx - 1; ++x) {
                if ((valueAt(x, y, z) < iso) == (valueAt(x, y + 1, z) < iso)) continue;
                addQuad(cellVertices[static_cast<size_t>(cellVertexIndex(x - 1, y, z - 1))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z - 1))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x - 1, y, z))]);
            }
        }
    }
    // Z-directed grid edges: four surrounding cells in the XY plane.
    for (int z = 0; z < nz - 1; ++z) {
        for (int y = 1; y < ny - 1; ++y) {
            for (int x = 1; x < nx - 1; ++x) {
                if ((valueAt(x, y, z) < iso) == (valueAt(x, y, z + 1) < iso)) continue;
                addQuad(cellVertices[static_cast<size_t>(cellVertexIndex(x - 1, y - 1, z))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y - 1, z))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x, y, z))],
                        cellVertices[static_cast<size_t>(cellVertexIndex(x - 1, y, z))]);
            }
        }
    }

    Vec3 mn, mx;
    boundsOf(mesh.positions, mn, mx);
    const float sx = std::max(1e-5f, mx.x - mn.x);
    const float sz = std::max(1e-5f, mx.z - mn.z);
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        mesh.uvs[i] = {(mesh.positions[i].x - mn.x) / sx, (mesh.positions[i].z - mn.z) / sz};
    }
    return mesh;
}

TriangleMesh applySdfAmbientOcclusion(const TriangleMesh& mesh, const SdfField& field,
                                      float radius, float strength, int samples) {
    TriangleMesh out = mesh;
    out.ao.assign(out.positions.size(), 1.0f);
    if (mesh.positions.empty() || field.empty() || strength <= 1e-4f) return out;
    radius = std::max(radius, field.cell * 1.5f);
    samples = std::clamp(samples, 2, 16);
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        const Vec3 p = mesh.positions[i];
        Vec3 n = i < mesh.normals.size() ? normalize(mesh.normals[i]) : Vec3{};
        if (length(n) < 0.5f) n = sdfGradient(field, p);
        float occ = 0.0f;
        for (int s = 1; s <= samples; ++s) {
            const float d = radius * static_cast<float>(s) / static_cast<float>(samples);
            const Vec3 q = p + n * d;
            const float sd = field.sample(q);
            const float delta = d - sd;
            if (delta > 0.0f) occ += std::min(1.0f, delta / d);
        }
        const float avg = occ / static_cast<float>(samples);
        out.ao[i] = clampf(1.0f - strength * avg * 0.9f, 0.05f, 1.0f);
    }
    return out;
}

TriangleMesh applyVoxelAmbientOcclusion(const TriangleMesh& mesh, const VoxelGrid& grid,
                                        float radius, float strength, int samples) {
    TriangleMesh out = mesh;
    out.ao.assign(out.positions.size(), 1.0f);
    if (mesh.positions.empty() || grid.empty() || strength <= 1e-4f) return out;
    radius = std::max(radius, grid.cell * 1.5f);
    samples = std::clamp(samples, 2, 16);
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        const Vec3 p = mesh.positions[i];
        Vec3 n = i < mesh.normals.size() ? normalize(mesh.normals[i]) : Vec3{0.0f, 1.0f, 0.0f};
        if (length(n) < 0.5f) n = {0.0f, 1.0f, 0.0f};
        int hits = 0;
        for (int s = 1; s <= samples; ++s) {
            const float d = radius * static_cast<float>(s) / static_cast<float>(samples);
            if (grid.isSolidAt(p + n * d)) ++hits;
        }
        const float avg = static_cast<float>(hits) / static_cast<float>(samples);
        out.ao[i] = clampf(1.0f - strength * avg * 0.85f, 0.05f, 1.0f);
    }
    return out;
}

} // namespace rona::generative
