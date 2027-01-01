#include "engine3d.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#elif defined(__APPLE__)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#endif

namespace rona::engine3d {
namespace {

using Vertex = MeshVertex;

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator*(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalize(const Vec3& v) {
    const float len = std::sqrt(dot(v, v));
    if (len < 1e-8f) return {0.0f, 0.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

struct Mat4 {
    float m[4][4]{};
};

Mat4 identity() {
    Mat4 r;
    r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
    return r;
}

Mat4 multiply(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a.m[i][k] * b.m[k][j];
            r.m[i][j] = sum;
        }
    return r;
}

Mat4 translation(float x, float y, float z) {
    Mat4 r = identity();
    r.m[3][0] = x;
    r.m[3][1] = y;
    r.m[3][2] = z;
    return r;
}

Mat4 scaling(float s) {
    Mat4 r = identity();
    r.m[0][0] = r.m[1][1] = r.m[2][2] = s;
    return r;
}

Mat4 scalingXYZ(float x, float y, float z) {
    Mat4 r = identity();
    r.m[0][0] = x;
    r.m[1][1] = y;
    r.m[2][2] = z;
    return r;
}

/// Inverse of a row-vector 4x4 transform (used to reconstruct skybox rays).
Mat4 invert4(const Mat4& in) {
    const float* a = &in.m[0][0];
    float inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
             a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
             a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
             a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
              a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
             a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
             a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
             a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
              a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
             a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
             a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
              a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
              a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
             a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
             a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
              a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
              a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    Mat4 out = identity();
    if (std::fabs(det) < 1e-12f) return out;
    const float invDet = 1.0f / det;
    for (int i = 0; i < 16; ++i) (&out.m[0][0])[i] = inv[i] * invDet;
    return out;
}

Mat4 rotationX(float deg) {
    const float a = deg * 0.01745329252f;
    const float c = std::cos(a), s = std::sin(a);
    Mat4 r = identity();
    r.m[1][1] = c; r.m[1][2] = s;
    r.m[2][1] = -s; r.m[2][2] = c;
    return r;
}

Mat4 rotationY(float deg) {
    const float a = deg * 0.01745329252f;
    const float c = std::cos(a), s = std::sin(a);
    Mat4 r = identity();
    r.m[0][0] = c; r.m[0][2] = s;
    r.m[2][0] = -s; r.m[2][2] = c;
    return r;
}

Mat4 rotationZ(float deg) {
    const float a = deg * 0.01745329252f;
    const float c = std::cos(a), s = std::sin(a);
    Mat4 r = identity();
    r.m[0][0] = c; r.m[0][1] = s;
    r.m[1][0] = -s; r.m[1][1] = c;
    return r;
}

Mat4 geometryWorldMatrix(const GeometryDesc& geo) {
    const float base = std::max(0.001f, geo.scale * std::max(0.001f, geo.mesh.size));
    return multiply(
        multiply(multiply(multiply(
                               scalingXYZ(base * geo.scaleXYZ[0], base * geo.scaleXYZ[1],
                                          base * geo.scaleXYZ[2]),
                               rotationZ(geo.rotationDeg[2])),
                           rotationY(geo.rotationDeg[1])),
                   rotationX(geo.rotationDeg[0])),
        translation(geo.position[0], geo.position[1], geo.position[2]));
}

Mat4 lookAtRH(const Vec3& eye, const Vec3& target, const Vec3& up) {
    Vec3 f = normalize(target - eye);
    if (dot(f, f) < 1e-8f) f = {0.0f, 0.0f, -1.0f};
    Vec3 s = normalize(cross(f, up));
    if (dot(s, s) < 1e-8f) s = normalize(cross(f, Vec3{0.0f, 0.0f, 1.0f}));
    Vec3 u = cross(s, f);
    Mat4 r;
    r.m[0][0] = s.x; r.m[0][1] = u.x; r.m[0][2] = -f.x;
    r.m[1][0] = s.y; r.m[1][1] = u.y; r.m[1][2] = -f.y;
    r.m[2][0] = s.z; r.m[2][1] = u.z; r.m[2][2] = -f.z;
    r.m[3][0] = -dot(s, eye);
    r.m[3][1] = -dot(u, eye);
    r.m[3][2] = dot(f, eye);
    r.m[3][3] = 1.0f;
    return r;
}

Mat4 perspectiveRH(float fovDeg, float aspect, float nearZ, float farZ) {
    const float f = 1.0f / std::tan(std::clamp(fovDeg, 5.0f, 150.0f) * 0.5f * 0.01745329252f);
    const float a = std::max(0.01f, aspect);
    const float n = std::max(0.001f, nearZ);
    const float fa = std::max(n + 0.01f, farZ);
    Mat4 r;
    r.m[0][0] = f / a;
    r.m[1][1] = f;
    r.m[2][2] = fa / (n - fa);
    r.m[2][3] = -1.0f;
    r.m[3][2] = (n * fa) / (n - fa);
    return r;
}

Mat4 orthoRH(float halfW, float halfH, float nearZ, float farZ) {
    const float hw = std::max(0.001f, halfW);
    const float hh = std::max(0.001f, halfH);
    const float n = std::max(0.001f, nearZ);
    const float fa = std::max(n + 0.01f, farZ);
    Mat4 r = identity();
    r.m[0][0] = 1.0f / hw;
    r.m[1][1] = 1.0f / hh;
    r.m[2][2] = -1.0f / (fa - n);
    r.m[3][2] = -n / (fa - n);
    return r;
}

MeshData makeBox() {
    MeshData m;
    const float h = 0.5f;
    auto face = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n) {
        const uint32_t base = static_cast<uint32_t>(m.vertices.size());
        const Vec3 pts[4] = {a, b, c, d};
        const float uvs[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        for (int i = 0; i < 4; ++i)
            m.vertices.push_back({pts[i].x, pts[i].y, pts[i].z, n.x, n.y, n.z, uvs[i][0], uvs[i][1]});
        const uint32_t idx[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
        m.indices.insert(m.indices.end(), idx, idx + 6);
    };
    face({h, -h, -h}, {h, h, -h}, {h, h, h}, {h, -h, h}, {1, 0, 0});
    face({-h, -h, h}, {-h, h, h}, {-h, h, -h}, {-h, -h, -h}, {-1, 0, 0});
    face({-h, h, -h}, {-h, h, h}, {h, h, h}, {h, h, -h}, {0, 1, 0});
    face({-h, -h, h}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {0, -1, 0});
    face({-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}, {0, 0, 1});
    face({h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}, {0, 0, -1});
    return m;
}

MeshData makeSphere(int segments, int rings) {
    MeshData m;
    segments = std::clamp(segments, 3, 96);
    rings = std::clamp(rings, 2, 48);
    const float radius = 0.5f;
    for (int i = 0; i <= rings; ++i) {
        const float v = static_cast<float>(i) / rings;
        const float theta = v * 3.14159265359f;
        const float y = std::cos(theta);
        const float r = std::sin(theta);
        for (int j = 0; j <= segments; ++j) {
            const float u = static_cast<float>(j) / segments;
            const float phi = u * 6.28318530718f;
            const float x = r * std::cos(phi);
            const float z = r * std::sin(phi);
            const Vec3 n = normalize({x, y, z});
            m.vertices.push_back(
                {x * radius, y * radius, z * radius, n.x, n.y, n.z, u, v});
        }
    }
    const uint32_t stride = static_cast<uint32_t>(segments + 1);
    for (int i = 0; i < rings; ++i) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = static_cast<uint32_t>(i) * stride + static_cast<uint32_t>(j);
            const uint32_t b = a + stride;
            m.indices.push_back(a);
            m.indices.push_back(b);
            m.indices.push_back(a + 1);
            m.indices.push_back(a + 1);
            m.indices.push_back(b);
            m.indices.push_back(b + 1);
        }
    }
    return m;
}

MeshData makeTorus(int segments, int rings) {
    MeshData m;
    segments = std::clamp(segments, 6, 96);
    rings = std::clamp(rings, 4, 48);
    const float R = 0.34f;
    const float r = 0.16f;
    for (int i = 0; i <= segments; ++i) {
        const float u = static_cast<float>(i) / segments * 6.28318530718f;
        const float cu = std::cos(u), su = std::sin(u);
        for (int j = 0; j <= rings; ++j) {
            const float v = static_cast<float>(j) / rings * 6.28318530718f;
            const float cv = std::cos(v), sv = std::sin(v);
            const Vec3 normal = normalize({cu * cv, sv, su * cv});
            const Vec3 center = {cu * R, 0.0f, su * R};
            const Vec3 pos = center + normal * r;
            m.vertices.push_back({pos.x, pos.y, pos.z, normal.x, normal.y, normal.z,
                                  static_cast<float>(i) / segments,
                                  static_cast<float>(j) / rings});
        }
    }
    const uint32_t stride = static_cast<uint32_t>(rings + 1);
    for (int i = 0; i < segments; ++i) {
        for (int j = 0; j < rings; ++j) {
            const uint32_t a = static_cast<uint32_t>(i) * stride + static_cast<uint32_t>(j);
            const uint32_t b = a + stride;
            m.indices.push_back(a);
            m.indices.push_back(b);
            m.indices.push_back(a + 1);
            m.indices.push_back(a + 1);
            m.indices.push_back(b);
            m.indices.push_back(b + 1);
        }
    }
    return m;
}

MeshData makePlane() {
    MeshData m;
    const float h = 0.5f;
    const Vec3 n = {0.0f, 1.0f, 0.0f};
    m.vertices.push_back({-h, 0.0f, -h, n.x, n.y, n.z, 0.0f, 1.0f});
    m.vertices.push_back({h, 0.0f, -h, n.x, n.y, n.z, 1.0f, 1.0f});
    m.vertices.push_back({h, 0.0f, h, n.x, n.y, n.z, 1.0f, 0.0f});
    m.vertices.push_back({-h, 0.0f, h, n.x, n.y, n.z, 0.0f, 0.0f});
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    m.indices.insert(m.indices.end(), idx, idx + 6);
    return m;
}

MeshData makeCylinder(int segments, int /*rings*/) {
    MeshData m;
    segments = std::clamp(segments, 3, 96);
    const float r = 0.5f;
    const float h = 0.5f;
    // Side wall.
    for (int i = 0; i <= segments; ++i) {
        const float u = static_cast<float>(i) / segments;
        const float phi = u * 6.28318530718f;
        const float cx = std::cos(phi), cz = std::sin(phi);
        m.vertices.push_back({cx * r, -h, cz * r, cx, 0.0f, cz, u, 1.0f});
        m.vertices.push_back({cx * r, h, cz * r, cx, 0.0f, cz, u, 0.0f});
    }
    for (int i = 0; i < segments; ++i) {
        const uint32_t a = static_cast<uint32_t>(i * 2);
        const uint32_t b = a + 1;
        const uint32_t c = a + 2;
        const uint32_t d = a + 3;
        m.indices.push_back(a);
        m.indices.push_back(c);
        m.indices.push_back(b);
        m.indices.push_back(b);
        m.indices.push_back(c);
        m.indices.push_back(d);
    }
    // Top cap.
    const uint32_t topBase = static_cast<uint32_t>(m.vertices.size());
    m.vertices.push_back({0.0f, h, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f});
    for (int i = 0; i <= segments; ++i) {
        const float phi = static_cast<float>(i) / segments * 6.28318530718f;
        m.vertices.push_back({std::cos(phi) * r, h, std::sin(phi) * r, 0.0f, 1.0f, 0.0f,
                              0.5f + std::cos(phi) * 0.5f, 0.5f + std::sin(phi) * 0.5f});
    }
    for (int i = 0; i < segments; ++i) {
        m.indices.push_back(topBase);
        m.indices.push_back(topBase + 1 + static_cast<uint32_t>(i));
        m.indices.push_back(topBase + 2 + static_cast<uint32_t>(i));
    }
    // Bottom cap.
    const uint32_t botBase = static_cast<uint32_t>(m.vertices.size());
    m.vertices.push_back({0.0f, -h, 0.0f, 0.0f, -1.0f, 0.0f, 0.5f, 0.5f});
    for (int i = 0; i <= segments; ++i) {
        const float phi = static_cast<float>(i) / segments * 6.28318530718f;
        m.vertices.push_back({std::cos(phi) * r, -h, std::sin(phi) * r, 0.0f, -1.0f, 0.0f,
                              0.5f + std::cos(phi) * 0.5f, 0.5f - std::sin(phi) * 0.5f});
    }
    for (int i = 0; i < segments; ++i) {
        m.indices.push_back(botBase);
        m.indices.push_back(botBase + 2 + static_cast<uint32_t>(i));
        m.indices.push_back(botBase + 1 + static_cast<uint32_t>(i));
    }
    return m;
}

MeshData makeCone(int segments, int /*rings*/) {
    MeshData m;
    segments = std::clamp(segments, 3, 96);
    const float r = 0.5f;
    const float h = 0.5f;
    for (int i = 0; i <= segments; ++i) {
        const float u = static_cast<float>(i) / segments;
        const float phi = u * 6.28318530718f;
        const float cx = std::cos(phi), cz = std::sin(phi);
        const Vec3 n = normalize({cx, r / (2.0f * h), cz});
        m.vertices.push_back({cx * r, -h, cz * r, n.x, n.y, n.z, u, 1.0f});
    }
    m.vertices.push_back({0.0f, h, 0.0f, 0.0f, 0.7071f, 0.0f, 0.5f, 0.0f});
    const uint32_t apex = static_cast<uint32_t>(m.vertices.size() - 1);
    for (int i = 0; i < segments; ++i) {
        m.indices.push_back(static_cast<uint32_t>(i));
        m.indices.push_back(static_cast<uint32_t>(i + 1));
        m.indices.push_back(apex);
    }
    const uint32_t base = static_cast<uint32_t>(m.vertices.size());
    m.vertices.push_back({0.0f, -h, 0.0f, 0.0f, -1.0f, 0.0f, 0.5f, 0.5f});
    for (int i = 0; i <= segments; ++i) {
        const float phi = static_cast<float>(i) / segments * 6.28318530718f;
        m.vertices.push_back({std::cos(phi) * r, -h, std::sin(phi) * r, 0.0f, -1.0f, 0.0f,
                              0.5f + std::cos(phi) * 0.5f, 0.5f - std::sin(phi) * 0.5f});
    }
    for (int i = 0; i < segments; ++i) {
        m.indices.push_back(base);
        m.indices.push_back(base + 2 + static_cast<uint32_t>(i));
        m.indices.push_back(base + 1 + static_cast<uint32_t>(i));
    }
    return m;
}

MeshData makeCapsule(int segments, int rings) {
    MeshData m;
    segments = std::clamp(segments, 6, 96);
    rings = std::clamp(rings, 4, 48);
    const float r = 0.32f;
    const float half = 0.18f;
    const int capSteps = std::max(2, rings / 2);
    struct Ring { float y; float radius; float ny; };
    std::vector<Ring> ringList;
    for (int i = 0; i <= capSteps; ++i) {
        const float t = static_cast<float>(i) / capSteps;
        const float theta = -1.57079632679f + t * 1.57079632679f;
        ringList.push_back({-half + std::sin(theta) * r, std::cos(theta) * r,
                            std::sin(theta)});
    }
    ringList.push_back({half, r, 0.0f});
    for (int i = 1; i <= capSteps; ++i) {
        const float t = static_cast<float>(i) / capSteps;
        const float theta = t * 1.57079632679f;
        ringList.push_back({half + std::sin(theta) * r, std::cos(theta) * r,
                            std::sin(theta)});
    }
    const int ringCount = static_cast<int>(ringList.size());
    for (int i = 0; i < ringCount; ++i) {
        const Ring& rg = ringList[static_cast<size_t>(i)];
        const float v = static_cast<float>(i) / static_cast<float>(ringCount - 1);
        for (int j = 0; j <= segments; ++j) {
            const float u = static_cast<float>(j) / segments;
            const float phi = u * 6.28318530718f;
            const float cx = std::cos(phi), cz = std::sin(phi);
            const Vec3 n = normalize({cx * std::sqrt(std::max(0.0f, 1.0f - rg.ny * rg.ny)),
                                      rg.ny,
                                      cz * std::sqrt(std::max(0.0f, 1.0f - rg.ny * rg.ny))});
            m.vertices.push_back({cx * rg.radius, rg.y, cz * rg.radius, n.x, n.y, n.z, u, v});
        }
    }
    const uint32_t stride = static_cast<uint32_t>(segments + 1);
    for (int i = 0; i + 1 < ringCount; ++i) {
        for (int j = 0; j < segments; ++j) {
            const uint32_t a = static_cast<uint32_t>(i) * stride + static_cast<uint32_t>(j);
            const uint32_t b = a + stride;
            m.indices.push_back(a);
            m.indices.push_back(b);
            m.indices.push_back(a + 1);
            m.indices.push_back(a + 1);
            m.indices.push_back(b);
            m.indices.push_back(b + 1);
        }
    }
    return m;
}

MeshData makeDisc(int segments, int /*rings*/) {
    MeshData m;
    segments = std::clamp(segments, 3, 96);
    const float r = 0.5f;
    m.vertices.push_back({0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f});
    for (int i = 0; i <= segments; ++i) {
        const float phi = static_cast<float>(i) / segments * 6.28318530718f;
        const float cx = std::cos(phi), cz = std::sin(phi);
        m.vertices.push_back({cx * r, 0.0f, cz * r, 0.0f, 1.0f, 0.0f, 0.5f + cx * 0.5f,
                              0.5f - cz * 0.5f});
    }
    for (int i = 0; i < segments; ++i) {
        m.indices.push_back(0);
        m.indices.push_back(static_cast<uint32_t>(i + 2));
        m.indices.push_back(static_cast<uint32_t>(i + 1));
    }
    return m;
}

MeshData makeGrid(int segments, int rings) {
    MeshData m;
    segments = std::clamp(segments, 2, 64);
    rings = std::clamp(rings, 2, 64);
    const float h = 0.5f;
    const int nx = segments;
    const int nz = rings;
    for (int iz = 0; iz <= nz; ++iz) {
        const float v = static_cast<float>(iz) / nz;
        const float z = -h + v;
        for (int ix = 0; ix <= nx; ++ix) {
            const float u = static_cast<float>(ix) / nx;
            const float x = -h + u;
            m.vertices.push_back({x, 0.0f, z, 0.0f, 1.0f, 0.0f, u, v});
        }
    }
    const uint32_t stride = static_cast<uint32_t>(nx + 1);
    for (int iz = 0; iz < nz; ++iz) {
        for (int ix = 0; ix < nx; ++ix) {
            const uint32_t a = static_cast<uint32_t>(iz) * stride + static_cast<uint32_t>(ix);
            const uint32_t b = a + stride;
            m.indices.push_back(a);
            m.indices.push_back(a + 1);
            m.indices.push_back(b);
            m.indices.push_back(a + 1);
            m.indices.push_back(b + 1);
            m.indices.push_back(b);
        }
    }
    return m;
}

MeshData makeMesh(const MeshDesc& desc) {
    switch (desc.shape) {
        case MeshShape::Box: return makeBox();
        case MeshShape::Sphere: return makeSphere(desc.segments, desc.rings);
        case MeshShape::Torus: return makeTorus(desc.segments, desc.rings);
        case MeshShape::Plane: return makePlane();
        case MeshShape::Cylinder: return makeCylinder(desc.segments, desc.rings);
        case MeshShape::Cone: return makeCone(desc.segments, desc.rings);
        case MeshShape::Capsule: return makeCapsule(desc.segments, desc.rings);
        case MeshShape::Disc: return makeDisc(desc.segments, desc.rings);
        case MeshShape::Grid: return makeGrid(desc.segments, desc.rings);
        case MeshShape::Gltf:
        case MeshShape::Custom: break;
    }
    return makeSphere(desc.segments, desc.rings);
}

uint64_t meshKey(const MeshDesc& d) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    };
    if (d.customMesh) {
        mix(0xC0570A1ull);
        mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(d.customMesh.get())));
        mix(d.customMesh->revision);
        mix(static_cast<uint64_t>(d.customMesh->vertices.size()));
        mix(static_cast<uint64_t>(d.customMesh->indices.size()));
        return h;
    }
    mix(static_cast<uint64_t>(d.shape));
    mix(static_cast<uint64_t>(std::clamp(d.segments, 3, 96)));
    mix(static_cast<uint64_t>(std::clamp(d.rings, 2, 48)));
    if (d.shape == MeshShape::Gltf) {
        for (unsigned char ch : d.assetPath) mix(static_cast<uint64_t>(ch));
        mix(static_cast<uint64_t>(std::max(0, d.meshIndex)));
        mix(static_cast<uint64_t>(std::max(0, d.primitiveIndex)));
    }
    return h;
}

