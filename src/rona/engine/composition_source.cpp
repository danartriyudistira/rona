#include "rona/engine/composition_source.h"
#include "rona/engine/mix_state.h"

#if defined(RONA_HAVE_OBS)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <obs.h>
#include <util/bmem.h>
#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>

#include "rona/domain/exe_path.h"
#include "rona/domain/platform_sources.h"
#include "rona/domain/model.h"
#include "nodes/core/node_graph.h"
#include "rona/domain/transform.h"
#include "rona/engine/audio_engine.h"
#include "media/audio_fft.h"
#include "extensions/effect/effect_filter.h"
#include "rona/engine/html_server.h"
#include "rona/engine/media_source.h"
#include "rona/engine/mix_state.h"
#include "nodes/runtime/node_graph_source.h"
#include "rona/platform/perf_metrics.h"
#include "rona/platform/spout_sender.h"
#if defined(RONA_HAVE_DISPLAY)
#include "stage_mapping/source.h"
#endif
#endif

namespace rona::render {

#if defined(RONA_HAVE_OBS)
namespace {

MixState* g_mix = nullptr;

std::vector<struct CompositionStub*> g_contexts;
std::mutex g_contextsMutex;
std::unordered_map<uint64_t, std::string> g_proxies;
std::mutex g_proxiesMutex;

struct NativeFftProbe {
    uint64_t clipId = 0;
    media::FftAnalyzer analyzer{48000};
    std::mutex mutex;
};
std::unordered_map<obs_source_t*, std::shared_ptr<NativeFftProbe>> g_fftProbes;
std::mutex g_fftProbesMutex;

/// Mutes clips that left the output, on the OBS video thread instead of the UI thread.
void drainPendingSilenceClips(MixState* mix) {
    if (!mix) return;
    std::vector<uint64_t> ids;
    {
        std::lock_guard<std::recursive_mutex> lock(mix->mutex);
        ids.swap(mix->pendingSilenceClips);
    }
    for (uint64_t id : ids) silenceClip(id);
}

void onNativeAudioCapture(void* param, obs_source_t* source, const struct audio_data* data,
                          bool muted) {
    auto* probe = static_cast<NativeFftProbe*>(param);
    if (!probe || !data || data->frames == 0 || !data->data[0]) return;
    std::array<float, 3> bands{0.0f, 0.0f, 0.0f};
    {
        std::lock_guard<std::mutex> lock(probe->mutex);
        if (muted || (source && obs_source_muted(source))) {
            probe->analyzer.decay(0.80f);
        } else {
            const float vol = source ? obs_source_get_volume(source) : 1.0f;
            const auto* left = reinterpret_cast<const float*>(data->data[0]);
            const auto* right = reinterpret_cast<const float*>(data->data[1]);
            probe->analyzer.pushStereoPlanar(left, right, static_cast<int>(data->frames), vol);
        }
        bands = probe->analyzer.bands();
    }
    if (g_mix && probe->clipId != 0) {
        std::lock_guard<std::mutex> lock(g_mix->nativeFftMutex);
        g_mix->nativeClipFft[probe->clipId] = bands;
    }
}

void attachNativeFftProbe(uint64_t clipId, obs_source_t* source) {
    if (!source || clipId == 0) return;
    if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO)) return;
    auto probe = std::make_shared<NativeFftProbe>();
    probe->clipId = clipId;
    {
        std::lock_guard<std::mutex> lock(g_fftProbesMutex);
        g_fftProbes[source] = probe;
    }
    obs_source_add_audio_capture_callback(source, &onNativeAudioCapture, probe.get());
}

void detachNativeFftProbe(obs_source_t* source) {
    if (!source) return;
    std::shared_ptr<NativeFftProbe> probe;
    {
        std::lock_guard<std::mutex> lock(g_fftProbesMutex);
        const auto it = g_fftProbes.find(source);
        if (it == g_fftProbes.end()) return;
        probe = std::move(it->second);
        g_fftProbes.erase(it);
    }
    if (probe) {
        obs_source_remove_audio_capture_callback(source, &onNativeAudioCapture, probe.get());
    }
}

/// Lightweight snapshot of a clip's effect chain used by the post-transform compositor.
/// Stored per LayerSlot so the outgoing clip in a transition keeps its own post effects
/// while the incoming clip uses its own chain; layer effects run afterwards once on the mix.
struct ClipFxSnapshot {
    uint64_t clipId = 0;
    std::vector<core::Effect> effects;
    int preTransformCount = 0;
};

ClipFxSnapshot makeClipFxSnapshot(const core::Clip& clip) {
    ClipFxSnapshot snapshot;
    snapshot.clipId = clip.id;
    snapshot.effects = clip.effects;
    snapshot.preTransformCount = core::clipPreTransformCount(clip);
    return snapshot;
}

inline bool snapshotDiffers(const ClipFxSnapshot& snapshot, const core::Clip& clip) {
    return snapshot.clipId != clip.id || snapshot.preTransformCount != clip.pre_transform_count ||
           snapshot.effects != clip.effects;
}

struct CompositionStub {
    obs_source_t* self = nullptr; ///< owning OBS source; used for safe cross-thread lifetime refs
    uint32_t width = 1280;
    uint32_t height = 720;
    double time = 0.0;

    // Benchmark
    bool bench = false;
    std::vector<gs_texture_t*> benchTex;
    std::vector<uint8_t> benchBuf;
    double nextLog = 0.0;

    // Scene compositor: one item per layer, plus an outgoing item during a fade.
    obs_scene_t* scene = nullptr;
    obs_source_t* sceneSrc = nullptr;

    // Last transform written to a scene item, so a static clip does not call six OBS
    // setters every frame. Invalidated whenever the item is created or replaced.
    struct TransformCache {
        bool valid = false;
        core::TransformRect rect;
        float anchorX = 0.0f;
        float anchorY = 0.0f;
        bool flipH = false;
        bool flipV = false;
        float srcW = 0.0f;
        float srcH = 0.0f;
    };

    struct LayerSlot {
        obs_sceneitem_t* item = nullptr;
        obs_source_t* source = nullptr;
        uint64_t generation = 0;
        double fadeStart = 0.0;
        double fadeDur = 0.0;
        TransformCache transformCache;

        obs_sceneitem_t* oldItem = nullptr;
        obs_source_t* oldSource = nullptr;
        double oldStart = 0.0;
        double oldDur = 0.0;

        float lastOpacity = -1.0f;
        float lastOldOpacity = -1.0f;
        double triggerTime = 0.0; ///< when the current item started (envelope trigger)

        // Cached clip video properties so scene items are only touched on change.
        int clipW = -1;
        int clipH = -1;
        int clipResize = -1;
        bool clipFlipH = false;
        bool clipFlipV = false;
        core::BlendMode lastBlend = core::BlendMode::Normal;
        bool hasLastBlend = false;
        bool isolationBlend = false;

        // Cached colour-channel multipliers for the colour correction filter.
        std::array<bool, 4> lastChannels{true, true, true, true};
        bool hasLastChannels = false;

        // Per-clip effect snapshots for the crossfade-aware post-FX compositor.
        ClipFxSnapshot clipFx;
        ClipFxSnapshot oldClipFx;
    };
    std::vector<LayerSlot> slots;

    struct VideoEntry {
        obs_source_t* src = nullptr;
        double lastUsed = 0.0;
        std::string sourceKey; ///< effective OBS source id used to create `src`
    };
    std::unordered_map<uint64_t, VideoEntry> videos;
    std::mutex videosMutex;
    std::unordered_map<obs_source_t*, obs_source_t*> filters; // source -> opacity filter
    double nextEvict = 0.0;
    uint64_t seenReset = 0;
    uint64_t seenUpdates = 0;

    // Fallback ISF fixture
    gs_effect_t* effect = nullptr;
    bool effectTried = false;
    gs_effect_t* solidFx = nullptr;

    // Preview monitor context (a second instance of this source).
    bool isPreview = false;
    obs_source_t* previewShown = nullptr;
    uint64_t previewGen = 0;
    obs_scene_t* previewScene = nullptr;
    obs_source_t* previewSceneSrc = nullptr;
    obs_sceneitem_t* previewItem = nullptr;
    uint64_t previewItemClipId = 0;
    obs_source_t* previewBorrowed = nullptr; ///< re-used output source (owns one ref)
    std::array<bool, 4> previewChannels{true, true, true, true};
    bool previewHasChannels = false;
    float previewLastOpacity = -1.0f;
    int previewClipW = -1;
    int previewClipH = -1;
    int previewClipResize = -1;
    bool previewFlipH = false;
    bool previewFlipV = false;
    TransformCache previewTransform;

    // Thumbnail capture: an off-screen scene with a single fitted item.
    obs_scene_t* thumbScene = nullptr;
    obs_source_t* thumbSceneSrc = nullptr;
    obs_sceneitem_t* thumbItem = nullptr;
    gs_texrender_t* thumbTr = nullptr;
    gs_stagesurf_t* thumbStage = nullptr;
    std::unordered_map<uint64_t, double> captured;
    /// Clips whose capture was scheduled but whose source has not produced a frame yet.
    std::unordered_map<uint64_t, double> thumbPending;
    std::unordered_map<uint64_t, int> thumbAttempts;
    std::unordered_set<uint64_t> htmlPosters;

    /// Canvas render target. The composition is composed here at the project resolution and
    /// every monitor/output only presents this texture, so a window can never stretch the
    /// composition. `canvasFrame` caches it for one video frame: the preview and the program
    /// monitor share a single scene render.
    gs_texrender_t* canvasTr = nullptr;
    gs_texrender_t* customBlendLayerTr = nullptr;
    gs_texrender_t* customBlendPingTr = nullptr;
    /// Composition effect ping-pong targets and the texture monitors should present (the
    /// input itself when no composition effect is active).
    gs_texrender_t* canvasFxTr[2] = {nullptr, nullptr};
    /// Post-transform clip/layer effect targets and transparent single-layer render targets.
    gs_texrender_t* layerFxTr[2] = {nullptr, nullptr};
    gs_texrender_t* clipFxTr[2] = {nullptr, nullptr};
    gs_texrender_t* oldClipFxTr[2] = {nullptr, nullptr};
    gs_texrender_t* layerSceneTr = nullptr;
    gs_texrender_t* layerClipTr = nullptr;
    gs_texrender_t* layerMixTr = nullptr;
    gs_texture_t* canvasOutput = nullptr;
    uint64_t canvasFrame = 0;
    bool canvasFrameValid = false;
    /// Idle fast path: the last canvas render was a plain empty composition (no active
    /// layer clips, transitions, effects or preview). While that stays true the cached
    /// texture is reused without GPU passes or a Syphon republish.
    bool canvasIdleCached = false;
    uint32_t canvasTexW = 0;
    uint32_t canvasTexH = 0;
    /// Program (taken) canvas: a second scene built from the snapshot, so preview edits do
    /// not leak to the output. Sources are shared with the preview scene.
    obs_scene_t* programScene = nullptr;
    obs_source_t* programSceneSrc = nullptr;
    std::vector<LayerSlot> programSlots;
    gs_texrender_t* programTr = nullptr;
    gs_texrender_t* programBlendTr = nullptr;
    gs_texrender_t* programFxTr[2] = {nullptr, nullptr};
    gs_texture_t* programOutput = nullptr;
    uint64_t programFrame = 0;
    bool programFrameValid = false;
    uint64_t programGeneration = 0;
    /// Last look (opacity + channel multiply) written on each source. Shared by both canvases:
    /// the same source can be on screen twice with different values, so the writer checks
    /// against this record instead of a per-slot cache.
    struct SourceLook {
        float opacity = -1.0f;
        uint32_t multiply = 0;
        bool cooked = false; ///< cooked HAP source: full-canvas, ignores graph updates
    };
    std::unordered_map<obs_source_t*, SourceLook> sourceLooks;
    /// Verified cook key cache (video thread only): clip id -> key accepted for playback.
    std::unordered_map<uint64_t, std::string> cookVerified;

    /// Live-mode preview: an isolated scene with only the selected clip, rendered in canvas
    /// space so its transform reads exactly like it does in the composition.
    obs_scene_t* selectionScene = nullptr;
    obs_source_t* selectionSceneSrc = nullptr;
    obs_sceneitem_t* selectionItem = nullptr;
    obs_source_t* selectionSource = nullptr;
    TransformCache selectionTransform;
    gs_texrender_t* selectionTr = nullptr;
    uint64_t selectionFrame = 0;
    bool selectionFrameValid = false;
    /// Composition size. Transforms are stored in these units.
    float compW = 1280.0f;
    float compH = 720.0f;
    /// Timestamp of the last freshly composed canvas frame, for perf frame pacing telemetry.
    std::chrono::steady_clock::time_point lastPerfCanvas{};
};

const char* kSolidEffect = R"(
uniform float4x4 ViewProj;
uniform float4 color;

struct VertInOut {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertInOut VSDefault(VertInOut vert_in)
{
    VertInOut vert_out;
    vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
    vert_out.uv  = vert_in.uv;
    return vert_out;
}

float4 PSSolid(VertInOut vert_in) : TARGET
{
    return color;
}

technique Draw
{
    pass
    {
        vertex_shader = VSDefault(vert_in);
        pixel_shader  = PSSolid(vert_in);
    }
}
)";

matrix4 orthoFor(float w, float h) {
    matrix4 m{};
    m.x.x = 2.0f / w;
    m.y.y = -2.0f / h;
    m.z.z = 1.0f;
    m.t.x = -1.0f;
    m.t.y = 1.0f;
    m.t.w = 1.0f;
    return m;
}

/// One oriented rectangle in view pixels. Used for the transform gizmo's outline, handles
/// and its centre cross.
void gizmoQuad(CompositionStub* ctx, const matrix4& ortho, float cx, float cy, float w,
               float h, float angle, const vec4& color) {
    if (!ctx->solidFx)
        ctx->solidFx = gs_effect_create(kSolidEffect, "rona_solid.effect", nullptr);
    if (!ctx->solidFx) return;
    gs_effect_set_matrix4(gs_effect_get_param_by_name(ctx->solidFx, "ViewProj"), &ortho);
    gs_effect_set_vec4(gs_effect_get_param_by_name(ctx->solidFx, "color"), &color);
    gs_technique_t* tech = gs_effect_get_technique(ctx->solidFx, "Draw");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    gs_matrix_push();
    gs_matrix_translate3f(cx, cy, 0.0f);
    gs_matrix_rotaa4f(0.0f, 0.0f, 1.0f, angle);
    gs_matrix_translate3f(-w * 0.5f, -h * 0.5f, 0.0f);
    gs_draw_sprite(nullptr, 0,
                   static_cast<uint32_t>(std::max<float>(1.0f, w)),
                   static_cast<uint32_t>(std::max<float>(1.0f, h)));
    gs_matrix_pop();
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
}

/// Selection box + scale handles for the clip being transformed, drawn in view pixels
/// (`ox,oy` = canvas origin inside the view, `kx,ky` = canvas to view scale).
void drawTransformGizmo(CompositionStub* ctx, const core::TransformRect& rect,
                        const matrix4& ortho, float ox, float oy, float kx, float ky, int hover,
                        int drag) {
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;

    const float cx = ox + rect.cx * kx;
    const float cy = oy + rect.cy * ky;
    const float w = rect.w * kx;
    const float h = rect.h * ky;
    const float angle = rect.rotation * 3.14159265358979323846f / 180.0f;
    const float cs = std::cos(angle);
    const float sn = std::sin(angle);

    vec4 outline;
    vec4_set(&outline, 1.0f, 0.17f, 0.13f, 0.95f);
    vec4 handle;
    vec4_set(&handle, 1.0f, 0.17f, 0.13f, 1.0f);
    vec4 active;
    vec4_set(&active, 1.0f, 1.0f, 1.0f, 1.0f);

    auto rotate = [&](float lx, float ly) {
        return core::TransformPoint{cx + lx * cs - ly * sn, cy + lx * sn + ly * cs};
    };

    // Outline: four thin quads so it follows the rotation.
    const float t = 2.0f;
    const core::TransformPoint top = rotate(0.0f, -h * 0.5f);
    gizmoQuad(ctx, ortho, top.x, top.y, w, t, angle, outline);
    const core::TransformPoint bottom = rotate(0.0f, h * 0.5f);
    gizmoQuad(ctx, ortho, bottom.x, bottom.y, w, t, angle, outline);
    const core::TransformPoint left = rotate(-w * 0.5f, 0.0f);
    gizmoQuad(ctx, ortho, left.x, left.y, t, h, angle, outline);
    const core::TransformPoint right = rotate(w * 0.5f, 0.0f);
    gizmoQuad(ctx, ortho, right.x, right.y, t, h, angle, outline);

    // Handles: small squares, axis aligned to the screen so they stay easy to hit.
    constexpr float kHandle = 9.0f;
    for (core::TransformHandle which : core::kTransformHandles) {
        const core::TransformPoint point = core::handlePosition(rect, which);
        const bool highlighted = static_cast<int>(which) == hover ||
                                 static_cast<int>(which) == drag;
        gizmoQuad(ctx, ortho, ox + point.x * kx, oy + point.y * ky, kHandle, kHandle, 0.0f,
                  highlighted ? active : handle);
    }
}

obs_source_t* createVideoSource(const std::string& path, const std::string& name) {
    obs_data_t* settings = obs_data_create();
    obs_data_set_bool(settings, "is_local_file", true);
    obs_data_set_string(settings, "local_file", path.c_str());
    obs_data_set_bool(settings, "looping", true);
    obs_data_set_bool(settings, "restart_on_activate", false);
    obs_data_set_bool(settings, "clear_on_media_end", false);
    obs_data_set_bool(settings, "hw_decode", true);
    obs_source_t* source = obs_source_create_private("ffmpeg_source", name.c_str(), settings);
    obs_data_release(settings);
    return source;
}

