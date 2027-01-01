#include "stage_mapping/project.h"
#include "stage_mapping/defaults.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace rona::stage {
namespace {

using json = nlohmann::json;
namespace d = rona::stage::defaults;

template <typename T>
T valueOr(const json& j, const char* key, T fallback) {
    if (!j.is_object()) return fallback;
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) return fallback;
    try {
        return it->get<T>();
    } catch (...) {
        return fallback;
    }
}

float clampf(float v, float lo, float hi) {
    if (!std::isfinite(v)) return lo;
    return std::clamp(v, lo, hi);
}

int clampi(int v, int lo, int hi) { return std::clamp(v, lo, hi); }

float readNumber(const json& item, float fallback) {
    try {
        return item.get<float>();
    } catch (...) {
        return fallback;
    }
}

json pointToJson(const Point2f& p) { return json::array({p.x, p.y}); }

Point2f pointFromJson(const json& j, Point2f fallback) {
    if (!j.is_array() || j.size() < 2) return fallback;
    return Point2f{readNumber(j[0], fallback.x), readNumber(j[1], fallback.y)};
}

json pointsToJson(const std::vector<Point2f>& points) {
    json arr = json::array();
    for (const Point2f& p : points) arr.push_back(pointToJson(p));
    return arr;
}

std::vector<Point2f> pointsFromJson(const json& j) {
    std::vector<Point2f> out;
    if (!j.is_array()) return out;
    for (const json& item : j) {
        if (item.is_array() && item.size() >= 2)
            out.push_back(pointFromJson(item, {0.0f, 0.0f}));
    }
    return out;
}

json rectToJson(const RectF& r) {
    return json{{"x", r.x}, {"y", r.y}, {"w", r.w}, {"h", r.h}};
}

RectF rectFromJson(const json& j, RectF fallback) {
    if (!j.is_object()) return fallback;
    return RectF{valueOr<float>(j, "x", fallback.x), valueOr<float>(j, "y", fallback.y),
                 valueOr<float>(j, "w", fallback.w), valueOr<float>(j, "h", fallback.h)};
}

json maskToJson(const MaskDef& m) {
    return json{{"enabled", m.enabled},
                {"invert", m.invert},
                {"bezier", m.bezier},
                {"points", pointsToJson(m.points)}};
}

MaskDef maskFromJson(const json& j) {
    MaskDef m;
    if (!j.is_object()) return m;
    m.enabled = valueOr<bool>(j, "enabled", false);
    m.invert = valueOr<bool>(j, "invert", false);
    m.bezier = valueOr<bool>(j, "bezier", false);
    if (j.contains("points")) m.points = pointsFromJson(j["points"]);
    return m;
}

json sourceToJson(const SourceDef& s) {
    return json{{"id", s.id},
                {"name", s.name},
                {"kind", sourceKindToString(s.kind)},
                {"locator", s.locator},
                {"fallback", fallbackToString(s.fallback)},
                {"staleTimeoutMs", s.staleTimeoutMs},
                {"enabled", s.enabled}};
}

SourceDef sourceFromJson(const json& j) {
    SourceDef s;
    s.id = valueOr<uint64_t>(j, "id", 0);
    s.name = valueOr<std::string>(j, "name", "Source");
    s.kind = sourceKindFromString(valueOr<std::string>(j, "kind", "test_pattern"));
    s.locator = valueOr<std::string>(j, "locator", "");
    s.fallback = fallbackFromString(valueOr<std::string>(j, "fallback", "hold_last_frame"));
    s.staleTimeoutMs = valueOr<int>(j, "staleTimeoutMs", d::kStaleTimeoutMs);
    s.enabled = valueOr<bool>(j, "enabled", true);
    return s;
}

json layerToJson(const LayerDef& l);
LayerDef layerFromJson(const json& j);

json stageToJson(const StageDef& stage) {
    json layers = json::array();
    for (const LayerDef& l : stage.layers) layers.push_back(layerToJson(l));
    return json{{"id", stage.id},
                {"name", stage.name},
                {"width", stage.canvasWidth},
                {"height", stage.canvasHeight},
                {"background", json::array({stage.background.r, stage.background.g,
                                            stage.background.b, stage.background.a})},
                {"layers", layers}};
}

StageDef stageFromJson(const json& j) {
    StageDef stage;
    if (!j.is_object()) return stage;
    stage.id = valueOr<uint64_t>(j, "id", 0);
    stage.name = valueOr<std::string>(j, "name", "Stage");
    stage.canvasWidth = valueOr<int>(j, "width", d::kCanvasWidth);
    stage.canvasHeight = valueOr<int>(j, "height", d::kCanvasHeight);
    if (j.contains("background") && j["background"].is_array() && j["background"].size() >= 4) {
        stage.background.r = static_cast<uint8_t>(
            clampi(readNumber(j["background"][0], 0), 0, 255));
        stage.background.g = static_cast<uint8_t>(
            clampi(readNumber(j["background"][1], 0), 0, 255));
        stage.background.b = static_cast<uint8_t>(
            clampi(readNumber(j["background"][2], 0), 0, 255));
        stage.background.a = static_cast<uint8_t>(
            clampi(readNumber(j["background"][3], 255), 0, 255));
    }
    if (j.contains("layers") && j["layers"].is_array())
        for (const json& item : j["layers"]) stage.layers.push_back(layerFromJson(item));
    return stage;
}

json layerToJson(const LayerDef& l) {
    return json{{"id", l.id},
                {"name", l.name},
                {"sourceId", l.sourceId},
                {"zOrder", l.zOrder},
                {"opacity", l.opacity},
                {"blend", blendToString(l.blend)},
                {"dest", rectToJson(l.dest)},
                {"rotationDeg", l.rotationDeg},
                {"crop",
                 {{"left", l.crop.left},
                  {"right", l.crop.right},
                  {"top", l.crop.top},
                  {"bottom", l.crop.bottom}}},
                {"flipH", l.flipH},
                {"flipV", l.flipV},
                {"visible", l.visible}};
}

LayerDef layerFromJson(const json& j) {
    LayerDef l;
    l.id = valueOr<uint64_t>(j, "id", 0);
    l.name = valueOr<std::string>(j, "name", "Layer");
    l.sourceId = valueOr<uint64_t>(j, "sourceId", 0);
    l.zOrder = valueOr<int>(j, "zOrder", 0);
    l.opacity = valueOr<float>(j, "opacity", 1.0f);
    l.blend = blendFromString(valueOr<std::string>(j, "blend", "normal"));
    l.dest = rectFromJson(j.contains("dest") ? j["dest"] : json(), l.dest);
    l.rotationDeg = valueOr<float>(j, "rotationDeg", 0.0f);
    if (j.contains("crop") && j["crop"].is_object()) {
        const json& crop = j["crop"];
        l.crop.left = valueOr<float>(crop, "left", 0.0f);
        l.crop.right = valueOr<float>(crop, "right", 0.0f);
        l.crop.top = valueOr<float>(crop, "top", 0.0f);
        l.crop.bottom = valueOr<float>(crop, "bottom", 0.0f);
    }
    l.flipH = valueOr<bool>(j, "flipH", false);
    l.flipV = valueOr<bool>(j, "flipV", false);
    l.visible = valueOr<bool>(j, "visible", true);
    return l;
}

json warpToJson(const WarpMesh& m) {
    return json{{"cols", m.cols},
                {"rows", m.rows},
                {"offsets", pointsToJson(m.offsets)},
                {"bezier", m.bezier}};
}

WarpMesh warpFromJson(const json& j) {
    WarpMesh m;
    if (!j.is_object()) return m;
    m.cols = valueOr<int>(j, "cols", 0);
    m.rows = valueOr<int>(j, "rows", 0);
    if (j.contains("offsets")) m.offsets = pointsFromJson(j["offsets"]);
    m.bezier = valueOr<bool>(j, "bezier", false);
    return m;
}

