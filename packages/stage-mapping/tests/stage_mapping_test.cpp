#include <catch_amalgamated.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "rona/domain/model.h"
#include "rona/project/project.h"
#include "stage_mapping/compositor.h"
#include "stage_mapping/project.h"
#include "stage_mapping/projector_stacking.h"
#include "stage_mapping/soft_edge.h"
#include "stage_mapping/source.h"

using namespace rona::stage;
namespace fs = std::filesystem;

namespace {

std::string uniqueTempFile(const std::string& name) {
    const auto stamp = SourceRuntime::epochNowMs();
    fs::path path = fs::temp_directory_path() /
                    ("rona-stage-test-" + std::to_string(stamp) + "-" + name);
    std::error_code ec;
    fs::remove(path, ec);
    return path.string();
}

Image solidFrame(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    Image img;
    img.allocate(w, h, r, g, b, 255);
    return img;
}

uint8_t channelAt(const Image& img, int x, int y, int ch) {
    return img.rgba[(static_cast<size_t>(y) * img.width + x) * 4 + static_cast<size_t>(ch)];
}

} // namespace

TEST_CASE("rsm v3 default project has Stage scenes Input and Output sections") {
    StageProject project = makeDefaultProject();
    normalizeProject(project);
    REQUIRE(validateProject(project).empty());
    REQUIRE(project.formatVersion == 3);
    // Fresh project has no pre-existing dummy source or dummy layer.
    REQUIRE(project.sources.empty());
    REQUIRE(project.useRonaDefault == true);
    REQUIRE(project.useTestCard == false);
    REQUIRE(project.stages.size() == 1);
    const StageDef* stage = activeStage(project);
    REQUIRE(stage != nullptr);
    REQUIRE(stage->canvasWidth == 1920);
    REQUIRE(stage->canvasHeight == 1080);
    REQUIRE(stage->layers.empty());
    REQUIRE(project.displays.size() == 1);
    REQUIRE(project.displays.front().outputType == ScreenOutputType::Virtual);
    REQUIRE(project.displays.front().outputName == "Screen 1");
    REQUIRE(project.slices.size() == 1);
    REQUIRE(project.slices.front().screenId == project.displays.front().id);
    REQUIRE(project.slices.front().input.region.w == Catch::Approx(1.0f));
    REQUIRE(project.slices.front().output.perspective[2].x == Catch::Approx(1.0f));
}

TEST_CASE("rsm v3 save/load round-trips multiple Stages Input Output masks and screen settings") {
    StageProject project = makeDefaultProject();
    project.name = "Main Stage";
    project.showCalibration = false;
    StageDef* mainStage = activeStage(project);
    REQUIRE(mainStage != nullptr);
    mainStage->canvasWidth = 2560;
    mainStage->canvasHeight = 1440;

    SourceDef spout;
    spout.id = project.nextId++;
    spout.name = "Spout Sender";
    spout.kind = SourceKind::Spout;
    spout.locator = "Resolume Out";
    spout.fallback = FallbackPolicy::Black;
    spout.staleTimeoutMs = 800;
    project.sources.push_back(spout);

    LayerDef instance;
    instance.id = project.nextId++;
    instance.name = "Spout Duplicate";
    instance.sourceId = spout.id;
    instance.zOrder = 2;
    instance.opacity = 0.6f;
    instance.blend = BlendMode::Screen;
    instance.dest = RectF{0.15f, 0.2f, 0.5f, 0.5f};
    instance.rotationDeg = 12.5f;
    mainStage->layers.push_back(instance);

    // Second OBS-style Stage scene with its own canvas and layer stack.
    StageDef secondStage;
    secondStage.id = project.nextId++;
    secondStage.name = "Stage 2";
    secondStage.canvasWidth = 1280;
    secondStage.canvasHeight = 1280;
    LayerDef secondStageLayer;
    secondStageLayer.id = project.nextId++;
    secondStageLayer.name = "Stage2 Layer";
    secondStageLayer.sourceId = spout.id;
    secondStageLayer.dest = RectF{0.0f, 0.0f, 0.5f, 0.5f};
    secondStage.layers.push_back(secondStageLayer);
    project.stages.push_back(secondStage);
    project.activeStageId = secondStage.id;

    ScreenDef second;
    second.id = project.nextId++;
    second.name = "Projector Left";
    second.outputType = ScreenOutputType::Spout;
    second.outputName = "Rona Screen 2";
    second.index = 1;
    second.x = 1920;
    second.width = 1280;
    second.height = 720;
    second.delayMs = 40;
    second.adjustments.opacity = 0.9f;
    second.adjustments.brightness = 1.1f;
    second.adjustments.contrast = 0.95f;
    second.adjustments.r = 1.05f;
    second.adjustments.g = 0.98f;
    second.adjustments.b = 0.92f;
    project.displays.push_back(second);

    SliceDef slice;
    slice.id = project.nextId++;
    slice.name = "Left Slice";
    slice.screenId = second.id;
    slice.zOrder = 3;
    slice.input.mode = RegionMode::Polygon;
    slice.input.region = RectF{0.1f, 0.05f, 0.5f, 0.9f};
    slice.input.polygon = {Point2f{0.1f, 0.05f}, Point2f{0.55f, 0.08f},
                           Point2f{0.6f, 0.95f}, Point2f{0.05f, 0.9f}};
    slice.input.rotationDeg = 7.5f;
    slice.input.mask = makeMaskPreset("circle");
    slice.input.mask.invert = true;
    slice.input.mask.bezier = true;
    slice.input.solo = true;
    slice.output.x = 0.05f;
    slice.output.y = -0.02f;
    slice.output.scaleX = 0.8f;
    slice.output.scaleY = 0.7f;
    slice.output.rotationDeg = -4.0f;
    slice.output.perspective = {Point2f{0.02f, 0.03f}, Point2f{0.97f, 0.01f},
                                Point2f{1.0f, 0.98f}, Point2f{0.0f, 0.95f}};
    slice.output.mesh.cols = 3;
    slice.output.mesh.rows = 2;
    slice.output.mesh.offsets = {Point2f{0.01f, 0.0f}, Point2f{0.0f, 0.02f},
                                 Point2f{-0.01f, 0.0f}, Point2f{0.0f, -0.02f},
                                 Point2f{0.01f, 0.01f}, Point2f{0.0f, 0.0f}};
    slice.output.masks.push_back(makeMaskPreset("diamond"));
    slice.output.masks.back().invert = true;
    slice.output.flipH = true;
    slice.output.flipV = true;
    slice.output.color.brightness = 1.2f;
    slice.output.color.contrast = 1.1f;
    slice.output.color.r = 0.9f;
    slice.output.blend.left = 0.12f;
    slice.output.blend.right = 0.08f;
    slice.output.blend.gamma = 2.0f;
    slice.output.blend.power = 1.4f;
    slice.output.blend.luminance = 0.8f;
    slice.output.blackBg = true;
    slice.output.isKey = true;
    project.slices.push_back(slice);

    project.projectorStacking.enabled = true;
    project.projectorStacking.referenceDisplayId = project.displays.front().id;
    project.projectorStacking.locked = true;
    ProjectorFineTune tune;
    tune.displayId = second.id;
    tune.offsetX = 0.02f;
    tune.brightness = 0.9f;
    project.projectorStacking.fineTune.push_back(tune);

    const std::string path = uniqueTempFile("roundtrip.rsm");
    REQUIRE(saveRsm(path, project).ok);

    StageProject loaded;
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.formatVersion == 3);
    REQUIRE(loaded.name == "Main Stage");
    REQUIRE(loaded.stages.size() == 2);
    REQUIRE(loaded.activeStageId == secondStage.id);
    const StageDef& loadedMain = loaded.stages[0];
    REQUIRE(loadedMain.name == "Stage 1");
    REQUIRE(loadedMain.canvasWidth == 2560);
    REQUIRE(loadedMain.canvasHeight == 1440);
    REQUIRE(loadedMain.layers.size() == 1);
    REQUIRE(loadedMain.layers[0].blend == BlendMode::Screen);
    const StageDef& loadedSecond = loaded.stages[1];
    REQUIRE(loadedSecond.name == "Stage 2");
    REQUIRE(loadedSecond.canvasWidth == 1280);
    REQUIRE(loadedSecond.canvasHeight == 1280);
    REQUIRE(loadedSecond.layers.size() == 1);
    REQUIRE(loadedSecond.layers.front().dest.w == Catch::Approx(0.5f));
    REQUIRE(loaded.showCalibration == false);
    REQUIRE(loaded.sources.size() == 1);
    REQUIRE(loaded.sources[0].kind == SourceKind::Spout);
    REQUIRE(loaded.displays.size() == 2);
    REQUIRE(loaded.displays[1].outputType == ScreenOutputType::Spout);
    REQUIRE(loaded.displays[1].outputName == "Rona Screen 2");
    REQUIRE(loaded.displays[1].delayMs == 40);
    REQUIRE(loaded.displays[1].adjustments.brightness == Catch::Approx(1.1f));
    REQUIRE(loaded.slices.size() == 2);
    const SliceDef& restored = loaded.slices[1];
    REQUIRE(restored.screenId == loaded.displays[1].id);
    REQUIRE(restored.input.mode == RegionMode::Polygon);
    REQUIRE(restored.input.polygon.size() == 4);
    REQUIRE(restored.input.mask.enabled == true);
    REQUIRE(restored.input.mask.invert == true);
    REQUIRE(restored.input.mask.bezier == true);
    REQUIRE(restored.input.mask.points.size() >= 8);
    REQUIRE(restored.input.solo == true);
    REQUIRE(restored.output.x == Catch::Approx(0.05f));
    REQUIRE(restored.output.perspective[2].y == Catch::Approx(0.98f));
    REQUIRE(restored.output.mesh.cols == 3);
    REQUIRE(restored.output.mesh.offsets.size() == 6);
    REQUIRE(restored.output.masks.size() == 1);
    REQUIRE(restored.output.masks[0].invert == true);
    REQUIRE(restored.output.flipH == true);
    REQUIRE(restored.output.color.r == Catch::Approx(0.9f));
    REQUIRE(restored.output.blend.power == Catch::Approx(1.4f));
    REQUIRE(restored.output.blend.luminance == Catch::Approx(0.8f));
    REQUIRE(restored.output.blackBg == true);
    REQUIRE(restored.output.isKey == true);
    REQUIRE(loaded.projectorStacking.enabled == true);
    REQUIRE(loaded.projectorStacking.fineTune.size() == 1);
    fs::remove(path);
}

