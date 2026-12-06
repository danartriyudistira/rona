#include "render/composition_source.h"

#if defined(RONA_HAVE_OBS)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

#include <obs.h>
#include <util/bmem.h>
#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#include "core/model.h"
#include "render/mix_state.h"
#endif

namespace rona::render {

#if defined(RONA_HAVE_OBS)
namespace {

MixState* g_mix = nullptr;
uint32_t g_outputW = 0;
uint32_t g_outputH = 0;

void restoreViewport() {
    if (g_outputW && g_outputH) gs_set_viewport(0, 0, g_outputW, g_outputH);
}

struct CompositionStub {
    uint32_t width = 1920;
    uint32_t height = 1080;
    double time = 0.0;
    bool bench = false;
    std::vector<gs_texture_t*> benchTex;
    std::vector<uint8_t> benchBuf;
    double nextLog = 0.0;

    // Mix rendering
    gs_effect_t* layerFx = nullptr;
    gs_effect_t* solidFx = nullptr;
    std::vector<gs_texrender_t*> targets;
    std::vector<obs_source_t*> shown; // per layer: the source currently showing
    std::vector<uint64_t> lastGen;    // per layer: generation last applied
    std::vector<int> lastState;       // per layer: last media state seen

    struct VideoEntry {
        obs_source_t* src = nullptr;
        double lastUsed = 0.0;
    };
    std::unordered_map<uint64_t, VideoEntry> videos; // clip id -> ffmpeg source
    double nextEvict = 0.0;

    uint32_t targetW = 0;
    uint32_t targetH = 0;

    // Fallback ISF fixture
    gs_effect_t* effect = nullptr;
    bool effectTried = false;
};

std::string executableDir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n == MAX_PATH) return ".";
    return std::filesystem::path(buf).parent_path().string();
#else
    return ".";
#endif
}

const char* kLayerEffect = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float opacity;

sampler_state def_sampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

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

float4 PSDraw(VertInOut vert_in) : TARGET
{
    float4 c = image.Sample(def_sampler, vert_in.uv);
    return float4(c.rgb, c.a * opacity);
}

technique Draw
{
    pass
    {
        vertex_shader = VSDefault(vert_in);
        pixel_shader  = PSDraw(vert_in);
    }
}
)";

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

obs_source_t* createVideoSource(const std::string& path, const std::string& name) {
    obs_data_t* settings = obs_data_create();
    obs_data_set_bool(settings, "is_local_file", true);
    obs_data_set_string(settings, "local_file", path.c_str());
    obs_data_set_bool(settings, "looping", true);
    obs_data_set_bool(settings, "restart_on_activate", true);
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

void setBlend(core::BlendMode mode) {
    using core::BlendMode;
    switch (mode) {
    case BlendMode::Add:
        gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_ONE);
        break;
    case BlendMode::Screen:
        gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCCOLOR);
        break;
    case BlendMode::Multiply:
        gs_blend_function(GS_BLEND_DSTCOLOR, GS_BLEND_ZERO);
        break;
    case BlendMode::Lighten:
        gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCCOLOR);
        break;
    case BlendMode::Subtract:
        gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_ONE);
        break;
    default:
        gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
        break;
    }
}