json blendToJson(const EdgeBlend& b) {
    return json{{"left", b.left},         {"right", b.right},         {"top", b.top},
                {"bottom", b.bottom},     {"gamma", b.gamma},         {"power", b.power},
                {"luminance", b.luminance}, {"autoOverlap", b.autoOverlap}};
}

EdgeBlend blendFromJson(const json& j) {
    EdgeBlend b;
    if (!j.is_object()) return b;
    b.left = valueOr<float>(j, "left", 0.0f);
    b.right = valueOr<float>(j, "right", 0.0f);
    b.top = valueOr<float>(j, "top", 0.0f);
    b.bottom = valueOr<float>(j, "bottom", 0.0f);
    b.gamma = valueOr<float>(j, "gamma", d::kDefaultBlendGamma);
    b.power = valueOr<float>(j, "power", d::kEdgeBlendPowerDefault);
    b.luminance = valueOr<float>(j, "luminance", d::kEdgeBlendLuminanceDefault);
    b.autoOverlap = valueOr<bool>(j, "autoOverlap", false);
    return b;
}

json colorToJson(const ColorCorrection& c) {
    return json{{"brightness", c.brightness}, {"contrast", c.contrast}, {"r", c.r},
                {"g", c.g}, {"b", c.b}};
}

ColorCorrection colorFromJson(const json& j) {
    ColorCorrection c;
    if (!j.is_object()) return c;
    c.brightness = valueOr<float>(j, "brightness", 1.0f);
    c.contrast = valueOr<float>(j, "contrast", 1.0f);
    c.r = valueOr<float>(j, "r", 1.0f);
    c.g = valueOr<float>(j, "g", 1.0f);
    c.b = valueOr<float>(j, "b", 1.0f);
    return c;
}

json inputToJson(const InputSelection& in) {
    json polygon = pointsToJson(in.polygon);
    return json{{"mode", regionModeToString(in.mode)},
                {"region", rectToJson(in.region)},
                {"polygon", polygon},
                {"rotationDeg", in.rotationDeg},
                {"mask", maskToJson(in.mask)},
                {"useStageLayer", in.useStageLayer},
                {"stageLayerId", in.stageLayerId},
                {"bypass", in.bypass},
                {"solo", in.solo}};
}

InputSelection inputFromJson(const json& j) {
    InputSelection in;
    if (!j.is_object()) return in;
    in.mode = regionModeFromString(valueOr<std::string>(j, "mode", "rect"));
    if (j.contains("region")) in.region = rectFromJson(j["region"], in.region);
    if (j.contains("polygon")) in.polygon = pointsFromJson(j["polygon"]);
    in.rotationDeg = valueOr<float>(j, "rotationDeg", 0.0f);
    if (j.contains("mask")) in.mask = maskFromJson(j["mask"]);
    in.useStageLayer = valueOr<bool>(j, "useStageLayer", false);
    in.stageLayerId = valueOr<uint64_t>(j, "stageLayerId", 0);
    in.bypass = valueOr<bool>(j, "bypass", false);
    in.solo = valueOr<bool>(j, "solo", false);
    return in;
}

json outputToJson(const OutputTransform& out) {
    json perspective = json::array();
    for (const Point2f& p : out.perspective) perspective.push_back(pointToJson(p));
    json masks = json::array();
    for (const MaskDef& m : out.masks) masks.push_back(maskToJson(m));
    return json{{"x", out.x},
                {"y", out.y},
                {"scaleX", out.scaleX},
                {"scaleY", out.scaleY},
                {"rotationDeg", out.rotationDeg},
                {"perspective", perspective},
                {"mesh", warpToJson(out.mesh)},
                {"masks", masks},
                {"flipH", out.flipH},
                {"flipV", out.flipV},
                {"color", colorToJson(out.color)},
                {"blend", blendToJson(out.blend)},
                {"blackBg", out.blackBg},
                {"isKey", out.isKey}};
}

OutputTransform outputFromJson(const json& j) {
    OutputTransform out;
    if (!j.is_object()) return out;
    out.x = valueOr<float>(j, "x", 0.0f);
    out.y = valueOr<float>(j, "y", 0.0f);
    out.scaleX = valueOr<float>(j, "scaleX", 1.0f);
    out.scaleY = valueOr<float>(j, "scaleY", 1.0f);
    out.rotationDeg = valueOr<float>(j, "rotationDeg", 0.0f);
    if (j.contains("perspective")) {
        const auto pts = pointsFromJson(j["perspective"]);
        for (size_t i = 0; i < 4 && i < pts.size(); ++i) out.perspective[i] = pts[i];
    }
    if (j.contains("mesh")) out.mesh = warpFromJson(j["mesh"]);
    if (j.contains("masks") && j["masks"].is_array())
        for (const json& item : j["masks"]) out.masks.push_back(maskFromJson(item));
    out.flipH = valueOr<bool>(j, "flipH", false);
    out.flipV = valueOr<bool>(j, "flipV", false);
    if (j.contains("color")) out.color = colorFromJson(j["color"]);
    if (j.contains("blend")) out.blend = blendFromJson(j["blend"]);
    out.blackBg = valueOr<bool>(j, "blackBg", false);
    out.isKey = valueOr<bool>(j, "isKey", false);
    return out;
}

json sliceToJson(const SliceDef& s) {
    return json{{"id", s.id},       {"name", s.name},   {"screenId", s.screenId},
                {"zOrder", s.zOrder}, {"enabled", s.enabled},
                {"input", inputToJson(s.input)}, {"output", outputToJson(s.output)}};
}

SliceDef sliceFromJson(const json& j) {
    SliceDef s;
    s.id = valueOr<uint64_t>(j, "id", 0);
    s.name = valueOr<std::string>(j, "name", "Slice");
    // v2 uses screenId; tolerate legacy displayId if hand-edited.
    s.screenId = valueOr<uint64_t>(j, "screenId", valueOr<uint64_t>(j, "displayId", 0));
    s.zOrder = valueOr<int>(j, "zOrder", 0);
    s.enabled = valueOr<bool>(j, "enabled", true);
    if (j.contains("input")) s.input = inputFromJson(j["input"]);
    if (j.contains("output")) s.output = outputFromJson(j["output"]);
    return s;
}

json screenToJson(const ScreenDef& d) {
    return json{{"id", d.id},
                {"name", d.name},
                {"index", d.index},
                {"x", d.x},
                {"y", d.y},
                {"width", d.width},
                {"height", d.height},
                {"enabled", d.enabled},
                {"primary", d.primary},
                {"output", {{"type", screenOutputToString(d.outputType)},
                            {"name", d.outputName}}},
                {"adjustments", {{"opacity", d.adjustments.opacity},
                                 {"brightness", d.adjustments.brightness},
                                 {"contrast", d.adjustments.contrast},
                                 {"r", d.adjustments.r},
                                 {"g", d.adjustments.g},
                                 {"b", d.adjustments.b}}},
                {"delayMs", d.delayMs},
                {"stageTransform", {{"x", d.stageX},
                                    {"y", d.stageY},
                                    {"scaleX", d.stageScaleX},
                                    {"scaleY", d.stageScaleY},
                                    {"rotationDeg", d.stageRotationDeg}}}};
}