std::string sourcePath(const core::json& source) {
    if (!source.is_object()) return {};
    const auto it = source.find("path");
    if (it == source.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

std::string sourceType(const core::json& source) {
    if (!source.is_object()) return {};
    const auto it = source.find("type");
    if (it == source.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

/// The OBS source id behind a clip source, or empty for unsupported kinds.
std::string sourceId(const core::json& source) {
    const std::string type = sourceType(source);
    if (type == "video") return "ffmpeg_source";
    if (type == "image") return "image_source";
    if (type == "camera") return platform_sources::kCamera;
    if (type == "obs") {
        const auto it = source.find("id");
        if (it != source.end() && it->is_string()) return it->get<std::string>();
    }
    return {};
}

/// True only when some modulation needs the media playhead progress each frame. Querying
/// obs_source_media_get_time/duration for every media layer every frame is costly and
/// unnecessary for clips without Clip Position modulation.
bool clipNeedsMediaProgress(const core::Clip& clip) {
    for (const auto& [key, cfg] : clip.modulation) {
        (void)key;
        if (cfg.mode == core::ModMode::ClipPosition) return true;
    }
    return false;
}

/// True when any effect parameter (including effect mix) in the chain uses Clip Position.
bool effectsNeedClipProgress(const std::vector<core::Effect>& effects) {
    for (const core::Effect& fx : effects) {
        if (fx.mix.mod_config.mode == core::ModMode::ClipPosition) return true;
        for (const auto& [key, param] : fx.params) {
            (void)key;
            if (param.mod_config.mode == core::ModMode::ClipPosition) return true;
        }
    }
    return false;
}

bool isObsClip(const core::json& source) {
    const std::string type = sourceType(source);
    return type == "video" || type == "image" || type == "camera" || type == "obs";
}

/// Clip-aware variant: pure MIDI clips have no OBS media source, but once their ClipGraph
/// contains visual nodes (e.g. the user wired a Strobe/Pattern node to Clip Output in the
/// Node Editor) they must be rendered through the node-graph source like any visual clip.
/// Resolves the cooked HAP file for a clip when Freeze/Cook is enabled. The path is kept
/// inside the project's cook cache directory (file name only). Key verification is cached
/// separately so this cheap check can run every frame without hashing assets.
bool cookedPathForClip(const core::Clip& clip, std::string& outPath) {
    outPath.clear();
    if (!clip.cook.enabled || clip.cook.cook_key.empty() || clip.cook.file.empty() || !g_mix)
        return false;
    std::string cacheDir;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        cacheDir = g_mix->cookCacheDir;
    }
    if (cacheDir.empty()) return false;
    std::error_code ec;
    const std::filesystem::path file =
        std::filesystem::path(cacheDir) / std::filesystem::path(clip.cook.file).filename();
    if (!std::filesystem::is_regular_file(file, ec)) return false;
    outPath = file.string();
    (void)clip;
    return true;
}

bool verifyCookedKeyForClip(const core::Clip& clip) {
    if (!g_mix) return true;
    std::string projectDir;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        projectDir = g_mix->cookProjectDir;
    }
    const core::CookRecipe recipe = core::cookRecipeFromMeta(clip.cook);
    return core::cookKeyFor(clip, recipe, projectDir) == clip.cook.cook_key;
}

bool isCookedSource(const CompositionStub* ctx, obs_source_t* source) {
    if (!ctx || !source) return false;
    const auto it = ctx->sourceLooks.find(source);
    return it != ctx->sourceLooks.end() && it->second.cooked;
}

bool isObsClip(const core::Clip& clip) {
    std::string cookedPath;
    if (cookedPathForClip(clip, cookedPath)) return true;
    if (isObsClip(clip.source)) return true;
    return core::clipHasSplitMediaGraph(clip) && core::clipGraphUsesNodeVisuals(clip);
}

bool isMediaSource(const std::string& id) {
    return id == "ffmpeg_source" || id == "vlc_source";
}

/// Media clips whose picture is driven by RONA's native rona_media decoder and the engine
/// playhead: warped clips plus every forward Loop clip (trimmed or untrimmed), so video and
/// audio share the exact same loop clock and boundary.
bool clipUsesNativeMediaVideo(const core::Clip& clip) {
    if (core::clipUsesHardwareVideoPath(clip)) return false;
    if (clip.clip_graph) {
        const bool hasAudioNode = core::clipGraphAudioNode(*clip.clip_graph) != nullptr;
        if (hasAudioNode) {
            // AV ClipGraph: native transport decoding is used while the timeline cable
            // links media.audio -> media.video. Without the cable the video is free-running
            // (ffmpeg_source for direct lanes, free-running NodeVideoFeed for visual chains)
            // so the source cache key and decoder type switch with the cable state.
            const core::NodeGraphNode* video = core::clipGraphVideoNode(*clip.clip_graph);
            return video && core::clipGraphTimelineDriverFor(clip, video->id) != 0;
        }
    }
    return core::clipVideoFollowsWarp(clip) || core::clipUsesEngineLoopVideo(clip);
}

void applyJsonSettings(obs_data_t* data, const core::json& value) {
    if (!value.is_object()) return;
    for (const auto& [key, item] : value.items()) {
        if (item.is_boolean()) {
            obs_data_set_bool(data, key.c_str(), item.get<bool>());
        } else if (item.is_number_integer()) {
            obs_data_set_int(data, key.c_str(), item.get<long long>());
        } else if (item.is_number()) {
            obs_data_set_double(data, key.c_str(), item.get<double>());
        } else if (item.is_string()) {
            obs_data_set_string(data, key.c_str(), item.get<std::string>().c_str());
        } else if (item.is_object()) {
            obs_data_t* child = obs_data_create();
            applyJsonSettings(child, item);
            obs_data_set_obj(data, key.c_str(), child);
            obs_data_release(child);
        } else if (item.is_array()) {
            obs_data_array_t* array = obs_data_array_create();
            for (const auto& element : item) {
                if (!element.is_string()) continue;
                obs_data_t* entry = obs_data_create();
                obs_data_set_string(entry, "value", element.get<std::string>().c_str());
                obs_data_array_push_back(array, entry);
                obs_data_release(entry);
            }
            obs_data_set_array(data, key.c_str(), array);
            obs_data_array_release(array);
        }
    }
}

/// Browser pages loaded from disk are served by Rona's own HTTP server, which injects the
/// scroll script. obs-browser has no JavaScript API and reloads the page on any url/css
/// change, so this is the only channel for values that must update every frame.
std::string servedHtmlUrl(uint64_t clipId, const std::string& url) {
    if (clipId == 0 || url.rfind("file:", 0) != 0) return {};
    return rona::render::html::serve(clipId, url);
}

obs_data_t* buildSourceSettings(const core::json& source) {
    obs_data_t* settings = obs_data_create();
    const std::string type = sourceType(source);

    if (type == "video") {
        obs_data_set_bool(settings, "is_local_file", true);
        obs_data_set_string(settings, "local_file", sourcePath(source).c_str());
        obs_data_set_bool(settings, "looping", true);
        obs_data_set_bool(settings, "restart_on_activate", false);
        obs_data_set_bool(settings, "close_when_inactive", false);
        obs_data_set_bool(settings, "clear_on_media_end", false);
        obs_data_set_bool(settings, "hw_decode", true);
    } else if (type == "image") {
        obs_data_set_string(settings, "file", sourcePath(source).c_str());
        obs_data_set_bool(settings, "unload", false);
    } else if (type == "obs") {
        const auto it = source.find("settings");
        if (it != source.end()) applyJsonSettings(settings, *it);
        if (source.value("id", std::string()) == "browser_source") {
            // OBS injects a default CSS with `overflow: hidden` on body, which blocks the
            // mouse wheel from scrolling the page (needed by the Interactive window). Keep
            // the transparent default look but let normal documents scroll unless the clip
            // carries its own CSS.
            const bool hasCss = it != source.end() && it->is_object() && it->contains("css");
            if (!hasCss) {
                obs_data_set_string(settings, "css",
                                    "body { background-color: rgba(0, 0, 0, 0); margin: 0px auto; }");
            }
        }
        if (source.value("id", std::string()) == "rona_nodes") {
            // OBS data cannot carry arrays of objects; the graph travels as one JSON string.
            std::string graphText = core::NodeGraph::createDefault().toJson().dump();
            if (it != source.end() && it->is_object()) {
                const auto graphIt = it->find("graph");
                if (graphIt != it->end()) {
                    if (graphIt->is_object()) graphText = graphIt->dump();
                    else if (graphIt->is_string()) graphText = graphIt->get<std::string>();
                }
                if (it->contains("width")) obs_data_set_int(settings, "width", (*it)["width"]);
                if (it->contains("height"))
                    obs_data_set_int(settings, "height", (*it)["height"]);
            }
            obs_data_set_string(settings, "graph", graphText.c_str());
            if (!obs_data_has_user_value(settings, "width"))
                obs_data_set_int(settings, "width", 1280);
            if (!obs_data_has_user_value(settings, "height"))
                obs_data_set_int(settings, "height", 720);
        }
    }

    return settings;
}

/// HAP cooked clip playback source: a plain looping video file with no graph evaluation.
obs_source_t* createCookedSource(const std::string& cookedPath, const std::string& name) {
    obs_data_t* settings = obs_data_create();
    obs_data_set_bool(settings, "is_local_file", true);
    obs_data_set_string(settings, "local_file", cookedPath.c_str());
    obs_data_set_bool(settings, "looping", true);
    obs_data_set_bool(settings, "restart_on_activate", false);
    obs_data_set_bool(settings, "close_when_inactive", false);
    obs_data_set_bool(settings, "clear_on_media_end", false);
    // HAP is decoded on the CPU by FFmpeg; hardware decode probes would only add startup
    // latency and can fail for non-H264 codecs.
    obs_data_set_bool(settings, "hw_decode", false);
    obs_source_t* created =
        obs_source_create_private("ffmpeg_source", name.c_str(), settings);
    obs_data_release(settings);
    return created;
}

obs_source_t* createClipSource(const core::json& source, const std::string& name,
                               const std::string& proxy = {}, int speedPercent = -1,
                               const core::Clip* clip = nullptr) {
    // Split ClipGraphs with visual effect/source nodes render their video lane through the
    // node graph renderer so the full visual chain between media.video and clip_output runs.
    // A pure MIDI clip whose ClipGraph gained visual nodes also takes this path (its legacy
    // source id is not an OBS source at all).
    const bool nodeVisuals =
        clip && core::clipHasSplitMediaGraph(*clip) && core::clipGraphUsesNodeVisuals(*clip);
    const bool hardwarePath = clip && core::clipUsesHardwareVideoPath(*clip);
    std::string id = nodeVisuals ? std::string("rona_nodes") : sourceId(source);
    if (hardwarePath) id = "ffmpeg_source";
    if (id.empty()) return nullptr;
    // Timeline cable: media.audio.timeline -> media.video.timeline. When wired, the video
    // lane renders through the native decoder and follows the engine transport (warp,
    // loop, pause, reverse, seek). Without the cable (v4 explicit disconnect or video-only
    // clip) the video runs free on its own local clock.
    uint32_t timelineDriverNode = 0;
    bool hasAudioNode = false;
    if (clip && clip->clip_graph) {
        if (core::clipGraphAudioNode(*clip->clip_graph)) hasAudioNode = true;
        if (const core::NodeGraphNode* videoNode = core::clipGraphVideoNode(*clip->clip_graph))
            timelineDriverNode = core::clipGraphTimelineDriverFor(*clip, videoNode->id);
    }
    const bool timelineLinked = timelineDriverNode != 0 && !hardwarePath;
    const bool legacyNativeVideo =
        clip && !hardwarePath && (!clip->clip_graph || !hasAudioNode) &&
        (core::clipVideoFollowsWarp(*clip) || core::clipUsesEngineLoopVideo(*clip));
    const bool warpVideo = clip && !nodeVisuals && (timelineLinked || legacyNativeVideo);
    if (!nodeVisuals && warpVideo) id = "rona_media";

    obs_data_t* settings = nodeVisuals ? obs_data_create() : buildSourceSettings(source);
    if (nodeVisuals) {
        const core::json visualGraph = core::clipGraphNodeVisualJson(*clip);
        const std::string graphJson = visualGraph.dump();
        obs_data_set_string(settings, "graph", graphJson.c_str());
        const int width = g_mix && g_mix->comp ? static_cast<int>(g_mix->comp->width) : 1280;
        const int height = g_mix && g_mix->comp ? static_cast<int>(g_mix->comp->height) : 720;
        obs_data_set_int(settings, "width", width > 0 ? width : 1280);
        obs_data_set_int(settings, "height", height > 0 ? height : 720);
        const double bpm = g_mix && g_mix->comp ? g_mix->comp->bpm : 120.0;
        obs_data_set_double(settings, "bpm", bpm);
    }
    if (clip && (id == "ffmpeg_source" || id == "vlc_source" || id == "rona_media")) {
        // Video lane is read directly from the ClipGraph media.video node for converted
        // clips; legacy clips fall back to the source settings file.
        const std::string videoFile = core::clipEngineVideoFile(*clip);
        if (!videoFile.empty()) {
            obs_data_set_bool(settings, "is_local_file", true);
            obs_data_set_string(settings, "local_file", videoFile.c_str());
        }
    }
    if (!proxy.empty()) {
        obs_data_set_bool(settings, "is_local_file", true);
        obs_data_set_string(settings, "local_file", proxy.c_str());
    }
    if (id == "browser_source" && clip) {
        // The served URL keeps the page's own file path in the project; only the source
        // instance points at Rona's server, which injects the scroll channel.
        const std::string served =
            servedHtmlUrl(clip->id, obs_data_get_string(settings, "url"));
        if (!served.empty()) {
            obs_data_set_bool(settings, "is_local_file", false);
            obs_data_set_string(settings, "url", served.c_str());
        }
    }
    if (hardwarePath) {
        // Batch Optimize Media H.264 short-GOP path: OBS FFmpeg source with hardware
        // decode; the WAV audio lane remains on AudioEngine and the UI VideoSync keeps the
        // OBS playhead following the engine head.
        obs_data_set_bool(settings, "is_local_file", true);
        obs_data_set_bool(settings, "looping", true);
        obs_data_set_bool(settings, "restart_on_activate", false);
        obs_data_set_bool(settings, "close_when_inactive", false);
        obs_data_set_bool(settings, "clear_on_media_end", false);
        obs_data_set_bool(settings, "hw_decode", true);
    }
    if (speedPercent > 0) obs_data_set_int(settings, "speed_percent", speedPercent);
    if (id == "rona_nodes") {
        const double bpm = g_mix && g_mix->comp ? g_mix->comp->bpm : 120.0;
        if (clip) {
            obs_data_set_int(settings, "speed_percent",
                             core::clipSpeedPercent(*clip, static_cast<float>(bpm)));
            obs_data_set_int(settings, "clip_id", static_cast<long long>(clip->id));
        }
        obs_data_set_double(settings, "bpm", bpm);
    }
    if (id == "rona_media" && clip) {
        // Rona's own decoder needs the transport-owned values; OBS's ffmpeg_source reads
        // them from its own media interface instead.
        obs_data_set_int(settings, "clip_id", static_cast<long long>(clip->id));
        if (timelineLinked) {
            // The audio transport (not the video node's local fields) drives position,
            // pause, loop, reverse and warp; the decoder just follows sourceSeconds.
            obs_data_set_double(settings, "in_point", 0.0);
            obs_data_set_double(settings, "out_point", 0.0);
            obs_data_set_int(settings, "play_mode", static_cast<int>(core::PlayMode::Loop));
            const uint64_t key = (clip->id << 32) | static_cast<uint64_t>(timelineDriverNode);
            const std::string keyText = std::to_string(key);
            obs_data_set_string(settings, "transport_key", keyText.c_str());
        } else if (warpVideo) {
            // Legacy: warped/engine-loop video spans the whole source; the cadence comes
            // from the engine source-time mapping, not from a local trim clock.
            obs_data_set_double(settings, "in_point", 0.0);
            obs_data_set_double(settings, "out_point", 0.0);
            obs_data_set_int(settings, "play_mode", static_cast<int>(core::PlayMode::Loop));
        } else {
            obs_data_set_double(settings, "in_point", clip->in_point >= 0.0f ? clip->in_point : 0.0);
            obs_data_set_double(settings, "out_point", clip->out_point > 0.0f ? clip->out_point : 0.0);
            obs_data_set_int(settings, "play_mode", static_cast<int>(clip->play_mode));
        }
    }
    obs_source_t* created = obs_source_create_private(id.c_str(), name.c_str(), settings);
    obs_data_release(settings);
    // Audio monitoring is enabled from the UI thread (see enforceUiTransport): the
    // render thread does not own a COM apartment, which WASAPI monitoring requires.
    return created;
}

obs_blending_type obsBlend(core::BlendMode mode) {
    using core::BlendMode;
    switch (mode) {
    case BlendMode::Add:
        return OBS_BLEND_ADDITIVE;
    case BlendMode::Screen:
        return OBS_BLEND_SCREEN;
    case BlendMode::Multiply:
        return OBS_BLEND_MULTIPLY;
    case BlendMode::Lighten:
        return OBS_BLEND_LIGHTEN;
    case BlendMode::Darken:
        return OBS_BLEND_DARKEN;
    case BlendMode::Subtract:
        return OBS_BLEND_SUBTRACT;
    default:
        return OBS_BLEND_NORMAL;
    }
}

bool isShaderCustomBlend(core::BlendMode mode) {
    return mode == core::BlendMode::Overlay || mode == core::BlendMode::Difference;
}

/// Custom composition shaders (cloner/effects, custom layer blends, solid clips, preview
/// backdrop) sample and write plain 8-bit RGBA textures, so they must run with the hardware
/// framebuffer sRGB encode disabled. On macOS/Metal the canvas is drawn from the display
/// render pass where OBS enables sRGB encoding for the swap chain; leaving it on applied an
/// extra gamma encode per pass and turned effected clips washed-out white.
struct RawColorPass {
    bool previous = false;
    RawColorPass() : previous(gs_framebuffer_srgb_enabled()) {
        gs_enable_framebuffer_srgb(false);
    }
    ~RawColorPass() { gs_enable_framebuffer_srgb(previous); }
    RawColorPass(const RawColorPass&) = delete;
    RawColorPass& operator=(const RawColorPass&) = delete;
};

constexpr const char* kCustomLayerBlendSource = R"(
uniform float4x4 ViewProj;
uniform texture2d base_image;
uniform texture2d top_image;
uniform int blend_mode;
uniform int top_straight;

sampler_state blendSampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSBlend(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float overlayChan(float b, float t)
{
    return (b < 0.5) ? (2.0 * b * t) : (1.0 - 2.0 * (1.0 - b) * (1.0 - t));
}

float4 PSBlend(VertData v_in) : TARGET
{
    float4 base = (blend_mode < 0) ? float4(0.0, 0.0, 0.0, 1.0)
                                   : base_image.Sample(blendSampler, v_in.uv);
    float4 top  = top_image.Sample(blendSampler, v_in.uv);
    float a = saturate(top.a);
    if (a <= 0.0001) return float4(base.rgb, 1.0);
    // OBS scene renders are premultiplied; applyEffectChain outputs straight RGBA so
    // multi-effect chains operate on true colours (including transparent pixels).
    float3 tRgb = (top_straight != 0) ? saturate(top.rgb)
                                      : saturate(top.rgb / max(a, 0.0001));
    float3 blended = tRgb;
    if (blend_mode == 1) {
        blended = saturate(base.rgb + tRgb);
    } else if (blend_mode == 2) {
        blended = 1.0 - (1.0 - base.rgb) * (1.0 - tRgb);
    } else if (blend_mode == 3) {
        blended = base.rgb * tRgb;
    } else if (blend_mode == 4) {
        blended = float3(overlayChan(base.r, tRgb.r),
                         overlayChan(base.g, tRgb.g),
                         overlayChan(base.b, tRgb.b));
    } else if (blend_mode == 5) {
        blended = abs(base.rgb - tRgb);
    } else if (blend_mode == 6) {
        blended = max(base.rgb, tRgb);
    } else if (blend_mode == 7) {
        blended = min(base.rgb, tRgb);
    } else if (blend_mode == 8) {
        blended = saturate(base.rgb - tRgb);
    }
    return float4(lerp(base.rgb, saturate(blended), a), 1.0);
}

technique Draw
{
    pass
    {
        vertex_shader = VSBlend(v_in);
        pixel_shader  = PSBlend(v_in);
    }
}
)";

struct CustomBlendHandles {
    gs_effect_t* fx = nullptr;
    gs_eparam_t* viewProj = nullptr;
    gs_eparam_t* baseImg = nullptr;
    gs_eparam_t* topImg = nullptr;
    gs_eparam_t* mode = nullptr;
    gs_eparam_t* topStraight = nullptr;
};

const CustomBlendHandles& customBlendShader() {
    static CustomBlendHandles s;
    static bool sTried = false;
    if (sTried) return s;
    sTried = true;
    char* errs = nullptr;
    s.fx = gs_effect_create(kCustomLayerBlendSource, "rona_layer_blend.effect", &errs);
    if (errs) bfree(errs);
    if (s.fx) {
        s.viewProj = gs_effect_get_param_by_name(s.fx, "ViewProj");
        s.baseImg = gs_effect_get_param_by_name(s.fx, "base_image");
        s.topImg = gs_effect_get_param_by_name(s.fx, "top_image");
        s.mode = gs_effect_get_param_by_name(s.fx, "blend_mode");
        s.topStraight = gs_effect_get_param_by_name(s.fx, "top_straight");
    }
    return s;
}

int blendModeIndex(core::BlendMode mode) {
    using core::BlendMode;
    switch (mode) {
    case BlendMode::Normal: return 0;
    case BlendMode::Add: return 1;
    case BlendMode::Screen: return 2;
    case BlendMode::Multiply: return 3;
    case BlendMode::Overlay: return 4;
    case BlendMode::Difference: return 5;
    case BlendMode::Lighten: return 6;
    case BlendMode::Darken: return 7;
    case BlendMode::Subtract: return 8;
    default: return 0;
    }
}

vec4 clipColor(uint64_t id, double t) {
    const float hue =
        std::fmod(static_cast<float>(id) * 0.6180339f + static_cast<float>(t) * 0.02f, 1.0f);
    const float s = 0.75f;
    const float v = 0.85f;
    const float h = hue * 6.0f;
    const int i = static_cast<int>(h) % 6;
    const float f = h - std::floor(h);
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - s * f);
    const float w = v * (1.0f - s * (1.0f - f));
    vec4 c;
    switch (i) {
    case 0: vec4_set(&c, v, w, p, 1.0f); break;
    case 1: vec4_set(&c, q, v, p, 1.0f); break;
    case 2: vec4_set(&c, p, v, w, 1.0f); break;
    case 3: vec4_set(&c, p, q, v, 1.0f); break;
    case 4: vec4_set(&c, w, p, v, 1.0f); break;
    default: vec4_set(&c, v, p, q, 1.0f); break;
    }
    return c;
}

/// Full-view solid, used by the no-project backdrop and the benchmark.
void drawSolid(CompositionStub* ctx, const vec4& color) {
    if (!ctx->solidFx) ctx->solidFx = gs_effect_create(kSolidEffect, "rona_solid.effect", nullptr);
    if (!ctx->solidFx) return;
    matrix4 ortho = orthoFor(static_cast<float>(ctx->width), static_cast<float>(ctx->height));
    gs_effect_set_matrix4(gs_effect_get_param_by_name(ctx->solidFx, "ViewProj"), &ortho);
    gs_effect_set_vec4(gs_effect_get_param_by_name(ctx->solidFx, "color"), &color);
    gs_technique_t* tech = gs_effect_get_technique(ctx->solidFx, "Draw");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    gs_draw_sprite(nullptr, 0, ctx->width, ctx->height);
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
}

// --- scene compositor -----------------------------------------------------

void ensureScene(CompositionStub* ctx) {
    if (ctx->scene) return;
    ctx->scene = obs_scene_create_private("Rona Mix");
    if (!ctx->scene) {
        std::fprintf(stderr, "rona: could not create the mix scene\n");
        return;
    }
    ctx->sceneSrc = obs_scene_get_source(ctx->scene);
    obs_source_inc_showing(ctx->sceneSrc);
    obs_source_inc_active(ctx->sceneSrc);

    // Put the audio bus in the scene too. A private source that is not part of an active
    // scene is not mixed the same way as a clip source, which made the stretched audio
    // silence on some machines even though the engine was pushing blocks.
    if (auto* bus = static_cast<obs_source_t*>(
            AudioEngine::instance().busSource())) {
        if (obs_scene_add(ctx->scene, bus)) {
            obs_source_set_monitoring_type(bus, OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT);
        }
    }
}

obs_source_t* ensureFilter(CompositionStub* ctx, obs_source_t* source) {
    const auto found = ctx->filters.find(source);
    if (found != ctx->filters.end()) return found->second;

    obs_source_t* filter = obs_source_create_private("color_filter_v2", "Rona Look", nullptr);
    if (!filter) return nullptr;
    obs_source_filter_add(source, filter);
    ctx->filters.emplace(source, filter);
    return filter;
}

/// Packs channel toggles into the colour-correction filter's multiply colour (ABGR),
/// so disabling a channel zeroes it instead of just hiding a control.
uint32_t channelMultiplier(const std::array<bool, 4>& channels) {
    uint32_t value = 0;
    if (channels[0]) value |= 0x000000FFu; // R
    if (channels[1]) value |= 0x0000FF00u; // G
    if (channels[2]) value |= 0x00FF0000u; // B
    if (channels[3]) value |= 0xFF000000u; // A
    return value;
}

void applySourceLook(CompositionStub* ctx, obs_source_t* source, float opacity,
                     const std::array<bool, 4>& channels) {
    obs_source_t* filter = ensureFilter(ctx, source);
    if (!filter) return;
    obs_data_t* settings = obs_source_get_settings(filter);
    obs_data_set_double(settings, "opacity", opacity);
    obs_data_set_int(settings, "color_multiply",
                     static_cast<long long>(channelMultiplier(channels)));
    obs_source_update(filter, settings);
    obs_data_release(settings);
}

void setOpacity(CompositionStub* ctx, obs_source_t* source, float opacity) {
    obs_source_t* filter = ensureFilter(ctx, source);
    if (!filter) return;
    obs_data_t* settings = obs_source_get_settings(filter);
    obs_data_set_double(settings, "opacity", opacity);
    obs_source_update(filter, settings);
    obs_data_release(settings);
    // Keep the shared look record honest: this is an opacity-only write, so the channel
    // multiply is left as it was.
    auto& entry = ctx->sourceLooks[source];
    entry.opacity = opacity;
}

/// Same as applySourceLook, but skips the update when the source already has that exact look.
/// The record is per source (not per canvas): the preview and the program can show the same
/// source with different opacities, and each canvas must get the value it asks for.
void applyLookIfNeeded(CompositionStub* ctx, obs_source_t* source, float opacity,
                       const std::array<bool, 4>& channels) {
    if (!source) return;
    const uint32_t multiply = channelMultiplier(channels);
    auto& entry = ctx->sourceLooks[source];
    if (std::fabs(entry.opacity - opacity) <= 0.002f && entry.multiply == multiply) return;
    // Fully opaque with all channels enabled is the default look: skip creating the
    // colour-correction filter entirely (it only added an extra render pass, and browser
    // sources with custom draw/CEF textures render cleaner without a filter chain).
    if (opacity >= 0.999f && multiply == 0xFFFFFFFFu && ctx->filters.find(source) == ctx->filters.end()) {
        entry.opacity = opacity;
        entry.multiply = multiply;
        return;
    }
    applySourceLook(ctx, source, opacity, channels);
    entry.opacity = opacity;
    entry.multiply = multiply;
}

// Captures a 160x90 thumbnail of `source` through a one-item scene, so the frame is
// fitted rather than cropped. Runs at most once every 2 seconds per clip.
//
// A browser page is the exception: obs-browser only paints into the main backbuffer, so an
// offscreen capture returns a broken corner instead of the page. Those clips get a drawn
// poster once; the grid still shows the HTML badge and the clip name around it.
ThumbEvent makeHtmlPoster(uint64_t clipId) {
    ThumbEvent event;
    event.clip_id = clipId;
    event.width = 160;
    event.height = 90;
    event.rgba.assign(160 * 90 * 4, 0);
    auto put = [&](int x, int y, int r, int g, int b) {
        if (x < 0 || y < 0 || x >= 160 || y >= 90) return;
        uint8_t* pixel = event.rgba.data() + (static_cast<size_t>(y) * 160 + x) * 4;
        pixel[0] = static_cast<uint8_t>(r);
        pixel[1] = static_cast<uint8_t>(g);
        pixel[2] = static_cast<uint8_t>(b);
        pixel[3] = 255;
    };
    for (int y = 0; y < 90; ++y)
        for (int x = 0; x < 160; ++x) put(x, y, 0x14, 0x16, 0x1a);

    const int left = 38, top = 12, width = 48, height = 66;
    for (int y = top; y < top + height; ++y) {
        for (int x = left; x < left + width; ++x) {
            const bool border =
                x == left || x == left + width - 1 || y == top || y == top + height - 1;
            if (border)
                put(x, y, 0x4F, 0xE6, 0xDA);
            else if (y < top + 10)
                put(x, y, 0x2A, 0x4A, 0x47);
            else
                put(x, y, 0x1E, 0x21, 0x26);
        }
    }
    for (int line = 0; line < 3; ++line) {
        const int y = top + 22 + line * 12;
        const int right = left + width - 8 - (line == 2 ? 14 : 0);
        for (int x = left + 8; x < right; ++x) put(x, y, 0x8E, 0x8E, 0x93);
    }
    return event;
}

/// A clip thumbnail is a still, like Resolume's: capture it once when the clip first
/// plays and leave it alone. The grid never pays for a per-frame or periodic readback.
/// `force` is only used by the right-click "Update Thumbnail" action.
bool hasRenderableEffects(const std::vector<core::Effect>& chain);

void captureThumb(CompositionStub* ctx, uint64_t clipId, obs_source_t* source, double now,
                  bool force = false, const core::Clip* clip = nullptr) {
    (void)now;
    if (!force) {
        if (ctx->captured.count(clipId)) return;
        if (g_mix) {
            std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
            if (g_mix->knownThumbs.count(clipId)) {
                ctx->captured.emplace(clipId, now);
                return;
            }
        }
        // A source created this frame has no texture yet: rendering it now would store a
        // black still. Wait a few frames, then grab the clip's opening picture.
        const auto pending = ctx->thumbPending.find(clipId);
        if (pending == ctx->thumbPending.end()) {
            ctx->thumbPending.emplace(clipId, now);
            return;
        }
        if (now - pending->second < 0.15) return;
    }
    ctx->thumbPending.erase(clipId);
    ctx->captured.emplace(clipId, now);

    const char* sourceType = obs_source_get_id(source);
    if (sourceType && std::strcmp(sourceType, "browser_source") == 0) {
        if (!ctx->htmlPosters.insert(clipId).second && !force) return;
        if (g_mix) {
            std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
            g_mix->thumbs.push_back(makeHtmlPoster(clipId));
        }
        return;
    }

    if (!ctx->thumbScene) {
        ctx->thumbScene = obs_scene_create_private("Rona Thumbs");
        if (!ctx->thumbScene) return;
        ctx->thumbSceneSrc = obs_scene_get_source(ctx->thumbScene);
        obs_source_inc_showing(ctx->thumbSceneSrc);
        obs_source_inc_active(ctx->thumbSceneSrc);
    }
    if (!ctx->thumbTr) ctx->thumbTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->thumbStage) ctx->thumbStage = gs_stagesurface_create(160, 90, GS_RGBA);
    if (!ctx->thumbTr || !ctx->thumbStage) return;

    if (ctx->thumbItem) {
        obs_sceneitem_remove(ctx->thumbItem);
        ctx->thumbItem = nullptr;
    }
    if (clip) {
        // Effects placed before the clip transform are OBS source filters, so make sure the
        // thumbnail source carries the current pre-transform chain before it is rendered.
        const int pre = core::clipPreTransformCount(*clip);
        syncClipEffects(source, clip->effects.data(), static_cast<size_t>(pre));
    }
    ctx->thumbItem = obs_scene_add(ctx->thumbScene, source);
    if (!ctx->thumbItem) return;

    vec2 pos;
    vec2_set(&pos, 80.0f, 45.0f);
    obs_sceneitem_set_alignment(ctx->thumbItem, OBS_ALIGN_CENTER);
    obs_sceneitem_set_pos(ctx->thumbItem, &pos);
    vec2 bounds;
    vec2_set(&bounds, 160.0f, 90.0f);
    obs_sceneitem_set_bounds_type(ctx->thumbItem, OBS_BOUNDS_SCALE_INNER);
    obs_sceneitem_set_bounds_alignment(ctx->thumbItem, OBS_ALIGN_CENTER);
    obs_sceneitem_set_bounds(ctx->thumbItem, &bounds);
    // Custom-draw sources (the browser in particular) only pick up the item transform after
    // it has been applied, so a fresh item would render at its natural size — a cropped
    // corner of the page instead of a fitted thumbnail.
    obs_sceneitem_force_update_transform(ctx->thumbItem);

    const int attempt = ctx->thumbAttempts[clipId]++;
    gs_texrender_reset(ctx->thumbTr);
    // Save the display viewport and projection before the offscreen target changes them.
    gs_viewport_push();
    gs_projection_push();
    if (!gs_texrender_begin(ctx->thumbTr, 160, 90)) {
        gs_projection_pop();
        gs_viewport_pop();
        obs_sceneitem_remove(ctx->thumbItem);
        ctx->thumbItem = nullptr;
        return;
    }
    vec4 black;
    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
    // The render target does not carry a projection: set the thumbnail's own, or the item
    // would inherit the monitor's and land offset in the 160x90 target.
    gs_ortho(0.0f, 160.0f, 0.0f, 90.0f, -100.0f, 100.0f);
    obs_source_video_render(ctx->thumbSceneSrc);
    gs_texrender_end(ctx->thumbTr);
    gs_projection_pop();
    gs_viewport_pop();
    gs_texture_t* tex = gs_texrender_get_texture(ctx->thumbTr);
    if (tex && clip) {
        // Thumbnail stills preview only the effects after the transform here: effects before
        // the transform already ran as source filters on the OBS source.
        const int pre = core::clipPreTransformCount(*clip);
        if (pre < static_cast<int>(clip->effects.size())) {
            core::ModContext fxContext;
            fxContext.time = now;
            const std::vector<core::Effect> post(clip->effects.begin() + pre,
                                                 clip->effects.end());
            const std::vector<core::Effect> evaluated =
                core::evaluateEffectChain(post, fxContext);
            if (hasRenderableEffects(evaluated))
                tex = applyEffectChain(ctx->layerFxTr, tex, evaluated, 160, 90);
        }
    }
    if (tex) {
        gs_stage_texture(ctx->thumbStage, tex);
        uint8_t* data = nullptr;
        uint32_t linesize = 0;
        if (gs_stagesurface_map(ctx->thumbStage, &data, &linesize)) {
            // A decoder that has not produced a frame yet renders black. Try again for a
            // moment before accepting the still, so a clip does not keep a black cell.
            long long luminance = 0;
            for (uint32_t y = 0; y < 90; y += 3)
                for (uint32_t x = 0; x < 160; x += 3)
                    luminance += data[y * linesize + x * 4] + data[y * linesize + x * 4 + 1] +
                                 data[y * linesize + x * 4 + 2];
            const bool blank = luminance / (30 * 54 * 3) < 3;
            if (blank && !force && attempt < 8) {
                gs_stagesurface_unmap(ctx->thumbStage);
                ctx->captured.erase(clipId);
                ctx->thumbPending[clipId] = now;
                obs_sceneitem_remove(ctx->thumbItem);
                ctx->thumbItem = nullptr;
                return;
            }
            ThumbEvent event;
            event.clip_id = clipId;
            event.width = 160;
            event.height = 90;
            event.rgba.resize(160 * 90 * 4);
            for (uint32_t y = 0; y < 90; ++y)
                std::memcpy(event.rgba.data() + y * 160 * 4, data + y * linesize, 160 * 4);
            gs_stagesurface_unmap(ctx->thumbStage);

            if (g_mix) {
                std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
                g_mix->thumbs.push_back(std::move(event));
            }
        }
    }

    obs_sceneitem_remove(ctx->thumbItem);
    ctx->thumbItem = nullptr;
}