vec4 clipColor(uint64_t id, double t) {
    const float hue = std::fmod(static_cast<float>(id) * 0.6180339f + static_cast<float>(t) * 0.02f, 1.0f);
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

void ensureTargets(CompositionStub* ctx, uint32_t w, uint32_t h) {
    if (ctx->targetW == w && ctx->targetH == h && !ctx->targets.empty()) return;
    for (gs_texrender_t* tr : ctx->targets) gs_texrender_destroy(tr);
    ctx->targets.clear();
    ctx->targetW = w;
    ctx->targetH = h;
    for (int i = 0; i < 16; ++i) ctx->targets.push_back(gs_texrender_create(GS_RGBA, GS_ZS_NONE));
}

void stopShown(CompositionStub* ctx, size_t layer) {
    if (layer >= ctx->shown.size()) return;
    if (ctx->shown[layer]) {
        obs_source_media_stop(ctx->shown[layer]);
        obs_source_dec_showing(ctx->shown[layer]);
        obs_source_dec_active(ctx->shown[layer]);
        ctx->shown[layer] = nullptr;
        if (layer < ctx->lastState.size()) ctx->lastState[layer] = -1;
    }
}

/// Applies the clip's play mode to the hosted media source. Looping is the only mode the
/// OBS media source can honour directly; once modes stop at the end and are handled by the
/// UI through the Ended event.
void applyPlayMode(obs_source_t* source, const core::Clip& clip) {
    obs_data_t* settings = obs_source_get_settings(source);
    obs_data_set_bool(settings, "looping", clip.play_mode == core::PlayMode::Loop);
    obs_data_set_bool(settings, "restart_on_activate", false);
    obs_data_set_bool(settings, "clear_on_media_end", false);
    obs_source_update(source, settings);
    obs_data_release(settings);
}

void pushEvent(size_t layer, uint64_t clipId, MixEventKind kind) {
    if (!g_mix) return;
    std::lock_guard<std::recursive_mutex> lock(g_mix->mutex);
    g_mix->events.push_back(MixEvent{kind, layer, clipId});
}

obs_source_t* videoFor(CompositionStub* ctx, const core::Clip& clip, double now) {
    const auto found = ctx->videos.find(clip.id);
    if (found != ctx->videos.end()) {
        found->second.lastUsed = now;
        return found->second.src;
    }

    const std::string path = sourcePath(clip.source);
    if (path.empty()) return nullptr;
    obs_source_t* source = createVideoSource(path, clip.name.empty() ? path : clip.name);
    if (source) ctx->videos.emplace(clip.id, CompositionStub::VideoEntry{source, now});
    return source;
}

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

void drawMix(CompositionStub* ctx) {
    MixState* mix = g_mix;
    if (!mix || !mix->comp) return;

    const MixView view = takeView(*mix);

    if (!std::getenv("RONA_NO_VIEWPORT")) restoreViewport();

    if (ctx->shown.size() < view.layers.size()) {
        ctx->shown.resize(view.layers.size(), nullptr);
        ctx->lastGen.resize(view.layers.size(), 0);
        ctx->lastState.resize(view.layers.size(), -1);
    }

    if (!ctx->layerFx && !std::getenv("RONA_NO_TARGETS")) {
        char* errors = nullptr;
        ctx->layerFx = gs_effect_create(kLayerEffect, "rona_layer.effect", &errors);
        if (!ctx->layerFx)
            std::fprintf(stderr, "rona: layer effect failed: %s\n", errors ? errors : "?");
        if (errors) bfree(errors);
    }
    if (!std::getenv("RONA_NO_TARGETS")) ensureTargets(ctx, ctx->width, ctx->height);

    vec4 clear;
    vec4_set(&clear, 0.0f, 0.0f, 0.0f, 1.0f);
    if (!std::getenv("RONA_NO_CLEAR")) gs_clear(GS_CLEAR_COLOR, &clear, 1.0f, 0);

    gs_blend_state_push();
    gs_enable_blending(true);

    for (const LayerView& layer : view.layers) {
        const size_t i = layer.index;
        const bool skipped = layer.bypass || (view.any_solo && !layer.solo);
        if (skipped || !layer.clip) {
            stopShown(ctx, i);
            continue;
        }

        const core::Clip& clip = *layer.clip;
        const float opacity = layer.opacity * view.comp_master * view.master;
        if (opacity <= 0.001f) {
            stopShown(ctx, i);
            continue;
        }

        if (sourceType(clip.source) == "video") {
            obs_source_t* source = videoFor(ctx, clip, view.time);
            if (!source) {
                if (std::getenv("RONA_DEBUG"))
                    std::fprintf(stderr, "rona: video source missing for '%s'\n",
                                 clip.name.c_str());
                stopShown(ctx, i);
                continue;
            }

            if (ctx->shown[i] != source || ctx->lastGen[i] != layer.generation) {
                stopShown(ctx, i);
                obs_source_inc_showing(source);
                obs_source_inc_active(source);
                applyPlayMode(source, clip);
                ctx->shown[i] = source;
                ctx->lastGen[i] = layer.generation;
                ctx->lastState[i] = -1;
                obs_source_media_restart(source);
            }

            const int state = static_cast<int>(obs_source_media_get_state(source));
            if (state == OBS_MEDIA_STATE_ENDED && ctx->lastState[i] != OBS_MEDIA_STATE_ENDED)
                pushEvent(i, clip.id, MixEventKind::Ended);
            else if (state == OBS_MEDIA_STATE_ERROR && ctx->lastState[i] != OBS_MEDIA_STATE_ERROR)
                pushEvent(i, clip.id, MixEventKind::Error);
            ctx->lastState[i] = state;

            obs_source_video_render(source);
        } else {
            stopShown(ctx, i);
            vec4 color = clipColor(clip.id, view.time);
            color.w = opacity;
            setBlend(layer.blend);
            drawSolid(ctx, color);
        }
    }

    gs_blend_state_pop();

    if (view.time >= ctx->nextEvict) {
        ctx->nextEvict = view.time + 5.0;
        for (auto it = ctx->videos.begin(); it != ctx->videos.end();) {
            bool inUse = false;
            for (obs_source_t* s : ctx->shown)
                if (s == it->second.src) {
                    inUse = true;
                    break;
                }
            if (!inUse && view.time - it->second.lastUsed > 30.0) {
                obs_source_release(it->second.src);
                it = ctx->videos.erase(it);
            } else {
                ++it;
            }
        }
    }
}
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

// --- fallback ISF fixture ------------------------------------------------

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
    const std::string path = executableDir() + "/shaders/isf/DM-UVGrid.effect";
    std::ifstream file(path, std::ios::binary);
    if (!file) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    char* errors = nullptr;
    ctx->effect = gs_effect_create(source.c_str(), path.c_str(), &errors);
    if (!ctx->effect) std::fprintf(stderr, "rona: effect compile failed: %s\n", errors ? errors : "?");
    if (errors) bfree(errors);
}