ScreenDef screenFromJson(const json& j) {
    ScreenDef d;
    d.id = valueOr<uint64_t>(j, "id", 0);
    d.name = valueOr<std::string>(j, "name", "Screen");
    d.index = valueOr<int>(j, "index", 0);
    d.x = valueOr<int>(j, "x", 0);
    d.y = valueOr<int>(j, "y", 0);
    d.width = valueOr<int>(j, "width", d::kScreenWidth);
    d.height = valueOr<int>(j, "height", d::kScreenHeight);
    d.enabled = valueOr<bool>(j, "enabled", true);
    d.primary = valueOr<bool>(j, "primary", false);
    if (j.contains("output") && j["output"].is_object()) {
        const json& out = j["output"];
        d.outputType = screenOutputFromString(valueOr<std::string>(out, "type", "display"));
        d.outputName = valueOr<std::string>(out, "name", "");
    }
    if (j.contains("adjustments") && j["adjustments"].is_object()) {
        const json& adj = j["adjustments"];
        d.adjustments.opacity = valueOr<float>(adj, "opacity", 1.0f);
        d.adjustments.brightness = valueOr<float>(adj, "brightness", 1.0f);
        d.adjustments.contrast = valueOr<float>(adj, "contrast", 1.0f);
        d.adjustments.r = valueOr<float>(adj, "r", 1.0f);
        d.adjustments.g = valueOr<float>(adj, "g", 1.0f);
        d.adjustments.b = valueOr<float>(adj, "b", 1.0f);
    }
    d.delayMs = valueOr<int>(j, "delayMs", 0);
    if (j.contains("stageTransform") && j["stageTransform"].is_object()) {
        const json& st = j["stageTransform"];
        d.stageX = valueOr<float>(st, "x", 0.0f);
        d.stageY = valueOr<float>(st, "y", 0.0f);
        d.stageScaleX = valueOr<float>(st, "scaleX", 1.0f);
        d.stageScaleY = valueOr<float>(st, "scaleY", 1.0f);
        d.stageRotationDeg = valueOr<float>(st, "rotationDeg", 0.0f);
    }
    return d;
}

json stackingToJson(const ProjectorStackingConfig& c) {
    json tune = json::array();
    for (const ProjectorFineTune& f : c.fineTune) {
        tune.push_back(json{{"displayId", f.displayId}, {"offsetX", f.offsetX},
                            {"offsetY", f.offsetY},     {"scaleX", f.scaleX},
                            {"scaleY", f.scaleY},       {"brightness", f.brightness},
                            {"contrast", f.contrast}});
    }
    return json{{"enabled", c.enabled},
                {"referenceDisplayId", c.referenceDisplayId},
                {"cameraSourceId", c.cameraSourceId},
                {"markerId", c.markerId},
                {"locked", c.locked},
                {"fineTune", tune}};
}

ProjectorStackingConfig stackingFromJson(const json& j) {
    ProjectorStackingConfig c;
    if (!j.is_object()) return c;
    c.enabled = valueOr<bool>(j, "enabled", false);
    c.referenceDisplayId = valueOr<uint64_t>(j, "referenceDisplayId", 0);
    c.cameraSourceId = valueOr<uint64_t>(j, "cameraSourceId", 0);
    c.markerId = valueOr<std::string>(j, "markerId", "stage-marker");
    c.locked = valueOr<bool>(j, "locked", true);
    if (j.contains("fineTune") && j["fineTune"].is_array()) {
        for (const json& item : j["fineTune"]) {
            ProjectorFineTune f;
            f.displayId = valueOr<uint64_t>(item, "displayId", 0);
            f.offsetX = valueOr<float>(item, "offsetX", 0.0f);
            f.offsetY = valueOr<float>(item, "offsetY", 0.0f);
            f.scaleX = valueOr<float>(item, "scaleX", 1.0f);
            f.scaleY = valueOr<float>(item, "scaleY", 1.0f);
            f.brightness = valueOr<float>(item, "brightness", 1.0f);
            f.contrast = valueOr<float>(item, "contrast", 1.0f);
            c.fineTune.push_back(f);
        }
    }
    return c;
}

} // namespace

SourceKind sourceKindFromString(const std::string& value) {
    if (value == "spout") return SourceKind::Spout;
    if (value == "ndi") return SourceKind::Ndi;
    if (value == "capture") return SourceKind::Capture;
    if (value == "web" || value == "web_rtmp" || value == "rtmp") return SourceKind::WebRtmp;
    if (value == "test_pattern" || value == "test" || value == "dummy") return SourceKind::TestPattern;
    if (value == "media" || value == "image" || value == "video" || value == "file")
        return SourceKind::Media;
    return SourceKind::RonaOutput;
}

std::string sourceKindToString(SourceKind kind) {
    switch (kind) {
    case SourceKind::Spout: return "spout";
    case SourceKind::Ndi: return "ndi";
    case SourceKind::Capture: return "capture";
    case SourceKind::WebRtmp: return "web_rtmp";
    case SourceKind::TestPattern: return "test_pattern";
    case SourceKind::Media: return "media";
    case SourceKind::RonaOutput:
    default: return "rona_output";
    }
}

const char* sourceKindLabel(SourceKind kind) {
    switch (kind) {
    case SourceKind::RonaOutput: return "Rona Output";
    case SourceKind::Spout: return "Spout";
    case SourceKind::Ndi: return "NDI";
    case SourceKind::Capture: return "Capture Card";
    case SourceKind::WebRtmp: return "Web";
    case SourceKind::TestPattern: return "Dummy / Test Pattern";
    case SourceKind::Media: return "Media (Video/Image)";
    }
    return "Source";
}

SourceStatus sourceStatusFromString(const std::string& value) {
    if (value == "live") return SourceStatus::Live;
    if (value == "stale") return SourceStatus::Stale;
    return SourceStatus::Disconnected;
}

std::string sourceStatusToString(SourceStatus status) {
    switch (status) {
    case SourceStatus::Live: return "live";
    case SourceStatus::Stale: return "stale";
    case SourceStatus::Disconnected:
    default: return "disconnected";
    }
}

const char* sourceStatusLabel(SourceStatus status) {
    switch (status) {
    case SourceStatus::Live: return "Live";
    case SourceStatus::Stale: return "Stale";
    case SourceStatus::Disconnected:
    default: return "Disconnected";
    }
}

FallbackPolicy fallbackFromString(const std::string& value) {
    return value == "black" ? FallbackPolicy::Black : FallbackPolicy::HoldLastFrame;
}

std::string fallbackToString(FallbackPolicy policy) {
    return policy == FallbackPolicy::Black ? "black" : "hold_last_frame";
}

BlendMode blendFromString(const std::string& value) {
    if (value == "add") return BlendMode::Add;
    if (value == "multiply") return BlendMode::Multiply;
    if (value == "screen") return BlendMode::Screen;
    return BlendMode::Normal;
}

std::string blendToString(BlendMode mode) {
    switch (mode) {
    case BlendMode::Add: return "add";
    case BlendMode::Multiply: return "multiply";
    case BlendMode::Screen: return "screen";
    case BlendMode::Normal:
    default: return "normal";
    }
}

ScreenOutputType screenOutputFromString(const std::string& value) {
    if (value == "spout") return ScreenOutputType::Spout;
    if (value == "ndi") return ScreenOutputType::Ndi;
    if (value == "virtual") return ScreenOutputType::Virtual;
    return ScreenOutputType::Display;
}

std::string screenOutputToString(ScreenOutputType type) {
    switch (type) {
    case ScreenOutputType::Spout: return "spout";
    case ScreenOutputType::Ndi: return "ndi";
    case ScreenOutputType::Virtual: return "virtual";
    case ScreenOutputType::Display:
    default: return "display";
    }
}

const char* screenOutputLabel(ScreenOutputType type) {
    switch (type) {
    case ScreenOutputType::Spout: return "Spout";
    case ScreenOutputType::Ndi: return "NDI";
    case ScreenOutputType::Virtual: return "Virtual Output";
    case ScreenOutputType::Display:
    default: return "Display";
    }
}