TEST_CASE("rsm v1 documents migrate into the three-stage v2 model") {
    const std::string path = uniqueTempFile("legacy-v1.rsm");
    const std::string legacy = R"({
      "format": "rona-stage-mapping",
      "formatVersion": 1,
      "name": "Legacy Show",
      "canvas": {"width": 1280, "height": 720, "background": [0,0,0,255]},
      "settings": {"showCalibration": false, "holdLastFrameOnExit": true},
      "sources": [{"id": 1, "name": "Dummy", "kind": "test_pattern", "locator": "dummy",
                   "fallback": "hold_last_frame", "staleTimeoutMs": 1500, "enabled": true}],
      "layers": [{"id": 2, "name": "Layer", "sourceId": 1, "zOrder": 0, "opacity": 1.0,
                  "blend": "normal", "dest": {"x":0,"y":0,"w":1,"h":1}, "rotationDeg": 0, "visible": true}],
      "displays": [{"id": 3, "name": "Display 1", "index": 0, "x": 0, "y": 0,
                    "width": 1280, "height": 720, "enabled": true, "primary": true}],
      "slices": [{"id": 4, "name": "Legacy Slice", "displayId": 3, "enabled": true,
                  "quad": [[0.1,0.1],[0.9,0.1],[0.8,0.9],[0.2,0.9]],
                  "mesh": {"cols": 2, "rows": 2, "offsets": [[0,0],[0,0],[0,0],[0,0]]},
                  "blend": {"left": 0.1, "right": 0.0, "top": 0.0, "bottom": 0.0, "gamma": 2.0}}],
      "nextId": 5
    })";
    {
        std::ofstream file(path);
        file << legacy;
    }
    StageProject loaded;
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.formatVersion == 3);
    REQUIRE(loaded.name == "Legacy Show");
    REQUIRE(loaded.showCalibration == false);
    REQUIRE(loaded.useRonaDefault == true);
    REQUIRE(loaded.stages.size() == 1);
    REQUIRE(loaded.stages.front().canvasWidth == 1280);
    REQUIRE(loaded.stages.front().canvasHeight == 720);
    REQUIRE(loaded.stages.front().layers.size() == 1);
    REQUIRE(loaded.activeStageId == loaded.stages.front().id);
    REQUIRE(loaded.displays.size() == 1);
    REQUIRE(loaded.displays.front().id == 3);
    REQUIRE(loaded.slices.size() == 1);
    const SliceDef& slice = loaded.slices.front();
    REQUIRE(slice.screenId == 3);
    REQUIRE(slice.input.mode == RegionMode::Polygon);
    REQUIRE(slice.input.polygon.size() == 4);
    REQUIRE(slice.input.polygon[2].x == Catch::Approx(0.8f));
    REQUIRE(slice.output.mesh.rows == 2);
    REQUIRE(slice.output.blend.left == Catch::Approx(0.1f));
    // Saving again writes v3 with stages/activeStageId/screens/input/output sections.
    const std::string saved = uniqueTempFile("migrated-v3.rsm");
    REQUIRE(saveRsm(saved, loaded).ok);
    std::string text;
    {
        std::ifstream file(saved);
        text.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }
    REQUIRE(text.find("\"formatVersion\": 3") != std::string::npos);
    REQUIRE(text.find("\"stages\"") != std::string::npos);
    REQUIRE(text.find("\"activeStageId\"") != std::string::npos);
    REQUIRE(text.find("\"screens\"") != std::string::npos);
    REQUIRE(text.find("\"input\"") != std::string::npos);
    REQUIRE(text.find("\"output\"") != std::string::npos);
    fs::remove(path);
    fs::remove(saved);
}

TEST_CASE("rsm v2 single-stage documents migrate into v3 stages array") {
    const std::string path = uniqueTempFile("legacy-v2.rsm");
    const std::string legacy = R"({
      "format": "rona-stage-mapping",
      "formatVersion": 2,
      "name": "V2 Show",
      "stage": {
        "width": 1600, "height": 900, "background": [0,0,0,255],
        "showCalibration": false, "holdLastFrameOnExit": true,
        "sources": [{"id": 1, "name": "Dummy", "kind": "test_pattern", "locator": "dummy",
                     "fallback": "hold_last_frame", "staleTimeoutMs": 1500, "enabled": true}],
        "layers": [{"id": 2, "name": "Layer", "sourceId": 1, "zOrder": 0, "opacity": 0.5,
                    "blend": "add", "dest": {"x":0.1,"y":0.1,"w":0.8,"h":0.8},
                    "rotationDeg": 0, "visible": true}]
      },
      "screens": [{"id": 3, "name": "Screen", "index": 0, "x": 0, "y": 0,
                   "width": 1600, "height": 900, "enabled": true, "primary": true,
                   "output": {"type": "display", "name": ""},
                   "adjustments": {"opacity":1,"brightness":1,"contrast":1,"r":1,"g":1,"b":1},
                   "delayMs": 0}],
      "slices": [{"id": 4, "name": "Slice", "screenId": 3, "zOrder": 0, "enabled": true,
                  "input": {"mode": "rect", "region": {"x":0,"y":0,"w":1,"h":1}, "polygon": [],
                            "rotationDeg": 0, "useStageLayer": false, "stageLayerId": 0,
                            "bypass": false, "solo": false,
                            "mask": {"enabled": false, "invert": false, "bezier": false, "points": []}},
                  "output": {"x":0,"y":0,"scaleX":1,"scaleY":1,"rotationDeg":0,
                             "perspective": [[0,0],[1,0],[1,1],[0,1]],
                             "mesh": {"cols":0,"rows":0,"offsets":[]}, "masks": [],
                             "flipH": false, "flipV": false,
                             "color": {"brightness":1,"contrast":1,"r":1,"g":1,"b":1},
                             "blend": {"left":0,"right":0,"top":0,"bottom":0,"gamma":2.2,
                                       "power":1,"luminance":1},
                             "blackBg": false, "isKey": false}}],
      "nextId": 5
    })";
    {
        std::ofstream file(path);
        file << legacy;
    }
    StageProject loaded;
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.formatVersion == 3);
    REQUIRE(loaded.stages.size() == 1);
    const StageDef& stage = loaded.stages.front();
    REQUIRE(stage.canvasWidth == 1600);
    REQUIRE(stage.canvasHeight == 900);
    REQUIRE(stage.layers.size() == 1);
    REQUIRE(stage.layers.front().blend == BlendMode::Add);
    REQUIRE(stage.layers.front().opacity == Catch::Approx(0.5f));
    REQUIRE(loaded.activeStageId == stage.id);
    REQUIRE(loaded.sources.size() == 1);
    REQUIRE(loaded.showCalibration == false);
    REQUIRE(loaded.slices.size() == 1);
    fs::remove(path);
}

TEST_CASE("rsm rejects malformed or structurally invalid documents") {
    StageProject out;
    const std::string badPath = uniqueTempFile("bad.rsm");
    {
        std::ofstream file(badPath);
        file << "{ not valid json";
    }
    REQUIRE_FALSE(loadRsm(badPath, out).ok);
    fs::remove(badPath);

    StageProject invalid = makeDefaultProject();
    invalid.slices.front().screenId = 9999;
    REQUIRE_FALSE(validateProject(invalid).empty());
    const std::string invalidPath = uniqueTempFile("invalid.rsm");
    REQUIRE_FALSE(saveRsm(invalidPath, invalid).ok);
    fs::remove(invalidPath);
}

