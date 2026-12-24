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
