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
#endif

namespace rona::engine3d {
namespace {

struct Vertex {
    float x, y, z;
    float nx, ny, nz;
    float u, v;
};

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

MeshData makeMesh(const MeshDesc& desc) {
    switch (desc.shape) {
        case MeshShape::Box: return makeBox();
        case MeshShape::Sphere: return makeSphere(desc.segments, desc.rings);
        case MeshShape::Torus: return makeTorus(desc.segments, desc.rings);
        case MeshShape::Plane: return makePlane();
        case MeshShape::Cylinder: return makeCylinder(desc.segments, desc.rings);
        case MeshShape::Gltf: break;
    }
    return makeSphere(desc.segments, desc.rings);
}

uint64_t meshKey(const MeshDesc& d) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    };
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

#if defined(_WIN32)

bool createTextureFromDesc(const TextureDesc& td, ID3D11Texture2D** outTex,
                           ID3D11ShaderResourceView** outSrv);

// --- glTF / GLB asset loader ---------------------------------------------------------
struct GltfTextureData {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
};

struct GltfPrimitiveData {
    MeshData mesh;
    int materialIndex = -1;
    int textureIndex = -1;
};

struct GltfAsset {
    bool ok = false;
    std::vector<std::vector<GltfPrimitiveData>> meshes;
    std::vector<MaterialDesc> materials;
    std::vector<int> materialTextures;
    std::vector<GltfTextureData> textures;
};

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

Mat4 nodeLocalMatrix(const cgltf_node* node) {
    if (node->has_matrix) {
        Mat4 m;
        // glTF stores column-major matrices; our row-vector world matrix has m[i][j]
        // equal to the glTF element at column i, row j (memory index i * 4 + j).
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) m.m[i][j] = node->matrix[i * 4 + j];
        return m;
    }
    Mat4 t = identity();
    Mat4 r = identity();
    Mat4 sc = identity();
    if (node->has_translation)
        t = translation(node->translation[0], node->translation[1], node->translation[2]);
    if (node->has_rotation)
        r = rotationFromQuat(node->rotation[0], node->rotation[1], node->rotation[2],
                             node->rotation[3]);
    if (node->has_scale) {
        sc.m[0][0] = node->scale[0];
        sc.m[1][1] = node->scale[1];
        sc.m[2][2] = node->scale[2];
    }
    return multiply(multiply(sc, r), t);
}

Mat4 nodeWorldMatrix(const cgltf_node* node) {
    Mat4 m = nodeLocalMatrix(node);
    for (const cgltf_node* p = node->parent; p; p = p->parent)
        m = multiply(m, nodeLocalMatrix(p));
    return m;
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
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return nullptr;
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), n);
    return _wfopen(wide.c_str(), mode);
}

