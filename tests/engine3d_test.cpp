#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstdlib>

#include <QImage>
#include <string>
#include <vector>

#include "engine3d/engine3d.h"

using namespace rona::engine3d;

namespace {

const char* kTestGltf = R"GLTF({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "triNode", "mesh": 0, "translation": [0, 0, 0]}], "meshes": [{"name": "triMesh", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}], "materials": [{"name": "TestMat", "pbrMetallicRoughness": {"baseColorFactor": [1.0, 0.5, 0.25, 1.0], "baseColorTexture": {"index": 0}, "metallicFactor": 0.2, "roughnessFactor": 0.7}, "emissiveFactor": [0.05, 0.0, 0.0]}], "textures": [{"source": 0, "sampler": 0}], "samplers": [{"magFilter": 9729, "minFilter": 9729, "wrapS": 33071, "wrapT": 33071}], "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAADklEQVR4nGP4DwUMMAYAj4IP8TylVlEAAAAASUVORK5CYII="}], "animations": [{"name": "Move", "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}], "samplers": [{"input": 4, "output": 5, "interpolation": "LINEAR"}]}], "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.8, -0.8, 0], "max": [0.8, 0.8, 0]}, {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"}, {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"}, {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}, {"bufferView": 4, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]}, {"bufferView": 5, "componentType": 5126, "count": 2, "type": "VEC3"}], "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962}, {"buffer": 0, "byteOffset": 96, "byteLength": 6, "target": 34963}, {"buffer": 0, "byteOffset": 102, "byteLength": 8}, {"buffer": 0, "byteOffset": 110, "byteLength": 24}], "buffers": [{"byteLength": 134, "uri": "data:application/octet-stream;base64,zcxMv83MTL8AAAAAzcxMP83MTL8AAAAAAAAAAM3MTD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAD8AAIA/AAABAAIAAAAAAAAAgD8AAAC/AAAAAAAAAAAAAAA/AAAAAAAAAAA="}]})GLTF";

struct TempGltf {
    std::filesystem::path path;
    TempGltf() {
        path = std::filesystem::temp_directory_path() / "rona_engine3d_test.gltf";
        std::ofstream out(path, std::ios::binary);
        out << kTestGltf;
    }
    ~TempGltf() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

double centroidX(const std::vector<uint8_t>& bgra, int w, int h) {
    double sx = 0.0;
    size_t count = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            if (bgra[i + 3] > 128) {
                sx += x;
                ++count;
            }
        }
    }
    return count ? sx / static_cast<double>(count) : -1.0;
}

} // namespace

TEST_CASE("engine3d renders lit primitives with transparent background") {
    RenderRequest req;
    req.width = 256;
    req.height = 256;
    req.ambient = 0.2f;
    req.exposure = 1.0f;
    req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
    req.camera.position[0] = 0.0f;
    req.camera.position[1] = 0.0f;
    req.camera.position[2] = 4.0f;

    GeometryDesc geo;
    geo.mesh.shape = MeshShape::Sphere;
    geo.mesh.size = 1.0f;
    geo.material.baseColor = {0.9f, 0.2f, 0.1f, 1.0f};
    geo.material.metallic = 0.1f;
    geo.material.roughness = 0.5f;
    geo.material.useTexture = false;
    req.geometries.push_back(geo);

    LightDesc light;
    light.type = LightType::Directional;
    light.color = {1.0f, 1.0f, 1.0f, 1.0f};
    light.intensity = 2.5f;
    light.direction[0] = -0.35f;
    light.direction[1] = -1.0f;
    light.direction[2] = -0.45f;
    req.lights.push_back(light);

    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(render(req, bgra, w, h));
    REQUIRE(w == 256);
    REQUIRE(h == 256);
    REQUIRE(bgra.size() == static_cast<size_t>(w) * h * 4);

    size_t nonzero = 0;
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        if (bgra[i] || bgra[i + 1] || bgra[i + 2] || bgra[i + 3]) ++nonzero;
    }
    REQUIRE(nonzero > 1000);
    REQUIRE(nonzero < static_cast<size_t>(w) * h);
    REQUIRE(bgra[3] == 0); // transparent clear colour in the top-left corner

    const size_t mid = (static_cast<size_t>(h / 2) * w + w / 2) * 4;
    CHECK(bgra[mid + 3] == 255);
    CHECK(bgra[mid + 2] > bgra[mid + 1]);
    CHECK(bgra[mid + 1] > bgra[mid]);

    shutdown();
    shutdown();
}