const char* compositionName(void*) { return "Rona Composition"; }

void* compositionCreate(obs_data_t* settings, obs_source_t*) {
    auto* ctx = new CompositionStub();
    const long long w = obs_data_get_int(settings, "width");
    const long long h = obs_data_get_int(settings, "height");
    if (w > 0) ctx->width = static_cast<uint32_t>(w);
    if (h > 0) ctx->height = static_cast<uint32_t>(h);
    return ctx;
}

void compositionDestroy(void* data) {
    auto* ctx = static_cast<CompositionStub*>(data);
    obs_enter_graphics();
    for (obs_source_t* source : ctx->shown) {
        if (source) {
            obs_source_dec_showing(source);
            obs_source_dec_active(source);
        }
    }
    for (auto& [id, entry] : ctx->videos) obs_source_release(entry.src);
    for (gs_texrender_t* tr : ctx->targets) gs_texrender_destroy(tr);
    for (gs_texture_t* tex : ctx->benchTex) gs_texture_destroy(tex);
    if (ctx->layerFx) gs_effect_destroy(ctx->layerFx);
    if (ctx->solidFx) gs_effect_destroy(ctx->solidFx);
    if (ctx->effect) gs_effect_destroy(ctx->effect);
    obs_leave_graphics();
    delete ctx;
}

uint32_t compositionWidth(void* data) { return static_cast<CompositionStub*>(data)->width; }
uint32_t compositionHeight(void* data) { return static_cast<CompositionStub*>(data)->height; }

void compositionTick(void* data, float seconds) { static_cast<CompositionStub*>(data)->time += seconds; }

void compositionRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* ctx = static_cast<CompositionStub*>(data);

    if (!ctx->bench && std::getenv("RONA_BENCH")) ctx->bench = true;
    if (ctx->bench) {
        drawBench(ctx);
        return;
    }

    if (g_mix) {
        if (std::getenv("RONA_PLAIN")) {
            vec4 red;
            vec4_set(&red, 1.0f, 0.0f, 0.0f, 1.0f);
            drawSolid(ctx, red);
            return;
        }
        drawMix(ctx);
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
    info.get_width = compositionWidth;
    info.get_height = compositionHeight;
    info.video_tick = compositionTick;
    info.video_render = compositionRender;
    return info;
}();

} // namespace
#endif

void setMixState(MixState* state) {
#if defined(RONA_HAVE_OBS)
    g_mix = state;
#else
    (void)state;
#endif
}

void setOutputSize(uint32_t width, uint32_t height) {
#if defined(RONA_HAVE_OBS)
    g_outputW = width;
    g_outputH = height;
#else
    (void)width;
    (void)height;
#endif
}

void registerSources() {
#if defined(RONA_HAVE_OBS)
    obs_register_source(&kCompositionInfo);
#endif
}

} // namespace rona::render