bool readFileBytesUtf8(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = openFileUtf8(path, L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    const long long size = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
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
    auto decodeTexture = [&](const cgltf_texture* tex) -> int {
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
            // Premultiplied BGRA to match QImage::Format_ARGB32_Premultiplied and blend state.
            out.bgra[i * 4 + 0] = static_cast<uint8_t>((b * a + 127) / 255);
            out.bgra[i * 4 + 1] = static_cast<uint8_t>((g * a + 127) / 255);
            out.bgra[i * 4 + 2] = static_cast<uint8_t>((r * a + 127) / 255);
            out.bgra[i * 4 + 3] = a;
        }
        stbi_image_free(pixels);
        const int index = static_cast<int>(asset->textures.size());
        asset->textures.push_back(std::move(out));
        textureMap[tex] = index;
        return index;
    };

    // Materials (same order as the glTF material array).
    asset->materials.resize(data->materials_count);
    std::vector<int> materialTextures(data->materials_count, -1);
    for (size_t mi = 0; mi < data->materials_count; ++mi) {
        const cgltf_material* gm = &data->materials[mi];
        MaterialDesc m;
        m.baseColor = {1.0f, 1.0f, 1.0f, 1.0f};
        // glTF defaults when pbrMetallicRoughness is omitted.
        m.metallic = 1.0f;
        m.roughness = 1.0f;
        m.useTexture = false;
        float factorAlpha = 1.0f;
        if (gm->has_pbr_metallic_roughness) {
            const cgltf_pbr_metallic_roughness& pbr = gm->pbr_metallic_roughness;
            m.baseColor = {pbr.base_color_factor[0], pbr.base_color_factor[1],
                           pbr.base_color_factor[2], 1.0f};
            factorAlpha = pbr.base_color_factor[3];
            m.metallic = std::clamp(pbr.metallic_factor, 0.0f, 1.0f);
            m.roughness = std::clamp(pbr.roughness_factor, 0.04f, 1.0f);
            if (pbr.base_color_texture.texture) {
                materialTextures[mi] = decodeTexture(pbr.base_color_texture.texture);
                m.useTexture = materialTextures[mi] >= 0;
            }
        }
        // Shader alpha = BaseColor.a * MatParams.z * texture alpha, so keep the glTF
        // baseColorFactor alpha once (in opacity) instead of multiplying it twice.
        m.opacity = std::clamp(factorAlpha, 0.01f, 1.0f);
        // PBR-lite does not sample the emissive map yet. When a material relies on an
        // emissiveTexture, applying emissiveFactor to base color would wash the whole
        // surface out, so skip it until emissive maps are supported.
        float emissiveFactor =
            std::max({gm->emissive_factor[0], gm->emissive_factor[1], gm->emissive_factor[2]});
        if (gm->emissive_texture.texture) emissiveFactor = 0.0f;
        m.emission = std::clamp(emissiveFactor, 0.0f, 4.0f);
        m.unlit = gm->unlit;
        asset->materials[mi] = m;
    }

    // Meshes / primitives, with the glTF node transform baked into vertex positions.
    asset->meshes.resize(data->meshes_count);
    for (size_t mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh* gm = &data->meshes[mi];
        Mat4 world = identity();
        for (size_t ni = 0; ni < data->nodes_count; ++ni) {
            if (data->nodes[ni].mesh == gm) {
                world = nodeWorldMatrix(&data->nodes[ni]);
                break;
            }
        }
        asset->meshes[mi].resize(gm->primitives_count);
        for (size_t pi = 0; pi < gm->primitives_count; ++pi) {
            const cgltf_primitive* prim = &gm->primitives[pi];
            GltfPrimitiveData out;
            if (prim->type == cgltf_primitive_type_triangles && prim->attributes_count > 0) {
                const cgltf_accessor* pos = nullptr;
                const cgltf_accessor* nrm = nullptr;
                const cgltf_accessor* uv = nullptr;
                for (size_t ai = 0; ai < prim->attributes_count; ++ai) {
                    const cgltf_attribute& attr = prim->attributes[ai];
                    if (attr.type == cgltf_attribute_type_position) pos = attr.data;
                    else if (attr.type == cgltf_attribute_type_normal) nrm = attr.data;
                    else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0)
                        uv = attr.data;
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
                        const Vec3 wp = transformPoint(world, Vec3{p[0], p[1], p[2]});
                        Vec3 wn = nrm ? transformDir(world, Vec3{n[0], n[1], n[2]})
                                      : Vec3{0.0f, 0.0f, 0.0f};
                        out.mesh.vertices[vi] = {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, t[0], t[1]};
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
                            for (const Vertex* v : {&a, &b, &c}) {
                                Vertex nv = *v;
                                nv.nx = fn.x;
                                nv.ny = fn.y;
                                nv.nz = fn.z;
                                flatIdx.push_back(static_cast<uint32_t>(flat.size()));
                                flat.push_back(nv);
                            }
                        }
                        out.mesh.vertices = std::move(flat);
                        out.mesh.indices = std::move(flatIdx);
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
    std::fprintf(stderr, "rona-3d: loaded glTF %s (%zu meshes, %zu materials, %zu textures)\n",
                 path.c_str(), data->meshes_count, data->materials_count,
                 asset->textures.size());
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

struct alignas(16) CBData {
    float world[16];
    float viewProj[16];
    float baseColor[4];
    float emissive[4];
    float matParams[4]; // metallic, roughness, opacity, unlit
    float cameraPos[4];
    float ambient[4];
    float frameParams[4]; // exposure, lightCount, useTexture, unused
    float lightPosType[4][4];
    float lightDirRange[4][4];
    float lightColorIntensity[4][4];
    float lightCone[4][4];
};

static_assert(sizeof(CBData) % 16 == 0, "CBData must stay 16-byte aligned");

const char* kShaderSource = R"(
cbuffer CB : register(b0) {
    row_major float4x4 World;
    row_major float4x4 ViewProj;
    float4 BaseColor;
    float4 Emissive;
    float4 MatParams;
    float4 CameraPos;
    float4 Ambient;
    float4 FrameParams;
    float4 LightPosType[4];
    float4 LightDirRange[4];
    float4 LightColorIntensity[4];
    float4 LightCone[4];
};

Texture2D albedoTex : register(t0);
SamplerState samp : register(s0);

struct VSIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
};

struct VSOut {
    float4 pos : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

VSOut VS(VSIn v) {
    VSOut o;
    float4 wp = mul(float4(v.pos, 1.0), World);
    o.pos = mul(wp, ViewProj);
    o.wpos = wp.xyz;
    o.nrm = mul(float4(v.nrm, 0.0), World).xyz;
    o.uv = v.uv;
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
    base = pow(max(base, 0.0001), 2.2);
    if (MatParams.w > 0.5) {
        float3 unlit = pow(saturate(base), 1.0);
        unlit = pow(max(unlit, 0.0), 1.0 / 2.2);
        return float4(unlit.b * alpha, unlit.g * alpha, unlit.r * alpha, alpha);
    }
    float3 V = normalize(CameraPos.xyz - i.wpos);
    float3 N = normalize(i.nrm);
    float metallic = saturate(MatParams.x);
    float rough = clamp(MatParams.y, 0.04, 1.0);
    float3 diffuseColor = base * (1.0 - metallic);
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), base, metallic);
    float3 Lo = float3(0.0, 0.0, 0.0);
    const int count = (int)(FrameParams.y + 0.5);
    for (int li = 0; li < 4; ++li) {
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
        float3 radiance = LightColorIntensity[li].rgb * LightColorIntensity[li].a * atten;
        float NdotL = saturate(dot(N, L));
        if (NdotL <= 0.0) continue;
        float3 H = normalize(V + L);
        float NdotV = max(dot(N, V), 0.001);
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
    float3 ambient = base * Ambient.rgb;
    float3 color = ambient + Lo + Emissive.rgb * base;
    color = saturate(color * FrameParams.x);
    color = pow(color, 1.0 / 2.2);
    return float4(color.b * alpha, color.g * alpha, color.r * alpha, alpha);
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
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    ID3D11DepthStencilState* depthState = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Texture2D* whiteTex = nullptr;
    ID3D11ShaderResourceView* whiteSrv = nullptr;
    struct RenderTarget {
        ID3D11Texture2D* rt = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11Texture2D* ds = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;
        ID3D11Texture2D* staging = nullptr;
        int w = 0;
        int h = 0;
    };
    // Targets are cached per resolution so Node Editor thumbnail previews and the live
    // output do not reallocate render-target textures on every frame.
    std::unordered_map<uint64_t, RenderTarget> targets;
    std::unordered_map<uint64_t, MeshGpu> meshes;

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
            };
            hr = dev->CreateInputLayout(elems, 3, vsBlob->GetBufferPointer(),
                                        vsBlob->GetBufferSize(), &layout);
        }
        vsBlob->Release();
        psBlob->Release();
        if (FAILED(hr)) {
            std::fprintf(stderr, "rona-3d: shader/input-layout creation failed\n");
            release();
            return false;
        }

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
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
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
        if (t.staging) { t.staging->Release(); t.staging = nullptr; }
        t.w = t.h = 0;
    }

    void releaseTargets() {
        for (auto& [key, t] : targets) releaseTarget(t);
        targets.clear();
    }

    RenderTarget* ensureTarget(int w, int h) {
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(w)) << 32) | static_cast<uint32_t>(h);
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
        t.w = w;
        t.h = h;
        return &targets.emplace(key, t).first->second;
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
        if (desc.shape == MeshShape::Gltf) {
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
    init.SysMemPitch = static_cast<UINT>(td.stride > 0 ? td.stride : td.width * 4);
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

} // namespace