TEST_CASE("engine3d loads glTF materials, animations and renders animated meshes") {
    TempGltf gltf;
    const std::string path = gltf.path.string();

    MaterialDesc material;
    REQUIRE(queryGltfMaterial(path, 0, 0, material));
    CHECK(material.baseColor.r == Catch::Approx(1.0f));
    CHECK(material.baseColor.g == Catch::Approx(0.5f));
    CHECK(material.baseColor.b == Catch::Approx(0.25f));
    CHECK(material.metallic == Catch::Approx(0.2f));
    CHECK(material.roughness == Catch::Approx(0.7f));
    CHECK(material.useTexture);
    CHECK(material.gltfBaseColorTexture >= 0);

    GltfMaterialInfo info;
    REQUIRE(queryGltfMaterialInfo(path, 0, 0, info));
    CHECK(info.valid);
    CHECK(info.name == "TestMat");
    CHECK(info.hasBaseColorTexture);
    CHECK(info.baseColorWidth == 2);
    CHECK(info.baseColorHeight == 2);

    std::vector<GltfAnimationInfo> clips;
    REQUIRE(queryGltfAnimations(path, clips));
    REQUIRE(clips.size() == 1);
    CHECK(clips[0].name == "Move");
    CHECK(clips[0].duration == Catch::Approx(1.0f));

    RenderRequest req;
    req.width = 256;
    req.height = 256;
    req.ambient = 0.3f;
    req.exposure = 1.0f;
    req.camera.position[2] = 2.2f;
    GeometryDesc geo;
    geo.mesh.shape = MeshShape::Gltf;
    geo.mesh.assetPath = path;
    geo.mesh.meshIndex = 0;
    geo.mesh.primitiveIndex = 0;
    geo.mesh.animationIndex = -1;
    geo.useAssetMaterial = true;
    req.geometries.push_back(geo);
    LightDesc light;
    light.type = LightType::Directional;
    light.intensity = 1.5f;
    light.direction[0] = 0.0f;
    light.direction[1] = 0.0f;
    light.direction[2] = -1.0f;
    req.lights.push_back(light);

    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(render(req, bgra, w, h));
    const double restX = centroidX(bgra, w, h);
    REQUIRE(restX > 0.0);
    REQUIRE(restX == Catch::Approx(127.5).margin(3.0));

    req.geometries[0].mesh.animationIndex = 0;
    req.time = 0.25; // translation interpolates to x = -0.25 (left of rest pose)
    REQUIRE(render(req, bgra, w, h));
    const double animatedX = centroidX(bgra, w, h);
    REQUIRE(animatedX > 0.0);
    CHECK(animatedX < restX - 5.0);

    req.time = 0.75; // translation interpolates to x = +0.25 (right of rest pose)
    REQUIRE(render(req, bgra, w, h));
    const double animatedRightX = centroidX(bgra, w, h);
    REQUIRE(animatedRightX > 0.0);
    CHECK(animatedRightX > restX + 5.0);
}

namespace {

const char* kMorphGltf = R"GLTF({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "tri", "mesh": 0}], "meshes": [{"name": "tri", "weights": [0.0], "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0, "targets": [{"POSITION": 4}]}]}], "materials": [{"name": "M", "pbrMetallicRoughness": {"baseColorFactor": [1.0, 0.5, 0.1, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.8}, "unlit": true}], "animations": [{"name": "Morph", "channels": [{"sampler": 0, "target": {"node": 0, "path": "weights"}}], "samplers": [{"input": 5, "output": 6, "interpolation": "LINEAR"}]}], "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.6, -0.6, 0], "max": [0.6, 0.5, 0]}, {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"}, {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"}, {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}, {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0.5, 0, 0], "max": [0.5, 0, 0]}, {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]}, {"bufferView": 6, "componentType": 5126, "count": 2, "type": "SCALAR"}], "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962}, {"buffer": 0, "byteOffset": 96, "byteLength": 6, "target": 34963}, {"buffer": 0, "byteOffset": 102, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 138, "byteLength": 8, "target": null}, {"buffer": 0, "byteOffset": 146, "byteLength": 8, "target": null}], "buffers": [{"byteLength": 154, "uri": "data:application/octet-stream;base64,mpkZv5qZGb8AAAAAmpkZP5qZGb8AAAAAAAAAAAAAAD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAD8AAIA/AAABAAIAAAAAPwAAAAAAAAAAAAAAPwAAAAAAAAAAAAAAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAACAPw=="}]})GLTF";
const char* kPbrMapsGltf = R"GLTF({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "tri", "mesh": 0}], "meshes": [{"name": "tri", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}], "materials": [{"name": "PBRMat", "pbrMetallicRoughness": {"baseColorFactor": [0.0, 0.0, 0.0, 1.0], "baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 0.5, "metallicRoughnessTexture": {"index": 1}}, "normalTexture": {"index": 2, "scale": 1.0}, "occlusionTexture": {"index": 3, "strength": 1.0}, "emissiveFactor": [1.0, 1.0, 1.0], "emissiveTexture": {"index": 4}}], "textures": [{"source": 0, "sampler": 0}, {"source": 1, "sampler": 0}, {"source": 2, "sampler": 0}, {"source": 3, "sampler": 0}, {"source": 4, "sampler": 0}], "samplers": [{"magFilter": 9729, "minFilter": 9729, "wrapS": 33071, "wrapT": 33071}], "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAADklEQVR4nGP4DwUMMAYAj4IP8TylVlEAAAAASUVORK5CYII="}, {"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR4nGP438DwH4QZYAwAWsoJ+e+uaqEAAAAASUVORK5CYII="}, {"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR4nGNoaPj/H4QZYAwAZ9IL+XOQc0UAAAAASUVORK5CYII="}, {"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAADklEQVR4nGP4DwUMMAYAj4IP8TylVlEAAAAASUVORK5CYII="}, {"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR4nGP4z8DwH4QZYAwAR8oH+WdZbrcAAAAASUVORK5CYII="}], "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.7, -0.7, 0], "max": [0.7, 0.7, 0]}, {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"}, {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"}, {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}], "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962}, {"buffer": 0, "byteOffset": 96, "byteLength": 6, "target": 34963}], "buffers": [{"byteLength": 102, "uri": "data:application/octet-stream;base64,MzMzvzMzM78AAAAAMzMzPzMzM78AAAAAAAAAADMzMz8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAD8AAIA/AAABAAIA"}]})GLTF";
const char* kSkinGltf = R"GLTF({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}], "nodes": [{"name": "meshNode", "mesh": 0, "skin": 0}, {"name": "joint", "translation": [0, 0, 0]}], "meshes": [{"name": "tri", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "JOINTS_0": 4, "WEIGHTS_0": 5}, "indices": 3, "material": 0}]}], "skins": [{"joints": [1], "inverseBindMatrices": 6, "skeleton": 1}], "materials": [{"name": "S", "pbrMetallicRoughness": {"baseColorFactor": [0.2, 0.8, 0.3, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.8}, "unlit": true}], "animations": [{"name": "MoveJoint", "channels": [{"sampler": 0, "target": {"node": 1, "path": "translation"}}], "samplers": [{"input": 7, "output": 8, "interpolation": "LINEAR"}]}], "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [-0.7, -0.7, 0], "max": [0.7, 0.7, 0]}, {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"}, {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"}, {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"}, {"bufferView": 4, "componentType": 5121, "count": 3, "type": "VEC4"}, {"bufferView": 5, "componentType": 5126, "count": 3, "type": "VEC4"}, {"bufferView": 6, "componentType": 5126, "count": 1, "type": "MAT4"}, {"bufferView": 7, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]}, {"bufferView": 8, "componentType": 5126, "count": 2, "type": "VEC3"}], "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 36, "byteLength": 36, "target": 34962}, {"buffer": 0, "byteOffset": 72, "byteLength": 24, "target": 34962}, {"buffer": 0, "byteOffset": 96, "byteLength": 6, "target": 34963}, {"buffer": 0, "byteOffset": 102, "byteLength": 12, "target": 34962}, {"buffer": 0, "byteOffset": 114, "byteLength": 48, "target": 34962}, {"buffer": 0, "byteOffset": 162, "byteLength": 64}, {"buffer": 0, "byteOffset": 226, "byteLength": 8}, {"buffer": 0, "byteOffset": 234, "byteLength": 24}], "buffers": [{"byteLength": 258, "uri": "data:application/octet-stream;base64,MzMzvzMzM78AAAAAMzMzPzMzM78AAAAAAAAAADMzMz8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAD8AAIA/AAABAAIAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAPwAAAAAAAAAA"}]})GLTF";