void fitItem(CompositionStub* ctx, obs_sceneitem_t* item) {
    const float w = ctx && ctx->compW > 0.0f ? ctx->compW : 1280.0f;
    const float h = ctx && ctx->compH > 0.0f ? ctx->compH : 720.0f;

    vec2 pos;
    vec2_set(&pos, w * 0.5f, h * 0.5f);
    obs_sceneitem_set_alignment(item, OBS_ALIGN_CENTER);
    obs_sceneitem_set_pos(item, &pos);

    vec2 bounds;
    vec2_set(&bounds, w, h);
    obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_INNER);
    obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
    obs_sceneitem_set_bounds(item, &bounds);
    obs_sceneitem_set_visible(item, true);
}

/// Resolume-style video presentation: explicit width/height stretch the clip; otherwise
/// the clip's resize mode picks Fill / Fit / Stretch / Original. The clip transform (position,
/// scale, rotation, anchor) is applied on top, so Resize stays the base fit.
///
/// Everything is in canvas pixels now: the composition is composed at the project resolution
/// and only the finished texture is fitted to a monitor, so no geometry here depends on a
/// window.
/// Resolved transform for a clip that does NOT render through the node-graph renderer
/// (native media sources and legacy non-node sources). When the clip carries the canonical
/// Transform node, its parameters are the single source of truth (the node-level transform
/// executed by the graph renderer is mirrored here for the native media pipeline).
struct ClipTransformSolve {
    float pos_x = 0.0f;
    float pos_y = 0.0f;
    float scale_x = 100.0f;
    float scale_y = 100.0f;
    float rotation_z = 0.0f;
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;
    bool nodeDriven = false;
};

ClipTransformSolve solveClipTransform(const core::Clip& clip, const core::ModContext* base) {
    ClipTransformSolve out;
    const core::NodeGraphNode* xform = nullptr;
    if (clip.clip_graph) xform = core::clipGraphClipTransformNode(clip.clip_graph->graph);
    if (xform) {
        out.nodeDriven = true;
        auto nodeNumber = [&](const char* key, float fallback) {
            if (!xform->params.is_object()) return fallback;
            const auto it = xform->params.find(key);
            if (it == xform->params.end() || !it->is_number()) return fallback;
            return it->get<float>();
        };
        const float master = nodeNumber("scale", 100.0f);
        const float axisX = nodeNumber("scale_x", 100.0f);
        const float axisY = nodeNumber("scale_y", 100.0f);
        const bool hasAxis =
            xform->params.is_object() &&
            (xform->params.contains("scale_x") || xform->params.contains("scale_y"));
        const bool schema2 =
            xform->data.is_object() && xform->data.value("clip_transform_schema", 1) >= 2;
        if (hasAxis && schema2) {
            out.scale_x = axisX * master / 100.0f;
            out.scale_y = axisY * master / 100.0f;
        } else if (hasAxis) {
            out.scale_x = axisX;
            out.scale_y = axisY;
        } else {
            out.scale_x = master;
            out.scale_y = master;
        }
        out.pos_x = nodeNumber("pos_x", 0.0f);
        out.pos_y = nodeNumber("pos_y", 0.0f);
        out.rotation_z = nodeNumber("rotation", 0.0f);
        out.anchor_x = std::clamp(nodeNumber("anchor_x", clip.anchor_x), -1.0f, 1.0f);
        out.anchor_y = std::clamp(nodeNumber("anchor_y", clip.anchor_y), -1.0f, 1.0f);
        if (base) {
            // Pinned Node Editor sliders use `param/<nodeId>:<key>` modulation channels.
            const std::string prefix = "param/" + std::to_string(xform->id) + ":";
            auto value = [&](const char* key, float minimum, float maximum, float fallback) {
                const auto it = clip.modulation.find(prefix + key);
                if (it == clip.modulation.end()) return fallback;
                return core::evaluateModulationInRange(it->second, minimum, maximum, *base);
            };
            out.pos_x = value("pos_x", -200.0f, 200.0f, out.pos_x);
            out.pos_y = value("pos_y", -200.0f, 200.0f, out.pos_y);
            const float modMaster = value("scale", 0.0f, 400.0f, master);
            if (hasAxis && schema2) {
                out.scale_x = value("scale_x", 0.0f, 400.0f, axisX) * modMaster / 100.0f;
                out.scale_y = value("scale_y", 0.0f, 400.0f, axisY) * modMaster / 100.0f;
            } else if (hasAxis) {
                out.scale_x = value("scale_x", 0.0f, 400.0f, axisX);
                out.scale_y = value("scale_y", 0.0f, 400.0f, axisY);
            } else {
                out.scale_x = modMaster;
                out.scale_y = modMaster;
            }
            out.rotation_z = value("rotation", -180.0f, 180.0f, out.rotation_z);
            out.anchor_x =
                std::clamp(value("anchor_x", -1.0f, 1.0f, out.anchor_x), -1.0f, 1.0f);
            out.anchor_y =
                std::clamp(value("anchor_y", -1.0f, 1.0f, out.anchor_y), -1.0f, 1.0f);
        }
        return out;
    }
    // Legacy clip-level transform (clips without a Transform node).
    out.pos_x = clip.pos_x;
    out.pos_y = clip.pos_y;
    out.scale_x = clip.scale_x;
    out.scale_y = clip.scale_y;
    out.rotation_z = clip.rotation_z;
    out.anchor_x = clip.anchor_x;
    out.anchor_y = clip.anchor_y;
    if (base) {
        auto value = [&](const char* key, float minimum, float maximum, float fallback) {
            const auto it = clip.modulation.find(key);
            if (it == clip.modulation.end()) return fallback;
            return core::evaluateModulationInRange(it->second, minimum, maximum, *base);
        };
        out.pos_x = value("transform/pos_x", -200.0f, 200.0f, out.pos_x);
        out.pos_y = value("transform/pos_y", -200.0f, 200.0f, out.pos_y);
        out.scale_x = value("transform/scale_x", 0.0f, 400.0f, out.scale_x);
        out.scale_y = value("transform/scale_y", 0.0f, 400.0f, out.scale_y);
        if (const auto masterScale = clip.modulation.find("transform/scale");
            masterScale != clip.modulation.end() &&
            masterScale->second.mode != core::ModMode::Basic) {
            const float factor =
                (std::max)(0.0f, core::evaluateModulationInRange(masterScale->second, 0.0f,
                                                                 400.0f, *base)) /
                100.0f;
            out.scale_x *= factor;
            out.scale_y *= factor;
        }
        out.rotation_z = value("transform/rotation", -180.0f, 180.0f, out.rotation_z);
    }
    return out;
}

core::TransformRect clipTransformRect(CompositionStub* ctx, const core::Clip& clip,
                                      obs_source_t* source, const core::ModContext* base) {
    const float compW = ctx && ctx->compW > 0.0f ? ctx->compW : 1280.0f;
    const float compH = ctx && ctx->compH > 0.0f ? ctx->compH : 720.0f;
    float srcW = source ? static_cast<float>(obs_source_get_width(source)) : 0.0f;
    float srcH = source ? static_cast<float>(obs_source_get_height(source)) : 0.0f;
    if (srcW <= 0.0f || srcH <= 0.0f) {
        srcW = compW;
        srcH = compH;
    }
    const ClipTransformSolve solve = solveClipTransform(clip, base);
    core::ClipGeometry geometry;
    geometry.pos_x = solve.pos_x;
    geometry.pos_y = solve.pos_y;
    geometry.scale_x = solve.scale_x;
    geometry.scale_y = solve.scale_y;
    geometry.rotation_z = solve.rotation_z;
    geometry.width = clip.width;
    geometry.height = clip.height;
    geometry.resize_mode = clip.resize_mode;
    return core::clipItemRect(geometry, compW, compH, srcW, srcH);
}

uint32_t obsAlignment(float anchorX, float anchorY) {
    uint32_t align = OBS_ALIGN_CENTER;
    if (anchorX < -0.5f) align |= OBS_ALIGN_LEFT;
    else if (anchorX > 0.5f) align |= OBS_ALIGN_RIGHT;
    if (anchorY < -0.5f) align |= OBS_ALIGN_TOP;
    else if (anchorY > 0.5f) align |= OBS_ALIGN_BOTTOM;
    return align;
}

void applyClipBounds(CompositionStub* ctx, obs_sceneitem_t* item, const core::Clip& clip,
                     obs_source_t* source, const core::ModContext* context = nullptr,
                     CompositionStub::TransformCache* cache = nullptr) {
    if (!item) return;

    const float compW = ctx && ctx->compW > 0.0f ? ctx->compW : 1280.0f;
    const float compH = ctx && ctx->compH > 0.0f ? ctx->compH : 720.0f;

    float srcW = source ? static_cast<float>(obs_source_get_width(source)) : 0.0f;
    float srcH = source ? static_cast<float>(obs_source_get_height(source)) : 0.0f;
    if (srcW <= 0.0f || srcH <= 0.0f) {
        srcW = compW;
        srcH = compH;
    }

    // Node-graph rendered clips execute the Transform node inside the graph. The clip-level
    // transform is not applied on top: only one transform module (the node) exists. Cooked
    // sources already contain the baked transform, so they also use the full-canvas item.
    const bool ronaNodeSource =
        source && std::strcmp(obs_source_get_id(source), "rona_nodes") == 0;
    const bool ffmpegSource =
        source && std::strcmp(obs_source_get_id(source), "ffmpeg_source") == 0;
    const bool cookedSource =
        isCookedSource(ctx, source) || (ffmpegSource && clip.cook.enabled);
    const bool nodeSource = ronaNodeSource || cookedSource;
    core::TransformRect rect;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
    if (nodeSource) {
        rect = core::TransformRect{compW * 0.5f, compH * 0.5f, compW, compH, 0.0f};
    } else {
        const ClipTransformSolve solve = solveClipTransform(clip, context);
        core::ClipGeometry geometry;
        geometry.pos_x = solve.pos_x;
        geometry.pos_y = solve.pos_y;
        geometry.scale_x = solve.scale_x;
        geometry.scale_y = solve.scale_y;
        geometry.rotation_z = solve.rotation_z;
        geometry.width = clip.width;
        geometry.height = clip.height;
        geometry.resize_mode = clip.resize_mode;
        rect = core::clipItemRect(geometry, compW, compH, srcW, srcH);
        anchorX = std::clamp(solve.anchor_x, -1.0f, 1.0f);
        anchorY = std::clamp(solve.anchor_y, -1.0f, 1.0f);
    }
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;

    if (cache && cache->valid) {
        const core::TransformRect& prev = cache->rect;
        if (std::fabs(prev.cx - rect.cx) < 0.01f && std::fabs(prev.cy - rect.cy) < 0.01f &&
            std::fabs(prev.w - rect.w) < 0.01f && std::fabs(prev.h - rect.h) < 0.01f &&
            std::fabs(prev.rotation - rect.rotation) < 0.01f &&
            cache->anchorX == anchorX && cache->anchorY == anchorY &&
            cache->flipH == clip.flip_h && cache->flipV == clip.flip_v &&
            std::fabs(cache->srcW - srcW) < 0.01f && std::fabs(cache->srcH - srcH) < 0.01f)
            return;
    }

    if (nodeSource) {
        // The Transform node inside the graph (or the cooked render) owns
        // position/scale/rotation/anchor. Keep the OBS item full-canvas. Flip H/V mirrors
        // the finished result on the item.
        if (ronaNodeSource) {
            setNodeGraphClipTransform(source, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f);
            setNodeGraphClipMidi(source, clip.midi_clip);
        }

        vec2 centerPos;
        vec2_set(&centerPos, compW * 0.5f, compH * 0.5f);
        obs_sceneitem_set_alignment(item, OBS_ALIGN_CENTER);
        obs_sceneitem_set_pos(item, &centerPos);
        vec2 fullScale;
        vec2_set(&fullScale, compW / srcW * (clip.flip_h ? -1.0f : 1.0f),
                 compH / srcH * (clip.flip_v ? -1.0f : 1.0f));
        obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_NONE);
        obs_sceneitem_set_scale(item, &fullScale);
        obs_sceneitem_set_rot(item, 0.0f);
        obs_sceneitem_set_visible(item, true);

        if (cache) {
            cache->valid = true;
            cache->rect = rect;
            cache->anchorX = anchorX;
            cache->anchorY = anchorY;
            cache->flipH = clip.flip_h;
            cache->flipV = clip.flip_v;
            cache->srcW = srcW;
            cache->srcH = srcH;
        }
        return;
    }

    // The anchor is the item's pivot: it sits at the rect's matching corner or edge, which
    // is also what OBS rotates around.
    vec2 pos;
    vec2_set(&pos, rect.cx + anchorX * rect.w * 0.5f, rect.cy + anchorY * rect.h * 0.5f);
    obs_sceneitem_set_alignment(item, obsAlignment(anchorX, anchorY));
    obs_sceneitem_set_pos(item, &pos);

    vec2 scale;
    vec2_set(&scale, rect.w / srcW * (clip.flip_h ? -1.0f : 1.0f),
             rect.h / srcH * (clip.flip_v ? -1.0f : 1.0f));
    obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_NONE);
    obs_sceneitem_set_scale(item, &scale);
    obs_sceneitem_set_rot(item, rect.rotation);
    obs_sceneitem_set_visible(item, true);

    if (cache) {
        cache->valid = true;
        cache->rect = rect;
        cache->anchorX = anchorX;
        cache->anchorY = anchorY;
        cache->flipH = clip.flip_h;
        cache->flipV = clip.flip_v;
        cache->srcW = srcW;
        cache->srcH = srcH;
    }
}

/// A solid clip drawn into the canvas with the same rect and rotation as a video item, so
/// Resize and the transform apply to colours too (previously it filled the whole monitor).
void drawSolidClip(CompositionStub* ctx, const core::Clip& clip, const matrix4& ortho,
                   const vec4& color) {
    if (!ctx->solidFx)
        ctx->solidFx = gs_effect_create(kSolidEffect, "rona_solid.effect", nullptr);
    if (!ctx->solidFx) return;
    const core::TransformRect rect = clipTransformRect(ctx, clip, nullptr, nullptr);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    RawColorPass rawColor;

    gs_effect_set_matrix4(gs_effect_get_param_by_name(ctx->solidFx, "ViewProj"), &ortho);
    gs_effect_set_vec4(gs_effect_get_param_by_name(ctx->solidFx, "color"), &color);
    gs_technique_t* tech = gs_effect_get_technique(ctx->solidFx, "Draw");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    const float angle = rect.rotation * 3.14159265358979323846f / 180.0f;
    gs_matrix_push();
    gs_matrix_translate3f(rect.cx, rect.cy, 0.0f);
    gs_matrix_rotaa4f(0.0f, 0.0f, 1.0f, angle);
    gs_matrix_translate3f(-rect.w * 0.5f, -rect.h * 0.5f, 0.0f);
    gs_draw_sprite(nullptr, 0, static_cast<uint32_t>(std::max<float>(1.0f, rect.w)),
                   static_cast<uint32_t>(std::max<float>(1.0f, rect.h)));
    gs_matrix_pop();
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
}

/// True when an evaluated effect chain has anything visible to run.
bool hasRenderableEffects(const core::Effect* effects, size_t count) {
    if (!effects) return false;
    for (size_t i = 0; i < count; ++i) {
        const core::Effect& effect = effects[i];
        if (effect.enabled && effect.mix.value > 0.0001f) return true;
    }
    return false;
}

bool hasRenderableEffects(const std::vector<core::Effect>& chain) {
    return hasRenderableEffects(chain.data(), chain.size());
}

/// True when this layer needs the post-transform clip pipeline (image -> transform ->
/// effect -> output). Effects placed BEFORE the transform are OBS source filters and run
/// in the direct scene path already, so they don't force the isolation pipeline. Layers
/// without post effects keep the fast direct-scene path.
bool layerHasPostTransformEffects(const LayerView& layer) {
    const core::Clip* clip = layer.clip ? &*layer.clip : nullptr;
    if (!clip) {
        // During a transition fade-out the layer may have no active clip left while the old
        // item is still visible; layer effects must keep applying to that outgoing frame.
        return hasRenderableEffects(layer.effects);
    }
    if (!isObsClip(*clip))
        return hasRenderableEffects(layer.effects);
    const int pre = core::clipPreTransformCount(*clip);
    const size_t postCount = clip->effects.size() - static_cast<size_t>(pre);
    return hasRenderableEffects(clip->effects.data() + pre, postCount) ||
           hasRenderableEffects(layer.effects);
}

/// Draws a single full-canvas texture over a black backdrop (selection preview).
void drawTopOverBlack(CompositionStub* ctx, gs_texrender_t* target, gs_texture_t* top,
                      uint32_t w, uint32_t h) {
    if (!target || !top) return;
    const CustomBlendHandles& cb = customBlendShader();
    if (!cb.fx) return;
    RawColorPass rawColor;
    gs_texrender_reset(target);
    if (!gs_texrender_begin(target, w, h)) return;
    vec4 black;
    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
    gs_ortho(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), -100.0f, 100.0f);
    const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
    gs_effect_set_matrix4(cb.viewProj, &ortho);
    gs_effect_set_texture(cb.baseImg, top);
    gs_effect_set_texture(cb.topImg, top);
    gs_effect_set_int(cb.mode, -1); // black backdrop, straight Normal composite
    gs_effect_set_int(cb.topStraight, 1);
    gs_blend_state_push();
    gs_enable_blending(false);
    while (gs_effect_loop(cb.fx, "Draw")) gs_draw_sprite(top, 0, w, h);
    gs_blend_state_pop();
    gs_texrender_end(target);
}

/// Composites one isolated (and already effected) layer over the opaque accumulator using
/// the layer/clip blend mode. Both targets ping-pong; `accum` points at the new result.
void compositeLayerTop(CompositionStub* ctx, gs_texrender_t*& accum, gs_texrender_t*& scratch,
                       gs_texture_t* top, core::BlendMode mode, bool topStraight, uint32_t w,
                       uint32_t h) {
    (void)ctx;
    if (!accum || !scratch || !top) return;
    const CustomBlendHandles& cb = customBlendShader();
    gs_texture_t* base = gs_texrender_get_texture(accum);
    if (!cb.fx || !base) return;
    RawColorPass rawColor;
    gs_texrender_reset(scratch);
    if (!gs_texrender_begin(scratch, w, h)) return;
    vec4 black;
    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
    gs_ortho(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), -100.0f, 100.0f);
    const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
    gs_effect_set_matrix4(cb.viewProj, &ortho);
    gs_effect_set_texture(cb.baseImg, base);
    gs_effect_set_texture(cb.topImg, top);
    gs_effect_set_int(cb.mode, blendModeIndex(mode));
    gs_effect_set_int(cb.topStraight, topStraight ? 1 : 0);
    gs_blend_state_push();
    gs_enable_blending(false);
    while (gs_effect_loop(cb.fx, "Draw")) gs_draw_sprite(base, 0, w, h);
    gs_blend_state_pop();
    gs_texrender_end(scratch);
    std::swap(accum, scratch);
}

constexpr const char* kLayerMergeSource = R"(
uniform float4x4 ViewProj;
uniform texture2d base_image;
uniform texture2d top_image;
uniform int base_straight;
uniform int top_straight;

sampler_state mergeSampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSMerge(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float4 PSMerge(VertData v_in) : TARGET
{
    float4 base = base_image.Sample(mergeSampler, v_in.uv);
    float4 top  = top_image.Sample(mergeSampler, v_in.uv);
    float ba = saturate(base.a);
    float ta = saturate(top.a);
    float3 baseRgb = (base_straight != 0) ? saturate(base.rgb)
                                          : (ba > 0.0001 ? saturate(base.rgb / ba)
                                                         : float3(0.0, 0.0, 0.0));
    float3 topRgb  = (top_straight != 0) ? saturate(top.rgb)
                                         : (ta > 0.0001 ? saturate(top.rgb / ta)
                                                        : float3(0.0, 0.0, 0.0));
    float outA = ta + ba * (1.0 - ta);
    float3 outRgb = (outA > 0.0001)
                        ? (topRgb * ta + baseRgb * ba * (1.0 - ta)) / outA
                        : float3(0.0, 0.0, 0.0);
    // Premultiplied output matches an OBS scene render so downstream clip/layer effects see
    // the same colour space as the normal single-clip path.
    return float4(outRgb * outA, outA);
}

technique Draw
{
    pass
    {
        vertex_shader = VSMerge(v_in);
        pixel_shader  = PSMerge(v_in);
    }
}
)";

struct LayerMergeHandles {
    gs_effect_t* fx = nullptr;
    gs_eparam_t* viewProj = nullptr;
    gs_eparam_t* baseImg = nullptr;
    gs_eparam_t* topImg = nullptr;
    gs_eparam_t* baseStraight = nullptr;
    gs_eparam_t* topStraight = nullptr;
};

const LayerMergeHandles& layerMergeShader() {
    static LayerMergeHandles s;
    static bool sTried = false;
    if (sTried) return s;
    sTried = true;
    char* errs = nullptr;
    s.fx = gs_effect_create(kLayerMergeSource, "rona_layer_merge.effect", &errs);
    if (errs) bfree(errs);
    if (s.fx) {
        s.viewProj = gs_effect_get_param_by_name(s.fx, "ViewProj");
        s.baseImg = gs_effect_get_param_by_name(s.fx, "base_image");
        s.topImg = gs_effect_get_param_by_name(s.fx, "top_image");
        s.baseStraight = gs_effect_get_param_by_name(s.fx, "base_straight");
        s.topStraight = gs_effect_get_param_by_name(s.fx, "top_straight");
    }
    return s;
}