TEST_CASE("screen patching switches Virtual/Spout/NDI/Display and enforces one screen per display") {
    StageProject project = makeDefaultProject();
    ScreenDef second;
    second.id = project.nextId++;
    second.name = "Screen 2";
    second.outputType = ScreenOutputType::Virtual;
    project.displays.push_back(second);
    const uint64_t screen1Id = project.displays[0].id;
    const uint64_t screen2Id = second.id;

    DisplayDef monitor;
    monitor.name = "Display 2";
    monitor.index = 1;
    monitor.x = 1920;
    monitor.y = 0;
    monitor.width = 1280;
    monitor.height = 720;
    monitor.primary = false;

    REQUIRE(patchScreenDisplay(project, screen1Id, monitor));
    const ScreenDef& patched = project.displays[0];
    REQUIRE(patched.outputType == ScreenOutputType::Display);
    REQUIRE(patched.outputName == "Display 2");
    REQUIRE(patched.index == 1);
    REQUIRE(patched.width == 1280);
    REQUIRE(patched.height == 720);
    REQUIRE(patched.x == 1920);

    // Assigning the same physical monitor to another screen releases the first one.
    REQUIRE(patchScreenDisplay(project, screen2Id, monitor));
    REQUIRE(project.displays[0].outputType == ScreenOutputType::Virtual);
    REQUIRE(project.displays[0].outputName == project.displays[0].name);
    REQUIRE(project.displays[1].outputType == ScreenOutputType::Display);

    // Spout / NDI streams and Virtual Output.
    REQUIRE(patchScreenStream(project, screen1Id, ScreenOutputType::Spout, "Screen 1"));
    REQUIRE(project.displays[0].outputType == ScreenOutputType::Spout);
    REQUIRE(project.displays[0].outputName == "Screen 1");
    REQUIRE(patchScreenStream(project, screen1Id, ScreenOutputType::Ndi));
    REQUIRE(project.displays[0].outputType == ScreenOutputType::Ndi);
    REQUIRE(patchScreenStream(project, screen1Id, ScreenOutputType::Ndi, "NDI Out A"));
    REQUIRE(project.displays[0].outputName == "NDI Out A");
    REQUIRE(patchScreenVirtual(project, screen1Id));
    REQUIRE(project.displays[0].outputType == ScreenOutputType::Virtual);
    REQUIRE(project.displays[0].outputName == project.displays[0].name);
    REQUIRE_FALSE(patchScreenStream(project, screen1Id, ScreenOutputType::Display));
}

TEST_CASE("display topology sync updates patched displays and leaves virtual screens alone") {
    StageProject project = makeDefaultProject();
    const uint64_t virtualId = project.displays.front().id;
    REQUIRE(project.displays.front().outputType == ScreenOutputType::Virtual);

    std::vector<DisplayDef> topology;
    DisplayDef a;
    a.name = "Display 1";
    a.index = 0;
    a.width = 1920;
    a.height = 1080;
    topology.push_back(a);
    DisplayDef b;
    b.name = "Projector 2";
    b.index = 1;
    b.x = 1920;
    b.width = 1280;
    b.height = 720;
    topology.push_back(b);

    // Refresh Displays must not auto-create screens for unassigned monitors.
    syncDisplayTopology(project, topology);
    REQUIRE(project.displays.size() == 1);
    REQUIRE(project.displays.front().id == virtualId);
    REQUIRE(project.displays.front().outputType == ScreenOutputType::Virtual);

    // Patching a screen to a physical display follows its live geometry.
    REQUIRE(patchScreenDisplay(project, virtualId, topology[1]));
    REQUIRE(project.displays.front().outputType == ScreenOutputType::Display);
    REQUIRE(project.displays.front().index == 1);
    REQUIRE(project.displays.front().width == 1280);
    topology[1].width = 1600;
    topology[1].height = 900;
    syncDisplayTopology(project, topology);
    REQUIRE(project.displays.front().width == 1600);
    REQUIRE(project.displays.front().height == 900);
    REQUIRE(project.displays.front().enabled == true);

    // Monitor missing from topology -> screen stays (disabled) with slice target intact.
    std::vector<DisplayDef> reduced{topology[0]};
    syncDisplayTopology(project, reduced);
    REQUIRE(project.displays.front().enabled == false);
    REQUIRE(project.slices.front().screenId == virtualId);

    // A Virtual screen is never disabled or renamed by topology refresh.
    StageProject virtualOnly = makeDefaultProject();
    virtualOnly.displays.front().width = 800;
    virtualOnly.displays.front().height = 600;
    syncDisplayTopology(virtualOnly, topology);
    REQUIRE(virtualOnly.displays.size() == 1);
    REQUIRE(virtualOnly.displays.front().enabled == true);
    REQUIRE(virtualOnly.displays.front().width == 800);
    REQUIRE(virtualOnly.displays.front().height == 600);
}

TEST_CASE("shared memory Rona Output transport reports live stale disconnected and fallback") {
    const std::string channel = "Local\\RonaStageMapping_Test_Status";
    SharedFrameWriter writer;
    REQUIRE(writer.open(channel, 64, 32));

    StageProject project = makeDefaultProject();
    SourceDef hold;
    hold.kind = SourceKind::RonaOutput;
    hold.id = 10;
    hold.locator = "shm:" + channel;
    hold.fallback = FallbackPolicy::HoldLastFrame;
    hold.staleTimeoutMs = 100;
    SourceDef black = hold;
    black.id = 20;
    black.name = "Black fallback";
    black.fallback = FallbackPolicy::Black;
    project.sources = {hold, black};

    SourceRuntime runtime;
    runtime.configure(project);
    runtime.poll(1000);
    REQUIRE(runtime.state(10)->status == SourceStatus::Disconnected);
    REQUIRE(runtime.effectiveFrame(10) == nullptr);

    REQUIRE(writer.publish(solidFrame(64, 32, 200, 40, 60), 1000));
    runtime.poll(1050);
    REQUIRE(runtime.state(10)->status == SourceStatus::Live);
    REQUIRE(runtime.state(20)->status == SourceStatus::Live);
    REQUIRE(runtime.effectiveFrame(10) != nullptr);

    runtime.poll(1250);
    REQUIRE(runtime.state(10)->status == SourceStatus::Stale);
    REQUIRE(runtime.effectiveFrame(10) != nullptr);
    REQUIRE(runtime.effectiveFrame(20) == nullptr);

    runtime.poll(5000);
    REQUIRE(runtime.state(10)->status == SourceStatus::Disconnected);
    REQUIRE(runtime.effectiveFrame(10) != nullptr);
    REQUIRE(runtime.effectiveFrame(20) == nullptr);

    REQUIRE(writer.publish(solidFrame(64, 32, 10, 200, 30), 5100));
    runtime.poll(5100);
    REQUIRE(runtime.state(10)->status == SourceStatus::Live);
    runtime.clearFrame(10);
    REQUIRE(runtime.effectiveFrame(10) == nullptr);
    writer.close();
}

TEST_CASE("RonaOutputPublisher toggles shared-memory output for Stage Mapping receivers") {
    RonaOutputPublisher& publisher = RonaOutputPublisher::instance();
    publisher.configure(false);
    REQUIRE_FALSE(publisher.enabled());
    publisher.configure(true);
    REQUIRE(publisher.enabled());
    Image frame;
    frame.allocate(32, 18, 12, 34, 56, 255);
    REQUIRE(publisher.publish(frame));
    SharedFrameReader reader;
    REQUIRE(reader.open(defaultRonaOutputChannel()));
    Image received;
    uint64_t sequence = 0;
    uint64_t timestamp = 0;
    REQUIRE(reader.poll(received, sequence, timestamp));
    REQUIRE(received.width == 32);
    REQUIRE(received.height == 18);
    REQUIRE(received.rgba[0] == 12);
    REQUIRE(received.rgba[1] == 34);
    REQUIRE(received.rgba[2] == 56);
    reader.close();
    publisher.configure(false);
    REQUIRE_FALSE(publisher.enabled());
    publisher.close();
}

TEST_CASE("source adapter capabilities cover dummy Spout NDI Capture Web RTMP and Rona Output") {
    const auto infos = sourceAdapterInfos();
    auto has = [&](SourceKind kind) {
        for (const auto& info : infos)
            if (info.kind == kind) return true;
        return false;
    };
    REQUIRE(has(SourceKind::RonaOutput));
    REQUIRE(has(SourceKind::Spout));
    REQUIRE(has(SourceKind::Ndi));
    REQUIRE(has(SourceKind::Capture));
    REQUIRE(has(SourceKind::WebRtmp));
    REQUIRE(has(SourceKind::TestPattern));
    REQUIRE(has(SourceKind::Media));
    REQUIRE(std::string(sourceKindLabel(SourceKind::Media)) == "Media (Video/Image)");
    REQUIRE(sourceKindFromString(sourceKindToString(SourceKind::Media)) == SourceKind::Media);
}

TEST_CASE("touchSource keeps an ingested frame live without copying it") {
    StageProject project = makeDefaultProject();
    SourceDef src;
    src.id = project.nextId++;
    src.kind = SourceKind::Spout;
    src.locator = "shm:touch_test";
    src.staleTimeoutMs = 100;
    project.sources.push_back(src);
    SourceRuntime runtime;
    runtime.configure(project);
    const uint64_t id = src.id;
    runtime.ingestFrame(id, solidFrame(8, 8, 10, 20, 30), 1000);
    runtime.poll(1080);
    REQUIRE(runtime.state(id)->status == SourceStatus::Live);
    runtime.touchSource(id, 1200);
    runtime.poll(1250);
    REQUIRE(runtime.state(id)->status == SourceStatus::Live);
    runtime.poll(1700);
    REQUIRE(runtime.state(id)->status == SourceStatus::Disconnected);
}