std::filesystem::path writeTempGltf(const char* name, const char* text) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary);
    out << text;
    return path;
}

struct TempFiles {
    std::vector<std::filesystem::path> paths;
    ~TempFiles() {
        std::error_code ec;
        for (const auto& p : paths) std::filesystem::remove(p, ec);
    }
};

} // namespace

TEST_CASE("engine3d renders glTF morph target weights and skinning animations") {
    TempFiles temp;
    const std::string morphPath =
        (temp.paths.push_back(writeTempGltf("rona_engine3d_morph_test.gltf", kMorphGltf)),
         temp.paths.back().string());
    const std::string skinPath =
        (temp.paths.push_back(writeTempGltf("rona_engine3d_skin_test.gltf", kSkinGltf)),
         temp.paths.back().string());

    auto renderCentroid = [](const std::string& path, int animationIndex, double time,
                             double& outX) {
        RenderRequest req;
        req.width = 256;
        req.height = 256;
        req.ambient = 1.0f;
        req.exposure = 1.0f;
        req.camera.position[2] = 2.2f;
        GeometryDesc geo;
        geo.mesh.shape = MeshShape::Gltf;
        geo.mesh.assetPath = path;
        geo.mesh.animationIndex = animationIndex;
        geo.useAssetMaterial = true;
        req.geometries.push_back(geo);
        req.time = time;
        std::vector<uint8_t> bgra;
        int w = 0, h = 0;
        if (!render(req, bgra, w, h)) return false;
        outX = centroidX(bgra, w, h);
        return outX > 0.0;
    };

    double restX = 0.0, morphX = 0.0;
    REQUIRE(renderCentroid(morphPath, -1, 0.0, restX));
    REQUIRE(renderCentroid(morphPath, 0, 0.5, morphX));
    CHECK(morphX > restX + 5.0); // morph weights move the mesh to the right

    double skinRestX = 0.0, skinAnimX = 0.0;
    REQUIRE(renderCentroid(skinPath, -1, 0.0, skinRestX));
    REQUIRE(renderCentroid(skinPath, 0, 0.5, skinAnimX));
    CHECK(skinAnimX > skinRestX + 5.0); // joint translation skins vertices right
}

TEST_CASE("engine3d samples glTF PBR map slots (MR, normal, occlusion, emissive)") {
    TempFiles temp;
    temp.paths.push_back(writeTempGltf("rona_engine3d_pbr_maps_test.gltf", kPbrMapsGltf));
    const std::string path = temp.paths.back().string();

    GltfMaterialInfo info;
    REQUIRE(queryGltfMaterialInfo(path, 0, 0, info));
    CHECK(info.hasBaseColorTexture);
    CHECK(info.hasMetallicRoughnessTexture);
    CHECK(info.hasNormalTexture);
    CHECK(info.hasOcclusionTexture);
    CHECK(info.hasEmissiveTexture);

    RenderRequest req;
    req.width = 256;
    req.height = 256;
    req.ambient = 0.0f; // emit only: emissive red with a black base color
    req.exposure = 1.0f;
    req.camera.position[2] = 2.2f;
    GeometryDesc geo;
    geo.mesh.shape = MeshShape::Gltf;
    geo.mesh.assetPath = path;
    geo.useAssetMaterial = true;
    req.geometries.push_back(geo);

    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(render(req, bgra, w, h));
    const size_t mid = (static_cast<size_t>(h / 2) * w + w / 2) * 4;
    CHECK(bgra[mid + 3] == 255);
    CHECK(bgra[mid + 2] > 200); // red emissive texture
    CHECK(bgra[mid + 1] < 30);
    CHECK(bgra[mid] < 30);
    shutdown();
}

