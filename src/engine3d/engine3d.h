#pragma once

// Standalone lightweight Direct3D 11 (Windows) / Metal (macOS) 3D renderer used by the
// RONA Node Editor 3D modules.
// This module intentionally has no Qt, OBS or NodeGraph dependency so the 3D engine remains
// an independent, testable subsystem that can be enabled or disabled as a whole.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rona::engine3d {

/// One CPU-generated vertex matching the renderer vertex layout. `ao` is a baked
/// per-vertex ambient occlusion term (1 = fully lit, 0 = fully occluded).
struct MeshVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    float u = 0.0f, v = 0.0f;
    float ao = 1.0f;
};

/// Immutable CPU mesh uploaded on demand by the 3D engine. `revision` must change when
/// the buffer contents change so the GPU cache never reuses stale buffers.
struct CustomMesh {
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    uint64_t revision = 0;
};

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

enum class MeshShape : int {
    Box = 0,
    Sphere = 1,
    Torus = 2,
    Plane = 3,
    Cylinder = 4,
    Gltf = 5,
    Cone = 6,
    Capsule = 7,
    Disc = 8,
    Grid = 9,
    Custom = 10,
};

struct MeshDesc {
    MeshShape shape = MeshShape::Sphere;
    float size = 1.0f;
    int segments = 24;
    int rings = 12;
    /// glTF/GLB source used when shape == Gltf (the loader is cached per file path).
    std::string assetPath;
    int meshIndex = 0;
    int primitiveIndex = 0;
    /// glTF animation selection: -1 plays the rest pose, otherwise 0-based clip index.
    int animationIndex = 0;
    float animationSpeed = 1.0f;
    /// CPU-generated mesh (voxel/SDF/space-colonization pipeline). When set it overrides
    /// `shape`; the renderer keeps the shared pointer alive and keys GPU buffers by pointer
    /// + revision.
    std::shared_ptr<const CustomMesh> customMesh;
};

/// RGBA/BGRA texture uploaded to the 3D material. `bgra` points to tightly packed BGRA8
/// bytes (the in-memory layout of QImage::Format_ARGB32_Premultiplied on little-endian).
struct TextureDesc {
    int width = 0;
    int height = 0;
    int stride = 0;
    const uint8_t* bgra = nullptr;
};

struct MaterialDesc {
    Color baseColor{0.82f, 0.85f, 0.90f, 1.0f};
    float metallic = 0.1f;
    float roughness = 0.45f;
    /// Glow scalar for node materials: adds base color * emission. glTF materials store
    /// their emissiveFactor separately in emissiveColor.
    float emission = 0.0f;
    Color emissiveColor{0.0f, 0.0f, 0.0f, 1.0f};
    float opacity = 1.0f;
    bool unlit = false;
    bool alphaMask = false;
    float alphaCutoff = 0.5f;
    bool useTexture = true;
    TextureDesc texture{};
    /// Optional per-map 2D textures wired in material3d (override glTF maps).
    TextureDesc metallicRoughnessTexture{};
    TextureDesc normalTexture{};
    TextureDesc occlusionTexture{};
    TextureDesc emissiveTexture{};
    /// Embedded glTF material reference. When gltfPath is non-empty the renderer takes the
    /// PBR textures from that asset (selected by mesh/primitive) while using the factor
    /// fields above, so nodes can expose, tweak and re-wire glTF materials.
    std::string gltfPath;
    int gltfMeshIndex = 0;
    int gltfPrimitiveIndex = 0;
    int gltfBaseColorTexture = -1;
    int gltfMetallicRoughnessTexture = -1;
    int gltfNormalTexture = -1;
    int gltfOcclusionTexture = -1;
    int gltfEmissiveTexture = -1;
    float gltfNormalScale = 1.0f;
    float gltfOcclusionStrength = 1.0f;
};

struct GeometryDesc {
    MeshDesc mesh{};
    MaterialDesc material{};
    /// When true (and mesh.shape == Gltf) the glTF material (base color factor + texture,
    /// metallic/roughness, alpha) overrides `material`.
    bool useAssetMaterial = false;
    float position[3] = {0.0f, 0.0f, 0.0f};
    float rotationDeg[3] = {0.0f, 0.0f, 0.0f};
    float scale = 1.0f;
    /// Per-axis multiplier applied on top of `scale` and mesh.size (non-uniform scale).
    float scaleXYZ[3] = {1.0f, 1.0f, 1.0f};
};

enum class LightType : int {
    Directional = 0,
    Point = 1,
    Spot = 2,
    Ambient = 3,
};

struct LightDesc {
    LightType type = LightType::Directional;
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float intensity = 1.5f;
    float position[3] = {3.0f, 4.0f, 4.0f};
    float direction[3] = {-0.35f, -1.0f, -0.45f};
    float range = 12.0f;
    float coneInnerDeg = 24.0f;
    float coneOuterDeg = 40.0f;
    /// Directional/spot lights can cast the scene shadow map when enabled.
    bool castShadow = false;
};

struct CameraDesc {
    float position[3] = {0.0f, 0.0f, 4.0f};
    float target[3] = {0.0f, 0.0f, 0.0f};
    float fovDeg = 45.0f;
    float nearZ = 0.1f;
    float farZ = 100.0f;
};