TEST_CASE("Stage tab renders layers with z-order opacity blend and instanced sources") {
    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    REQUIRE(stageDef != nullptr);
    stageDef->canvasWidth = 64;
    stageDef->canvasHeight = 32;
    SourceDef src;
    src.id = project.nextId++;
    src.name = "Spout";
    src.kind = SourceKind::Spout;
    src.locator = "shm:never";
    SourceDef src2 = src;
    src2.id = project.nextId++;
    src2.name = "Second";
    project.sources = {src, src2};

    LayerDef base;
    base.id = project.nextId++;
    base.sourceId = src.id;
    base.zOrder = 0;
    base.dest = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    LayerDef top;
    top.id = project.nextId++;
    top.sourceId = src.id; // duplicate instance of the same source
    top.zOrder = 5;
    top.opacity = 0.5f;
    top.dest = RectF{0.0f, 0.0f, 0.5f, 1.0f};
    LayerDef second;
    second.id = project.nextId++;
    second.sourceId = src2.id;
    second.zOrder = 2;
    second.blend = BlendMode::Add;
    second.dest = RectF{0.5f, 0.0f, 0.5f, 1.0f};
    stageDef->layers = {top, second, base};

    SourceRuntime runtime;
    runtime.configure(project);
    runtime.ingestFrame(src.id, solidFrame(16, 16, 200, 0, 0), 100);
    runtime.ingestFrame(src2.id, solidFrame(16, 16, 0, 100, 0), 100);
    runtime.poll(100);

    StageCompositor compositor;
    Image stage = compositor.renderStage(project, runtime);
    REQUIRE(stage.width == 64);
    REQUIRE(stage.height == 32);
    const auto& stats = compositor.lastStats();
    REQUIRE(stats.layersDrawn == 3);
    REQUIRE(stats.instances == 3);
    REQUIRE(stats.uniqueSources == 2);
    REQUIRE(stats.frameCopies == 0);
    REQUIRE(channelAt(stage, 5, 5, 0) > 180);
    REQUIRE(channelAt(stage, 5, 5, 1) < 10);
    REQUIRE(channelAt(stage, 50, 5, 0) > 180);
    REQUIRE(channelAt(stage, 50, 5, 1) > 80);

    // Switching active Stage renders that scene's own canvas + layers.
    StageDef secondStage;
    secondStage.id = project.nextId++;
    secondStage.name = "Clean Stage";
    secondStage.canvasWidth = 32;
    secondStage.canvasHeight = 16;
    secondStage.background = Rgba{0, 0, 255, 255};
    project.stages.push_back(secondStage);
    project.activeStageId = secondStage.id;
    Image switched = compositor.renderStage(project, runtime);
    REQUIRE(switched.width == 32);
    REQUIRE(switched.height == 16);
    REQUIRE(compositor.lastStats().layersDrawn == 0);
    REQUIRE(channelAt(switched, 16, 8, 2) > 200); // Stage background blue, no layers
    project.activeStageId = project.stages.front().id;
}

TEST_CASE("Stage layer supports OBS-style crop and flip") {
    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    stageDef->canvasWidth = 64;
    stageDef->canvasHeight = 32;
    SourceDef src;
    src.id = project.nextId++;
    src.name = "Spout";
    src.kind = SourceKind::Spout;
    src.locator = "shm:never";
    project.sources = {src};
    LayerDef layer;
    layer.id = project.nextId++;
    layer.sourceId = src.id;
    layer.dest = RectF{0, 0, 1, 1};
    stageDef->layers = {layer};

    Image split;
    split.allocate(64, 32, 0, 0, 0);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            uint8_t* p = &split.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
            if (x < 32) {
                p[0] = 255;
            } else {
                p[2] = 255;
            }
            p[3] = 255;
        }
    SourceRuntime runtime;
    runtime.configure(project);
    runtime.ingestFrame(src.id, split, 100);
    runtime.poll(100);
    StageCompositor compositor;

    Image normal = compositor.renderStage(project, runtime);
    REQUIRE(channelAt(normal, 6, 8, 0) > 200); // left red
    REQUIRE(channelAt(normal, 58, 8, 2) > 200); // right blue

    stageDef->layers[0].crop.left = 0.5f; // crop away left half of source
    Image cropped = compositor.renderStage(project, runtime);
    REQUIRE(channelAt(cropped, 6, 8, 2) > 200);
    REQUIRE(channelAt(cropped, 6, 8, 0) < 20);

    stageDef->layers[0].crop = CropDef{};
    stageDef->layers[0].flipH = true;
    Image flipped = compositor.renderStage(project, runtime);
    REQUIRE(channelAt(flipped, 6, 8, 2) > 200);
    REQUIRE(channelAt(flipped, 58, 8, 0) > 200);
}

TEST_CASE("WATCHOUT-style display diagnostic modes Muted White Masked Pattern") {
    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    stageDef->canvasWidth = 32;
    stageDef->canvasHeight = 32;
    ScreenDef screen = project.displays.front();
    screen.width = 32;
    screen.height = 32;
    project.displays = {screen};
    project.slices.clear();
    SliceDef slice;
    slice.id = project.nextId++;
    slice.screenId = screen.id;
    slice.input.region = RectF{0, 0, 1, 1};
    project.slices.push_back(slice);

    Image stage = solidFrame(32, 32, 200, 40, 40);
    StageCompositor compositor;

    // None: normal mapped content.
    Image normal = compositor.renderScreen(project, stage, screen, false, nullptr,
                                           TestPatternMode::None);
    REQUIRE(channelAt(normal, 16, 16, 0) == 200);

    // Muted: black regardless of content.
    Image muted = compositor.renderScreen(project, stage, screen, false, nullptr,
                                          TestPatternMode::Muted);
    REQUIRE(channelAt(muted, 16, 16, 0) == 0);
    REQUIRE(channelAt(muted, 16, 16, 1) == 0);

    // White: full white bypassing masks/warp.
    slice.input.mask = makeMaskPreset("circle");
    project.slices = {slice};
    Image white = compositor.renderScreen(project, stage, screen, false, nullptr,
                                          TestPatternMode::White);
    REQUIRE(channelAt(white, 16, 16, 0) == 255);
    REQUIRE(channelAt(white, 0, 0, 0) == 255);

    // Masked: white through warp/mask pipeline (circle mask cuts corners).
    Image masked = compositor.renderScreen(project, stage, screen, false, nullptr,
                                           TestPatternMode::Masked);
    REQUIRE(channelAt(masked, 16, 16, 0) == 255);
    REQUIRE(channelAt(masked, 0, 0, 0) == 0);

    // Pattern: alignment grid through the pipeline; dark background + white grid/cross.
    project.slices[0].input.mask = MaskDef{};
    Image pattern = compositor.renderScreen(project, stage, screen, false, nullptr,
                                            TestPatternMode::Pattern);
    REQUIRE(pattern.rgba != white.rgba);
    REQUIRE(channelAt(pattern, 16, 16, 0) > 200); // center cross
    REQUIRE(channelAt(pattern, 5, 3, 0) < 90);     // dark field between grid lines
    Image chart = makeAlignmentChart(64, 64);
    REQUIRE(chart.valid());
    REQUIRE(chart.rgba != stage.rgba);
}

TEST_CASE("openVJ-derived soft edge ramp adds up and auto-overlap widths match sides") {
    // Port of openVJ output.rs soft_edge_ramps_add_up.
    for (float x : {0.0f, 0.1f, 0.3f, 0.5f, 0.8f, 1.0f}) {
        const float sum = softEdgeRamp(x, 2.0f, 0.5f) + softEdgeRamp(1.0f - x, 2.0f, 0.5f);
        REQUIRE(std::abs(sum - 1.0f) < 1e-5f);
    }
    REQUIRE(softEdgeRamp(0.5f, 3.0f, 0.3f) == Catch::Approx(0.3f));
    REQUIRE(softEdgeRamp(-1.0f, 2.0f, 0.5f) == Catch::Approx(0.0f));
    REQUIRE(softEdgeRamp(2.0f, 2.0f, 0.5f) == Catch::Approx(1.0f));

    // Port of openVJ soft_edges_where_inputs_overlap using normalized Stage regions.
    StageProject project = makeDefaultProject();
    ScreenDef second;
    second.id = project.nextId++;
    second.name = "Screen 2";
    project.displays.push_back(second);
    project.slices.clear();
    SliceDef left;
    left.id = project.nextId++;
    left.screenId = project.displays[0].id;
    left.input.region = RectF{0.0f, 0.0f, 0.55f, 1.0f};
    left.output.blend.autoOverlap = true;
    SliceDef right = left;
    right.id = project.nextId++;
    right.screenId = second.id;
    right.input.region = RectF{0.45f, 0.0f, 0.55f, 1.0f};
    project.slices = {left, right};
    auto widths = computeSoftEdgeWidths(project);
    REQUIRE(widths[left.id].right == Catch::Approx(0.10f));
    REQUIRE(widths[left.id].left == Catch::Approx(0.0f));
    REQUIRE(widths[right.id].left == Catch::Approx(0.10f));
    REQUIRE(widths[right.id].right == Catch::Approx(0.0f));

    // Stacked vertically.
    project.slices[0].input.region = RectF{0.0f, 0.0f, 1.0f, 0.6f};
    project.slices[1].input.region = RectF{0.0f, 0.4f, 1.0f, 0.6f};
    widths = computeSoftEdgeWidths(project);
    REQUIRE(widths[project.slices[0].id].bottom == Catch::Approx(0.20f));
    REQUIRE(widths[project.slices[1].id].top == Catch::Approx(0.20f));

    // Same area does not blend; disabled screen does not blend.
    project.slices[0].input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    project.slices[1].input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    widths = computeSoftEdgeWidths(project);
    REQUIRE(widths[project.slices[0].id].left == Catch::Approx(0.0f));
    REQUIRE(widths[project.slices[0].id].right == Catch::Approx(0.0f));
    project.slices[1].input.region = RectF{0.45f, 0.0f, 0.55f, 1.0f};
    project.displays[1].enabled = false;
    widths = computeSoftEdgeWidths(project);
    REQUIRE(widths[project.slices[0].id].right == Catch::Approx(0.0f));

    // Auto-overlap render dims the overlapping edge.
    project.displays[1].enabled = true;
    project.displays[0].outputType = ScreenOutputType::Virtual;
    project.displays[0].width = 32;
    project.displays[0].height = 16;
    project.slices = {left};
    project.slices[0].input.region = RectF{0.0f, 0.0f, 0.55f, 1.0f};
    project.slices[0].output.blend.autoOverlap = true;
    // With no second slice there is no overlap -> no fade.
    Image white = solidFrame(64, 32, 240, 240, 240);
    StageCompositor compositor;
    Image plain = compositor.renderScreen(project, white, project.displays[0], false);
    REQUIRE(channelAt(plain, 31, 8, 0) > 180);
    // Add a second slice overlapping on the right edge; right edge now fades.
    SliceDef rightSlice = right;
    rightSlice.screenId = project.displays[1].id; // enabled overlap partner on another screen
    rightSlice.input.region = RectF{0.45f, 0.0f, 0.55f, 1.0f};
    project.slices.push_back(rightSlice);
    Image blended = compositor.renderScreen(project, white, project.displays[0], false);
    REQUIRE(channelAt(blended, 31, 8, 0) < channelAt(blended, 16, 8, 0));
}