namespace {

size_t countVisible(const std::vector<uint8_t>& bgra, int w, int h) {
    size_t n = 0;
    for (int i = 0; i < w * h; ++i)
        if (bgra[static_cast<size_t>(i) * 4 + 3] > 128) ++n;
    return n;
}

double meanLuma(const std::vector<uint8_t>& bgra, int w, int h) {
    double sum = 0.0;
    size_t n = 0;
    for (int i = 0; i < w * h; ++i) {
        const size_t k = static_cast<size_t>(i) * 4;
        if (bgra[k + 3] <= 128) continue;
        sum += 0.114 * bgra[k] + 0.587 * bgra[k + 1] + 0.299 * bgra[k + 2];
        ++n;
    }
    return n ? sum / static_cast<double>(n) : 0.0;
}

} // namespace

TEST_CASE("engine3d renders CPU custom meshes and applies baked vertex AO") {
    MeshDesc sphereDesc;
    sphereDesc.shape = MeshShape::Sphere;
    sphereDesc.segments = 16;
    sphereDesc.rings = 10;
    CustomMesh cpu;
    REQUIRE(buildCpuMesh(sphereDesc, cpu));
    REQUIRE_FALSE(cpu.vertices.empty());
    REQUIRE_FALSE(cpu.indices.empty());

    auto renderMesh = [](const CustomMesh& custom, std::vector<uint8_t>& out, int& w, int& h) {
        RenderRequest req;
        req.width = 160;
        req.height = 160;
        req.ambient = 1.0f;
        req.exposure = 1.0f;
        req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        req.camera.position[2] = 3.2f;
        GeometryDesc geo;
        geo.mesh.shape = MeshShape::Custom;
        geo.mesh.size = 1.5f;
        geo.mesh.customMesh = std::make_shared<CustomMesh>(custom);
        geo.material.baseColor = {0.85f, 0.85f, 0.85f, 1.0f};
        geo.material.metallic = 0.0f;
        geo.material.roughness = 0.9f;
        geo.material.useTexture = false;
        req.geometries.push_back(geo);
        return render(req, out, w, h);
    };

    CustomMesh lit = cpu;
    lit.revision = 1001;
    for (MeshVertex& v : lit.vertices) v.ao = 1.0f;
    CustomMesh dark = cpu;
    dark.revision = 1002;
    for (MeshVertex& v : dark.vertices) v.ao = 0.15f;

    std::vector<uint8_t> litPixels, darkPixels;
    int lw = 0, lh = 0, dw = 0, dh = 0;
    REQUIRE(renderMesh(lit, litPixels, lw, lh));
    REQUIRE(renderMesh(dark, darkPixels, dw, dh));
    CHECK(countVisible(litPixels, lw, lh) > 500);
    const double litLuma = meanLuma(litPixels, lw, lh);
    const double darkLuma = meanLuma(darkPixels, dw, dh);
    CHECK(litLuma > 60.0);
    CHECK(darkLuma < litLuma * 0.55);

    // CPU extraction also works for generated custom meshes (round trip).
    MeshDesc customDesc;
    customDesc.shape = MeshShape::Custom;
    customDesc.customMesh = std::make_shared<CustomMesh>(lit);
    CustomMesh copied;
    REQUIRE(buildCpuMesh(customDesc, copied));
    CHECK(copied.vertices.size() == lit.vertices.size());
    CHECK(copied.indices.size() == lit.indices.size());
    shutdown();
}

TEST_CASE("engine3d renders cone, capsule, disc and grid primitives with non-uniform scale") {
    auto renderShape = [](MeshShape shape, float sx, float sy, int& outW, int& outH,
                          std::vector<uint8_t>& out) {
        RenderRequest req;
        req.width = 160;
        req.height = 160;
        req.ambient = 0.4f;
        req.exposure = 1.0f;
        req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        req.camera.position[0] = 0.0f;
        req.camera.position[1] = 2.2f;
        req.camera.position[2] = 3.2f;
        req.camera.target[1] = -0.1f;
        GeometryDesc geo;
        geo.mesh.shape = shape;
        geo.mesh.size = 1.5f;
        geo.scale = 1.0f;
        geo.scaleXYZ[0] = sx;
        geo.scaleXYZ[1] = sy;
        geo.material.baseColor = {0.85f, 0.65f, 0.25f, 1.0f};
        geo.material.metallic = 0.1f;
        geo.material.roughness = 0.6f;
        req.geometries.push_back(geo);
        LightDesc light;
        light.type = LightType::Directional;
        light.intensity = 2.0f;
        light.direction[0] = -0.3f;
        light.direction[1] = -1.0f;
        light.direction[2] = -0.4f;
        req.lights.push_back(light);
        return render(req, out, outW, outH);
    };

    for (MeshShape shape : {MeshShape::Cone, MeshShape::Capsule, MeshShape::Disc,
                            MeshShape::Grid}) {
        int w = 0, h = 0;
        std::vector<uint8_t> bgra;
        REQUIRE(renderShape(shape, 1.0f, 1.0f, w, h, bgra));
        CHECK(countVisible(bgra, w, h) > 300);
    }

    // A sphere stretched along X and squashed along Y must be visibly wider than tall.
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;
    REQUIRE(renderShape(MeshShape::Sphere, 2.4f, 0.7f, w, h, bgra));
    int minX = w, maxX = -1, minY = h, maxY = -1;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (bgra[(static_cast<size_t>(y) * w + x) * 4 + 3] <= 128) continue;
            minX = std::min(minX, x);
            maxX = std::max(maxX, x);
            minY = std::min(minY, y);
            maxY = std::max(maxY, y);
        }
    }
    REQUIRE(maxX > minX);
    REQUIRE(maxY > minY);
    const double pw = maxX - minX + 1;
    const double ph = maxY - minY + 1;
    CHECK(pw > ph * 1.8);
    shutdown();
}