bool queryGltfMaterial(const std::string& assetPath, int meshIndex, int primitiveIndex,
                       MaterialDesc& out) {
#if defined(_WIN32)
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

void shutdown() {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(renderMutex());
    state().release();
#endif
}

bool render(const RenderRequest& request, std::vector<uint8_t>& outBgra, int& outWidth,
            int& outHeight) {
#if !defined(_WIN32)
    (void)request;
    (void)outBgra;
    (void)outWidth;
    (void)outHeight;
    return false;
#else
    if (request.width <= 0 || request.height <= 0) return false;
    std::lock_guard<std::mutex> lock(renderMutex());
    EngineState& s = state();
    if (!s.createDevice()) return false;

    const float scale = std::clamp(request.internalScale, 0.25f, 1.0f);
    const int rw = std::clamp(static_cast<int>(std::lround(request.width * scale)), 16, 4096);
    const int rh = std::clamp(static_cast<int>(std::lround(request.height * scale)), 16, 4096);
    EngineState::RenderTarget* target = s.ensureTarget(rw, rh);
    if (!target) return false;

    ID3D11RenderTargetView* rtv = target->rtv;
    s.ctx->OMSetRenderTargets(1, &rtv, target->dsv);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(rw);
    vp.Height = static_cast<float>(rh);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    s.ctx->RSSetViewports(1, &vp);

    const float ca = std::clamp(request.clearColor.a, 0.0f, 1.0f);
    const float clear[4] = {std::clamp(request.clearColor.b, 0.0f, 1.0f) * ca,
                            std::clamp(request.clearColor.g, 0.0f, 1.0f) * ca,
                            std::clamp(request.clearColor.r, 0.0f, 1.0f) * ca, ca};
    s.ctx->ClearRenderTargetView(target->rtv, clear);
    s.ctx->ClearDepthStencilView(target->dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);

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
    float lightPosType[4][4]{};
    float lightDirRange[4][4]{};
    float lightColorIntensity[4][4]{};
    float lightCone[4][4]{};
    int lightCount = 0;
    for (const LightDesc& light : request.lights) {
        if (light.type == LightType::Ambient) {
            for (int k = 0; k < 3; ++k)
                ambient[k] += std::clamp(light.intensity, 0.0f, 8.0f) *
                              (k == 0 ? light.color.r : (k == 1 ? light.color.g : light.color.b));
            continue;
        }
        if (lightCount >= 4) break;
        const int li = lightCount++;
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

    for (const GeometryDesc& geo : request.geometries) {
        MeshGpu* mesh = s.getMesh(geo.mesh);
        if (!mesh) continue;

        // glTF mesh: use the embedded base material / texture unless overridden by a node.
        MaterialDesc mat = geo.material;
        ID3D11ShaderResourceView* assetSrv = nullptr;
        bool assetTexture = false;
        if (geo.useAssetMaterial && mesh->gltf && mesh->gltfMesh >= 0 &&
            mesh->gltfPrimitive >= 0) {
            const auto& prims = mesh->gltf->meshes[static_cast<size_t>(mesh->gltfMesh)];
            const GltfPrimitiveData& prim =
                prims[static_cast<size_t>(mesh->gltfPrimitive)];
            if (prim.materialIndex >= 0 &&
                prim.materialIndex < static_cast<int>(mesh->gltf->materials.size())) {
                mat = mesh->gltf->materials[static_cast<size_t>(prim.materialIndex)];
            }
            mat.useTexture = false;
            if (prim.textureIndex >= 0 &&
                prim.textureIndex < static_cast<int>(mesh->gltf->textures.size())) {
                assetSrv = s.ensureGltfTexture(
                    mesh->gltf->textures[static_cast<size_t>(prim.textureIndex)]);
                assetTexture = assetSrv != nullptr;
            }
        }
        // Material carrying an embedded glTF reference (from gltf_mesh.material or a
        // material3d with gltf base): resolve the base color texture from that asset.
        if (!assetTexture && mat.useTexture && !mat.gltfPath.empty()) {
            auto asset = getGltfAsset(mat.gltfPath);
            if (asset && asset->ok && !asset->meshes.empty()) {
                const int mi = std::clamp(mat.gltfMeshIndex, 0,
                                          static_cast<int>(asset->meshes.size()) - 1);
                const auto& prims = asset->meshes[static_cast<size_t>(mi)];
                if (!prims.empty()) {
                    const int pi = std::clamp(mat.gltfPrimitiveIndex, 0,
                                              static_cast<int>(prims.size()) - 1);
                    const int ti = prims[static_cast<size_t>(pi)].textureIndex;
                    if (ti >= 0 && ti < static_cast<int>(asset->textures.size())) {
                        assetSrv = s.ensureGltfTexture(
                            asset->textures[static_cast<size_t>(ti)]);
                        assetTexture = assetSrv != nullptr;
                    }
                }
            }
        }

        const float objectScale = std::max(0.001f, geo.scale * std::max(0.001f, geo.mesh.size));
        const Mat4 world = multiply(
            multiply(multiply(multiply(scaling(objectScale), rotationZ(geo.rotationDeg[2])),
                              rotationY(geo.rotationDeg[1])),
                     rotationX(geo.rotationDeg[0])),
            translation(geo.position[0], geo.position[1], geo.position[2]));

        CBData cb{};
        matToFloat(world, cb.world);
        matToFloat(viewProj, cb.viewProj);
        cb.baseColor[0] = mat.baseColor.r;
        cb.baseColor[1] = mat.baseColor.g;
        cb.baseColor[2] = mat.baseColor.b;
        cb.baseColor[3] = mat.baseColor.a;
        cb.emissive[0] = mat.baseColor.r * std::max(0.0f, mat.emission);
        cb.emissive[1] = mat.baseColor.g * std::max(0.0f, mat.emission);
        cb.emissive[2] = mat.baseColor.b * std::max(0.0f, mat.emission);
        cb.emissive[3] = 1.0f;
        cb.matParams[0] = std::clamp(mat.metallic, 0.0f, 1.0f);
        cb.matParams[1] = std::clamp(mat.roughness, 0.04f, 1.0f);
        cb.matParams[2] = std::clamp(mat.opacity, 0.01f, 1.0f);
        cb.matParams[3] = mat.unlit ? 1.0f : 0.0f;
        cb.cameraPos[0] = camPos.x;
        cb.cameraPos[1] = camPos.y;
        cb.cameraPos[2] = camPos.z;
        cb.cameraPos[3] = 1.0f;
        cb.ambient[0] = ambient[0];
        cb.ambient[1] = ambient[1];
        cb.ambient[2] = ambient[2];
        cb.ambient[3] = 1.0f;
        cb.frameParams[0] = std::clamp(request.exposure, 0.05f, 8.0f);
        cb.frameParams[1] = static_cast<float>(lightCount);
        const bool hasNodeTexture = !assetTexture && mat.useTexture &&
                                    mat.texture.width > 0 && mat.texture.height > 0 &&
                                    mat.texture.bgra;
        const bool hasTexture = assetTexture || hasNodeTexture;
        cb.frameParams[2] = hasTexture ? 1.0f : 0.0f;
        std::memcpy(cb.lightPosType, lightPosType, sizeof(lightPosType));
        std::memcpy(cb.lightDirRange, lightDirRange, sizeof(lightDirRange));
        std::memcpy(cb.lightColorIntensity, lightColorIntensity, sizeof(lightColorIntensity));
        std::memcpy(cb.lightCone, lightCone, sizeof(lightCone));
        s.ctx->UpdateSubresource(s.cb, 0, nullptr, &cb, 0, 0);

        ID3D11Buffer* cbs[1] = {s.cb};
        s.ctx->VSSetConstantBuffers(0, 1, cbs);
        s.ctx->PSSetConstantBuffers(0, 1, cbs);

        ID3D11Texture2D* tempTex = nullptr;
        ID3D11ShaderResourceView* tempSrv = nullptr;
        ID3D11ShaderResourceView* srv = s.whiteSrv;
        if (assetTexture) {
            srv = assetSrv;
        } else if (hasNodeTexture) {
            if (createTextureFromDesc(mat.texture, &tempTex, &tempSrv)) srv = tempSrv;
        }
        s.ctx->PSSetShaderResources(0, 1, &srv);

        UINT stride = sizeof(Vertex);
        UINT offset = 0;
        s.ctx->IASetVertexBuffers(0, 1, &mesh->vb, &stride, &offset);
        s.ctx->IASetIndexBuffer(mesh->ib, DXGI_FORMAT_R32_UINT, 0);
        s.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        s.ctx->DrawIndexed(mesh->indexCount, 0, 0);

        if (tempSrv) {
            ID3D11ShaderResourceView* nullSrv = nullptr;
            s.ctx->PSSetShaderResources(0, 1, &nullSrv);
            tempSrv->Release();
        }
        if (tempTex) tempTex->Release();
    }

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
        if (rw != lastW || rh != lastH) {
            lastW = rw;
            lastH = rh;
            size_t nonzero = 0;
            for (size_t i = 0; i + 3 < outBgra.size(); i += 4) {
                if (outBgra[i] || outBgra[i + 1] || outBgra[i + 2] || outBgra[i + 3]) ++nonzero;
            }
            const size_t mid = (static_cast<size_t>(rh / 2) * rw + rw / 2) * 4;
            std::fprintf(stderr, "rona-3d: rendered %dx%d pixels_nonzero=%zu mid=(%u,%u,%u,%u)\n",
                         rw, rh, nonzero, outBgra[mid], outBgra[mid + 1], outBgra[mid + 2],
                         outBgra[mid + 3]);
        }
    }
    return true;
#endif
}

} // namespace rona::engine3d