TEST_CASE("Bezier warp mesh interpolation differs from linear") {
    WarpMesh mesh;
    mesh.cols = 4;
    mesh.rows = 4;
    mesh.offsets.assign(16, Point2f{0.0f, 0.0f});
    mesh.offsets[5] = Point2f{0.2f, 0.1f}; // bend one control node
    mesh.bezier = false;
    StageProject project = makeDefaultProject();
    // Round-trip bezier flag through .rsm.
    StageProject saved = project;
    saved.slices.front().output.mesh = mesh;
    saved.slices.front().output.mesh.bezier = true;
    const std::string path = uniqueTempFile("bezier-mesh.rsm");
    REQUIRE(saveRsm(path, saved).ok);
    StageProject loaded;
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.slices.front().output.mesh.bezier == true);
    REQUIRE(loaded.slices.front().output.mesh.offsets[5].x == Catch::Approx(0.2f));
    fs::remove(path);
}

TEST_CASE("Subdivide warp mesh preserves nodes and inserts midpoints") {
    WarpMesh mesh;
    mesh.cols = 2;
    mesh.rows = 2;
    mesh.offsets = {
        Point2f{0.0f, 0.0f}, Point2f{1.0f, 0.0f},
        Point2f{0.0f, 2.0f}, Point2f{1.0f, 2.0f}};

    REQUIRE(subdivideWarpMesh(mesh, 32));
    REQUIRE(mesh.cols == 3);
    REQUIRE(mesh.rows == 3);
    REQUIRE(mesh.offsets.size() == 9);
    auto at3 = [&](int c, int r) -> const Point2f& {
        return mesh.offsets[static_cast<size_t>(r) * mesh.cols + c];
    };
    // Original corners survive at the even grid indices.
    REQUIRE(at3(0, 0).x == Catch::Approx(0.0f));
    REQUIRE(at3(2, 0).x == Catch::Approx(1.0f));
    REQUIRE(at3(0, 2).y == Catch::Approx(2.0f));
    REQUIRE(at3(2, 2).x == Catch::Approx(1.0f));
    // Inserted edge midpoint is the average of its two neighbours.
    REQUIRE(at3(1, 0).x == Catch::Approx(0.5f));
    REQUIRE(at3(0, 1).y == Catch::Approx(1.0f));
    // Inserted centre is the bilinear average of all four corners.
    REQUIRE(at3(1, 1).x == Catch::Approx(0.5f));
    REQUIRE(at3(1, 1).y == Catch::Approx(1.0f));

    // A second pass grows 3x3 -> 5x5 and keeps the outer corners exact.
    REQUIRE(subdivideWarpMesh(mesh, 64));
    REQUIRE(mesh.cols == 5);
    REQUIRE(mesh.rows == 5);
    REQUIRE(mesh.offsets.size() == 25);
    const Point2f& corner = mesh.offsets[4 * 5 + 4];
    REQUIRE(corner.x == Catch::Approx(1.0f));
    REQUIRE(corner.y == Catch::Approx(2.0f));

    // An empty mesh starts from an identity 2x2 then subdivides to 3x3.
    WarpMesh empty;
    REQUIRE(subdivideWarpMesh(empty, 32));
    REQUIRE(empty.cols == 3);
    REQUIRE(empty.rows == 3);
    REQUIRE(empty.offsets.size() == 9);

    // A grid already at the cap cannot be subdivided further.
    WarpMesh capped;
    capped.cols = 32;
    capped.rows = 32;
    capped.offsets.assign(1024, Point2f{0.0f, 0.0f});
    REQUIRE_FALSE(subdivideWarpMesh(capped, 32));
}

TEST_CASE("Subdivide bakes a Bezier warp into a surface-preserving linear mesh") {
    WarpMesh mesh;
    mesh.cols = 4;
    mesh.rows = 4;
    mesh.offsets.assign(16, Point2f{0.0f, 0.0f});
    mesh.offsets[5] = Point2f{0.20f, 0.10f};
    mesh.offsets[10] = Point2f{-0.12f, 0.18f};
    mesh.bezier = true;

    constexpr int kSamples = 25;
    std::vector<Point2f> before(static_cast<size_t>(kSamples) * kSamples);
    for (int y = 0; y < kSamples; ++y) {
        for (int x = 0; x < kSamples; ++x) {
            const float u = static_cast<float>(x) / (kSamples - 1);
            const float v = static_cast<float>(y) / (kSamples - 1);
            before[static_cast<size_t>(y) * kSamples + x] = evaluateWarpOffset(mesh, u, v);
        }
    }

    REQUIRE(subdivideWarpMesh(mesh, 32));
    CHECK_FALSE(mesh.bezier);
    REQUIRE(mesh.cols == 7);
    REQUIRE(mesh.rows == 7);
    REQUIRE(mesh.offsets.size() == 49);

    float maxError = 0.0f;
    for (int y = 0; y < kSamples; ++y) {
        for (int x = 0; x < kSamples; ++x) {
            const float u = static_cast<float>(x) / (kSamples - 1);
            const float v = static_cast<float>(y) / (kSamples - 1);
            const Point2f after = evaluateWarpOffset(mesh, u, v);
            const Point2f& was = before[static_cast<size_t>(y) * kSamples + x];
            const float dx = after.x - was.x;
            const float dy = after.y - was.y;
            maxError = std::max(maxError, std::sqrt(dx * dx + dy * dy));
        }
    }
    // Six linear segments per original cubic patch keep the baked surface tight.
    INFO("Bezier bake max surface error = " << maxError);
    CHECK(maxError < 0.06f);
}

TEST_CASE("Warp mesh offset moves content together with the editor grid") {
    // The Output canvas draws grid node (u,v) at (u+off), so the offset is the forward
    // displacement of the content. The renderer must therefore sample the source at
    // (local-off): dragging a node to the right has to move the image to the right,
    // never opposite to the handle the user is holding.
    StageProject project = makeDefaultProject();
    normalizeProject(project);
    project.displays.clear();
    ScreenDef screen;
    screen.id = project.nextId++;
    screen.name = "S";
    screen.width = 64;
    screen.height = 64;
    project.displays.push_back(screen);
    project.slices.clear();
    SliceDef slice;
    slice.id = project.nextId++;
    slice.screenId = screen.id;
    slice.output.mesh.cols = 2;
    slice.output.mesh.rows = 2;
    slice.output.mesh.offsets = {Point2f{0.1f, 0.0f}, Point2f{0.1f, 0.0f},
                                 Point2f{0.1f, 0.0f}, Point2f{0.1f, 0.0f}};
    project.slices.push_back(slice);

    // White 16x16 block centred on the Stage at (0.5, 0.5), black elsewhere.
    Image stage;
    stage.allocate(64, 64, 0, 0, 0);
    for (int y = 24; y < 40; ++y)
        for (int x = 24; x < 40; ++x) {
            uint8_t* p = &stage.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
            p[0] = 255;
            p[1] = 255;
            p[2] = 255;
            p[3] = 255;
        }

    StageCompositor compositor;
    Image out = compositor.renderScreen(project, stage, screen, false);
    double sumX = 0.0;
    int count = 0;
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x)
            if (channelAt(out, x, y, 0) > 128) {
                sumX += x;
                ++count;
            }
    REQUIRE(count > 100);
    const double centroid = (sumX / count + 0.5) / out.width;
    INFO("warped centroid u = " << centroid);
    CHECK(centroid == Catch::Approx(0.6).margin(0.04));
}

TEST_CASE("Stage base input (Rona default / Test Card) stretches to Stage canvas") {
    StageProject project = makeDefaultProject();
    normalizeProject(project);
    StageDef* stage = activeStage(project);
    stage->canvasWidth = 64;
    stage->canvasHeight = 32;
    SourceRuntime runtime;
    runtime.configure(project);
    StageCompositor compositor;
    Image base;
    base.allocate(16, 32, 240, 30, 30); // portrait/narrow base; Stage is 64x32 (2:1)
    Image out = compositor.renderStage(project, runtime, &base);
    REQUIRE(out.width == 64);
    REQUIRE(out.height == 32);
    // Stretched to fill the whole Stage canvas including top-right corner.
    REQUIRE(channelAt(out, 63, 0, 0) > 200);
    REQUIRE(channelAt(out, 63, 31, 0) > 200);

    project.useTestCard = true;
    project.useRonaDefault = false;
    normalizeProject(project);
    StageProject loaded;
    const std::string path = uniqueTempFile("base-flags.rsm");
    REQUIRE(saveRsm(path, project).ok);
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.useTestCard == true);
    REQUIRE(loaded.useRonaDefault == false);
    fs::remove(path);
}