/// Alpha-over merges old (base) and new (top) clip textures into a premultiplied layer
/// texture. Returns false if the shader/targets are unavailable.
bool mergeLayerTextures(gs_texrender_t* target, gs_texture_t* oldTex, bool oldStraight,
                        gs_texture_t* newTex, bool newStraight, uint32_t w, uint32_t h) {
    const LayerMergeHandles& hd = layerMergeShader();
    if (!target || !oldTex || !newTex || !hd.fx || !hd.viewProj) return false;
    RawColorPass rawColor;
    gs_texrender_reset(target);
    if (!gs_texrender_begin(target, w, h)) return false;
    vec4 zero;
    vec4_set(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
    gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
    gs_ortho(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), -100.0f, 100.0f);
    const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
    gs_effect_set_matrix4(hd.viewProj, &ortho);
    gs_effect_set_texture(hd.baseImg, oldTex);
    gs_effect_set_texture(hd.topImg, newTex);
    gs_effect_set_int(hd.baseStraight, oldStraight ? 1 : 0);
    gs_effect_set_int(hd.topStraight, newStraight ? 1 : 0);
    gs_blend_state_push();
    gs_enable_blending(false);
    while (gs_effect_loop(hd.fx, "Draw")) gs_draw_sprite(newTex, 0, w, h);
    gs_blend_state_pop();
    gs_texrender_end(target);
    return true;
}

/// Renders every layer through the post-transform pipeline: isolate the transformed scene
/// item into a transparent canvas-sized target, run each clip's post-transform effects,
/// merge the outgoing/incoming clips during a transition, then apply layer effects once on
/// the mixed layer texture and composite it over the accumulator. Used only when at least
/// one active layer carries effects.
void renderPostFxLayers(CompositionStub* ctx, const std::vector<LayerView>& layers,
                        std::vector<CompositionStub::LayerSlot>& slots, obs_source_t* sceneSrc,
                        gs_texrender_t*& accum, gs_texrender_t*& scratch, uint32_t w,
                        uint32_t h, double time, float beat, float crossfaderPhase,
                        const std::array<float, 8>& dashboard,
                        const std::array<float, 3>& compFft,
                        const std::array<float, 3>& externalFft, bool drawSolids,
                        const matrix4& ortho) {
    if (!accum || !scratch || !sceneSrc) return;
    if (!ctx->layerSceneTr) ctx->layerSceneTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->layerClipTr) ctx->layerClipTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->layerMixTr) ctx->layerMixTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);

    gs_texrender_reset(accum);
    if (gs_texrender_begin(accum, w, h)) {
        vec4 black;
        vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
        gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
        gs_texrender_end(accum);
    }

    for (size_t layerPos = 0; layerPos < layers.size(); ++layerPos) {
        const LayerView& layer = layers[layerPos];
        if (layer.index >= slots.size()) continue;
        CompositionStub::LayerSlot& slot = slots[layer.index];
        if (!slot.item && !slot.oldItem) continue;

        const bool isolate =
            layerHasPostTransformEffects(layer) ||
            (slot.hasLastBlend && isShaderCustomBlend(slot.lastBlend));

        if (!isolate) {
            // Batch every consecutive plain layer (no post-transform effects, native blend)
            // into a single OBS scene render straight into the accumulator. This removes the
            // per-layer transparent isolate + full-canvas shader composite passes.
            for (CompositionStub::LayerSlot& other : slots) {
                if (other.item) obs_sceneitem_set_visible(other.item, false);
                if (other.oldItem) obs_sceneitem_set_visible(other.oldItem, false);
            }
            size_t batchEnd = layerPos;
            for (; batchEnd < layers.size(); ++batchEnd) {
                const LayerView& candidate = layers[batchEnd];
                if (candidate.index >= slots.size()) break;
                CompositionStub::LayerSlot& candidateSlot = slots[candidate.index];
                const bool candidateIsolate =
                    layerHasPostTransformEffects(candidate) ||
                    (candidateSlot.hasLastBlend && isShaderCustomBlend(candidateSlot.lastBlend));
                if (candidateIsolate) break;
                if (!candidateSlot.item && !candidateSlot.oldItem) continue;
                const core::BlendMode mode =
                    candidateSlot.hasLastBlend ? candidateSlot.lastBlend : candidate.blend;
                if (candidateSlot.item) {
                    obs_sceneitem_set_blending_mode(candidateSlot.item, obsBlend(mode));
                    obs_sceneitem_set_visible(candidateSlot.item, true);
                }
                if (candidateSlot.oldItem) {
                    obs_sceneitem_set_blending_mode(candidateSlot.oldItem, obsBlend(mode));
                    obs_sceneitem_set_visible(candidateSlot.oldItem, true);
                }
            }
            gs_texrender_reset(accum);
            if (gs_texrender_begin(accum, w, h)) {
                gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                obs_source_video_render(sceneSrc);
                gs_texrender_end(accum);
            }
            layerPos = batchEnd - 1;
            continue;
        }

        for (size_t i = 0; i < slots.size(); ++i) {
            CompositionStub::LayerSlot& other = slots[i];
            if (other.item) obs_sceneitem_set_visible(other.item, false);
            if (other.oldItem) obs_sceneitem_set_visible(other.oldItem, false);
        }

        // Isolation renders with plain Normal blending; the desired clip/layer blend mode is
        // applied later when the finished layer texture is composited over the accumulator.
        if (slot.item) obs_sceneitem_set_blending_mode(slot.item, OBS_BLEND_NORMAL);
        if (slot.oldItem) obs_sceneitem_set_blending_mode(slot.oldItem, OBS_BLEND_NORMAL);

        auto renderVisibleItem = [&](obs_sceneitem_t* visible,
                                     gs_texrender_t* target) -> gs_texture_t* {
            if (!target || !sceneSrc || !visible) return nullptr;
            for (size_t i = 0; i < slots.size(); ++i) {
                CompositionStub::LayerSlot& other = slots[i];
                if (other.item)
                    obs_sceneitem_set_visible(other.item,
                                              &other == &slot && other.item == visible);
                if (other.oldItem)
                    obs_sceneitem_set_visible(other.oldItem,
                                              &other == &slot && other.oldItem == visible);
            }
            gs_texrender_reset(target);
            if (!gs_texrender_begin(target, w, h)) return nullptr;
            vec4 zero;
            vec4_set(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
            gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
            gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
            obs_source_video_render(sceneSrc);
            gs_texrender_end(target);
            return gs_texrender_get_texture(target);
        };

        auto evaluatePostChain = [&](const ClipFxSnapshot& snapshot, double triggerTime,
                                     bool queryCurrentMediaProgress)
            -> std::vector<core::Effect> {
            std::vector<core::Effect> out;
            if (snapshot.clipId == 0 ||
                snapshot.preTransformCount >= static_cast<int>(snapshot.effects.size()))
                return out;
            const std::vector<core::Effect> post(snapshot.effects.begin() +
                                                     snapshot.preTransformCount,
                                                 snapshot.effects.end());
            if (!hasRenderableEffects(post)) return out;
            core::ModContext fx;
            fx.time = time;
            fx.beat = beat;
            fx.dashboard = dashboard;
            fx.crossfaderPhase = crossfaderPhase;
            fx.compositionFft = compFft;
            fx.externalFft = externalFft;
            fx.clipFft = layer.clip_fft;
            fx.envelopeElapsed = triggerTime > 0.0 ? time - triggerTime : -1.0;
            if (queryCurrentMediaProgress && layer.clip && slot.source) {
                const core::Clip& clip = *layer.clip;
                const std::string id = sourceId(clip.source);
                const bool media =
                    isMediaSource(id) && !clipUsesNativeMediaVideo(clip);
                if (media && effectsNeedClipProgress(post)) {
                    const int64_t dur = obs_source_media_get_duration(slot.source);
                    const int64_t pos = obs_source_media_get_time(slot.source);
                    if (dur > 0)
                        fx.clipProgress = std::clamp(
                            static_cast<float>(pos) / static_cast<float>(dur), 0.0f, 1.0f);
                }
            }
            return core::evaluateEffectChain(post, fx);
        };

        std::vector<core::Effect> layerChain;
        if (!layer.effects.empty() && hasRenderableEffects(layer.effects)) {
            core::ModContext fx;
            fx.time = time;
            fx.beat = beat;
            fx.dashboard = dashboard;
            fx.crossfaderPhase = crossfaderPhase;
            fx.compositionFft = compFft;
            fx.externalFft = externalFft;
            fx.clipFft = layer.clip_fft;
            fx.envelopeElapsed =
                slot.triggerTime > 0.0 ? time - slot.triggerTime : -1.0;
            if (layer.clip && slot.source) {
                const core::Clip& clip = *layer.clip;
                const std::string id = sourceId(clip.source);
                const bool media =
                    isMediaSource(id) && !clipUsesNativeMediaVideo(clip);
                if (media && effectsNeedClipProgress(layer.effects)) {
                    const int64_t dur = obs_source_media_get_duration(slot.source);
                    const int64_t pos = obs_source_media_get_time(slot.source);
                    if (dur > 0)
                        fx.clipProgress = std::clamp(
                            static_cast<float>(pos) / static_cast<float>(dur), 0.0f, 1.0f);
                }
            }
            layerChain = core::evaluateEffectChain(layer.effects, fx);
        }

        const bool hasCurrent = slot.item && slot.source;
        const bool hasOld = slot.oldItem && slot.oldSource;
        if (!hasCurrent && !hasOld) continue;

        std::vector<core::Effect> currentPost;
        std::vector<core::Effect> oldPost;
        if (hasCurrent && layer.clip) {
            // Keep the current clip's snapshot fresh even if the clip was edited while live.
            if (snapshotDiffers(slot.clipFx, *layer.clip))
                slot.clipFx = makeClipFxSnapshot(*layer.clip);
            currentPost = evaluatePostChain(slot.clipFx, slot.triggerTime, true);
        }
        if (hasOld) oldPost = evaluatePostChain(slot.oldClipFx, slot.oldStart, false);
        const bool currentHasPost = hasRenderableEffects(currentPost);
        const bool oldHasPost = hasRenderableEffects(oldPost);
        const bool layerHasFx = hasRenderableEffects(layerChain);

        gs_texture_t* layerTex = nullptr;
        bool layerTopStraight = false;
        const core::BlendMode mode = slot.hasLastBlend ? slot.lastBlend : layer.blend;

        if (hasCurrent && hasOld) {
            // Crossfade: each clip gets its own post-transform chain, then the two clip
            // textures are alpha-merged into one layer texture and layer.effects runs once
            // on that mixed result.
            gs_texture_t* oldTex = renderVisibleItem(slot.oldItem, ctx->layerClipTr);
            bool oldStraight = false;
            if (oldTex && oldHasPost) {
                gs_texture_t* fxOut =
                    applyEffectChain(ctx->oldClipFxTr, oldTex, oldPost, w, h);
                if (fxOut) {
                    oldTex = fxOut;
                    oldStraight = true;
                }
            }
            gs_texture_t* newTex = renderVisibleItem(slot.item, ctx->layerSceneTr);
            bool newStraight = false;
            if (newTex && currentHasPost) {
                gs_texture_t* fxOut =
                    applyEffectChain(ctx->clipFxTr, newTex, currentPost, w, h);
                if (fxOut) {
                    newTex = fxOut;
                    newStraight = true;
                }
            }
            if (oldTex && newTex &&
                mergeLayerTextures(ctx->layerMixTr, oldTex, oldStraight, newTex,
                                   newStraight, w, h)) {
                layerTex = gs_texrender_get_texture(ctx->layerMixTr);
                layerTopStraight = false;
            } else if (newTex) {
                layerTex = newTex;
                layerTopStraight = newStraight;
            } else if (oldTex) {
                layerTex = oldTex;
                layerTopStraight = oldStraight;
            }
            if (layerTex && layerHasFx) {
                gs_texture_t* fxOut =
                    applyEffectChain(ctx->layerFxTr, layerTex, layerChain, w, h);
                if (!fxOut) continue;
                layerTex = fxOut;
                layerTopStraight = true;
            }
        } else {
            obs_sceneitem_t* onlyItem = hasCurrent ? slot.item : slot.oldItem;
            const std::vector<core::Effect>& clipPost = hasCurrent ? currentPost : oldPost;
            const bool clipHasPost = hasCurrent ? currentHasPost : oldHasPost;
            gs_texture_t* clipTex = renderVisibleItem(onlyItem, ctx->layerSceneTr);
            if (!clipTex) continue;
            bool clipStraight = false;
            if (clipHasPost) {
                gs_texture_t* fxOut =
                    applyEffectChain(ctx->clipFxTr, clipTex, clipPost, w, h);
                if (fxOut) {
                    clipTex = fxOut;
                    clipStraight = true;
                }
            }
            // Fast drop-shadow-over-accumulator path remains available when no clip post
            // effect or crossfade is involved.
            if (!clipStraight && !layerTopStraight && mode == core::BlendMode::Normal &&
                scratch && layerChain.size() == 1 &&
                layerChain[0].kind == "drop_shadow" && layerChain[0].enabled &&
                layerChain[0].mix.value > 0.0001f) {
                gs_texture_t* baseTex = gs_texrender_get_texture(accum);
                if (baseTex && applyDropShadowOverAccum(scratch, baseTex, clipTex,
                                                        layerChain[0], w, h)) {
                    std::swap(accum, scratch);
                    continue;
                }
            }
            if (layerHasFx) {
                gs_texture_t* fxOut =
                    applyEffectChain(ctx->layerFxTr, clipTex, layerChain, w, h);
                if (!fxOut) continue;
                clipTex = fxOut;
                layerTopStraight = true;
            } else {
                layerTopStraight = clipStraight;
            }
            layerTex = clipTex;
        }
        if (!layerTex) continue;
        compositeLayerTop(ctx, accum, scratch, layerTex, mode, layerTopStraight, w, h);
    }

    for (CompositionStub::LayerSlot& slot : slots) {
        if (slot.item) obs_sceneitem_set_visible(slot.item, true);
        if (slot.oldItem) obs_sceneitem_set_visible(slot.oldItem, true);
    }

    if (drawSolids) {
        bool any = false;
        for (const LayerView& layer : layers) {
            if (layer.clip && !isObsClip(*layer.clip) &&
                !core::isPureMidiClipSource(layer.clip->source)) {
                any = true;
                break;
            }
        }
        if (any) {
            gs_texture_t* under = gs_texrender_get_texture(accum);
            if (under) {
                gs_texrender_reset(scratch);
                if (gs_texrender_begin(scratch, w, h)) {
                    vec4 black;
                    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
                    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
                    gs_ortho(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h),
                             -100.0f, 100.0f);
                    gs_effect_t* def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
                    if (def) {
                        gs_effect_set_texture_srgb(gs_effect_get_param_by_name(def, "image"),
                                                   under);
                        gs_blend_state_push();
                        gs_enable_blending(false);
                        while (gs_effect_loop(def, "Draw")) gs_draw_sprite(under, 0, w, h);
                        gs_blend_state_pop();
                    }
                    gs_blend_state_push();
                    gs_enable_blending(true);
                    gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                    for (const LayerView& layer : layers) {
                        if (!layer.clip || isObsClip(*layer.clip) ||
                            core::isPureMidiClipSource(layer.clip->source))
                            continue;
                        const float opacity =
                            layer.video * std::clamp(layer.clip->opacity, 0.0f, 1.0f);
                        vec4 color = clipColor(layer.clip->id, time);
                        color.w = opacity;
                        drawSolidClip(ctx, *layer.clip, ortho, color);
                    }
                    gs_blend_state_pop();
                    gs_texrender_end(scratch);
                    std::swap(accum, scratch);
                }
            }
        }
    }
}

void removeSlotItem(CompositionStub::LayerSlot& slot) {
    if (slot.oldItem) {
        obs_sceneitem_remove(slot.oldItem);
        slot.oldItem = nullptr;
        slot.oldSource = nullptr;
    }
    if (slot.item) {
        obs_sceneitem_remove(slot.item);
        slot.item = nullptr;
        slot.source = nullptr;
    }
    slot.generation = 0;
    slot.fadeDur = 0.0;
    slot.oldDur = 0.0;
    slot.lastOpacity = -1.0f;
    slot.lastOldOpacity = -1.0f;
    slot.hasLastBlend = false;
    slot.isolationBlend = false;
    slot.hasLastChannels = false;
    slot.transformCache = {};
}

void startFadeOut(CompositionStub* ctx, CompositionStub::LayerSlot& slot, double now,
                  double duration) {
    if (!slot.item) return;
    if (slot.oldItem) {
        obs_sceneitem_remove(slot.oldItem);
        slot.oldItem = nullptr;
        slot.oldSource = nullptr;
    }
    slot.oldItem = slot.item;
    slot.oldSource = slot.source;
    slot.oldStart = now;
    slot.oldDur = duration;
    slot.item = nullptr;
    slot.source = nullptr;
    slot.generation = 0;
    slot.lastOldOpacity = -1.0f;
    slot.transformCache = {};
}

void switchItem(CompositionStub* ctx, CompositionStub::LayerSlot& slot, obs_source_t* source,
                uint64_t generation, double now, double duration, core::BlendMode blend) {
    if (slot.oldItem) {
        obs_sceneitem_remove(slot.oldItem);
        slot.oldItem = nullptr;
        slot.oldSource = nullptr;
    }
    if (slot.item) {
        slot.oldItem = slot.item;
        slot.oldSource = slot.source;
        slot.oldStart = now;
        slot.oldDur = duration;
        slot.item = nullptr;
        slot.source = nullptr;
    }

    obs_sceneitem_t* item = obs_scene_add(ctx->scene, source);
    if (item) {
        fitItem(ctx, item);
        obs_sceneitem_set_blending_mode(item, obsBlend(blend));
    }

    slot.item = item;
    slot.source = source;
    slot.generation = generation;
    slot.fadeStart = now;
    slot.fadeDur = duration;
    slot.lastOpacity = -1.0f;
    slot.clipW = -1;
    slot.clipH = -1;
    slot.clipResize = -1;
    slot.hasLastChannels = false;
    slot.lastBlend = blend;
    slot.hasLastBlend = true;
    slot.transformCache = {};
    slot.triggerTime = now;
}

void reorderLayers(CompositionStub* ctx) {
    for (size_t i = 0; i < ctx->slots.size(); ++i) {
        if (ctx->slots[i].item)
            obs_sceneitem_set_order_position(ctx->slots[i].item, static_cast<int>(i));
    }
}

/// Cache identity of the OBS source a clip needs. A warped media clip renders through
/// rona_media in warp mode; toggling warp changes the key so the decoder is recreated with
/// the right cadence wiring.
std::string effectiveSourceKey(const core::Clip& clip) {
    std::string cookedPath;
    if (cookedPathForClip(clip, cookedPath)) {
        // Cooked playback is a separate source identity; toggling Freeze or recooking
        // changes the key and recreates the source from the new HAP file.
        return std::string("cooked|") + cookedPath + "|" + clip.cook.cook_key;
    }
    if (clipHasSplitMediaGraph(clip) && clipGraphUsesNodeVisuals(clip)) {
        // Source identity covers topology/types/cables/node-data only. Scalar node params,
        // layout positions and the pinned list are pushed as lightweight param patches, so
        // dragging Transform / 3D light-camera-material / visual FX sliders never recreates
        // the source (which would reload glTF assets and reset animation time). Non-scalar
        // params stay in the signature as a safe fallback.
        std::function<void(core::NodeGraph&)> normalizeSignature =
            [&](core::NodeGraph& graph) {
                graph.exposed.clear();
                graph.view = {};
                for (core::NodeGraphNode& node : graph.nodes) {
                    node.x = 0.0f;
                    node.y = 0.0f;
                    node.width = 0.0f;
                    node.height = 0.0f;
                    core::json remaining = core::json::object();
                    if (node.params.is_object()) {
                        for (auto it = node.params.begin(); it != node.params.end(); ++it) {
                            const core::json& value = it.value();
                            if (!value.is_number() && !value.is_boolean() &&
                                !value.is_string())
                                remaining[it.key()] = value;
                        }
                    }
                    node.params = std::move(remaining);
                    if (!core::isContainerType(node.type) || !node.data.is_object()) continue;
                    const auto graphIt = node.data.find("graph");
                    if (graphIt == node.data.end()) continue;
                    core::NodeGraph child;
                    if (graphIt->is_object()) {
                        child = core::NodeGraph::fromJson(*graphIt);
                    } else if (graphIt->is_string()) {
                        const core::json parsed = core::json::parse(
                            graphIt->get<std::string>(), nullptr, false);
                        if (parsed.is_discarded() || !parsed.is_object()) continue;
                        child = core::NodeGraph::fromJson(parsed);
                    } else {
                        continue;
                    }
                    normalizeSignature(child);
                    node.data["graph"] = child.toJson();
                }
            };
        core::NodeGraph g = clip.clip_graph->graph;
        normalizeSignature(g);
        const std::string graph = g.toJson().dump();
        uint64_t hash = 1469598103934665603ull;
        for (unsigned char c : graph) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        return std::string("rona_nodes|graph|") + std::to_string(hash);
    }
    if (core::clipUsesHardwareVideoPath(clip)) {
        // Hardware-accelerated H.264 short-GOP path: key includes the optimized file so
        // Batch Optimize / relink immediately recreates the FFmpeg source.
        return std::string("ffmpeg_source|hw|") + core::clipEngineVideoFile(clip);
    }
    if (clipUsesNativeMediaVideo(clip)) {
        // The native video source (warped or trimmed Loop) also depends on the media/proxy file so a proxy
        // becoming ready (or a replaced local_file) recreates the decoder with the new file.
        std::string proxy;
        {
            std::lock_guard<std::mutex> lock(g_proxiesMutex);
            const auto it = g_proxies.find(clip.id);
            if (it != g_proxies.end()) proxy = it->second;
        }
        const std::string file = core::clipEngineVideoFile(clip);
        return std::string("rona_media|warp|") + (proxy.empty() ? file : proxy);
    }
    const std::string id = sourceId(clip.source);
    if (id == "rona_media") return "rona_media|plain";
    return id;
}