TEST_CASE("engine3d shadow map darkens occluded surfaces") {
    auto renderScene = [](bool shadows, std::vector<uint8_t>& out, int& w, int& h) {
        RenderRequest req;
        req.width = 192;
        req.height = 192;
        req.ambient = 0.05f;
        req.exposure = 1.0f;
        req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        req.camera.position[0] = 0.0f;
        req.camera.position[1] = 2.4f;
        req.camera.position[2] = 4.2f;
        req.camera.target[1] = -0.2f;
        req.shadows = shadows;
        req.shadowStrength = 1.0f;
        req.shadowBias = 0.001f;

        GeometryDesc floor;
        floor.mesh.shape = MeshShape::Box;
        floor.mesh.size = 6.0f;
        floor.scaleXYZ[1] = 0.05f;
        floor.position[1] = -0.5f;
        floor.material.baseColor = {0.75f, 0.75f, 0.75f, 1.0f};
        floor.material.roughness = 0.9f;
        req.geometries.push_back(floor);

        GeometryDesc blocker;
        blocker.mesh.shape = MeshShape::Sphere;
        blocker.mesh.size = 1.0f;
        blocker.position[1] = 0.1f;
        blocker.material.baseColor = {0.8f, 0.3f, 0.2f, 1.0f};
        blocker.material.roughness = 0.6f;
        req.geometries.push_back(blocker);

        LightDesc light;
        light.type = LightType::Directional;
        light.intensity = 4.0f;
        light.direction[0] = -0.9f;
        light.direction[1] = -1.0f;
        light.direction[2] = -0.7f;
        light.castShadow = true;
        req.lights.push_back(light);
        return render(req, out, w, h);
    };

    int w = 0, h = 0;
    std::vector<uint8_t> lit;
    std::vector<uint8_t> shadowed;
    REQUIRE(renderScene(false, lit, w, h));
    REQUIRE(renderScene(true, shadowed, w, h));
    const double litLuma = meanLuma(lit, w, h);
    const double shadowLuma = meanLuma(shadowed, w, h);
    size_t darker = 0, brighter = 0;
    for (int i = 0; i < w * h; ++i) {
        const size_t k = static_cast<size_t>(i) * 4;
        if (lit[k + 3] <= 128) continue;
        const int d = (int)shadowed[k] + (int)shadowed[k + 1] + (int)shadowed[k + 2] -
                      ((int)lit[k] + (int)lit[k + 1] + (int)lit[k + 2]);
        if (d < -6) ++darker;
        if (d > 6) ++brighter;
    }
    REQUIRE(litLuma > 10.0);
    CHECK(darker > 200);
    CHECK(brighter == 0);
    CHECK(shadowLuma < litLuma * 0.995);
    CHECK(shadowLuma < litLuma - 1.0);
    shutdown();
}