const char* testPatternModeLabel(TestPatternMode mode) {
    switch (mode) {
    case TestPatternMode::Muted: return "Muted";
    case TestPatternMode::White: return "White";
    case TestPatternMode::Masked: return "Masked";
    case TestPatternMode::Pattern: return "Pattern";
    case TestPatternMode::None:
    default: return "None";
    }
}

RegionMode regionModeFromString(const std::string& value) {
    return value == "polygon" ? RegionMode::Polygon : RegionMode::Rect;
}

std::string regionModeToString(RegionMode mode) {
    return mode == RegionMode::Polygon ? "polygon" : "rect";
}

std::vector<Point2f> maskPresetPoints(const std::string& presetName) {
    std::vector<Point2f> points;
    if (presetName == "full" || presetName == "inset" || presetName == "inset_10") {
        const float margin = presetName == "full" ? 0.0f : 0.1f;
        points = {{margin, margin},
                  {1.0f - margin, margin},
                  {1.0f - margin, 1.0f - margin},
                  {margin, 1.0f - margin}};
    } else if (presetName == "circle") {
        const int count = 32;
        for (int i = 0; i < count; ++i) {
            const float a = static_cast<float>(i) / count * 6.28318530718f;
            points.push_back({0.5f + 0.5f * std::cos(a), 0.5f + 0.5f * std::sin(a)});
        }
    } else if (presetName == "diamond") {
        points = {{0.5f, 0.0f}, {1.0f, 0.5f}, {0.5f, 1.0f}, {0.0f, 0.5f}};
    } else if (presetName == "triangle") {
        points = {{0.5f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    }
    return points;
}

MaskDef makeMaskPreset(const std::string& presetName) {
    MaskDef mask;
    mask.points = maskPresetPoints(presetName);
    mask.enabled = !mask.points.empty();
    return mask;
}

StageDef* activeStage(StageProject& project) {
    for (StageDef& stage : project.stages)
        if (stage.id == project.activeStageId) return &stage;
    return project.stages.empty() ? nullptr : &project.stages.front();
}

const StageDef* activeStage(const StageProject& project) {
    for (const StageDef& stage : project.stages)
        if (stage.id == project.activeStageId) return &stage;
    return project.stages.empty() ? nullptr : &project.stages.front();
}

StageDef& ensureActiveStage(StageProject& project) {
    if (StageDef* existing = activeStage(project)) {
        project.activeStageId = existing->id;
        return *existing;
    }
    StageDef stage;
    stage.id = project.nextId++;
    stage.name = "Stage 1";
    project.stages.push_back(stage);
    project.activeStageId = stage.id;
    return project.stages.back();
}

StageProject makeDefaultProject() {
    StageProject p;
    p.formatVersion = d::kFormatVersion;
    p.name = "Rona Display";
    p.nextId = 1;
    p.useRonaDefault = true; // default input from RONA; uncheck to use Add Source
    p.useTestCard = false;

    // Fresh project starts with an empty Stage: no dummy layer and no dummy source.
    StageDef stage;
    stage.id = p.nextId++;
    stage.name = "Stage 1";
    stage.canvasWidth = d::kCanvasWidth;
    stage.canvasHeight = d::kCanvasHeight;
    p.stages.push_back(stage);
    p.activeStageId = stage.id;

    ScreenDef screen;
    screen.id = p.nextId++;
    screen.name = "Screen 1";
    screen.index = 0;
    screen.width = d::kScreenWidth;
    screen.height = d::kScreenHeight;
    // Default output is a Virtual Output; assign a physical monitor explicitly via the
    // Screen right-click patch menu (Display 1, Display 2, ...).
    screen.outputType = ScreenOutputType::Virtual;
    screen.outputName = screen.name;
    screen.primary = true;
    p.displays.push_back(screen);

    SliceDef slice;
    slice.id = p.nextId++;
    slice.name = "Full Stage";
    slice.screenId = screen.id;
    slice.input.mode = RegionMode::Rect;
    slice.input.region = RectF{0.0f, 0.0f, 1.0f, 1.0f};
    p.slices.push_back(slice);

    p.projectorStacking.referenceDisplayId = screen.id;
    return p;
}

void normalizeProject(StageProject& project) {
    project.formatVersion = d::kFormatVersion;
    if (project.name.empty()) project.name = "Rona Display";
    if (project.nextId == 0) project.nextId = 1;

    auto ensureId = [&](uint64_t& id) {
        if (id == 0)
            id = project.nextId++;
        else
            project.nextId = std::max(project.nextId, id + 1);
    };
    for (SourceDef& s : project.sources) ensureId(s.id);
    for (StageDef& stage : project.stages) {
        ensureId(stage.id);
        for (LayerDef& layer : stage.layers) ensureId(layer.id);
    }
    for (SliceDef& s : project.slices) ensureId(s.id);
    for (ScreenDef& d : project.displays) ensureId(d.id);

    auto dedupe = [&](auto& items) {
        std::set<uint64_t> seen;
        for (auto& item : items) {
            if (!seen.insert(item.id).second) item.id = project.nextId++;
        }
    };
    dedupe(project.sources);
    dedupe(project.stages);
    std::set<uint64_t> seenLayerIds;
    for (StageDef& stage : project.stages) {
        for (LayerDef& layer : stage.layers) {
            if (!seenLayerIds.insert(layer.id).second) layer.id = project.nextId++;
        }
    }
    dedupe(project.slices);
    dedupe(project.displays);

    if (project.stages.empty()) {
        StageDef stage;
        stage.id = project.nextId++;
        stage.name = "Stage 1";
        project.stages.push_back(stage);
    }
    bool activeFound = false;
    for (const StageDef& stage : project.stages)
        if (stage.id == project.activeStageId) activeFound = true;
    if (!activeFound) project.activeStageId = project.stages.front().id;

    for (SourceDef& s : project.sources) {
        s.staleTimeoutMs = clampi(s.staleTimeoutMs, d::kMinStaleTimeoutMs, d::kMaxStaleTimeoutMs);
        if (s.name.empty()) s.name = sourceKindLabel(s.kind);
    }
    for (StageDef& stage : project.stages) {
        if (stage.name.empty()) stage.name = "Stage";
        stage.canvasWidth = clampi(stage.canvasWidth, d::kMinCanvasSize, d::kMaxCanvasSize);
        stage.canvasHeight = clampi(stage.canvasHeight, d::kMinCanvasSize, d::kMaxCanvasSize);
        for (LayerDef& l : stage.layers) {
            l.opacity = clampf(l.opacity, 0.0f, 1.0f);
            l.dest.w = clampf(l.dest.w, d::kMinRectSize, d::kMaxRectExtent);
            l.dest.h = clampf(l.dest.h, d::kMinRectSize, d::kMaxRectExtent);
            l.dest.x = clampf(l.dest.x, -d::kMaxCoordinate, d::kMaxCoordinate);
            l.dest.y = clampf(l.dest.y, -d::kMaxCoordinate, d::kMaxCoordinate);
            l.rotationDeg = std::isfinite(l.rotationDeg) ? l.rotationDeg : 0.0f;
            l.crop.left = clampf(l.crop.left, 0.0f, d::kMaxCrop);
            l.crop.right = clampf(l.crop.right, 0.0f, d::kMaxCrop);
            l.crop.top = clampf(l.crop.top, 0.0f, d::kMaxCrop);
            l.crop.bottom = clampf(l.crop.bottom, 0.0f, d::kMaxCrop);
            if (l.crop.left + l.crop.right > d::kMaxCrop) {
                const float scale = d::kMaxCrop / (l.crop.left + l.crop.right);
                l.crop.left *= scale;
                l.crop.right *= scale;
            }
            if (l.crop.top + l.crop.bottom > d::kMaxCrop) {
                const float scale = d::kMaxCrop / (l.crop.top + l.crop.bottom);
                l.crop.top *= scale;
                l.crop.bottom *= scale;
            }
        }
        std::stable_sort(stage.layers.begin(), stage.layers.end(),
                         [](const LayerDef& a, const LayerDef& b) { return a.zOrder < b.zOrder; });
    }

    auto normalizeMask = [&](MaskDef& m) {
        for (Point2f& p : m.points) {
            p.x = clampf(p.x, -2.0f, 3.0f);
            p.y = clampf(p.y, -2.0f, 3.0f);
        }
        if (m.points.size() > static_cast<size_t>(d::kMaxMaskPoints))
            m.points.resize(static_cast<size_t>(d::kMaxMaskPoints));
        if (m.enabled && m.points.size() < 3) m.enabled = false;
    };
    auto normalizeMesh = [&](WarpMesh& mesh) {
        mesh.cols = clampi(mesh.cols, 0, d::kMaxMeshNodes);
        mesh.rows = clampi(mesh.rows, 0, d::kMaxMeshNodes);
        const size_t expected = mesh.cols >= 2 && mesh.rows >= 2
                                    ? static_cast<size_t>(mesh.cols) * mesh.rows
                                    : 0;
        if (mesh.offsets.size() != expected)
            mesh.offsets.assign(expected, Point2f{0.0f, 0.0f});
    };

    std::set<uint64_t> validLayerIds;
    for (const StageDef& stage : project.stages)
        for (const LayerDef& layer : stage.layers) validLayerIds.insert(layer.id);

    for (SliceDef& s : project.slices) {
        InputSelection& in = s.input;
        if (in.stageLayerId != 0 && validLayerIds.find(in.stageLayerId) == validLayerIds.end()) {
            // Deleted/missing layer: drop the direct-layer routing instead of leaving a
            // dangling reference that would fail validation and block saving.
            in.useStageLayer = false;
            in.stageLayerId = 0;
        }
        if (in.useStageLayer && in.stageLayerId == 0) in.useStageLayer = false;
        in.region.w = clampf(in.region.w, d::kMinRectSize, d::kMaxRectExtent);
        in.region.h = clampf(in.region.h, d::kMinRectSize, d::kMaxRectExtent);
        in.region.x = clampf(in.region.x, -d::kMaxCoordinate, d::kMaxCoordinate);
        in.region.y = clampf(in.region.y, -d::kMaxCoordinate, d::kMaxCoordinate);
        in.rotationDeg = std::isfinite(in.rotationDeg) ? in.rotationDeg : 0.0f;
        for (Point2f& p : in.polygon) {
            p.x = clampf(p.x, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate + 1.0f);
            p.y = clampf(p.y, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate + 1.0f);
        }
        if (in.mode == RegionMode::Polygon && in.polygon.size() < 3) {
            in.mode = RegionMode::Rect;
            in.polygon.clear();
        }
        normalizeMask(in.mask);

        OutputTransform& out = s.output;
        out.x = clampf(out.x, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate);
        out.y = clampf(out.y, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate);
        out.scaleX = clampf(out.scaleX, d::kMinScale, d::kMaxScale);
        out.scaleY = clampf(out.scaleY, d::kMinScale, d::kMaxScale);
        out.rotationDeg = std::isfinite(out.rotationDeg) ? out.rotationDeg : 0.0f;
        for (Point2f& p : out.perspective) {
            p.x = clampf(p.x, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate + 1.0f);
            p.y = clampf(p.y, -d::kMaxPolygonCoordinate, d::kMaxPolygonCoordinate + 1.0f);
        }
        normalizeMesh(out.mesh);
        for (MaskDef& m : out.masks) normalizeMask(m);
        out.color.brightness = clampf(out.color.brightness, 0.0f, d::kMaxColorMultiplier);
        out.color.contrast = clampf(out.color.contrast, 0.0f, d::kMaxColorMultiplier);
        out.color.r = clampf(out.color.r, 0.0f, d::kMaxColorMultiplier);
        out.color.g = clampf(out.color.g, 0.0f, d::kMaxColorMultiplier);
        out.color.b = clampf(out.color.b, 0.0f, d::kMaxColorMultiplier);
        out.blend.left = clampf(out.blend.left, 0.0f, d::kMaxEdgeBlendWidth);
        out.blend.right = clampf(out.blend.right, 0.0f, d::kMaxEdgeBlendWidth);
        out.blend.top = clampf(out.blend.top, 0.0f, d::kMaxEdgeBlendWidth);
        out.blend.bottom = clampf(out.blend.bottom, 0.0f, d::kMaxEdgeBlendWidth);
        out.blend.gamma = clampf(out.blend.gamma, d::kMinGamma, d::kMaxGamma);
        out.blend.power = clampf(out.blend.power, d::kMinEdgeBlendPower, d::kMaxEdgeBlendPower);
        out.blend.luminance = clampf(out.blend.luminance, 0.0f, 2.0f);
    }
    std::stable_sort(project.slices.begin(), project.slices.end(),
                     [](const SliceDef& a, const SliceDef& b) { return a.zOrder < b.zOrder; });

    for (ScreenDef& d : project.displays) {
        d.index = std::max(0, d.index);
        d.width = clampi(d.width, d::kMinCanvasSize, d::kMaxScreenDim);
        d.height = clampi(d.height, d::kMinCanvasSize, d::kMaxScreenDim);
        d.delayMs = clampi(d.delayMs, d::kMinDelayMs, d::kMaxDelayMs);
        d.adjustments.opacity = clampf(d.adjustments.opacity, 0.0f, 1.0f);
        d.adjustments.brightness = clampf(d.adjustments.brightness, 0.0f, d::kMaxColorMultiplier);
        d.adjustments.contrast = clampf(d.adjustments.contrast, 0.0f, d::kMaxColorMultiplier);
        d.adjustments.r = clampf(d.adjustments.r, 0.0f, d::kMaxColorMultiplier);
        d.adjustments.g = clampf(d.adjustments.g, 0.0f, d::kMaxColorMultiplier);
        d.adjustments.b = clampf(d.adjustments.b, 0.0f, d::kMaxColorMultiplier);
        d.stageX = clampf(d.stageX, static_cast<float>(d::kPositionMinPx),
                          static_cast<float>(d::kPositionMaxPx));
        d.stageY = clampf(d.stageY, static_cast<float>(d::kPositionMinPx),
                          static_cast<float>(d::kPositionMaxPx));
        d.stageScaleX = clampf(d.stageScaleX, d::kMinScale, d::kMaxScale);
        d.stageScaleY = clampf(d.stageScaleY, d::kMinScale, d::kMaxScale);
        d.stageRotationDeg = std::isfinite(d.stageRotationDeg) ? d.stageRotationDeg : 0.0f;
    }
    for (ProjectorFineTune& f : project.projectorStacking.fineTune) {
        const float minScale = 1.0f / static_cast<float>(d::kMaxFineTuneScale);
        f.scaleX = clampf(f.scaleX, minScale, d::kMaxFineTuneScale);
        f.scaleY = clampf(f.scaleY, minScale, d::kMaxFineTuneScale);
        f.brightness = clampf(f.brightness, 0.0f, d::kMaxFineTuneScale);
        f.contrast = clampf(f.contrast, 0.0f, d::kMaxFineTuneScale);
    }
}

std::vector<std::string> validateProject(const StageProject& project) {
    std::vector<std::string> errors;
    if (project.stages.empty()) errors.push_back("at least one Stage is required");
    if (project.displays.empty()) errors.push_back("at least one screen is required");

    std::set<uint64_t> sourceIds;
    for (const SourceDef& s : project.sources) {
        if (s.id == 0) errors.push_back("source has id 0");
        if (!sourceIds.insert(s.id).second)
            errors.push_back("duplicate source id " + std::to_string(s.id));
        if (s.staleTimeoutMs <= 0) errors.push_back("source staleTimeoutMs must be positive");
    }
    std::set<uint64_t> stageIds;
    bool activeFound = false;
    std::set<uint64_t> layerIds;
    for (const StageDef& stage : project.stages) {
        if (stage.id == 0) errors.push_back("stage has id 0");
        if (!stageIds.insert(stage.id).second)
            errors.push_back("duplicate stage id " + std::to_string(stage.id));
        if (stage.id == project.activeStageId) activeFound = true;
        if (stage.canvasWidth <= 0 || stage.canvasHeight <= 0)
            errors.push_back("Stage canvas size must be positive");
        for (const LayerDef& l : stage.layers) {
            if (l.id == 0) errors.push_back("layer has id 0");
            if (!layerIds.insert(l.id).second)
                errors.push_back("duplicate layer id " + std::to_string(l.id));
            if (sourceIds.find(l.sourceId) == sourceIds.end())
                errors.push_back("layer " + std::to_string(l.id) + " references missing source " +
                                 std::to_string(l.sourceId));
            if (l.opacity < 0.0f || l.opacity > 1.0f)
                errors.push_back("layer " + std::to_string(l.id) + " opacity out of range");
        }
    }
    if (!project.stages.empty() && !activeFound)
        errors.push_back("activeStageId references missing stage");
    std::set<uint64_t> screenIds;
    for (const ScreenDef& d : project.displays) {
        if (d.id == 0) errors.push_back("screen has id 0");
        if (!screenIds.insert(d.id).second)
            errors.push_back("duplicate screen id " + std::to_string(d.id));
        if (d.width <= 0 || d.height <= 0) errors.push_back("screen size must be positive");
        if (d.delayMs < d::kMinDelayMs || d.delayMs > d::kMaxDelayMs)
            errors.push_back("screen delay out of range");
    }
    std::set<uint64_t> sliceIds;
    for (const SliceDef& s : project.slices) {
        if (s.id == 0) errors.push_back("slice has id 0");
        if (!sliceIds.insert(s.id).second)
            errors.push_back("duplicate slice id " + std::to_string(s.id));
        if (screenIds.find(s.screenId) == screenIds.end())
            errors.push_back("slice " + std::to_string(s.id) + " references missing screen " +
                             std::to_string(s.screenId));
        if (s.input.mode == RegionMode::Polygon && s.input.polygon.size() < 3)
            errors.push_back("slice " + std::to_string(s.id) + " polygon needs >= 3 points");
        if (s.input.useStageLayer && layerIds.find(s.input.stageLayerId) == layerIds.end())
            errors.push_back("slice " + std::to_string(s.id) + " references missing Stage layer");
        if (s.output.mesh.cols > 0 || s.output.mesh.rows > 0) {
            if (s.output.mesh.cols < 2 || s.output.mesh.rows < 2)
                errors.push_back("slice " + std::to_string(s.id) + " warp mesh must be >= 2x2");
            else if (s.output.mesh.offsets.size() !=
                     static_cast<size_t>(s.output.mesh.cols) * s.output.mesh.rows)
                errors.push_back("slice " + std::to_string(s.id) + " warp offsets size mismatch");
        }
    }
    if (project.projectorStacking.referenceDisplayId != 0 &&
        screenIds.find(project.projectorStacking.referenceDisplayId) == screenIds.end())
        errors.push_back("projector stacking references missing screen");
    if (project.projectorStacking.cameraSourceId != 0 &&
        sourceIds.find(project.projectorStacking.cameraSourceId) == sourceIds.end())
        errors.push_back("projector stacking references missing camera source");
    return errors;
}

json projectToJson(const StageProject& project) {
    json sources = json::array();
    for (const SourceDef& s : project.sources) sources.push_back(sourceToJson(s));
    json stages = json::array();
    for (const StageDef& stage : project.stages) stages.push_back(stageToJson(stage));
    json screens = json::array();
    for (const ScreenDef& d : project.displays) screens.push_back(screenToJson(d));
    json slices = json::array();
    for (const SliceDef& s : project.slices) slices.push_back(sliceToJson(s));

    return json{{"format", d::kFormatName},
                {"formatVersion", d::kFormatVersion},
                {"name", project.name},
                {"settings",
                 {{"showCalibration", project.showCalibration},
                  {"holdLastFrameOnExit", project.holdLastFrameOnExit},
                  {"useRonaDefault", project.useRonaDefault},
                  {"useTestCard", project.useTestCard}}},
                {"sources", sources},
                {"stages", stages},
                {"activeStageId", project.activeStageId},
                {"screens", screens},
                {"slices", slices},
                {"projectorStacking", stackingToJson(project.projectorStacking)},
                {"nextId", project.nextId}};
}

bool projectFromJson(const json& j, StageProject& out, std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };
    if (!j.is_object()) return fail("root must be a JSON object");
    if (j.contains("format") && j["format"].is_string() &&
        j["format"].get<std::string>() != d::kFormatName)
        return fail("not a rona-stage-mapping document");
    const int version = valueOr<int>(j, "formatVersion", 1);
    if (version < 1 || version > d::kFormatVersion)
        return fail("unsupported rsm formatVersion " + std::to_string(version));

    StageProject p;
    p.name = valueOr<std::string>(j, "name", "Rona Display");
    if (j.contains("settings") && j["settings"].is_object()) {
        p.showCalibration = valueOr<bool>(j["settings"], "showCalibration", true);
        p.holdLastFrameOnExit = valueOr<bool>(j["settings"], "holdLastFrameOnExit", true);
        p.useRonaDefault = valueOr<bool>(j["settings"], "useRonaDefault", true);
        p.useTestCard = valueOr<bool>(j["settings"], "useTestCard", false);
    }

    if (version >= 3) {
        if (j.contains("sources") && j["sources"].is_array())
            for (const json& item : j["sources"]) p.sources.push_back(sourceFromJson(item));
        if (j.contains("stages") && j["stages"].is_array())
            for (const json& item : j["stages"]) p.stages.push_back(stageFromJson(item));
        p.activeStageId = valueOr<uint64_t>(j, "activeStageId", 0);
    } else if (version == 2 && j.contains("stage") && j["stage"].is_object()) {
        const json& stageJson = j["stage"];
        p.showCalibration = valueOr<bool>(stageJson, "showCalibration", p.showCalibration);
        p.holdLastFrameOnExit =
            valueOr<bool>(stageJson, "holdLastFrameOnExit", p.holdLastFrameOnExit);
        if (stageJson.contains("sources") && stageJson["sources"].is_array())
            for (const json& item : stageJson["sources"]) p.sources.push_back(sourceFromJson(item));
        StageDef stage;
        stage.canvasWidth = valueOr<int>(stageJson, "width", d::kCanvasWidth);
        stage.canvasHeight = valueOr<int>(stageJson, "height", d::kCanvasHeight);
        if (stageJson.contains("background") && stageJson["background"].is_array() &&
            stageJson["background"].size() >= 4) {
            stage.background.r = static_cast<uint8_t>(
                clampi(readNumber(stageJson["background"][0], 0), 0, 255));
            stage.background.g = static_cast<uint8_t>(
                clampi(readNumber(stageJson["background"][1], 0), 0, 255));
            stage.background.b = static_cast<uint8_t>(
                clampi(readNumber(stageJson["background"][2], 0), 0, 255));
            stage.background.a = static_cast<uint8_t>(
                clampi(readNumber(stageJson["background"][3], 255), 0, 255));
        }
        if (stageJson.contains("layers") && stageJson["layers"].is_array())
            for (const json& item : stageJson["layers"]) stage.layers.push_back(layerFromJson(item));
        p.stages.push_back(stage);
    } else {
        // v1 migration: canvas/sources/layers/settings lived at the top level.
        if (j.contains("settings") && j["settings"].is_object()) {
            p.showCalibration = valueOr<bool>(j["settings"], "showCalibration", p.showCalibration);
            p.holdLastFrameOnExit =
                valueOr<bool>(j["settings"], "holdLastFrameOnExit", p.holdLastFrameOnExit);
        }
        if (j.contains("sources") && j["sources"].is_array())
            for (const json& item : j["sources"]) p.sources.push_back(sourceFromJson(item));
        StageDef stage;
        if (j.contains("canvas") && j["canvas"].is_object()) {
            const json& canvas = j["canvas"];
            stage.canvasWidth = valueOr<int>(canvas, "width", d::kCanvasWidth);
            stage.canvasHeight = valueOr<int>(canvas, "height", d::kCanvasHeight);
            if (canvas.contains("background") && canvas["background"].is_array() &&
                canvas["background"].size() >= 4) {
                stage.background.r = static_cast<uint8_t>(
                    clampi(readNumber(canvas["background"][0], 0), 0, 255));
                stage.background.g = static_cast<uint8_t>(
                    clampi(readNumber(canvas["background"][1], 0), 0, 255));
                stage.background.b = static_cast<uint8_t>(
                    clampi(readNumber(canvas["background"][2], 0), 0, 255));
                stage.background.a = static_cast<uint8_t>(
                    clampi(readNumber(canvas["background"][3], 255), 0, 255));
            }
        }
        if (j.contains("layers") && j["layers"].is_array())
            for (const json& item : j["layers"]) stage.layers.push_back(layerFromJson(item));
        p.stages.push_back(stage);
    }

    // Screens: v2/v3 "screens", v1 "displays".
    const json* screenArray = nullptr;
    if (j.contains("screens") && j["screens"].is_array()) screenArray = &j["screens"];
    else if (j.contains("displays") && j["displays"].is_array()) screenArray = &j["displays"];
    if (screenArray)
        for (const json& item : *screenArray) p.displays.push_back(screenFromJson(item));

    // Slices: v2/v3 input/output, or v1 displayId+quad+mesh+blend migration.
    if (j.contains("slices") && j["slices"].is_array()) {
        for (const json& item : j["slices"]) {
            const bool legacy = version < 2 || !item.contains("input") || !item.contains("output");
            if (!legacy) {
                p.slices.push_back(sliceFromJson(item));
                continue;
            }
            SliceDef s;
            s.id = valueOr<uint64_t>(item, "id", 0);
            s.name = valueOr<std::string>(item, "name", "Slice");
            s.screenId = valueOr<uint64_t>(item, "displayId",
                                           valueOr<uint64_t>(item, "screenId", 0));
            s.enabled = valueOr<bool>(item, "enabled", true);
            if (item.contains("quad") && item["quad"].is_array() &&
                item["quad"].size() >= 4) {
                s.input.mode = RegionMode::Polygon;
                s.input.polygon = pointsFromJson(item["quad"]);
                s.input.region = RectF{0, 0, 1, 1};
            }
            if (item.contains("mesh")) s.output.mesh = warpFromJson(item["mesh"]);
            if (item.contains("blend")) s.output.blend = blendFromJson(item["blend"]);
            p.slices.push_back(s);
        }
    }
    if (j.contains("projectorStacking"))
        p.projectorStacking = stackingFromJson(j["projectorStacking"]);
    p.nextId = valueOr<uint64_t>(j, "nextId", 1);

    if (p.sources.empty() && p.displays.empty() && p.stages.empty() && p.slices.empty())
        p = makeDefaultProject();
    normalizeProject(p);
    out = std::move(p);
    return true;
}

ProjectResult saveRsm(const std::string& path, const StageProject& input) {
    ProjectResult result;
    if (path.empty()) {
        result.error = "empty .rsm path";
        return result;
    }
    StageProject project = input;
    normalizeProject(project);
    const std::vector<std::string> errors = validateProject(project);
    if (!errors.empty()) {
        result.error = errors.front();
        result.warnings = errors;
        return result;
    }
    const std::string text = projectToJson(project).dump(2);
    const std::filesystem::path target(path);
    std::error_code ec;
    if (!target.parent_path().empty())
        std::filesystem::create_directories(target.parent_path(), ec);
    const std::string temp = path + ".saving.tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file) {
            result.error = "could not create " + path;
            return result;
        }
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file.good()) {
            result.error = "could not write " + path;
            return result;
        }
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        ec.clear();
        std::filesystem::rename(temp, target, ec);
        if (ec) {
            std::filesystem::remove(temp, ec);
            result.error = "could not replace " + path;
            return result;
        }
    }
    result.ok = true;
    return result;
}

