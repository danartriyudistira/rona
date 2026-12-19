#include "render/effect_filter.h"

#if defined(RONA_HAVE_OBS)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <obs.h>
#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <util/platform.h>

#include "core/effect_catalog.h"

namespace rona::render {
namespace {

constexpr const char* kEffectId = "rona_fx";
constexpr const char* kEffectName = "Rona FX";

/// One shared fragment shader; `fx_kind` selects the branch. A single effect avoids
/// recompiling shaders when the chain changes, and every kind has its own uniform branch.
constexpr const char* kEffectSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;

uniform int fx_kind;
uniform float mix_amount;
uniform float p0;
uniform float p1;
uniform float p2;
uniform float p3;
uniform float p4;
uniform float p5;
uniform float p6;
uniform float p7;
uniform float time;
uniform float2 texel;

sampler_state textureSampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSDefault(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float3 rgb2hsv(float3 c)
{
    float4 K = float4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    float4 p = lerp(float4(c.bg, K.wz), float4(c.gb, K.xy), step(c.b, c.g));
    float4 q = lerp(float4(p.xyw, c.r), float4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return float3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

float3 hsv2rgb(float3 c)
{
    float4 K = float4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    float3 p = abs(frac(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * lerp(K.xxx, saturate(p - K.xxx), c.y);
}

float2 mirrorRepeatUv(float2 q)
{
    float2 t = q * 0.5;
    t = t - floor(t);
    return 1.0 - abs(t * 2.0 - 1.0);
}

float4 PSFx(VertData v_in) : TARGET
{
    float2 uv = v_in.uv;
    float4 src = image.Sample(textureSampler, uv);
    float4 dst = src;

    if (fx_kind == 0) {
        // Bright.Contrast: brightness, contrast, saturation, hue.
        float3 c = src.rgb + p0;
        c = (c - 0.5) * p1 + 0.5;
        float luma = dot(c, float3(0.299, 0.587, 0.114));
        c = lerp(float3(luma, luma, luma), c, p2);
        float3 hsv = rgb2hsv(saturate(c));
        hsv.x = frac(hsv.x + p3 / 360.0);
        dst.rgb = saturate(hsv2rgb(hsv));
    } else if (fx_kind == 1) {
        // Blur: 12 taps on a circle plus a weighted centre.
        float4 sum = src * 2.0;
        float weight = 2.0;
        float2 radius = texel * p0;
        for (int i = 0; i < 12; ++i) {
            float angle = 6.2831853 * (float(i) / 12.0);
            float2 offset = float2(cos(angle), sin(angle)) * radius;
            sum += image.Sample(textureSampler, uv + offset);
            weight += 1.0;
        }
        dst = sum / weight;
    } else if (fx_kind == 2) {
        // Bloom: accumulate samples above the threshold, add them back.
        float2 radius = texel * p2;
        float3 glow = float3(0.0, 0.0, 0.0);
        for (int i = 0; i < 12; ++i) {
            float angle = 6.2831853 * (float(i) / 12.0);
            float2 offset = float2(cos(angle), sin(angle)) * radius;
            float3 sampleColor = image.Sample(textureSampler, uv + offset).rgb;
            glow += max(sampleColor - p0, float3(0.0, 0.0, 0.0));
        }
        dst.rgb = saturate(src.rgb + glow * (p1 / 8.0));
    } else if (fx_kind == 3) {
        // Delay RGB: red and blue sampled at opposite offsets.
        float2 offset = texel * float2(p0, p1) * p2;
        dst.r = image.Sample(textureSampler, uv + offset).r;
        dst.b = image.Sample(textureSampler, uv - offset).b;
    } else if (fx_kind == 4) {
        // Displace: two travelling sine waves along a rotated axis.
        // Note: OBS's Metal transpiler does not map HLSL radians(); multiply by pi/180 instead.
        float angle = p3 * 0.017453292519943295;
        float2 axis = float2(cos(angle), sin(angle));
        float2 q = float2(dot(uv, float2(-axis.y, axis.x)), dot(uv, axis));
        float2 offset = float2(sin(q.y * p1 * 6.2831853 + time * p2 * 6.2831853),
                               cos(q.x * p1 * 6.2831853 + time * p2 * 6.2831853)) * p0;
        dst = image.Sample(textureSampler, uv + offset);
    } else if (fx_kind == 5) {
        // Colorize: map luminance onto a tint at the chosen hue.
        float luma = dot(src.rgb, float3(0.299, 0.587, 0.114));
        float3 tint = hsv2rgb(float3(frac(p0 / 360.0), saturate(p1), 1.0));
        dst.rgb = lerp(src.rgb, tint * luma, saturate(p2));
    } else if (fx_kind == 6) {
        // Mirror (Resolume-style Horizontal / Vertical / Quad / Rotated Axis Mirror):
        // p0=x, p1=y, p2=horizontal, p3=vertical, p4=in_out, p5=angle, p6=shift
        float aspect = texel.y / max(texel.x, 1.0e-6);
        float2 center = float2(p0, p1);
        float2 d = uv - center;
        d.x *= aspect;
        float ang = p5 * 0.017453292519943295;
        float ca = cos(ang);
        float sa = sin(ang);
        float2 local = float2(d.x * ca + d.y * sa, -d.x * sa + d.y * ca);
        float side = (p4 >= 0.5) ? -1.0 : 1.0;
        float mx = (local.x * side > 0.0) ? -local.x : local.x;
        float my = (local.y * side > 0.0) ? -local.y : local.y;
        local.x = lerp(local.x, mx, saturate(p2));
        local.y = lerp(local.y, my, saturate(p3));
        local.x += p6 * 0.5;
        float2 world = float2(local.x * ca - local.y * sa, local.x * sa + local.y * ca);
        world.x /= aspect;
        dst = image.Sample(textureSampler, mirrorRepeatUv(center + world));
    } else if (fx_kind == 7) {
        // Cloner (Resolume-style Grid / Linear Echo Stack / Radial Ring Cloner):
        // p0=mode (0=Grid, 1=Linear, 2=Radial), p1=clones, p2=rows/depth, p3=scale,
        // p4=spread/radius, p5=angle, p6=speed, p7=mirror_edges
        float aspect = texel.y / max(texel.x, 1.0e-6);
        float ang = p5 * 0.017453292519943295;
        if (p0 < 0.66) {
            float cols = max(1.0, floor(p1 + 0.5));
            float rows = max(1.0, floor(p2 + 0.5));
            float2 d = uv - float2(0.5, 0.5);
            d.x *= aspect;
            float ca = cos(ang);
            float sa = sin(ang);
            float2 rot = float2(d.x * ca + d.y * sa, -d.x * sa + d.y * ca);
            rot.x /= aspect;
            float2 g = (rot + float2(0.5, 0.5)) * float2(cols, rows);
            g.x += time * p6 * 0.35;
            float rowIdx = floor(g.y);
            float oddRow = abs(rowIdx - floor(rowIdx * 0.5) * 2.0);
            g.x += oddRow * p4;
            float2 cellIdx = floor(g);
            float2 cellUv = g - cellIdx;
            float invScale = 1.0 / max(0.15, p3);
            cellUv = (cellUv - float2(0.5, 0.5)) * invScale + float2(0.5, 0.5);
            if (p7 >= 0.5) {
                float2 oddCell = abs(cellIdx - floor(cellIdx * 0.5) * 2.0);
                float2 mUv = mirrorRepeatUv(cellUv);
                if (oddCell.x > 0.5) mUv.x = 1.0 - mUv.x;
                if (oddCell.y > 0.5) mUv.y = 1.0 - mUv.y;
                dst = image.Sample(textureSampler, mUv);
            } else {
                float2 inside = step(float2(0.0, 0.0), cellUv) * step(cellUv, float2(1.0, 1.0));
                float mask = inside.x * inside.y;
                float4 tileSample = image.Sample(textureSampler, saturate(cellUv));
                dst = float4(tileSample.rgb * mask, tileSample.a * mask);
            }
        } else if (p0 < 1.34) {
            float count = clamp(floor(p1 + 0.5), 1.0, 12.0);
            float dynAng = ang + time * p6 * 0.8;
            float2 dir = float2(cos(dynAng), sin(dynAng));
            float4 acc = float4(0.0, 0.0, 0.0, 0.0);
            for (int i = 0; i < 12; ++i) {
                float fi = float(i);
                float active = step(fi, count - 0.5);
                float rel = (count > 1.0) ? (fi / max(1.0, count - 1.0) - 0.5) : 0.0;
                float2 cPos = float2(0.5, 0.5) + dir * (rel * p4 * 0.78);
                float depthStep = 1.0 - fi * ((p2 - 1.0) * 0.035);
                float cScale = max(0.12, p3 * max(0.18, depthStep));
                float2 q = (uv - cPos) / cScale + float2(0.5, 0.5);
                float2 sampleUv = (p7 >= 0.5) ? mirrorRepeatUv(q) : saturate(q);
                float4 sCol = image.Sample(textureSampler, sampleUv);
                float2 edge = smoothstep(float2(0.0, 0.0), float2(0.015, 0.015), q) *
                              (1.0 - smoothstep(float2(0.985, 0.985), float2(1.0, 1.0), q));
                float boxMask = (p7 >= 0.5) ? 1.0 : (edge.x * edge.y);
                float luma = dot(sCol.rgb, float3(0.299, 0.587, 0.114));
                float overW = active * boxMask * sCol.a * saturate(luma * 2.5 + (1.0 - acc.a));
                acc.rgb = lerp(acc.rgb, sCol.rgb, overW);
                acc.a = max(acc.a, active * boxMask * sCol.a);
            }
            dst = acc;
        } else {
            float count = clamp(floor(p1 + 0.5), 1.0, 12.0);
            float ringRadius = p4 * 0.36;
            float baseTheta = ang + time * p6 * 1.2;
            float orientTangential = step(1.5, p2);
            float cScale = max(0.10, p3 * 0.42);
            float4 acc = float4(0.0, 0.0, 0.0, 0.0);
            for (int i = 0; i < 12; ++i) {
                float fi = float(i);
                float active = step(fi, count - 0.5);
                float theta = baseTheta + 6.2831853 * (fi / max(1.0, count));
                float2 ringOffset = float2(cos(theta) / aspect, sin(theta)) * ringRadius;
                float2 rel = uv - (float2(0.5, 0.5) + ringOffset);
                rel.x *= aspect;
                float rotA = orientTangential * (theta + 1.5707963);
                float cr = cos(rotA);
                float sr = sin(rotA);
                float2 rLocal = float2(rel.x * cr + rel.y * sr, -rel.x * sr + rel.y * cr);
                rLocal.x /= aspect;
                float2 q = rLocal / cScale + float2(0.5, 0.5);
                float2 sampleUv = (p7 >= 0.5) ? mirrorRepeatUv(q) : saturate(q);
                float4 sCol = image.Sample(textureSampler, sampleUv);
                float2 edge = smoothstep(float2(0.0, 0.0), float2(0.02, 0.02), q) *
                              (1.0 - smoothstep(float2(0.98, 0.98), float2(1.0, 1.0), q));
                float boxMask = edge.x * edge.y;
                float luma = dot(sCol.rgb, float3(0.299, 0.587, 0.114));
                float overW = active * boxMask * sCol.a * saturate(luma * 2.5 + (1.0 - acc.a));
                acc.rgb = lerp(acc.rgb, sCol.rgb, overW);
                acc.a = max(acc.a, active * boxMask * sCol.a);
            }
            dst = acc;
        }
    } else if (fx_kind == 8) {
        // Kaleidoscope (Resolume-style aspect-corrected dihedral wedge kaleidoscope):
        // p0=angles, p1=rotation, p2=zoom, p3=source_angle, p4=speed, p5=center_x, p6=center_y
        float aspect = texel.y / max(texel.x, 1.0e-6);
        float2 center = float2(p5, p6);
        float2 d = uv - center;
        d.x *= aspect;
        float r = length(d);
        float theta = atan2(d.y, d.x) - (p1 * 0.017453292519943295) - time * p4 * 0.75;
        float segs = max(1.0, floor(p0 + 0.5));
        float sector = 6.2831853 / segs;
        float wrapped = theta / sector;
        wrapped = wrapped - floor(wrapped);
        float folded = (1.0 - abs(wrapped * 2.0 - 1.0)) * (sector * 0.5);
        float srcAngle = folded + (p3 * 0.017453292519943295) + time * p4 * 0.35;
        float zoom = max(0.15, p2);
        float2 samplePos = float2(cos(srcAngle), sin(srcAngle)) * (r / zoom);
        samplePos.x /= aspect;
        dst = image.Sample(textureSampler, mirrorRepeatUv(center + samplePos));
    }

    return lerp(src, dst, saturate(mix_amount));
}

technique Draw
{
    pass
    {
        vertex_shader = VSDefault(v_in);
        pixel_shader  = PSFx(v_in);
    }
}
)";

struct FxData {
    obs_source_t* source = nullptr; ///< the filter source (not owned)
    int kind = 0;
    float params[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    float mix = 1.0f;
    bool enabled = true;
};

constexpr const char* kParamKeys[8] = {"p0", "p1", "p2", "p3", "p4", "p5", "p6", "p7"};

struct SharedFxHandles {
    gs_effect_t* fx = nullptr;
    gs_eparam_t* viewProj = nullptr;
    gs_eparam_t* image = nullptr;
    gs_eparam_t* fxKind = nullptr;
    gs_eparam_t* mixAmount = nullptr;
    gs_eparam_t* time = nullptr;
    gs_eparam_t* texel = nullptr;
    gs_eparam_t* p[8] = {};
    gs_technique_t* drawTech = nullptr;
};

SharedFxHandles g_fxHandles;
bool g_fxTried = false;

const SharedFxHandles& sharedEffectHandles() {
    if (g_fxTried) return g_fxHandles;
    g_fxTried = true;
    char* errors = nullptr;
    g_fxHandles.fx = gs_effect_create(kEffectSource, "rona_fx.effect", &errors);
    if (!g_fxHandles.fx && errors)
        std::fprintf(stderr, "rona-fx: shader compile failed: %s\n", errors);
    if (errors) bfree(errors);
    if (g_fxHandles.fx) {
        g_fxHandles.viewProj = gs_effect_get_param_by_name(g_fxHandles.fx, "ViewProj");
        g_fxHandles.image = gs_effect_get_param_by_name(g_fxHandles.fx, "image");
        g_fxHandles.fxKind = gs_effect_get_param_by_name(g_fxHandles.fx, "fx_kind");
        g_fxHandles.mixAmount = gs_effect_get_param_by_name(g_fxHandles.fx, "mix_amount");
        g_fxHandles.time = gs_effect_get_param_by_name(g_fxHandles.fx, "time");
        g_fxHandles.texel = gs_effect_get_param_by_name(g_fxHandles.fx, "texel");
        for (int i = 0; i < 8; ++i)
            g_fxHandles.p[i] = gs_effect_get_param_by_name(g_fxHandles.fx, kParamKeys[i]);
        g_fxHandles.drawTech = gs_effect_get_technique(g_fxHandles.fx, "Draw");
    }
    return g_fxHandles;
}

/// Shader branch for a kind; must match the `fx_kind` numbers in the shader above.
int kindIndex(const std::string& kind) {
    if (kind == "bright_contrast") return 0;
    if (kind == "blur") return 1;
    if (kind == "bloom") return 2;
    if (kind == "rgb_delay") return 3;
    if (kind == "displace") return 4;
    if (kind == "colorize") return 5;
    if (kind == "mirror") return 6;
    if (kind == "cloner") return 7;
    if (kind == "kaleidoscope") return 8;
    return 0;
}

void fillSettings(obs_data_t* settings, const core::Effect& effect) {
    const core::EffectSpec* spec = core::findEffectSpec(effect.kind);
    obs_data_set_string(settings, "kind", effect.kind.c_str());
    obs_data_set_double(settings, "mix", effect.mix.value);
    obs_data_set_bool(settings, "enabled", effect.enabled);
    for (int i = 0; i < 8; ++i) {
        float value = 0.0f;
        if (spec && i < static_cast<int>(spec->params.size())) {
            const auto found = effect.params.find(spec->params[i].key);
            if (found != effect.params.end()) value = found->second.value;
        }
        obs_data_set_double(settings, kParamKeys[i], value);
    }
}

void readData(FxData* data, obs_data_t* settings) {
    if (!data || !settings) return;
    data->kind = kindIndex(obs_data_get_string(settings, "kind"));
    data->mix = static_cast<float>(obs_data_get_double(settings, "mix"));
    data->enabled = obs_data_get_bool(settings, "enabled");
    for (int i = 0; i < 8; ++i) {
        data->params[i] = static_cast<float>(obs_data_get_double(settings, kParamKeys[i]));
    }
}

void* fxCreate(obs_data_t* settings, obs_source_t* source) {
    auto* data = new FxData();
    data->source = source;
    readData(data, settings);
    return data;
}

void fxDestroy(void* p) { delete static_cast<FxData*>(p); }

void fxUpdate(void* p, obs_data_t* settings) { readData(static_cast<FxData*>(p), settings); }

void fxDefaults(obs_data_t* settings) {
    obs_data_set_default_string(settings, "kind", "bright_contrast");
    obs_data_set_default_double(settings, "mix", 1.0);
    obs_data_set_default_bool(settings, "enabled", true);
    for (int i = 0; i < 8; ++i) {
        obs_data_set_default_double(settings, kParamKeys[i], 0.0);
    }
}

void fxRender(void* p, gs_effect_t*) {
    auto* data = static_cast<FxData*>(p);
    if (!data || !data->source) return;
    obs_source_t* filter = data->source;
    if (!data->enabled || data->mix <= 0.0001f) {
        obs_source_skip_video_filter(filter);
        return;
    }
    const bool began =
        obs_source_process_filter_begin(filter, GS_RGBA, OBS_ALLOW_DIRECT_RENDERING);
    static const bool debug = std::getenv("RONA_FX_DEBUG") != nullptr;
    if (debug) {
        static int logged = 0;
        if (++logged % 120 == 0)
            std::fprintf(stderr, "rona-fx: render kind=%d mix=%.2f enabled=%d begin=%d\n",
                         data->kind, data->mix, data->enabled ? 1 : 0, began ? 1 : 0);
    }
    if (!began) return;

    const SharedFxHandles& h = sharedEffectHandles();
    if (!h.fx) {
        obs_source_process_filter_end(filter, obs_get_base_effect(OBS_EFFECT_DEFAULT), 0, 0);
        return;
    }

    uint32_t width = obs_source_get_base_width(filter);
    uint32_t height = obs_source_get_base_height(filter);
    if (width == 0 || height == 0) {
        obs_source_t* parent = obs_filter_get_parent(filter);
        width = parent ? obs_source_get_base_width(parent) : 0;
        height = parent ? obs_source_get_base_height(parent) : 0;
    }
    width = std::max<uint32_t>(1, width);
    height = std::max<uint32_t>(1, height);

    gs_effect_set_int(h.fxKind, data->kind);
    gs_effect_set_float(h.mixAmount, data->enabled ? data->mix : 0.0f);
    gs_effect_set_float(h.time, static_cast<float>(os_gettime_ns() / 1000000000.0));
    vec2 texel;
    vec2_set(&texel, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    gs_effect_set_vec2(h.texel, &texel);
    for (int i = 0; i < 8; ++i) {
        gs_effect_set_float(h.p[i], data->params[i]);
    }

    obs_source_process_filter_end(filter, h.fx, width, height);
}

void collectFilter(obs_source_t* parent, obs_source_t* filter, void* param) {
    (void)parent;
    auto* out = static_cast<std::vector<obs_source_t*>*>(param);
    if (filter && std::strcmp(obs_source_get_id(filter), kEffectId) == 0)
        out->push_back(filter);
}

std::string chainStructureSignature(const std::vector<core::Effect>& effects) {
    std::string sig;
    sig.reserve(effects.size() * 12);
    for (const core::Effect& effect : effects) {
        sig += effect.kind;
        sig += '|';
    }
    return sig;
}

std::string chainSignature(const std::vector<core::Effect>& effects) {
    std::string signature;
    signature.reserve(effects.size() * 48);
    for (const core::Effect& effect : effects) {
        signature += effect.kind;
        signature += effect.enabled ? '1' : '0';
        signature += std::to_string(effect.mix.value);
        const core::EffectSpec* spec = core::findEffectSpec(effect.kind);
        if (spec) {
            for (const core::EffectParamSpec& param : spec->params) {
                const auto found = effect.params.find(param.key);
                signature += std::to_string(found != effect.params.end() ? found->second.value
                                                                        : param.default_value);
            }
        }
        signature += '|';
    }
    return signature;
}

/// Sets the shared shader's uniforms from an effect instance (shared by the filter and the
/// composition pass path).
void setPassUniforms(const SharedFxHandles& h, const core::Effect& effect, float width,
                     float height) {
    const core::EffectSpec* spec = core::findEffectSpec(effect.kind);
    gs_effect_set_int(h.fxKind, kindIndex(effect.kind));
    gs_effect_set_float(h.mixAmount, effect.mix.value);
    gs_effect_set_float(h.time, static_cast<float>(os_gettime_ns() / 1000000000.0));
    vec2 texel;
    vec2_set(&texel, 1.0f / std::max(1.0f, width), 1.0f / std::max(1.0f, height));
    gs_effect_set_vec2(h.texel, &texel);
    for (int i = 0; i < 8; ++i) {
        float value = 0.0f;
        if (spec && i < static_cast<int>(spec->params.size())) {
            const auto found = effect.params.find(spec->params[i].key);
            if (found != effect.params.end()) value = found->second.value;
        }
        gs_effect_set_float(h.p[i], value);
    }
}

struct CachedSourceFx {
    std::string valueSig;
    std::string structSig;
};

std::mutex g_syncMutex;
std::unordered_map<obs_source_t*, CachedSourceFx> g_signatures;

} // namespace

void registerEffectFilter() {
    obs_source_info info{};
    info.id = kEffectId;
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_name = [](void*) -> const char* { return kEffectName; };
    info.create = fxCreate;
    info.destroy = fxDestroy;
    info.update = fxUpdate;
    info.get_defaults = fxDefaults;
    info.video_render = fxRender;
    obs_register_source(&info);

    // Pre-compile the shared D3D11 HLSL FX shader at startup so dropping the first effect
    // during a live set has 0 ms shader-compile stutter.
    obs_enter_graphics();
    sharedEffectHandles();
    obs_leave_graphics();
}

void syncClipEffects(obs_source_t* source, const std::vector<core::Effect>& effects) {
    if (!source) return;
    const std::string signature = chainSignature(effects);
    const std::string structSig = chainStructureSignature(effects);
    bool structuralChanged = true;
    {
        std::lock_guard<std::mutex> lock(g_syncMutex);
        const auto found = g_signatures.find(source);
        if (found != g_signatures.end() && found->second.valueSig == signature) return;
        if (found != g_signatures.end() && found->second.structSig == structSig)
            structuralChanged = false;
        if (g_signatures.size() > 512) g_signatures.clear();
        g_signatures[source] = CachedSourceFx{signature, structSig};
    }

    std::vector<obs_source_t*> current;
    obs_source_enum_filters(source, collectFilter, &current);

    bool structural = structuralChanged || (current.size() != effects.size());

    if (structural) {
        for (obs_source_t* filter : current) obs_source_filter_remove(source, filter);
        current.clear();
        for (size_t i = 0; i < effects.size(); ++i) {
            obs_data_t* settings = obs_data_create();
            fillSettings(settings, effects[i]);
            obs_source_t* filter = obs_source_create_private(kEffectId, kEffectName, settings);
            obs_data_release(settings);
            if (!filter) continue;
            obs_source_filter_add(source, filter);
            obs_source_filter_set_index(source, filter, i);
            obs_source_set_enabled(filter, effects[i].enabled);
            obs_source_release(filter);
        }
        return;
    }

    for (size_t i = 0; i < effects.size(); ++i) {
        obs_source_t* filter = current[i];
        obs_data_t* settings = obs_source_get_settings(filter);
        fillSettings(settings, effects[i]);
        obs_source_update(filter, settings);
        obs_data_release(settings);
        if (obs_source_enabled(filter) != effects[i].enabled)
            obs_source_set_enabled(filter, effects[i].enabled);
    }
}

} // namespace rona::render
#endif

#if defined(RONA_HAVE_OBS)
namespace rona::render {

gs_texture_t* applyEffectChain(gs_texrender_t** targets, gs_texture_t* input,
                               const std::vector<core::Effect>& effects, uint32_t width,
                               uint32_t height) {
    if (!targets || !input || width == 0 || height == 0) return input;
    const SharedFxHandles& h = sharedEffectHandles();
    if (!h.fx || !h.drawTech) return input;

    static const bool debug = std::getenv("RONA_FX_DEBUG") != nullptr;
    if (debug) std::fprintf(stderr, "rona-fx: chain %zu effects %ux%u\n", effects.size(),
                            width, height);
    gs_texture_t* source = input;
    int slot = 0;
    for (const core::Effect& effect : effects) {
        if (!effect.enabled || effect.mix.value <= 0.0001f) continue;
        if (!targets[slot]) targets[slot] = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (!targets[slot]) break;
        gs_texrender_reset(targets[slot]);
        // A source filter chain may leave its own projection/matrix/blend state behind.
        // Isolate the pass so composition effects always draw a full-screen, unblended quad.
        gs_projection_push();
        gs_ortho(0.0f, static_cast<float>(width), 0.0f, static_cast<float>(height), -100.0f,
                 100.0f);
        gs_matrix_push();
        gs_matrix_identity();
        gs_blend_state_push();
        gs_enable_blending(false);
        if (!gs_texrender_begin(targets[slot], width, height)) {
            gs_blend_state_pop();
            gs_matrix_pop();
            gs_projection_pop();
            break;
        }

        matrix4 ortho{};
        ortho.x.x = 2.0f / static_cast<float>(width);
        ortho.y.y = -2.0f / static_cast<float>(height);
        ortho.z.z = 1.0f;
        ortho.t.x = -1.0f;
        ortho.t.y = 1.0f;
        ortho.t.w = 1.0f;
        gs_effect_set_matrix4(h.viewProj, &ortho);
        gs_effect_set_texture(h.image, source);
        setPassUniforms(h, effect, static_cast<float>(width), static_cast<float>(height));

        gs_technique_t* tech = h.drawTech;
        gs_technique_begin(tech);
        gs_technique_begin_pass(tech, 0);
        // Pass the texture explicitly: gs_draw_sprite binds it to the effect's `image`
        // parameter, which a manually created effect does not get from a filter chain.
        gs_draw_sprite(source, 0, width, height);
        gs_technique_end_pass(tech);
        gs_technique_end(tech);
        gs_texrender_end(targets[slot]);
        gs_blend_state_pop();
        gs_matrix_pop();
        gs_projection_pop();

        gs_texture_t* out = gs_texrender_get_texture(targets[slot]);
        if (!out) break;
        source = out;
        slot ^= 1;
    }
    return source;
}

} // namespace rona::render
#endif