#if defined(_WIN32) || defined(__APPLE__)

#if defined(_WIN32)
bool createTextureFromDesc(const TextureDesc& td, ID3D11Texture2D** outTex,
                           ID3D11ShaderResourceView** outSrv);
#endif

// --- glTF / GLB asset loader ---------------------------------------------------------
struct GltfTextureData {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
#if defined(_WIN32)
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
#elif defined(__APPLE__)
    id<MTLTexture> metalTexture = nil;
#endif
};

struct GltfPrimitiveData {
    MeshData mesh;
    int materialIndex = -1;
    int textureIndex = -1; // base color texture index in GltfAsset::textures
    bool skinned = false;
    std::vector<uint16_t> skinJoints; // 4 per vertex
    std::vector<float> skinWeights;   // 4 per vertex
    int morphTargetCount = 0;
    // Per target, per vertex deltas (3 floats each), matching out.mesh.vertices order.
    std::vector<float> morphPositions;
    std::vector<float> morphNormals;
};

struct GltfNodeData {
    int parent = -1;
    int skinIndex = -1;
    bool hasMatrix = false;
    float matrix[16]{}; // column-major when hasMatrix
    float translation[3] = {0.0f, 0.0f, 0.0f};
    float rotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float scale[3] = {1.0f, 1.0f, 1.0f};
    std::vector<float> morphWeights;
};

struct GltfSkinData {
    std::vector<int> joints; // node indices
    std::vector<Mat4> inverseBind;
};

struct GltfAnimChannel {
    int node = -1;
    int path = 0; // 0 translation, 1 rotation, 2 scale
    int valueStride = 3;
    int interpolation = 0; // cgltf_interpolation_type
    std::vector<float> times;
    std::vector<float> values; // cubic: 3 * stride per key (inTangent, value, outTangent)
};

struct GltfAnimation {
    std::string name;
    float duration = 0.0f;
    std::vector<GltfAnimChannel> channels;
};

struct GltfAsset {
    bool ok = false;
    std::vector<std::vector<GltfPrimitiveData>> meshes;
    std::vector<MaterialDesc> materials;
    std::vector<std::string> materialNames;
    std::vector<int> materialTextures;
    std::vector<GltfTextureData> textures;
    std::vector<GltfNodeData> nodes;
    std::vector<std::vector<int>> meshNodes; // node indices referencing each mesh
    std::vector<GltfSkinData> skins;
    std::vector<GltfAnimation> animations;
};

Mat4 matFromColumnMajor(const float* v) {
    Mat4 m;
    // glTF stores column-major matrices; for row-vector transforms m[i][j] maps to the
    // glTF element at column i, row j (memory index i * 4 + j).
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) m.m[i][j] = v[i * 4 + j];
    return m;
}

Mat4 rotationFromQuat(float x, float y, float z, float w) {
    Mat4 r = identity();
    r.m[0][0] = 1.0f - 2.0f * (y * y + z * z);
    r.m[0][1] = 2.0f * (x * y + w * z);
    r.m[0][2] = 2.0f * (x * z - w * y);
    r.m[1][0] = 2.0f * (x * y - w * z);
    r.m[1][1] = 1.0f - 2.0f * (x * x + z * z);
    r.m[1][2] = 2.0f * (y * z + w * x);
    r.m[2][0] = 2.0f * (x * z + w * y);
    r.m[2][1] = 2.0f * (y * z - w * x);
    r.m[2][2] = 1.0f - 2.0f * (x * x + y * y);
    return r;
}

Mat4 nodeLocalFromData(const GltfNodeData& n) {
    if (n.hasMatrix) return matFromColumnMajor(n.matrix);
    Mat4 sc = identity();
    sc.m[0][0] = n.scale[0];
    sc.m[1][1] = n.scale[1];
    sc.m[2][2] = n.scale[2];
    Mat4 rot = rotationFromQuat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]);
    Mat4 tr = translation(n.translation[0], n.translation[1], n.translation[2]);
    return multiply(multiply(sc, rot), tr);
}

void evaluateNodeWorld(const std::vector<GltfNodeData>& nodes, std::vector<Mat4>& outWorld) {
    const size_t n = nodes.size();
    outWorld.assign(n, identity());
    std::vector<uint8_t> done(n, 0);
    std::function<Mat4(size_t)> resolve = [&](size_t i) -> Mat4 {
        if (i >= n) return identity();
        if (done[i]) return outWorld[i];
        // Guard against malformed parent cycles.
        done[i] = 2;
        Mat4 local = nodeLocalFromData(nodes[i]);
        const int parent = nodes[i].parent;
        if (parent >= 0 && parent < static_cast<int>(n)) {
            if (done[static_cast<size_t>(parent)] == 1)
                local = multiply(local, outWorld[static_cast<size_t>(parent)]);
            else if (done[static_cast<size_t>(parent)] != 2) {
                Mat4 parentWorld = resolve(static_cast<size_t>(parent));
                local = multiply(local, parentWorld);
            }
        }
        outWorld[i] = local;
        done[i] = 1;
        return local;
    };
    for (size_t i = 0; i < n; ++i)
        if (!done[i]) resolve(i);
}

void normalizeQuat(float* q) {
    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (len > 1e-8f) {
        q[0] /= len;
        q[1] /= len;
        q[2] /= len;
        q[3] /= len;
    } else {
        q[0] = q[1] = q[2] = 0.0f;
        q[3] = 1.0f;
    }
}

void sampleGltfChannel(const GltfAnimChannel& ch, float t, float* out) {
    const int stride = ch.valueStride;
    const size_t keys = ch.times.size();
    if (stride <= 0 || keys == 0 || ch.values.empty()) return;
    const bool cubic = ch.interpolation == cgltf_interpolation_type_cubic_spline;
    const size_t mult = cubic ? static_cast<size_t>(stride) * 3 : static_cast<size_t>(stride);
    auto readValue = [&](size_t key, float* dst) {
        const size_t base = key * mult + (cubic ? static_cast<size_t>(stride) : 0);
        if (base + static_cast<size_t>(stride) > ch.values.size()) return;
        for (int k = 0; k < stride; ++k) dst[k] = ch.values[base + static_cast<size_t>(k)];
    };
    if (t <= ch.times.front()) {
        readValue(0, out);
        if (ch.path == 1) normalizeQuat(out);
        return;
    }
    if (t >= ch.times.back()) {
        readValue(keys - 1, out);
        if (ch.path == 1) normalizeQuat(out);
        return;
    }
    auto it = std::upper_bound(ch.times.begin(), ch.times.end(), t);
    size_t i1 = static_cast<size_t>(it - ch.times.begin());
    if (i1 == 0) {
        readValue(0, out);
        if (ch.path == 1) normalizeQuat(out);
        return;
    }
    if (i1 >= keys) {
        readValue(keys - 1, out);
        if (ch.path == 1) normalizeQuat(out);
        return;
    }
    const size_t i0 = i1 - 1;
    const float t0 = ch.times[i0];
    const float t1 = ch.times[i1];
    const float dt = t1 - t0;
    const float s = dt > 1e-8f ? (t - t0) / dt : 0.0f;
    if (ch.interpolation == cgltf_interpolation_type_step) {
        readValue(i0, out);
        if (ch.path == 1) normalizeQuat(out);
        return;
    }
    if (cubic) {
        auto raw = [&](size_t key, int slot, int k) -> float {
            const size_t idx = (key * 3 + static_cast<size_t>(slot)) * static_cast<size_t>(stride) +
                               static_cast<size_t>(k);
            return idx < ch.values.size() ? ch.values[idx] : 0.0f;
        };
        const float s2 = s * s;
        const float s3 = s2 * s;
        const float h00 = 2.0f * s3 - 3.0f * s2 + 1.0f;
        const float h10 = s3 - 2.0f * s2 + s;
        const float h01 = -2.0f * s3 + 3.0f * s2;
        const float h11 = s3 - s2;
        for (int k = 0; k < stride; ++k) {
            out[k] = h00 * raw(i0, 1, k) + h10 * dt * raw(i0, 2, k) + h01 * raw(i1, 1, k) +
                     h11 * dt * raw(i1, 0, k);
        }
    } else {
        std::vector<float> a(static_cast<size_t>(stride), 0.0f);
        std::vector<float> b(static_cast<size_t>(stride), 0.0f);
        readValue(i0, a.data());
        readValue(i1, b.data());
        if (ch.path == 1 && stride >= 4) {
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
            if (dot < 0.0f) {
                for (int k = 0; k < 4; ++k) b[static_cast<size_t>(k)] = -b[static_cast<size_t>(k)];
            }
            for (int k = 0; k < 4; ++k)
                out[k] = a[static_cast<size_t>(k)] * (1.0f - s) +
                         b[static_cast<size_t>(k)] * s;
        } else {
            for (int k = 0; k < stride; ++k)
                out[k] = a[static_cast<size_t>(k)] * (1.0f - s) + b[static_cast<size_t>(k)] * s;
        }
    }
    if (ch.path == 1) normalizeQuat(out);
}

void evaluateGltfPose(const GltfAsset& asset, int animationIndex, double timeSeconds,
                      float speed, std::vector<GltfNodeData>& localOut,
                      std::vector<Mat4>& worldOut) {
    localOut = asset.nodes;
    if (animationIndex >= 0 && animationIndex < static_cast<int>(asset.animations.size())) {
        const GltfAnimation& anim = asset.animations[static_cast<size_t>(animationIndex)];
        float localTime = 0.0f;
        if (anim.duration > 1e-6f) {
            double tt = std::fmod(timeSeconds * static_cast<double>(speed),
                                  static_cast<double>(anim.duration));
            if (tt < 0.0) tt += static_cast<double>(anim.duration);
            localTime = static_cast<float>(tt);
        }
        for (const GltfAnimChannel& ch : anim.channels) {
            if (ch.node < 0 || ch.node >= static_cast<int>(localOut.size())) continue;
            GltfNodeData& node = localOut[static_cast<size_t>(ch.node)];
            if (ch.path == 3) {
                if (ch.valueStride <= 0) continue;
                node.morphWeights.assign(static_cast<size_t>(ch.valueStride), 0.0f);
                sampleGltfChannel(ch, localTime, node.morphWeights.data());
                continue;
            }
            float value[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            sampleGltfChannel(ch, localTime, value);
            if (ch.path == 0) {
                node.hasMatrix = false;
                node.translation[0] = value[0];
                node.translation[1] = value[1];
                node.translation[2] = value[2];
            } else if (ch.path == 1) {
                node.hasMatrix = false;
                node.rotation[0] = value[0];
                node.rotation[1] = value[1];
                node.rotation[2] = value[2];
                node.rotation[3] = value[3];
            } else if (ch.path == 2) {
                node.hasMatrix = false;
                node.scale[0] = value[0];
                node.scale[1] = value[1];
                node.scale[2] = value[2];
            }
        }
    }
    evaluateNodeWorld(localOut, worldOut);
}

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    return {p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0],
            p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1],
            p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2]};
}

Vec3 transformDir(const Mat4& m, const Vec3& p) {
    return normalize({p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0],
                      p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1],
                      p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2]});
}

int decodeBase64(const char* in, size_t len, std::vector<uint8_t>& out) {
    static int8_t table[256];
    static bool init = false;
    if (!init) {
        std::memset(table, -1, sizeof(table));
        const char* chars =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) table[static_cast<unsigned char>(chars[i])] = i;
        init = true;
    }
    out.clear();
    out.reserve(len * 3 / 4 + 3);
    int val = 0, bits = -8;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == '=') break;
        const int8_t d = table[c];
        if (d < 0) continue;
        val = (val << 6) + d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<uint8_t>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return static_cast<int>(out.size());
}

std::string directoryOf(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

std::string percentDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

FILE* openFileUtf8(const std::string& path, const wchar_t* mode) {
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return nullptr;
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), n);
    return _wfopen(wide.c_str(), mode);
#else
    (void)mode;
    return std::fopen(path.c_str(), "rb");
#endif
}

bool readFileBytesUtf8(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = openFileUtf8(path, L"rb");
    if (!f) return false;
#if defined(_WIN32)
    _fseeki64(f, 0, SEEK_END);
    const long long size = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
#else
    fseeko(f, 0, SEEK_END);
    const long long size = static_cast<long long>(ftello(f));
    fseeko(f, 0, SEEK_SET);
#endif
    if (size <= 0) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(size));
    const size_t got = fread(out.data(), 1, out.size(), f);
    fclose(f);
    out.resize(got);
    return got > 0;
}

cgltf_result gltfReadUtf8(const cgltf_memory_options*, const cgltf_file_options*,
                          const char* path, cgltf_size* size, void** data) {
    if (!path || !size || !data) return cgltf_result_invalid_options;
    std::vector<uint8_t> bytes;
    if (!readFileBytesUtf8(path, bytes)) return cgltf_result_file_not_found;
    void* buffer = std::malloc(bytes.size());
    if (!buffer) return cgltf_result_out_of_memory;
    std::memcpy(buffer, bytes.data(), bytes.size());
    *data = buffer;
    *size = bytes.size();
    return cgltf_result_success;
}

void gltfReleaseFile(const cgltf_memory_options*, const cgltf_file_options*, void* data,
                     cgltf_size) {
    std::free(data);
}