obs_source_t* sourceForClip(CompositionStub* ctx, const core::Clip& clip, double now) {
    const bool nodeVisuals =
        core::clipHasSplitMediaGraph(clip) && core::clipGraphUsesNodeVisuals(clip);
    const std::string declaredId = sourceId(clip.source);
    std::string cookedPath;
    bool cookedActive = false;
    if (cookedPathForClip(clip, cookedPath)) {
        const auto verified = ctx->cookVerified.find(clip.id);
        if (verified != ctx->cookVerified.end() && verified->second == clip.cook.cook_key) {
            cookedActive = true;
        } else if (verifyCookedKeyForClip(clip)) {
            ctx->cookVerified[clip.id] = clip.cook.cook_key;
            cookedActive = true;
        } else {
            ctx->cookVerified.erase(clip.id);
        }
    } else {
        ctx->cookVerified.erase(clip.id);
    }
    auto dropCachedSource = [&]() {
        obs_source_t* stale = nullptr;
        {
            std::lock_guard<std::mutex> lock(ctx->videosMutex);
            const auto found = ctx->videos.find(clip.id);
            if (found != ctx->videos.end()) {
                stale = found->second.src;
                ctx->videos.erase(found);
            }
        }
        if (!stale) return;
        detachNativeFftProbe(stale);
        if (auto filter = ctx->filters.find(stale); filter != ctx->filters.end()) {
            obs_source_filter_remove(stale, filter->second);
            obs_source_release(filter->second);
            ctx->filters.erase(filter);
        }
        ctx->sourceLooks.erase(stale);
        forgetClipEffects(stale);
        obs_source_release(stale);
    };
    // Audio-only cook (e.g. MIDI clip or audio-only node instrument): HAP/MOV is absent,
    // so there is no video source at all. Suppress the live node-graph source once the
    // baked audio key is verified (the audio engine plays the baked sidecar instead).
    if (!cookedActive && clip.cook.enabled && clip.cook.has_audio && clip.cook.file.empty() &&
        !clip.cook.cook_key.empty()) {
        bool audioCookActive = false;
        const auto verified = ctx->cookVerified.find(clip.id);
        if (verified != ctx->cookVerified.end() && verified->second == clip.cook.cook_key) {
            audioCookActive = true;
        } else if (verifyCookedKeyForClip(clip)) {
            ctx->cookVerified[clip.id] = clip.cook.cook_key;
            audioCookActive = true;
        } else {
            ctx->cookVerified.erase(clip.id);
        }
        if (audioCookActive) {
            dropCachedSource();
            return nullptr;
        }
    }
    if (!cookedActive && declaredId.empty() && !nodeVisuals) {
        dropCachedSource();
        return nullptr;
    }
    // Audio-only split ClipGraph (or a video cable disconnected from Clip Output): do not
    // create a video slot for the clip and release any cached source for it immediately.
    if (!cookedActive && core::clipHasSplitMediaGraph(clip) &&
        !core::clipEngineHasVideoLane(clip)) {
        dropCachedSource();
        return nullptr;
    }
    const bool nativeVideo = clipUsesNativeMediaVideo(clip);
    const std::string wantKey = effectiveSourceKey(clip);
    obs_source_t* stale = nullptr;
    {
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        const auto found = ctx->videos.find(clip.id);
        if (found != ctx->videos.end()) {
            if (found->second.sourceKey.empty()) {
                // Entries created before sourceKey existed keep their declared id.
                found->second.sourceKey = wantKey;
            }
            if (found->second.sourceKey == wantKey) {
                found->second.lastUsed = now;
                return found->second.src;
            }
            // Warp toggled: the effective OBS source type changed (ffmpeg <-> rona_media),
            // so the old decoder must be replaced rather than settings-updated.
            stale = found->second.src;
            ctx->videos.erase(found);
        }
    }
    if (stale) {
        detachNativeFftProbe(stale);
        if (auto filter = ctx->filters.find(stale); filter != ctx->filters.end()) {
            obs_source_filter_remove(stale, filter->second);
            obs_source_release(filter->second);
            ctx->filters.erase(filter);
        }
        ctx->sourceLooks.erase(stale);
        forgetClipEffects(stale);
        obs_source_release(stale);
    }

    std::string proxy;
    {
        std::lock_guard<std::mutex> lock(g_proxiesMutex);
        const auto it = g_proxies.find(clip.id);
        if (it != g_proxies.end()) proxy = it->second;
    }
    const bool media = isMediaSource(declaredId) && !nativeVideo;
    const bool nativeMedia = declaredId == "rona_media" || nativeVideo;
    const float projectBpm = g_mix && g_mix->comp ? g_mix->comp->bpm : core::kBpmSyncReference;
    const int speedPercent = core::clipSpeedPercent(clip, projectBpm);
    obs_source_t* source =
        cookedActive
            ? createCookedSource(cookedPath, clip.name.empty() ? "Clip" : clip.name)
            : createClipSource(clip.source, clip.name.empty() ? "Clip" : clip.name, proxy,
                               (media || nativeMedia) ? speedPercent : -1, &clip);
    if (!source) return nullptr;
    ctx->sourceLooks[source].cooked = cookedActive;
    if (std::getenv("RONA_COOK_DEBUG")) {
        std::fprintf(stderr, "rona-cook: play clip=%llu cooked=%d file=%s\n",
                     static_cast<unsigned long long>(clip.id), cookedActive ? 1 : 0,
                     cookedActive ? cookedPath.c_str() : "-");
    }
    obs_source_t* existing = nullptr;
    {
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        auto [it, inserted] =
            ctx->videos.emplace(clip.id, CompositionStub::VideoEntry{source, now, wantKey});
        if (!inserted) {
            // Another thread created it first; refresh its LRU stamp and reuse it.
            it->second.lastUsed = now;
            existing = it->second.src;
        }
    }
    if (existing) {
        // Never keep a duplicate decoder alive: drop the source we just created and reuse
        // the already-registered one. Callers borrow the map-owned pointer.
        obs_source_release(source);
        return existing;
    }
    attachNativeFftProbe(clip.id, source);
    return source;
}

/// Applies the transport-owned media settings. Looping is left to OBS only in Loop mode;
/// the other modes pause at the trim out point. clear_on_media_end stays off so a held
/// frame does not disappear, and user settings (restart on activate, close when inactive)
/// are never overridden here.
void applyPlayMode(obs_source_t* source, const core::Clip& clip) {
    // Keep the media source looping for every forward Loop clip, including trimmed ones:
    // the UI transport drives the In/Out boundary seek, and the source must never fall
    // into ENDED while that seek is in flight (which would stop trimmed audio playback).
    const bool wantLoop =
        clip.play_mode == core::PlayMode::Loop &&
        clip.direction == 0 &&
        (clip.transport_mode == 0 || clip.transport_mode == 1) &&
        clip.beat_loop == 0;
    obs_data_t* settings = obs_source_get_settings(source);
    const bool curLoop = obs_data_get_bool(settings, "looping");
    const bool curClear = obs_data_get_bool(settings, "clear_on_media_end");
    // CRITICAL: `obs-ffmpeg`'s `ffmpeg_source_update` destroys and restarts the entire FFmpeg
    // hardware decoder whenever `obs_source_update` is called, even if settings did not change!
    // Only call `obs_source_update` when `looping` or `clear_on_media_end` actually changed.
    if (curLoop != wantLoop || curClear != false) {
        obs_data_set_bool(settings, "looping", wantLoop);
        obs_data_set_bool(settings, "clear_on_media_end", false);
        obs_source_update(source, settings);
    }
    obs_data_release(settings);
}

void pushEvent(size_t layer, uint64_t clipId, MixEventKind kind) {
    if (!g_mix) return;
    std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
    g_mix->events.push_back(MixEvent{kind, layer, clipId});
}

void applySourceUpdates(CompositionStub* ctx, std::vector<SourceUpdate> updates) {
    for (const SourceUpdate& update : updates) {
        obs_source_t* source = nullptr;
        {
            std::lock_guard<std::mutex> lock(ctx->videosMutex);
            const auto it = ctx->videos.find(update.clip_id);
            if (it == ctx->videos.end()) continue;
            source = obs_source_get_ref(it->second.src);
        }
        if (!source) continue;
        {
            // A warped media clip is rendered through rona_media even though the clip
            // model keeps its ffmpeg_source identity; ignore updates addressed to a
            // different OBS implementation so we never overwrite native decoder settings.
            const char* actualId = obs_source_get_id(source);
            const std::string actual = actualId ? actualId : std::string();
            if (actual == "rona_media" && update.id != "rona_media") {
                obs_source_release(source);
                continue;
            }
            if (actual != "rona_media" && update.id == "rona_media") {
                obs_source_release(source);
                continue;
            }
            if (actual == "rona_nodes" && update.id != "rona_nodes") {
                obs_source_release(source);
                continue;
            }
            // Cooked HAP sources are immutable playback of the baked cycle: live graph
            // updates/patches must not touch (or restart) their FFmpeg decoder.
            if (isCookedSource(ctx, source)) {
                obs_source_release(source);
                continue;
            }
        }
        // Parameter-only node-graph modulation patch: do not copy the source's stored
        // settings (which include the full graph JSON) or run the OBS source-update path
        // for every tick; NodeGraphSource applies the small patch directly.
        if (update.id == "rona_nodes" && update.settings.is_object() &&
            update.settings.contains("param_patch") &&
            update.settings["param_patch"].is_string()) {
            obs_data_t* patchData = obs_data_create();
            applyJsonSettings(patchData, update.settings);
            obs_source_update(source, patchData);
            obs_data_release(patchData);
            obs_source_release(source);
            continue;
        }
        core::json settings = update.settings;
        if (settings.is_object()) {
            std::string proxy;
            {
                std::lock_guard<std::mutex> lock(g_proxiesMutex);
                const auto it = g_proxies.find(update.clip_id);
                if (it != g_proxies.end()) proxy = it->second;
            }
            if (update.id == "browser_source") {
                const std::string served =
                    servedHtmlUrl(update.clip_id, settings.value("url", std::string()));
                if (!served.empty()) {
                    settings["url"] = served;
                    settings["is_local_file"] = false;
                }
            }
            // Never let a settings update swap a proxied clip back to the original file,
            // UNLESS the source is currently playing the original file smoothly (defer swap
            // until retrigger so live playback never flashes black or jumps to 0:00).
            if (!proxy.empty()) {
                obs_data_t* curSettings = obs_source_get_settings(source);
                const char* curLocal = obs_data_get_string(curSettings, "local_file");
                const std::string curFile = curLocal ? curLocal : std::string();
                obs_data_release(curSettings);
                const bool currentlyPlaying =
                    obs_source_media_get_state(source) == OBS_MEDIA_STATE_PLAYING;
                if (curFile == proxy || !currentlyPlaying) {
                    settings["is_local_file"] = true;
                    settings["local_file"] = proxy;
                } else if (!curFile.empty()) {
                    settings["is_local_file"] = true;
                    settings["local_file"] = curFile;
                }
            }
        }
        obs_data_t* data = obs_source_get_settings(source);
        if (update.id == "ffmpeg_source" || update.id == "vlc_source") {
            // Skip redundant `obs_source_update` calls on `ffmpeg_source` when no media
            // decoder parameter actually changed — prevents accidental decoder teardowns!
            bool anyDiff = false;
            if (settings.is_object()) {
                for (auto it = settings.begin(); it != settings.end(); ++it) {
                    const std::string& k = it.key();
                    if (it.value().is_boolean()) {
                        if (obs_data_get_bool(data, k.c_str()) != it.value().get<bool>()) {
                            anyDiff = true;
                            break;
                        }
                    } else if (it.value().is_number_integer()) {
                        if (obs_data_get_int(data, k.c_str()) != it.value().get<long long>()) {
                            anyDiff = true;
                            break;
                        }
                    } else if (it.value().is_string()) {
                        const char* curS = obs_data_get_string(data, k.c_str());
                        if ((curS ? std::string(curS) : std::string()) !=
                            it.value().get<std::string>()) {
                            anyDiff = true;
                            break;
                        }
                    } else {
                        anyDiff = true;
                        break;
                    }
                }
            }
            if (!anyDiff) {
                obs_data_release(data);
                obs_source_release(source);
                continue;
            }
        }
        if (update.id == "rona_nodes") {
            const auto graphIt = settings.find("graph");
            if (graphIt != settings.end() && graphIt->is_object())
                settings["graph"] = graphIt->dump();
            // Only clear `captured` if the clip has not yet published its initial still to
            // `knownThumbs`; otherwise 30 Hz parameter modulation streams would trigger
            // repeated GPU stage-surface readbacks and inspector rebuilds.
            bool alreadyKnown = false;
            if (g_mix) {
                std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
                alreadyKnown = g_mix->knownThumbs.count(update.clip_id) > 0;
            }
            if (!alreadyKnown) ctx->captured.erase(update.clip_id);
            if (std::getenv("RONA_NODES_DEBUG"))
                std::fprintf(stderr, "rona-nodes source update clip=%llu graph=%zu bytes\n",
                             static_cast<unsigned long long>(update.clip_id),
                             settings.contains("graph") && settings["graph"].is_string()
                                 ? settings["graph"].get<std::string>().size()
                                 : 0u);
        }
        applyJsonSettings(data, settings);
        if (update.id == "rona_nodes") {
            // Full graph updates arrive on `data` copied from the source's stored settings.
            // Drop any old parameter patch so NodeGraphSource compiles the new graph instead
            // of re-applying a stale patch (pinned slider -> Node Editor edits ignored bug).
            obs_data_set_string(data, "param_patch", "");
        }
        obs_source_update(source, data);
        obs_data_release(data);
        obs_source_release(source);
    }
}

void stopPreview(CompositionStub* ctx) {
    if (ctx->previewShown) {
        // A borrowed output source must keep playing for the composition.
        if (ctx->previewBorrowed != ctx->previewShown)
            obs_source_media_stop(ctx->previewShown);
        obs_source_dec_showing(ctx->previewShown);
        obs_source_dec_active(ctx->previewShown);
        ctx->previewShown = nullptr;
    }
    if (ctx->previewItem) {
        obs_sceneitem_remove(ctx->previewItem);
        ctx->previewItem = nullptr;
    }
    ctx->previewTransform = {};
    if (ctx->previewBorrowed) {
        obs_source_release(ctx->previewBorrowed);
        ctx->previewBorrowed = nullptr;
    }
    ctx->previewItemClipId = 0;
}

/// Returns the output context's source for a clip (with a reference). The preview monitor
/// reuses it when the clip is also active: media seeking on a preview-only source is not
/// honoured by libobs, and sharing keeps trim/scrub in sync with the output.
obs_source_t* acquireOutputSource(const core::Clip& clip, double now) {
    bool activeOnOutput = false;
    if (g_mix) {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        if (g_mix->comp) {
            for (size_t l = 0; l < g_mix->layers.size() && l < g_mix->comp->layers.size(); ++l) {
                const auto& rt = g_mix->layers[l];
                const core::Clip* slot = activeClipFor(*g_mix->comp, rt, l);
                if (slot && slot->id == clip.id) {
                    activeOnOutput = true;
                    break;
                }
            }
        }
        if (!activeOnOutput && g_mix->studioMode && g_mix->program.valid) {
            for (size_t l = 0;
                 l < g_mix->program.layers.size() && l < g_mix->program.comp.layers.size(); ++l) {
                const auto& rt = g_mix->program.layers[l];
                const core::Clip* slot = activeClipFor(g_mix->program.comp, rt, l);
                if (slot && slot->id == clip.id) {
                    activeOnOutput = true;
                    break;
                }
            }
        }
    }

    const std::string wantKey = effectiveSourceKey(clip);
    // Snapshot the output contexts with a reference to each OBS source, then release the
    // global contexts lock. Creating a decoder source (sourceForClip) is slow and must never
    // run while holding g_contextsMutex, or UI calls like clipMediaDuration/acquireSource
    // stall for hundreds of milliseconds whenever a new video clip is triggered.
    std::vector<std::pair<CompositionStub*, obs_source_t*>> contexts;
    {
        std::lock_guard<std::mutex> lock(g_contextsMutex);
        for (CompositionStub* outCtx : g_contexts) {
            if (outCtx->isPreview || !outCtx->self) continue;
            contexts.emplace_back(outCtx, obs_source_get_ref(outCtx->self));
        }
    }

    obs_source_t* result = nullptr;
    for (const auto& [outCtx, ref] : contexts) {
        (void)ref;
        std::lock_guard<std::mutex> lock(outCtx->videosMutex);
        const auto found = outCtx->videos.find(clip.id);
        if (found != outCtx->videos.end() && found->second.src &&
            found->second.sourceKey == wantKey) {
            found->second.lastUsed = now;
            result = obs_source_get_ref(found->second.src);
            break;
        }
    }
    if (!result && activeOnOutput && !contexts.empty()) {
        // Pre-seed into the output context on Frame 0 if already active on an output layer
        // so Preview and Output share 1 single D3D11VA hardware decoder instead of spawning 2!
        obs_source_t* created = sourceForClip(contexts.front().first, clip, now);
        if (created) result = obs_source_get_ref(created);
    }
    for (const auto& [outCtx, ref] : contexts) {
        (void)outCtx;
        if (ref) obs_source_release(ref);
    }
    return result;
}

/// Drops the cached OBS sources and their opacity filters. Used when a project is
/// replaced so ids from the new project can never hit stale sources.
void releaseVideoSources(CompositionStub* ctx) {
    std::vector<obs_source_t*> sources;
    {
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        sources.reserve(ctx->videos.size());
        for (const auto& entry : ctx->videos)
            if (entry.second.src) sources.push_back(entry.second.src);
        ctx->videos.clear();
    }
    for (obs_source_t* source : sources) {
        detachNativeFftProbe(source);
        if (auto filter = ctx->filters.find(source); filter != ctx->filters.end()) {
            obs_source_filter_remove(source, filter->second);
            obs_source_release(filter->second);
            ctx->filters.erase(filter);
        }
        ctx->sourceLooks.erase(source);
        forgetClipEffects(source);
        obs_source_release(source);
    }
    // Pointers can be reused by the next project, so no per-source record may survive.
    ctx->sourceLooks.clear();
    ctx->cookVerified.clear();
}

void resetContext(CompositionStub* ctx) {
    stopPreview(ctx);
    for (auto& slot : ctx->slots) removeSlotItem(slot);
    ctx->slots.clear();
    for (auto& slot : ctx->programSlots) removeSlotItem(slot);
    ctx->programSlots.clear();
    ctx->programGeneration = 0;
    ctx->programFrameValid = false;
    ctx->programOutput = nullptr;
    ctx->canvasFrameValid = false;
    ctx->canvasOutput = nullptr;
    ctx->canvasIdleCached = false;
    ctx->canvasTexW = 0;
    ctx->canvasTexH = 0;
    if (ctx->selectionItem) {
        obs_sceneitem_remove(ctx->selectionItem);
        ctx->selectionItem = nullptr;
    }
    ctx->selectionTransform = {};
    ctx->selectionSource = nullptr;
    ctx->selectionFrameValid = false;
    ctx->captured.clear();
    ctx->thumbPending.clear();
    ctx->thumbAttempts.clear();
    ctx->nextEvict = 0.0;
    releaseVideoSources(ctx);
}

