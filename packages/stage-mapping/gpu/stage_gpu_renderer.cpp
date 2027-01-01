#include "stage_gpu_renderer.h"

#include "stage_gpu_host.h"

#include "stage_mapping/compositor.h"
#include "stage_mapping/defaults.h"
#include "stage_mapping/project.h"
#include "stage_mapping/soft_edge.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#if defined(RONA_HAVE_OBS)
#include <obs.h>
#include <util/bmem.h>
#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#endif

namespace rona::stage {
namespace d = rona::stage::defaults;

#if defined(RONA_HAVE_OBS)
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kMaskLutSize = 512;
constexpr int kValidLutSize = 256;
constexpr int kWarpLutSize = 256;

std::string hashString(uint64_t h) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

uint64_t hashBytes(uint64_t h, const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

template <typename T>
uint64_t hashValue(uint64_t h, const T& value) {
    return hashBytes(h, &value, sizeof(T));
}

uint64_t hashMask(uint64_t h, const MaskDef& mask) {
    h = hashValue(h, mask.invert);
    h = hashValue(h, mask.bezier);
    const uint32_t count = static_cast<uint32_t>(mask.points.size());
    h = hashValue(h, count);
    for (const Point2f& p : mask.points) {
        h = hashValue(h, p.x);
        h = hashValue(h, p.y);
    }
    return h;
}

uint64_t steadyNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// ---------------------------------------------------------------------------
// OBS effect sources (same HLSL-style effect format RONA's composition_source uses;
// libobs compiles them for D3D11 on Windows and Metal on macOS).
// ---------------------------------------------------------------------------

constexpr const char* kStageInitSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform int use_image;
uniform float4 color;

sampler_state initSampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSInit(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float4 PSInit(VertData v_in) : TARGET
{
    if (use_image != 0)
        return image.Sample(initSampler, v_in.uv);
    return color;
}

technique Draw
{
    pass
    {
        vertex_shader = VSInit(v_in);
        pixel_shader  = PSInit(v_in);
    }
}
)";

constexpr const char* kStageLayerSource = R"(
uniform float4x4 ViewProj;
uniform texture2d base_image;
uniform texture2d layer_image;
uniform float4 canvas;
uniform float4 dest;
uniform float4 layer;
uniform float4 crop;
uniform int blend_mode;

sampler_state layerSampler {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSLayer(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float4 PSLayer(VertData v_in) : TARGET
{
    float2 px = v_in.uv * canvas.xy;
    float4 base = base_image.Sample(layerSampler, v_in.uv);
    float3 d = base.rgb;
    float2 center = dest.xy + dest.zw * 0.5;
    float2 p = px - center;
    float co = cos(layer.x);
    float si = sin(layer.x);
    float2 loc;
    loc.x = p.x * co + p.y * si + dest.z * 0.5;
    loc.y = -p.x * si + p.y * co + dest.w * 0.5;
    if (loc.x < 0.0 || loc.y < 0.0 || loc.x >= dest.z || loc.y >= dest.w)
        return float4(saturate(d), 1.0);
    float2 uv = loc / dest.zw;
    if (layer.y > 0.5) uv.x = 1.0 - uv.x;
    if (layer.z > 0.5) uv.y = 1.0 - uv.y;
    uv = crop.xy + uv * crop.zw;
    float4 s = layer_image.Sample(layerSampler, uv);
    float a = saturate(s.a * layer.w);
    if (a <= 0.0)
        return float4(saturate(d), 1.0);
    float3 o;
    if (blend_mode == 1) {
        o = d + s.rgb * a;
    } else if (blend_mode == 2) {
        o = d * (1.0 - a) + d * s.rgb * a;
    } else if (blend_mode == 3) {
        o = d * (1.0 - a) + (1.0 - (1.0 - d) * (1.0 - s.rgb)) * a;
    } else {
        o = s.rgb * a + d * (1.0 - a);
    }
    return float4(saturate(o), 1.0);
}

technique Draw
{
    pass
    {
        vertex_shader = VSLayer(v_in);
        pixel_shader  = PSLayer(v_in);
    }
}
)";

constexpr const char* kScreenSliceSource = R"(
uniform float4x4 ViewProj;
uniform texture2d base_image;
uniform texture2d source_image;
uniform texture2d in_mask_image;
uniform texture2d out_mask_image;
uniform texture2d warp_image;
uniform texture2d valid_image;
uniform float4 out_xform;
uniform float out_rot;
uniform float4 persp0;
uniform float4 persp1;
uniform float4 persp2;
uniform float4 in_rect;
uniform float in_rot;
uniform float4 in_h0;
uniform float4 in_h1;
uniform float4 in_h2;
uniform float4 edge_blend;
uniform float4 edge_params;
uniform float4 color_a;
uniform float4 color_b;
uniform float4 warp_info;
uniform int input_type;
uniform int masked_mode;
uniform int flip_h;
uniform int flip_v;
uniform int is_key;
uniform int black_bg;
uniform int has_in_mask;
uniform int has_out_mask;
uniform int has_warp;
uniform int has_valid_map;

sampler_state sliceLin {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};
sampler_state slicePoint {
    Filter   = Point;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSSlice(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float2 sampleWarp(float2 uv)
{
    float w = max(warp_info.x, 2.0);
    float h = max(warp_info.y, 2.0);
    float fx = saturate(uv.x) * (w - 1.0);
    float fy = saturate(uv.y) * (h - 1.0);
    float x0 = floor(fx);
    float y0 = floor(fy);
    float x1 = min(x0 + 1.0, w - 1.0);
    float y1 = min(y0 + 1.0, h - 1.0);
    float tx = fx - x0;
    float ty = fy - y0;
    float2 p00 = float2((x0 + 0.5) / w, (y0 + 0.5) / h);
    float2 p10 = float2((x1 + 0.5) / w, (y0 + 0.5) / h);
    float2 p01 = float2((x0 + 0.5) / w, (y1 + 0.5) / h);
    float2 p11 = float2((x1 + 0.5) / w, (y1 + 0.5) / h);
    float2 v00 = warp_image.Sample(slicePoint, p00).xy;
    float2 v10 = warp_image.Sample(slicePoint, p10).xy;
    float2 v01 = warp_image.Sample(slicePoint, p01).xy;
    float2 v11 = warp_image.Sample(slicePoint, p11).xy;
    float2 top = lerp(v00, v10, tx);
    float2 bot = lerp(v01, v11, tx);
    return lerp(top, bot, ty);
}

float softRamp(float x, float power, float luminance)
{
    float t = saturate(x);
    float p = max(power, 0.01);
    float l = saturate(luminance);
    if (t < 0.5)
        return l * pow(2.0 * t, p);
    return 1.0 - (1.0 - l) * pow(2.0 - 2.0 * t, p);
}

float edgeFactor(float2 uv, float4 widths, float4 params)
{
    float power = clamp(params.y, 0.1, 8.0);
    float lum = saturate(params.z);
    float f = 1.0;
    if (widths.x > 0.0) f *= softRamp(uv.x / widths.x, power, lum);
    if (widths.y > 0.0) f *= softRamp((1.0 - uv.x) / widths.y, power, lum);
    if (widths.z > 0.0) f *= softRamp(uv.y / widths.z, power, lum);
    if (widths.w > 0.0) f *= softRamp((1.0 - uv.y) / widths.w, power, lum);
    if (f >= 0.999)
        return 1.0;
    f = pow(saturate(f), 1.0 / clamp(params.x, 0.1, 8.0));
    return saturate(f);
}

float4 PSSlice(VertData v_in) : TARGET
{
    float2 suv = saturate(v_in.uv);
    float4 base = base_image.Sample(sliceLin, v_in.uv);
    float3 dst = base.rgb;
    if (has_out_mask != 0) {
        if (out_mask_image.Sample(sliceLin, suv).r < 0.5)
            return float4(dst, 1.0);
    }
    float dx = (suv.x - 0.5 - out_xform.x) / out_xform.z;
    float dy = (suv.y - 0.5 - out_xform.y) / out_xform.w;
    float cr = cos(-out_rot);
    float sr = sin(-out_rot);
    float wx = dx * cr - dy * sr + 0.5;
    float wy = dx * sr + dy * cr + 0.5;
    float hw = persp2.x * wx + persp2.y * wy + persp2.z;
    if (abs(hw) < 0.000001)
        return float4(dst, 1.0);
    float lu = (persp0.x * wx + persp0.y * wy + persp0.z) / hw;
    float lv = (persp1.x * wx + persp1.y * wy + persp1.z) / hw;
    if (lu < 0.0 || lu > 1.0 || lv < 0.0 || lv > 1.0)
        return float4(dst, 1.0);
    if (has_in_mask != 0) {
        if (in_mask_image.Sample(sliceLin, float2(lu, lv)).r < 0.5)
            return float4(dst, 1.0);
    }
    float2 wuv = float2(lu, lv);
    if (has_warp != 0)
        // Forward displacement: grid node (u,v) is drawn at (u+off), so the pixel at
        // `lu` samples the source at (lu-off) — content moves together with the grid.
        wuv = wuv - sampleWarp(wuv);
    if (flip_h != 0) wuv.x = 1.0 - wuv.x;
    if (flip_v != 0) wuv.y = 1.0 - wuv.y;
    if (wuv.x < 0.0 || wuv.x > 1.0 || wuv.y < 0.0 || wuv.y > 1.0)
        return float4(dst, 1.0);

    float3 src = float3(1.0, 1.0, 1.0);
    float alpha = 1.0;
    if (masked_mode != 0) {
        src = float3(1.0, 1.0, 1.0);
    } else {
        float2 stageUv = float2(0.0, 0.0);
        if (input_type == 0) {
            float ox = (wuv.x - 0.5) * in_rect.z;
            float oy = (wuv.y - 0.5) * in_rect.w;
            float ic = cos(in_rot);
            float is = sin(in_rot);
            stageUv.x = in_rect.x + in_rect.z * 0.5 + ox * ic - oy * is;
            stageUv.y = in_rect.y + in_rect.w * 0.5 + ox * is + oy * ic;
        } else if (input_type == 1) {
            float ihw = in_h2.x * wuv.x + in_h2.y * wuv.y + in_h2.z;
            if (abs(ihw) < 0.000001)
                return float4(dst, 1.0);
            stageUv.x = (in_h0.x * wuv.x + in_h0.y * wuv.y + in_h0.z) / ihw;
            stageUv.y = (in_h1.x * wuv.x + in_h1.y * wuv.y + in_h1.z) / ihw;
        } else {
            if (has_valid_map != 0) {
                if (valid_image.Sample(sliceLin, wuv).r < 0.5)
                    return float4(dst, 1.0);
            }
            stageUv.x = in_rect.x + wuv.x * in_rect.z;
            stageUv.y = in_rect.y + wuv.y * in_rect.w;
        }
        if (stageUv.x < 0.0 || stageUv.x > 1.0 || stageUv.y < 0.0 || stageUv.y > 1.0)
            return float4(dst, 1.0);
        float4 smp = source_image.Sample(sliceLin, stageUv);
        if (smp.a <= 0.0)
            return float4(dst, 1.0);
        float3 c;
        c.r = saturate(((smp.r - 0.5) * color_a.y + 0.5) * color_a.x * color_a.z);
        c.g = saturate(((smp.g - 0.5) * color_a.y + 0.5) * color_a.x * color_a.w);
        c.b = saturate(((smp.b - 0.5) * color_a.y + 0.5) * color_a.x * color_b.x);
        if (is_key != 0) {
            float luma = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
            src = float3(luma, luma, luma);
            alpha = 1.0;
        } else {
            src = c;
            alpha = saturate(smp.a);
        }
    }
    float edge = edgeFactor(float2(lu, lv), edge_blend, edge_params);
    float3 col = src * edge;
    float3 d = dst;
    if (black_bg != 0)
        d = float3(0.0, 0.0, 0.0);
    float3 outc = col * alpha + d * (1.0 - alpha);
    return float4(saturate(outc), 1.0);
}

technique Draw
{
    pass
    {
        vertex_shader = VSSlice(v_in);
        pixel_shader  = PSSlice(v_in);
    }
}
)";

constexpr const char* kScreenFinalizeSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float4 adj_a;
uniform float4 adj_b;
uniform int mode;

sampler_state finLin {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSFinalize(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float4 PSFinalize(VertData v_in) : TARGET
{
    if (mode == 1)
        return float4(0.0, 0.0, 0.0, 1.0);
    float3 c = float3(1.0, 1.0, 1.0);
    if (mode == 0)
        c = image.Sample(finLin, v_in.uv).rgb;
    float3 outc;
    outc.r = saturate(((c.r * adj_a.y - 0.5) * adj_a.z + 0.5) * adj_a.w * adj_a.x);
    outc.g = saturate(((c.g * adj_a.y - 0.5) * adj_a.z + 0.5) * adj_b.x * adj_a.x);
    outc.b = saturate(((c.b * adj_a.y - 0.5) * adj_a.z + 0.5) * adj_b.y * adj_a.x);
    return float4(outc, 1.0);
}

technique Draw
{
    pass
    {
        vertex_shader = VSFinalize(v_in);
        pixel_shader  = PSFinalize(v_in);
    }
}
)";

constexpr const char* kBlitSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float opacity;

sampler_state blitLin {
    Filter   = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct VertData {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

VertData VSBlit(VertData v_in)
{
    VertData v_out;
    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);
    v_out.uv  = v_in.uv;
    return v_out;
}

float4 PSBlit(VertData v_in) : TARGET
{
    float4 c = image.Sample(blitLin, v_in.uv);
    return float4(c.rgb, c.a * opacity);
}

technique Draw
{
    pass
    {
        vertex_shader = VSBlit(v_in);
        pixel_shader  = PSBlit(v_in);
    }
}
)";

matrix4 orthoFor(float w, float h) {
    matrix4 m{};
    m.x.x = 2.0f / std::max(1.0f, w);
    m.y.y = -2.0f / std::max(1.0f, h);
    m.z.z = 1.0f;
    m.t.x = -1.0f;
    m.t.y = 1.0f;
    m.t.w = 1.0f;
    return m;
}

void setVec4(gs_effect_t* fx, const char* name, float x, float y, float z, float w) {
    gs_eparam_t* p = gs_effect_get_param_by_name(fx, name);
    if (!p) return;
    vec4 v;
    vec4_set(&v, x, y, z, w);
    gs_effect_set_vec4(p, &v);
}

void setFloat(gs_effect_t* fx, const char* name, float value) {
    gs_eparam_t* p = gs_effect_get_param_by_name(fx, name);
    if (p) gs_effect_set_float(p, value);
}

void setInt(gs_effect_t* fx, const char* name, int value) {
    gs_eparam_t* p = gs_effect_get_param_by_name(fx, name);
    if (p) gs_effect_set_int(p, value);
}

void setTex(gs_effect_t* fx, const char* name, gs_texture_t* tex) {
    gs_eparam_t* p = gs_effect_get_param_by_name(fx, name);
    if (p) gs_effect_set_texture(p, tex);
}

void setMatrix(gs_effect_t* fx, const char* name, const matrix4& m) {
    gs_eparam_t* p = gs_effect_get_param_by_name(fx, name);
    if (p) gs_effect_set_matrix4(p, &m);
}

struct SceneData {
    StageProject project;
    std::map<uint64_t, std::shared_ptr<const Image>> frames;
    std::shared_ptr<const Image> base;
    std::map<uint64_t, TestPatternMode> screenModes;
    uint64_t serial = 0;
};

struct OverlayCpu {
    int width = 0;
    int height = 0;
    uint64_t version = 0;
    std::vector<uint8_t> rgba;
};

struct OverlayGpu {
    gs_texture_t* tex = nullptr;
    int w = 0;
    int h = 0;
    uint64_t version = 0;
};

struct SourceTex {
    std::shared_ptr<const Image> image;
    gs_texture_t* tex = nullptr;
    int w = 0;
    int h = 0;
};

struct CachedTex {
    gs_texture_t* tex = nullptr;
    uint64_t stamp = 0;
};

struct ScreenDelayEntry {
    uint64_t timeMs = 0;
    gs_texrender_t* tr = nullptr;
};

struct ScreenCache {
    int w = 0;
    int h = 0;
    gs_texrender_t* finalTr = nullptr;
    uint64_t finalSerial = 0;
    uint64_t delaySerial = 0;
    uint64_t lastDelayPushMs = 0;
    std::deque<ScreenDelayEntry> delayed;
};

} // namespace
#else
namespace {
struct SceneData {};
struct OverlayCpu {};
} // namespace
#endif // RONA_HAVE_OBS

struct StageGpuRenderer::Impl {
    std::atomic<bool> active{false};
    std::atomic<double> fps{0.0};
    mutable std::mutex statsMutex;
    CompositeStats statsSnapshot;

    std::mutex sceneMutex;
    std::shared_ptr<const SceneData> pendingScene;
    uint64_t nextSerial = 0;

    std::mutex overlayMutex;
    std::map<std::string, OverlayCpu> pendingOverlays;
    std::map<std::string, RectF> customViewDests;
    std::map<std::string, std::vector<StageGpuScreenRect>> viewScreenRects;

#if defined(RONA_HAVE_OBS)
    std::mutex gpuMutex;
    std::shared_ptr<const SceneData> scene;
    uint64_t appliedSerial = 0;

    gs_effect_t* fxInit = nullptr;
    gs_effect_t* fxLayer = nullptr;
    gs_effect_t* fxSlice = nullptr;
    gs_effect_t* fxFinalize = nullptr;
    gs_effect_t* fxBlit = nullptr;
    gs_texture_t* dummyTex = nullptr;
    bool effectsReady = false;

    std::map<uint64_t, SourceTex> sourceTextures;
    SourceTex baseTexture;
    gs_texture_t* testCardTex = nullptr;
    int testCardW = 0;
    int testCardH = 0;
    gs_texture_t* patternTex = nullptr;
    int patternW = 0;
    int patternH = 0;

    gs_texrender_t* stageA = nullptr;
    gs_texrender_t* stageB = nullptr;
    int stageW = 0;
    int stageH = 0;
    uint64_t stageSerial = 0;
    bool stageReady = false;
    CompositeStats stats;

    gs_texrender_t* layerA = nullptr;
    gs_texrender_t* layerB = nullptr;
    int layerW = 0;
    int layerH = 0;

    gs_texrender_t* workA = nullptr;
    gs_texrender_t* workB = nullptr;
    int workW = 0;
    int workH = 0;

    std::map<uint64_t, ScreenCache> screens;
    std::map<std::string, OverlayGpu> overlayTextures;
    std::map<std::string, CachedTex> maskCache;
    std::map<std::string, CachedTex> validCache;
    std::map<std::string, CachedTex> warpCache;
    uint64_t frameCounter = 0;

    uint64_t fpsFrames = 0;
    uint64_t fpsWindowStart = 0;

    static void destroyTexrender(gs_texrender_t*& tr) {
        if (tr) gs_texrender_destroy(tr);
        tr = nullptr;
    }

    void destroyTexture(gs_texture_t*& tex) {
        if (tex) gs_texture_destroy(tex);
        tex = nullptr;
    }

    void destroyScreenCache(ScreenCache& cache) {
        destroyTexrender(cache.finalTr);
        for (ScreenDelayEntry& entry : cache.delayed) destroyTexrender(entry.tr);
        cache.delayed.clear();
        cache.finalSerial = 0;
        cache.delaySerial = 0;
        cache.lastDelayPushMs = 0;
    }

    void destroyAllGpu() {
        for (auto& [id, tex] : sourceTextures) {
            if (tex.tex) gs_texture_destroy(tex.tex);
            tex.tex = nullptr;
        }
        sourceTextures.clear();
        if (baseTexture.tex) gs_texture_destroy(baseTexture.tex);
        baseTexture = {};
        destroyTexture(testCardTex);
        destroyTexture(patternTex);
        destroyTexrender(stageA);
        destroyTexrender(stageB);
        destroyTexrender(layerA);
        destroyTexrender(layerB);
        destroyTexrender(workA);
        destroyTexrender(workB);
        for (auto& [id, cache] : screens) destroyScreenCache(cache);
        screens.clear();
        for (auto& [key, ov] : overlayTextures) {
            if (ov.tex) gs_texture_destroy(ov.tex);
        }
        overlayTextures.clear();
        for (auto& [key, c] : maskCache)
            if (c.tex) gs_texture_destroy(c.tex);
        maskCache.clear();
        for (auto& [key, c] : validCache)
            if (c.tex) gs_texture_destroy(c.tex);
        validCache.clear();
        for (auto& [key, c] : warpCache)
            if (c.tex) gs_texture_destroy(c.tex);
        warpCache.clear();
        destroyTexture(dummyTex);
        if (fxInit) gs_effect_destroy(fxInit);
        if (fxLayer) gs_effect_destroy(fxLayer);
        if (fxSlice) gs_effect_destroy(fxSlice);
        if (fxFinalize) gs_effect_destroy(fxFinalize);
        if (fxBlit) gs_effect_destroy(fxBlit);
        fxInit = fxLayer = fxSlice = fxFinalize = fxBlit = nullptr;
        effectsReady = false;
        stageW = stageH = 0;
        layerW = layerH = 0;
        workW = workH = 0;
        stageReady = false;
        appliedSerial = 0;
        stageSerial = 0;
    }

    bool ensureEffects() {
        if (effectsReady) return true;
        auto make = [](const char* src, const char* name) {
            char* err = nullptr;
            gs_effect_t* fx = gs_effect_create(src, name, &err);
            if (err) bfree(err);
            return fx;
        };
        fxInit = make(kStageInitSource, "rona_stage_init.effect");
        fxLayer = make(kStageLayerSource, "rona_stage_layer.effect");
        fxSlice = make(kScreenSliceSource, "rona_screen_slice.effect");
        fxFinalize = make(kScreenFinalizeSource, "rona_screen_finalize.effect");
        fxBlit = make(kBlitSource, "rona_stage_blit.effect");
        const uint8_t white[4] = {255, 255, 255, 255};
        const uint8_t* data = white;
        dummyTex = gs_texture_create(1, 1, GS_RGBA, 1, &data, 0);
        effectsReady = fxInit && fxLayer && fxSlice && fxFinalize && fxBlit && dummyTex;
        return effectsReady;
    }

    void drawFullscreen(gs_effect_t* fx, gs_texture_t* spriteTex, int w, int h,
                        const matrix4& ortho, bool blend) {
        setMatrix(fx, "ViewProj", ortho);
        gs_ortho(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), -100.0f, 100.0f);
        gs_matrix_push();
        gs_matrix_identity();
        gs_blend_state_push();
        gs_enable_blending(blend);
        if (blend) gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
        while (gs_effect_loop(fx, "Draw"))
            gs_draw_sprite(spriteTex, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        gs_blend_state_pop();
        gs_matrix_pop();
    }

    void renderInit(gs_texrender_t* target, int w, int h, gs_texture_t* baseTex, float r,
                    float g, float b, float a) {
        if (!target) return;
        gs_texrender_reset(target);
        if (!gs_texrender_begin(target, static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
            return;
        const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
        setTex(fxInit, "image", baseTex ? baseTex : dummyTex);
        setInt(fxInit, "use_image", baseTex ? 1 : 0);
        setVec4(fxInit, "color", r, g, b, a);
        drawFullscreen(fxInit, dummyTex, w, h, ortho, false);
        gs_texrender_end(target);
    }

    void renderFinalize(gs_texrender_t* target, gs_texture_t* srcTex, int w, int h,
                        const ScreenAdjustments& adj, int mode) {
        if (!target) return;
        gs_texrender_reset(target);
        if (!gs_texrender_begin(target, static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
            return;
        const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
        setTex(fxFinalize, "image", srcTex ? srcTex : dummyTex);
        setVec4(fxFinalize, "adj_a", adj.opacity, adj.brightness, adj.contrast, adj.r);
        setVec4(fxFinalize, "adj_b", adj.g, adj.b, 0.0f, 0.0f);
        setInt(fxFinalize, "mode", mode);
        drawFullscreen(fxFinalize, dummyTex, w, h, ortho, false);
        gs_texrender_end(target);
    }

    void setImageTexture(gs_texture_t*& tex, int& tw, int& th, const Image& img) {
        if (!img.valid()) return;
        if (tex && (tw != img.width || th != img.height)) {
            gs_texture_destroy(tex);
            tex = nullptr;
        }
        if (!tex) {
            // Dynamic upload target: gs_texture_set_image() only updates GS_DYNAMIC textures.
            tex = gs_texture_create(static_cast<uint32_t>(img.width),
                                    static_cast<uint32_t>(img.height), GS_RGBA, 1, nullptr,
                                    GS_DYNAMIC);
            tw = img.width;
            th = img.height;
        }
        if (tex) {
            gs_texture_set_image(tex, img.rgba.data(),
                                 static_cast<uint32_t>(img.width * 4), false);
        }
    }

    void updateSourceTexture(SourceTex& entry, const std::shared_ptr<const Image>& img) {
        if (!img || !img->valid()) {
            if (entry.tex) gs_texture_destroy(entry.tex);
            entry = {};
            return;
        }
        if (entry.tex && entry.image.get() == img.get() && entry.w == img->width &&
            entry.h == img->height) {
            entry.image = img;
            return;
        }
        setImageTexture(entry.tex, entry.w, entry.h, *img);
        entry.image = img;
    }

    void syncSourceTextures() {
        if (!scene) return;
        for (const auto& [id, img] : scene->frames) updateSourceTexture(sourceTextures[id], img);
        for (auto it = sourceTextures.begin(); it != sourceTextures.end();) {
            if (scene->frames.find(it->first) == scene->frames.end()) {
                if (it->second.tex) gs_texture_destroy(it->second.tex);
                it = sourceTextures.erase(it);
            } else {
                ++it;
            }
        }
        if (scene->base && scene->base->valid())
            updateSourceTexture(baseTexture, scene->base);
        else
            updateSourceTexture(baseTexture, nullptr);
    }

    gs_texture_t* ensureTestCard(int w, int h) {
        if (!testCardTex || testCardW != w || testCardH != h) {
            Image img = makeTestCard(w, h);
            if (testCardTex) gs_texture_destroy(testCardTex);
            testCardTex = nullptr;
            setImageTexture(testCardTex, testCardW, testCardH, img);
        }
        return testCardTex;
    }

    gs_texture_t* ensurePattern(int w, int h) {
        if (!patternTex || patternW != w || patternH != h) {
            Image img = makeAlignmentChart(w, h);
            if (patternTex) gs_texture_destroy(patternTex);
            patternTex = nullptr;
            setImageTexture(patternTex, patternW, patternH, img);
        }
        return patternTex;
    }

    gs_texture_t* createRgbaTexture(int w, int h, const std::vector<uint8_t>& px) {
        const uint8_t* data = px.data();
        return gs_texture_create(static_cast<uint32_t>(w), static_cast<uint32_t>(h), GS_RGBA, 1,
                                 &data, 0);
    }

    gs_texture_t* ensureInputMask(const MaskDef& mask) {
        if (!mask.enabled || mask.points.size() < 3) return nullptr;
        uint64_t h = 1469598103934665603ull;
        h = hashMask(h, mask);
        h = hashValue(h, static_cast<uint32_t>(0xA1));
        const std::string key = hashString(h);
        auto it = maskCache.find(key);
        if (it != maskCache.end() && it->second.tex) {
            it->second.stamp = frameCounter;
            return it->second.tex;
        }
        // Flatten the polygon once (Bezier smoothing is expensive when done per texel).
        const std::vector<Point2f> poly = flattenMaskPolygon(mask);
        std::vector<uint8_t> px(static_cast<size_t>(kMaskLutSize) * kMaskLutSize * 4);
        for (int y = 0; y < kMaskLutSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / kMaskLutSize;
            for (int x = 0; x < kMaskLutSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / kMaskLutSize;
                const bool inside = pointInsidePolygon(poly, u, v);
                const uint8_t vis = (mask.invert ? !inside : inside) ? 255 : 0;
                const size_t i = (static_cast<size_t>(y) * kMaskLutSize + x) * 4;
                px[i] = vis;
                px[i + 1] = vis;
                px[i + 2] = vis;
                px[i + 3] = 255;
            }
        }
        gs_texture_t* tex = createRgbaTexture(kMaskLutSize, kMaskLutSize, px);
        maskCache[key] = CachedTex{tex, frameCounter};
        return tex;
    }

    gs_texture_t* ensureOutputMasks(const std::vector<MaskDef>& masks) {
        bool any = false;
        uint64_t h = 1469598103934665603ull;
        for (const MaskDef& mask : masks) {
            if (!mask.enabled || mask.points.size() < 3) continue;
            any = true;
            h = hashMask(h, mask);
        }
        if (!any) return nullptr;
        h = hashValue(h, static_cast<uint32_t>(0xB2));
        const std::string key = hashString(h);
        auto it = maskCache.find(key);
        if (it != maskCache.end() && it->second.tex) {
            it->second.stamp = frameCounter;
            return it->second.tex;
        }
        struct BakedMask {
            std::vector<Point2f> polygon;
            bool invert = false;
        };
        std::vector<BakedMask> baked;
        for (const MaskDef& mask : masks) {
            if (!mask.enabled || mask.points.size() < 3) continue;
            baked.push_back(BakedMask{flattenMaskPolygon(mask), mask.invert});
        }
        std::vector<uint8_t> px(static_cast<size_t>(kMaskLutSize) * kMaskLutSize * 4);
        for (int y = 0; y < kMaskLutSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / kMaskLutSize;
            for (int x = 0; x < kMaskLutSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / kMaskLutSize;
                bool vis = true;
                for (const BakedMask& mask : baked) {
                    const bool inside = pointInsidePolygon(mask.polygon, u, v);
                    if (!(mask.invert ? !inside : inside)) {
                        vis = false;
                        break;
                    }
                }
                const uint8_t c = vis ? 255 : 0;
                const size_t i = (static_cast<size_t>(y) * kMaskLutSize + x) * 4;
                px[i] = c;
                px[i + 1] = c;
                px[i + 2] = c;
                px[i + 3] = 255;
            }
        }
        gs_texture_t* tex = createRgbaTexture(kMaskLutSize, kMaskLutSize, px);
        maskCache[key] = CachedTex{tex, frameCounter};
        return tex;
    }

    gs_texture_t* ensureValidMap(const std::vector<Point2f>& polygon) {
        uint64_t h = 1469598103934665603ull;
        const uint32_t count = static_cast<uint32_t>(polygon.size());
        h = hashValue(h, count);
        for (const Point2f& p : polygon) {
            h = hashValue(h, p.x);
            h = hashValue(h, p.y);
        }
        const std::string key = hashString(h);
        auto it = validCache.find(key);
        if (it != validCache.end() && it->second.tex) {
            it->second.stamp = frameCounter;
            return it->second.tex;
        }
        float minX = polygon[0].x, maxX = polygon[0].x;
        float minY = polygon[0].y, maxY = polygon[0].y;
        for (const Point2f& p : polygon) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        std::vector<uint8_t> px(static_cast<size_t>(kValidLutSize) * kValidLutSize * 4);
        for (int y = 0; y < kValidLutSize; ++y) {
            const float v = (static_cast<float>(y) + 0.5f) / kValidLutSize;
            for (int x = 0; x < kValidLutSize; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / kValidLutSize;
                const float sx = minX + u * (maxX - minX);
                const float sy = minY + v * (maxY - minY);
                const uint8_t c = pointInsidePolygon(polygon, sx, sy) ? 255 : 0;
                const size_t i = (static_cast<size_t>(y) * kValidLutSize + x) * 4;
                px[i] = c;
                px[i + 1] = c;
                px[i + 2] = c;
                px[i + 3] = 255;
            }
        }
        gs_texture_t* tex = createRgbaTexture(kValidLutSize, kValidLutSize, px);
        validCache[key] = CachedTex{tex, frameCounter};
        return tex;
    }

    gs_texture_t* ensureWarpLut(const WarpMesh& mesh) {
        if (mesh.cols < 2 || mesh.rows < 2) return nullptr;
        if (mesh.offsets.size() != static_cast<size_t>(mesh.cols) * mesh.rows) return nullptr;
        uint64_t h = 1469598103934665603ull;
        h = hashValue(h, mesh.cols);
        h = hashValue(h, mesh.rows);
        h = hashValue(h, mesh.bezier);
        for (const Point2f& p : mesh.offsets) {
            h = hashValue(h, p.x);
            h = hashValue(h, p.y);
        }
        const std::string key = hashString(h);
        auto it = warpCache.find(key);
        if (it != warpCache.end() && it->second.tex) {
            it->second.stamp = frameCounter;
            return it->second.tex;
        }
        std::vector<float> lut(static_cast<size_t>(kWarpLutSize) * kWarpLutSize * 4);
        for (int y = 0; y < kWarpLutSize; ++y) {
            const float v = static_cast<float>(y) / (kWarpLutSize - 1.0f);
            for (int x = 0; x < kWarpLutSize; ++x) {
                const float u = static_cast<float>(x) / (kWarpLutSize - 1.0f);
                const Point2f off = evaluateWarpOffset(mesh, u, v);
                const size_t i = (static_cast<size_t>(y) * kWarpLutSize + x) * 4;
                lut[i] = off.x;
                lut[i + 1] = off.y;
                lut[i + 2] = 0.0f;
                lut[i + 3] = 1.0f;
            }
        }
        const uint8_t* data = reinterpret_cast<const uint8_t*>(lut.data());
        gs_texture_t* tex =
            gs_texture_create(kWarpLutSize, kWarpLutSize, GS_RGBA32F, 1, &data, 0);
        warpCache[key] = CachedTex{tex, frameCounter};
        return tex;
    }

    void pruneLutCaches() {
        if (frameCounter % 300 != 0) return;
        const uint64_t limit = frameCounter > 900 ? frameCounter - 900 : 0;
        auto prune = [&](std::map<std::string, CachedTex>& cache) {
            for (auto it = cache.begin(); it != cache.end();) {
                if (it->second.stamp < limit) {
                    if (it->second.tex) gs_texture_destroy(it->second.tex);
                    it = cache.erase(it);
                } else {
                    ++it;
                }
            }
        };
        prune(maskCache);
        prune(validCache);
        prune(warpCache);
    }

    void applyPendingLocked() {
        bool sceneChanged = false;
        {
            std::lock_guard<std::mutex> lock(sceneMutex);
            if (pendingScene && pendingScene->serial != appliedSerial) {
                scene = pendingScene;
                appliedSerial = pendingScene->serial;
                sceneChanged = true;
            }
        }
        if (sceneChanged) {
            ++frameCounter;
            syncSourceTextures();
            stageSerial = 0;
            stageReady = false;
            // Drop GPU resources of removed screens; invalidate the rest for the new serial.
            for (auto it = screens.begin(); it != screens.end();) {
                if (!findScreen(it->first)) {
                    destroyScreenCache(it->second);
                    it = screens.erase(it);
                } else {
                    it->second.finalSerial = 0;
                    it->second.delaySerial = 0;
                    ++it;
                }
            }
            pruneLutCaches();
        }
        std::map<std::string, OverlayCpu> moved;
        {
            std::lock_guard<std::mutex> lock(overlayMutex);
            moved.swap(pendingOverlays);
        }
        for (auto& [key, ov] : moved) {
            if (ov.width <= 0 || ov.height <= 0 || ov.rgba.empty()) {
                auto it = overlayTextures.find(key);
                if (it != overlayTextures.end()) {
                    if (it->second.tex) gs_texture_destroy(it->second.tex);
                    overlayTextures.erase(it);
                }
                continue;
            }
            OverlayGpu& g = overlayTextures[key];
            if (g.tex && (g.w != ov.width || g.h != ov.height)) {
                gs_texture_destroy(g.tex);
                g.tex = nullptr;
            }
            if (!g.tex) {
                // Must be GS_DYNAMIC so gs_texture_set_image updates the transform guide
                // every drag/edit instead of staying frozen on the initial frame.
                g.tex = gs_texture_create(static_cast<uint32_t>(ov.width),
                                          static_cast<uint32_t>(ov.height), GS_RGBA, 1, nullptr,
                                          GS_DYNAMIC);
                g.w = ov.width;
                g.h = ov.height;
            }
            if (g.tex) {
                gs_texture_set_image(g.tex, ov.rgba.data(), static_cast<uint32_t>(ov.width * 4),
                                     false);
                g.version = ov.version;
            }
        }
    }

    bool renderLayerPass(gs_texrender_t* src, gs_texrender_t* dst, const LayerDef& layer,
                         gs_texture_t* layerTex, int w, int h) {
        if (!layerTex || !src || !dst) return false;
        const float dx = layer.dest.x * w;
        const float dy = layer.dest.y * h;
        const float dw = layer.dest.w * w;
        const float dh = layer.dest.h * h;
        if (dw <= 0.0f || dh <= 0.0f) return false;
        const float visibleW = std::max(d::kMinVisibleFraction,
                                        1.0f - layer.crop.left - layer.crop.right);
        const float visibleH = std::max(d::kMinVisibleFraction,
                                        1.0f - layer.crop.top - layer.crop.bottom);
        const float opacity = std::clamp(layer.opacity, 0.0f, 1.0f);
        gs_texture_t* baseTex = gs_texrender_get_texture(src);
        if (!baseTex) return false;
        gs_texrender_reset(dst);
        if (!gs_texrender_begin(dst, static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
            return false;
        const matrix4 ortho = orthoFor(static_cast<float>(w), static_cast<float>(h));
        setTex(fxLayer, "base_image", baseTex);
        setTex(fxLayer, "layer_image", layerTex);
        setVec4(fxLayer, "canvas", static_cast<float>(w), static_cast<float>(h), 0.0f, 0.0f);
        setVec4(fxLayer, "dest", dx, dy, dw, dh);
        setVec4(fxLayer, "layer", layer.rotationDeg * kPi / 180.0f, layer.flipH ? 1.0f : 0.0f,
                layer.flipV ? 1.0f : 0.0f, opacity);
        setVec4(fxLayer, "crop", layer.crop.left, layer.crop.top, visibleW, visibleH);
        setInt(fxLayer, "blend_mode", static_cast<int>(layer.blend));
        drawFullscreen(fxLayer, dummyTex, w, h, ortho, false);
        gs_texrender_end(dst);
        return true;
    }

    const LayerDef* findStageLayer(uint64_t layerId) const {
        if (!scene || layerId == 0) return nullptr;
        const StageDef* active = activeStage(scene->project);
        if (active) {
            for (const LayerDef& layer : active->layers)
                if (layer.id == layerId) return &layer;
        }
        for (const StageDef& stage : scene->project.stages) {
            for (const LayerDef& layer : stage.layers)
                if (layer.id == layerId) return &layer;
        }
        return nullptr;
    }

    gs_texture_t* renderLayerRaster(uint64_t layerId, int w, int h) {
        if (w <= 0 || h <= 0) return nullptr;
        if (!layerA || !layerB || layerW != w || layerH != h) {
            destroyTexrender(layerA);
            destroyTexrender(layerB);
            layerA = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            layerB = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            layerW = w;
            layerH = h;
        }
        renderInit(layerA, w, h, nullptr, 0.0f, 0.0f, 0.0f, 1.0f);
        const LayerDef* layer = findStageLayer(layerId);
        if (layer && layer->visible && layer->opacity > 0.0f) {
            auto it = sourceTextures.find(layer->sourceId);
            if (it != sourceTextures.end() && it->second.tex) {
                if (renderLayerPass(layerA, layerB, *layer, it->second.tex, w, h))
                    std::swap(layerA, layerB);
            }
        }
        return gs_texrender_get_texture(layerA);
    }

    void renderStageIfNeeded() {
        if (!scene) return;
        if (stageSerial == appliedSerial) return;
        stageSerial = appliedSerial;
        stageReady = false;
        const StageDef* stage = activeStage(scene->project);
        if (!stage) {
            stats = CompositeStats{};
            std::lock_guard<std::mutex> lock(statsMutex);
            statsSnapshot = stats;
            return;
        }
        const int w = std::clamp(stage->canvasWidth, d::kMinCanvasSize, d::kMaxCanvasSize);
        const int h = std::clamp(stage->canvasHeight, d::kMinCanvasSize, d::kMaxCanvasSize);
        if (!stageA || !stageB || stageW != w || stageH != h) {
            destroyTexrender(stageA);
            destroyTexrender(stageB);
            stageA = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            stageB = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            stageW = w;
            stageH = h;
        }
        if (!stageA || !stageB) return;
        gs_texture_t* baseTex = nullptr;
        if (scene->project.useTestCard) {
            baseTex = ensureTestCard(w, h);
        } else if (scene->project.useRonaDefault && baseTexture.tex) {
            baseTex = baseTexture.tex;
        }
        const Rgba bg = stage->background;
        renderInit(stageA, w, h, baseTex, bg.r / 255.0f, bg.g / 255.0f, bg.b / 255.0f,
                   bg.a / 255.0f);
        std::vector<const LayerDef*> ordered;
        ordered.reserve(stage->layers.size());
        for (const LayerDef& layer : stage->layers) ordered.push_back(&layer);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const LayerDef* a, const LayerDef* b) { return a->zOrder < b->zOrder; });
        stats = CompositeStats{};
        std::set<uint64_t> used;
        for (const LayerDef* layer : ordered) {
            if (!layer->visible || layer->opacity <= 0.0f) continue;
            auto it = sourceTextures.find(layer->sourceId);
            if (it == sourceTextures.end() || !it->second.tex) continue;
            used.insert(layer->sourceId);
            ++stats.layersDrawn;
            ++stats.instances;
            if (renderLayerPass(stageA, stageB, *layer, it->second.tex, w, h))
                std::swap(stageA, stageB);
        }
        stats.uniqueSources = static_cast<int>(used.size());
        {
            std::lock_guard<std::mutex> lock(statsMutex);
            statsSnapshot = stats;
        }
        stageReady = true;
    }

    const ScreenDef* findScreen(uint64_t screenId) const {
        if (!scene) return nullptr;
        for (const ScreenDef& screen : scene->project.displays)
            if (screen.id == screenId) return &screen;
        return nullptr;
    }

    TestPatternMode screenMode(uint64_t screenId) const {
        if (!scene) return TestPatternMode::None;
        auto it = scene->screenModes.find(screenId);
        return it == scene->screenModes.end() ? TestPatternMode::None : it->second;
    }

    void renderSlicePass(gs_texrender_t* src, gs_texrender_t* dst, const SliceDef& slice,
                         const ScreenDef& screen, const StageProject& project, int ow, int oh,
                         TestPatternMode mode, gs_texture_t* stageTex, gs_texture_t* patternT,
                         const SoftEdgeMap& autoEdges) {
        const bool masked = mode == TestPatternMode::Masked;
        gs_texture_t* baseTex = gs_texrender_get_texture(src);
        if (!baseTex) return;

        float blendWidths[4] = {slice.output.blend.left, slice.output.blend.right,
                                slice.output.blend.top, slice.output.blend.bottom};
        if (slice.output.blend.autoOverlap) {
            const auto it = autoEdges.find(slice.id);
            if (it != autoEdges.end()) {
                blendWidths[0] = it->second.left;
                blendWidths[1] = it->second.right;
                blendWidths[2] = it->second.top;
                blendWidths[3] = it->second.bottom;
            } else {
                blendWidths[0] = blendWidths[1] = blendWidths[2] = blendWidths[3] = 0.0f;
            }
        }

        gs_texture_t* sourceTex = patternT ? patternT : stageTex;
        if (!patternT && !masked && slice.input.useStageLayer &&
            slice.input.stageLayerId != 0 && stageReady) {
            if (gs_texture_t* layerTex =
                    renderLayerRaster(slice.input.stageLayerId, stageW, stageH))
                sourceTex = layerTex;
        }
        if (!masked && !sourceTex) return;

        const auto perspFwd = computeHomographyForQuad(slice.output.perspective);
        const auto perspH = invertHomography3x3(perspFwd);

        int inputType = 0;
        float inRect[4] = {slice.input.region.x, slice.input.region.y, slice.input.region.w,
                           slice.input.region.h};
        float inRot = slice.input.rotationDeg * kPi / 180.0f;
        std::array<float, 9> inH{1, 0, 0, 0, 1, 0, 0, 0, 1};
        gs_texture_t* validTex = nullptr;
        if (slice.input.mode == RegionMode::Polygon && slice.input.polygon.size() >= 3) {
            if (slice.input.polygon.size() == 4) {
                inputType = 1;
                const std::array<Point2f, 4> quad{slice.input.polygon[0], slice.input.polygon[1],
                                                  slice.input.polygon[2], slice.input.polygon[3]};
                inH = computeHomographyForQuad(quad);
            } else {
                inputType = 2;
                float minX = slice.input.polygon[0].x, maxX = slice.input.polygon[0].x;
                float minY = slice.input.polygon[0].y, maxY = slice.input.polygon[0].y;
                for (const Point2f& p : slice.input.polygon) {
                    minX = std::min(minX, p.x);
                    maxX = std::max(maxX, p.x);
                    minY = std::min(minY, p.y);
                    maxY = std::max(maxY, p.y);
                }
                inRect[0] = minX;
                inRect[1] = minY;
                inRect[2] = maxX - minX;
                inRect[3] = maxY - minY;
                validTex = ensureValidMap(slice.input.polygon);
            }
        }

        gs_texture_t* inMaskTex = ensureInputMask(slice.input.mask);
        gs_texture_t* outMaskTex = ensureOutputMasks(slice.output.masks);
        gs_texture_t* warpTex = ensureWarpLut(slice.output.mesh);

        gs_texrender_reset(dst);
        if (!gs_texrender_begin(dst, static_cast<uint32_t>(ow), static_cast<uint32_t>(oh))) return;
        const matrix4 ortho = orthoFor(static_cast<float>(ow), static_cast<float>(oh));
        setTex(fxSlice, "base_image", baseTex);
        setTex(fxSlice, "source_image", sourceTex ? sourceTex : dummyTex);
        setTex(fxSlice, "in_mask_image", inMaskTex ? inMaskTex : dummyTex);
        setTex(fxSlice, "out_mask_image", outMaskTex ? outMaskTex : dummyTex);
        setTex(fxSlice, "warp_image", warpTex ? warpTex : dummyTex);
        setTex(fxSlice, "valid_image", validTex ? validTex : dummyTex);
        setVec4(fxSlice, "out_xform", slice.output.x, slice.output.y, slice.output.scaleX,
                slice.output.scaleY);
        setFloat(fxSlice, "out_rot", slice.output.rotationDeg * kPi / 180.0f);
        setVec4(fxSlice, "persp0", perspH[0], perspH[1], perspH[2], 0.0f);
        setVec4(fxSlice, "persp1", perspH[3], perspH[4], perspH[5], 0.0f);
        setVec4(fxSlice, "persp2", perspH[6], perspH[7], perspH[8], 0.0f);
        setVec4(fxSlice, "in_rect", inRect[0], inRect[1], inRect[2], inRect[3]);
        setFloat(fxSlice, "in_rot", inRot);
        setVec4(fxSlice, "in_h0", inH[0], inH[1], inH[2], 0.0f);
        setVec4(fxSlice, "in_h1", inH[3], inH[4], inH[5], 0.0f);
        setVec4(fxSlice, "in_h2", inH[6], inH[7], inH[8], 0.0f);
        setVec4(fxSlice, "edge_blend", blendWidths[0], blendWidths[1], blendWidths[2],
                blendWidths[3]);
        setVec4(fxSlice, "edge_params", slice.output.blend.gamma, slice.output.blend.power,
                slice.output.blend.luminance, 0.0f);
        setVec4(fxSlice, "color_a", slice.output.color.brightness, slice.output.color.contrast,
                slice.output.color.r, slice.output.color.g);
        setVec4(fxSlice, "color_b", slice.output.color.b, 0.0f, 0.0f, 0.0f);
        setVec4(fxSlice, "warp_info", static_cast<float>(kWarpLutSize),
                static_cast<float>(kWarpLutSize), 0.0f, 0.0f);
        setInt(fxSlice, "input_type", inputType);
        setInt(fxSlice, "masked_mode", masked ? 1 : 0);
        setInt(fxSlice, "flip_h", slice.output.flipH ? 1 : 0);
        setInt(fxSlice, "flip_v", slice.output.flipV ? 1 : 0);
        setInt(fxSlice, "is_key", slice.output.isKey ? 1 : 0);
        setInt(fxSlice, "black_bg", slice.output.blackBg ? 1 : 0);
        setInt(fxSlice, "has_in_mask", inMaskTex ? 1 : 0);
        setInt(fxSlice, "has_out_mask", outMaskTex ? 1 : 0);
        setInt(fxSlice, "has_warp", warpTex ? 1 : 0);
        setInt(fxSlice, "has_valid_map", validTex ? 1 : 0);
        drawFullscreen(fxSlice, dummyTex, ow, oh, ortho, false);
        gs_texrender_end(dst);
        (void)screen;
    }

    void renderScreenTexture(gs_texrender_t* target, const StageProject& project,
                             const ScreenDef& screen, int ow, int oh, TestPatternMode mode) {
        if (mode == TestPatternMode::Muted) {
            renderFinalize(target, nullptr, ow, oh, screen.adjustments, 1);
            return;
        }
        if (mode == TestPatternMode::White) {
            renderFinalize(target, nullptr, ow, oh, screen.adjustments, 2);
            return;
        }
        const bool masked = mode == TestPatternMode::Masked;
        const bool pattern = mode == TestPatternMode::Pattern;
        gs_texture_t* stageTex = stageReady ? gs_texrender_get_texture(stageA) : nullptr;
        if (!stageTex && !masked && !pattern) {
            renderFinalize(target, nullptr, ow, oh, screen.adjustments, 1);
            return;
        }
        if (!workA || !workB) {
            workA = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            workB = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        }
        if (!workA || !workB) {
            renderFinalize(target, nullptr, ow, oh, screen.adjustments, 1);
            return;
        }
        renderInit(workA, ow, oh, nullptr, 0.0f, 0.0f, 0.0f, 1.0f);

        gs_texture_t* patternT = nullptr;
        if (pattern) {
            int pw = stageReady ? stageW : 0;
            int ph = stageReady ? stageH : 0;
            if (pw <= 0 || ph <= 0) {
                if (const StageDef* stage = activeStage(project)) {
                    pw = std::clamp(stage->canvasWidth, d::kMinCanvasSize, d::kMaxCanvasSize);
                    ph = std::clamp(stage->canvasHeight, d::kMinCanvasSize, d::kMaxCanvasSize);
                } else {
                    pw = ow;
                    ph = oh;
                }
            }
            patternT = ensurePattern(pw, ph);
        }

        bool anySolo = false;
        for (const SliceDef& slice : project.slices) {
            if (slice.screenId == screen.id && slice.enabled && !slice.input.bypass &&
                slice.input.solo) {
                anySolo = true;
                break;
            }
        }
        std::vector<const SliceDef*> slices;
        for (const SliceDef& slice : project.slices) {
            if (slice.screenId != screen.id || !slice.enabled) continue;
            if (slice.input.bypass) continue;
            if (anySolo && !slice.input.solo) continue;
            slices.push_back(&slice);
        }
        std::stable_sort(slices.begin(), slices.end(),
                         [](const SliceDef* a, const SliceDef* b) { return a->zOrder < b->zOrder; });
        const SoftEdgeMap autoEdges = computeSoftEdgeWidths(project);
        for (const SliceDef* slice : slices) {
            renderSlicePass(workA, workB, *slice, screen, project, ow, oh, mode, stageTex,
                            patternT, autoEdges);
            std::swap(workA, workB);
        }
        renderFinalize(target, gs_texrender_get_texture(workA), ow, oh, screen.adjustments, 0);
    }

    gs_texture_t* ensureScreenTexture(uint64_t screenId, bool forOutput, int& outW, int& outH) {
        outW = 0;
        outH = 0;
        const ScreenDef* screen = findScreen(screenId);
        if (!screen || !scene) return nullptr;
        const int ow = std::clamp(screen->width, d::kMinCanvasSize, d::kMaxScreenDim);
        const int oh = std::clamp(screen->height, d::kMinCanvasSize, d::kMaxScreenDim);
        ScreenCache& cache = screens[screenId];
        if (cache.w != ow || cache.h != oh) {
            destroyScreenCache(cache);
            cache.w = ow;
            cache.h = oh;
        }
        const TestPatternMode mode = screenMode(screenId);
        const uint64_t nowMs = steadyNowMs();
        if (forOutput && screen->delayMs > 0) {
            const uint64_t delay = static_cast<uint64_t>(std::max(0, screen->delayMs));
            // Sample delayed frames at ~10 fps (CPU output cadence) or faster for short
            // delays. 24 queued GPU targets then cover at least 2.4x the delay instead of
            // overflowing at 60 fps and starving the output.
            const uint64_t stepMs = std::max<uint64_t>(16, delay / 10);
            if (cache.delaySerial != appliedSerial &&
                (cache.lastDelayPushMs == 0 || nowMs >= cache.lastDelayPushMs + stepMs)) {
                gs_texrender_t* tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
                if (tr) {
                    renderScreenTexture(tr, scene->project, *screen, ow, oh, mode);
                    cache.delayed.push_back(ScreenDelayEntry{nowMs, tr});
                }
                cache.delaySerial = appliedSerial;
                cache.lastDelayPushMs = nowMs;
                const uint64_t cutoff = nowMs > delay ? nowMs - delay : 0;
                while (cache.delayed.size() >= 2 && cache.delayed[1].timeMs <= cutoff) {
                    destroyTexrender(cache.delayed.front().tr);
                    cache.delayed.pop_front();
                }
                while (cache.delayed.size() > 24) {
                    destroyTexrender(cache.delayed.front().tr);
                    cache.delayed.pop_front();
                }
            }
            const uint64_t cutoff = nowMs > delay ? nowMs - delay : 0;
            if (!cache.delayed.empty() && cache.delayed.front().timeMs <= cutoff) {
                outW = ow;
                outH = oh;
                return gs_texrender_get_texture(cache.delayed.front().tr);
            }
            return nullptr;
        }
        if (screen->delayMs <= 0 && !cache.delayed.empty()) {
            // Delay removed: release queued GPU targets before using the steady target.
            for (ScreenDelayEntry& entry : cache.delayed) destroyTexrender(entry.tr);
            cache.delayed.clear();
            cache.lastDelayPushMs = 0;
        }
        if (cache.finalSerial != appliedSerial || !cache.finalTr) {
            if (!cache.finalTr) cache.finalTr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            if (!cache.finalTr) return nullptr;
            renderScreenTexture(cache.finalTr, scene->project, *screen, ow, oh, mode);
            cache.finalSerial = appliedSerial;
        }
        outW = ow;
        outH = oh;
        return gs_texrender_get_texture(cache.finalTr);
    }

    void drawTextureToView(gs_texture_t* tex, int viewW, int viewH, float destX, float destY,
                           float destW, float destH, bool blend) {
        if (!tex || destW <= 0.0f || destH <= 0.0f) return;
        const matrix4 ortho = orthoFor(static_cast<float>(viewW), static_cast<float>(viewH));
        setMatrix(fxBlit, "ViewProj", ortho);
        setTex(fxBlit, "image", tex);
        setFloat(fxBlit, "opacity", 1.0f);
        gs_matrix_push();
        gs_matrix_identity();
        gs_matrix_translate3f(destX, destY, 0.0f);
        gs_blend_state_push();
        gs_enable_blending(blend);
        if (blend) gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
        while (gs_effect_loop(fxBlit, "Draw"))
            gs_draw_sprite(tex, 0,
                           static_cast<uint32_t>(std::max<long>(1, std::lround(destW))),
                           static_cast<uint32_t>(std::max<long>(1, std::lround(destH))));
        gs_blend_state_pop();
        gs_matrix_pop();
    }

    void updateFpsLocked() {
        // Count presented display callbacks (draw FPS), independent of scene revisions.
        ++fpsFrames;
        const uint64_t now = steadyNowMs();
        if (fpsWindowStart == 0) fpsWindowStart = now;
        if (now > fpsWindowStart && now - fpsWindowStart >= 1000) {
            fps.store(static_cast<double>(fpsFrames) * 1000.0 /
                      static_cast<double>(now - fpsWindowStart));
            fpsFrames = 0;
            fpsWindowStart = now;
        }
    }

    void drawViewLocked(const std::string& overlayKey, StageGpuView view, uint64_t screenId,
                        int viewW, int viewH, float insetPx) {
        if (!ensureEffects()) return;
        applyPendingLocked();
        if (!scene) return;
        renderStageIfNeeded();
        updateFpsLocked();

        if (view == StageGpuView::ScreenOverview) {
            std::vector<StageGpuScreenRect> rects;
            {
                std::lock_guard<std::mutex> lock(overlayMutex);
                auto it = viewScreenRects.find(overlayKey);
                if (it != viewScreenRects.end()) rects = it->second;
            }
            for (const StageGpuScreenRect& r : rects) {
                if (r.w <= 0.0f || r.h <= 0.0f) continue;
                int sw = 0;
                int sh = 0;
                gs_texture_t* screenTex = ensureScreenTexture(r.screenId, false, sw, sh);
                if (!screenTex || sw <= 0 || sh <= 0) continue;
                drawTextureToView(screenTex, viewW, viewH, r.x * static_cast<float>(viewW),
                                  r.y * static_cast<float>(viewH),
                                  r.w * static_cast<float>(viewW),
                                  r.h * static_cast<float>(viewH), false);
            }
            auto ovIt = overlayTextures.find(overlayKey);
            if (ovIt != overlayTextures.end() && ovIt->second.tex) {
                drawTextureToView(ovIt->second.tex, viewW, viewH, 0.0f, 0.0f,
                                  static_cast<float>(viewW), static_cast<float>(viewH), true);
            }
            return;
        }

        gs_texture_t* tex = nullptr;
        int texW = 0;
        int texH = 0;
        bool drawScene = true;
        if (view == StageGpuView::Stage) {
            if (stageReady) {
                tex = gs_texrender_get_texture(stageA);
                texW = stageW;
                texH = stageH;
            }
        } else if (view == StageGpuView::ScreenPreview) {
            if (screenId != 0) {
                tex = ensureScreenTexture(screenId, false, texW, texH);
            }
            if (!tex) drawScene = false;
        } else {
            const ScreenDef* screen = findScreen(screenId);
            if (!screen || !screen->enabled) {
                drawScene = false;
            } else {
                tex = ensureScreenTexture(screenId, true, texW, texH);
                if (!tex) drawScene = false;
            }
        }
        if (drawScene && tex && texW > 0 && texH > 0) {
            float destX = 0.0f, destY = 0.0f, destW = static_cast<float>(viewW),
                  destH = static_cast<float>(viewH);
            if (view != StageGpuView::ScreenOutput) {
                RectF customDest{};
                bool hasCustom = false;
                {
                    std::lock_guard<std::mutex> lock(overlayMutex);
                    auto it = customViewDests.find(overlayKey);
                    if (it != customViewDests.end() && it->second.w > 0.0f &&
                        it->second.h > 0.0f) {
                        customDest = it->second;
                        hasCustom = true;
                    }
                }
                if (hasCustom) {
                    destX = customDest.x * static_cast<float>(viewW);
                    destY = customDest.y * static_cast<float>(viewH);
                    destW = customDest.w * static_cast<float>(viewW);
                    destH = customDest.h * static_cast<float>(viewH);
                } else {
                    const float availX = insetPx;
                    const float availY = insetPx;
                    const float availW = std::max(1.0f, viewW - 2.0f * insetPx);
                    const float availH = std::max(1.0f, viewH - 2.0f * insetPx);
                    const float aspect = static_cast<float>(texW) / static_cast<float>(texH);
                    destW = availW;
                    destH = destW / aspect;
                    if (destH > availH) {
                        destH = availH;
                        destW = destH * aspect;
                    }
                    destX = availX + (availW - destW) * 0.5f;
                    destY = availY + (availH - destH) * 0.5f;
                }
            }
            drawTextureToView(tex, viewW, viewH, destX, destY, destW, destH, false);
        }
        auto ovIt = overlayTextures.find(overlayKey);
        if (ovIt != overlayTextures.end() && ovIt->second.tex) {
            drawTextureToView(ovIt->second.tex, viewW, viewH, 0.0f, 0.0f,
                              static_cast<float>(viewW), static_cast<float>(viewH), true);
        }
    }
#endif // RONA_HAVE_OBS
};

StageGpuRenderer::StageGpuRenderer() : impl_(std::make_unique<Impl>()) {}

StageGpuRenderer::~StageGpuRenderer() {
#if defined(RONA_HAVE_OBS)
    if (impl_->active.load() && StageGpuHost::running()) {
        obs_enter_graphics();
        {
            std::lock_guard<std::mutex> lock(impl_->gpuMutex);
            impl_->destroyAllGpu();
        }
        obs_leave_graphics();
    }
#endif
}

bool StageGpuRenderer::start(std::string* error) {
    if (const char* env = std::getenv("RONA_STAGE_GPU")) {
        std::string flag(env);
        std::transform(flag.begin(), flag.end(), flag.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (flag == "0" || flag == "false" || flag == "off" || flag == "disabled") {
            if (error) *error = "disabled by RONA_STAGE_GPU=0";
            impl_->active.store(false);
            return false;
        }
    }
    std::string localError;
    if (!StageGpuHost::ensureStarted(&localError)) {
        if (error) *error = localError;
        impl_->active.store(false);
        return false;
    }
    impl_->active.store(true);
    return true;
}

bool StageGpuRenderer::available() const { return impl_->active.load(); }

void StageGpuRenderer::setScene(StageProject project,
                                std::map<uint64_t, std::shared_ptr<const Image>> sourceFrames,
                                std::shared_ptr<const Image> baseFrame,
                                std::map<uint64_t, TestPatternMode> screenModes) {
#if defined(RONA_HAVE_OBS)
    auto scene = std::make_shared<SceneData>();
    scene->project = std::move(project);
    scene->frames = std::move(sourceFrames);
    scene->base = std::move(baseFrame);
    scene->screenModes = std::move(screenModes);
    std::lock_guard<std::mutex> lock(impl_->sceneMutex);
    scene->serial = ++impl_->nextSerial;
    impl_->pendingScene = std::move(scene);
#else
    (void)project;
    (void)sourceFrames;
    (void)baseFrame;
    (void)screenModes;
#endif
}

void StageGpuRenderer::setOverlay(const std::string& key, int width, int height,
                                  uint64_t version, std::vector<uint8_t> rgba) {
#if defined(RONA_HAVE_OBS)
    OverlayCpu ov;
    ov.width = width;
    ov.height = height;
    ov.version = version;
    ov.rgba = std::move(rgba);
    std::lock_guard<std::mutex> lock(impl_->overlayMutex);
    impl_->pendingOverlays[key] = std::move(ov);
#else
    (void)key;
    (void)width;
    (void)height;
    (void)version;
    (void)rgba;
#endif
}

void StageGpuRenderer::clearOverlay(const std::string& key) {
#if defined(RONA_HAVE_OBS)
    std::lock_guard<std::mutex> lock(impl_->overlayMutex);
    impl_->pendingOverlays[key] = OverlayCpu{};
#else
    (void)key;
#endif
}

void StageGpuRenderer::setViewCustomDest(const std::string& key, float normX, float normY,
                                         float normW, float normH) {
    std::lock_guard<std::mutex> lock(impl_->overlayMutex);
    if (normW > 0.0f && normH > 0.0f) {
        impl_->customViewDests[key] = RectF{normX, normY, normW, normH};
    } else {
        impl_->customViewDests.erase(key);
    }
}

void StageGpuRenderer::setViewScreenRects(const std::string& key,
                                          const std::vector<StageGpuScreenRect>& rects) {
    std::lock_guard<std::mutex> lock(impl_->overlayMutex);
    if (rects.empty()) {
        impl_->viewScreenRects.erase(key);
    } else {
        impl_->viewScreenRects[key] = rects;
    }
}

void StageGpuRenderer::drawView(const std::string& overlayKey, StageGpuView view,
                                uint64_t screenId, int viewW, int viewH, float insetPx) {
#if defined(RONA_HAVE_OBS)
    if (!impl_->active.load() || !StageGpuHost::running()) return;
    if (viewW <= 0 || viewH <= 0) return;
    std::lock_guard<std::mutex> lock(impl_->gpuMutex);
    impl_->drawViewLocked(overlayKey, view, screenId, viewW, viewH, insetPx);
#else
    (void)overlayKey;
    (void)view;
    (void)screenId;
    (void)viewW;
    (void)viewH;
    (void)insetPx;
#endif
}

double StageGpuRenderer::measuredFps() const { return impl_->fps.load(); }

CompositeStats StageGpuRenderer::stats() const {
    std::lock_guard<std::mutex> lock(impl_->statsMutex);
    return impl_->statsSnapshot;
}

bool StageGpuRenderer::readScreenImage(uint64_t screenId, Image& out) {
#if defined(RONA_HAVE_OBS)
    if (!impl_->active.load() || !StageGpuHost::running()) return false;
    obs_enter_graphics();
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(impl_->gpuMutex);
        if (impl_->ensureEffects()) {
            impl_->applyPendingLocked();
            impl_->renderStageIfNeeded();
            int w = 0;
            int h = 0;
            gs_texture_t* tex = impl_->ensureScreenTexture(screenId, false, w, h);
            if (tex && w > 0 && h > 0) {
                gs_stagesurf_t* surf =
                    gs_stagesurface_create(static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                                           GS_RGBA);
                if (surf) {
                    gs_stage_texture(surf, tex);
                    uint8_t* data = nullptr;
                    uint32_t linesize = 0;
                    if (gs_stagesurface_map(surf, &data, &linesize) && data) {
                        out.allocate(w, h);
                        for (int y = 0; y < h; ++y) {
                            std::memcpy(out.rgba.data() + static_cast<size_t>(y) * w * 4,
                                        data + static_cast<size_t>(y) * linesize,
                                        static_cast<size_t>(w) * 4);
                        }
                        gs_stagesurface_unmap(surf);
                        ok = true;
                    }
                    gs_stagesurface_destroy(surf);
                }
            }
        }
    }
    obs_leave_graphics();
    return ok;
#else
    (void)screenId;
    (void)out;
    return false;
#endif
}

} // namespace rona::stage
