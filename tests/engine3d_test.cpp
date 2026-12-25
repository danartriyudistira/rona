#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