std::shared_ptr<GltfAsset> loadGltfAsset(const std::string& path) {
    auto asset = std::make_shared<GltfAsset>();
    cgltf_options options{};
    options.file.read = gltfReadUtf8;
    options.file.release = gltfReleaseFile;
    cgltf_data* data = nullptr;
    cgltf_result res = cgltf_parse_file(&options, path.c_str(), &data);
    if (res != cgltf_result_success || !data) {
        std::fprintf(stderr, "rona-3d: glTF parse failed (%d): %s\n", static_cast<int>(res),
                     path.c_str());
        return asset;
    }
    res = cgltf_load_buffers(&options, data, path.c_str());
    if (res != cgltf_result_success) {
        std::fprintf(stderr, "rona-3d: glTF buffer load failed (%d): %s\n",
                     static_cast<int>(res), path.c_str());
        cgltf_free(data);
        return asset;
    }

    std::unordered_map<const cgltf_texture*, int> textureMap;
    auto decodeTexture = [&](const cgltf_texture* tex, bool premultiply) -> int {
        if (!tex || !tex->image) return -1;
        const auto cached = textureMap.find(tex);
        if (cached != textureMap.end()) return cached->second;
        const cgltf_image* img = tex->image;
        const unsigned char* bytes = nullptr;
        int byteLen = 0;
        std::vector<uint8_t> owned;
        if (img->buffer_view) {
            const cgltf_buffer_view* bv = img->buffer_view;
            if (!bv->buffer || !bv->buffer->data) return -1;
            bytes = static_cast<const unsigned char*>(bv->buffer->data) + bv->offset;
            byteLen = static_cast<int>(bv->size);
        } else if (img->uri && img->uri[0]) {
            const std::string uri(img->uri);
            if (uri.rfind("data:", 0) == 0) {
                const size_t comma = uri.find(',');
                if (comma == std::string::npos) return -1;
                decodeBase64(uri.c_str() + comma + 1, uri.size() - comma - 1, owned);
                bytes = owned.data();
                byteLen = static_cast<int>(owned.size());
            } else {
                const std::string full = directoryOf(path) + percentDecode(uri);
                if (!readFileBytesUtf8(full, owned)) return -1;
                bytes = owned.data();
                byteLen = static_cast<int>(owned.size());
            }
        }
        if (!bytes || byteLen <= 0) return -1;
        int w = 0, h = 0, comp = 0;
        stbi_uc* pixels = stbi_load_from_memory(bytes, byteLen, &w, &h, &comp, 4);
        if (!pixels || w <= 0 || h <= 0) return -1;
        GltfTextureData out;
        out.width = w;
        out.height = h;
        out.bgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        for (size_t i = 0, n = static_cast<size_t>(w) * static_cast<size_t>(h); i < n; ++i) {
            const uint8_t r = pixels[i * 4 + 0];
            const uint8_t g = pixels[i * 4 + 1];
            const uint8_t b = pixels[i * 4 + 2];
            const uint8_t a = pixels[i * 4 + 3];
            if (premultiply) {
                // Premultiplied BGRA for the blended base-color texture.
                out.bgra[i * 4 + 0] = static_cast<uint8_t>((b * a + 127) / 255);
                out.bgra[i * 4 + 1] = static_cast<uint8_t>((g * a + 127) / 255);
                out.bgra[i * 4 + 2] = static_cast<uint8_t>((r * a + 127) / 255);
                out.bgra[i * 4 + 3] = a;
            } else {
                // Data maps (metallicRoughness/normal/occlusion/emissive) stay unassociated.
                out.bgra[i * 4 + 0] = b;
                out.bgra[i * 4 + 1] = g;
                out.bgra[i * 4 + 2] = r;
                out.bgra[i * 4 + 3] = a;
            }
        }
        stbi_image_free(pixels);
        const int index = static_cast<int>(asset->textures.size());
        asset->textures.push_back(std::move(out));
        textureMap[tex] = index;
        return index;
    };

    // Materials (same order as the glTF material array).
    asset->materials.resize(data->materials_count);
    asset->materialNames.resize(data->materials_count);
    std::vector<int> materialTextures(data->materials_count, -1);
    for (size_t mi = 0; mi < data->materials_count; ++mi) {
        const cgltf_material* gm = &data->materials[mi];
        MaterialDesc m;
        m.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
        m.metallic = 1.0f;
        m.roughness = 1.0f;
        m.useTexture = false;
        m.emission = 0.0f;
        float factorAlpha = 1.0f;
        if (gm->has_pbr_metallic_roughness) {
            const cgltf_pbr_metallic_roughness& pbr = gm->pbr_metallic_roughness;
            m.baseColor = {pbr.base_color_factor[0], pbr.base_color_factor[1],
                           pbr.base_color_factor[2], pbr.base_color_factor[3]};
            factorAlpha = pbr.base_color_factor[3];
            m.metallic = std::clamp(pbr.metallic_factor, 0.0f, 1.0f);
            m.roughness = std::clamp(pbr.roughness_factor, 0.04f, 1.0f);
            if (pbr.base_color_texture.texture) {
                m.gltfBaseColorTexture = decodeTexture(pbr.base_color_texture.texture, true);
                m.useTexture = m.gltfBaseColorTexture >= 0;
            }
            if (pbr.metallic_roughness_texture.texture) {
                m.gltfMetallicRoughnessTexture =
                    decodeTexture(pbr.metallic_roughness_texture.texture, false);
            }
        }
        m.opacity = std::clamp(factorAlpha, 0.01f, 1.0f);
        if (gm->normal_texture.texture) {
            m.gltfNormalTexture = decodeTexture(gm->normal_texture.texture, false);
            m.gltfNormalScale = gm->normal_texture.scale;
        }
        if (gm->occlusion_texture.texture) {
            m.gltfOcclusionTexture = decodeTexture(gm->occlusion_texture.texture, false);
            m.gltfOcclusionStrength = std::clamp(gm->occlusion_texture.scale, 0.0f, 1.0f);
        }
        if (gm->emissive_texture.texture) {
            m.gltfEmissiveTexture = decodeTexture(gm->emissive_texture.texture, false);
        }
        m.emissiveColor = {gm->emissive_factor[0], gm->emissive_factor[1],
                           gm->emissive_factor[2], 1.0f};
        m.unlit = gm->unlit;
        m.alphaMask = gm->alpha_mode == cgltf_alpha_mode_mask;
        m.alphaCutoff = gm->alpha_cutoff > 0.0f ? gm->alpha_cutoff : 0.5f;
        asset->materialNames[mi] = gm->name ? gm->name : "";
        materialTextures[mi] = m.gltfBaseColorTexture;
        asset->materials[mi] = m;
    }

    // Nodes (rest pose + skin reference + parent links).
    asset->nodes.resize(data->nodes_count);
    asset->meshNodes.resize(data->meshes_count);
    for (size_t ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node* node = &data->nodes[ni];
        GltfNodeData& n = asset->nodes[ni];
        if (node->parent) n.parent = static_cast<int>(node->parent - data->nodes);
        if (node->skin) n.skinIndex = static_cast<int>(node->skin - data->skins);
        if (node->has_matrix) {
            n.hasMatrix = true;
            for (int k = 0; k < 16; ++k) n.matrix[k] = node->matrix[k];
        } else {
            if (node->has_translation)
                for (int k = 0; k < 3; ++k) n.translation[k] = node->translation[k];
            if (node->has_rotation)
                for (int k = 0; k < 4; ++k) n.rotation[k] = node->rotation[k];
            if (node->has_scale)
                for (int k = 0; k < 3; ++k) n.scale[k] = node->scale[k];
        }
        if (node->mesh) {
            const int mi = static_cast<int>(node->mesh - data->meshes);
            if (mi >= 0 && mi < static_cast<int>(asset->meshNodes.size()))
                asset->meshNodes[static_cast<size_t>(mi)].push_back(static_cast<int>(ni));
            if (node->weights && node->weights_count > 0) {
                n.morphWeights.assign(node->weights, node->weights + node->weights_count);
            } else if (node->mesh->weights && node->mesh->weights_count > 0) {
                n.morphWeights.assign(node->mesh->weights,
                                      node->mesh->weights + node->mesh->weights_count);
            }
        }
    }

    // Skins.
    asset->skins.resize(data->skins_count);
    for (size_t si = 0; si < data->skins_count; ++si) {
        const cgltf_skin* gs = &data->skins[si];
        GltfSkinData& skin = asset->skins[si];
        skin.joints.resize(gs->joints_count);
        for (size_t ji = 0; ji < gs->joints_count; ++ji)
            skin.joints[ji] = static_cast<int>(gs->joints[ji] - data->nodes);
        skin.inverseBind.assign(gs->joints_count, identity());
        if (gs->inverse_bind_matrices && gs->inverse_bind_matrices->count > 0) {
            const size_t count =
                std::min(gs->joints_count, static_cast<size_t>(gs->inverse_bind_matrices->count));
            std::vector<float> mats(count * 16, 0.0f);
            cgltf_accessor_unpack_floats(gs->inverse_bind_matrices, mats.data(),
                                         mats.size());
            for (size_t k = 0; k < count; ++k)
                skin.inverseBind[k] = matFromColumnMajor(&mats[k * 16]);
        }
    }

    // Animations (TRS channels, LINEAR / STEP / CUBICSPLINE).
    asset->animations.resize(data->animations_count);
    for (size_t ai = 0; ai < data->animations_count; ++ai) {
        const cgltf_animation* ga = &data->animations[ai];
        GltfAnimation& anim = asset->animations[ai];
        anim.name = ga->name ? ga->name : "";
        for (size_t ci = 0; ci < ga->channels_count; ++ci) {
            const cgltf_animation_channel* gc = &ga->channels[ci];
            if (!gc->target_node || !gc->sampler || !gc->sampler->input ||
                !gc->sampler->output)
                continue;
            int path = -1;
            if (gc->target_path == cgltf_animation_path_type_translation) path = 0;
            else if (gc->target_path == cgltf_animation_path_type_rotation) path = 1;
            else if (gc->target_path == cgltf_animation_path_type_scale) path = 2;
            else if (gc->target_path == cgltf_animation_path_type_weights) path = 3;
            if (path < 0) continue;
            const cgltf_accessor* inputAcc = gc->sampler->input;
            const cgltf_accessor* outputAcc = gc->sampler->output;
            if (inputAcc->count == 0 || outputAcc->count == 0) continue;
            GltfAnimChannel ch;
            ch.node = static_cast<int>(gc->target_node - data->nodes);
            ch.path = path;
            ch.interpolation = static_cast<int>(gc->sampler->interpolation);
            const bool cubic = gc->sampler->interpolation == cgltf_interpolation_type_cubic_spline;
            const size_t comps = cgltf_num_components(outputAcc->type);
            if (path == 1) ch.valueStride = 4;
            else if (path == 3) {
                const size_t perKey =
                    static_cast<size_t>(inputAcc->count) * (cubic ? 3u : 1u);
                ch.valueStride =
                    perKey > 0 ? static_cast<int>(outputAcc->count / perKey) : 0;
                if (ch.valueStride <= 0) continue;
            } else ch.valueStride = 3;
            ch.times.resize(inputAcc->count);
            cgltf_accessor_unpack_floats(inputAcc, ch.times.data(), ch.times.size());
            const size_t valueFloats =
                static_cast<size_t>(outputAcc->count) * std::max<size_t>(comps, 1);
            ch.values.resize(valueFloats, 0.0f);
            cgltf_accessor_unpack_floats(outputAcc, ch.values.data(), valueFloats);
            if (ch.times.empty()) continue;
            anim.duration = std::max(anim.duration, ch.times.back());
            anim.channels.push_back(std::move(ch));
        }
    }

    // Meshes / primitives (raw mesh space; node transforms and skinning run per frame).
    asset->meshes.resize(data->meshes_count);
    for (size_t mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh* gm = &data->meshes[mi];
        asset->meshes[mi].resize(gm->primitives_count);
        for (size_t pi = 0; pi < gm->primitives_count; ++pi) {
            const cgltf_primitive* prim = &gm->primitives[pi];
            GltfPrimitiveData out;
            if (prim->type == cgltf_primitive_type_triangles && prim->attributes_count > 0) {
                const cgltf_accessor* pos = nullptr;
                const cgltf_accessor* nrm = nullptr;
                const cgltf_accessor* uv = nullptr;
                const cgltf_accessor* joints = nullptr;
                const cgltf_accessor* weights = nullptr;
                for (size_t ai = 0; ai < prim->attributes_count; ++ai) {
                    const cgltf_attribute& attr = prim->attributes[ai];
                    if (attr.type == cgltf_attribute_type_position) pos = attr.data;
                    else if (attr.type == cgltf_attribute_type_normal) nrm = attr.data;
                    else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0)
                        uv = attr.data;
                    else if (attr.type == cgltf_attribute_type_joints && attr.index == 0)
                        joints = attr.data;
                    else if (attr.type == cgltf_attribute_type_weights && attr.index == 0)
                        weights = attr.data;
                }
                if (pos && pos->count > 0) {
                    const size_t vcount = pos->count;
                    out.mesh.vertices.resize(vcount);
                    for (size_t vi = 0; vi < vcount; ++vi) {
                        cgltf_float p[3] = {0, 0, 0};
                        cgltf_float n[3] = {0, 0, 0};
                        cgltf_float t[2] = {0, 0};
                        cgltf_accessor_read_float(pos, vi, p, 3);
                        if (nrm) cgltf_accessor_read_float(nrm, vi, n, 3);
                        if (uv) cgltf_accessor_read_float(uv, vi, t, 2);
                        out.mesh.vertices[vi] = {p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1]};
                    }
                    if (prim->indices) {
                        const size_t icount = prim->indices->count;
                        out.mesh.indices.resize(icount);
                        for (size_t ii = 0; ii < icount; ++ii)
                            out.mesh.indices[ii] =
                                static_cast<uint32_t>(cgltf_accessor_read_index(prim->indices, ii));
                    } else {
                        out.mesh.indices.resize(vcount);
                        for (size_t ii = 0; ii < vcount; ++ii)
                            out.mesh.indices[ii] = static_cast<uint32_t>(ii);
                    }
                    // glTF permits meshes without normals; compute flat face normals so
                    // lighting stays correct instead of relying on radial fallbacks.
                    std::vector<uint32_t> flatSource;
                    if (!nrm) {
                        const auto& srcVerts = out.mesh.vertices;
                        std::vector<Vertex> flat;
                        flat.reserve(out.mesh.indices.size());
                        std::vector<uint32_t> flatIdx;
                        flatIdx.reserve(out.mesh.indices.size());
                        for (size_t ti = 0; ti + 2 < out.mesh.indices.size(); ti += 3) {
                            const uint32_t ia = out.mesh.indices[ti];
                            const uint32_t ib = out.mesh.indices[ti + 1];
                            const uint32_t ic = out.mesh.indices[ti + 2];
                            if (ia >= vcount || ib >= vcount || ic >= vcount) continue;
                            const Vertex& a = srcVerts[ia];
                            const Vertex& b = srcVerts[ib];
                            const Vertex& c = srcVerts[ic];
                            const Vec3 fn = normalize(
                                cross(Vec3{b.x - a.x, b.y - a.y, b.z - a.z},
                                      Vec3{c.x - a.x, c.y - a.y, c.z - a.z}));
                            const uint32_t sources[3] = {ia, ib, ic};
                            int si = 0;
                            for (const Vertex* v : {&a, &b, &c}) {
                                Vertex nv = *v;
                                nv.nx = fn.x;
                                nv.ny = fn.y;
                                nv.nz = fn.z;
                                flatIdx.push_back(static_cast<uint32_t>(flat.size()));
                                flatSource.push_back(sources[si++]);
                                flat.push_back(nv);
                            }
                        }
                        out.mesh.vertices = std::move(flat);
                        out.mesh.indices = std::move(flatIdx);
                    }
                    // Morph targets (blend shapes): store per-target position/normal deltas
                    // in final vertex order; weights are animated via the `weights` path.
                    if (prim->targets_count > 0) {
                        const size_t targetCount = prim->targets_count;
                        const size_t vout = out.mesh.vertices.size();
                        out.morphTargetCount = static_cast<int>(targetCount);
                        out.morphPositions.assign(targetCount * vout * 3, 0.0f);
                        out.morphNormals.assign(targetCount * vout * 3, 0.0f);
                        for (size_t ti = 0; ti < targetCount; ++ti) {
                            const cgltf_morph_target& tgt = prim->targets[ti];
                            const cgltf_accessor* tPos = nullptr;
                            const cgltf_accessor* tNrm = nullptr;
                            for (size_t ai = 0; ai < tgt.attributes_count; ++ai) {
                                const cgltf_attribute& attr = tgt.attributes[ai];
                                if (attr.type == cgltf_attribute_type_position) tPos = attr.data;
                                else if (attr.type == cgltf_attribute_type_normal)
                                    tNrm = attr.data;
                            }
                            for (size_t vi = 0; vi < vout; ++vi) {
                                const size_t src = flatSource.empty() ? vi : flatSource[vi];
                                cgltf_float d[3] = {0.0f, 0.0f, 0.0f};
                                const size_t dst = (ti * vout + vi) * 3;
                                if (tPos && src < tPos->count) {
                                    cgltf_accessor_read_float(tPos, src, d, 3);
                                    out.morphPositions[dst] = d[0];
                                    out.morphPositions[dst + 1] = d[1];
                                    out.morphPositions[dst + 2] = d[2];
                                }
                                if (tNrm && src < tNrm->count) {
                                    cgltf_accessor_read_float(tNrm, src, d, 3);
                                    out.morphNormals[dst] = d[0];
                                    out.morphNormals[dst + 1] = d[1];
                                    out.morphNormals[dst + 2] = d[2];
                                }
                            }
                        }
                    }
                    if (joints && weights && joints->count > 0 &&
                        weights->count == joints->count) {
                        out.skinned = true;
                        out.skinJoints.resize(vcount * 4, 0);
                        out.skinWeights.resize(vcount * 4, 0.0f);
                        for (size_t vi = 0; vi < vcount; ++vi) {
                            cgltf_float jv[4] = {0, 0, 0, 0};
                            cgltf_float wv[4] = {0, 0, 0, 0};
                            if (vi < joints->count)
                                cgltf_accessor_read_float(joints, vi, jv, 4);
                            if (vi < weights->count)
                                cgltf_accessor_read_float(weights, vi, wv, 4);
                            float sum = 0.0f;
                            for (int k = 0; k < 4; ++k)
                                sum += std::max(0.0f, wv[k]);
                            for (int k = 0; k < 4; ++k) {
                                out.skinJoints[vi * 4 + static_cast<size_t>(k)] =
                                    static_cast<uint16_t>(std::max(0.0f, std::round(jv[k])));
                                out.skinWeights[vi * 4 + static_cast<size_t>(k)] =
                                    sum > 1e-6f ? std::max(0.0f, wv[k]) / sum : (k == 0 ? 1.0f : 0.0f);
                            }
                        }
                    }
                }
            }
            if (prim->material) {
                out.materialIndex = static_cast<int>(prim->material - data->materials);
                if (out.materialIndex >= 0 &&
                    out.materialIndex < static_cast<int>(materialTextures.size()))
                    out.textureIndex = materialTextures[static_cast<size_t>(out.materialIndex)];
            }
            asset->meshes[mi][pi] = std::move(out);
        }
    }
    asset->materialTextures = std::move(materialTextures);
    asset->ok = true;
    std::fprintf(stderr,
                 "rona-3d: loaded glTF %s (%zu meshes, %zu nodes, %zu materials, %zu textures, "
                 "%zu skins, %zu animations)\n",
                 path.c_str(), data->meshes_count, data->nodes_count, data->materials_count,
                 asset->textures.size(), asset->skins.size(), asset->animations.size());
    cgltf_free(data);
    return asset;
}

std::mutex gGltfMutex;
std::unordered_map<std::string, std::shared_ptr<GltfAsset>> gGltfCache;
std::mutex& renderMutex() {
    static std::mutex m;
    return m;
}

std::shared_ptr<GltfAsset> getGltfAsset(const std::string& path) {
    if (path.empty()) return nullptr;
    std::lock_guard<std::mutex> lock(gGltfMutex);
    auto it = gGltfCache.find(path);
    if (it != gGltfCache.end()) return it->second;
    auto loaded = loadGltfAsset(path);
    gGltfCache.emplace(path, loaded);
    return loaded;
}

#endif // _WIN32 || __APPLE__

struct alignas(16) CBData {
    float world[16];
    float viewProj[16];
    float lightViewProj[16];
    float invViewProj[16];
    float baseColor[4];
    float emissive[4];
    float matParams[4]; // metallic, roughness, opacity, unlit
    float cameraPos[4];
    float ambient[4];
    float frameParams[4]; // exposure, lightCount, hasBaseTex, alphaMask
    float mapParams[4]; // hasMR, hasNormal, hasOcclusion, hasEmissive
    float textureParams[4]; // normalScale, occlusionStrength, emissionScale, alphaCutoff
    float shadowParams[4]; // enabled, bias, strength, lightIndex
    float envParams[4]; // hasEnv, intensity, rotationRad, background
    float toneParams[4]; // toneMapMode, unused...
    float fogColor[4]; // linear-ish source colour (converted in shader)
    float fogParams[4]; // mode, density, start, end
    float fogHeight[4]; // falloff, base, hdrLinearFlag, unused
    float lightPosType[8][4];
    float lightDirRange[8][4];
    float lightColorIntensity[8][4];
    float lightCone[8][4];
};

static_assert(sizeof(CBData) % 16 == 0, "CBData must stay 16-byte aligned");

struct alignas(16) PostCBData {
    float invViewProj[16];
    float cameraPos[4]; // xyz, near
    float viewport[4];  // 1/w, 1/h, w, h
    float bloom[4];     // enabled, threshold, intensity, radius
    float ssao[4];      // enabled, strength, radius, unused
    float dof[4];       // enabled, focusDistance, focusRange, strength
    float grade[4];     // vignette, grain, chromatic, time
    float colorAdj[4];  // saturation, contrast, exposure, toneMode
    float extra[4];     // pass-specific (blur step)
};
static_assert(sizeof(PostCBData) % 16 == 0, "PostCBData must stay 16-byte aligned");

#if defined(_WIN32)
const char* kShaderSource = R"(
cbuffer CB : register(b0) {
    row_major float4x4 World;
    row_major float4x4 ViewProj;
    row_major float4x4 LightViewProj;
    row_major float4x4 InvViewProj;
    float4 BaseColor;
    float4 Emissive;
    float4 MatParams;
    float4 CameraPos;
    float4 Ambient;
    float4 FrameParams;
    float4 MapParams;
    float4 TextureParams;
    float4 ShadowParams;
    float4 EnvParams;
    float4 ToneParams;
    float4 FogColor;
    float4 FogParams;
    float4 FogHeight;
    float4 LightPosType[8];
    float4 LightDirRange[8];
    float4 LightColorIntensity[8];
    float4 LightCone[8];
};

Texture2D albedoTex : register(t0);
Texture2D mrTex : register(t1);
Texture2D normalTex : register(t2);
Texture2D occlusionTex : register(t3);
Texture2D emissiveTex : register(t4);
Texture2D shadowTex : register(t5);
Texture2D envTex : register(t6);
SamplerState samp : register(s0);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float ao : TEXCOORD1;
};

struct VSOut {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float ao : TEXCOORD3;
};

struct SkyVSOut {
    float4 pos : SV_POSITION;
    float2 ndc : TEXCOORD0;
};

float3 sampleEnv(float3 dir) {
    float3 d = normalize(dir);
    float u = atan2(d.z, d.x) * 0.15915494309 + 0.5 + EnvParams.z * 0.15915494309;
    float v = acos(clamp(d.y, -1.0, 1.0)) * 0.31830988618;
    float2 uv = float2(frac(u), clamp(v, 0.001, 0.999));
    float3 c = envTex.Sample(samp, uv).rgb;
    return pow(max(c, 0.0001), 2.2);
}

float3 toneMapColor(float3 c) {
    c = max(c, 0.0);
    int mode = (int)(ToneParams.x + 0.5);
    if (mode == 1) {
        c = c / (1.0 + c);
    } else if (mode == 2) {
        c = saturate(c);
    } else {
        c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14);
        c = saturate(c);
    }
    return pow(c, 1.0 / 2.2);
}

float shadowVisibility(float4 lightClip) {
    float3 ndc = lightClip.xyz / max(lightClip.w, 0.00001);
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || ndc.z < 0.0 || ndc.z > 1.0)
        return 1.0;
    float bias = ShadowParams.y;
    float2 texel = float2(1.0 / 1024.0, 1.0 / 1024.0);
    float sum = 0.0;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            // Soft tent weighting across a 5x5 kernel (25 taps).
            float w = (3.0 - abs(float(x))) * (3.0 - abs(float(y)));
            float d = shadowTex.Sample(samp, uv + float2(x, y) * texel).r;
            sum += w * ((ndc.z - bias <= d) ? 1.0 : 0.0);
        }
    }
    return sum / 81.0;
}

