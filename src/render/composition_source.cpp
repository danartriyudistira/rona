#include "render/composition_source.h"

#if defined(RONA_HAVE_OBS)
#include <cmath>
#include <obs.h>
#include <graphics/graphics.h>
#include <graphics/vec4.h>
#endif

namespace rona::render {

#if defined(RONA_HAVE_OBS)
namespace {

struct CompositionStub {
    uint32_t width = 1920;
    uint32_t height = 1080;
    double time = 0.0;
};

const char* compositionName(void*) { return "Rona Composition"; }

void* compositionCreate(obs_data_t* settings, obs_source_t*) {
    auto* ctx = new CompositionStub();

    const long long w = obs_data_get_int(settings, "width");
    const long long h = obs_data_get_int(settings, "height");
    if (w > 0) ctx->width = static_cast<uint32_t>(w);
    if (h > 0) ctx->height = static_cast<uint32_t>(h);

    return ctx;
}

void compositionDestroy(void* data) { delete static_cast<CompositionStub*>(data); }

uint32_t compositionWidth(void* data) { return static_cast<CompositionStub*>(data)->width; }
uint32_t compositionHeight(void* data) { return static_cast<CompositionStub*>(data)->height; }

void compositionTick(void* data, float seconds) {
    static_cast<CompositionStub*>(data)->time += seconds;
}

// Phase 0: an animated fill, drawn with libobs's own solid effect. The real composition
// replaces this with the layer/effect pipeline.
void compositionRender(void* data, gs_effect_t* effect) {
    (void)effect;
    auto* ctx = static_cast<CompositionStub*>(data);

    gs_effect_t* solid = obs_get_base_effect(OBS_EFFECT_SOLID);
    if (!solid) return;

    const float t = static_cast<float>(ctx->time);
    vec4 color;
    vec4_set(&color, 0.5f + 0.5f * std::sin(t * 1.10f),
             0.5f + 0.5f * std::sin(t * 1.70f + 2.1f),
             0.5f + 0.5f * std::sin(t * 1.30f + 4.2f), 1.0f);

    gs_eparam_t* param = gs_effect_get_param_by_name(solid, "color");
    gs_effect_set_vec4(param, &color);

    gs_technique_t* tech = gs_effect_get_technique(solid, "Solid");
    gs_technique_begin(tech);
    gs_technique_begin_pass(tech, 0);
    gs_draw_sprite(nullptr, 0, ctx->width, ctx->height);
    gs_technique_end_pass(tech);
    gs_technique_end(tech);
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