TEST_CASE("Input tab selects Stage regions per screen and Output tab maps perspective") {
    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    stageDef->canvasWidth = 64;
    stageDef->canvasHeight = 32;

    ScreenDef d1;
    d1.id = project.displays.front().id;
    d1.name = "D1";
    d1.width = 32;
    d1.height = 16;
    ScreenDef d2;
    d2.id = project.nextId++;
    d2.name = "D2";
    d2.outputType = ScreenOutputType::Virtual;
    d2.index = 1;
    d2.width = 32;
    d2.height = 16;
    project.displays = {d1, d2};

    project.slices.clear();
    SliceDef left;
    left.id = project.nextId++;
    left.screenId = d1.id;
    left.input.mode = RegionMode::Rect;
    left.input.region = RectF{0.0f, 0.0f, 0.5f, 1.0f};
    SliceDef right = left;
    right.id = project.nextId++;
    right.screenId = d2.id;
    right.input.region = RectF{0.5f, 0.0f, 0.5f, 1.0f};
    project.slices = {left, right};

    Image stage;
    stage.allocate(64, 32, 0, 0, 0);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            uint8_t* p = &stage.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
            if (x < 32) {
                p[0] = 255;
            } else {
                p[2] = 255;
            }
            p[3] = 255;
        }

    StageCompositor compositor;
    Image out1 = compositor.renderScreen(project, stage, d1, false);
    Image out2 = compositor.renderScreen(project, stage, d2, false);
    REQUIRE(out1.width == 32);
    REQUIRE(out1.height == 16);
    REQUIRE(channelAt(out1, 16, 8, 0) > 200);
    REQUIRE(channelAt(out1, 16, 8, 2) < 20);
    REQUIRE(channelAt(out2, 16, 8, 2) > 200);
    REQUIRE(channelAt(out2, 16, 8, 0) < 20);

    // Output Transformation: keystone perspective + calibration overlay vs clean.
    project.slices.clear();
    project.displays = {d1};
    SliceDef slice;
    slice.id = project.nextId++;
    slice.screenId = d1.id;
    slice.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    slice.output.perspective = {Point2f{0.25f, 0.0f}, Point2f{0.75f, 0.0f},
                                Point2f{0.85f, 1.0f}, Point2f{0.15f, 1.0f}};
    project.slices.push_back(slice);
    Image canvas = solidFrame(64, 32, 240, 240, 240);
    Image clean = compositor.renderScreen(project, canvas, d1, false);
    Image calibrated = compositor.renderScreen(project, canvas, d1, true);
    REQUIRE(channelAt(clean, 16, 8, 0) > 180);
    REQUIRE(channelAt(clean, 0, 0, 0) < 20); // outside keystone
    REQUIRE(calibrated.rgba != clean.rgba);

    // Input mask cuts a shape inside the slice; invert flips the visible side.
    slice.output.perspective = {Point2f{0, 0}, Point2f{1, 0}, Point2f{1, 1}, Point2f{0, 1}};
    slice.input.mask = makeMaskPreset("circle");
    project.slices = {slice};
    stageDef = activeStage(project);
    stageDef->canvasWidth = 64;
    stageDef->canvasHeight = 32;
    Image circle = compositor.renderScreen(project, canvas, d1, false);
    REQUIRE(channelAt(circle, 16, 8, 0) > 180);
    REQUIRE(channelAt(circle, 0, 0, 0) < 20);
    slice.input.mask.invert = true;
    project.slices = {slice};
    Image inverted = compositor.renderScreen(project, canvas, d1, false);
    REQUIRE(channelAt(inverted, 16, 8, 0) < 20);
    REQUIRE(channelAt(inverted, 0, 0, 0) > 180);
}

TEST_CASE("Output tab masks edge blend flips color correction and screen adjustments work") {
    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    stageDef->canvasWidth = 64;
    stageDef->canvasHeight = 32;
    project.displays.clear();
    ScreenDef screen;
    screen.id = project.nextId++;
    screen.name = "S";
    screen.width = 32;
    screen.height = 16;
    project.displays.push_back(screen);
    project.slices.clear();
    SliceDef slice;
    slice.id = project.nextId++;
    slice.screenId = screen.id;
    project.slices.push_back(slice);
    Image white = solidFrame(64, 32, 240, 240, 240);
    StageCompositor compositor;

    // Edge blend dims the left edge vs center.
    slice.output.blend.left = 0.25f;
    project.slices = {slice};
    Image blended = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(blended, 0, 8, 0) < channelAt(blended, 16, 8, 0));
    slice.output.blend = EdgeBlend{};

    // Output mask cuts a diamond in screen space.
    slice.output.masks.push_back(makeMaskPreset("diamond"));
    project.slices = {slice};
    Image masked = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(masked, 16, 8, 0) > 180);
    REQUIRE(channelAt(masked, 0, 0, 0) < 20);
    slice.output.masks.clear();

    // Flip H swaps left/right content.
    Image split;
    split.allocate(64, 32, 0, 0, 0);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            uint8_t* p = &split.rgba[(static_cast<size_t>(y) * 64 + x) * 4];
            p[0] = 255;
            p[3] = 255;
            uint8_t* q = &split.rgba[(static_cast<size_t>(y) * 64 + x + 32) * 4];
            q[2] = 255;
            q[3] = 255;
        }
    slice.output.flipH = true;
    project.slices = {slice};
    Image flipped = compositor.renderScreen(project, split, screen, false);
    REQUIRE(channelAt(flipped, 4, 8, 2) > 200);
    REQUIRE(channelAt(flipped, 28, 8, 0) > 200);
    slice.output.flipH = false;

    // Per-slice color correction + screen brightness/contrast/RGB.
    slice.output.color.r = 0.5f;
    project.slices = {slice};
    Image tinted = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(tinted, 16, 8, 0) < channelAt(tinted, 16, 8, 2));
    slice.output.color = ColorCorrection{};
    screen.adjustments.brightness = 0.5f;
    screen.adjustments.g = 0.5f;
    project.displays = {screen};
    project.slices = {slice};
    Image dimmed = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(dimmed, 16, 8, 0) > channelAt(dimmed, 16, 8, 1));
}

TEST_CASE("test card and screen solo/bypass semantics") {
    Image card = makeTestCard(160, 90);
    REQUIRE(card.valid());
    REQUIRE(card.rgba[0] != card.rgba[(40 * 160 + 40) * 4]);

    StageProject project = makeDefaultProject();
    StageDef* stageDef = activeStage(project);
    stageDef->canvasWidth = 16;
    stageDef->canvasHeight = 16;
    project.displays.front().width = 16;
    project.displays.front().height = 16;
    project.slices.clear();
    SliceDef a;
    a.id = project.nextId++;
    a.screenId = project.displays.front().id;
    a.input.region = RectF{0, 0, 0.5f, 1};
    a.output.scaleX = 0.5f;
    a.output.x = -0.25f; // left half of screen
    SliceDef b = a;
    b.id = project.nextId++;
    b.input.region = RectF{0.5f, 0, 0.5f, 1};
    b.output.x = 0.25f; // right half of screen
    b.input.bypass = true;
    project.slices = {a, b};
    Image stage = solidFrame(16, 16, 200, 200, 200);
    StageCompositor compositor;
    Image out = compositor.renderScreen(project, stage, project.displays.front(), false);
    REQUIRE(channelAt(out, 4, 8, 0) > 180);
    REQUIRE(channelAt(out, 12, 8, 0) < 20); // bypassed slice leaves black

    b.input.bypass = false;
    b.input.solo = true;
    project.slices = {a, b};
    out = compositor.renderScreen(project, stage, project.displays.front(), false);
    REQUIRE(channelAt(out, 4, 8, 0) < 20);
    REQUIRE(channelAt(out, 12, 8, 0) > 180);
}

TEST_CASE("rona project stores and round-trips Stage Mapping reference") {
    rona::core::Composition comp = rona::core::Composition::create_default();
    comp.stage_mapping.projectPath = "stage/main-hall.rsm";
    comp.stage_mapping.advancedDisplay = true;
    comp.stage_mapping.autoConnect = false;

    const std::string projectPath = uniqueTempFile("stage-ref.rona");
    REQUIRE(rona::core::saveProject(projectPath, comp).ok);
    rona::core::Composition loaded;
    REQUIRE(rona::core::loadProject(projectPath, loaded).ok);
    REQUIRE(loaded.stage_mapping.projectPath == "stage/main-hall.rsm");
    REQUIRE(loaded.stage_mapping.advancedDisplay == true);
    REQUIRE(loaded.stage_mapping.autoConnect == false);

    // Use an absolute project path native to the host OS (Windows drive paths are not
    // absolute according to std::filesystem on POSIX, so a literal C:/ path only works on
    // Windows). The relative rsm reference must resolve next to the .rona directory.
    const fs::path hostProject = fs::temp_directory_path() / "shows" / "main.rona";
    const std::string resolved = resolveRsmPath(hostProject.string(), "stage/main-hall.rsm");
    REQUIRE(fs::path(resolved).is_absolute());
    REQUIRE(fs::path(resolved) ==
            (hostProject.parent_path() / "stage" / "main-hall.rsm").lexically_normal());
    REQUIRE(resolved.find("main-hall.rsm") != std::string::npos);
    fs::remove(projectPath);
}