ProjectResult loadRsm(const std::string& path, StageProject& out) {
    ProjectResult result;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        result.error = "could not open " + path;
        return result;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    json parsed;
    try {
        parsed = json::parse(buffer.str());
    } catch (const std::exception& ex) {
        result.error = std::string("bad rsm JSON: ") + ex.what();
        return result;
    }
    StageProject project;
    std::string error;
    if (!projectFromJson(parsed, project, &error)) {
        result.error = error;
        return result;
    }
    const std::vector<std::string> errors = validateProject(project);
    if (!errors.empty()) {
        result.error = errors.front();
        result.warnings = errors;
        return result;
    }
    out = std::move(project);
    result.ok = true;
    return result;
}

std::string resolveRsmPath(const std::string& ronaProjectPath, const std::string& rsmReference) {
    if (rsmReference.empty()) return {};
    namespace fs = std::filesystem;
    fs::path ref(rsmReference);
    if (ref.is_absolute()) return ref.lexically_normal().string();
    fs::path base = fs::path(ronaProjectPath).parent_path();
    if (base.empty()) return ref.lexically_normal().string();
    return (base / ref).lexically_normal().string();
}

std::string referencePathForRona(const std::string& ronaProjectPath, const std::string& rsmPath) {
    if (rsmPath.empty()) return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path ronaDir = fs::path(ronaProjectPath).parent_path();
    fs::path absoluteRsm = fs::weakly_canonical(fs::path(rsmPath), ec);
    if (ec) absoluteRsm = fs::absolute(fs::path(rsmPath), ec);
    if (ronaDir.empty()) return rsmPath;
    fs::path absoluteDir = fs::weakly_canonical(ronaDir, ec);
    if (ec) absoluteDir = fs::absolute(ronaDir, ec);
    fs::path relative = absoluteRsm.lexically_relative(absoluteDir);
    const std::string generic = relative.generic_string();
    if (!relative.empty() && generic.rfind("..", 0) != 0) return generic;
    return absoluteRsm.generic_string();
}