TEST_CASE("engine3d environment background, IBL, tone mapping and MSAA") {
    TextureDesc env;
    env.width = 64;
    env.height = 32;
    std::vector<uint8_t> envPixels(static_cast<size_t>(env.width) * env.height * 4);
    for (int y = 0; y < env.height; ++y) {
        for (int x = 0; x < env.width; ++x) {
            const size_t i = (static_cast<size_t>(y) * env.width + x) * 4;
            const bool upper = y < env.height / 2;
            envPixels[i] = upper ? 230 : 70;      // B
            envPixels[i + 1] = upper ? 140 : 90;  // G
            envPixels[i + 2] = upper ? 40 : 40;   // R
            envPixels[i + 3] = 255;
        }
    }
    env.bgra = envPixels.data();
    env.stride = env.width * 4;

    auto makeRequest = [&](int toneMap, bool msaa) {
        RenderRequest req;
        req.width = 128;
        req.height = 128;
        req.ambient = 0.0f;
        req.exposure = 1.0f;
        req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        req.camera.position[2] = 3.0f;
        req.environment = env;
        req.environmentBackground = true;
        req.environmentIntensity = 1.0f;
        req.toneMap = toneMap;
        req.msaa = msaa;
        return req;
    };

    // Skybox background fills the frame with the environment colour.
    RenderRequest skyReq = makeRequest(0, false);
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    REQUIRE(render(skyReq, bgra, w, h));
    const size_t corner = 0;
    CHECK(bgra[corner + 3] == 255);
    CHECK(bgra[corner] > bgra[corner + 2]); // B > R for the blue sky

    // Linear and ACES tone mapping produce different pixel values.
    skyReq.toneMap = 2;
    std::vector<uint8_t> linear;
    REQUIRE(render(skyReq, linear, w, h));
    CHECK(linear != bgra);

    // MSAA 4x path resolves to a valid image.
    RenderRequest msaaReq = makeRequest(0, true);
    std::vector<uint8_t> msaaOut;
    REQUIRE(render(msaaReq, msaaOut, w, h));
    CHECK(countVisible(msaaOut, w, h) == static_cast<size_t>(w) * h);

    // Environment-only lighting (no direct lights, no ambient) still lights geometry.
    RenderRequest iblReq = makeRequest(0, false);
    iblReq.environmentBackground = false;
    GeometryDesc geo;
    geo.mesh.shape = MeshShape::Sphere;
    geo.mesh.size = 1.2f;
    geo.material.baseColor = {0.8f, 0.8f, 0.8f, 1.0f};
    geo.material.metallic = 0.2f;
    geo.material.roughness = 0.5f;
    iblReq.geometries.push_back(geo);
    std::vector<uint8_t> iblOut;
    REQUIRE(render(iblReq, iblOut, w, h));
    const size_t mid = (static_cast<size_t>(h / 2) * w + w / 2) * 4;
    CHECK(iblOut[mid + 3] == 255);
    CHECK(meanLuma(iblOut, w, h) > 8.0);
    shutdown();
}

TEST_CASE("engine3d stays stable across combined MSAA, shadows, environment and target churn") {
    constexpr int kEnvW = 32;
    constexpr int kEnvH = 16;
    std::vector<uint8_t> envPixels(static_cast<size_t>(kEnvW) * kEnvH * 4);
    for (int y = 0; y < kEnvH; ++y) {
        for (int x = 0; x < kEnvW; ++x) {
            const size_t i = (static_cast<size_t>(y) * kEnvW + x) * 4;
            envPixels[i] = 210;      // B
            envPixels[i + 1] = 150;  // G
            envPixels[i + 2] = 90;   // R
            envPixels[i + 3] = 255;
        }
    }

    RenderRequest req;
    req.width = 200;
    req.height = 120;
    req.ambient = 0.15f;
    req.exposure = 1.0f;
    req.camera.position[2] = 4.0f;
    req.environment.width = kEnvW;
    req.environment.height = kEnvH;
    req.environment.bgra = envPixels.data();
    req.environment.stride = kEnvW * 4;
    req.environmentBackground = true;
    req.msaa = true;
    req.shadows = true;

    LightDesc sun;
    sun.type = LightType::Directional;
    sun.direction[0] = -0.4f;
    sun.direction[1] = -1.0f;
    sun.direction[2] = -0.3f;
    sun.intensity = 1.6f;
    sun.castShadow = true;
    req.lights.push_back(sun);

    LightDesc spot;
    spot.type = LightType::Spot;
    spot.position[0] = 1.0f;
    spot.position[1] = 2.0f;
    spot.position[2] = 2.0f;
    spot.direction[0] = -0.5f;
    spot.direction[1] = -1.0f;
    spot.direction[2] = -0.5f;
    spot.intensity = 6.0f;
    spot.range = 12.0f;
    spot.coneInnerDeg = 15.0f;
    spot.coneOuterDeg = 30.0f;
    spot.castShadow = true;
    req.lights.push_back(spot);

    // Fill the remaining shader light slots (8 direct lights total).
    for (int i = 0; i < 6; ++i) {
        LightDesc extra;
        extra.type = (i % 2 == 0) ? LightType::Point : LightType::Directional;
        extra.direction[0] = static_cast<float>(i) * 0.2f - 0.5f;
        extra.direction[1] = -1.0f;
        extra.position[0] = static_cast<float>(i) - 2.5f;
        extra.position[1] = 1.5f;
        extra.position[2] = 1.5f;
        extra.intensity = 0.8f;
        extra.range = 8.0f;
        req.lights.push_back(extra);
    }

    GeometryDesc sphere;
    sphere.mesh.shape = MeshShape::Sphere;
    sphere.position[0] = -0.8f;
    req.geometries.push_back(sphere);
    GeometryDesc cone;
    cone.mesh.shape = MeshShape::Cone;
    cone.position[0] = 0.8f;
    cone.rotationDeg[1] = 30.0f;
    req.geometries.push_back(cone);
    GeometryDesc grid;
    grid.mesh.shape = MeshShape::Grid;
    grid.position[1] = -1.0f;
    grid.rotationDeg[0] = 90.0f;
    grid.scaleXYZ[0] = 3.0f;
    grid.scaleXYZ[1] = 2.0f;
    grid.scaleXYZ[2] = 2.0f;
    req.geometries.push_back(grid);

    int w = 0, h = 0;
    std::vector<uint8_t> first;
    REQUIRE(render(req, first, w, h));
    CHECK(w == 200);
    CHECK(h == 120);
    CHECK(countVisible(first, w, h) > static_cast<size_t>(w) * h / 2);
    const double firstLuma = meanLuma(first, w, h);
    CHECK(firstLuma > 5.0);

    // All tone-map modes render without failing the MSAA + shadow + IBL combination.
    for (int mode = 1; mode <= 2; ++mode) {
        req.toneMap = mode;
        std::vector<uint8_t> out;
        int ow = 0, oh = 0;
        REQUIRE(render(req, out, ow, oh));
        CHECK(ow == req.width);
        CHECK(oh == req.height);
        CHECK(countVisible(out, ow, oh) > 0);
    }
    req.toneMap = 0;

    // More distinct target sizes than the 8-entry render-target cache exercises eviction.
    for (int i = 0; i < 12; ++i) {
        req.width = 96 + i * 19;
        req.height = 64 + i * 13;
        req.geometries[0].rotationDeg[1] = static_cast<float>(i * 17);
        std::vector<uint8_t> out;
        int ow = 0, oh = 0;
        REQUIRE(render(req, out, ow, oh));
        CHECK(ow == req.width);
        CHECK(oh == req.height);
        CHECK(countVisible(out, ow, oh) > 0);
    }

    // Shutting the standalone engine down and rendering again must re-create device
    // resources (pipelines, targets, glTF/cache state) cleanly on the same process.
    shutdown();
    req.width = 200;
    req.height = 120;
    req.geometries[0].rotationDeg[1] = 0.0f;
    std::vector<uint8_t> again;
    REQUIRE(render(req, again, w, h));
    CHECK(countVisible(again, w, h) > static_cast<size_t>(w) * h / 2);
    CHECK(std::fabs(meanLuma(again, w, h) - firstLuma) < 2.0);
    shutdown();
}