TEST_CASE("projector stacking is an opt-in phase 2 stub with locked manual fine-tune") {
    StageProject project = makeDefaultProject();
    project.projectorStacking.locked = true;
    const StackingResult autoResult = autoAlignProjectorStack(project, 1000);
    REQUIRE_FALSE(autoResult.implemented);
    REQUIRE_FALSE(autoResult.applied);

    ProjectorFineTune tune;
    tune.displayId = project.displays.front().id;
    tune.offsetX = 0.05f;
    REQUIRE_FALSE(applyManualFineTune(project, tune));
    project.projectorStacking.locked = false;
    REQUIRE(applyManualFineTune(project, tune));
    REQUIRE(storedFineTune(project, tune.displayId).offsetX == Catch::Approx(0.05f));
    project.projectorStacking.locked = true;
    REQUIRE_FALSE(applyManualFineTune(project, ProjectorFineTune{}));

    const std::string path = uniqueTempFile("stacking.rsm");
    REQUIRE(saveRsm(path, project).ok);
    StageProject loaded;
    REQUIRE(loadRsm(path, loaded).ok);
    REQUIRE(loaded.projectorStacking.locked == true);
    REQUIRE(storedFineTune(loaded, tune.displayId).offsetX == Catch::Approx(0.05f));
    fs::remove(path);
}

TEST_CASE("Stage layer opacity blends over the Stage background") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    stage->canvasWidth = 8;
    stage->canvasHeight = 8;
    stage->background = Rgba{0, 0, 255, 255};
    SourceDef src;
    src.id = project.nextId++;
    src.name = "Red";
    src.kind = SourceKind::TestPattern;
    project.sources.push_back(src);
    LayerDef layer;
    layer.id = project.nextId++;
    layer.name = "Half Red";
    layer.sourceId = src.id;
    layer.dest = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    layer.opacity = 0.5f;
    layer.blend = BlendMode::Normal;
    stage->layers = {layer};
    SourceRuntime runtime;
    runtime.configure(project);
    runtime.ingestFrame(src.id, solidFrame(4, 4, 200, 0, 0), 1000);
    StageCompositor compositor;
    Image out = compositor.renderStage(project, runtime);
    REQUIRE(out.width == 8);
    const int r = channelAt(out, 4, 4, 0);
    const int b = channelAt(out, 4, 4, 2);
    REQUIRE(r > 70);
    REQUIRE(r < 130);
    REQUIRE(b > 100);
}

TEST_CASE("Input useStageLayer routes from an isolated Stage layer") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    stage->canvasWidth = 8;
    stage->canvasHeight = 8;
    stage->background = Rgba{0, 0, 0, 255};
    project.displays.front().width = 8;
    project.displays.front().height = 8;
    SourceDef redSrc;
    redSrc.id = project.nextId++;
    redSrc.name = "Red";
    redSrc.kind = SourceKind::TestPattern;
    SourceDef greenSrc = redSrc;
    greenSrc.id = project.nextId++;
    greenSrc.name = "Green";
    project.sources = {redSrc, greenSrc};
    LayerDef bottom;
    bottom.id = project.nextId++;
    bottom.name = "Bottom Red";
    bottom.sourceId = redSrc.id;
    bottom.dest = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    LayerDef top = bottom;
    top.id = project.nextId++;
    top.name = "Top Green";
    top.sourceId = greenSrc.id;
    top.zOrder = 1;
    stage->layers = {bottom, top};
    SourceRuntime runtime;
    runtime.configure(project);
    runtime.ingestFrame(redSrc.id, solidFrame(8, 8, 220, 0, 0), 1000);
    runtime.ingestFrame(greenSrc.id, solidFrame(8, 8, 0, 220, 0), 1000);
    StageCompositor compositor;
    Image stageRaster = compositor.renderStage(project, runtime);
    REQUIRE(channelAt(stageRaster, 4, 4, 1) > 190);
    REQUIRE(channelAt(stageRaster, 4, 4, 0) < 30);

    SliceDef slice;
    slice.id = project.nextId++;
    slice.screenId = project.displays.front().id;
    slice.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    slice.input.useStageLayer = true;
    slice.input.stageLayerId = bottom.id;
    project.slices = {slice};

    std::map<uint64_t, Image> layers;
    layers[bottom.id] = compositor.renderStageLayer(project, runtime, bottom.id);
    Image routed = compositor.renderScreen(project, stageRaster, project.displays.front(), false,
                                            &layers);
    REQUIRE(channelAt(routed, 4, 4, 0) > 190);
    REQUIRE(channelAt(routed, 4, 4, 1) < 30);

    // Without the isolated raster map the slice falls back to the composed Stage raster.
    Image fallback = compositor.renderScreen(project, stageRaster, project.displays.front(), false);
    REQUIRE(channelAt(fallback, 4, 4, 1) > 190);
}

TEST_CASE("Screen opacity zero blacks out output regardless of contrast") {
    StageProject project = makeDefaultProject();
    activeStage(project)->canvasWidth = 4;
    activeStage(project)->canvasHeight = 4;
    ScreenDef& screen = project.displays.front();
    screen.width = 4;
    screen.height = 4;
    screen.adjustments.opacity = 0.0f;
    screen.adjustments.contrast = 0.5f;
    SliceDef& slice = project.slices.front();
    slice.screenId = screen.id;
    slice.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    StageCompositor compositor;
    Image white = solidFrame(4, 4, 250, 250, 250);
    Image out = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(out, 2, 2, 0) == 0);
    REQUIRE(channelAt(out, 2, 2, 1) == 0);
    REQUIRE(channelAt(out, 2, 2, 2) == 0);
}

TEST_CASE("SourceRuntime reconnects late-started shared-memory senders") {
    const std::string channel = "Local\\RonaStageMapping_Late_Test";
    StageProject project = makeDefaultProject();
    SourceDef src;
    src.id = project.nextId++;
    src.name = "Late Rona";
    src.kind = SourceKind::RonaOutput;
    src.locator = "shm:" + channel;
    src.fallback = FallbackPolicy::Black;
    project.sources = {src};
    SourceRuntime runtime;
    runtime.configure(project);
    runtime.poll(1000);
    REQUIRE(runtime.state(src.id)->status == SourceStatus::Disconnected);

    SharedFrameWriter writer;
    REQUIRE(writer.open(channel, 8, 8));
    REQUIRE(writer.publish(solidFrame(8, 8, 10, 20, 30), 2000));
    runtime.poll(2000);
    REQUIRE(runtime.state(src.id)->status == SourceStatus::Live);
    const Image* frame = runtime.effectiveFrame(src.id);
    REQUIRE(frame != nullptr);
    REQUIRE(frame->width == 8);
    writer.close();
}

TEST_CASE("Normalize clears stale useStageLayer references after layer deletion") {
    StageProject project = makeDefaultProject();
    project.slices.front().input.useStageLayer = true;
    project.slices.front().input.stageLayerId = 99999;
    normalizeProject(project);
    REQUIRE_FALSE(project.slices.front().input.useStageLayer);
    REQUIRE(project.slices.front().input.stageLayerId == 0);
    REQUIRE(validateProject(project).empty());
}

TEST_CASE("Input polygon mode maps triangles and rejects pixels outside the polygon") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    stage->canvasWidth = 8;
    stage->canvasHeight = 8;
    ScreenDef& screen = project.displays.front();
    screen.width = 16;
    screen.height = 16;
    SliceDef& slice = project.slices.front();
    slice.screenId = screen.id;
    slice.input.mode = RegionMode::Polygon;
    slice.input.polygon = {Point2f{0.0f, 0.0f}, Point2f{1.0f, 0.0f}, Point2f{0.0f, 1.0f}};
    StageCompositor compositor;
    Image white = solidFrame(16, 16, 240, 240, 240);
    Image out = compositor.renderScreen(project, white, screen, false);
    REQUIRE(out.width == 16);
    REQUIRE(channelAt(out, 2, 2, 0) > 180);
    REQUIRE(channelAt(out, 10, 6, 0) < 30);
    REQUIRE(channelAt(out, 6, 10, 0) < 30);
}

TEST_CASE("Bypassed solo slice does not hide normal slices") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    stage->canvasWidth = 8;
    stage->canvasHeight = 8;
    ScreenDef& screen = project.displays.front();
    screen.width = 8;
    screen.height = 8;
    project.slices.clear();
    SliceDef normal;
    normal.id = project.nextId++;
    normal.screenId = screen.id;
    normal.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    SliceDef solo = normal;
    solo.id = project.nextId++;
    solo.input.solo = true;
    solo.input.bypass = true;
    project.slices = {normal, solo};
    StageCompositor compositor;
    Image white = solidFrame(8, 8, 240, 240, 240);
    Image out = compositor.renderScreen(project, white, screen, false);
    REQUIRE(channelAt(out, 4, 4, 0) > 180);
}

TEST_CASE("Screen patching keeps Virtual naming and clears released primary flags") {
    StageProject project = makeDefaultProject();
    ScreenDef second;
    second.id = project.nextId++;
    second.name = "Screen 2";
    second.outputType = ScreenOutputType::Display;
    second.primary = true;
    second.index = 1;
    project.displays.push_back(second);
    DisplayDef monitor;
    monitor.name = "Display 2";
    monitor.index = 1;
    monitor.width = 1280;
    monitor.height = 720;
    monitor.primary = false;
    REQUIRE(patchScreenDisplay(project, project.displays[0].id, monitor));
    REQUIRE(project.displays[1].outputType == ScreenOutputType::Virtual);
    REQUIRE(project.displays[1].primary == false);
    REQUIRE(project.displays[1].outputName == project.displays[1].name);
    REQUIRE(patchScreenStream(project, project.displays[0].id, ScreenOutputType::Virtual,
                              "ignored-name"));
    REQUIRE(project.displays[0].outputName == project.displays[0].name);
}