/// Releases sources that are not in any scene and have been idle for a while. Keeps
/// decoder/CEF usage proportional to what is actually on screen.
void evictSources(CompositionStub* ctx, double now) {
    if (now < ctx->nextEvict) return;
    ctx->nextEvict = now + 5.0;

    auto referenced = [&](obs_source_t* source) {
        if (ctx->previewShown == source) return true;
        if (ctx->selectionSource == source) return true;
        for (const auto& slot : ctx->slots)
            if (slot.source == source || slot.oldSource == source) return true;
        for (const auto& slot : ctx->programSlots)
            if (slot.source == source || slot.oldSource == source) return true;
        return false;
    };

    std::vector<obs_source_t*> evicted;
    {
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        for (auto it = ctx->videos.begin(); it != ctx->videos.end();) {
            if (!referenced(it->second.src) && now - it->second.lastUsed > 30.0) {
                evicted.push_back(it->second.src);
                html::forget(it->first);
                it = ctx->videos.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (obs_source_t* source : evicted) {
        detachNativeFftProbe(source);
        if (auto filter = ctx->filters.find(source); filter != ctx->filters.end()) {
            obs_source_filter_remove(source, filter->second);
            obs_source_release(filter->second);
            ctx->filters.erase(filter);
        }
        ctx->sourceLooks.erase(source);
        forgetClipEffects(source);
        obs_source_release(source);
    }
}

void drawPreview(CompositionStub* ctx) {
    if (!g_mix) return;
    drainPendingSilenceClips(g_mix);
    if (g_mix->comp) {
        ctx->compW = static_cast<float>(std::max<int>(1, static_cast<int>(g_mix->comp->width)));
        ctx->compH = static_cast<float>(std::max<int>(1, static_cast<int>(g_mix->comp->height)));
    }
    const PreviewView view = takePreview(*g_mix);
    const bool transportPaused = view.transport_paused;
    const auto commands = takePreviewCommands(*g_mix);
    applySourceUpdates(ctx, takeSourceUpdates(*g_mix, ctx->seenUpdates));

    ctx->time = view.time;
    if (ctx->seenReset != view.reset_generation) {
        ctx->seenReset = view.reset_generation;
        resetContext(ctx);
    }

    if (!view.clip || !isObsClip(*view.clip)) {
        stopPreview(ctx);
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        g_mix->readyPreviewGeneration = 0;
        g_mix->previewHasClip = false;
        g_mix->previewPlaying = false;
        g_mix->previewTimeMs = 0;
        g_mix->previewDurationMs = 0;
        return;
    }

    perf::ScopedTimer previewTimer(perf::Metric::VideoPreview);
    obs_source_t* borrowed = acquireOutputSource(*view.clip, ctx->time);
    obs_source_t* source = borrowed ? borrowed : sourceForClip(ctx, *view.clip, ctx->time);
    if (!source) {
        stopPreview(ctx);
        return;
    }
    const bool media =
        isCookedSource(ctx, source) ||
        (isMediaSource(sourceId(view.clip->source)) && !clipUsesNativeMediaVideo(*view.clip));
    const int previewPre = core::clipPreTransformCount(*view.clip);
    // Effects before the transform are OBS source filters on the shared clip source.
    syncClipEffects(source, view.clip->effects.data(), static_cast<size_t>(previewPre));
    std::vector<core::Effect> previewChain;
    {
        core::ModContext fxContext;
        fxContext.time = view.time;
        fxContext.beat = view.beat;
        fxContext.dashboard = view.dashboard;
        fxContext.crossfaderPhase = view.crossfader_phase;
        fxContext.compositionFft = view.composition_fft;
        fxContext.externalFft = view.external_fft;
        fxContext.clipFft = view.clip_fft;
        const std::vector<core::Effect> post(view.clip->effects.begin() + previewPre,
                                             view.clip->effects.end());
        if (media && effectsNeedClipProgress(post)) {
            const int64_t duration = obs_source_media_get_duration(source);
            const int64_t position = obs_source_media_get_time(source);
            if (duration > 0)
                fxContext.clipProgress = std::clamp(
                    static_cast<float>(position) / static_cast<float>(duration), 0.0f, 1.0f);
        }
        previewChain = core::evaluateEffectChain(post, fxContext);
    }

    if (!ctx->previewScene) {
        ctx->previewScene = obs_scene_create_private("Rona Preview");
        if (!ctx->previewScene) return;
        ctx->previewSceneSrc = obs_scene_get_source(ctx->previewScene);
        obs_source_inc_showing(ctx->previewSceneSrc);
        obs_source_inc_active(ctx->previewSceneSrc);
    }

    if (ctx->previewShown != source || ctx->previewGen != view.generation ||
        ctx->previewItemClipId != view.clip->id) {
        stopPreview(ctx);
        if (borrowed) ctx->previewBorrowed = borrowed;
        obs_source_inc_showing(source);
        obs_source_inc_active(source);

        if (media && !borrowed) {
            applyPlayMode(source, *view.clip);
        }
        ctx->previewShown = source;
        ctx->previewGen = view.generation;
        ctx->previewHasChannels = false;
        ctx->previewLastOpacity = -1.0f;

        ctx->previewItem = obs_scene_add(ctx->previewScene, source);
        if (ctx->previewItem) {
            ctx->previewTransform = {};
            applyClipBounds(ctx, ctx->previewItem, *view.clip, source, nullptr,
                            &ctx->previewTransform);
            ctx->previewClipW = view.clip->width;
            ctx->previewClipH = view.clip->height;
            ctx->previewClipResize = view.clip->resize_mode;
            ctx->previewFlipH = view.clip->flip_h;
            ctx->previewFlipV = view.clip->flip_v;
        }
        ctx->previewItemClipId = view.clip->id;
        if (media && !borrowed) obs_source_media_restart(source);
        if (transportPaused) obs_source_media_play_pause(source, true);
    }

    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        g_mix->readyPreviewGeneration = view.generation;
    }
    // The transform follows the clip every frame (position/scale/rotation, optionally
    // modulated), so the preview monitor always matches the sliders and the gizmo.
    if (ctx->previewItem) {
        core::ModContext transformContext;
        transformContext.time = ctx->time;
        transformContext.beat = view.beat;
        transformContext.dashboard = view.dashboard;
        transformContext.crossfaderPhase = view.crossfader_phase;
        transformContext.compositionFft = view.composition_fft;
        transformContext.externalFft = view.external_fft;
        transformContext.clipFft = view.clip_fft;
        transformContext.envelopeElapsed = -1.0;
        if (media && clipNeedsMediaProgress(*view.clip)) {
            const int64_t duration = obs_source_media_get_duration(source);
            const int64_t position = obs_source_media_get_time(source);
            if (duration > 0)
                transformContext.clipProgress = std::clamp(
                    static_cast<float>(position) / static_cast<float>(duration), 0.0f, 1.0f);
        }
        applyClipBounds(ctx, ctx->previewItem, *view.clip, source, &transformContext,
                        &ctx->previewTransform);
        ctx->previewClipW = view.clip->width;
        ctx->previewClipH = view.clip->height;
        ctx->previewClipResize = view.clip->resize_mode;
        ctx->previewFlipH = view.clip->flip_h;
        ctx->previewFlipV = view.clip->flip_v;
    }
    if (borrowed && ctx->previewBorrowed != borrowed) obs_source_release(borrowed);

    if (media) {
        // A borrowed (live) source still accepts seeks so the preview scrubber works;
        // play/pause and restart stay preview-only to avoid stopping the composition.
        PreviewCommand lastSeek;
        bool hasSeek = false;
        for (const PreviewCommand& command : commands) {
            if (command.kind == PreviewCommand::Seek) {
                lastSeek = command;
                hasSeek = true;
                continue;
            }
            if (borrowed) continue;
            switch (command.kind) {
            case PreviewCommand::PlayPause:
                obs_source_media_play_pause(source, command.paused || transportPaused);
                break;
            case PreviewCommand::Restart:
                obs_source_media_restart(source);
                break;
            case PreviewCommand::Seek:
                break;
            }
        }
        if (hasSeek)
            obs_source_media_set_time(
                source, static_cast<int64_t>(lastSeek.seconds * 1000.0));
    }
    // Query the media clock outside the mix mutex so a busy decoder can never stall the UI
    // thread waiting on takeView/takePreview.
    const bool mediaPlaying =
        media && obs_source_media_get_state(source) == OBS_MEDIA_STATE_PLAYING;
    const int64_t mediaTime = media ? obs_source_media_get_time(source) : 0;
    const int64_t mediaDuration = media ? obs_source_media_get_duration(source) : 0;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        g_mix->previewHasClip = true;
        g_mix->previewPlaying = mediaPlaying;
        g_mix->previewTimeMs = mediaTime;
        g_mix->previewDurationMs = mediaDuration;
    }

    // The preview monitor shows the clip's own look. A borrowed output source already
    // carries the output's layer/fade opacity, so leave it alone.
    if (!borrowed) {
        float clipOpacity = std::clamp(view.clip->opacity, 0.0f, 1.0f);
        if (const auto mod = view.clip->modulation.find("video/opacity");
            mod != view.clip->modulation.end()) {
            core::ModContext modContext;
            modContext.time = view.time;
            modContext.beat = view.beat;
            modContext.dashboard = view.dashboard;
            modContext.crossfaderPhase = view.crossfader_phase;
            modContext.compositionFft = view.composition_fft;
            modContext.externalFft = view.external_fft;
            modContext.clipFft = view.clip_fft;
            if (media && mod->second.mode == core::ModMode::ClipPosition) {
                const int64_t duration = obs_source_media_get_duration(source);
                const int64_t position = obs_source_media_get_time(source);
                if (duration > 0)
                    modContext.clipProgress = std::clamp(
                        static_cast<float>(position) / static_cast<float>(duration), 0.0f,
                        1.0f);
            }
            clipOpacity = core::evaluateModulation(mod->second, modContext);
        }
        const auto& channels = view.clip->channels;
        applyLookIfNeeded(ctx, source, clipOpacity, channels);
        ctx->previewChannels = channels;
        ctx->previewHasChannels = true;
        ctx->previewLastOpacity = clipOpacity;
    }

    // The clip preview presents a single clip into the current viewport, in canvas space so
    // it matches the composition (the monitor sets the viewport to its fit region). Clip
    // effects also run after the preview item transform.
    const uint32_t previewW = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
    const uint32_t previewH = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
    bool previewDrawFx = hasRenderableEffects(previewChain);
    gs_texture_t* previewTop = nullptr;
    if (previewDrawFx) {
        if (!ctx->layerSceneTr) ctx->layerSceneTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (ctx->layerSceneTr) {
            gs_texrender_reset(ctx->layerSceneTr);
            if (gs_texrender_begin(ctx->layerSceneTr, previewW, previewH)) {
                vec4 zero;
                vec4_set(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
                gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
                gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                obs_source_video_render(ctx->previewSceneSrc);
                gs_texrender_end(ctx->layerSceneTr);
                previewTop = gs_texrender_get_texture(ctx->layerSceneTr);
            }
        }
        if (previewTop)
            previewTop = applyEffectChain(ctx->layerFxTr, previewTop, previewChain, previewW,
                                          previewH);
    }
    gs_projection_push();
    if (previewDrawFx && previewTop) {
        if (!ctx->selectionTr) ctx->selectionTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (ctx->selectionTr) {
            drawTopOverBlack(ctx, ctx->selectionTr, previewTop, previewW, previewH);
            gs_texture_t* flat = gs_texrender_get_texture(ctx->selectionTr);
            gs_effect_t* def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
            if (flat && def) {
                gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                gs_effect_set_texture_srgb(gs_effect_get_param_by_name(def, "image"), flat);
                gs_blend_state_push();
                gs_enable_blending(false);
                while (gs_effect_loop(def, "Draw"))
                    gs_draw_sprite(flat, 0, previewW, previewH);
                gs_blend_state_pop();
            }
        }
    } else {
        gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
        obs_source_video_render(ctx->previewSceneSrc);
    }
    gs_projection_pop();
    captureThumb(ctx, view.clip->id, source, ctx->time, false, &*view.clip);
    evictSources(ctx, view.time);
}

/// Serves the UI's "Update Thumbnail" requests: renders the clip's current frame into
/// the thumbnail scene once, whether or not the clip is on a layer right now.
void captureRequestedThumbs(CompositionStub* ctx) {
    if (!g_mix || !g_mix->comp) return;
    std::vector<uint64_t> requests;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        requests.swap(g_mix->thumbRequests);
    }
    if (requests.empty()) return;

    for (uint64_t id : requests) {
        core::Clip clip;
        bool found = false;
        {
            std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
            for (const auto& layer : g_mix->comp->layers) {
                for (const auto& slot : layer.clips) {
                    if (slot && slot->id == id) {
                        clip = *slot;
                        found = true;
                    }
                }
            }
        }
        if (!found || !isObsClip(clip)) continue;
        obs_source_t* source = sourceForClip(ctx, clip, ctx->time);
        if (!source) continue;
        captureThumb(ctx, id, source, ctx->time, true, &clip);
    }
}

/// Composes the project into `ctx->canvasTr` at the canvas resolution, once per video frame.
/// Returns the texture, or nullptr until the project exists.
gs_texture_t* renderCanvas(CompositionStub* ctx) {
    MixState* mix = g_mix;
    if (!mix || !mix->comp) return nullptr;
    drainPendingSilenceClips(mix);

    ctx->compW = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->width)));
    ctx->compH = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->height)));

    const uint64_t frame = obs_get_video_frame_time();
    if (ctx->canvasFrameValid && ctx->canvasFrame == frame && ctx->canvasOutput)
        return ctx->canvasOutput;

    if (perf::perf().enabled()) {
        const auto now = std::chrono::steady_clock::now();
        if (ctx->lastPerfCanvas.time_since_epoch().count() != 0) {
            const double deltaMs =
                std::chrono::duration<double, std::milli>(now - ctx->lastPerfCanvas).count();
            perf::perf().record(perf::Metric::VideoFrameInterval, deltaMs);
            const double fps = (std::max)(1.0, static_cast<double>(obs_get_active_fps()));
            if (deltaMs > 1500.0 / fps) perf::perf().addFrameDrop();
        }
        ctx->lastPerfCanvas = now;
    }
    perf::ScopedTimer compositionTimer(perf::Metric::VideoComposition);

    const MixView view = takeView(*mix);
    const bool transportPaused = view.transport_paused;
    applySourceUpdates(ctx, takeSourceUpdates(*mix, ctx->seenUpdates));
    if (std::getenv("RONA_FX_DEBUG")) {
        static int logged = 0;
        if (++logged % 120 == 0)
            std::fprintf(stderr, "rona-fx: view comp effects=%zu layers=%zu\n",
                         view.comp_effects.size(), view.layers.size());
    }
    // Clip and layer effects run after the clip transform (image -> transform -> effect ->
    // output). When any active layer carries effects, compose layers through isolated
    // full-canvas passes; otherwise the direct OBS scene path stays unchanged.
    const bool usePostFx = std::any_of(view.layers.begin(), view.layers.end(),
                                       [](const LayerView& layer) {
                                           return layerHasPostTransformEffects(layer);
                                       });

    ctx->time = view.time;
    if (ctx->seenReset != view.reset_generation) {
        ctx->seenReset = view.reset_generation;
        resetContext(ctx);
    }
    captureRequestedThumbs(ctx);

    ensureScene(ctx);
    if (!ctx->scene) return nullptr;

    if (ctx->slots.size() < view.layers.size()) ctx->slots.resize(view.layers.size());

    // Idle fast path: an empty composition (no active clips, no comp effects, no fading
    // slot items) already rendered as the cached black canvas. Reuse it instead of
    // re-clearing the render target and republishing the same texture through Syphon 60
    // times a second. Any trigger, effect, transition or resize invalidates it naturally.
    if (ctx->canvasIdleCached && ctx->canvasFrameValid && ctx->canvasOutput) {
        const uint32_t wantW = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
        const uint32_t wantH = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
        bool anyContent = !view.comp_effects.empty();
        for (const auto& layer : view.layers) {
            if (layer.clip) {
                anyContent = true;
                break;
            }
        }
        bool anySlot = false;
        for (const auto& slot : ctx->slots) {
            if (slot.item || slot.oldItem) {
                anySlot = true;
                break;
            }
        }
        if (!anyContent && !anySlot && ctx->canvasTexW == wantW && ctx->canvasTexH == wantH) {
            ctx->canvasFrame = frame;
            return ctx->canvasOutput;
        }
    }

    bool changed = false;

    for (const LayerView& layer : view.layers) {
        CompositionStub::LayerSlot& slot = ctx->slots[layer.index];

        // A gated layer (bypass/solo elsewhere) keeps its scene item and only drops to gain 0.
        // Removing the item would eject the clip and re-attach it with a media restart when
        // the gate opens, which loses the playback position.
        core::Clip const* clip = layer.clip ? &*layer.clip : nullptr;

        // Final layer gain from core::layerGain(): V/M/gate/crossfader already applied.
        const float base = layer.video;

        if (!clip) {
            if (slot.item) {
                slot.oldClipFx = slot.clipFx;
                slot.clipFx = ClipFxSnapshot{};
                startFadeOut(ctx, slot, view.time, layer.transition_secs);
                changed = true;
            }
            slot.generation = 0;
        } else if (isObsClip(*clip)) {
            obs_source_t* source = sourceForClip(ctx, *clip, view.time);
            if (!source) {
                if (slot.item) {
                    slot.oldClipFx = slot.clipFx;
                    slot.clipFx = ClipFxSnapshot{};
                    startFadeOut(ctx, slot, view.time, 0.0);
                    changed = true;
                }
                continue;
            }

            // Effects in front of the clip transform run as OBS source filters on the clip
            // source (image -> pre-effects -> transform); the remaining effects are applied
            // after the transform by the isolated post-FX pipeline.
            syncClipEffects(source, clip->effects.data(),
                            static_cast<size_t>(core::clipPreTransformCount(*clip)));

            // Use the actual OBS source kind: a ClipGraph with visual nodes (including a
            // pure MIDI clip whose graph gained visual modules) renders through rona_nodes
            // even though the clip's declared source id is still media/midi.
            const char* actualSrcIdPtr = obs_source_get_id(source);
            const std::string actualSrcId =
                actualSrcIdPtr ? actualSrcIdPtr : std::string();
            const bool cookedSource = isCookedSource(ctx, source);
            const bool media =
                cookedSource ||
                (isMediaSource(actualSrcId) && !clipUsesNativeMediaVideo(*clip));
            const bool nodeGraph = actualSrcId == "rona_nodes";

            const double layerTransition =
                layer.transition_secs > 0.0 ? static_cast<double>(layer.transition_secs) : 0.0;
            const double duration =
                clip->transition_secs >= 0.0f ? static_cast<double>(clip->transition_secs)
                                              : layerTransition;
            const core::BlendMode clipBlend = clip->blend.value_or(layer.blend);
            if (slot.source != source) {
                // A clip that moved between layers is already playing: attaching it to its new
                // layer must not restart it, or the move would lose the playback position.
                const bool hadItem = slot.item != nullptr;
                const ClipFxSnapshot previousClipFx = slot.clipFx;
                switchItem(ctx, slot, source, layer.generation, view.time, duration, clipBlend);
                slot.oldClipFx =
                    (hadItem && slot.oldItem) ? previousClipFx : ClipFxSnapshot{};
                slot.clipFx = makeClipFxSnapshot(*clip);
                if (media) {
                    // Swap in any completed dense-keyframe proxy right on clip activation/retrigger
                    // before playback begins, so live playback never flashes mid-clip! Never
                    // apply a source-media proxy to a cooked HAP source.
                    std::string readyProxy;
                    if (!cookedSource) {
                        std::lock_guard<std::mutex> plock(g_proxiesMutex);
                        const auto pit = g_proxies.find(clip->id);
                        if (pit != g_proxies.end()) readyProxy = pit->second;
                    }
                    bool swappedProxy = false;
                    if (!readyProxy.empty()) {
                        obs_data_t* cur = obs_source_get_settings(source);
                        const char* curLocal = obs_data_get_string(cur, "local_file");
                        if (!curLocal || readyProxy != curLocal) {
                            obs_data_set_bool(cur, "is_local_file", true);
                            obs_data_set_string(cur, "local_file", readyProxy.c_str());
                            obs_source_update(cur ? source : source, cur);
                            swappedProxy = true;
                        }
                        obs_data_release(cur);
                    }
                    applyPlayMode(source, *clip);
                    if (!layer.carry && !swappedProxy) {
                        const int st = static_cast<int>(obs_source_media_get_state(source));
                        const int64_t posMs = obs_source_media_get_time(source);
                        // Avoid restarting a freshly created decoder that just began at 0 ms!
                        if (st != OBS_MEDIA_STATE_OPENING &&
                            !(st == OBS_MEDIA_STATE_PLAYING && posMs <= 40)) {
                            obs_source_media_restart(source);
                        }
                    }
                    if (transportPaused) obs_source_media_play_pause(source, true);
                } else if (nodeGraph && !layer.carry) {
                    obs_source_media_restart(source);
                    obs_source_media_set_time(
                        source, static_cast<int64_t>(std::llround(view.time * 1000.0)));
                    obs_source_media_play_pause(source,
                                                clip->direction == 2 || transportPaused);
                }
                changed = true;
            } else if (slot.generation != layer.generation) {
                slot.generation = layer.generation;
                slot.triggerTime = view.time;
                if (media) {
                    applyPlayMode(source, *clip);
                    const bool keepPlaying =
                        clip->play_mode_away != core::PlayModeAway::Restart &&
                        obs_source_media_get_state(source) == OBS_MEDIA_STATE_PLAYING;
                    if (!keepPlaying) obs_source_media_restart(source);
                    if (transportPaused) obs_source_media_play_pause(source, true);
                } else if (nodeGraph) {
                    const bool paused = clip->direction == 2 || transportPaused;
                    obs_source_media_play_pause(source, paused);
                    if (!paused) {
                        obs_source_media_restart(source);
                        obs_source_media_set_time(
                            source, static_cast<int64_t>(std::llround(view.time * 1000.0)));
                    }
                }
            }
            if (snapshotDiffers(slot.clipFx, *clip))
                slot.clipFx = makeClipFxSnapshot(*clip);

            if (slot.item) {
                // Transition blend: while the incoming item is fading in, composite it with
                // the transition mode (clip overrides layer). Once the fade ends, restore the
                // normal layer/clip blend, so the look only differs during the transition.
                core::BlendMode drawBlend = clipBlend;
                if (slot.fadeDur > 0.0 && view.time < slot.fadeStart + slot.fadeDur) {
                    if (clip->transition_blend)
                        drawBlend = *clip->transition_blend;
                    else if (layer.transition_blend)
                        drawBlend = *layer.transition_blend;
                }
                if (usePostFx) {
                    // Isolation rendering always uses Normal; the desired blend mode is applied
                    // when the processed layer texture is composited over the accumulator.
                    slot.lastBlend = drawBlend;
                    slot.hasLastBlend = true;
                    slot.isolationBlend = true;
                } else if (slot.isolationBlend || !slot.hasLastBlend ||
                           slot.lastBlend != drawBlend) {
                    obs_sceneitem_set_blending_mode(slot.item, obsBlend(drawBlend));
                    slot.lastBlend = drawBlend;
                    slot.hasLastBlend = true;
                    slot.isolationBlend = false;
                }
                // Transform follows the clip every frame: position/scale/rotation may be
                // modulated, so a value comparison would miss the animation.
                core::ModContext transformContext;
                transformContext.time = view.time;
                transformContext.beat = view.beat;
                transformContext.dashboard = view.dashboard;
                transformContext.crossfaderPhase = view.crossfader_phase;
                transformContext.compositionFft = view.composition_fft;
                transformContext.externalFft = view.external_fft;
                transformContext.clipFft = layer.clip_fft;
                transformContext.envelopeElapsed =
                    slot.triggerTime > 0.0 ? view.time - slot.triggerTime : -1.0;
                if (media && clipNeedsMediaProgress(*clip)) {
                    const int64_t duration = obs_source_media_get_duration(source);
                    const int64_t position = obs_source_media_get_time(source);
                    if (duration > 0)
                        transformContext.clipProgress = std::clamp(
                            static_cast<float>(position) / static_cast<float>(duration),
                            0.0f, 1.0f);
                }
                applyClipBounds(ctx, slot.item, *clip, source, &transformContext,
                                &slot.transformCache);
            }

            if (media) {
                const int state = static_cast<int>(obs_source_media_get_state(source));
                static thread_local std::unordered_map<uint64_t, int> lastStates;
                const int prev = lastStates.count(clip->id) ? lastStates[clip->id] : -1;
                if (state == OBS_MEDIA_STATE_ENDED && prev != OBS_MEDIA_STATE_ENDED)
                    pushEvent(layer.index, clip->id, MixEventKind::Ended);
                else if (state == OBS_MEDIA_STATE_ERROR && prev != OBS_MEDIA_STATE_ERROR)
                    pushEvent(layer.index, clip->id, MixEventKind::Error);
                lastStates[clip->id] = state;
            }
        } else {
            // Solid fallback (no scene item).
            if (slot.item) {
                slot.oldClipFx = slot.clipFx;
                slot.clipFx = ClipFxSnapshot{};
                startFadeOut(ctx, slot, view.time, 0.0);
                changed = true;
            }
        }

        // Effective opacity, optionally driven by the clip's modulation config.
        float clipOpacity = clip ? std::clamp(clip->opacity, 0.0f, 1.0f) : 1.0f;
        if (clip) {
            const auto mod = clip->modulation.find("video/opacity");
            if (mod != clip->modulation.end()) {
                core::ModContext context;
                context.time = view.time;
                context.beat = view.beat;
                context.dashboard = view.dashboard;
                context.crossfaderPhase = view.crossfader_phase;
                context.compositionFft = view.composition_fft;
                context.externalFft = view.external_fft;
                context.clipFft = layer.clip_fft;
                context.envelopeElapsed =
                    slot.triggerTime > 0.0 ? view.time - slot.triggerTime : -1.0;
                if (mod->second.mode == core::ModMode::ClipPosition && slot.source &&
                    isMediaSource(sourceId(clip->source)) && !clipUsesNativeMediaVideo(*clip)) {
                    const int64_t duration = obs_source_media_get_duration(slot.source);
                    const int64_t position = obs_source_media_get_time(slot.source);
                    if (duration > 0) {
                        context.clipProgress = std::clamp(
                            static_cast<float>(position) / static_cast<float>(duration),
                            0.0f, 1.0f);
                    }
                }
                clipOpacity = core::evaluateModulation(mod->second, context);
            }
        }

        // Fade in the current item.
        if (slot.item && slot.source) {
            const double t = slot.fadeDur > 0.0
                                 ? std::clamp((view.time - slot.fadeStart) / slot.fadeDur, 0.0, 1.0)
                                 : 1.0;
            const float opacity = base * clipOpacity * static_cast<float>(t);
            const std::array<bool, 4> channels =
                clip ? clip->channels : std::array<bool, 4>{true, true, true, true};
            applyLookIfNeeded(ctx, slot.source, opacity, channels);
            slot.lastOpacity = opacity;
            slot.lastChannels = channels;
            slot.hasLastChannels = true;
        }

        // Fade out the outgoing item.
        if (slot.oldItem && slot.oldSource) {
            const double t = slot.oldDur > 0.0
                                 ? std::clamp((view.time - slot.oldStart) / slot.oldDur, 0.0, 1.0)
                                 : 1.0;
            const float opacity = base * static_cast<float>(1.0 - t);
            // Unconditional: the same source may be rendered by the program canvas too, with
            // a different opacity, so a cached value cannot be trusted.
            setOpacity(ctx, slot.oldSource, opacity);
            slot.lastOldOpacity = opacity;
            if (t >= 1.0) {
                obs_sceneitem_remove(slot.oldItem);
                slot.oldItem = nullptr;
                slot.oldSource = nullptr;
                slot.lastOldOpacity = -1.0f;
            }
        }
    }

    if (changed) reorderLayers(ctx);

    // Publish which layer generations have finished opening/restarting their OBS sources.
    // The UI's transport tick waits for this before touching OBS APIs on that source.
    {
        std::lock_guard<std::recursive_mutex> lock(mix->mutex);
        auto& ready = mix->readyLayerGenerations;
        if (ready.size() < view.layers.size()) ready.resize(view.layers.size(), 0);
        for (const LayerView& layer : view.layers) {
            const auto& slot = ctx->slots[layer.index];
            const bool sourceReady = layer.clip && slot.source && slot.item;
            ready[layer.index] = sourceReady ? layer.generation : 0;
        }
    }

    // Compose into the canvas render target at the project resolution. The alpha is opaque
    // so the finished texture is a frame, not a layer.
    const uint32_t canvasW = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
    const uint32_t canvasH = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
    if (!ctx->canvasTr) ctx->canvasTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->canvasTr) return nullptr;

    // Check whether any active layer requires post-transform effect compositing, or GPU
    // shader compositing for the Overlay / Difference blend modes.
    bool hasCustomBlend = false;
    for (const auto& sl : ctx->slots) {
        if (sl.item && sl.hasLastBlend && isShaderCustomBlend(sl.lastBlend)) {
            hasCustomBlend = true;
            break;
        }
    }

    gs_texture_t* texture = nullptr;
    if (usePostFx) {
        gs_texrender_t* accum = ctx->canvasTr;
        if (!ctx->customBlendPingTr)
            ctx->customBlendPingTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        gs_texrender_t* scratch = ctx->customBlendPingTr;
        const matrix4 canvasOrtho = orthoFor(ctx->compW, ctx->compH);
        renderPostFxLayers(ctx, view.layers, ctx->slots, ctx->sceneSrc, accum, scratch, canvasW,
                           canvasH, view.time, view.beat, view.crossfader_phase, view.dashboard,
                           view.composition_fft, view.external_fft, true, canvasOrtho);
        texture = gs_texrender_get_texture(accum);
    } else if (!hasCustomBlend) {
        gs_texrender_reset(ctx->canvasTr);
        if (gs_texrender_begin(ctx->canvasTr, canvasW, canvasH)) {
            const matrix4 ortho = orthoFor(ctx->compW, ctx->compH);
            vec4 black;
            vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
            gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
            gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);

            obs_source_video_render(ctx->sceneSrc);

            gs_blend_state_push();
            gs_enable_blending(true);
            for (const LayerView& layer : view.layers) {
                if (layer.clip && !isObsClip(*layer.clip) &&
                    !core::isPureMidiClipSource(layer.clip->source)) {
                    const float opacity =
                        layer.video * std::clamp(layer.clip->opacity, 0.0f, 1.0f);
                    vec4 color = clipColor(layer.clip->id, view.time);
                    color.w = opacity;
                    drawSolidClip(ctx, *layer.clip, ortho, color);
                }
            }
            gs_blend_state_pop();

            gs_texrender_end(ctx->canvasTr);
            texture = gs_texrender_get_texture(ctx->canvasTr);
        }
    } else {
        if (!ctx->customBlendLayerTr)
            ctx->customBlendLayerTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (!ctx->customBlendPingTr)
            ctx->customBlendPingTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);

        const CustomBlendHandles& cb = customBlendShader();
        gs_texrender_t* accumTr = ctx->canvasTr;
        gs_texrender_t* scratchTr = ctx->customBlendPingTr;

        gs_texrender_reset(accumTr);
        if (gs_texrender_begin(accumTr, canvasW, canvasH)) {
            vec4 black;
            vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
            gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
            gs_texrender_end(accumTr);
        }

        // Hide all items initially, then render bottom-to-top per slot
        for (const auto& sl : ctx->slots) {
            if (sl.item) obs_sceneitem_set_visible(sl.item, false);
            if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, false);
        }

        for (size_t i = 0; i < ctx->slots.size(); ++i) {
            auto& sl = ctx->slots[i];
            if (!sl.item && !sl.oldItem) continue;
            const bool custom = sl.item && sl.hasLastBlend && isShaderCustomBlend(sl.lastBlend);

            if (!custom || !cb.fx || !ctx->customBlendLayerTr || !scratchTr) {
                // Draw previous accumulator + this normal-blend layer into `scratchTr`, then swap!
                gs_texture_t* prevTex = gs_texrender_get_texture(accumTr);
                if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, true);
                if (sl.item) obs_sceneitem_set_visible(sl.item, true);
                gs_texrender_reset(scratchTr);
                if (gs_texrender_begin(scratchTr, canvasW, canvasH)) {
                    vec4 black;
                    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
                    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
                    gs_ortho(0.0f, static_cast<float>(canvasW), 0.0f, static_cast<float>(canvasH),
                             -100.0f, 100.0f);
                    if (prevTex) {
                        gs_effect_t* defFx = obs_get_base_effect(OBS_EFFECT_DEFAULT);
                        gs_eparam_t* imgP = gs_effect_get_param_by_name(defFx, "image");
                        gs_effect_set_texture(imgP, prevTex);
                        gs_blend_state_push();
                        gs_enable_blending(false);
                        while (gs_effect_loop(defFx, "Draw"))
                            gs_draw_sprite(prevTex, 0, canvasW, canvasH);
                        gs_blend_state_pop();
                    }
                    gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                    obs_source_video_render(ctx->sceneSrc);
                    gs_texrender_end(scratchTr);
                    std::swap(accumTr, scratchTr);
                }
                if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, false);
                if (sl.item) obs_sceneitem_set_visible(sl.item, false);
            } else {
                // Render isolated layer into transparent `customBlendLayerTr`
                if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, true);
                obs_sceneitem_set_visible(sl.item, true);
                gs_texrender_reset(ctx->customBlendLayerTr);
                if (gs_texrender_begin(ctx->customBlendLayerTr, canvasW, canvasH)) {
                    vec4 zero;
                    vec4_set(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
                    gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
                    gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                    obs_source_video_render(ctx->sceneSrc);
                    gs_texrender_end(ctx->customBlendLayerTr);
                }
                if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, false);
                obs_sceneitem_set_visible(sl.item, false);

                gs_texture_t* baseTex = gs_texrender_get_texture(accumTr);
                gs_texture_t* topTex = gs_texrender_get_texture(ctx->customBlendLayerTr);
                if (baseTex && topTex) {
                    RawColorPass rawColor;
                    gs_texrender_reset(scratchTr);
                    if (gs_texrender_begin(scratchTr, canvasW, canvasH)) {
                        gs_ortho(0.0f, static_cast<float>(canvasW), 0.0f,
                                 static_cast<float>(canvasH), -100.0f, 100.0f);
                        const matrix4 blendOrtho =
                            orthoFor(static_cast<float>(canvasW), static_cast<float>(canvasH));
                        gs_effect_set_matrix4(cb.viewProj, &blendOrtho);
                        gs_effect_set_texture(cb.baseImg, baseTex);
                        gs_effect_set_texture(cb.topImg, topTex);
                        gs_effect_set_int(cb.mode, blendModeIndex(sl.lastBlend));
                        gs_effect_set_int(cb.topStraight, 0);
                        gs_blend_state_push();
                        gs_enable_blending(false);
                        while (gs_effect_loop(cb.fx, "Draw"))
                            gs_draw_sprite(baseTex, 0, canvasW, canvasH);
                        gs_blend_state_pop();
                        gs_texrender_end(scratchTr);
                        std::swap(accumTr, scratchTr);
                    }
                }
            }
        }

        // Restore scene item visibility
        for (const auto& sl : ctx->slots) {
            if (sl.item) obs_sceneitem_set_visible(sl.item, true);
            if (sl.oldItem) obs_sceneitem_set_visible(sl.oldItem, true);
        }
        texture = gs_texrender_get_texture(accumTr);
    }

    // Capture thumbnails for the grid (after rendering, so state changes cannot affect the
    // output frame).
    for (const LayerView& layer : view.layers) {
        if (!layer.clip || !isObsClip(*layer.clip)) continue;
        obs_source_t* source = nullptr;
        {
            std::lock_guard<std::mutex> lock(ctx->videosMutex);
            const auto entry = ctx->videos.find(layer.clip->id);
            if (entry != ctx->videos.end()) source = obs_source_get_ref(entry->second.src);
        }
        if (!source) continue;
        captureThumb(ctx, layer.clip->id, source, view.time, false, &*layer.clip);
        obs_source_release(source);
    }

    evictSources(ctx, view.time);

    if (texture && !view.comp_effects.empty()) {
        core::ModContext compFxContext;
        compFxContext.time = view.time;
        compFxContext.beat = view.beat;
        compFxContext.dashboard = view.dashboard;
        compFxContext.crossfaderPhase = view.crossfader_phase;
        compFxContext.compositionFft = view.composition_fft;
        compFxContext.externalFft = view.external_fft;
        compFxContext.clipFft = view.composition_fft;
        texture = applyEffectChain(ctx->canvasFxTr, texture,
                                   core::evaluateEffectChain(view.comp_effects, compFxContext),
                                   canvasW, canvasH);
    }

    ctx->canvasOutput = texture;
    ctx->canvasFrame = frame;
    ctx->canvasFrameValid = texture != nullptr;
    ctx->canvasTexW = canvasW;
    ctx->canvasTexH = canvasH;
    {
        bool plainEmpty = texture != nullptr && view.comp_effects.empty() && !usePostFx &&
                          !hasCustomBlend;
        if (plainEmpty) {
            for (const auto& layer : view.layers) {
                if (layer.clip) {
                    plainEmpty = false;
                    break;
                }
            }
        }
        if (plainEmpty) {
            for (const auto& slot : ctx->slots) {
                if (slot.item || slot.oldItem) {
                    plainEmpty = false;
                    break;
                }
            }
        }
        ctx->canvasIdleCached = plainEmpty;
    }
    // Syphon publishing is intentionally NOT done here: this function runs from inside a
    // monitor's display draw callback, and SpoutSender flushes the graphics command buffer
    // before copying the texture. Flushing mid-frame splits the display render (clear/canvas
    // in one command buffer, the monitor sprite in the next) which made the Composition
    // Monitor flash dark frames. Publish after the sprite draw instead (see
    // publishCompositionToSyphon below).
    return texture;
}