float3 fogColorLinear() { return pow(max(FogColor.rgb, 0.0001), 2.2); }

float fogFactorAt(float3 wpos) {
    if (FogParams.x < 0.5) return 0.0;
    float dist = length(wpos - CameraPos.xyz);
    float f = 0.0;
    if (FogParams.x < 1.5) {
        f = saturate((dist - FogParams.z) / max(FogParams.w - FogParams.z, 0.0001));
    } else if (FogParams.x < 2.5) {
        f = 1.0 - exp(-FogParams.y * dist);
    } else {
        float x = FogParams.y * dist;
        f = 1.0 - exp(-x * x);
    }
    if (FogHeight.x > 0.0001)
        f *= exp(-FogHeight.x * max(0.0, wpos.y - FogHeight.y));
    return saturate(f);
}

float4 finalizeColor(float3 lin, float alpha, float3 wpos) {
    if (FogParams.x > 0.5) {
        float ff = fogFactorAt(wpos);
        lin = lerp(lin, fogColorLinear(), ff);
    }
    if (FogHeight.z > 0.5) {
        // HDR pipeline: output linear premultiplied colour; post pass tonemaps.
        return float4(lin * alpha, alpha);
    }
    lin = toneMapColor(lin * FrameParams.x);
    return float4(lin.b * alpha, lin.g * alpha, lin.r * alpha, alpha);
}

VSOut VS(VSIn v) {
    VSOut o;
    float4 wp = mul(float4(v.pos, 1.0), World);
    o.pos = mul(wp, ViewProj);
    o.wpos = wp.xyz;
    o.nrm = mul(float4(v.nrm, 0.0), World).xyz;
    o.uv = v.uv;
    o.ao = v.ao;
    return o;
}

float4 PS(VSOut i) : SV_TARGET {
    float3 base = BaseColor.rgb;
    float alpha = BaseColor.a * MatParams.z;
    if (FrameParams.z > 0.5) {
        float4 t = albedoTex.Sample(samp, i.uv);
        if (t.a > 0.001) base *= (t.rgb / t.a);
        alpha *= t.a;
    }
    alpha = saturate(alpha);
    if (FrameParams.w > 0.5 && alpha < TextureParams.w) discard;
    base = pow(max(base, 0.0001), 2.2);

    float3 N = normalize(i.nrm);
    if (MapParams.y > 0.5) {
        float3 n = normalTex.Sample(samp, i.uv).xyz * 2.0 - 1.0;
        n.xy *= TextureParams.x;
        float3 dp1 = ddx(i.wpos);
        float3 dp2 = ddy(i.wpos);
        float2 duv1 = ddx(i.uv);
        float2 duv2 = ddy(i.uv);
        float3 dp2perp = cross(dp2, N);
        float3 dp1perp = cross(N, dp1);
        float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
        float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
        float invmax = rsqrt(max(dot(T, T), dot(B, B)) + 1e-8);
        T *= invmax;
        B *= invmax;
        // glTF normal maps use the OpenGL convention (+Y up) while UVs are unflipped.
        float3 mapped = n.x * T - n.y * B + n.z * N;
        if (dot(mapped, mapped) > 1e-8) N = normalize(mapped);
    }

    float metallic = saturate(MatParams.x);
    float rough = clamp(MatParams.y, 0.04, 1.0);
    if (MapParams.x > 0.5) {
        float4 mr = mrTex.Sample(samp, i.uv);
        rough = clamp(rough * mr.g, 0.04, 1.0);
        metallic = saturate(metallic * mr.b);
    }

    float3 emissive = Emissive.rgb;
    if (MapParams.w > 0.5) {
        float3 e = emissiveTex.Sample(samp, i.uv).rgb;
        emissive *= pow(max(e, 0.0001), 2.2);
    }
    emissive += base * TextureParams.z;

    if (MatParams.w > 0.5) {
        if (FogHeight.z > 0.5) return finalizeColor(base, alpha, i.wpos);
        float3 unlit = pow(max(base, 0.0), 1.0 / 2.2);
        return float4(unlit.b * alpha, unlit.g * alpha, unlit.r * alpha, alpha);
    }

    float ao = saturate(i.ao);
    if (MapParams.z > 0.5) {
        float occ = occlusionTex.Sample(samp, i.uv).r;
        ao *= lerp(1.0, occ, saturate(TextureParams.y));
    }

    float3 V = normalize(CameraPos.xyz - i.wpos);
    float NdotV = max(dot(N, V), 0.001);
    float3 diffuseColor = base * (1.0 - metallic);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), base, metallic);
    float3 Lo = float3(0.0, 0.0, 0.0);
    float shadowVis = 1.0;
    if (ShadowParams.x > 0.5)
        shadowVis = shadowVisibility(mul(float4(i.wpos, 1.0), LightViewProj));
    const int shadowLight = (int)(ShadowParams.w + 0.5);
    const int count = (int)(FrameParams.y + 0.5);
    for (int li = 0; li < 8; ++li) {
        if (li >= count) break;
        int type = (int)(LightPosType[li].w + 0.5);
        float3 L = float3(0.0, 1.0, 0.0);
        float atten = 1.0;
        if (type == 0) {
            L = normalize(-LightDirRange[li].xyz);
        } else if (type == 1 || type == 2) {
            float3 toLight = LightPosType[li].xyz - i.wpos;
            float dist = length(toLight);
            L = toLight / max(dist, 0.0001);
            float range = max(LightDirRange[li].w, 0.01);
            float x = saturate(dist / range);
            atten = (1.0 - x * x);
            atten *= atten;
            if (type == 2) {
                float cosOuter = LightCone[li].x;
                float cosInner = LightCone[li].y;
                float cd = dot(-L, normalize(LightDirRange[li].xyz));
                atten *= smoothstep(cosOuter, cosInner, cd);
            }
        } else {
            continue;
        }
        if (li == shadowLight)
            atten *= lerp(1.0, shadowVis, saturate(ShadowParams.z));
        float3 radiance = LightColorIntensity[li].rgb * LightColorIntensity[li].a * atten;
        float NdotL = saturate(dot(N, L));
        if (NdotL <= 0.0) continue;
        float3 H = normalize(V + L);
        float NdotH = saturate(dot(N, H));
        float VdotH = saturate(dot(V, H));
        float a = rough * rough;
        float a2 = a * a;
        float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
        float D = a2 / max(3.14159265 * denom * denom, 0.0001);
        float k = (rough + 1.0) * (rough + 1.0) / 8.0;
        float G = (NdotV / (NdotV * (1.0 - k) + k)) *
                  (NdotL / (NdotL * (1.0 - k) + k));
        float3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);
        float3 spec = D * G * F / max(4.0 * NdotV * NdotL, 0.001);
        float3 diff = diffuseColor / 3.14159265;
        Lo += (diff + spec) * radiance * NdotL;
    }
    float3 ambient = base * Ambient.rgb * ao;
    float3 color = ambient + Lo * lerp(0.45, 1.0, ao) + emissive;
    if (EnvParams.x > 0.5) {
        float3 R = reflect(-V, N);
        float3 irr = sampleEnv(N);
        float3 refl = sampleEnv(normalize(lerp(R, N, rough * rough)));
        float3 Fenv = F0 + (max(float3(1.0 - rough, 1.0 - rough, 1.0 - rough), F0) - F0) *
                              pow(1.0 - NdotV, 5.0);
        color += diffuseColor * irr * EnvParams.y * ao;
        color += Fenv * refl * EnvParams.y * ao;
    }
    return finalizeColor(color, alpha, i.wpos);
}

SkyVSOut SkyVS(uint vid : SV_VertexID) {
    float2 uv = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    SkyVSOut o;
    o.pos = float4(uv, 0.0, 1.0);
    o.ndc = uv;
    return o;
}

float4 SkyPS(SkyVSOut i) : SV_TARGET {
    if (EnvParams.x < 0.5 || EnvParams.w < 0.5) return float4(0.0, 0.0, 0.0, 0.0);
    float4 clip = float4(i.ndc, 0.5, 1.0);
    float4 wp = mul(clip, InvViewProj);
    float3 dir = normalize(wp.xyz / wp.w - CameraPos.xyz);
    float3 c = sampleEnv(dir) * EnvParams.y;
    if (FogHeight.z > 0.5) {
        float ff = 0.0;
        if (FogParams.x > 0.5) {
            if (FogParams.x < 1.5) ff = 0.65;
            else if (FogParams.x < 2.5) ff = 1.0 - exp(-FogParams.y * 12.0);
            else { float x = FogParams.y * 12.0; ff = 1.0 - exp(-x * x); }
        }
        c = lerp(c, fogColorLinear(), saturate(ff));
        return float4(c, 1.0);
    }
    c = toneMapColor(c * FrameParams.x);
    return float4(c.b, c.g, c.r, 1.0);
}

)";

const char* kPostShaderSource = R"(
cbuffer PostCB : register(b0) {
    row_major float4x4 InvViewProj;
    float4 CameraPos; // xyz, near
    float4 Viewport;  // 1/w, 1/h, w, h
    float4 Bloom;     // enabled, threshold, intensity, radius
    float4 Ssao;      // enabled, strength, radius, unused
    float4 Dof;       // enabled, focusDistance, focusRange, strength
    float4 Grade;     // vignette, grain, chromatic, time
    float4 ColorAdj;  // saturation, contrast, exposure, toneMode
    float4 Extra;     // pass-specific (blur step xy)
};

Texture2D sceneTex : register(t0);
Texture2D bloomTex : register(t1);
Texture2D dofTex : register(t2);
Texture2D aoTex : register(t3);
Texture2D depthTex : register(t4);
SamplerState samp : register(s0);

struct PostVSOut {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

PostVSOut FullVS(uint vid : SV_VertexID) {
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    PostVSOut o;
    o.pos = float4(p, 0.0, 1.0);
    o.uv = float2((p.x + 1.0) * 0.5, 1.0 - (p.y + 1.0) * 0.5);
    return o;
}

float3 ReconstructWorld(float2 uv, float depth) {
    float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    float4 wp = mul(clip, InvViewProj);
    return wp.xyz / wp.w;
}

float4 AoPS(PostVSOut i) : SV_TARGET {
    float2 uv = i.uv;
    float depth = depthTex.Sample(samp, uv).r;
    if (depth >= 0.9999) return float4(1.0, 1.0, 1.0, 1.0);
    float3 pw = ReconstructWorld(uv, depth);
    float3 n = normalize(cross(ddx(pw), ddy(pw)));
    if (dot(n, CameraPos.xyz - pw) < 0.0) n = -n;
    float radius = max(Ssao.z, 0.01);
    float2 texel = max(Viewport.xy, 1e-5);
    float worldPerPx = max(length(ddx(pw)), 1e-4);
    float2 radiusUv = (radius / worldPerPx) * texel;
    // Clamp the sampling footprint so near-plane pixels stay bounded.
    float footprint = length(radiusUv / texel);
    if (footprint > 48.0) radiusUv *= 48.0 / footprint;
    float hash = frac(sin(dot(floor(uv / texel), float2(12.9898, 78.233))) * 43758.5453);
    float ang0 = hash * 6.2831853;
    float occ = 0.0;
    const int N = 12;
    for (int k = 0; k < N; ++k) {
        float ang = ang0 + float(k) * 2.3999632;
        float rr = (float(k) + 1.0) / float(N);
        float2 off = float2(cos(ang), sin(ang)) * radiusUv * rr;
        float2 suv = uv + off;
        if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) continue;
        float sd = depthTex.Sample(samp, suv).r;
        if (sd >= 0.9999) continue;
        float3 sp = ReconstructWorld(suv, sd);
        float3 diff = sp - pw;
        float d = length(diff);
        if (d > 0.0005 && d < radius) {
            occ += saturate(dot(n, diff / d)) * saturate(1.0 - d / radius);
        }
    }
    float ao = saturate(1.0 - (occ / float(N)) * 2.2);
    return float4(ao, ao, ao, 1.0);
}

float4 BlurPS(PostVSOut i) : SV_TARGET {
    float2 stepUv = Extra.xy;
    float3 c = sceneTex.Sample(samp, i.uv).rgb * 0.227027;
    c += (sceneTex.Sample(samp, i.uv + stepUv).rgb +
          sceneTex.Sample(samp, i.uv - stepUv).rgb) * 0.1945946;
    c += (sceneTex.Sample(samp, i.uv + stepUv * 2.0).rgb +
          sceneTex.Sample(samp, i.uv - stepUv * 2.0).rgb) * 0.1216216;
    c += (sceneTex.Sample(samp, i.uv + stepUv * 3.0).rgb +
          sceneTex.Sample(samp, i.uv - stepUv * 3.0).rgb) * 0.054054;
    c += (sceneTex.Sample(samp, i.uv + stepUv * 4.0).rgb +
          sceneTex.Sample(samp, i.uv - stepUv * 4.0).rgb) * 0.016216;
    float a = sceneTex.Sample(samp, i.uv).a;
    return float4(c, a);
}

float4 BlurAoPS(PostVSOut i) : SV_TARGET {
    float2 stepUv = Extra.xy;
    float c = aoTex.Sample(samp, i.uv).r * 0.227027;
    c += (aoTex.Sample(samp, i.uv + stepUv).r +
          aoTex.Sample(samp, i.uv - stepUv).r) * 0.1945946;
    c += (aoTex.Sample(samp, i.uv + stepUv * 2.0).r +
          aoTex.Sample(samp, i.uv - stepUv * 2.0).r) * 0.1216216;
    c += (aoTex.Sample(samp, i.uv + stepUv * 3.0).r +
          aoTex.Sample(samp, i.uv - stepUv * 3.0).r) * 0.054054;
    c += (aoTex.Sample(samp, i.uv + stepUv * 4.0).r +
          aoTex.Sample(samp, i.uv - stepUv * 4.0).r) * 0.016216;
    return float4(c, c, c, 1.0);
}

float4 BrightPS(PostVSOut i) : SV_TARGET {
    float3 c = sceneTex.Sample(samp, i.uv).rgb;
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    float k = max(luma - Bloom.y, 0.0) / max(luma, 1e-4);
    return float4(c * k, 1.0);
}

float4 CompositePS(PostVSOut i) : SV_TARGET {
    float2 uv = i.uv;
    float rawDepth = depthTex.Sample(samp, uv).r;
    float4 sc = sceneTex.Sample(samp, uv);
    float alpha = saturate(sc.a);
    float3 color = alpha > 0.001 ? sc.rgb / alpha : float3(0.0, 0.0, 0.0);
    if (Grade.z > 0.0001) {
        float2 dir = uv - 0.5;
        float2 ca = dir * Grade.z * 0.02;
        float3 r = sceneTex.Sample(samp, uv + ca).rgb;
        float3 b = sceneTex.Sample(samp, uv - ca).rgb;
        if (alpha > 0.001) color = float3(r.r, sc.g, b.b) / alpha;
    }
    if (Dof.x > 0.5 && rawDepth < 0.9999 && alpha > 0.001) {
        float3 pw = ReconstructWorld(uv, rawDepth);
        float dist = length(pw - CameraPos.xyz);
        float coc = saturate(abs(dist - Dof.y) / max(Dof.z, 0.01)) * Dof.w;
        float4 bl = dofTex.Sample(samp, uv);
        float3 blStraight = bl.a > 0.001 ? bl.rgb / bl.a : float3(0.0, 0.0, 0.0);
        color = lerp(color, blStraight, saturate(coc));
    }
    if (Ssao.x > 0.5) {
        float ao = aoTex.Sample(samp, uv).r;
        color *= lerp(1.0, ao, saturate(Ssao.y));
    }
    color *= ColorAdj.z;
    int mode = (int)(ColorAdj.w + 0.5);
    if (mode == 1) {
        color = color / (1.0 + color);
    } else if (mode == 2) {
        color = saturate(color);
    } else {
        color = (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);
        color = saturate(color);
    }
    color = pow(max(color, 0.0), 1.0 / 2.2);
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = lerp(float3(luma, luma, luma), color, ColorAdj.x);
    color = saturate((color - 0.5) * ColorAdj.y + 0.5);
    float2 q = uv - 0.5;
    color *= saturate(1.0 - Grade.x * dot(q, q) * 1.7);
    if (Grade.y > 0.0001) {
        float n = frac(sin(dot(uv * Viewport.zw + Grade.w * 61.0,
                               float2(12.9898, 78.233))) * 43758.5453) - 0.5;
        color += float3(n, n, n) * Grade.y;
    }
    color = saturate(color);
    float3 premul = color * alpha;
    if (Bloom.x > 0.5) premul += bloomTex.Sample(samp, uv).rgb * Bloom.z;
    return float4(premul.b, premul.g, premul.r, alpha);
}

float4 FxaaPS(PostVSOut i) : SV_TARGET {
    float2 uv = i.uv;
    float2 px = Viewport.xy;
    float3 nw = sceneTex.Sample(samp, uv + float2(-1.0, -1.0) * px).bgr;
    float3 ne = sceneTex.Sample(samp, uv + float2(1.0, -1.0) * px).bgr;
    float3 sw = sceneTex.Sample(samp, uv + float2(-1.0, 1.0) * px).bgr;
    float3 se = sceneTex.Sample(samp, uv + float2(1.0, 1.0) * px).bgr;
    float3 m = sceneTex.Sample(samp, uv).bgr;
    float lNW = dot(nw, float3(0.299, 0.587, 0.114));
    float lNE = dot(ne, float3(0.299, 0.587, 0.114));
    float lSW = dot(sw, float3(0.299, 0.587, 0.114));
    float lSE = dot(se, float3(0.299, 0.587, 0.114));
    float lM = dot(m, float3(0.299, 0.587, 0.114));
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    float alpha = sceneTex.Sample(samp, uv).a;
    if (lMax - lMin < max(0.0312, lMax * 0.125))
        return float4(m.b, m.g, m.r, alpha);
    float2 dir = float2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float dirReduce = max((lNW + lNE + lSW + lSE) * 0.25 * 0.125, 1.0 / 128.0);
    float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcp, -8.0, 8.0) * px;
    float3 a = 0.5 * (
        sceneTex.Sample(samp, uv + dir * (1.0 / 3.0 - 0.5)).bgr +
        sceneTex.Sample(samp, uv + dir * (2.0 / 3.0 - 0.5)).bgr);
    float3 b = a * 0.5 + 0.5 * (
        sceneTex.Sample(samp, uv + dir * -0.5).bgr +
        sceneTex.Sample(samp, uv + dir * 0.5).bgr);
    float lB = dot(b, float3(0.299, 0.587, 0.114));
    float3 c = (lB < lMin || lB > lMax) ? a : b;
    return float4(c.b, c.g, c.r, alpha);
}
)";

struct MeshGpu {
    ID3D11Buffer* vb = nullptr;
    ID3D11Buffer* ib = nullptr;
    UINT indexCount = 0;
    std::shared_ptr<GltfAsset> gltf;
    int gltfMesh = -1;
    int gltfPrimitive = -1;
    ~MeshGpu() = default;
};