bool patchScreenVirtual(StageProject& project, uint64_t screenId) {
    for (ScreenDef& screen : project.displays) {
        if (screen.id != screenId) continue;
        screen.outputType = ScreenOutputType::Virtual;
        screen.outputName = screen.name;
        normalizeProject(project);
        return true;
    }
    return false;
}

bool patchScreenStream(StageProject& project, uint64_t screenId, ScreenOutputType type,
                       const std::string& streamName) {
    if (type != ScreenOutputType::Spout && type != ScreenOutputType::Ndi &&
        type != ScreenOutputType::Virtual)
        return false;
    for (ScreenDef& screen : project.displays) {
        if (screen.id != screenId) continue;
        screen.outputType = type;
        // Virtual outputs are internal screens named after the screen; Spout/NDI streams
        // default to the screen name unless an explicit sender name was supplied.
        screen.outputName = (type == ScreenOutputType::Virtual || streamName.empty())
                                ? screen.name
                                : streamName;
        normalizeProject(project);
        return true;
    }
    return false;
}

bool patchScreenDisplay(StageProject& project, uint64_t screenId, const DisplayDef& display) {
    ScreenDef* target = nullptr;
    for (ScreenDef& screen : project.displays)
        if (screen.id == screenId) target = &screen;
    if (!target) return false;
    // One physical output belongs to at most one screen: release other screens using it.
    for (ScreenDef& other : project.displays) {
        if (other.id == target->id) continue;
        if (other.outputType == ScreenOutputType::Display && other.index == display.index) {
            other.outputType = ScreenOutputType::Virtual;
            other.outputName = other.name;
            other.primary = false;
        }
    }
    target->outputType = ScreenOutputType::Display;
    target->outputName = display.name;
    target->index = display.index;
    target->x = display.x;
    target->y = display.y;
    target->width = display.width > 0 ? display.width : d::kScreenWidth;
    target->height = display.height > 0 ? display.height : d::kScreenHeight;
    target->enabled = true;
    target->primary = display.primary;
    normalizeProject(project);
    return true;
}