/// Program scene: items built from the Take snapshot, sharing the clip sources with the
/// preview. No fades, no autopilot, no thumbnail capture: it is what the audience sees.
void ensureProgramScene(CompositionStub* ctx) {
    if (ctx->programScene) return;
    ctx->programScene = obs_scene_create_private("Rona Program");
    if (!ctx->programScene) return;
    ctx->programSceneSrc = obs_scene_get_source(ctx->programScene);
    obs_source_inc_showing(ctx->programSceneSrc);
    obs_source_inc_active(ctx->programSceneSrc);
    // Deliberately no audio bus here: the source itself carries the audio, and adding the
    // bus to a second scene would mix it twice.
}

gs_texture_t* renderProgramCanvas(CompositionStub* ctx) {
    MixState* mix = g_mix;
    if (!mix || !mix->comp) return nullptr;

    ctx->compW = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->width)));
    ctx->compH = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->height)));

    const ProgramView view = takeProgramView(*mix);
    if (!view.valid) return nullptr;

    bool usePostFx = std::any_of(view.layers.begin(), view.layers.end(),
                                 [](const LayerView& layer) {
                                     return layerHasPostTransformEffects(layer);
                                 });
    if (!usePostFx) {
        // The program snapshot also needs the shader compositor for Overlay / Difference.
        for (const LayerView& layer : view.layers) {
            if (!layer.clip || !isObsClip(*layer.clip)) continue;
            if (isShaderCustomBlend(layer.clip->blend.value_or(layer.blend))) {
                usePostFx = true;
                break;
            }
        }
    }

    const uint64_t frame = obs_get_video_frame_time();
    if (ctx->programFrameValid && ctx->programFrame == frame && ctx->programOutput)
        return ctx->programOutput;

    ensureProgramScene(ctx);
    if (!ctx->programScene) return nullptr;

    if (ctx->programGeneration != view.generation) {
        ctx->programGeneration = view.generation;
        for (CompositionStub::LayerSlot& slot : ctx->programSlots) removeSlotItem(slot);
    }
    if (ctx->programSlots.size() < view.layers.size())
        ctx->programSlots.resize(view.layers.size());

    bool changed = false;
    // Solid placeholder clips (text/solid types with no OBS source) are drawn on top of the
    // scene, exactly like the preview does, so a take does not drop them.
    std::vector<std::pair<const core::Clip*, const LayerView*>> solids;
    for (const LayerView& layer : view.layers) {
        CompositionStub::LayerSlot& slot = ctx->programSlots[layer.index];
        const core::Clip* clip = layer.clip ? &*layer.clip : nullptr;
        if (!clip) {
            if (slot.item) {
                removeSlotItem(slot);
                changed = true;
            }
            slot.clipFx = ClipFxSnapshot{};
            slot.oldClipFx = ClipFxSnapshot{};
            continue;
        }

        if (!isObsClip(*clip)) {
            if (slot.item) {
                removeSlotItem(slot);
                changed = true;
            }
            slot.clipFx = ClipFxSnapshot{};
            slot.oldClipFx = ClipFxSnapshot{};
            if (!core::isPureMidiClipSource(clip->source))
                solids.emplace_back(clip, &layer);
            continue;
        }

        obs_source_t* source = sourceForClip(ctx, *clip, view.time);
        if (!source) {
            if (slot.item) {
                removeSlotItem(slot);
                changed = true;
            }
            slot.clipFx = ClipFxSnapshot{};
            slot.oldClipFx = ClipFxSnapshot{};
            continue;
        }

        // Pre-transform effects are source filters on the shared clip source.
        syncClipEffects(source, clip->effects.data(),
                        static_cast<size_t>(core::clipPreTransformCount(*clip)));

        if (slot.source != source) {
            removeSlotItem(slot);
            slot.item = obs_scene_add(ctx->programScene, source);
            slot.source = source;
            if (!slot.item) {
                slot.source = nullptr;
                continue;
            }
            changed = true;
            // Never restart or reconfigure media here: the same source is already playing for
            // the preview, and the program must not disturb it.
        }
        if (snapshotDiffers(slot.clipFx, *clip))
            slot.clipFx = makeClipFxSnapshot(*clip);

        const core::BlendMode blend = clip->blend.value_or(layer.blend);
        if (usePostFx) {
            slot.lastBlend = blend;
            slot.hasLastBlend = true;
            slot.isolationBlend = true;
        } else if (slot.isolationBlend || !slot.hasLastBlend || slot.lastBlend != blend) {
            obs_sceneitem_set_blending_mode(slot.item, obsBlend(blend));
            slot.lastBlend = blend;
            slot.hasLastBlend = true;
            slot.isolationBlend = false;
        }

        core::ModContext modContext;
        modContext.time = view.time;
        modContext.beat = view.beat;
        modContext.dashboard = view.dashboard;
        modContext.crossfaderPhase = view.crossfader_phase;
        modContext.compositionFft = view.composition_fft;
        modContext.externalFft = view.external_fft;
        modContext.clipFft = layer.clip_fft;
        const char* programSrcIdPtr = obs_source_get_id(source);
        const std::string programSrcId = programSrcIdPtr ? programSrcIdPtr : std::string();
        const bool media =
            isMediaSource(programSrcId) && !clipUsesNativeMediaVideo(*clip);
        if (media && clipNeedsMediaProgress(*clip)) {
            const int64_t duration = obs_source_media_get_duration(source);
            const int64_t position = obs_source_media_get_time(source);
            if (duration > 0)
                modContext.clipProgress =
                    std::clamp(static_cast<float>(position) / static_cast<float>(duration), 0.0f,
                               1.0f);
        }
        applyClipBounds(ctx, slot.item, *clip, source, &modContext,
                        &slot.transformCache);

        float clipOpacity = std::clamp(clip->opacity, 0.0f, 1.0f);
        const auto modulated = clip->modulation.find("video/opacity");
        if (modulated != clip->modulation.end())
            clipOpacity = core::evaluateModulation(modulated->second, modContext);
        const float opacity = layer.video * clipOpacity;
        applyLookIfNeeded(ctx, source, opacity, clip->channels);
    }

    if (changed) {
        for (size_t i = 0; i < ctx->programSlots.size(); ++i) {
            if (ctx->programSlots[i].item)
                obs_sceneitem_set_order_position(ctx->programSlots[i].item, static_cast<int>(i));
        }
    }
    {
        std::lock_guard<std::recursive_mutex> lock(mix->mutex);
        mix->readyProgramGeneration = view.generation;
    }

    const uint32_t width = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
    const uint32_t height = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
    if (!ctx->programTr) ctx->programTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->programTr) return nullptr;

    gs_texture_t* texture = nullptr;
    if (usePostFx) {
        gs_texrender_t* accum = ctx->programTr;
        if (!ctx->programBlendTr)
            ctx->programBlendTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        gs_texrender_t* scratch = ctx->programBlendTr;
        const matrix4 canvasOrtho = orthoFor(ctx->compW, ctx->compH);
        renderPostFxLayers(ctx, view.layers, ctx->programSlots, ctx->programSceneSrc, accum,
                           scratch, width, height, view.time, view.beat,
                           view.crossfader_phase, view.dashboard, view.composition_fft,
                           view.external_fft, true, canvasOrtho);
        texture = gs_texrender_get_texture(accum);
    } else {
        gs_texrender_reset(ctx->programTr);
        if (gs_texrender_begin(ctx->programTr, width, height)) {
            const matrix4 ortho = orthoFor(ctx->compW, ctx->compH);
            vec4 black;
            vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
            gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
            gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
            obs_source_video_render(ctx->programSceneSrc);

            if (!solids.empty()) {
                gs_blend_state_push();
                gs_enable_blending(true);
                for (const auto& entry : solids) {
                    const core::Clip& clip = *entry.first;
                    const LayerView& layer = *entry.second;
                    float clipOpacity = std::clamp(clip.opacity, 0.0f, 1.0f);
                    if (const auto mod = clip.modulation.find("video/opacity");
                        mod != clip.modulation.end()) {
                        core::ModContext context;
                        context.time = view.time;
                        context.beat = view.beat;
                        context.dashboard = view.dashboard;
                        context.crossfaderPhase = view.crossfader_phase;
                        context.compositionFft = view.composition_fft;
                        context.externalFft = view.external_fft;
                        context.clipFft = layer.clip_fft;
                        clipOpacity = core::evaluateModulation(mod->second, context);
                    }
                    const float opacity = layer.video * clipOpacity;
                    vec4 color = clipColor(clip.id, view.time);
                    color.w = opacity;
                    drawSolidClip(ctx, clip, ortho, color);
                }
                gs_blend_state_pop();
            }

            gs_texrender_end(ctx->programTr);
            texture = gs_texrender_get_texture(ctx->programTr);
        }
    }

    if (texture && !view.comp_effects.empty()) {
        core::ModContext compFxContext;
        compFxContext.time = view.time;
        compFxContext.beat = view.beat;
        compFxContext.dashboard = view.dashboard;
        compFxContext.crossfaderPhase = view.crossfader_phase;
        compFxContext.compositionFft = view.composition_fft;
        compFxContext.externalFft = view.external_fft;
        compFxContext.clipFft = view.composition_fft;
        texture = applyEffectChain(ctx->programFxTr, texture,
                                   core::evaluateEffectChain(view.comp_effects, compFxContext),
                                   width, height);
    }

    ctx->programOutput = texture;
    ctx->programFrame = frame;
    ctx->programFrameValid = texture != nullptr;
    return texture;
}

/// Live-mode preview: only the selected clip, in canvas space, so its transform reads exactly
/// like it does in the composition. Sources are shared with the composition; the clip keeps
/// playing.
void ensureSelectionScene(CompositionStub* ctx) {
    if (ctx->selectionScene) return;
    ctx->selectionScene = obs_scene_create_private("Rona Selection");
    if (!ctx->selectionScene) return;
    ctx->selectionSceneSrc = obs_scene_get_source(ctx->selectionScene);
    obs_source_inc_showing(ctx->selectionSceneSrc);
    obs_source_inc_active(ctx->selectionSceneSrc);
}

/// True when `clipId` is active on whichever canvas owns the shared clip source right now:
/// the live composition in Live mode, or the taken program snapshot in Studio. The owning
/// canvas writes the source's look (opacity/channels/effects); the selection preview must not
/// rewrite them or both canvases alternate filter updates every frame and the picture flickers.
bool clipActiveOnOutput(uint64_t clipId) {
    if (!g_mix) return false;
    std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
    const std::vector<LayerRuntime>* layers = &g_mix->layers;
    const core::Composition* comp = g_mix->comp;
    if (g_mix->studioMode && g_mix->program.valid) {
        layers = &g_mix->program.layers;
        comp = &g_mix->program.comp;
    }
    if (!comp) return false;
    const size_t count = (std::min)(layers->size(), comp->layers.size());
    for (size_t l = 0; l < count; ++l) {
        const auto& rt = (*layers)[l];
        const core::Clip* slot = activeClipFor(*comp, rt, l);
        if (slot && slot->id == clipId) return true;
    }
    return false;
}

gs_texture_t* renderSelectionCanvas(CompositionStub* ctx, int previewWidth) {
    MixState* mix = g_mix;
    if (!mix || !mix->comp) return nullptr;

    ctx->compW = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->width)));
    ctx->compH = static_cast<float>(std::max<int>(1, static_cast<int>(mix->comp->height)));

    const uint64_t frame = obs_get_video_frame_time();
    if (ctx->selectionFrameValid && ctx->selectionFrame == frame) {
        if (gs_texture_t* cached = gs_texrender_get_texture(ctx->selectionTr)) return cached;
    }

    core::Clip clip;
    bool haveClip = false;
    double time = 0.0;
    float beat = 0.0f;
    std::array<float, 8> dashboard{};
    float crossfaderPhase = 0.5f;
    std::array<float, 3> compositionFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> externalFft{0.0f, 0.0f, 0.0f};
    std::array<float, 3> clipFft{0.0f, 0.0f, 0.0f};
    bool clipOnOutput = false;
    uint64_t previewGeneration = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(mix->mutex);
        previewGeneration = mix->preview.generation;
        time = mix->time;
        beat = mix->beat;
        dashboard = mix->comp->dashboard;
        crossfaderPhase = mix->comp->crossfader.position;
        compositionFft = mix->compositionFft;
        externalFft = mix->externalFft;
        // The preview monitor shows the cued/triggered preview clip directly. Looking the
        // clip up by scanning every layer was O(layers * clips) under the render mutex and
        // missed preview state updates when the edit selection stayed on another cell.
        if (mix->preview.clip) {
            clip = *mix->preview.clip;
            haveClip = true;
            if (const auto fit = mix->clipFft.find(clip.id); fit != mix->clipFft.end())
                clipFft = fit->second;
            const core::Composition* outComp = mix->comp;
            const std::vector<LayerRuntime>* outLayers = &mix->layers;
            if (mix->studioMode && mix->program.valid) {
                outComp = &mix->program.comp;
                outLayers = &mix->program.layers;
            }
            for (size_t l = 0; outComp && l < outLayers->size() && l < outComp->layers.size();
                 ++l) {
                const core::Clip* slot = activeClipFor(*outComp, (*outLayers)[l], l);
                if (slot && slot->id == clip.id) {
                    clipOnOutput = true;
                    break;
                }
            }
        }
    }

    ensureSelectionScene(ctx);
    if (!ctx->selectionScene) return nullptr;

    obs_source_t* source = nullptr;
    if (haveClip) {
        // The preview may show a clip that is not live in any layer. Create (or reuse) its
        // source for the isolated selection scene; it is rendered into a private texture and
        // never joins the output scene.
        source = sourceForClip(ctx, clip, time);
    }

    // No selection: the selection preview is black. In Studio the user only sees the
    // selected source; falling back to the composition here would make PREVIEW look like
    // PROGRAM even though the footer says "No selection".
    if (!haveClip || !source) {
        {
            std::lock_guard<std::recursive_mutex> lock(mix->mutex);
            mix->readyPreviewGeneration = 0;
        }
        if (ctx->selectionItem) {
            obs_sceneitem_remove(ctx->selectionItem);
            ctx->selectionItem = nullptr;
            ctx->selectionSource = nullptr;
            ctx->selectionTransform = {};
        }
        const uint32_t width = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
        const uint32_t height = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
        if (!ctx->selectionTr) ctx->selectionTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (!ctx->selectionTr) return nullptr;
        gs_texture_t* texture = nullptr;
        gs_texrender_reset(ctx->selectionTr);
        if (gs_texrender_begin(ctx->selectionTr, width, height)) {
            vec4 black;
            vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
            gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
            gs_texrender_end(ctx->selectionTr);
            texture = gs_texrender_get_texture(ctx->selectionTr);
        }
        ctx->selectionFrame = frame;
        ctx->selectionFrameValid = texture != nullptr;
        return texture;
    }

    if (ctx->selectionSource != source) {
        if (ctx->selectionItem) {
            obs_sceneitem_remove(ctx->selectionItem);
            ctx->selectionItem = nullptr;
        }
        ctx->selectionTransform = {};
        ctx->selectionSource = nullptr;
        if (source) {
            ctx->selectionItem = obs_scene_add(ctx->selectionScene, source);
            if (ctx->selectionItem) ctx->selectionSource = source;
        }
    }

    {
        std::lock_guard<std::recursive_mutex> lock(mix->mutex);
        mix->readyPreviewGeneration = previewGeneration;
    }
    uint32_t width = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compW));
    uint32_t height = static_cast<uint32_t>(std::max<float>(1.0f, ctx->compH));
    // The selection preview is only shown in a monitor; rendering it at the monitor's pixel
    // width instead of the full project canvas cuts its GPU fill cost on integrated GPUs
    // while still mapping through the same composition ortho.
    if (previewWidth > 0 && static_cast<uint32_t>(previewWidth) < width) {
        const double scale = static_cast<double>(previewWidth) / static_cast<double>(width);
        const uint32_t scaledH = static_cast<uint32_t>(
            (std::max)(1.0, static_cast<double>(height) * scale + 0.5));
        width = static_cast<uint32_t>(previewWidth);
        height = scaledH;
    }
    if (!ctx->selectionTr) ctx->selectionTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!ctx->selectionTr) return nullptr;

    std::vector<core::Effect> selectionChain;
    bool hasSelectionFx = false;
    if (haveClip && source && ctx->selectionItem) {
        core::ModContext modContext;
        modContext.time = time;
        modContext.beat = beat;
        modContext.dashboard = dashboard;
        modContext.crossfaderPhase = crossfaderPhase;
        modContext.compositionFft = compositionFft;
        modContext.externalFft = externalFft;
        modContext.clipFft = clipFft;
        if (isMediaSource(sourceId(clip.source)) && !clipUsesNativeMediaVideo(clip) &&
            clipNeedsMediaProgress(clip)) {
            const int64_t duration = obs_source_media_get_duration(source);
            const int64_t position = obs_source_media_get_time(source);
            if (duration > 0)
                modContext.clipProgress = std::clamp(
                    static_cast<float>(position) / static_cast<float>(duration), 0.0f, 1.0f);
        }
        const int pre = core::clipPreTransformCount(clip);
        // Pre-transform effects live as OBS source filters on the clip source.
        syncClipEffects(source, clip.effects.data(), static_cast<size_t>(pre));
        applyClipBounds(ctx, ctx->selectionItem, clip, source, &modContext,
                        &ctx->selectionTransform);
        if (!clipOnOutput) {
            float clipOpacity = std::clamp(clip.opacity, 0.0f, 1.0f);
            const auto modulated = clip.modulation.find("video/opacity");
            if (modulated != clip.modulation.end())
                clipOpacity = core::evaluateModulation(modulated->second, modContext);
            applyLookIfNeeded(ctx, source, clipOpacity, clip.channels);
        }
        const std::vector<core::Effect> post(clip.effects.begin() + pre, clip.effects.end());
        selectionChain = core::evaluateEffectChain(post, modContext);
        hasSelectionFx = hasRenderableEffects(selectionChain);
    }

    gs_texture_t* texture = nullptr;
    if (hasSelectionFx) {
        // Preview pipeline is also image -> transform -> effect -> black backdrop.
        if (!ctx->layerSceneTr) ctx->layerSceneTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        gs_texture_t* top = nullptr;
        if (ctx->layerSceneTr) {
            gs_texrender_reset(ctx->layerSceneTr);
            if (gs_texrender_begin(ctx->layerSceneTr, width, height)) {
                vec4 zero;
                vec4_set(&zero, 0.0f, 0.0f, 0.0f, 0.0f);
                gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
                gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
                obs_source_video_render(ctx->selectionSceneSrc);
                gs_texrender_end(ctx->layerSceneTr);
                top = gs_texrender_get_texture(ctx->layerSceneTr);
            }
        }
        if (top) top = applyEffectChain(ctx->layerFxTr, top, selectionChain, width, height);
        if (top) {
            drawTopOverBlack(ctx, ctx->selectionTr, top, width, height);
            texture = gs_texrender_get_texture(ctx->selectionTr);
        }
    }
    if (!texture) {
        gs_texrender_reset(ctx->selectionTr);
        if (gs_texrender_begin(ctx->selectionTr, width, height)) {
            vec4 black;
            vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
            gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
            gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
            if (haveClip && source && ctx->selectionItem)
                obs_source_video_render(ctx->selectionSceneSrc);
            gs_texrender_end(ctx->selectionTr);
            texture = gs_texrender_get_texture(ctx->selectionTr);
        }
    }

    ctx->selectionFrame = frame;
    ctx->selectionFrameValid = texture != nullptr;
    return texture;
}

// --- benchmark ------------------------------------------------------------

void drawBench(CompositionStub* ctx) {
    if (ctx->benchTex.empty()) {
        ctx->benchBuf.resize(static_cast<size_t>(ctx->width) * ctx->height * 4);
        for (int i = 0; i < 8; ++i)
            ctx->benchTex.push_back(gs_texture_create(ctx->width, ctx->height, GS_BGRA, 1, nullptr, 0));
    }
    const uint8_t v = static_cast<uint8_t>(ctx->time * 60.0);
    auto* px = reinterpret_cast<uint32_t*>(ctx->benchBuf.data());
    for (size_t i = 0; i < ctx->benchBuf.size() / 4; ++i) px[i] = 0xFF000000u | (v << 16) | (i & 0xFF);

    gs_effect_t* opaque = obs_get_base_effect(OBS_EFFECT_OPAQUE);
    gs_eparam_t* image = gs_effect_get_param_by_name(opaque, "image");
    gs_technique_t* tech = gs_effect_get_technique(opaque, "Draw");
    for (gs_texture_t* tex : ctx->benchTex) {
        gs_texture_set_image(tex, ctx->benchBuf.data(), ctx->width * 4, false);
        gs_effect_set_texture(image, tex);
        gs_technique_begin(tech);
        gs_technique_begin_pass(tech, 0);
        gs_draw_sprite(tex, 0, ctx->width, ctx->height);
        gs_technique_end_pass(tech);
        gs_technique_end(tech);
    }
    if (ctx->time >= ctx->nextLog) {
        ctx->nextLog = ctx->time + 1.0;
        const uint64_t avg = obs_get_average_frame_time_ns();
        std::fprintf(stderr, "rona-bench t=%.0f fps=%.1f lagged=%u avg_ms=%.2f\n", ctx->time,
                     avg ? 1e9 / static_cast<double>(avg) : 0.0, obs_get_lagged_frames(), avg / 1e6);
    }
}