struct EngineState {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11VertexShader* skyVS = nullptr;
    ID3D11PixelShader* skyPS = nullptr;
    ID3D11DepthStencilState* skyDepthState = nullptr;
    ID3D11Texture2D* shadowTex = nullptr;
    ID3D11DepthStencilView* shadowDsv = nullptr;
    ID3D11ShaderResourceView* shadowSrv = nullptr;
    ID3D11VertexShader* postVS = nullptr;
    ID3D11PixelShader* aoPS = nullptr;
    ID3D11PixelShader* blurPS = nullptr;
    ID3D11PixelShader* blurAoPS = nullptr;
    ID3D11PixelShader* brightPS = nullptr;
    ID3D11PixelShader* compositePS = nullptr;
    ID3D11PixelShader* fxaaPS = nullptr;
    ID3D11Buffer* postCb = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    ID3D11DepthStencilState* depthState = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Texture2D* whiteTex = nullptr;
    ID3D11ShaderResourceView* whiteSrv = nullptr;
    struct PostTarget {
        ID3D11Texture2D* tex = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
    };
    struct PostResources {
        int w = 0;
        int h = 0;
        bool msaa = false;
        PostTarget hdr;
        PostTarget depth; // color-style target wrapper: rtv unused, stores tex+srv
        ID3D11DepthStencilView* depthDsv = nullptr;
        ID3D11Texture2D* hdrMsaaTex = nullptr;
        ID3D11RenderTargetView* hdrMsaaRtv = nullptr;
        ID3D11Texture2D* depthMsaaTex = nullptr;
        ID3D11DepthStencilView* depthMsaaDsv = nullptr;
        PostTarget ao;
        PostTarget aoBlur;
        PostTarget bloomA;
        PostTarget bloomB;
        PostTarget dofA;
        PostTarget dofB;
        PostTarget ldr;
    };
    PostResources postRes;
    struct RenderTarget {
        ID3D11Texture2D* rt = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11Texture2D* ds = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;
        ID3D11Texture2D* msaaRt = nullptr;
        ID3D11RenderTargetView* msaaRtv = nullptr;
        ID3D11Texture2D* msaaDs = nullptr;
        ID3D11DepthStencilView* msaaDsv = nullptr;
        ID3D11Texture2D* staging = nullptr;
        int w = 0;
        int h = 0;
        int samples = 1;
    };
    // Targets are cached per resolution so Node Editor thumbnail previews and the live
    // output do not reallocate render-target textures on every frame.
    std::unordered_map<uint64_t, RenderTarget> targets;
    std::unordered_map<uint64_t, MeshGpu> meshes;
    ID3D11Buffer* dynVb = nullptr;
    UINT dynVbBytes = 0;

    bool deviceFailed = false;

    bool createDevice() {
        if (dev) return true;
        if (deviceFailed) return false;
        D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                      D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL chosen{};
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 4,
                                       D3D11_SDK_VERSION, &dev, &chosen, &ctx);
        if (FAILED(hr) || !dev) {
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 4,
                                   D3D11_SDK_VERSION, &dev, &chosen, &ctx);
        }
        if (FAILED(hr) || !dev || !ctx) {
            std::fprintf(stderr, "rona-3d: D3D11 device creation failed (0x%08lx)\n",
                         static_cast<unsigned long>(hr));
            dev = nullptr;
            ctx = nullptr;
            deviceFailed = true;
            return false;
        }

        ID3DBlob* vsBlob = nullptr;
        ID3DBlob* psBlob = nullptr;
        ID3DBlob* err = nullptr;
        hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "rona3d.hlsl", nullptr,
                        nullptr, "VS", "vs_5_0", 0, 0, &vsBlob, &err);
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: VS compile failed: %s\n",
                         err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            if (err) err->Release();
            release();
            return false;
        }
        if (err) { err->Release(); err = nullptr; }
        hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "rona3d.hlsl", nullptr,
                        nullptr, "PS", "ps_5_0", 0, 0, &psBlob, &err);
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: PS compile failed: %s\n",
                         err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            if (err) err->Release();
            if (vsBlob) vsBlob->Release();
            release();
            return false;
        }
        if (err) { err->Release(); err = nullptr; }
        hr = dev->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
        if (SUCCEEDED(hr))
            hr = dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);
        if (SUCCEEDED(hr)) {
            D3D11_INPUT_ELEMENT_DESC elems[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            hr = dev->CreateInputLayout(elems, 4, vsBlob->GetBufferPointer(),
                                        vsBlob->GetBufferSize(), &layout);
        }
        vsBlob->Release();
        psBlob->Release();
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: shader/input-layout creation failed\n");
            release();
            return false;
        }

        ID3DBlob* skyVsBlob = nullptr;
        ID3DBlob* skyPsBlob = nullptr;
        hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "rona3d.hlsl", nullptr,
                        nullptr, "SkyVS", "vs_5_0", 0, 0, &skyVsBlob, &err);
        if (SUCCEEDED(hr))
            hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "rona3d.hlsl", nullptr,
                            nullptr, "SkyPS", "ps_5_0", 0, 0, &skyPsBlob, &err);
        if (SUCCEEDED(hr))
            hr = dev->CreateVertexShader(skyVsBlob->GetBufferPointer(), skyVsBlob->GetBufferSize(),
                                         nullptr, &skyVS);
        if (SUCCEEDED(hr))
            hr = dev->CreatePixelShader(skyPsBlob->GetBufferPointer(), skyPsBlob->GetBufferSize(),
                                        nullptr, &skyPS);
        if (skyVsBlob) skyVsBlob->Release();
        if (skyPsBlob) skyPsBlob->Release();
        if (err) { err->Release(); err = nullptr; }
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: sky shader creation failed\n");
            release();
            return false;
        }

        // Post-processing shaders (fullscreen triangle + AO/blur/bright/composite/FXAA).
        auto compilePost = [&](const char* entry, const char* target, ID3DBlob** blobOut) {
            ID3DBlob* errBlob = nullptr;
            HRESULT phr = D3DCompile(kPostShaderSource, std::strlen(kPostShaderSource),
                                     "rona3d_post.hlsl", nullptr, nullptr, entry, target, 0, 0,
                                     blobOut, &errBlob);
            if (FAILED(phr) && errBlob) {
                std::fprintf(stderr, "rona-3d: post %s compile failed: %s\n", entry,
                             static_cast<const char*>(errBlob->GetBufferPointer()));
            }
            if (errBlob) errBlob->Release();
            return SUCCEEDED(phr);
        };
        ID3DBlob* pb = nullptr;
        hr = S_OK;
        if (!compilePost("FullVS", "vs_5_0", &pb)) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = dev->CreateVertexShader(pb->GetBufferPointer(), pb->GetBufferSize(),
                                                         nullptr, &postVS);
        if (pb) { pb->Release(); pb = nullptr; }
        auto compilePostPs = [&](const char* entry, ID3D11PixelShader** outPs) {
            if (FAILED(hr)) return;
            ID3DBlob* b = nullptr;
            if (!compilePost(entry, "ps_5_0", &b)) { hr = E_FAIL; return; }
            hr = dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, outPs);
            b->Release();
        };
        compilePostPs("AoPS", &aoPS);
        compilePostPs("BlurPS", &blurPS);
        compilePostPs("BlurAoPS", &blurAoPS);
        compilePostPs("BrightPS", &brightPS);
        compilePostPs("CompositePS", &compositePS);
        compilePostPs("FxaaPS", &fxaaPS);
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: post shader pipeline creation failed\n");
            release();
            return false;
        }

        D3D11_BUFFER_DESC pcb{};
        pcb.ByteWidth = sizeof(PostCBData);
        pcb.Usage = D3D11_USAGE_DYNAMIC;
        pcb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        pcb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateBuffer(&pcb, nullptr, &postCb))) { release(); return false; }

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(CBData);
        cbd.Usage = D3D11_USAGE_DEFAULT;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (FAILED(dev->CreateBuffer(&cbd, nullptr, &cb))) { release(); return false; }

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (FAILED(dev->CreateRasterizerState(&rd, &raster))) { release(); return false; }

        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(dev->CreateDepthStencilState(&dd, &depthState))) { release(); return false; }
        D3D11_DEPTH_STENCIL_DESC skyDd{};
        skyDd.DepthEnable = FALSE;
        skyDd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        skyDd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (FAILED(dev->CreateDepthStencilState(&skyDd, &skyDepthState))) { release(); return false; }

        // Shadow map (1024x1024, R32 depth as SRV for PCF sampling).
        D3D11_TEXTURE2D_DESC shd{};
        shd.Width = shd.Height = 1024;
        shd.MipLevels = shd.ArraySize = 1;
        shd.Format = DXGI_FORMAT_R32_TYPELESS;
        shd.SampleDesc.Count = 1;
        shd.Usage = D3D11_USAGE_DEFAULT;
        shd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&shd, nullptr, &shadowTex))) { release(); return false; }
        D3D11_DEPTH_STENCIL_VIEW_DESC sdv{};
        sdv.Format = DXGI_FORMAT_D32_FLOAT;
        sdv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        if (FAILED(dev->CreateDepthStencilView(shadowTex, &sdv, &shadowDsv))) {
            release();
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(shadowTex, &srvDesc, &shadowSrv))) {
            release();
            return false;
        }

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(dev->CreateBlendState(&bd, &blend))) { release(); return false; }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxAnisotropy = 8;
        sd.MinLOD = 0.0f;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        if (FAILED(dev->CreateSamplerState(&sd, &sampler))) { release(); return false; }

        const uint32_t white = 0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC wd{};
        wd.Width = wd.Height = 1;
        wd.MipLevels = wd.ArraySize = 1;
        wd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        wd.SampleDesc.Count = 1;
        wd.Usage = D3D11_USAGE_IMMUTABLE;
        wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA winit{};
        winit.pSysMem = &white;
        winit.SysMemPitch = 4;
        if (FAILED(dev->CreateTexture2D(&wd, &winit, &whiteTex))) { release(); return false; }
        if (FAILED(dev->CreateShaderResourceView(whiteTex, nullptr, &whiteSrv))) {
            release();
            return false;
        }
        return true;
    }

    void releaseTarget(RenderTarget& t) {
        if (t.rtv) { t.rtv->Release(); t.rtv = nullptr; }
        if (t.rt) { t.rt->Release(); t.rt = nullptr; }
        if (t.dsv) { t.dsv->Release(); t.dsv = nullptr; }
        if (t.ds) { t.ds->Release(); t.ds = nullptr; }
        if (t.msaaRtv) { t.msaaRtv->Release(); t.msaaRtv = nullptr; }
        if (t.msaaRt) { t.msaaRt->Release(); t.msaaRt = nullptr; }
        if (t.msaaDsv) { t.msaaDsv->Release(); t.msaaDsv = nullptr; }
        if (t.msaaDs) { t.msaaDs->Release(); t.msaaDs = nullptr; }
        if (t.staging) { t.staging->Release(); t.staging = nullptr; }
        t.w = t.h = 0;
        t.samples = 1;
    }

    void releaseTargets() {
        for (auto& [key, t] : targets) releaseTarget(t);
        targets.clear();
    }

    void releasePostTarget(PostTarget& t) {
        if (t.rtv) { t.rtv->Release(); t.rtv = nullptr; }
        if (t.srv) { t.srv->Release(); t.srv = nullptr; }
        if (t.tex) { t.tex->Release(); t.tex = nullptr; }
    }

    void releasePostResources() {
        releasePostTarget(postRes.hdr);
        releasePostTarget(postRes.depth);
        releasePostTarget(postRes.ao);
        releasePostTarget(postRes.aoBlur);
        releasePostTarget(postRes.bloomA);
        releasePostTarget(postRes.bloomB);
        releasePostTarget(postRes.dofA);
        releasePostTarget(postRes.dofB);
        releasePostTarget(postRes.ldr);
        if (postRes.depthDsv) { postRes.depthDsv->Release(); postRes.depthDsv = nullptr; }
        if (postRes.hdrMsaaRtv) { postRes.hdrMsaaRtv->Release(); postRes.hdrMsaaRtv = nullptr; }
        if (postRes.hdrMsaaTex) { postRes.hdrMsaaTex->Release(); postRes.hdrMsaaTex = nullptr; }
        if (postRes.depthMsaaDsv) { postRes.depthMsaaDsv->Release(); postRes.depthMsaaDsv = nullptr; }
        if (postRes.depthMsaaTex) { postRes.depthMsaaTex->Release(); postRes.depthMsaaTex = nullptr; }
        postRes.w = postRes.h = 0;
        postRes.msaa = false;
    }

    bool createPostTarget(PostTarget& t, int w, int h, DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = format;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &t.tex))) return false;
        if (FAILED(dev->CreateRenderTargetView(t.tex, nullptr, &t.rtv))) {
            releasePostTarget(t);
            return false;
        }
        if (FAILED(dev->CreateShaderResourceView(t.tex, nullptr, &t.srv))) {
            releasePostTarget(t);
            return false;
        }
        return true;
    }

    bool ensurePostResources(int w, int h, bool wantMsaa) {
        UINT q = 0;
        const bool msaaSupported = wantMsaa &&
            SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, 4, &q)) &&
            q > 0;
        if (postRes.w == w && postRes.h == h && postRes.msaa == msaaSupported) return true;
        releasePostResources();
        if (!createPostTarget(postRes.hdr, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT)) return false;
        // Depth target with SRV so SSAO / DoF can reconstruct world positions.
        {
            D3D11_TEXTURE2D_DESC dd{};
            dd.Width = static_cast<UINT>(w);
            dd.Height = static_cast<UINT>(h);
            dd.MipLevels = 1;
            dd.ArraySize = 1;
            dd.Format = DXGI_FORMAT_R32_TYPELESS;
            dd.SampleDesc.Count = 1;
            dd.Usage = D3D11_USAGE_DEFAULT;
            dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&dd, nullptr, &postRes.depth.tex))) {
                releasePostResources();
                return false;
            }
            D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
            dv.Format = DXGI_FORMAT_D32_FLOAT;
            dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            if (FAILED(dev->CreateDepthStencilView(postRes.depth.tex, &dv, &postRes.depthDsv))) {
                releasePostResources();
                return false;
            }
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = DXGI_FORMAT_R32_FLOAT;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            if (FAILED(dev->CreateShaderResourceView(postRes.depth.tex, &sv, &postRes.depth.srv))) {
                releasePostResources();
                return false;
            }
        }
        if (msaaSupported) {
            D3D11_TEXTURE2D_DESC md{};
            md.Width = static_cast<UINT>(w);
            md.Height = static_cast<UINT>(h);
            md.MipLevels = 1;
            md.ArraySize = 1;
            md.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            md.SampleDesc.Count = 4;
            md.Usage = D3D11_USAGE_DEFAULT;
            md.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(dev->CreateTexture2D(&md, nullptr, &postRes.hdrMsaaTex)) ||
                FAILED(dev->CreateRenderTargetView(postRes.hdrMsaaTex, nullptr,
                                                   &postRes.hdrMsaaRtv))) {
                releasePostResources();
                return false;
            }
            D3D11_TEXTURE2D_DESC dd = md;
            dd.Format = DXGI_FORMAT_R32_TYPELESS;
            dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            if (FAILED(dev->CreateTexture2D(&dd, nullptr, &postRes.depthMsaaTex))) {
                releasePostResources();
                return false;
            }
            D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
            dv.Format = DXGI_FORMAT_D32_FLOAT;
            dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
            if (FAILED(dev->CreateDepthStencilView(postRes.depthMsaaTex, &dv,
                                                   &postRes.depthMsaaDsv))) {
                releasePostResources();
                return false;
            }
        }
        const int hw = std::max(1, (w + 1) / 2);
        const int hh = std::max(1, (h + 1) / 2);
        if (!createPostTarget(postRes.ao, hw, hh, DXGI_FORMAT_R8_UNORM) ||
            !createPostTarget(postRes.aoBlur, hw, hh, DXGI_FORMAT_R8_UNORM) ||
            !createPostTarget(postRes.bloomA, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
            !createPostTarget(postRes.bloomB, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
            !createPostTarget(postRes.dofA, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
            !createPostTarget(postRes.dofB, hw, hh, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
            !createPostTarget(postRes.ldr, w, h, DXGI_FORMAT_R8G8B8A8_UNORM)) {
            releasePostResources();
            return false;
        }
        postRes.w = w;
        postRes.h = h;
        postRes.msaa = msaaSupported;
        return true;
    }

    RenderTarget* ensureTarget(int w, int h, bool wantMsaa = false) {
        UINT qualityLevels = 0;
        const bool msaaSupported = wantMsaa &&
            SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4,
                                                         &qualityLevels)) &&
            qualityLevels > 0;
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(w)) << 32) |
            (static_cast<uint64_t>(msaaSupported ? 1u : 0u) << 31) |
            static_cast<uint32_t>(h);
        auto it = targets.find(key);
        if (it != targets.end()) return &it->second;
        // Keep the cache bounded if a graph sweeps render scales repeatedly.
        if (targets.size() >= 8) {
            for (auto mit = targets.begin(); mit != targets.end(); ++mit) {
                if (mit->first == key) continue;
                releaseTarget(mit->second);
                targets.erase(mit);
                break;
            }
        }
        RenderTarget t;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &t.rt))) return nullptr;
        if (FAILED(dev->CreateRenderTargetView(t.rt, nullptr, &t.rtv))) {
            releaseTarget(t);
            return nullptr;
        }
        D3D11_TEXTURE2D_DESC dd = td;
        dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(dev->CreateTexture2D(&dd, nullptr, &t.ds))) {
            releaseTarget(t);
            return nullptr;
        }
        if (FAILED(dev->CreateDepthStencilView(t.ds, nullptr, &t.dsv))) {
            releaseTarget(t);
            return nullptr;
        }
        D3D11_TEXTURE2D_DESC sdsc = td;
        sdsc.BindFlags = 0;
        sdsc.Usage = D3D11_USAGE_STAGING;
        sdsc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&sdsc, nullptr, &t.staging))) {
            releaseTarget(t);
            return nullptr;
        }
        if (msaaSupported) {
            D3D11_TEXTURE2D_DESC mtd = td;
            mtd.SampleDesc.Count = 4;
            mtd.SampleDesc.Quality = 0;
            if (FAILED(dev->CreateTexture2D(&mtd, nullptr, &t.msaaRt))) {
                releaseTarget(t);
                return nullptr;
            }
            if (FAILED(dev->CreateRenderTargetView(t.msaaRt, nullptr, &t.msaaRtv))) {
                releaseTarget(t);
                return nullptr;
            }
            D3D11_TEXTURE2D_DESC mdd = dd;
            mdd.SampleDesc.Count = 4;
            mdd.SampleDesc.Quality = 0;
            if (FAILED(dev->CreateTexture2D(&mdd, nullptr, &t.msaaDs))) {
                releaseTarget(t);
                return nullptr;
            }
            if (FAILED(dev->CreateDepthStencilView(t.msaaDs, nullptr, &t.msaaDsv))) {
                releaseTarget(t);
                return nullptr;
            }
            t.samples = 4;
        } else {
            t.samples = 1;
        }
        t.w = w;
        t.h = h;
        return &targets.emplace(key, t).first->second;
    }

    bool uploadDynamicVertices(const std::vector<Vertex>& verts) {
        if (verts.empty()) return false;
        const size_t bytes = verts.size() * sizeof(Vertex);
        if (!dynVb || dynVbBytes < bytes) {
            if (dynVb) {
                dynVb->Release();
                dynVb = nullptr;
                dynVbBytes = 0;
            }
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = static_cast<UINT>(std::max<size_t>(bytes, 4096));
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&bd, nullptr, &dynVb))) return false;
            dynVbBytes = bd.ByteWidth;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(dynVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        std::memcpy(mapped.pData, verts.data(), bytes);
        ctx->Unmap(dynVb, 0);
        return true;
    }

    ID3D11ShaderResourceView* ensureGltfTexture(GltfTextureData& tex) {
        if (tex.srv) return tex.srv;
        if (tex.bgra.empty() || tex.width <= 0 || tex.height <= 0) return nullptr;
        TextureDesc td;
        td.width = tex.width;
        td.height = tex.height;
        td.stride = tex.width * 4;
        td.bgra = tex.bgra.data();
        createTextureFromDesc(td, &tex.tex, &tex.srv);
        return tex.srv;
    }

    MeshGpu* getMesh(const MeshDesc& desc) {
        const uint64_t key = meshKey(desc);
        auto it = meshes.find(key);
        if (it != meshes.end()) return &it->second;

        MeshData data;
        std::shared_ptr<GltfAsset> gltf;
        int gltfMesh = -1, gltfPrim = -1;
        if (desc.customMesh && !desc.customMesh->vertices.empty() &&
            !desc.customMesh->indices.empty()) {
            data.vertices = desc.customMesh->vertices;
            data.indices = desc.customMesh->indices;
        } else if (desc.shape == MeshShape::Gltf) {
            if (desc.assetPath.empty()) return nullptr;
            gltf = getGltfAsset(desc.assetPath);
            if (!gltf || !gltf->ok) return nullptr;
            if (desc.meshIndex < 0 || desc.meshIndex >= static_cast<int>(gltf->meshes.size()))
                return nullptr;
            const auto& prims = gltf->meshes[static_cast<size_t>(desc.meshIndex)];
            if (desc.primitiveIndex < 0 ||
                desc.primitiveIndex >= static_cast<int>(prims.size()))
                return nullptr;
            const GltfPrimitiveData& prim = prims[static_cast<size_t>(desc.primitiveIndex)];
            if (prim.mesh.vertices.empty() || prim.mesh.indices.empty()) return nullptr;
            data = prim.mesh;
            gltfMesh = desc.meshIndex;
            gltfPrim = desc.primitiveIndex;
        } else {
            data = makeMesh(desc);
        }
        if (data.vertices.empty() || data.indices.empty()) return nullptr;
        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = static_cast<UINT>(data.vertices.size() * sizeof(Vertex));
        vbd.Usage = D3D11_USAGE_IMMUTABLE;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vinit{};
        vinit.pSysMem = data.vertices.data();
        MeshGpu gpu;
        if (FAILED(dev->CreateBuffer(&vbd, &vinit, &gpu.vb))) return nullptr;
        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(data.indices.size() * sizeof(uint32_t));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA iinit{};
        iinit.pSysMem = data.indices.data();
        if (FAILED(dev->CreateBuffer(&ibd, &iinit, &gpu.ib))) {
            gpu.vb->Release();
            return nullptr;
        }
        gpu.indexCount = static_cast<UINT>(data.indices.size());
        gpu.gltf = gltf;
        gpu.gltfMesh = gltfMesh;
        gpu.gltfPrimitive = gltfPrim;
        return &meshes.emplace(key, gpu).first->second;
    }

    void release() {
        releaseTargets();
        releasePostResources();
        if (postCb) { postCb->Release(); postCb = nullptr; }
        if (fxaaPS) { fxaaPS->Release(); fxaaPS = nullptr; }
        if (compositePS) { compositePS->Release(); compositePS = nullptr; }
        if (brightPS) { brightPS->Release(); brightPS = nullptr; }
        if (blurAoPS) { blurAoPS->Release(); blurAoPS = nullptr; }
        if (blurPS) { blurPS->Release(); blurPS = nullptr; }
        if (aoPS) { aoPS->Release(); aoPS = nullptr; }
        if (postVS) { postVS->Release(); postVS = nullptr; }
        if (dynVb) {
            dynVb->Release();
            dynVb = nullptr;
            dynVbBytes = 0;
        }
        for (auto& [key, mesh] : meshes) {
            if (mesh.vb) mesh.vb->Release();
            if (mesh.ib) mesh.ib->Release();
            mesh.vb = nullptr;
            mesh.ib = nullptr;
            mesh.gltf.reset();
        }
        meshes.clear();
        {
            std::lock_guard<std::mutex> lock(gGltfMutex);
            for (auto& [path, asset] : gGltfCache) {
                if (!asset) continue;
                for (GltfTextureData& tex : asset->textures) {
                    if (tex.srv) { tex.srv->Release(); tex.srv = nullptr; }
                    if (tex.tex) { tex.tex->Release(); tex.tex = nullptr; }
                }
            }
            gGltfCache.clear();
        }
        if (whiteSrv) { whiteSrv->Release(); whiteSrv = nullptr; }
        if (whiteTex) { whiteTex->Release(); whiteTex = nullptr; }
        if (shadowSrv) { shadowSrv->Release(); shadowSrv = nullptr; }
        if (shadowDsv) { shadowDsv->Release(); shadowDsv = nullptr; }
        if (shadowTex) { shadowTex->Release(); shadowTex = nullptr; }
        if (skyDepthState) { skyDepthState->Release(); skyDepthState = nullptr; }
        if (skyPS) { skyPS->Release(); skyPS = nullptr; }
        if (skyVS) { skyVS->Release(); skyVS = nullptr; }
        if (sampler) { sampler->Release(); sampler = nullptr; }
        if (blend) { blend->Release(); blend = nullptr; }
        if (depthState) { depthState->Release(); depthState = nullptr; }
        if (raster) { raster->Release(); raster = nullptr; }
        if (cb) { cb->Release(); cb = nullptr; }
        if (layout) { layout->Release(); layout = nullptr; }
        if (ps) { ps->Release(); ps = nullptr; }
        if (vs) { vs->Release(); vs = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (dev) { dev->Release(); dev = nullptr; }
    }
};