TEST_CASE("engine3d enhanced pipeline renders fog, SSAO, bloom, DoF, FXAA and SSAA") {
    auto makeScene = []() {
        RenderRequest req;
        req.width = 192;
        req.height = 192;
        req.ambient = 0.35f;
        req.exposure = 1.0f;
        req.clearColor = {0.0f, 0.0f, 0.0f, 0.0f};
        req.camera.position[2] = 4.0f;

        GeometryDesc floor;
        floor.mesh.shape = MeshShape::Plane;
        floor.mesh.size = 3.0f;
        floor.position[1] = -0.42f;
        floor.material.baseColor = {0.6f, 0.6f, 0.65f, 1.0f};
        floor.material.metallic = 0.0f;
        floor.material.roughness = 0.85f;
        floor.material.useTexture = false;
        req.geometries.push_back(floor);

        GeometryDesc sphere;
        sphere.mesh.shape = MeshShape::Sphere;
        sphere.mesh.size = 0.8f;
        sphere.material.baseColor = {0.9f, 0.25f, 0.1f, 1.0f};
        sphere.material.metallic = 0.1f;
        sphere.material.roughness = 0.4f;
        sphere.material.emission = 1.2f;
        sphere.material.useTexture = false;
        req.geometries.push_back(sphere);

        LightDesc light;
        light.type = LightType::Directional;
        light.intensity = 2.2f;
        light.direction[0] = -0.4f;
        light.direction[1] = -1.0f;
        light.direction[2] = -0.5f;
        light.castShadow = true;
        req.lights.push_back(light);
        return req;
    };
    auto renderOk = [](const RenderRequest& req, std::vector<uint8_t>& bgra, int& w, int& h) {
        bgra.clear();
        const bool ok = render(req, bgra, w, h);
        REQUIRE(ok);
        REQUIRE(w == static_cast<int>(std::lround(req.width *
                                                  std::clamp(req.internalScale, 0.25f, 2.0f))));
        REQUIRE(h == static_cast<int>(std::lround(req.height *
                                                  std::clamp(req.internalScale, 0.25f, 2.0f))));
        REQUIRE(bgra.size() == static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        size_t lit = 0;
        for (size_t i = 0; i + 3 < bgra.size(); i += 4)
            if (bgra[i] || bgra[i + 1] || bgra[i + 2] || bgra[i + 3]) ++lit;
        REQUIRE(lit > 1000);
    };
    auto diffPixels = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        if (a.size() != b.size()) return std::numeric_limits<size_t>::max();
        size_t diff = 0;
        for (size_t i = 0; i + 3 < a.size(); i += 4) {
            const int d = std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1]) - int(b[i + 1])) +
                          std::abs(int(a[i + 2]) - int(b[i + 2])) + std::abs(int(a[i + 3]) - int(b[i + 3]));
            if (d > 8) ++diff;
        }
        return diff;
    };
    auto meanLuma = [](const std::vector<uint8_t>& bgra) {
        double sum = 0.0;
        for (size_t i = 0; i + 3 < bgra.size(); i += 4)
            sum += 0.114 * bgra[i] + 0.587 * bgra[i + 1] + 0.299 * bgra[i + 2];
        return sum / static_cast<double>(bgra.size() / 4);
    };

    std::vector<uint8_t> legacy, fast, balanced, cinematic, bloomOff, ssaoOff, dofOff, fogOff;
    int w = 0, h = 0;

    RenderRequest base = makeScene();
    base.shadows = true;
    renderOk(base, legacy, w, h);

    // Legacy pipeline also supports analytic fog.
    RenderRequest legacyFog = base;
    legacyFog.fogMode = 2;
    legacyFog.fogDensity = 0.12f;
    renderOk(legacyFog, fogOff, w, h);
    CHECK(fogOff != legacy);
    CHECK(diffPixels(fogOff, legacy) > 500);

    // Fast preset: HDR + FXAA + fog only.
    RenderRequest fastReq = base;
    fastReq.hdrPipeline = true;
    fastReq.renderPreset = 1;
    fastReq.fxaa = true;
    fastReq.fogMode = 2;
    fastReq.fogDensity = 0.12f;
    renderOk(fastReq, fast, w, h);
    CHECK(fast != legacy);

    // The SSAO/bloom/DoF/grade multi-pass chain is currently D3D11-only; the Metal
    // backend still renders these requests (graceful fallback) but produces identical
    // pixels, so only assert the post effects on backends that implement them.
    const bool postFx = postProcessingSupported();

    // Balanced preset: + SSAO + bloom.
    RenderRequest balancedReq = fastReq;
    balancedReq.renderPreset = 2;
    balancedReq.ssao = true;
    balancedReq.ssaoStrength = 0.85f;
    balancedReq.ssaoRadius = 0.8f;
    balancedReq.bloom = true;
    balancedReq.bloomThreshold = 0.4f;
    balancedReq.bloomIntensity = 0.9f;
    balancedReq.bloomRadius = 1.5f;
    renderOk(balancedReq, balanced, w, h);
    if (postFx) {
        CHECK(balanced != fast);
        CHECK(diffPixels(balanced, fast) > 100);
    }

    // Leaving bloom off must be darker than the same frame with bloom on.
    RenderRequest noBloom = balancedReq;
    noBloom.bloom = false;
    renderOk(noBloom, bloomOff, w, h);
    if (postFx) CHECK(meanLuma(balanced) > meanLuma(bloomOff));

    RenderRequest noSsao = balancedReq;
    noSsao.ssao = false;
    renderOk(noSsao, ssaoOff, w, h);
    if (postFx) {
        CHECK(ssaoOff != balanced);
        CHECK(diffPixels(ssaoOff, balanced) > 50);
    }

    // Cinematic preset: + DoF + grade.
    RenderRequest cineReq = balancedReq;
    cineReq.renderPreset = 3;
    cineReq.dof = true;
    cineReq.dofFocusDistance = 3.2f;
    cineReq.dofFocusRange = 1.2f;
    cineReq.dofStrength = 0.9f;
    cineReq.postVignette = 0.3f;
    cineReq.postGrain = 0.05f;
    cineReq.postChromatic = 0.4f;
    cineReq.postSaturation = 1.15f;
    cineReq.postContrast = 1.1f;
    renderOk(cineReq, cinematic, w, h);
    if (postFx) CHECK(cinematic != balanced);

    RenderRequest noDof = cineReq;
    noDof.dof = false;
    renderOk(noDof, dofOff, w, h);
    if (postFx) {
        CHECK(dofOff != cinematic);
        CHECK(diffPixels(dofOff, cinematic) > 20);
    }

    // SSAA: internal scale > 1 renders a larger internal image.
    RenderRequest ssaa = base;
    ssaa.internalScale = 1.5f;
    renderOk(ssaa, legacy, w, h);
    CHECK(w == 288);
    CHECK(h == 288);

    // Enhanced pipeline with MSAA 4x alongside post-processing.
    RenderRequest msaaHdr = fastReq;
    msaaHdr.msaa = true;
    msaaHdr.bloom = true;
    msaaHdr.ssao = true; // skipped internally while MSAA depth is active
    msaaHdr.dof = true;
    renderOk(msaaHdr, legacy, w, h);

    // Custom mode with every post toggle enabled and linear fog.
    RenderRequest custom = base;
    custom.hdrPipeline = true;
    custom.renderPreset = 4;
    custom.fogMode = 1;
    custom.fogStart = 1.0f;
    custom.fogEnd = 12.0f;
    custom.fogHeightFalloff = 0.2f;
    custom.ssao = true;
    custom.bloom = true;
    custom.dof = true;
    custom.fxaa = true;
    custom.postVignette = 0.2f;
    custom.postGrain = 0.02f;
    custom.postChromatic = 0.25f;
    custom.postSaturation = 1.1f;
    custom.postContrast = 1.05f;
    std::vector<uint8_t> customOut;
    renderOk(custom, customOut, w, h);

    if (const char* dir = std::getenv("RONA_ENGINE3D_PREVIEW_DIR")) {
        auto save = [&](const char* name, const std::vector<uint8_t>& px) {
            const QImage img(px.data(), w, h, w * 4, QImage::Format_ARGB32_Premultiplied);
            img.save(QString::fromLocal8Bit(dir) + "/engine3d_" + name + ".png");
        };
        save("legacy", legacy);
        save("fast", fast);
        save("balanced", balanced);
        save("cinematic", cinematic);
        save("custom", customOut);
    }
}

TEST_CASE("engine3d 3D Render node exposes render pipeline presets and quality controls") {
    // The node spec is validated through the registry in core_model_test; here we just make
    // sure the new fields have sane defaults when RenderRequest is value-initialised.
    RenderRequest req;
    CHECK_FALSE(req.hdrPipeline);
    CHECK(req.fogMode == 0);
    CHECK(req.shadowBias == Catch::Approx(0.002f));
    CHECK_FALSE(req.ssao);
    CHECK_FALSE(req.bloom);
    CHECK_FALSE(req.dof);
    CHECK_FALSE(req.fxaa);
    CHECK(req.postSaturation == Catch::Approx(1.0f));
}