// --- fallback ISF fixture -------------------------------------------------

void drawIsf(CompositionStub* ctx) {
    if (gs_eparam_t* p = gs_effect_get_param_by_name(ctx->effect, "TIME"))
        gs_effect_set_float(p, static_cast<float>(ctx->time));
    if (gs_eparam_t* p = gs_effect_get_param_by_name(ctx->effect, "RENDERSIZE")) {
        vec2 size;
        vec2_set(&size, static_cast<float>(ctx->width), static_cast<float>(ctx->height));
        gs_effect_set_vec2(p, &size);
    }
    gs_technique_t* tech = gs_effect_get_technique(ctx->effect, "Draw");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    gs_draw_sprite(nullptr, 0, ctx->width, ctx->height);
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
}

void loadFallbackEffect(CompositionStub* ctx) {
    const std::string path = rona::resourceDir("resources") + "/shaders/isf/DM-UVGrid.effect";
    std::ifstream file(path, std::ios::binary);
    if (!file) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    char* errors = nullptr;
    ctx->effect = gs_effect_create(source.c_str(), path.c_str(), &errors);
    if (!ctx->effect) std::fprintf(stderr, "rona: effect compile failed: %s\n", errors ? errors : "?");
    if (errors) bfree(errors);
}

const char* compositionName(void*) { return "Rona Composition"; }

void* compositionCreate(obs_data_t* settings, obs_source_t* source) {
    auto* ctx = new CompositionStub();
    ctx->self = source;
    const long long w = obs_data_get_int(settings, "width");
    const long long h = obs_data_get_int(settings, "height");
    if (w > 0) ctx->width = static_cast<uint32_t>(w);
    if (h > 0) ctx->height = static_cast<uint32_t>(h);
    ctx->isPreview = obs_data_get_bool(settings, "preview");
    {
        std::lock_guard<std::mutex> lock(g_contextsMutex);
        g_contexts.push_back(ctx);
    }
    return ctx;
}

void compositionDestroy(void* data) {
    auto* ctx = static_cast<CompositionStub*>(data);
    {
        std::lock_guard<std::mutex> lock(g_contextsMutex);
        g_contexts.erase(std::remove(g_contexts.begin(), g_contexts.end(), ctx),
                         g_contexts.end());
    }
    obs_enter_graphics();

    stopPreview(ctx);

    for (auto& slot : ctx->slots) removeSlotItem(slot);
    for (auto& slot : ctx->programSlots) removeSlotItem(slot);
    ctx->programSlots.clear();
    ctx->sourceLooks.clear();

    for (auto& [source, filter] : ctx->filters) {
        obs_source_filter_remove(source, filter);
        obs_source_release(filter);
    }
    ctx->filters.clear();

    if (ctx->programScene) {
        if (ctx->programSceneSrc) {
            obs_source_dec_showing(ctx->programSceneSrc);
            obs_source_dec_active(ctx->programSceneSrc);
        }
        obs_scene_release(ctx->programScene);
        ctx->programScene = nullptr;
        ctx->programSceneSrc = nullptr;
    }

    if (ctx->selectionItem) {
        obs_sceneitem_remove(ctx->selectionItem);
        ctx->selectionItem = nullptr;
        ctx->selectionSource = nullptr;
    }
    if (ctx->selectionScene) {
        if (ctx->selectionSceneSrc) {
            obs_source_dec_showing(ctx->selectionSceneSrc);
            obs_source_dec_active(ctx->selectionSceneSrc);
        }
        obs_scene_release(ctx->selectionScene);
        ctx->selectionScene = nullptr;
        ctx->selectionSceneSrc = nullptr;
    }

    if (ctx->scene) {
        if (ctx->sceneSrc) {
            obs_source_dec_showing(ctx->sceneSrc);
            obs_source_dec_active(ctx->sceneSrc);
        }
        obs_scene_release(ctx->scene);
        ctx->scene = nullptr;
        ctx->sceneSrc = nullptr;
    }

    if (ctx->thumbItem) {
        obs_sceneitem_remove(ctx->thumbItem);
        ctx->thumbItem = nullptr;
    }
    if (ctx->thumbTr) gs_texrender_destroy(ctx->thumbTr);
    if (ctx->thumbStage) gs_stagesurface_destroy(ctx->thumbStage);
    if (ctx->thumbScene) {
        if (ctx->thumbSceneSrc) {
            obs_source_dec_showing(ctx->thumbSceneSrc);
            obs_source_dec_active(ctx->thumbSceneSrc);
        }
        obs_scene_release(ctx->thumbScene);
        ctx->thumbScene = nullptr;
        ctx->thumbSceneSrc = nullptr;
    }

    if (ctx->previewItem) {
        obs_sceneitem_remove(ctx->previewItem);
        ctx->previewItem = nullptr;
    }
    if (ctx->previewScene) {
        if (ctx->previewSceneSrc) {
            obs_source_dec_showing(ctx->previewSceneSrc);
            obs_source_dec_active(ctx->previewSceneSrc);
        }
        obs_scene_release(ctx->previewScene);
        ctx->previewScene = nullptr;
        ctx->previewSceneSrc = nullptr;
    }

    for (auto& [id, entry] : ctx->videos) {
        forgetClipEffects(entry.src);
        obs_source_release(entry.src);
    }
    for (gs_texture_t* tex : ctx->benchTex) gs_texture_destroy(tex);
    if (ctx->canvasTr) gs_texrender_destroy(ctx->canvasTr);
    if (ctx->customBlendLayerTr) gs_texrender_destroy(ctx->customBlendLayerTr);
    if (ctx->customBlendPingTr) gs_texrender_destroy(ctx->customBlendPingTr);
    if (ctx->programTr) gs_texrender_destroy(ctx->programTr);
    if (ctx->programBlendTr) gs_texrender_destroy(ctx->programBlendTr);
    if (ctx->selectionTr) gs_texrender_destroy(ctx->selectionTr);
    for (gs_texrender_t*& target : ctx->canvasFxTr)
        if (target) gs_texrender_destroy(target);
    for (gs_texrender_t*& target : ctx->programFxTr)
        if (target) gs_texrender_destroy(target);
    for (gs_texrender_t*& target : ctx->layerFxTr)
        if (target) gs_texrender_destroy(target);
    for (gs_texrender_t*& target : ctx->clipFxTr)
        if (target) gs_texrender_destroy(target);
    for (gs_texrender_t*& target : ctx->oldClipFxTr)
        if (target) gs_texrender_destroy(target);
    if (ctx->layerSceneTr) gs_texrender_destroy(ctx->layerSceneTr);
    if (ctx->layerClipTr) gs_texrender_destroy(ctx->layerClipTr);
    if (ctx->layerMixTr) gs_texrender_destroy(ctx->layerMixTr);
    if (ctx->solidFx) gs_effect_destroy(ctx->solidFx);
    if (ctx->effect) gs_effect_destroy(ctx->effect);

    obs_leave_graphics();
    delete ctx;
}

uint32_t compositionWidth(void* data) { return static_cast<CompositionStub*>(data)->width; }
uint32_t compositionHeight(void* data) { return static_cast<CompositionStub*>(data)->height; }

void compositionUpdate(void* data, obs_data_t* settings) {
    auto* ctx = static_cast<CompositionStub*>(data);
    const long long w = obs_data_get_int(settings, "width");
    const long long h = obs_data_get_int(settings, "height");
    if (w > 0) ctx->width = static_cast<uint32_t>(w);
    if (h > 0) ctx->height = static_cast<uint32_t>(h);
}

void compositionTick(void* data, float seconds) { static_cast<CompositionStub*>(data)->time += seconds; }

/// Publishes the freshly composed live canvas to Syphon once per video frame, after the
/// monitor has finished encoding its presentation draw. SpoutSender flushes the graphics
/// queue before handing the texture to Syphon; doing that after all display draws are
/// encoded keeps the display swap-chain fence ordered behind the complete frame.
void publishCompositionToSyphon(gs_texture_t* texture, int width, int height) {
    if (!texture || width <= 0 || height <= 0) return;
    static uint64_t lastPublishedFrame = 0;
    const uint64_t frame = obs_get_video_frame_time();
    if (frame != 0 && frame == lastPublishedFrame) return;
    lastPublishedFrame = frame;
    platform::SpoutSender::instance().send(texture, width, height);

#if defined(RONA_HAVE_DISPLAY)
    // Rona Display (Advanced Display): only pay a GPU readback when the embedded
    // dialog / project explicitly enabled the shared-memory Rona Output publisher.
    if (stage::RonaOutputPublisher::instance().enabled()) {
        gs_stagesurf_t* stageSurface = gs_stagesurface_create(width, height, GS_RGBA);
        if (stageSurface) {
            gs_stage_texture(stageSurface, texture);
            uint8_t* data = nullptr;
            uint32_t linesize = 0;
            if (gs_stagesurface_map(stageSurface, &data, &linesize) && data) {
                stage::Image image;
                image.allocate(width, height);
                for (int y = 0; y < height; ++y) {
                    std::memcpy(image.rgba.data() + static_cast<size_t>(y) * width * 4,
                                data + static_cast<size_t>(y) * linesize,
                                static_cast<size_t>(width) * 4);
                }
                gs_stagesurface_unmap(stageSurface);
                stage::RonaOutputPublisher::instance().publish(image);
            }
            gs_stagesurface_destroy(stageSurface);
        }
    }
#endif
}

void compositionRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* ctx = static_cast<CompositionStub*>(data);

    if (!ctx->bench && std::getenv("RONA_BENCH")) ctx->bench = true;
    if (ctx->bench) {
        drawBench(ctx);
        return;
    }

    if (ctx->isPreview) {
        drawPreview(ctx);
        return;
    }

    if (g_mix) {
        // External consumers (anything that renders the source directly) get the composed
        // frame at native size in the current viewport. The monitors call
        // drawCompositionFrame instead, so they can fit it their own way.
        gs_texture_t* texture = renderCanvas(ctx);
        if (!texture) return;
        gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        if (!effect) return;
        gs_eparam_t* image = gs_effect_get_param_by_name(effect, "image");
        gs_effect_set_texture_srgb(image, texture);
        gs_projection_push();
        gs_ortho(0.0f, ctx->compW, 0.0f, ctx->compH, -100.0f, 100.0f);
        while (gs_effect_loop(effect, "Draw"))
            gs_draw_sprite(texture, 0, static_cast<uint32_t>(ctx->compW),
                           static_cast<uint32_t>(ctx->compH));
        gs_projection_pop();
        publishCompositionToSyphon(texture, static_cast<int>(ctx->compW),
                                   static_cast<int>(ctx->compH));
        return;
    }

    if (!ctx->effectTried) {
        ctx->effectTried = true;
        loadFallbackEffect(ctx);
    }
    if (ctx->effect)
        drawIsf(ctx);
    else {
        vec4 c;
        vec4_set(&c, 0.05f, 0.05f, 0.06f, 1.0f);
        drawSolid(ctx, c);
    }
}

const obs_source_info kCompositionInfo = [] {
    obs_source_info info{};
    info.id = "rona_composition";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = compositionName;
    info.create = compositionCreate;
    info.destroy = compositionDestroy;
    info.update = compositionUpdate;
    info.get_width = compositionWidth;
    info.get_height = compositionHeight;
    info.video_tick = compositionTick;
    info.video_render = compositionRender;
    return info;
}();

/// Audio-only bus the stretched clips mix into. It has no video and no callbacks: the
/// audio engine pushes 48 kHz stereo blocks with obs_source_output_audio and OBS takes
/// care of the device, monitoring and volume, exactly like any other source.
const char* audioBusName(void*) { return "Rona Audio"; }

const obs_source_info kAudioBusInfo = [] {
    obs_source_info info{};
    info.id = "rona_audio_bus";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = audioBusName;
    return info;
}();

/// The composition source that owns the project (the preview instance is gone).
CompositionStub* primaryContext() {
    std::lock_guard<std::mutex> lock(g_contextsMutex);
    for (CompositionStub* candidate : g_contexts) {
        if (candidate->isPreview) continue;
        return candidate;
    }
    return nullptr;
}

} // namespace
#endif

void silenceClip(uint64_t clipId) {
#if defined(RONA_HAVE_OBS)
    void* raw = acquireSource(clipId, false);
    if (!raw) return;
    auto* source = static_cast<obs_source_t*>(raw);
    if (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) {
        if (!obs_source_muted(source)) obs_source_set_muted(source, true);
        if (obs_source_get_volume(source) > 0.0001f) obs_source_set_volume(source, 0.0f);
    }
    obs_source_release(source);
#else
    (void)clipId;
#endif
}

void queueSilenceClip(uint64_t clipId) {
#if defined(RONA_HAVE_OBS)
    if (clipId == 0 || !g_mix) return;
    std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
    g_mix->pendingSilenceClips.push_back(clipId);
#else
    (void)clipId;
#endif
}

bool compositionCanvasIdle() {
#if defined(RONA_HAVE_OBS)
    CompositionStub* ctx = primaryContext();
    return ctx && ctx->canvasFrameValid && ctx->canvasIdleCached && ctx->canvasOutput != nullptr;
#else
    return false;
#endif
}

void* renderCanvasTexture(CanvasKind kind, int previewWidth) {
#if defined(RONA_HAVE_OBS)
    CompositionStub* ctx = primaryContext();
    if (!ctx) return nullptr;
    switch (kind) {
    case CanvasKind::Program: return renderProgramCanvas(ctx);
    case CanvasKind::Selection: return renderSelectionCanvas(ctx, previewWidth);
    case CanvasKind::Composition:
    default: return renderCanvas(ctx);
    }
#else
    (void)kind;
    (void)previewWidth;
    return nullptr;
#endif
}

bool drawCompositionFrame(const core::FitRegion& region, int viewW, int viewH,
                          CanvasKind kind) {
#if defined(RONA_HAVE_OBS)
    if (!region.valid() || viewW <= 0 || viewH <= 0) return false;

    gs_texture_t* texture = static_cast<gs_texture_t*>(
        renderCanvasTexture(kind, kind == CanvasKind::Selection ? viewW : 0));
    if (!texture) return false;
    gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    if (!effect) return false;

    // Same presentation path as OBS's program preview: the canvas texture is drawn into the
    // monitor with a plain scale/translate, so the composition can never be stretched.
    gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), texture);
    const bool previousSrgb = gs_framebuffer_srgb_enabled();
    gs_enable_framebuffer_srgb(true);
    gs_projection_push();
    gs_ortho(0.0f, static_cast<float>(viewW), 0.0f, static_cast<float>(viewH), -100.0f, 100.0f);
    gs_matrix_push();
    gs_matrix_translate3f(region.x, region.y, 0.0f);
    while (gs_effect_loop(effect, "Draw")) {
        gs_draw_sprite(texture, 0, static_cast<uint32_t>(std::lround(region.w)),
                       static_cast<uint32_t>(std::lround(region.h)));
    }
    gs_matrix_pop();
    gs_projection_pop();
    gs_enable_framebuffer_srgb(previousSrgb);
    if (kind == CanvasKind::Composition)
        publishCompositionToSyphon(texture, static_cast<int>(gs_texture_get_width(texture)),
                                   static_cast<int>(gs_texture_get_height(texture)));
    return true;
#else
    (void)region;
    (void)viewW;
    (void)viewH;
    return false;
#endif
}

bool drawSourceFrame(void* rawSource, const core::FitRegion& region, int viewW, int viewH) {
#if defined(RONA_HAVE_OBS)
    if (!rawSource || !region.valid() || viewW <= 0 || viewH <= 0) return false;
    auto* source = static_cast<obs_source_t*>(rawSource);
    const uint32_t sourceW = std::max<uint32_t>(1, obs_source_get_width(source));
    const uint32_t sourceH = std::max<uint32_t>(1, obs_source_get_height(source));

    // Render the source into a texture at its own resolution, then scale that texture into
    // the requested region. Sources (especially browser_source custom draw) render into the
    // current projection, which is why the source render needs its own ortho.
    struct FrameTarget {
        gs_texrender_t* target = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
    };
    static FrameTarget frame;
    if (!frame.target || frame.width != sourceW || frame.height != sourceH) {
        if (frame.target) gs_texrender_destroy(frame.target);
        frame.target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        frame.width = sourceW;
        frame.height = sourceH;
    }
    if (!frame.target) return false;

    gs_viewport_push();
    gs_projection_push();
    gs_texrender_reset(frame.target);
    if (!gs_texrender_begin(frame.target, sourceW, sourceH)) {
        gs_projection_pop();
        gs_viewport_pop();
        return false;
    }
    vec4 black;
    vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
    gs_clear(GS_CLEAR_COLOR, &black, 1.0f, 0);
    gs_ortho(0.0f, static_cast<float>(sourceW), 0.0f, static_cast<float>(sourceH), -100.0f,
             100.0f);
    obs_source_video_render(source);
    gs_texrender_end(frame.target);
    gs_projection_pop();
    gs_viewport_pop();

    gs_texture_t* texture = gs_texrender_get_texture(frame.target);
    if (!texture) return false;
    gs_effect_t* effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    if (!effect) return false;

    gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), texture);
    const bool previousSrgb = gs_framebuffer_srgb_enabled();
    gs_enable_framebuffer_srgb(true);
    gs_projection_push();
    gs_ortho(0.0f, static_cast<float>(viewW), 0.0f, static_cast<float>(viewH), -100.0f, 100.0f);
    gs_matrix_push();
    gs_matrix_translate3f(region.x, region.y, 0.0f);
    while (gs_effect_loop(effect, "Draw")) {
        gs_draw_sprite(texture, 0, static_cast<uint32_t>(std::lround(region.w)),
                       static_cast<uint32_t>(std::lround(region.h)));
    }
    gs_matrix_pop();
    gs_projection_pop();
    gs_enable_framebuffer_srgb(previousSrgb);
    return true;
#else
    (void)rawSource;
    (void)region;
    (void)viewW;
    (void)viewH;
    return false;
#endif
}

void drawTransformOverlay(const core::FitRegion& region, int viewW, int viewH,
                          bool requireSource) {
#if defined(RONA_HAVE_OBS)
    if (!g_mix || !region.valid() || viewW <= 0 || viewH <= 0) return;

    TransformEditState edit;
    core::Clip clip;
    bool haveClip = false;
    float compW = 1280.0f;
    float compH = 720.0f;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
        edit = g_mix->transformEdit;
        if (edit.clip_id == 0 || !g_mix->comp) return;
        // The gizmo belongs to the clip actually shown in the preview monitor.
        if (g_mix->preview.clip && g_mix->preview.clip->id != edit.clip_id) return;
        compW = static_cast<float>(std::max<int>(1, static_cast<int>(g_mix->comp->width)));
        compH = static_cast<float>(std::max<int>(1, static_cast<int>(g_mix->comp->height)));
        for (const auto& layer : g_mix->comp->layers)
            for (const auto& slot : layer.clips)
                if (slot && slot->id == edit.clip_id) {
                    clip = *slot;
                    haveClip = true;
                }
    }
    if (!haveClip) return;

    CompositionStub* ctx = primaryContext();
    if (!ctx) return;

    float srcW = compW;
    float srcH = compH;
    bool haveSource = false;
    {
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        const auto found = ctx->videos.find(clip.id);
        if (found != ctx->videos.end() && found->second.src) {
            const uint32_t width = obs_source_get_width(found->second.src);
            const uint32_t height = obs_source_get_height(found->second.src);
            if (width > 0 && height > 0) {
                srcW = static_cast<float>(width);
                srcH = static_cast<float>(height);
                haveSource = true;
            }
        }
    }
    // The isolated selection preview renders nothing without a live source, so a full-canvas
    // fallback box would be misleading there.
    if (requireSource && !haveSource) return;

    const core::TransformRect rect = core::clipItemRect(clip, compW, compH, srcW, srcH);
    const matrix4 ortho = orthoFor(static_cast<float>(viewW), static_cast<float>(viewH));
    drawTransformGizmo(ctx, rect, ortho, region.x, region.y, region.w / compW,
                       region.h / compH, edit.hover, edit.drag);
#else
    (void)region;
    (void)viewW;
    (void)viewH;
#endif
}

void drawCanvasGuide(const core::FitRegion& region, int viewW, int viewH, bool safeArea) {
#if defined(RONA_HAVE_OBS)
    if (!region.valid() || viewW <= 0 || viewH <= 0) return;
    CompositionStub* ctx = primaryContext();
    if (!ctx) return;

    const matrix4 ortho = orthoFor(static_cast<float>(viewW), static_cast<float>(viewH));
    auto outline = [&](float x, float y, float w, float h, const vec4& color) {
        const float t = 1.0f;
        gizmoQuad(ctx, ortho, x + w * 0.5f, y, w, t, 0.0f, color);
        gizmoQuad(ctx, ortho, x + w * 0.5f, y + h, w, t, 0.0f, color);
        gizmoQuad(ctx, ortho, x, y + h * 0.5f, t, h, 0.0f, color);
        gizmoQuad(ctx, ortho, x + w, y + h * 0.5f, t, h, 0.0f, color);
    };

    vec4 frame;
    vec4_set(&frame, 1.0f, 1.0f, 1.0f, 0.32f);
    vec4 safe;
    vec4_set(&safe, 1.0f, 1.0f, 1.0f, 0.16f);

    gs_blend_state_push();
    gs_enable_blending(true);
    outline(region.x, region.y, region.w, region.h, frame);
    if (safeArea) {
        const float w = region.w * 0.9f;
        const float h = region.h * 0.9f;
        outline(region.x + (region.w - w) * 0.5f, region.y + (region.h - h) * 0.5f, w, h,
                safe);
    }
    gs_blend_state_pop();
#else
    (void)region;
    (void)viewW;
    (void)viewH;
    (void)safeArea;
#endif
}

void setMixState(MixState* state) {
#if defined(RONA_HAVE_OBS)
    g_mix = state;
    // The engine owns a libobs audio source, so it must start after obs_startup and stop
    // before obs_shutdown; setMixState is the one hook that brackets exactly that.
    if (state)
        AudioEngine::instance().start();
    else
        AudioEngine::instance().shutdown();
#else
    (void)state;
#endif
}

void setProxy(uint64_t clipId, const std::string& path) {
#if defined(RONA_HAVE_OBS)
    {
        std::lock_guard<std::mutex> lock(g_proxiesMutex);
        if (path.empty())
            g_proxies.erase(clipId);
        else
            g_proxies[clipId] = path;
    }
    if (path.empty()) return;

    std::vector<obs_source_t*> sources;
    {
        std::lock_guard<std::mutex> contexts(g_contextsMutex);
        for (CompositionStub* ctx : g_contexts) {
            std::lock_guard<std::mutex> lock(ctx->videosMutex);
            const auto found = ctx->videos.find(clipId);
            if (found != ctx->videos.end() && found->second.src)
                sources.push_back(obs_source_get_ref(found->second.src));
        }
    }
    for (obs_source_t* source : sources) {
        // NEVER hot-swap `"local_file"` on a currently playing video source: in `obs-ffmpeg`,
        // updating `local_file` tears down the active hardware decoder, flashes black, and
        // resets playback back to 0:00! Idle/stopped sources adopt the proxy immediately,
        // while active playing sources adopt `g_proxies[clipId]` seamlessly on next trigger.
        const int mState = static_cast<int>(obs_source_media_get_state(source));
        if (mState != OBS_MEDIA_STATE_PLAYING && mState != OBS_MEDIA_STATE_OPENING) {
            obs_data_t* settings = obs_source_get_settings(source);
            const char* curLocal = obs_data_get_string(settings, "local_file");
            if (!curLocal || path != curLocal) {
                obs_data_set_bool(settings, "is_local_file", true);
                obs_data_set_string(settings, "local_file", path.c_str());
                obs_source_update(source, settings);
            }
            obs_data_release(settings);
        }
        obs_source_release(source);
    }
#else
    (void)clipId;
    (void)path;
#endif
}

void clearProxies() {
#if defined(RONA_HAVE_OBS)
    std::lock_guard<std::mutex> lock(g_proxiesMutex);
    g_proxies.clear();
#endif
}

void* acquireSource(uint64_t clipId, bool preview) {
#if defined(RONA_HAVE_OBS)
    std::lock_guard<std::mutex> contexts(g_contextsMutex);
    for (CompositionStub* ctx : g_contexts) {
        if (ctx->isPreview != preview) continue;
        std::lock_guard<std::mutex> lock(ctx->videosMutex);
        const auto found = ctx->videos.find(clipId);
        if (found != ctx->videos.end() && found->second.src)
            return obs_source_get_ref(found->second.src);
    }
#else
    (void)clipId;
    (void)preview;
#endif
    return nullptr;
}

void registerSources() {
#if defined(RONA_HAVE_OBS)
    obs_register_source(&kCompositionInfo);
    obs_register_source(&kAudioBusInfo);
    registerMediaSource();
    registerNodeGraphSource();
    registerEffectFilter();
#endif
}

} // namespace rona::render
