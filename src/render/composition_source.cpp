#include "render/composition_source.h"

#if defined(RONA_HAVE_OBS)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <obs.h>
#include <util/bmem.h>
#include <graphics/graphics.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#endif

namespace rona::render {

#if defined(RONA_HAVE_OBS)
namespace {

struct CompositionStub {
    uint32_t width = 1920;
    uint32_t height = 1080;
    double time = 0.0;

    gs_effect_t* effect = nullptr;
    bool effect_tried = false;

    // Benchmark: 8 full-size uploads per frame, heavier than 8 HAP layers.
    bool bench = false;
    std::vector<gs_texture_t*> benchTex;
    std::vector<uint8_t> benchBuf;
    double nextLog = 0.0;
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

std::string effectPath() {
    if (const char* env = std::getenv("RONA_EFFECT")) return env;
    return executableDir() + "/shaders/isf/DM-UVGrid.effect";
}

gs_effect_t* loadEffect() {
    const std::string path = effectPath();
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "rona: effect not found: %s\n", path.c_str());
        return nullptr;
    }
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    char* errors = nullptr;
    gs_effect_t* effect = gs_effect_create(source.c_str(), path.c_str(), &errors);
    if (!effect) {
        std::fprintf(stderr, "rona: effect compile failed: %s\n", errors ? errors : "(no detail)");
    }
    if (errors) bfree(errors);
    return effect;
}

void drawSolid(CompositionStub* ctx) {
    gs_effect_t* solid = obs_get_base_effect(OBS_EFFECT_SOLID);
    if (!solid) return;

    const float t = static_cast<float>(ctx->time);
    vec4 color;
    vec4_set(&color, 0.5f + 0.5f * std::sin(t * 1.10f),
             0.5f + 0.5f * std::sin(t * 1.70f + 2.1f),
             0.5f + 0.5f * std::sin(t * 1.30f + 4.2f), 1.0f);
    gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &color);

    gs_technique_t* tech = gs_effect_get_technique(solid, "Solid");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    gs_draw_sprite(nullptr, 0, ctx->width, ctx->height);
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
}

void drawBench(CompositionStub* ctx) {
    if (ctx->benchTex.empty()) {
        ctx->benchBuf.resize(static_cast<size_t>(ctx->width) * ctx->height * 4);
        for (int i = 0; i < 8; ++i) {
            gs_texture_t* tex =
                gs_texture_create(ctx->width, ctx->height, GS_BGRA, 1, nullptr, 0);
            if (tex) ctx->benchTex.push_back(tex);
        }
        std::fprintf(stderr, "rona-bench: %zu textures %ux%u\n", ctx->benchTex.size(),
                     ctx->width, ctx->height);
    }

    // Vary the source each frame so this is a real upload, not a cached copy.
    const uint8_t v = static_cast<uint8_t>(ctx->time * 60.0);
    uint32_t* px = reinterpret_cast<uint32_t*>(ctx->benchBuf.data());
    const size_t count = ctx->benchBuf.size() / 4;
    for (size_t i = 0; i < count; ++i) px[i] = 0xFF000000u | (v << 16) | (i & 0xFF);

    gs_effect_t* opaqueFx = obs_get_base_effect(OBS_EFFECT_OPAQUE);
    gs_eparam_t* image = gs_effect_get_param_by_name(opaqueFx, "image");
    gs_technique_t* tech = gs_effect_get_technique(opaqueFx, "Draw");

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
        const uint32_t total = obs_get_total_frames();
        const uint32_t lagged = obs_get_lagged_frames();
        const uint64_t avg = obs_get_average_frame_time_ns();
        std::fprintf(stderr, "rona-bench t=%.0f fps=%.1f lagged=%u avg_ms=%.2f\n",
                     ctx->time, avg ? 1e9 / static_cast<double>(avg) : 0.0, lagged,
                     avg / 1e6);
    }
}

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
    if (ctx->effect) gs_effect_destroy(ctx->effect);
    for (gs_texture_t* tex : ctx->benchTex) gs_texture_destroy(tex);
    obs_leave_graphics();
    delete ctx;
}

uint32_t compositionWidth(void* data) { return static_cast<CompositionStub*>(data)->width; }
uint32_t compositionHeight(void* data) { return static_cast<CompositionStub*>(data)->height; }

void compositionTick(void* data, float seconds) {
    static_cast<CompositionStub*>(data)->time += seconds;
}

void compositionRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* ctx = static_cast<CompositionStub*>(data);

    if (!ctx->bench && std::getenv("RONA_BENCH")) ctx->bench = true;
    if (ctx->bench) {
        drawBench(ctx);
        return;
    }

    if (!ctx->effect_tried) {
        ctx->effect_tried = true;
        ctx->effect = loadEffect();
    }

    if (ctx->effect) {
        drawIsf(ctx);
    } else {
        drawSolid(ctx);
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

void registerSources() {
#if defined(RONA_HAVE_OBS)
    obs_register_source(&kCompositionInfo);
#endif
}

} // namespace rona::render
