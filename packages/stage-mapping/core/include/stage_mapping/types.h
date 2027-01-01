#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace rona::stage {

/// CPU-side RGBA8 frame shared by all three pipeline tabs:
/// Stage -> Input Selection -> Output Transformation -> Screen.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;

    bool valid() const {
        return width > 0 && height > 0 &&
               rgba.size() >= static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    }
    void allocate(int w, int h, uint8_t r = 0, uint8_t g = 0, uint8_t b = 0, uint8_t a = 255) {
        width = w > 0 ? w : 0;
        height = h > 0 ? h : 0;
        rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            rgba[i] = r;
            rgba[i + 1] = g;
            rgba[i + 2] = b;
            rgba[i + 3] = a;
        }
    }
    void clear() {
        width = 0;
        height = 0;
        rgba.clear();
    }
};

struct Rgba {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

struct Point2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 1.0f;
    float h = 1.0f;
};

enum class SourceKind {
    RonaOutput = 0,
    Spout = 1,
    Ndi = 2,
    Capture = 3,
    WebRtmp = 4,
    /// Internal dummy pattern used by standalone mode (works without RONA).
    TestPattern = 5,
    /// Local image or video file decoded by the Media receiver (FFmpeg / image loader).
    Media = 6,
};

enum class SourceStatus {
    Live = 0,
    Stale = 1,
    Disconnected = 2,
};

enum class FallbackPolicy {
    HoldLastFrame = 0,
    Black = 1,
};

enum class BlendMode {
    Normal = 0,
    Add = 1,
    Multiply = 2,
    Screen = 3,
};

enum class ScreenOutputType {
    Display = 0,
    Spout = 1,
    Ndi = 2,
    Virtual = 3,
};

enum class RegionMode {
    Rect = 0,
    Polygon = 1,
};

/// WATCHOUT-style per-display diagnostic output modes. Runtime-only (never saved in .rsm).
enum class TestPatternMode {
    None = 0,    ///< normal show output
    Muted = 1,   ///< black; timeline/source keeps running
    White = 2,   ///< full white field bypassing warp/mask pipeline
    Masked = 3,  ///< white field through warp/mask/soft-edge pipeline
    Pattern = 4, ///< built-in alignment grid through full pipeline
};

const char* testPatternModeLabel(TestPatternMode mode);

SourceKind sourceKindFromString(const std::string& value);
std::string sourceKindToString(SourceKind kind);
const char* sourceKindLabel(SourceKind kind);
SourceStatus sourceStatusFromString(const std::string& value);
std::string sourceStatusToString(SourceStatus status);
const char* sourceStatusLabel(SourceStatus status);
FallbackPolicy fallbackFromString(const std::string& value);
std::string fallbackToString(FallbackPolicy policy);
BlendMode blendFromString(const std::string& value);
std::string blendToString(BlendMode mode);
ScreenOutputType screenOutputFromString(const std::string& value);
std::string screenOutputToString(ScreenOutputType type);
const char* screenOutputLabel(ScreenOutputType type);
RegionMode regionModeFromString(const std::string& value);
std::string regionModeToString(RegionMode mode);

// ---------------------------------------------------------------------------
// Tab 1 — Stage Composition
// ---------------------------------------------------------------------------

struct SourceDef {
    uint64_t id = 0;
    std::string name = "Dummy Pattern";
    SourceKind kind = SourceKind::TestPattern;
    /// Native locator: Spout sender name, capture device, Web/RTMP URL, or `shm:<channel>`.
    std::string locator;
    FallbackPolicy fallback = FallbackPolicy::HoldLastFrame;
    int staleTimeoutMs = 1500;
    bool enabled = true;
};

/// One source instance placed on the Stage canvas. Multiple layers referencing the same
/// sourceId share one cached frame (instancing without VRAM duplication).
/// Source crop (OBS-style Crop Left/Right/Top/Bottom), normalized 0..1 of the source
/// frame. Cropping cuts source pixels without stretching the remaining region.
struct CropDef {
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};

struct LayerDef {
    uint64_t id = 0;
    std::string name = "Layer";
    uint64_t sourceId = 0;
    int zOrder = 0;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    /// Destination rectangle in normalized Stage coordinates.
    RectF dest{0.0f, 0.0f, 1.0f, 1.0f};
    float rotationDeg = 0.0f;
    CropDef crop;
    bool flipH = false;
    bool flipV = false;
    bool visible = true;
};

/// One Stage = an OBS-style scene/composite: its own canvas resolution, background and
/// layer stack referencing shared project sources. Users add/switch/duplicate stages.
struct StageDef {
    uint64_t id = 0;
    std::string name = "Stage 1";
    int canvasWidth = 1920;
    int canvasHeight = 1080;
    Rgba background{0, 0, 0, 255};
    std::vector<LayerDef> layers;
};

// ---------------------------------------------------------------------------
// Masks & warping (shared by Input Selection and Output Transformation)
// ---------------------------------------------------------------------------

/// Closed polygon/bezier mask in normalized 0..1 coordinates of its owner space.
/// Input mask lives in slice-local input UV; Output masks live in Screen raster UV.
struct MaskDef {
    bool enabled = false;
    bool invert = false;
    bool bezier = false;
    std::vector<Point2f> points;
};

struct WarpMesh {
    int cols = 0;
    int rows = 0;
    /// Normalized UV offsets per grid node (cols * rows).
    std::vector<Point2f> offsets;
    /// false = linear interpolation; true = cubic Bezier patches (grid sizes 4/7/10...)
    /// with Catmull-Rom fallback, adapted from openVJ's warp PointMode.
    bool bezier = false;
};