void syncDisplayTopology(StageProject& project, const std::vector<DisplayDef>& topology) {
    // Existing Display-patched screens follow the live monitor geometry; unassigned
    // monitors are NOT turned into screens automatically. Screens are patched explicitly
    // from the Screen right-click menu (default output type is Virtual Output).
    for (DisplayDef& existing : project.displays) {
        if (existing.outputType != ScreenOutputType::Display) continue;
        const DisplayDef* match = nullptr;
        for (const DisplayDef& reported : topology) {
            if (existing.index == reported.index ||
                (!reported.name.empty() && existing.name == reported.name)) {
                match = &reported;
                break;
            }
        }
        if (match) {
            existing.name = match->name.empty() ? existing.name : match->name;
            existing.index = match->index;
            existing.x = match->x;
            existing.y = match->y;
            existing.width = match->width;
            existing.height = match->height;
            existing.enabled = true;
            existing.primary = match->primary;
            if (!match->outputName.empty()) existing.outputName = match->outputName;
        } else {
            existing.enabled = false;
        }
    }
    normalizeProject(project);
}

RectF screenStageRect(const ScreenDef& screen, const StageDef& stage) {
    const float sw = static_cast<float>(std::max(1, stage.canvasWidth));
    const float sh = static_cast<float>(std::max(1, stage.canvasHeight));
    const float scaleX = std::isfinite(screen.stageScaleX) && screen.stageScaleX > 0.0f
                             ? screen.stageScaleX
                             : 1.0f;
    const float scaleY = std::isfinite(screen.stageScaleY) && screen.stageScaleY > 0.0f
                             ? screen.stageScaleY
                             : 1.0f;
    const float dw = std::max(1.0f, static_cast<float>(std::max(1, screen.width)) * scaleX);
    const float dh = std::max(1.0f, static_cast<float>(std::max(1, screen.height)) * scaleY);
    const float sx = std::isfinite(screen.stageX) ? screen.stageX : 0.0f;
    const float sy = std::isfinite(screen.stageY) ? screen.stageY : 0.0f;
    return RectF{sx / sw, sy / sh, dw / sw, dh / sh};
}