EngineState& state() {
    static EngineState s;
    return s;
}

bool createTextureFromDesc(const TextureDesc& td, ID3D11Texture2D** outTex,
                           ID3D11ShaderResourceView** outSrv) {
    EngineState& s = state();
    if (!s.dev || td.width <= 0 || td.height <= 0 || !td.bgra) return false;
    const UINT pitch = static_cast<UINT>(td.stride > 0 ? td.stride : td.width * 4);
    // Preferred path: full mip chain generated on the GPU (reduces shimmer/aliasing).
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(td.width);
        desc.Height = static_cast<UINT>(td.height);
        desc.MipLevels = 0;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (SUCCEEDED(s.dev->CreateTexture2D(&desc, nullptr, outTex))) {
            s.ctx->UpdateSubresource(*outTex, 0, nullptr, td.bgra, pitch, 0);
            D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = desc.Format;
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = static_cast<UINT>(-1);
            if (SUCCEEDED(s.dev->CreateShaderResourceView(*outTex, &sv, outSrv))) {
                s.ctx->GenerateMips(*outSrv);
                return true;
            }
            (*outTex)->Release();
            *outTex = nullptr;
        }
    }
    // Fallback: immutable single-mip texture.
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(td.width);
    desc.Height = static_cast<UINT>(td.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = td.bgra;
    init.SysMemPitch = pitch;
    if (FAILED(s.dev->CreateTexture2D(&desc, &init, outTex))) return false;
    if (FAILED(s.dev->CreateShaderResourceView(*outTex, nullptr, outSrv))) {
        (*outTex)->Release();
        *outTex = nullptr;
        return false;
    }
    return true;
}

void matToFloat(const Mat4& m, float* out) {
    std::memcpy(out, m.m, sizeof(m.m));
}

#endif // _WIN32

#if defined(__APPLE__)
#include "engine3d_metal.ipp"
#endif

} // namespace

bool buildCpuMesh(const MeshDesc& desc, CustomMesh& out) {
    out = CustomMesh{};
    if (desc.customMesh) {
        if (desc.customMesh->vertices.empty() || desc.customMesh->indices.empty()) return false;
        out = *desc.customMesh;
        return true;
    }
    if (desc.shape == MeshShape::Gltf) {
#if defined(_WIN32) || defined(__APPLE__)
        if (desc.assetPath.empty()) return false;
        auto gltf = getGltfAsset(desc.assetPath);
        if (!gltf || !gltf->ok) return false;
        if (desc.meshIndex < 0 || desc.meshIndex >= static_cast<int>(gltf->meshes.size()))
            return false;
        const auto& prims = gltf->meshes[static_cast<size_t>(desc.meshIndex)];
        if (desc.primitiveIndex < 0 ||
            desc.primitiveIndex >= static_cast<int>(prims.size()))
            return false;
        const GltfPrimitiveData& prim = prims[static_cast<size_t>(desc.primitiveIndex)];
        out.vertices = prim.mesh.vertices;
        out.indices = prim.mesh.indices;
        return !out.vertices.empty() && !out.indices.empty();
#else
        return false;
#endif
    }
    MeshData data = makeMesh(desc);
    out.vertices = std::move(data.vertices);
    out.indices = std::move(data.indices);
    return !out.vertices.empty() && !out.indices.empty();
}

bool queryGltfMaterial(const std::string& assetPath, int meshIndex, int primitiveIndex,
                       MaterialDesc& out) {
#if defined(_WIN32) || defined(__APPLE__)
    auto asset = getGltfAsset(assetPath);
    if (!asset || !asset->ok) return false;
    if (meshIndex < 0 || meshIndex >= static_cast<int>(asset->meshes.size())) return false;
    const auto& prims = asset->meshes[static_cast<size_t>(meshIndex)];
    if (primitiveIndex < 0 || primitiveIndex >= static_cast<int>(prims.size())) return false;
    const GltfPrimitiveData& prim = prims[static_cast<size_t>(primitiveIndex)];
    if (prim.materialIndex >= 0 &&
        prim.materialIndex < static_cast<int>(asset->materials.size())) {
        out = asset->materials[static_cast<size_t>(prim.materialIndex)];
    } else {
        out = MaterialDesc{};
        out.useTexture = false;
    }
    out.useTexture = prim.textureIndex >= 0;
    out.gltfPath = assetPath;
    out.gltfMeshIndex = meshIndex;
    out.gltfPrimitiveIndex = primitiveIndex;
    return true;
#else
    (void)assetPath;
    (void)meshIndex;
    (void)primitiveIndex;
    (void)out;
    return false;
#endif
}

bool queryGltfMaterialInfo(const std::string& assetPath, int meshIndex, int primitiveIndex,
                           GltfMaterialInfo& out) {
#if defined(_WIN32) || defined(__APPLE__)
    out = GltfMaterialInfo{};
    auto asset = getGltfAsset(assetPath);
    if (!asset || !asset->ok) return false;
    if (meshIndex < 0 || meshIndex >= static_cast<int>(asset->meshes.size())) return false;
    const auto& prims = asset->meshes[static_cast<size_t>(meshIndex)];
    if (primitiveIndex < 0 || primitiveIndex >= static_cast<int>(prims.size())) return false;
    const GltfPrimitiveData& prim = prims[static_cast<size_t>(primitiveIndex)];
    if (prim.materialIndex < 0 ||
        prim.materialIndex >= static_cast<int>(asset->materials.size()))
        return false;
    const MaterialDesc& m = asset->materials[static_cast<size_t>(prim.materialIndex)];
    out.valid = true;
    if (prim.materialIndex < static_cast<int>(asset->materialNames.size()))
        out.name = asset->materialNames[static_cast<size_t>(prim.materialIndex)];
    out.baseColor = m.baseColor;
    out.opacity = m.opacity;
    out.metallic = m.metallic;
    out.roughness = m.roughness;
    out.emissive = m.emissiveColor;
    out.unlit = m.unlit;
    out.alphaMask = m.alphaMask;
    auto fillTex = [&](int index, bool& has, int& w, int& h) {
        if (index < 0 || index >= static_cast<int>(asset->textures.size())) return;
        const GltfTextureData& t = asset->textures[static_cast<size_t>(index)];
        has = true;
        w = t.width;
        h = t.height;
    };
    fillTex(m.gltfBaseColorTexture, out.hasBaseColorTexture, out.baseColorWidth,
            out.baseColorHeight);
    fillTex(m.gltfMetallicRoughnessTexture, out.hasMetallicRoughnessTexture,
            out.metallicRoughnessWidth, out.metallicRoughnessHeight);
    fillTex(m.gltfNormalTexture, out.hasNormalTexture, out.normalWidth, out.normalHeight);
    out.normalScale = m.gltfNormalScale;
    fillTex(m.gltfOcclusionTexture, out.hasOcclusionTexture, out.occlusionWidth,
            out.occlusionHeight);
    out.occlusionStrength = m.gltfOcclusionStrength;
    fillTex(m.gltfEmissiveTexture, out.hasEmissiveTexture, out.emissiveWidth,
            out.emissiveHeight);
    return true;
#else
    (void)assetPath;
    (void)meshIndex;
    (void)primitiveIndex;
    (void)out;
    return false;
#endif
}

bool queryGltfAnimations(const std::string& assetPath,
                         std::vector<GltfAnimationInfo>& out) {
#if defined(_WIN32) || defined(__APPLE__)
    out.clear();
    auto asset = getGltfAsset(assetPath);
    if (!asset || !asset->ok) return false;
    out.reserve(asset->animations.size());
    for (size_t i = 0; i < asset->animations.size(); ++i) {
        const GltfAnimation& a = asset->animations[i];
        GltfAnimationInfo info;
        info.name = a.name.empty() ? ("Animation " + std::to_string(i)) : a.name;
        info.duration = a.duration;
        out.push_back(std::move(info));
    }
    return true;
#else
    (void)assetPath;
    (void)out;
    return false;
#endif
}

void shutdown() {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(renderMutex());
    state().release();
#elif defined(__APPLE__)
    shutdownMetal();
#endif
}

bool postProcessingSupported() {
#if defined(_WIN32)
    // D3D11 backend owns the full HDR multi-pass chain (SSAO, bloom, DoF, grade, FXAA).
    return true;
#else
    // The Metal backend currently implements analytic fog, shadows, MSAA/SSAA and
    // tonemapping; the SSAO/bloom/DoF/grade passes have not been ported yet.
    return false;
#endif
}