TEST_CASE("Pattern diagnostic still draws alignment chart when Stage raster is empty") {
    StageProject project = makeDefaultProject();
    activeStage(project)->canvasWidth = 32;
    activeStage(project)->canvasHeight = 32;
    ScreenDef& screen = project.displays.front();
    screen.width = 32;
    screen.height = 32;
    StageCompositor compositor;
    Image empty;
    Image out = compositor.renderScreen(project, empty, screen, false, nullptr,
                                        TestPatternMode::Pattern);
    REQUIRE(out.valid());
    REQUIRE(channelAt(out, 16, 16, 0) > 200);
}

TEST_CASE("GPU geometry helpers match the compositor mapping math") {
    std::array<Point2f, 4> quad{Point2f{0.02f, 0.03f}, Point2f{0.97f, 0.01f},
                                Point2f{0.99f, 0.98f}, Point2f{0.05f, 0.96f}};
    const auto h = computeHomographyForQuad(quad);
    const std::array<Point2f, 4> src{Point2f{0.0f, 0.0f}, Point2f{1.0f, 0.0f},
                                     Point2f{1.0f, 1.0f}, Point2f{0.0f, 1.0f}};
    for (size_t i = 0; i < 4; ++i) {
        const Point2f p = applyHomography3x3(h, src[i].x, src[i].y);
        REQUIRE(p.x == Catch::Approx(quad[i].x).margin(1e-4f));
        REQUIRE(p.y == Catch::Approx(quad[i].y).margin(1e-4f));
    }
    const auto inv = invertHomography3x3(h);
    for (const Point2f& sp : {Point2f{0.2f, 0.7f}, Point2f{0.8f, 0.3f}, Point2f{0.5f, 0.5f}}) {
        const Point2f fwd = applyHomography3x3(h, sp.x, sp.y);
        const Point2f back = applyHomography3x3(inv, fwd.x, fwd.y);
        REQUIRE(back.x == Catch::Approx(sp.x).margin(1e-4f));
        REQUIRE(back.y == Catch::Approx(sp.y).margin(1e-4f));
    }
    // Masks: bezier flattening expands the polygon and visibility matches point-in-polygon.
    MaskDef circle = makeMaskPreset("circle");
    circle.enabled = true;
    circle.bezier = true;
    const std::vector<Point2f> flat = flattenMaskPolygon(circle);
    REQUIRE(flat.size() > circle.points.size());
    REQUIRE(maskVisibleAt(circle, 0.5f, 0.5f));
    REQUIRE_FALSE(maskVisibleAt(circle, 0.01f, 0.01f));
    MaskDef inverted = circle;
    inverted.invert = true;
    REQUIRE(maskVisibleAt(inverted, 0.01f, 0.01f));
    const std::vector<Point2f> square{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    REQUIRE(pointInsidePolygon(square, 0.5f, 0.5f));
    REQUIRE_FALSE(pointInsidePolygon(square, 1.5f, 0.5f));
    // Warp mesh LUT sampling (bilinear 2x2 node offsets).
    WarpMesh mesh;
    mesh.cols = 2;
    mesh.rows = 2;
    mesh.offsets = {Point2f{0.0f, 0.0f}, Point2f{0.1f, 0.0f}, Point2f{0.0f, 0.2f},
                    Point2f{0.05f, 0.03f}};
    REQUIRE(evaluateWarpOffset(mesh, 0.0f, 0.0f).x == Catch::Approx(0.0f));
    REQUIRE(evaluateWarpOffset(mesh, 1.0f, 0.0f).x == Catch::Approx(0.1f));
    REQUIRE(evaluateWarpOffset(mesh, 0.0f, 1.0f).y == Catch::Approx(0.2f));
    const Point2f mid = evaluateWarpOffset(mesh, 0.5f, 0.5f);
    REQUIRE(mid.x == Catch::Approx((0.0f + 0.1f + 0.0f + 0.05f) * 0.25f).margin(1e-5f));
    REQUIRE(mid.y == Catch::Approx((0.0f + 0.0f + 0.2f + 0.03f) * 0.25f).margin(1e-5f));
}

TEST_CASE("SourceRuntime frameRevision is monotonic across clears and reconnects") {
    StageProject project = makeDefaultProject();
    SourceDef def;
    def.id = project.nextId++;
    def.name = "Reconnect";
    def.kind = SourceKind::Media;
    def.locator = "reconnect";
    project.sources.push_back(def);

    SourceRuntime runtime;
    runtime.configure(project);
    Image frame;
    frame.allocate(8, 8);
    runtime.ingestFrame(def.id, frame, 100);
    const SourceState* state = runtime.state(def.id);
    REQUIRE(state != nullptr);
    REQUIRE(state->frameRevision == 1);
    runtime.ingestFrame(def.id, frame, 200);
    // touchSource updates liveness only; it must not claim a new frame revision.
    runtime.touchSource(def.id, 250);
    state = runtime.state(def.id);
    REQUIRE(state->frameRevision == 2);
    // Clearing resets publisher sequence numbers but frameRevision keeps increasing.
    runtime.clearFrame(def.id);
    runtime.ingestFrame(def.id, frame, 300);
    state = runtime.state(def.id);
    REQUIRE(state->sequence == 1); // sequence restarted from the cleared frame
    REQUIRE(state->frameRevision == 3);
}

TEST_CASE("Display Stage transform keeps native resolution vs larger or smaller Stage and round-trips") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    REQUIRE(stage != nullptr);
    ScreenDef& screen = project.displays.front();
    screen.width = 1920;
    screen.height = 1080;

    // Larger Stage (3840x1080): native 1920x1080 Display occupies 50% width x 100% height.
    const RectF prevRect = screenStageRect(screen, *stage);
    stage->canvasWidth = 3840;
    stage->canvasHeight = 1080;
    const RectF halfRect = screenStageRect(screen, *stage);
    REQUIRE(halfRect.w == Catch::Approx(0.5f));
    REQUIRE(halfRect.h == Catch::Approx(1.0f));
    syncScreenSlicesToStageTransform(project, screen.id, prevRect, screen.stageRotationDeg);
    REQUIRE(project.slices.front().input.region.w == Catch::Approx(0.5f));
    REQUIRE(project.slices.front().input.region.h == Catch::Approx(1.0f));

    // Smaller Stage (1280x720): native 1920x1080 Display is 1.5x larger than Stage.
    stage->canvasWidth = 1280;
    stage->canvasHeight = 720;
    const RectF overflowRect = screenStageRect(screen, *stage);
    REQUIRE(overflowRect.w == Catch::Approx(1.5f));
    REQUIRE(overflowRect.h == Catch::Approx(1.5f));

    // Display transform on Stage round-trips through .rsm JSON.
    screen.stageX = 240.0f;
    screen.stageY = -60.0f;
    screen.stageScaleX = 0.75f;
    screen.stageScaleY = 0.80f;
    screen.stageRotationDeg = 15.0f;
    StageProject loaded;
    REQUIRE(projectFromJson(projectToJson(project), loaded));
    REQUIRE(loaded.displays.front().stageX == Catch::Approx(240.0f));
    REQUIRE(loaded.displays.front().stageY == Catch::Approx(-60.0f));
    REQUIRE(loaded.displays.front().stageScaleX == Catch::Approx(0.75f));
    REQUIRE(loaded.displays.front().stageScaleY == Catch::Approx(0.80f));
    REQUIRE(loaded.displays.front().stageRotationDeg == Catch::Approx(15.0f));
}

TEST_CASE("detectDisplayOverlaps suggests and applies Edge Blending when 2 displays overlap") {
    StageProject project = makeDefaultProject();
    StageDef* stage = activeStage(project);
    REQUIRE(stage != nullptr);
    stage->canvasWidth = 3648; // two 1920x1080 displays with a 192 px (10%) overlap
    stage->canvasHeight = 1080;

    ScreenDef& left = project.displays.front();
    left.width = 1920;
    left.height = 1080;
    left.stageX = 0.0f;
    left.stageY = 0.0f;
    matchScreenSlicesToDisplay(project, left.id);

    ScreenDef right;
    right.id = project.nextId++;
    right.name = "Screen 2";
    right.outputType = ScreenOutputType::Virtual;
    right.outputName = right.name;
    right.width = 1920;
    right.height = 1080;
    right.stageX = 1728.0f; // 1920 - 192 = 1728 -> 192 px overlap
    right.stageY = 0.0f;
    project.displays.push_back(right);
    matchScreenSlicesToDisplay(project, right.id);

    auto overlaps = detectDisplayOverlaps(project);
    REQUIRE(overlaps.size() == 1);
    REQUIRE_FALSE(overlaps[0].fullStack);
    REQUIRE(overlaps[0].horizontal == true);
    REQUIRE(overlaps[0].overlapWidthPx == Catch::Approx(192.0f).margin(0.5f));
    REQUIRE(overlaps[0].recommendedFractionA == Catch::Approx(0.10f).margin(1e-3f));
    REQUIRE(overlaps[0].recommendedFractionB == Catch::Approx(0.10f).margin(1e-3f));
    REQUIRE_FALSE(overlaps[0].blendConfigured);

    // One-click applyRecommendedEdgeBlend enables autoOverlap on both displays' slices.
    REQUIRE(applyRecommendedEdgeBlend(project));
    overlaps = detectDisplayOverlaps(project);
    REQUIRE(overlaps.size() == 1);
    REQUIRE(overlaps[0].blendConfigured == true);

    // Moving Screen 2 completely clear of Screen 1 removes the overlap suggestion.
    project.displays[1].stageX = 1920.0f;
    REQUIRE(detectDisplayOverlaps(project).empty());
}