std::array<Point2f, 4> screenStageCorners(const ScreenDef& screen, const StageDef& stage) {
    const RectF r = screenStageRect(screen, stage);
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const float rad = (std::isfinite(screen.stageRotationDeg) ? screen.stageRotationDeg : 0.0f) *
                      3.14159265358979323846f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = r.w * 0.5f, hh = r.h * 0.5f;
    const std::array<Point2f, 4> local{{{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}}};
    std::array<Point2f, 4> out{};
    for (size_t i = 0; i < 4; ++i) {
        out[i] = Point2f{cx + local[i].x * c - local[i].y * s,
                         cy + local[i].x * s + local[i].y * c};
    }
    return out;
}

void syncScreenSlicesToStageTransform(StageProject& project, uint64_t screenId,
                                      const RectF& oldStageRect, float oldRotationDeg) {
    const StageDef* stage = activeStage(project);
    if (!stage || screenId == 0) return;
    const ScreenDef* screen = nullptr;
    for (const ScreenDef& s : project.displays)
        if (s.id == screenId) screen = &s;
    if (!screen) return;
    const RectF newRect = screenStageRect(*screen, *stage);
    const float oldW = std::max(1e-5f, oldStageRect.w);
    const float oldH = std::max(1e-5f, oldStageRect.h);
    const float oldCx = oldStageRect.x + oldStageRect.w * 0.5f;
    const float oldCy = oldStageRect.y + oldStageRect.h * 0.5f;
    const float newCx = newRect.x + newRect.w * 0.5f;
    const float newCy = newRect.y + newRect.h * 0.5f;
    const float oldRad = oldRotationDeg * 3.14159265358979323846f / 180.0f;
    const float newRad = screen->stageRotationDeg * 3.14159265358979323846f / 180.0f;
    const float oc = std::cos(oldRad), os = std::sin(oldRad);
    const float nc = std::cos(newRad), ns = std::sin(newRad);
    auto remapPoint = [&](Point2f p) {
        const float dx = p.x - oldCx;
        const float dy = p.y - oldCy;
        const float lu = (dx * oc + dy * os) / oldW;
        const float lv = (-dx * os + dy * oc) / oldH;
        const float nx = lu * newRect.w;
        const float ny = lv * newRect.h;
        return Point2f{newCx + nx * nc - ny * ns, newCy + nx * ns + ny * nc};
    };
    const float scaleW = newRect.w / oldW;
    const float scaleH = newRect.h / oldH;
    const float deltaRot = screen->stageRotationDeg - oldRotationDeg;
    for (SliceDef& slice : project.slices) {
        if (slice.screenId != screenId) continue;
        RectF& r = slice.input.region;
        const Point2f center = remapPoint({r.x + r.w * 0.5f, r.y + r.h * 0.5f});
        r.w = std::max(d::kMinRectSize, r.w * scaleW);
        r.h = std::max(d::kMinRectSize, r.h * scaleH);
        r.x = center.x - r.w * 0.5f;
        r.y = center.y - r.h * 0.5f;
        slice.input.rotationDeg += deltaRot;
        for (Point2f& p : slice.input.polygon) p = remapPoint(p);
    }
}

void matchScreenSlicesToDisplay(StageProject& project, uint64_t screenId) {
    const StageDef* stage = activeStage(project);
    if (!stage || screenId == 0) return;
    const ScreenDef* screen = nullptr;
    for (const ScreenDef& s : project.displays)
        if (s.id == screenId) screen = &s;
    if (!screen) return;
    const RectF rect = screenStageRect(*screen, *stage);
    const auto corners = screenStageCorners(*screen, *stage);
    bool any = false;
    for (SliceDef& slice : project.slices) {
        if (slice.screenId != screenId) continue;
        any = true;
        slice.input.region = rect;
        slice.input.rotationDeg = screen->stageRotationDeg;
        if (slice.input.mode == RegionMode::Polygon) {
            slice.input.polygon.assign(corners.begin(), corners.end());
        }
    }
    if (!any) {
        SliceDef slice;
        slice.id = project.nextId++;
        slice.name = screen->name + " Slice";
        slice.screenId = screenId;
        slice.zOrder = 0;
        for (const SliceDef& existing : project.slices)
            slice.zOrder = std::max(slice.zOrder, existing.zOrder + 1);
        slice.input.mode = RegionMode::Rect;
        slice.input.region = rect;
        slice.input.rotationDeg = screen->stageRotationDeg;
        project.slices.push_back(slice);
    }
}

} // namespace rona::stage