struct RenderRequest {
    int width = 1280;
    int height = 720;
    float internalScale = 1.0f;
    /// Playback clock in seconds for glTF node/skin animations.
    double time = 0.0;
    Color clearColor{0.0f, 0.0f, 0.0f, 0.0f};
    float ambient = 0.0f;
    float exposure = 1.0f;
    CameraDesc camera{};
    std::vector<GeometryDesc> geometries;
    /// Direct lights (up to eight in the shader); Ambient lights fold into the ambient term.
    std::vector<LightDesc> lights;
    /// Optional equirectangular environment texture for image-based lighting / skybox.
    TextureDesc environment{};
    bool environmentBackground = false;
    float environmentIntensity = 1.0f;
    float environmentRotationDeg = 0.0f;
    /// Directional/spot shadow map (first shadow-casting light wins).
    bool shadows = false;
    float shadowStrength = 0.65f;
    float shadowBias = 0.002f;
    /// 4x MSAA when supported by the backend.
    bool msaa = false;
    /// 0 = ACES filmic, 1 = Reinhard, 2 = linear (legacy gamma only).
    int toneMap = 0;

    // --- Enhanced real-time pipeline (all defaults keep the legacy look) ----------------
    /// false = legacy forward pass with in-shader tone mapping (fastest, current look).
    /// true  = linear HDR scene target + optional SSAO / bloom / DoF / FXAA / post grade.
    bool hdrPipeline = false;
    /// Informational preset identifier (0 legacy, 1 fast, 2 balanced, 3 cinematic, 4 custom).
    int renderPreset = 0;

    /// Analytic fog (works in both legacy and enhanced pipeline). 0 off, 1 linear, 2 exp, 3 exp2.
    int fogMode = 0;
    Color fogColor{0.55f, 0.65f, 0.80f, 1.0f};
    float fogDensity = 0.015f;
    float fogStart = 2.0f;
    float fogEnd = 40.0f;
    /// Optional height attenuation: factor = exp(-falloff * max(0, worldY - base)).
    float fogHeightFalloff = 0.0f;
    float fogHeightBase = 0.0f;

    /// Screen-space ambient occlusion (enhanced pipeline, disabled while MSAA is active).
    bool ssao = false;
    float ssaoStrength = 0.75f;
    float ssaoRadius = 0.5f;

    /// Bloom / glare (enhanced pipeline).
    bool bloom = false;
    float bloomThreshold = 0.8f;
    float bloomIntensity = 0.5f;
    float bloomRadius = 1.0f;

    /// Depth of field (enhanced pipeline, disabled while MSAA is active).
    bool dof = false;
    float dofFocusDistance = 3.5f;
    float dofFocusRange = 3.0f;
    float dofStrength = 0.6f;

    /// FXAA on the final LDR image (enhanced pipeline).
    bool fxaa = false;

    /// Post colour finish (enhanced pipeline).
    float postVignette = 0.0f;
    float postGrain = 0.0f;
    float postChromatic = 0.0f;
    float postSaturation = 1.0f;
    float postContrast = 1.0f;
};

/// Renders the scene off-screen with the standalone GPU device (D3D11 or Metal) and
/// returns tightly packed
/// premultiplied BGRA8 pixels usable as QImage::Format_ARGB32_Premultiplied. Returns false
/// when the engine is unavailable (e.g. no D3D11 device). Calls are serialized internally
/// so the OBS output thread and Node Editor thumbnail previews can both call it safely.
bool render(const RenderRequest& request, std::vector<uint8_t>& outBgra, int& outWidth,
            int& outHeight);

/// Whether the active GPU backend implements the HDR post chain (SSAO, bloom, depth of
/// field, colour grade). The D3D11 backend does; the Metal backend currently provides
/// fog, shadows, MSAA/SSAA and tonemapping but not the multi-pass post chain, so callers
/// and tests can distinguish "effect unsupported" from "effect broken".
bool postProcessingSupported();

/// Builds the CPU triangle mesh for a MeshDesc (primitive, glTF rest mesh or custom mesh).
/// Used by generative geometry nodes (voxelize/AO) that need vertices rather than GPU buffers.
bool buildCpuMesh(const MeshDesc& desc, CustomMesh& out);

/// Reads the embedded glTF material of a mesh primitive into `out` (including its
/// gltfPath/texture reference) so nodes can expose it as a Material port. Returns false
/// when the asset, mesh or primitive cannot be loaded.
bool queryGltfMaterial(const std::string& assetPath, int meshIndex, int primitiveIndex,
                       MaterialDesc& out);

/// Human-readable summary of an embedded glTF PBR material (name, factors and which
/// texture maps are present) used by the Node Editor properties panel.
struct GltfMaterialInfo {
    bool valid = false;
    std::string name;
    Color baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    float opacity = 1.0f;
    float metallic = 1.0f;
    float roughness = 1.0f;
    Color emissive{0.0f, 0.0f, 0.0f, 1.0f};
    bool unlit = false;
    bool alphaMask = false;
    bool hasBaseColorTexture = false;
    int baseColorWidth = 0;
    int baseColorHeight = 0;
    bool hasMetallicRoughnessTexture = false;
    int metallicRoughnessWidth = 0;
    int metallicRoughnessHeight = 0;
    bool hasNormalTexture = false;
    int normalWidth = 0;
    int normalHeight = 0;
    float normalScale = 1.0f;
    bool hasOcclusionTexture = false;
    int occlusionWidth = 0;
    int occlusionHeight = 0;
    float occlusionStrength = 1.0f;
    bool hasEmissiveTexture = false;
    int emissiveWidth = 0;
    int emissiveHeight = 0;
};

bool queryGltfMaterialInfo(const std::string& assetPath, int meshIndex, int primitiveIndex,
                           GltfMaterialInfo& out);

/// Lists the animation clips embedded in a glTF/GLB asset (for clip pickers / diagnostics).
struct GltfAnimationInfo {
    std::string name;
    float duration = 0.0f;
};
bool queryGltfAnimations(const std::string& assetPath,
                         std::vector<GltfAnimationInfo>& out);

/// Releases every cached D3D11 resource (device, shaders, mesh buffers, textures).
void shutdown();

} // namespace rona::engine3d