struct EdgeBlend {
    /// Normalized edge width (0..0.5) of slice local UV space.
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
    float gamma = 2.2f;
    /// Resolume/openVJ soft-edge curve: Paul Bourke ramp power and midpoint luminance.
    float power = 2.0f;
    float luminance = 0.5f;
    /// When true, widths derive automatically from overlaps between this slice's Stage
    /// input region and other enabled slices (Resolume-style Soft Edge, as in openVJ).
    bool autoOverlap = false;
};

// ---------------------------------------------------------------------------
// Tab 2 — Input Selection (slice region taken from the Stage raster)
// ---------------------------------------------------------------------------

struct InputSelection {
    RegionMode mode = RegionMode::Rect;
    /// Rect region in normalized Stage coordinates. Polygon mode uses `polygon` and
    /// derives its bounding box for sampling.
    RectF region{0.0f, 0.0f, 1.0f, 1.0f};
    std::vector<Point2f> polygon;
    float rotationDeg = 0.0f;
    MaskDef mask;
    /// Advanced routing: default false = take from the Stage raster; true = take directly
    /// from one Stage layer (bypasses the Stage composition blend).
    bool useStageLayer = false;
    uint64_t stageLayerId = 0;
    bool bypass = false;
    bool solo = false;
};

// ---------------------------------------------------------------------------
// Tab 3 — Output Transformation (placement/warp on the Screen raster)
// ---------------------------------------------------------------------------

struct ColorCorrection {
    float brightness = 1.0f;
    float contrast = 1.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
};

struct OutputTransform {
    /// Placement transform in normalized Screen coordinates around the screen center.
    float x = 0.0f;
    float y = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float rotationDeg = 0.0f;
    /// Perspective (keystone) quad in normalized Screen coordinates: TL, TR, BR, BL.
    std::array<Point2f, 4> perspective{Point2f{0.0f, 0.0f}, Point2f{1.0f, 0.0f},
                                       Point2f{1.0f, 1.0f}, Point2f{0.0f, 1.0f}};
    WarpMesh mesh;
    std::vector<MaskDef> masks;
    bool flipH = false;
    bool flipV = false;
    ColorCorrection color;
    EdgeBlend blend;
    bool blackBg = false;
    bool isKey = false;
};

struct SliceDef {
    uint64_t id = 0;
    std::string name = "Slice";
    uint64_t screenId = 0;
    int zOrder = 0;
    bool enabled = true;
    InputSelection input;
    OutputTransform output;
};

// ---------------------------------------------------------------------------
// Screens (outputs)
// ---------------------------------------------------------------------------

struct ScreenAdjustments {
    float opacity = 1.0f;
    float brightness = 1.0f;
    float contrast = 1.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
};

struct ScreenDef {
    uint64_t id = 0;
    std::string name = "Screen 1";
    int index = 0;
    int x = 0;
    int y = 0;
    int width = 1920;
    int height = 1080;
    bool enabled = true;
    bool primary = false;
    ScreenOutputType outputType = ScreenOutputType::Display;
    std::string outputName;
    ScreenAdjustments adjustments;
    int delayMs = 0;
    /// Input-tab placement of this Display on the active Stage canvas (in Stage pixels).
    /// At scale (1, 1) the Display uses its native pixel resolution (`width x height`), so
    /// the Stage can be larger or smaller than the Display.
    float stageX = 0.0f;
    float stageY = 0.0f;
    float stageScaleX = 1.0f;
    float stageScaleY = 1.0f;
    float stageRotationDeg = 0.0f;
};

/// Backward-compatible alias for code/tests that used the old DisplayDef name.
using DisplayDef = ScreenDef;

/// Phase 2 (opt-in) camera-based projector stacking contract stored in .rsm.
struct ProjectorFineTune {
    uint64_t displayId = 0;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float brightness = 1.0f;
    float contrast = 1.0f;
};

struct ProjectorStackingConfig {
    bool enabled = false;
    uint64_t referenceDisplayId = 0;
    uint64_t cameraSourceId = 0;
    std::string markerId = "stage-marker";
    bool locked = true;
    std::vector<ProjectorFineTune> fineTune;
};

// ---------------------------------------------------------------------------
// Project (.rsm v3): Stages (OBS-style scenes) + Input Selection + Screens/Output
// ---------------------------------------------------------------------------

struct StageProject {
    int formatVersion = 3;
    std::string name = "Rona Display";
    bool showCalibration = true;
    bool holdLastFrameOnExit = true;
    /// Default Stage input toggles: Rona (default) stretches RONA output to the Stage
    /// canvas; Test Card (Dummy) shows the built-in test card. The RONA Output receiver
    /// is enabled by default so Output to Stage is picked up immediately; users uncheck
    /// Rona if they want to use Add Source instead.
    bool useRonaDefault = true;
    bool useTestCard = false;
    /// Shared source pool (Dummy/Spout/NDI/Capture/Web/RTMP/Rona Output).
    std::vector<SourceDef> sources;
    /// OBS-style scenes: each stage has its own canvas + layer stack.
    std::vector<StageDef> stages;
    uint64_t activeStageId = 0;
    // Tab 2/3 — Slices (input from active Stage) and outputs
    std::vector<SliceDef> slices;
    std::vector<ScreenDef> displays; // serialized as "screens"; kept named displays in C++
    ProjectorStackingConfig projectorStacking;
    uint64_t nextId = 1;
};

StageDef* activeStage(StageProject& project);
const StageDef* activeStage(const StageProject& project);
StageDef& ensureActiveStage(StageProject& project);

StageProject makeDefaultProject();
void normalizeProject(StageProject& project);
std::vector<std::string> validateProject(const StageProject& project);

/// Mask preset helpers used by the UI.
MaskDef makeMaskPreset(const std::string& presetName);
std::vector<Point2f> maskPresetPoints(const std::string& presetName);

} // namespace rona::stage