bool render(const RenderRequest& request, std::vector<uint8_t>& outBgra, int& outWidth,
            int& outHeight) {
#if defined(_WIN32)
    if (request.width <= 0 || request.height <= 0) return false;
    std::lock_guard<std::mutex> lock(renderMutex());
    EngineState& s = state();
    if (!s.createDevice()) return false;

    const float scale = std::clamp(request.internalScale, 0.25f, 2.0f);
    const int rw = std::clamp(static_cast<int>(std::lround(request.width * scale)), 16, 4096);
    const int rh = std::clamp(static_cast<int>(std::lround(request.height * scale)), 16, 4096);
    bool useHdr = false;
    if (request.hdrPipeline && s.ensurePostResources(rw, rh, request.msaa)) useHdr = true;
    EngineState::RenderTarget* target = s.ensureTarget(rw, rh, useHdr ? false : request.msaa);
    if (!target) return false;

    ID3D11Texture2D* envTex = nullptr;
    ID3D11ShaderResourceView* envSrv = nullptr;
    const bool hasEnv = request.environment.width > 0 && request.environment.height > 0 &&
                        request.environment.bgra &&
                        createTextureFromDesc(request.environment, &envTex, &envSrv);
    auto releaseEnv = [&]() {
        if (envSrv) { envSrv->Release(); envSrv = nullptr; }
        if (envTex) { envTex->Release(); envTex = nullptr; }
    };

    ID3D11RenderTargetView* rtv = target->rtv;
    ID3D11DepthStencilView* activeDsv = target->dsv;
    if (useHdr) {
        if (s.postRes.msaa) {
            rtv = s.postRes.hdrMsaaRtv;
            activeDsv = s.postRes.depthMsaaDsv;
        } else {
            rtv = s.postRes.hdr.rtv;
            activeDsv = s.postRes.depthDsv;
        }
    } else if (target->samples > 1) {
        rtv = target->msaaRtv;
        activeDsv = target->msaaDsv;
    }
    s.ctx->OMSetRenderTargets(1, &rtv, activeDsv);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(rw);
    vp.Height = static_cast<float>(rh);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    s.ctx->RSSetViewports(1, &vp);

    const float ca = std::clamp(request.clearColor.a, 0.0f, 1.0f);
    auto toLinearClear = [&](float v) {
        v = std::clamp(v, 0.0f, 1.0f);
        return useHdr ? std::pow(v, 2.2f) : v;
    };
    const float clear[4] = {toLinearClear(request.clearColor.b) * ca,
                            toLinearClear(request.clearColor.g) * ca,
                            toLinearClear(request.clearColor.r) * ca, ca};
    s.ctx->ClearRenderTargetView(rtv, clear);
    s.ctx->ClearDepthStencilView(activeDsv, D3D11_CLEAR_DEPTH, 1.0f, 0);

    s.ctx->IASetInputLayout(s.layout);
    s.ctx->VSSetShader(s.vs, nullptr, 0);
    s.ctx->PSSetShader(s.ps, nullptr, 0);
    ID3D11SamplerState* samp = s.sampler;
    s.ctx->PSSetSamplers(0, 1, &samp);
    s.ctx->RSSetState(s.raster);
    s.ctx->OMSetDepthStencilState(s.depthState, 0);
    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    s.ctx->OMSetBlendState(s.blend, blendFactor, 0xFFFFFFFFu);

    const Vec3 camPos{request.camera.position[0], request.camera.position[1],
                      request.camera.position[2]};
    const Vec3 camTarget{request.camera.target[0], request.camera.target[1],
                         request.camera.target[2]};
    const float aspect = static_cast<float>(rw) / static_cast<float>(rh);
    const Mat4 view = lookAtRH(camPos, camTarget, {0.0f, 1.0f, 0.0f});
    const Mat4 proj = perspectiveRH(request.camera.fovDeg, aspect, request.camera.nearZ,
                                    request.camera.farZ);
    const Mat4 viewProj = multiply(view, proj);

    float ambient[3] = {request.ambient, request.ambient, request.ambient};
    float lightPosType[8][4]{};
    float lightDirRange[8][4]{};
    float lightColorIntensity[8][4]{};
    float lightCone[8][4]{};
    bool lightCastShadow[8]{};
    int lightCount = 0;
    for (const LightDesc& light : request.lights) {
        if (light.type == LightType::Ambient) {
            for (int k = 0; k < 3; ++k)
                ambient[k] += std::clamp(light.intensity, 0.0f, 8.0f) *
                              (k == 0 ? light.color.r : (k == 1 ? light.color.g : light.color.b));
            continue;
        }
        if (lightCount >= 8) break;
        const int li = lightCount++;
        lightCastShadow[li] = light.castShadow;
        lightPosType[li][0] = light.position[0];
        lightPosType[li][1] = light.position[1];
        lightPosType[li][2] = light.position[2];
        lightPosType[li][3] = static_cast<float>(static_cast<int>(light.type));
        const Vec3 dir = normalize({light.direction[0], light.direction[1], light.direction[2]});
        lightDirRange[li][0] = dir.x;
        lightDirRange[li][1] = dir.y;
        lightDirRange[li][2] = dir.z;
        lightDirRange[li][3] = std::max(0.01f, light.range);
        lightColorIntensity[li][0] = light.color.r;
        lightColorIntensity[li][1] = light.color.g;
        lightColorIntensity[li][2] = light.color.b;
        lightColorIntensity[li][3] = std::clamp(light.intensity, 0.0f, 16.0f);
        const float inner = std::clamp(light.coneInnerDeg, 1.0f, 89.0f) * 0.01745329252f;
        const float outer = std::clamp(light.coneOuterDeg, inner + 1.0f, 89.9f) * 0.01745329252f;
        lightCone[li][0] = std::cos(outer);
        lightCone[li][1] = std::cos(inner);
    }

    // Pick the first shadow-casting directional/spot light for the shadow map pass.
    Mat4 shadowViewProj = identity();
    int shadowLightIndex = -1;
    if (request.shadows) {
        Vec3 center{0.0f, 0.0f, 0.0f};
        float radius = 2.0f;
        if (!request.geometries.empty()) {
            Vec3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
            for (const GeometryDesc& g : request.geometries) {
                const float ext = std::max(
                    0.5f, g.mesh.size * g.scale * std::max({g.scaleXYZ[0], g.scaleXYZ[1],
                                                            g.scaleXYZ[2]}) * 1.5f);
                for (int k = 0; k < 3; ++k) {
                    mn.x = std::min(mn.x, g.position[0] - ext);
                    mn.y = std::min(mn.y, g.position[1] - ext);
                    mn.z = std::min(mn.z, g.position[2] - ext);
                    mx.x = std::max(mx.x, g.position[0] + ext);
                    mx.y = std::max(mx.y, g.position[1] + ext);
                    mx.z = std::max(mx.z, g.position[2] + ext);
                }
            }
            center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
            const Vec3 half{(mx.x - mn.x) * 0.5f, (mx.y - mn.y) * 0.5f, (mx.z - mn.z) * 0.5f};
            radius = std::max(1.0f, std::sqrt(dot(half, half)));
        }
        for (int li = 0; li < lightCount; ++li) {
            if (!lightCastShadow[li]) continue;
            const int type = static_cast<int>(lightPosType[li][3] + 0.5f);
            if (type != 0 && type != 2) continue;
            const Vec3 dir{lightDirRange[li][0], lightDirRange[li][1], lightDirRange[li][2]};
            if (type == 0) {
                const Vec3 eye = center - dir * (radius * 3.0f + 5.0f);
                const Vec3 up = std::fabs(dir.y) > 0.95f ? Vec3{0.0f, 0.0f, 1.0f}
                                                         : Vec3{0.0f, 1.0f, 0.0f};
                const Mat4 view = lookAtRH(eye, center, up);
                const float halfExtent = radius * 1.25f + 0.5f;
                const Mat4 proj = orthoRH(halfExtent, halfExtent, 0.1f, radius * 6.0f + 20.0f);
                shadowViewProj = multiply(view, proj);
            } else {
                const Vec3 eye{lightPosType[li][0], lightPosType[li][1], lightPosType[li][2]};
                const Vec3 target = eye + dir * std::max(1.0f, lightDirRange[li][3]);
                const Mat4 view = lookAtRH(eye, target, {0.0f, 1.0f, 0.0f});
                const float outerDeg =
                    std::acos(std::clamp(lightCone[li][0], -1.0f, 1.0f)) * 57.2957795f;
                const Mat4 proj = perspectiveRH(std::clamp(outerDeg * 2.0f, 10.0f, 150.0f),
                                                1.0f, 0.05f,
                                                std::max(1.0f, lightDirRange[li][3]));
                shadowViewProj = multiply(view, proj);
            }
            shadowLightIndex = li;
            break;
        }
    }
    const bool shadowEnabled = shadowLightIndex >= 0;

    // Depth-only shadow pass (primitives and static glTF; skinned/morphed meshes cast no
    // shadow in this pass yet).
    if (shadowEnabled) {
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        s.ctx->PSSetShaderResources(5, 2, nullSrvs);
        ID3D11RenderTargetView* noRtv = nullptr;
        s.ctx->OMSetRenderTargets(1, &noRtv, s.shadowDsv);
        D3D11_VIEWPORT svp{};
        svp.Width = 1024.0f;
        svp.Height = 1024.0f;
        svp.MaxDepth = 1.0f;
        s.ctx->RSSetViewports(1, &svp);
        s.ctx->ClearDepthStencilView(s.shadowDsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        s.ctx->IASetInputLayout(s.layout);
        s.ctx->VSSetShader(s.vs, nullptr, 0);
        s.ctx->PSSetShader(nullptr, nullptr, 0);
        s.ctx->RSSetState(s.raster);
        s.ctx->OMSetDepthStencilState(s.depthState, 0);
        s.ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        s.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (const GeometryDesc& geo : request.geometries) {
            MeshGpu* mesh = s.getMesh(geo.mesh);
            if (!mesh) continue;
            const Mat4 geoWorld = geometryWorldMatrix(geo);
            GltfAsset* gltfAsset = mesh->gltf.get();
            const GltfPrimitiveData* gltfPrim = nullptr;
            if (gltfAsset && mesh->gltfMesh >= 0 && mesh->gltfPrimitive >= 0 &&
                mesh->gltfMesh < static_cast<int>(gltfAsset->meshes.size())) {
                const auto& prims = gltfAsset->meshes[static_cast<size_t>(mesh->gltfMesh)];
                if (mesh->gltfPrimitive < static_cast<int>(prims.size()))
                    gltfPrim = &prims[static_cast<size_t>(mesh->gltfPrimitive)];
            }
            if (gltfPrim && (gltfPrim->skinned || gltfPrim->morphTargetCount > 0)) continue;
            std::vector<GltfNodeData> poseLocal;
            std::vector<Mat4> poseWorld;
            if (gltfAsset && !gltfAsset->nodes.empty())
                evaluateGltfPose(*gltfAsset, geo.mesh.animationIndex, request.time,
                                 geo.mesh.animationSpeed, poseLocal, poseWorld);
            std::vector<int> instanceNodes;
            if (gltfAsset && mesh->gltfMesh >= 0 &&
                mesh->gltfMesh < static_cast<int>(gltfAsset->meshNodes.size()))
                instanceNodes = gltfAsset->meshNodes[static_cast<size_t>(mesh->gltfMesh)];
            if (instanceNodes.empty()) instanceNodes.push_back(-1);
            for (const int nodeIndex : instanceNodes) {
                Mat4 nodeWorld = identity();
                if (nodeIndex >= 0 && nodeIndex < static_cast<int>(poseWorld.size()))
                    nodeWorld = poseWorld[static_cast<size_t>(nodeIndex)];
                const Mat4 world = multiply(nodeWorld, geoWorld);
                CBData shadowCb{};
                matToFloat(world, shadowCb.world);
                matToFloat(shadowViewProj, shadowCb.viewProj);
                s.ctx->UpdateSubresource(s.cb, 0, nullptr, &shadowCb, 0, 0);
                ID3D11Buffer* cbs[1] = {s.cb};
                s.ctx->VSSetConstantBuffers(0, 1, cbs);
                UINT stride = sizeof(Vertex);
                UINT offset = 0;
                ID3D11Buffer* vb = mesh->vb;
                s.ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                s.ctx->IASetIndexBuffer(mesh->ib, DXGI_FORMAT_R32_UINT, 0);
                s.ctx->DrawIndexed(mesh->indexCount, 0, 0);
            }
        }
        // Restore the main pass target/viewport.
        s.ctx->OMSetRenderTargets(1, &rtv, activeDsv);
        s.ctx->RSSetViewports(1, &vp);
    }

    // Sky / environment background pass (fullscreen triangle, no depth).
    if (hasEnv && request.environmentBackground) {
        CBData skyCb{};
        matToFloat(invert4(viewProj), skyCb.invViewProj);
        skyCb.cameraPos[0] = camPos.x;
        skyCb.cameraPos[1] = camPos.y;
        skyCb.cameraPos[2] = camPos.z;
        skyCb.cameraPos[3] = 1.0f;
        skyCb.envParams[0] = 1.0f;
        skyCb.envParams[1] = std::clamp(request.environmentIntensity, 0.0f, 8.0f);
        skyCb.envParams[2] = request.environmentRotationDeg * 0.01745329252f;
        skyCb.envParams[3] = 1.0f;
        skyCb.toneParams[0] = static_cast<float>(std::clamp(request.toneMap, 0, 2));
        skyCb.frameParams[0] = std::clamp(request.exposure, 0.05f, 8.0f);
        skyCb.fogColor[0] = request.fogColor.r;
        skyCb.fogColor[1] = request.fogColor.g;
        skyCb.fogColor[2] = request.fogColor.b;
        skyCb.fogColor[3] = 1.0f;
        skyCb.fogParams[0] = static_cast<float>(std::clamp(request.fogMode, 0, 3));
        skyCb.fogParams[1] = std::max(0.0f, request.fogDensity);
        skyCb.fogParams[2] = request.fogStart;
        skyCb.fogParams[3] = std::max(request.fogStart + 0.01f, request.fogEnd);
        skyCb.fogHeight[0] = std::max(0.0f, request.fogHeightFalloff);
        skyCb.fogHeight[1] = request.fogHeightBase;
        skyCb.fogHeight[2] = useHdr ? 1.0f : 0.0f;
        skyCb.fogHeight[3] = 0.0f;
        s.ctx->UpdateSubresource(s.cb, 0, nullptr, &skyCb, 0, 0);
        ID3D11Buffer* cbs[1] = {s.cb};
        s.ctx->VSSetConstantBuffers(0, 1, cbs);
        s.ctx->PSSetConstantBuffers(0, 1, cbs);
        ID3D11ShaderResourceView* skySrvs[2] = {s.shadowSrv, envSrv};
        s.ctx->PSSetShaderResources(5, 2, skySrvs);
        ID3D11SamplerState* skySamp = s.sampler;
        s.ctx->PSSetSamplers(0, 1, &skySamp);
        s.ctx->IASetInputLayout(nullptr);
        s.ctx->VSSetShader(s.skyVS, nullptr, 0);
        s.ctx->PSSetShader(s.skyPS, nullptr, 0);
        s.ctx->OMSetDepthStencilState(s.skyDepthState, 0);
        s.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        s.ctx->Draw(3, 0);
    }

    for (const GeometryDesc& geo : request.geometries) {
        MeshGpu* mesh = s.getMesh(geo.mesh);
        if (!mesh) continue;

        GltfAsset* gltfAsset = mesh->gltf.get();
        const GltfPrimitiveData* gltfPrim = nullptr;
        if (gltfAsset && mesh->gltfMesh >= 0 && mesh->gltfPrimitive >= 0 &&
            mesh->gltfMesh < static_cast<int>(gltfAsset->meshes.size())) {
            const auto& prims = gltfAsset->meshes[static_cast<size_t>(mesh->gltfMesh)];
            if (mesh->gltfPrimitive < static_cast<int>(prims.size()))
                gltfPrim = &prims[static_cast<size_t>(mesh->gltfPrimitive)];
        }

        // Pick the material: embedded glTF material unless a node material was wired.
        MaterialDesc mat = geo.material;
        if (geo.useAssetMaterial && gltfAsset) {
            if (gltfPrim && gltfPrim->materialIndex >= 0 &&
                gltfPrim->materialIndex < static_cast<int>(gltfAsset->materials.size()))
                mat = gltfAsset->materials[static_cast<size_t>(gltfPrim->materialIndex)];
            else {
                mat = MaterialDesc{};
                mat.useTexture = false;
            }
        }

        // Resolve PBR texture maps (base color, metallic-roughness, normal, occlusion,
        // emissive). glTF materials carry texture indices into the cached asset.
        GltfAsset* mapAsset = nullptr;
        if (geo.useAssetMaterial && gltfAsset)
            mapAsset = gltfAsset;
        else if (!mat.gltfPath.empty()) {
            auto found = getGltfAsset(mat.gltfPath);
            mapAsset = found.get();
        }
        auto resolveSrv = [&](int texIndex) -> ID3D11ShaderResourceView* {
            if (!mapAsset || !mapAsset->ok || texIndex < 0 ||
                texIndex >= static_cast<int>(mapAsset->textures.size()))
                return nullptr;
            return s.ensureGltfTexture(mapAsset->textures[static_cast<size_t>(texIndex)]);
        };
        ID3D11ShaderResourceView* baseSrv = resolveSrv(mat.gltfBaseColorTexture);
        ID3D11ShaderResourceView* mrSrv = resolveSrv(mat.gltfMetallicRoughnessTexture);
        ID3D11ShaderResourceView* normalSrv = resolveSrv(mat.gltfNormalTexture);
        ID3D11ShaderResourceView* occSrv = resolveSrv(mat.gltfOcclusionTexture);
        ID3D11ShaderResourceView* emissiveSrv = resolveSrv(mat.gltfEmissiveTexture);
        if (!mat.useTexture) baseSrv = nullptr;

        ID3D11Texture2D* tempTex = nullptr;
        ID3D11ShaderResourceView* tempSrv = nullptr;
        bool hasNodeTexture = false;
        const bool hasNodeTexDesc = mat.useTexture && mat.texture.width > 0 &&
                                    mat.texture.height > 0 && mat.texture.bgra;
        if (hasNodeTexDesc) {
            // An explicit node texture always wins over the embedded base-color map while
            // glTF material maps keep resolving from gltfPath.
            baseSrv = nullptr;
            if (createTextureFromDesc(mat.texture, &tempTex, &tempSrv)) {
                baseSrv = tempSrv;
                hasNodeTexture = true;
            }
        }
        (void)hasNodeTexture;
        ID3D11Texture2D* tempMapTex[4] = {nullptr, nullptr, nullptr, nullptr};
        ID3D11ShaderResourceView* tempMapSrv[4] = {nullptr, nullptr, nullptr, nullptr};
        auto applyNodeMap = [&](const TextureDesc& desc, ID3D11ShaderResourceView*& srv,
                                int slot) {
            if (desc.width <= 0 || desc.height <= 0 || !desc.bgra) return;
            if (createTextureFromDesc(desc, &tempMapTex[slot], &tempMapSrv[slot])) {
                srv = tempMapSrv[slot];
            }
        };
        applyNodeMap(mat.metallicRoughnessTexture, mrSrv, 0);
        applyNodeMap(mat.normalTexture, normalSrv, 1);
        applyNodeMap(mat.occlusionTexture, occSrv, 2);
        applyNodeMap(mat.emissiveTexture, emissiveSrv, 3);
        const bool hasBaseTex = baseSrv != nullptr;
        const bool hasMR = mrSrv != nullptr;
        const bool hasNormal = normalSrv != nullptr;
        const bool hasOcclusion = occSrv != nullptr;
        const bool hasEmissive = emissiveSrv != nullptr;

        ID3D11ShaderResourceView* srvs[5] = {hasBaseTex ? baseSrv : s.whiteSrv,
                                             hasMR ? mrSrv : s.whiteSrv,
                                             hasNormal ? normalSrv : s.whiteSrv,
                                             hasOcclusion ? occSrv : s.whiteSrv,
                                             hasEmissive ? emissiveSrv : s.whiteSrv};
        s.ctx->PSSetShaderResources(0, 5, srvs);
        ID3D11ShaderResourceView* extraSrvs[2] = {s.shadowSrv,
                                                  hasEnv ? envSrv : s.whiteSrv};
        s.ctx->PSSetShaderResources(5, 2, extraSrvs);

        const Mat4 geoWorld = geometryWorldMatrix(geo);

        // Evaluate node/skin animation once per geometry.
        std::vector<GltfNodeData> poseLocal;
        std::vector<Mat4> poseWorld;
        if (gltfAsset && !gltfAsset->nodes.empty()) {
            evaluateGltfPose(*gltfAsset, geo.mesh.animationIndex, request.time,
                             geo.mesh.animationSpeed, poseLocal, poseWorld);
        }

        // Collect mesh instances: glTF meshes can be referenced by several nodes.
        std::vector<int> instanceNodes;
        if (gltfAsset && mesh->gltfMesh >= 0 &&
            mesh->gltfMesh < static_cast<int>(gltfAsset->meshNodes.size())) {
            instanceNodes = gltfAsset->meshNodes[static_cast<size_t>(mesh->gltfMesh)];
        }
        if (instanceNodes.empty()) instanceNodes.push_back(-1);

        CBData baseCb{};
        matToFloat(viewProj, baseCb.viewProj);
        baseCb.baseColor[0] = mat.baseColor.r;
        baseCb.baseColor[1] = mat.baseColor.g;
        baseCb.baseColor[2] = mat.baseColor.b;
        baseCb.baseColor[3] = mat.baseColor.a;
        baseCb.emissive[0] = mat.emissiveColor.r;
        baseCb.emissive[1] = mat.emissiveColor.g;
        baseCb.emissive[2] = mat.emissiveColor.b;
        baseCb.emissive[3] = 1.0f;
        baseCb.matParams[0] = std::clamp(mat.metallic, 0.0f, 1.0f);
        baseCb.matParams[1] = std::clamp(mat.roughness, 0.04f, 1.0f);
        baseCb.matParams[2] = std::clamp(mat.opacity, 0.01f, 1.0f);
        baseCb.matParams[3] = mat.unlit ? 1.0f : 0.0f;
        baseCb.cameraPos[0] = camPos.x;
        baseCb.cameraPos[1] = camPos.y;
        baseCb.cameraPos[2] = camPos.z;
        baseCb.cameraPos[3] = 1.0f;
        baseCb.ambient[0] = ambient[0];
        baseCb.ambient[1] = ambient[1];
        baseCb.ambient[2] = ambient[2];
        baseCb.ambient[3] = 1.0f;
        baseCb.frameParams[0] = std::clamp(request.exposure, 0.05f, 8.0f);
        baseCb.frameParams[1] = static_cast<float>(lightCount);
        baseCb.frameParams[2] = hasBaseTex ? 1.0f : 0.0f;
        baseCb.frameParams[3] = mat.alphaMask ? 1.0f : 0.0f;
        baseCb.mapParams[0] = hasMR ? 1.0f : 0.0f;
        baseCb.mapParams[1] = hasNormal ? 1.0f : 0.0f;
        baseCb.mapParams[2] = hasOcclusion ? 1.0f : 0.0f;
        baseCb.mapParams[3] = hasEmissive ? 1.0f : 0.0f;
        baseCb.textureParams[0] = mat.gltfNormalScale;
        baseCb.textureParams[1] = mat.gltfOcclusionStrength;
        baseCb.textureParams[2] = std::max(0.0f, mat.emission);
        baseCb.textureParams[3] = std::clamp(mat.alphaCutoff, 0.0f, 1.0f);
        matToFloat(shadowViewProj, baseCb.lightViewProj);
        matToFloat(invert4(viewProj), baseCb.invViewProj);
        baseCb.shadowParams[0] = shadowEnabled ? 1.0f : 0.0f;
        baseCb.shadowParams[1] = std::max(0.0001f, request.shadowBias);
        baseCb.shadowParams[2] = std::clamp(request.shadowStrength, 0.0f, 1.0f);
        baseCb.shadowParams[3] = shadowEnabled ? static_cast<float>(shadowLightIndex) : -1.0f;
        baseCb.envParams[0] = hasEnv ? 1.0f : 0.0f;
        baseCb.envParams[1] = std::clamp(request.environmentIntensity, 0.0f, 8.0f);
        baseCb.envParams[2] = request.environmentRotationDeg * 0.01745329252f;
        baseCb.envParams[3] = (hasEnv && request.environmentBackground) ? 1.0f : 0.0f;
        baseCb.toneParams[0] = static_cast<float>(std::clamp(request.toneMap, 0, 2));
        baseCb.fogColor[0] = request.fogColor.r;
        baseCb.fogColor[1] = request.fogColor.g;
        baseCb.fogColor[2] = request.fogColor.b;
        baseCb.fogColor[3] = 1.0f;
        baseCb.fogParams[0] = static_cast<float>(std::clamp(request.fogMode, 0, 3));
        baseCb.fogParams[1] = std::max(0.0f, request.fogDensity);
        baseCb.fogParams[2] = request.fogStart;
        baseCb.fogParams[3] = std::max(request.fogStart + 0.01f, request.fogEnd);
        baseCb.fogHeight[0] = std::max(0.0f, request.fogHeightFalloff);
        baseCb.fogHeight[1] = request.fogHeightBase;
        baseCb.fogHeight[2] = useHdr ? 1.0f : 0.0f;
        baseCb.fogHeight[3] = 0.0f;
        std::memcpy(baseCb.lightPosType, lightPosType, sizeof(lightPosType));
        std::memcpy(baseCb.lightDirRange, lightDirRange, sizeof(lightDirRange));
        std::memcpy(baseCb.lightColorIntensity, lightColorIntensity, sizeof(lightColorIntensity));
        std::memcpy(baseCb.lightCone, lightCone, sizeof(lightCone));

        ID3D11Buffer* cbs[1] = {s.cb};
        s.ctx->VSSetConstantBuffers(0, 1, cbs);
        s.ctx->PSSetConstantBuffers(0, 1, cbs);
        s.ctx->IASetInputLayout(s.layout);
        s.ctx->VSSetShader(s.vs, nullptr, 0);
        s.ctx->PSSetShader(s.ps, nullptr, 0);
        ID3D11SamplerState* samp = s.sampler;
        s.ctx->PSSetSamplers(0, 1, &samp);
        s.ctx->RSSetState(s.raster);
        s.ctx->OMSetDepthStencilState(s.depthState, 0);
        const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        s.ctx->OMSetBlendState(s.blend, blendFactor, 0xFFFFFFFFu);
        s.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        for (const int nodeIndex : instanceNodes) {
            Mat4 nodeWorld = identity();
            if (nodeIndex >= 0 && nodeIndex < static_cast<int>(poseWorld.size()))
                nodeWorld = poseWorld[static_cast<size_t>(nodeIndex)];

            static const std::vector<Vertex> kEmptyVerts;
            const auto& rawVerts = gltfPrim ? gltfPrim->mesh.vertices : kEmptyVerts;
            std::vector<Vertex> morphedVerts;
            bool morphApplied = false;
            if (gltfPrim && gltfPrim->morphTargetCount > 0 && nodeIndex >= 0 &&
                nodeIndex < static_cast<int>(poseLocal.size())) {
                const auto& weights =
                    poseLocal[static_cast<size_t>(nodeIndex)].morphWeights;
                const size_t targets =
                    static_cast<size_t>(gltfPrim->morphTargetCount);
                bool anyWeight = false;
                for (size_t t = 0; t < targets; ++t) {
                    if (t < weights.size() && std::fabs(weights[t]) > 1e-6f) {
                        anyWeight = true;
                        break;
                    }
                }
                if (anyWeight && !rawVerts.empty()) {
                    morphedVerts = rawVerts;
                    const size_t vcount = rawVerts.size();
                    for (size_t t = 0; t < targets; ++t) {
                        const float w = t < weights.size() ? weights[t] : 0.0f;
                        if (std::fabs(w) <= 1e-6f) continue;
                        const size_t base = t * vcount * 3;
                        if (base + vcount * 3 > gltfPrim->morphPositions.size()) continue;
                        for (size_t vi = 0; vi < vcount; ++vi) {
                            const size_t pi = base + vi * 3;
                            Vertex& v = morphedVerts[vi];
                            v.x += w * gltfPrim->morphPositions[pi];
                            v.y += w * gltfPrim->morphPositions[pi + 1];
                            v.z += w * gltfPrim->morphPositions[pi + 2];
                            if (pi + 2 < gltfPrim->morphNormals.size()) {
                                v.nx += w * gltfPrim->morphNormals[pi];
                                v.ny += w * gltfPrim->morphNormals[pi + 1];
                                v.nz += w * gltfPrim->morphNormals[pi + 2];
                            }
                        }
                    }
                    for (Vertex& v : morphedVerts) {
                        const Vec3 nn = normalize(Vec3{v.nx, v.ny, v.nz});
                        v.nx = nn.x;
                        v.ny = nn.y;
                        v.nz = nn.z;
                    }
                    morphApplied = true;
                }
            }

            const bool skinned =
                gltfAsset && gltfPrim && gltfPrim->skinned && nodeIndex >= 0 &&
                nodeIndex < static_cast<int>(gltfAsset->nodes.size()) &&
                gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex >= 0 &&
                gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex <
                    static_cast<int>(gltfAsset->skins.size()) &&
                !gltfPrim->skinJoints.empty() && !poseWorld.empty();

            Mat4 world;
            ID3D11Buffer* vertexBuffer = mesh->vb;
            if (skinned) {
                const GltfSkinData& skin = gltfAsset->skins[static_cast<size_t>(
                    gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex)];
                std::vector<Mat4> skinMats(skin.joints.size(), identity());
                for (size_t j = 0; j < skin.joints.size(); ++j) {
                    const int jointNode = skin.joints[j];
                    const Mat4 jointWorld =
                        (jointNode >= 0 && jointNode < static_cast<int>(poseWorld.size()))
                            ? poseWorld[static_cast<size_t>(jointNode)]
                            : identity();
                    const Mat4& ibm =
                        j < skin.inverseBind.size() ? skin.inverseBind[j] : identity();
                    // Row-vector order: bind-inverse first, then joint world.
                    skinMats[j] = multiply(ibm, jointWorld);
                }
                const auto& srcVerts = morphApplied ? morphedVerts : rawVerts;
                std::vector<Vertex> skinnedVerts(srcVerts.size());
                for (size_t vi = 0; vi < srcVerts.size(); ++vi) {
                    const Vertex& v = srcVerts[vi];
                    Vec3 pos{0.0f, 0.0f, 0.0f};
                    Vec3 nrm{0.0f, 0.0f, 0.0f};
                    for (int k = 0; k < 4; ++k) {
                        const float w = gltfPrim->skinWeights[vi * 4 + static_cast<size_t>(k)];
                        if (w <= 1e-6f) continue;
                        const uint16_t jSlot =
                            gltfPrim->skinJoints[vi * 4 + static_cast<size_t>(k)];
                        if (jSlot >= skinMats.size()) continue;
                        const Mat4& sm = skinMats[jSlot];
                        const Vec3 tp = transformPoint(sm, Vec3{v.x, v.y, v.z});
                        const Vec3 tn = transformDir(sm, Vec3{v.nx, v.ny, v.nz});
                        pos = pos + tp * w;
                        nrm = nrm + tn * w;
                    }
                    const Vec3 nn = normalize(nrm);
                    skinnedVerts[vi] = {pos.x, pos.y, pos.z, nn.x, nn.y, nn.z, v.u, v.v};
                }
                if (s.uploadDynamicVertices(skinnedVerts)) {
                    vertexBuffer = s.dynVb;
                    world = geoWorld; // skinned vertices are already in world space
                } else {
                    // Fall back to the raw mesh if the dynamic upload failed.
                    world = multiply(nodeWorld, geoWorld);
                    vertexBuffer = mesh->vb;
                }
            } else {
                world = multiply(nodeWorld, geoWorld);
                if (morphApplied && s.uploadDynamicVertices(morphedVerts))
                    vertexBuffer = s.dynVb;
            }

            CBData cb = baseCb;
            matToFloat(world, cb.world);
            s.ctx->UpdateSubresource(s.cb, 0, nullptr, &cb, 0, 0);

            UINT stride = sizeof(Vertex);
            UINT offset = 0;
            s.ctx->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
            s.ctx->IASetIndexBuffer(mesh->ib, DXGI_FORMAT_R32_UINT, 0);
            s.ctx->DrawIndexed(mesh->indexCount, 0, 0);
        }

        bool anyTemp = tempSrv != nullptr;
        for (int k = 0; k < 4; ++k)
            if (tempMapSrv[k]) anyTemp = true;
        if (anyTemp) {
            ID3D11ShaderResourceView* nullSrvs[5] = {nullptr, nullptr, nullptr, nullptr,
                                                     nullptr};
            s.ctx->PSSetShaderResources(0, 5, nullSrvs);
        }
        if (tempSrv) tempSrv->Release();
        if (tempTex) tempTex->Release();
        for (int k = 0; k < 4; ++k) {
            if (tempMapSrv[k]) tempMapSrv[k]->Release();
            if (tempMapTex[k]) tempMapTex[k]->Release();
        }
    }

    {
        ID3D11ShaderResourceView* nullSrvs[7] = {nullptr, nullptr, nullptr, nullptr,
                                                 nullptr, nullptr, nullptr};
        s.ctx->PSSetShaderResources(0, 7, nullSrvs);
    }
    if (useHdr) {
        const int hw = std::max(1, (rw + 1) / 2);
        const int hh = std::max(1, (rh + 1) / 2);
        if (s.postRes.msaa) {
            s.ctx->ResolveSubresource(s.postRes.hdr.tex, 0, s.postRes.hdrMsaaTex, 0,
                                      DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        ID3D11RenderTargetView* nullRtv = nullptr;
        s.ctx->OMSetRenderTargets(1, &nullRtv, nullptr);

        auto bindPostCb = [&](const PostCBData& data) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(s.ctx->Map(s.postCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &data, sizeof(data));
                s.ctx->Unmap(s.postCb, 0);
            }
            ID3D11Buffer* pcbs[1] = {s.postCb};
            s.ctx->PSSetConstantBuffers(0, 1, pcbs);
            s.ctx->VSSetConstantBuffers(0, 1, pcbs);
        };
        auto bindPostSrvs = [&](ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1,
                                ID3D11ShaderResourceView* t2, ID3D11ShaderResourceView* t3,
                                ID3D11ShaderResourceView* t4) {
            // Unbind any previous post render target first so its SRV is not dropped by the
            // D3D11 RTV/SRV hazard rule when it becomes the next pass's input.
            ID3D11RenderTargetView* none[1] = {nullptr};
            s.ctx->OMSetRenderTargets(1, none, nullptr);
            ID3D11ShaderResourceView* srvs[5] = {t0 ? t0 : s.whiteSrv, t1 ? t1 : s.whiteSrv,
                                                 t2 ? t2 : s.whiteSrv, t3 ? t3 : s.whiteSrv,
                                                 t4 ? t4 : s.whiteSrv};
            s.ctx->PSSetShaderResources(0, 5, srvs);
        };
        auto drawPost = [&](ID3D11RenderTargetView* outRtv, int vw, int vh,
                            ID3D11PixelShader* ps) {
            ID3D11RenderTargetView* targetsOut[1] = {outRtv};
            s.ctx->OMSetRenderTargets(1, targetsOut, nullptr);
            D3D11_VIEWPORT pv{};
            pv.Width = static_cast<float>(vw);
            pv.Height = static_cast<float>(vh);
            pv.MaxDepth = 1.0f;
            s.ctx->RSSetViewports(1, &pv);
            s.ctx->IASetInputLayout(nullptr);
            s.ctx->VSSetShader(s.postVS, nullptr, 0);
            s.ctx->PSSetShader(ps, nullptr, 0);
            ID3D11SamplerState* postSamp = s.sampler;
            s.ctx->PSSetSamplers(0, 1, &postSamp);
            s.ctx->RSSetState(s.raster);
            s.ctx->OMSetDepthStencilState(s.skyDepthState, 0);
            s.ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
            s.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            s.ctx->Draw(3, 0);
        };

        PostCBData pcb{};
        const Mat4 invViewProj = invert4(viewProj);
        std::memcpy(pcb.invViewProj, invViewProj.m, sizeof(invViewProj.m));
        pcb.cameraPos[0] = camPos.x;
        pcb.cameraPos[1] = camPos.y;
        pcb.cameraPos[2] = camPos.z;
        pcb.cameraPos[3] = request.camera.nearZ;
        pcb.viewport[0] = 1.0f / static_cast<float>(rw);
        pcb.viewport[1] = 1.0f / static_cast<float>(rh);
        pcb.viewport[2] = static_cast<float>(rw);
        pcb.viewport[3] = static_cast<float>(rh);
        pcb.bloom[0] = request.bloom ? 1.0f : 0.0f;
        pcb.bloom[1] = std::max(0.0f, request.bloomThreshold);
        pcb.bloom[2] = std::max(0.0f, request.bloomIntensity);
        pcb.bloom[3] = std::max(0.05f, request.bloomRadius);
        pcb.ssao[0] = request.ssao ? 1.0f : 0.0f;
        pcb.ssao[1] = std::clamp(request.ssaoStrength, 0.0f, 1.0f);
        pcb.ssao[2] = std::max(0.01f, request.ssaoRadius);
        pcb.ssao[3] = 0.0f;
        pcb.dof[0] = request.dof ? 1.0f : 0.0f;
        pcb.dof[1] = std::max(0.01f, request.dofFocusDistance);
        pcb.dof[2] = std::max(0.01f, request.dofFocusRange);
        pcb.dof[3] = std::clamp(request.dofStrength, 0.0f, 1.0f);
        pcb.grade[0] = std::clamp(request.postVignette, 0.0f, 1.0f);
        pcb.grade[1] = std::clamp(request.postGrain, 0.0f, 1.0f);
        pcb.grade[2] = std::clamp(request.postChromatic, 0.0f, 1.0f);
        pcb.grade[3] = static_cast<float>(std::fmod(std::max(0.0, request.time), 1000.0));
        pcb.colorAdj[0] = std::clamp(request.postSaturation, 0.0f, 3.0f);
        pcb.colorAdj[1] = std::clamp(request.postContrast, 0.0f, 3.0f);
        pcb.colorAdj[2] = std::clamp(request.exposure, 0.05f, 8.0f);
        pcb.colorAdj[3] = static_cast<float>(std::clamp(request.toneMap, 0, 2));

        // SSAO (half-res, skipped while MSAA is active because MSAA depth is not sampleable).
        const bool doSsao = request.ssao && !s.postRes.msaa;
        if (doSsao) {
            PostCBData aoCb = pcb;
            aoCb.extra[0] = 0.0f;
            bindPostCb(aoCb);
            bindPostSrvs(nullptr, nullptr, nullptr, nullptr, s.postRes.depth.srv);
            drawPost(s.postRes.ao.rtv, hw, hh, s.aoPS);
            // Separable blur of the AO buffer.
            const float aoStep = 1.0f / static_cast<float>(hw);
            PostCBData hCb = pcb;
            hCb.extra[0] = aoStep;
            hCb.extra[1] = 0.0f;
            bindPostCb(hCb);
            bindPostSrvs(nullptr, nullptr, nullptr, s.postRes.ao.srv, nullptr);
            drawPost(s.postRes.aoBlur.rtv, hw, hh, s.blurAoPS);
            PostCBData vCb = pcb;
            vCb.extra[0] = 0.0f;
            vCb.extra[1] = 1.0f / static_cast<float>(hh);
            bindPostCb(vCb);
            bindPostSrvs(nullptr, nullptr, nullptr, s.postRes.aoBlur.srv, nullptr);
            drawPost(s.postRes.ao.rtv, hw, hh, s.blurAoPS);
            pcb.ssao[0] = 1.0f;
        }

        // Bloom: bright-pass + separable blur at half resolution.
        const bool doBloom = request.bloom;
        if (doBloom) {
            bindPostCb(pcb);
            bindPostSrvs(s.postRes.hdr.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(s.postRes.bloomA.rtv, hw, hh, s.brightPS);
            const float br = pcb.bloom[3];
            PostCBData hCb = pcb;
            hCb.extra[0] = br / static_cast<float>(hw);
            hCb.extra[1] = 0.0f;
            bindPostCb(hCb);
            bindPostSrvs(s.postRes.bloomA.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(s.postRes.bloomB.rtv, hw, hh, s.blurPS);
            PostCBData vCb = pcb;
            vCb.extra[0] = 0.0f;
            vCb.extra[1] = br / static_cast<float>(hh);
            bindPostCb(vCb);
            bindPostSrvs(s.postRes.bloomB.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(s.postRes.bloomA.rtv, hw, hh, s.blurPS);
            pcb.bloom[0] = 1.0f;
        }

        // DoF: blur a half-res copy, composite blends by CoC from depth.
        const bool doDof = request.dof && !s.postRes.msaa;
        if (doDof) {
            PostCBData hCb = pcb;
            hCb.extra[0] = 1.5f / static_cast<float>(hw);
            hCb.extra[1] = 0.0f;
            bindPostCb(hCb);
            bindPostSrvs(s.postRes.hdr.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(s.postRes.dofA.rtv, hw, hh, s.blurPS);
            PostCBData vCb = pcb;
            vCb.extra[0] = 0.0f;
            vCb.extra[1] = 1.5f / static_cast<float>(hh);
            bindPostCb(vCb);
            bindPostSrvs(s.postRes.dofA.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(s.postRes.dofB.rtv, hw, hh, s.blurPS);
            pcb.dof[0] = 1.0f;
        } else {
            pcb.dof[0] = 0.0f;
        }

        // Composite to LDR (and optional FXAA into the final output target).
        bindPostCb(pcb);
        bindPostSrvs(s.postRes.hdr.srv,
                     doBloom ? s.postRes.bloomA.srv : nullptr,
                     doDof ? s.postRes.dofB.srv : nullptr,
                     doSsao ? s.postRes.ao.srv : nullptr,
                     s.postRes.depth.srv);
        ID3D11RenderTargetView* compositeOut = request.fxaa ? s.postRes.ldr.rtv : target->rtv;
        drawPost(compositeOut, rw, rh, s.compositePS);
        if (request.fxaa) {
            bindPostCb(pcb);
            bindPostSrvs(s.postRes.ldr.srv, nullptr, nullptr, nullptr, nullptr);
            drawPost(target->rtv, rw, rh, s.fxaaPS);
        }
        ID3D11ShaderResourceView* nullSrvs[7] = {nullptr, nullptr, nullptr, nullptr,
                                                 nullptr, nullptr, nullptr};
        s.ctx->PSSetShaderResources(0, 7, nullSrvs);
    } else if (target->samples > 1) {
        s.ctx->ResolveSubresource(target->rt, 0, target->msaaRt, 0,
                                  DXGI_FORMAT_R8G8B8A8_UNORM);
    }
    releaseEnv();
    s.ctx->CopyResource(target->staging, target->rt);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(s.ctx->Map(target->staging, 0, D3D11_MAP_READ, 0, &mapped))) return false;
    outWidth = rw;
    outHeight = rh;
    outBgra.resize(static_cast<size_t>(rw) * static_cast<size_t>(rh) * 4);
    for (int y = 0; y < rh; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData) +
                             static_cast<size_t>(y) * mapped.RowPitch;
        std::memcpy(outBgra.data() + static_cast<size_t>(y) * rw * 4, src,
                    static_cast<size_t>(rw) * 4);
    }
    s.ctx->Unmap(target->staging, 0);
    if (std::getenv("RONA_3D_DEBUG")) {
        static int lastW = -1, lastH = -1;
        static double lastTime = -1000.0;
        if (rw != lastW || rh != lastH ||
            std::fabs(request.time - lastTime) >= 1.0) {
            lastW = rw;
            lastH = rh;
            lastTime = request.time;
            size_t nonzero = 0;
            uint64_t hash = 1469598103934665603ull;
            for (size_t i = 0; i + 3 < outBgra.size(); i += 4) {
                if (outBgra[i] || outBgra[i + 1] || outBgra[i + 2] || outBgra[i + 3]) ++nonzero;
                hash ^= static_cast<uint64_t>(outBgra[i]) |
                        (static_cast<uint64_t>(outBgra[i + 1]) << 8) |
                        (static_cast<uint64_t>(outBgra[i + 2]) << 16);
                hash *= 1099511628211ull;
            }
            const size_t mid = (static_cast<size_t>(rh / 2) * rw + rw / 2) * 4;
            std::fprintf(stderr,
                         "rona-3d: rendered %dx%d time=%.2f pixels_nonzero=%zu "
                         "mid=(%u,%u,%u,%u) hash=%llx\n",
                         rw, rh, request.time, nonzero, outBgra[mid], outBgra[mid + 1],
                         outBgra[mid + 2], outBgra[mid + 3],
                         static_cast<unsigned long long>(hash));
        }
    }
    return true;
#elif defined(__APPLE__)
    return renderMetal(request, outBgra, outWidth, outHeight);
#else
    (void)request;
    (void)outBgra;
    (void)outWidth;
    (void)outHeight;
    return false;
#endif
}

} // namespace rona::engine3d
