#include "extensions/effect/effect_filter.h"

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
#include <graphics/vec3.h>
#include <util/platform.h>

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QSvgRenderer>

#include "extensions/effect/effect_catalog.h"

namespace rona::render {
namespace {

constexpr const char* kEffectId = "rona_fx";
constexpr const char* kEffectName = "Rona FX";

/// Runs a custom shader pass with raw sRGB-encoded values: the shared effects sample and
/// write plain 8-bit textures without sRGB views, so the hardware framebuffer sRGB encode
/// must be off. On Metal the main composition can be drawn during an OBS display pass where
/// sRGB encoding is enabled; leaving it on brightened every effected clip twice (washed-out
/// white video). Restores the caller's state on every exit path.
struct RawColorPass {
    bool previous = false;
    RawColorPass() : previous(gs_framebuffer_srgb_enabled()) {
        gs_enable_framebuffer_srgb(false);
    }
    ~RawColorPass() { gs_enable_framebuffer_srgb(previous); }
    RawColorPass(const RawColorPass&) = delete;
    RawColorPass& operator=(const RawColorPass&) = delete;
};

/// One shared fragment shader; `fx_kind` selects the branch. A single effect avoids
/// recompiling shaders when the chain changes, and every kind has its own uniform branch.
// Split into chunks: MSVC limits a single string literal to 16 KB.
constexpr const char* kEffectSourceA = R"(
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
uniform texture2d mask_tex;
uniform int mask_mode;
uniform float mask_aspect;
// 1 when the result feeds OBS's premultiplied-alpha scene compositor (source filters),
// 0 for the post-transform effect chain (its output is straight RGBA).
uniform int premultiply_output;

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

float3 rgb2ycbcr(float3 c)
{
    float y = dot(c, float3(0.299, 0.587, 0.114));
    return float3(y, (c.b - y) * 0.564, (c.r - y) * 0.713);
}

float2 mirrorRepeatUv(float2 q)
{
    float2 t = q * 0.5;
    t = t - floor(t);
    return 1.0 - abs(t * 2.0 - 1.0);
}

void addKeySample(float2 p, inout float3 acc, inout float weight)
{
    float4 s = image.Sample(textureSampler, p);
    acc += s.rgb * s.a;
    weight += s.a;
}

)";

constexpr const char* kEffectSourceB = R"(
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
        float angle = (p3 * 0.017453292519943295);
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
        float ang = (p5 * 0.017453292519943295);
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
        float ang = (p5 * 0.017453292519943295);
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
    )";

constexpr const char* kEffectSourceC = R"(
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
    } else if (fx_kind == 9) {
        // Remove Background: chroma key (manual hue) or border-sampled backdrop key with a
        // soft matte, optional dark cut and spill suppression. Output alpha is transparent on
        // keyed pixels so lower layers / the composition background show through.
        // p0=hue, p1=tolerance, p2=softness, p3=spill, p4=auto, p5=shadow cut
        float3 keyColor;
        if (p4 >= 0.5) {
            // Average opaque border samples so a centred subject does not bias the backdrop
            // colour. Transformed clips may not cover the canvas border: then fall back to a
            // 3x3 grid of opaque pixels inside the transformed image.
            float3 acc = float3(0.0, 0.0, 0.0);
            float weight = 0.0;
            addKeySample(float2(0.02, 0.02), acc, weight);
            addKeySample(float2(0.98, 0.02), acc, weight);
            addKeySample(float2(0.02, 0.98), acc, weight);
            addKeySample(float2(0.98, 0.98), acc, weight);
            addKeySample(float2(0.50, 0.02), acc, weight);
            addKeySample(float2(0.50, 0.98), acc, weight);
            addKeySample(float2(0.02, 0.50), acc, weight);
            addKeySample(float2(0.98, 0.50), acc, weight);
            if (weight < 0.5) {
                for (int gy = 1; gy <= 3; ++gy)
                    for (int gx = 1; gx <= 3; ++gx)
                        addKeySample(float2(float(gx) * 0.25, float(gy) * 0.25), acc, weight);
            }
            keyColor = weight > 1.0e-4 ? acc / weight : float3(0.0, 0.0, 0.0);
        } else {
            keyColor = hsv2rgb(float3(frac(p0 / 360.0), 1.0, 1.0));
        }
        float3 sycc = rgb2ycbcr(src.rgb);
        float3 kycc = rgb2ycbcr(keyColor);
        float keyMag = max(length(kycc.yz), 1.0e-4);
        float srcMag = length(sycc.yz);
        float dist;
        if (p4 >= 0.5) {
            // Backdrop auto mode: straight colour distance from the sampled border colour.
            dist = length(src.rgb - keyColor) * 0.85;
        } else {
            // Chroma mode: hue-angle mismatch plus saturation deficit, independent of
            // brightness so shadows/highlights on a green screen still key evenly.
            float dirDot = dot(sycc.yz, kycc.yz) / max(srcMag * keyMag, 1.0e-5);
            float hueDist = acos(clamp(dirDot, -1.0, 1.0)) / 3.14159265;
            float strength = saturate(srcMag / max(keyMag * 0.45, 0.02));
            float satDeficit = 1.0 - strength;
            dist = sqrt(hueDist * hueDist + satDeficit * satDeficit);
        }
        float tol = clamp(p1, 0.01, 1.0);
        float soft = clamp(p2, 0.0, 0.5) + 1.0e-4;
        float alpha = smoothstep(tol - soft, tol + soft, dist);
        float luma = dot(src.rgb, float3(0.299, 0.587, 0.114));
        if (p5 > 0.001) {
            float shadowSoft = max(0.015, soft * 0.75);
            alpha *= smoothstep(p5 - shadowSoft, p5 + shadowSoft, luma);
        }
        float keyness = saturate(1.0 - dist / max(tol + soft, 0.001));
        float despill = saturate(p3) * keyness;
        float3 clean = lerp(src.rgb, float3(luma, luma, luma), despill);
        dst = float4(clean, src.a * alpha);
    )";

constexpr const char* kEffectSourceD = R"(
} else if (fx_kind == 10) {
        // Mask: procedural shape (none / circle / rectangle / linear wipe), optionally
        // multiplied with an SVG/image mask file (alpha or luma), then optional invert.
        // Everything outside the mask becomes transparent so lower layers show through.
        // p0=shape (0 none, 1 circle, 2 rectangle, 3 linear), p1=x%, p2=y%, p3=size%,
        // p4=aspect ratio, p5=feather%, p6=angle deg (linear), p7=invert
        float cw = 1.0 / max(texel.x, 1.0e-6);
        float ch = 1.0 / max(texel.y, 1.0e-6);
        float aspect = cw / max(ch, 1.0e-6);
        float2 px = float2(uv.x * cw, uv.y * ch);
        float2 center = float2(cw * (0.5 + p1 * 0.005), ch * (0.5 + p2 * 0.005));
        float sizeNorm = clamp(p3 * 0.01, 0.0, 2.0);
        float ratio = clamp(p4, 0.1, 4.0);
        float rt = sqrt(ratio);
        float feather = clamp(p5 * 0.01, 0.0, 1.0);
        float m = 1.0;
        if (p0 > 0.5 && p0 < 1.5) {
            // Circle (ellipse when Aspect Ratio is not 1): diameter is Size of the
            // canvas' shorter side; the ratio stretches X and shrinks Y around 1.
            float r = 0.5 * min(cw, ch) * sizeNorm;
            if (r <= 1.0e-4) {
                m = 0.0;
            } else {
                float2 d = float2((px.x - center.x) / (r * rt),
                                  (px.y - center.y) / (r / rt));
                float dd = 1.0 - length(d);
                if (feather <= 0.001) {
                    m = dd >= 0.0 ? 1.0 : 0.0;
                } else {
                    float t = saturate(dd / feather);
                    m = t * t * (3.0 - 2.0 * t);
                }
            }
        } else if (p0 >= 1.5 && p0 < 2.5) {
            // Rectangle: Size 100% at ratio 1 covers the whole canvas.
            float hw = 0.5 * cw * sizeNorm * rt;
            float hh = 0.5 * ch * sizeNorm / rt;
            if (hw <= 1.0e-4 || hh <= 1.0e-4) {
                m = 0.0;
            } else {
                float2 d = float2(abs(px.x - center.x) / hw, abs(px.y - center.y) / hh);
                float dd = 1.0 - max(d.x, d.y);
                if (feather <= 0.001) {
                    m = dd >= 0.0 ? 1.0 : 0.0;
                } else {
                    float t = saturate(dd / feather);
                    m = t * t * (3.0 - 2.0 * t);
                }
            }
        } else if (p0 >= 2.5 && p0 < 3.5) {
            // Linear wipe: gradient along Angle through the mask centre; Feather sets
            // how wide the soft transition band is (Size scales that band).
            float ang = (p6 * 0.017453292519943295);
            float2 dir = float2(cos(ang), sin(ang));
            float maxDim = max(cw, ch);
            float band = 0.5 * maxDim * sizeNorm * feather;
            float proj = (px.x - center.x) * dir.x + (px.y - center.y) * dir.y;
            if (sizeNorm <= 1.0e-4) {
                m = 0.0;
            } else if (band <= 1.0e-4) {
                m = proj >= 0.0 ? 1.0 : 0.0;
            } else {
                float t = saturate(0.5 + proj / (2.0 * band));
                m = t * t * (3.0 - 2.0 * t);
            }
        }
        if (mask_mode != 0) {
            // Contain the mask image in the canvas, centred, keeping its aspect ratio.
            float cu = 1.0;
            float cv = 1.0;
            if (mask_aspect <= aspect)
                cu = mask_aspect / max(aspect, 1.0e-6);
            else
                cv = aspect / max(mask_aspect, 1.0e-6);
            float2 muv = (uv - float2(0.5, 0.5)) / float2(cu, cv) + float2(0.5, 0.5);
            float tm = 0.0;
            if (muv.x >= 0.0 && muv.x <= 1.0 && muv.y >= 0.0 && muv.y <= 1.0) {
                float4 ms = mask_tex.Sample(textureSampler, muv);
                tm = (mask_mode == 1) ? ms.a
                                      : dot(ms.rgb, float3(0.299, 0.587, 0.114));
            }
            m *= tm;
        }
        if (p7 >= 0.5) m = 1.0 - m;
        dst = float4(src.rgb, src.a * saturate(m));
    } else if (fx_kind == 11) {
        // Drop Shadow (source-filter path used when the effect runs before Transform).
        // Single-pass disc Gaussian approximation; post-transform chains use the dedicated
        // separable passes in applyEffectChain.
        // p0=x%, p1=y%, p2=blur%, p3=opacity, p4..p6 shadow RGB.
        float cw = 1.0 / max(texel.x, 1.0e-6);
        float ch = 1.0 / max(texel.y, 1.0e-6);
        float minDim = min(cw, ch);
        float2 off = float2(p0, p1) * 0.01;
        float R = max(0.0, p2) * 0.01 * minDim;
        float op = saturate(p3);
        float3 col = float3(saturate(p4), saturate(p5), saturate(p6));
        float shA = 0.0;
        if (R <= 0.001) {
            float2 suv = uv - off;
            shA = (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0)
                      ? image.Sample(textureSampler, suv).a
                      : 0.0;
        } else {
            float2 base = uv - off;
            float2 pxToUv = float2(1.0 / cw, 1.0 / ch);
            float acc = 0.0;
            float wsum = 0.0;
            {
                float a = (base.x >= 0.0 && base.x <= 1.0 && base.y >= 0.0 && base.y <= 1.0)
                              ? image.Sample(textureSampler, base).a
                              : 0.0;
                acc += a;
                wsum += 1.0;
            }
            for (int i = 0; i < 8; ++i) {
                float ang = 6.2831853 * float(i) / 8.0;
                float2 suv = base + float2(cos(ang), sin(ang)) * (0.45 * R) * pxToUv;
                float a = (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0)
                              ? image.Sample(textureSampler, suv).a
                              : 0.0;
                acc += a * 0.402;
                wsum += 0.402;
            }
            for (int i = 0; i < 16; ++i) {
                float ang = 6.2831853 * (float(i) + 0.5) / 16.0;
                float2 suv = base + float2(cos(ang), sin(ang)) * (0.85 * R) * pxToUv;
                float a = (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0)
                              ? image.Sample(textureSampler, suv).a
                              : 0.0;
                acc += a * 0.0388;
                wsum += 0.0388;
            }
            shA = acc / max(wsum, 0.0001);
        }
        float addA = shA * op * saturate(1.0 - src.a);
        float outA = saturate(src.a + addA);
        float3 srcStraight =
            (src.a > 0.0001) ? saturate(src.rgb / src.a) : float3(0.0, 0.0, 0.0);
        float3 outRgb = (outA > 0.0001)
                            ? saturate((src.rgb + col * addA) / outA)
                            : float3(0.0, 0.0, 0.0);
        dst = float4(outRgb, outA);
    }

    float4 result = lerp(src, dst, saturate(mix_amount));
    if (premultiply_output != 0) result.rgb *= result.a;
    return result;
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

const std::string kEffectSource = std::string(kEffectSourceA) + kEffectSourceB + kEffectSourceC +
                                  kEffectSourceD;

/// Dedicated shader for the multi-pass drop shadow: a separable 13-tap Gaussian blur of the
/// source alpha (technique "Blur") followed by a composite of the tinted shadow behind the
/// original pixels (technique "Composite"). Separable passes keep the blur smooth and cheap.
constexpr const char* kDropShadowSource = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform texture2d shadow_tex;
uniform texture2d base_tex;
uniform float2 texel;
uniform float2 shift_uv;
uniform float2 step_uv;
uniform float opacity;
uniform float mix_amount;
uniform float3 shadow_color;

sampler_state dsSampler {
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

float4 PSBlur(VertData v_in) : TARGET
{
    float2 base = v_in.uv + shift_uv;
    float sum = 0.0;
    float weightSum = 0.0;
    for (int i = -4; i <= 4; ++i) {
        float fi = float(i);
        float w = exp(-0.5 * (fi * 0.5) * (fi * 0.5));
        float2 suv = base + step_uv * fi;
        float a = image.Sample(dsSampler, suv).a;
        // Pixels outside the canvas do not cast shadow.
        if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0)
            a = 0.0;
        sum += a * w;
        weightSum += w;
    }
    float blurred = sum / max(weightSum, 0.0001);
    // Store the scalar in alpha too: the vertical pass reads `.a` of this intermediate.
    return float4(blurred, blurred, blurred, blurred);
}

float4 PSComposite(VertData v_in) : TARGET
{
    float4 src = image.Sample(dsSampler, v_in.uv);
    float shadowA = shadow_tex.Sample(dsSampler, v_in.uv).r * opacity;
    float occl = saturate(1.0 - src.a);
    float addA = shadowA * occl;
    float outA = saturate(src.a + addA);
    float3 srcStraight = (src.a > 0.0001) ? saturate(src.rgb / src.a)
                                          : float3(0.0, 0.0, 0.0);
    float3 shadowedRgb = (outA > 0.0001)
                             ? saturate((src.rgb + shadow_color * addA) / outA)
                             : float3(0.0, 0.0, 0.0);
    float m = saturate(mix_amount);
    return float4(lerp(srcStraight, shadowedRgb, m), lerp(src.a, outA, m));
}

technique Blur
{
    pass
    {
        vertex_shader = VSDefault(v_in);
        pixel_shader  = PSBlur(v_in);
    }
}

technique Composite
{
    pass
    {
        vertex_shader = VSDefault(v_in);
        pixel_shader  = PSComposite(v_in);
    }
}

float4 PSCompositeOver(VertData v_in) : TARGET
{
    float4 src = image.Sample(dsSampler, v_in.uv);
    float shadowA = shadow_tex.Sample(dsSampler, v_in.uv).r * opacity;
    float occl = saturate(1.0 - src.a);
    float addA = shadowA * occl;
    float outA = saturate(src.a + addA);
    float3 srcStraight = (src.a > 0.0001) ? saturate(src.rgb / src.a)
                                          : float3(0.0, 0.0, 0.0);
    float3 shadowedRgb = (outA > 0.0001)
                             ? saturate((src.rgb + shadow_color * addA) / outA)
                             : float3(0.0, 0.0, 0.0);
    float m = saturate(mix_amount);
    float3 topRgb = lerp(srcStraight, shadowedRgb, m);
    float topA = saturate(lerp(src.a, outA, m));
    float3 baseRgb = base_tex.Sample(dsSampler, v_in.uv).rgb;
    return float4(lerp(baseRgb, topRgb, topA), 1.0);
}

technique CompositeOver
{
    pass
    {
        vertex_shader = VSDefault(v_in);
        pixel_shader  = PSCompositeOver(v_in);
    }
}
)";

struct FxData {
    obs_source_t* source = nullptr; ///< the filter source (not owned)
    int kind = 0;
    float params[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    float mix = 1.0f;
    bool enabled = true;
    std::string maskPath;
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
    gs_eparam_t* maskTex = nullptr;
    gs_eparam_t* maskMode = nullptr;
    gs_eparam_t* maskAspect = nullptr;
    gs_eparam_t* premultiplyOutput = nullptr;
    gs_eparam_t* p[8] = {};
    gs_technique_t* drawTech = nullptr;
};

SharedFxHandles g_fxHandles;
bool g_fxTried = false;

const SharedFxHandles& sharedEffectHandles() {
    if (g_fxTried) return g_fxHandles;
    g_fxTried = true;
    char* errors = nullptr;
    g_fxHandles.fx = gs_effect_create(kEffectSource.c_str(), "rona_fx.effect", &errors);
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
        g_fxHandles.maskTex = gs_effect_get_param_by_name(g_fxHandles.fx, "mask_tex");
        g_fxHandles.maskMode = gs_effect_get_param_by_name(g_fxHandles.fx, "mask_mode");
        g_fxHandles.maskAspect = gs_effect_get_param_by_name(g_fxHandles.fx, "mask_aspect");
        g_fxHandles.premultiplyOutput =
            gs_effect_get_param_by_name(g_fxHandles.fx, "premultiply_output");
        for (int i = 0; i < 8; ++i)
            g_fxHandles.p[i] = gs_effect_get_param_by_name(g_fxHandles.fx, kParamKeys[i]);
        g_fxHandles.drawTech = gs_effect_get_technique(g_fxHandles.fx, "Draw");
    }
    return g_fxHandles;
}

struct DropShadowHandles {
    gs_effect_t* fx = nullptr;
    gs_eparam_t* viewProj = nullptr;
    gs_eparam_t* image = nullptr;
    gs_eparam_t* shadowTex = nullptr;
    gs_eparam_t* baseTex = nullptr;
    gs_eparam_t* texel = nullptr;
    gs_eparam_t* shiftUv = nullptr;
    gs_eparam_t* stepUv = nullptr;
    gs_eparam_t* opacity = nullptr;
    gs_eparam_t* mixAmount = nullptr;
    gs_eparam_t* shadowColor = nullptr;
    gs_technique_t* blurTech = nullptr;
    gs_technique_t* compositeTech = nullptr;
    gs_technique_t* compositeOverTech = nullptr;
};

DropShadowHandles g_dropShadow;
bool g_dropShadowTried = false;
/// Scratch buffers for the horizontal/vertical blur passes of the drop shadow effect.
gs_texrender_t* g_shadowBlurA = nullptr;
gs_texrender_t* g_shadowBlurB = nullptr;

const DropShadowHandles& dropShadowHandles() {
    if (g_dropShadowTried) return g_dropShadow;
    g_dropShadowTried = true;
    char* errors = nullptr;
    g_dropShadow.fx = gs_effect_create(kDropShadowSource, "rona_drop_shadow.effect", &errors);
    if (!g_dropShadow.fx && errors)
        std::fprintf(stderr, "rona-fx: drop shadow shader compile failed: %s\n", errors);
    if (errors) bfree(errors);
    if (g_dropShadow.fx) {
        g_dropShadow.viewProj = gs_effect_get_param_by_name(g_dropShadow.fx, "ViewProj");
        g_dropShadow.image = gs_effect_get_param_by_name(g_dropShadow.fx, "image");
        g_dropShadow.shadowTex = gs_effect_get_param_by_name(g_dropShadow.fx, "shadow_tex");
        g_dropShadow.baseTex = gs_effect_get_param_by_name(g_dropShadow.fx, "base_tex");
        g_dropShadow.texel = gs_effect_get_param_by_name(g_dropShadow.fx, "texel");
        g_dropShadow.shiftUv = gs_effect_get_param_by_name(g_dropShadow.fx, "shift_uv");
        g_dropShadow.stepUv = gs_effect_get_param_by_name(g_dropShadow.fx, "step_uv");
        g_dropShadow.opacity = gs_effect_get_param_by_name(g_dropShadow.fx, "opacity");
        g_dropShadow.mixAmount = gs_effect_get_param_by_name(g_dropShadow.fx, "mix_amount");
        g_dropShadow.shadowColor = gs_effect_get_param_by_name(g_dropShadow.fx, "shadow_color");
        g_dropShadow.blurTech = gs_effect_get_technique(g_dropShadow.fx, "Blur");
        g_dropShadow.compositeTech = gs_effect_get_technique(g_dropShadow.fx, "Composite");
        g_dropShadow.compositeOverTech = gs_effect_get_technique(g_dropShadow.fx, "CompositeOver");
    }
    return g_dropShadow;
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
    if (kind == "remove_bg") return 9;
    if (kind == "mask") return 10;
    // drop_shadow (11) does not use the single-pass shader; it runs the dedicated separable
    // blur + composite passes in applyEffectChain.
    if (kind == "drop_shadow") return 11;
    return 0;
}

// --- Mask file textures -----------------------------------------------------
//
// The `mask` effect can take an SVG or raster image as its shape. Files are rasterised with
// Qt once and uploaded to a small GPU texture cache keyed by path + size + mtime, so editing
// the file on disk (or picking another one) is picked up without restarting.
struct LoadedMaskImage {
    QImage image;      ///< Format_ARGB32_Premultiplied, top-down
    int mode = 0;      ///< 1 = use alpha channel, 2 = use luminance
    float aspect = 1.0f;
};

bool isSvgMaskPath(const QString& path) {
    return path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive);
}

LoadedMaskImage loadMaskImage(const QString& path) {
    LoadedMaskImage out;
    QImage image;
    if (isSvgMaskPath(path)) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return out;
        const QByteArray data = file.readAll();
        QSvgRenderer renderer(data);
        if (!renderer.isValid()) return out;
        QRectF viewBox = renderer.viewBoxF();
        if (viewBox.width() <= 0.0 || viewBox.height() <= 0.0) {
            const QSize fallback = renderer.defaultSize();
            viewBox = QRectF(0.0, 0.0, std::max(1, fallback.width()),
                             std::max(1, fallback.height()));
        }
        const double aspect = viewBox.width() / std::max(1.0e-6, viewBox.height());
        constexpr int kLongestSide = 1024;
        const int width = aspect >= 1.0
                              ? kLongestSide
                              : std::max(1, static_cast<int>(std::lround(kLongestSide * aspect)));
        const int height = aspect >= 1.0
                               ? std::max(1, static_cast<int>(std::lround(kLongestSide / aspect)))
                               : kLongestSide;
        QImage raster(width, height, QImage::Format_ARGB32_Premultiplied);
        raster.fill(Qt::transparent);
        {
            QPainter painter(&raster);
            painter.setRenderHint(QPainter::Antialiasing, true);
            renderer.render(&painter, QRectF(0.0, 0.0, width, height));
        }
        image = raster;
        out.aspect = static_cast<float>(aspect);
    } else {
        if (!image.load(path)) return out;
        out.aspect = image.height() > 0
                         ? static_cast<float>(image.width()) / static_cast<float>(image.height())
                         : 1.0f;
        if (image.width() > 2048 || image.height() > 2048)
            image = image.scaled(2048, 2048, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) return out;
    if (image.format() != QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    // Real transparency (SVG shapes / PNG alpha) masks by alpha; an opaque image (for
    // example black shapes on a white background) is read as a luminance mask.
    bool anyTransparent = false;
    for (int y = 0; y < image.height() && !anyTransparent; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(line[x]) != 255) {
                anyTransparent = true;
                break;
            }
        }
    }
    out.mode = anyTransparent ? 1 : 2;
    out.image = image;
    return out;
}

struct CachedMaskTexture {
    gs_texture_t* texture = nullptr;
    int mode = 0;
    float aspect = 1.0f;
    std::string sourceKey;
    uint64_t lastUsed = 0;
};

std::mutex g_maskCacheMutex;
std::unordered_map<std::string, CachedMaskTexture> g_maskCache;
uint64_t g_maskCacheTick = 0;

/// Returns the GPU texture for a mask file. Must be called with the OBS graphics context
/// current (composition effect passes / filter render). Returns false if the file is
/// missing or cannot be decoded; callers then behave as if no mask file was selected.
bool acquireMaskTexture(const std::string& path, gs_texture_t*& outTexture, int& outMode,
                        float& outAspect) {
    outTexture = nullptr;
    outMode = 0;
    outAspect = 1.0f;
    if (path.empty()) return false;
    const QString qpath = QString::fromStdString(path);
    const QFileInfo info(qpath);
    if (!info.exists() || !info.isFile()) return false;
    const std::string key = path + "|" + std::to_string(info.size()) + "|" +
                            std::to_string(info.lastModified().toMSecsSinceEpoch());
    {
        std::lock_guard<std::mutex> lock(g_maskCacheMutex);
        auto it = g_maskCache.find(path);
        if (it != g_maskCache.end() && it->second.texture && it->second.sourceKey == key) {
            it->second.lastUsed = ++g_maskCacheTick;
            outTexture = it->second.texture;
            outMode = it->second.mode;
            outAspect = it->second.aspect;
            return true;
        }
    }

    LoadedMaskImage loaded = loadMaskImage(qpath);
    if (loaded.image.isNull()) return false;
    gs_texture_t* texture =
        gs_texture_create(static_cast<uint32_t>(loaded.image.width()),
                          static_cast<uint32_t>(loaded.image.height()), GS_BGRA, 1, nullptr,
                          GS_DYNAMIC);
    if (!texture) return false;
    gs_texture_set_image(texture, loaded.image.constBits(),
                         static_cast<uint32_t>(loaded.image.bytesPerLine()), false);

    std::lock_guard<std::mutex> lock(g_maskCacheMutex);
    CachedMaskTexture& entry = g_maskCache[path];
    if (entry.texture) gs_texture_destroy(entry.texture);
    entry.texture = texture;
    entry.mode = loaded.mode;
    entry.aspect = loaded.aspect;
    entry.sourceKey = key;
    entry.lastUsed = ++g_maskCacheTick;
    while (g_maskCache.size() > 8) {
        auto oldest = g_maskCache.end();
        for (auto it = g_maskCache.begin(); it != g_maskCache.end(); ++it) {
            if (it->first == path) continue;
            if (oldest == g_maskCache.end() ||
                it->second.lastUsed < oldest->second.lastUsed)
                oldest = it;
        }
        if (oldest == g_maskCache.end()) break;
        if (oldest->second.texture) gs_texture_destroy(oldest->second.texture);
        g_maskCache.erase(oldest);
    }
    outTexture = texture;
    outMode = loaded.mode;
    outAspect = loaded.aspect;
    return true;
}

void fillSettings(obs_data_t* settings, const core::Effect& effect) {
    const core::EffectSpec* spec = core::findEffectSpec(effect.kind);
    obs_data_set_string(settings, "kind", effect.kind.c_str());
    obs_data_set_double(settings, "mix", effect.mix.value);
    obs_data_set_bool(settings, "enabled", effect.enabled);
    obs_data_set_string(settings, "mask_path", effect.mask_path.c_str());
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
    data->maskPath = obs_data_get_string(settings, "mask_path");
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
    gs_effect_set_int(h.premultiplyOutput, 1);
    gs_effect_set_float(h.time, static_cast<float>(os_gettime_ns() / 1000000000.0));
    vec2 texel;
    vec2_set(&texel, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    gs_effect_set_vec2(h.texel, &texel);
    for (int i = 0; i < 8; ++i) {
        gs_effect_set_float(h.p[i], data->params[i]);
    }
    gs_effect_set_int(h.maskMode, 0);
    gs_effect_set_float(h.maskAspect, 1.0f);
    if (data->kind == 10 && !data->maskPath.empty()) {
        gs_texture_t* maskTex = nullptr;
        int maskMode = 0;
        float maskAspect = 1.0f;
        if (acquireMaskTexture(data->maskPath, maskTex, maskMode, maskAspect) && maskTex) {
            gs_effect_set_texture(h.maskTex, maskTex);
            gs_effect_set_int(h.maskMode, maskMode);
            gs_effect_set_float(h.maskAspect, maskAspect);
        }
    }

    obs_source_process_filter_end(filter, h.fx, width, height);
}

void collectFilter(obs_source_t* parent, obs_source_t* filter, void* param) {
    (void)parent;
    auto* out = static_cast<std::vector<obs_source_t*>*>(param);
    if (filter && std::strcmp(obs_source_get_id(filter), kEffectId) == 0)
        out->push_back(filter);
}

std::string chainStructureSignature(const core::Effect* effects, size_t count) {
    std::string sig;
    sig.reserve(count * 12);
    for (size_t i = 0; i < count; ++i) {
        sig += effects[i].kind;
        sig += '|';
    }
    return sig;
}

std::string chainSignature(const core::Effect* effects, size_t count) {
    std::string signature;
    signature.reserve(count * 48);
    for (size_t i = 0; i < count; ++i) {
        const core::Effect& effect = effects[i];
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
        // The mask file is not a numeric param, so track it explicitly: picking or editing
        // an SVG/graphic mask must rebuild the source filter chain.
        signature += "|mask:" + effect.mask_path;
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
    gs_effect_set_int(h.maskMode, 0);
    gs_effect_set_float(h.maskAspect, 1.0f);
    if (effect.kind == "mask" && !effect.mask_path.empty()) {
        gs_texture_t* maskTex = nullptr;
        int maskMode = 0;
        float maskAspect = 1.0f;
        if (acquireMaskTexture(effect.mask_path, maskTex, maskMode, maskAspect) && maskTex) {
            gs_effect_set_texture(h.maskTex, maskTex);
            gs_effect_set_int(h.maskMode, maskMode);
            gs_effect_set_float(h.maskAspect, maskAspect);
        }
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
    dropShadowHandles();
    obs_leave_graphics();
}

void syncClipEffects(obs_source_t* source, const core::Effect* effects, size_t count) {
    if (!source) return;
    if (!effects) count = 0;
    const std::string signature = chainSignature(effects, count);
    const std::string structSig = chainStructureSignature(effects, count);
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

    bool structural = structuralChanged || (current.size() != count);

    if (structural) {
        for (obs_source_t* filter : current) obs_source_filter_remove(source, filter);
        current.clear();
        for (size_t i = 0; i < count; ++i) {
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

    for (size_t i = 0; i < count; ++i) {
        obs_source_t* filter = current[i];
        obs_data_t* settings = obs_source_get_settings(filter);
        fillSettings(settings, effects[i]);
        obs_source_update(filter, settings);
        obs_data_release(settings);
        if (obs_source_enabled(filter) != effects[i].enabled)
            obs_source_set_enabled(filter, effects[i].enabled);
    }
}

void syncClipEffects(obs_source_t* source, const std::vector<core::Effect>& effects) {
    syncClipEffects(source, effects.data(), effects.size());
}

void forgetClipEffects(obs_source_t* source) {
    if (!source) return;
    std::lock_guard<std::mutex> lock(g_syncMutex);
    g_signatures.erase(source);
}

} // namespace rona::render
#endif

#if defined(RONA_HAVE_OBS)
namespace rona::render {
namespace {

float dropShadowParam(const core::Effect& effect, const char* key, float fallback) {
    if (const auto it = effect.params.find(key); it != effect.params.end())
        return it->second.value;
    if (const core::EffectSpec* spec = core::findEffectSpec(effect.kind)) {
        for (const core::EffectParamSpec& param : spec->params)
            if (param.key == key) return param.default_value;
    }
    return fallback;
}

/// Runs the three-pass drop shadow (horizontal blur, vertical blur, composite behind the
/// original pixels) from `source` into `target`. Offset is in percent of the canvas width /
/// height and blur is a percent of the canvas' shorter side. Returns false when the effect
/// shader or scratch targets are unavailable.
bool renderDropShadowPasses(gs_texrender_t* target, uint32_t targetW, uint32_t targetH,
                            gs_texture_t* base, gs_texture_t* source,
                            const core::Effect& effect, uint32_t width, uint32_t height,
                            bool compositeOverBase) {
    if (!target || !source || width == 0 || height == 0) return false;
    const DropShadowHandles& h = dropShadowHandles();
    if (!h.fx || !h.blurTech || !h.compositeTech) return false;
    RawColorPass rawColor;
    if (!g_shadowBlurA) g_shadowBlurA = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!g_shadowBlurB) g_shadowBlurB = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!g_shadowBlurA || !g_shadowBlurB) return false;

    const float w = static_cast<float>(width);
    const float hgt = static_cast<float>(height);
    const float minDim = std::min(w, hgt);
    // UV shift (fraction of the canvas) applied while sampling the source silhouette.
    const float offsetX = dropShadowParam(effect, "offset_x", 3.0f) * 0.01f;
    const float offsetY = dropShadowParam(effect, "offset_y", 4.0f) * 0.01f;
    const float blurPx =
        std::max(0.0f, dropShadowParam(effect, "blur", 4.0f)) * 0.01f * minDim;
    const float opacity = std::clamp(dropShadowParam(effect, "opacity", 0.65f), 0.0f, 1.0f);
    vec3 shadowColor;
    vec3_set(&shadowColor, std::clamp(dropShadowParam(effect, "red", 0.0f), 0.0f, 1.0f),
             std::clamp(dropShadowParam(effect, "green", 0.0f), 0.0f, 1.0f),
             std::clamp(dropShadowParam(effect, "blue", 0.0f), 0.0f, 1.0f));
    const float mixValue = std::clamp(effect.mix.value, 0.0f, 1.0f);

    matrix4 ortho{};
    ortho.x.x = 2.0f / w;
    ortho.y.y = -2.0f / hgt;
    ortho.z.z = 1.0f;
    ortho.t.x = -1.0f;
    ortho.t.y = 1.0f;
    ortho.t.w = 1.0f;

    auto drawPass = [&](gs_texrender_t* dest, uint32_t passW, uint32_t passH,
                        gs_texture_t* input, gs_texture_t* shadowTex, gs_texture_t* baseTex,
                        gs_technique_t* technique, float shiftX, float shiftY, float stepX,
                        float stepY) -> bool {
        if (!technique) return false;
        gs_texrender_reset(dest);
        gs_projection_push();
        gs_ortho(0.0f, w, 0.0f, hgt, -100.0f, 100.0f);
        gs_matrix_push();
        gs_matrix_identity();
        gs_blend_state_push();
        gs_enable_blending(false);
        if (!gs_texrender_begin(dest, passW, passH)) {
            gs_blend_state_pop();
            gs_matrix_pop();
            gs_projection_pop();
            return false;
        }
        vec2 texel, shift, step;
        vec2_set(&texel, 1.0f / w, 1.0f / hgt);
        vec2_set(&shift, shiftX, shiftY);
        vec2_set(&step, stepX, stepY);
        gs_effect_set_matrix4(h.viewProj, &ortho);
        gs_effect_set_vec2(h.texel, &texel);
        gs_effect_set_vec2(h.shiftUv, &shift);
        gs_effect_set_vec2(h.stepUv, &step);
        gs_effect_set_float(h.opacity, opacity);
        gs_effect_set_float(h.mixAmount, mixValue);
        gs_effect_set_vec3(h.shadowColor, &shadowColor);
        gs_effect_set_texture(h.image, input);
        // Bind a valid texture even for blur passes that never sample shadow_tex.
        gs_effect_set_texture(h.shadowTex, shadowTex ? shadowTex : input);
        gs_effect_set_texture(h.baseTex, baseTex ? baseTex : input);
        gs_technique_begin(technique);
        gs_technique_begin_pass(technique, 0);
        gs_draw_sprite(input, 0, width, height);
        gs_technique_end_pass(technique);
        gs_technique_end(technique);
        gs_texrender_end(dest);
        gs_blend_state_pop();
        gs_matrix_pop();
        gs_projection_pop();
        return true;
    };

    // 9-tap Gaussian per pass: weights exp(-0.5*(i/2)^2), covering +/-4 steps = +/-blurPx.
    // The shadow silhouette is alpha-only and blurry, so its two blur passes run at half
    // resolution (quarter fill cost) and the composite pass upsamples the soft result.
    const uint32_t blurW = (std::max)(1u, width / 2);
    const uint32_t blurH = (std::max)(1u, height / 2);
    const float stepX = (blurPx / 4.0f) / w;
    const float stepY = (blurPx / 4.0f) / hgt;

    // Pass 1: shift by the shadow offset and blur horizontally at half resolution.
    if (!drawPass(g_shadowBlurA, blurW, blurH, source, nullptr, nullptr, h.blurTech,
                  -offsetX, -offsetY, stepX, 0.0f))
        return false;
    gs_texture_t* blurA = gs_texrender_get_texture(g_shadowBlurA);
    if (!blurA) return false;
    // Pass 2: blur vertically at half resolution.
    if (!drawPass(g_shadowBlurB, blurW, blurH, blurA, nullptr, nullptr, h.blurTech, 0.0f, 0.0f,
                  0.0f, stepY))
        return false;
    gs_texture_t* blurB = gs_texrender_get_texture(g_shadowBlurB);
    if (!blurB) return false;
    // Pass 3: composite the shadow behind the original pixels at full resolution. When
    // `compositeOverBase` is set the same pass blends the finished layer over the finished
    // base canvas, removing one extra full-canvas composite pass.
    gs_technique_t* tech = compositeOverBase ? h.compositeOverTech : h.compositeTech;
    if (!drawPass(target, targetW, targetH, source, blurB, base, tech, 0.0f, 0.0f, 0.0f,
                  0.0f))
        return false;
    return gs_texrender_get_texture(target) != nullptr;
}

bool renderDropShadowEffect(gs_texrender_t* target, gs_texture_t* source,
                            const core::Effect& effect, uint32_t width, uint32_t height) {
    return renderDropShadowPasses(target, width, height, nullptr, source, effect, width, height,
                                  false);
}

} // namespace

bool applyDropShadowOverAccum(gs_texrender_t* target, gs_texture_t* base, gs_texture_t* source,
                              const core::Effect& effect, uint32_t width, uint32_t height) {
    return renderDropShadowPasses(target, width, height, base, source, effect, width, height,
                                  true);
}

gs_texture_t* applyEffectChain(gs_texrender_t** targets, gs_texture_t* input,
                               const std::vector<core::Effect>& effects, uint32_t width,
                               uint32_t height) {
    if (!targets || !input || width == 0 || height == 0) return input;
    const SharedFxHandles& h = sharedEffectHandles();
    if (!h.fx || !h.drawTech) return input;

    static const bool debug = std::getenv("RONA_FX_DEBUG") != nullptr;
    if (debug) std::fprintf(stderr, "rona-fx: chain %zu effects %ux%u\n", effects.size(),
                            width, height);
    RawColorPass rawColor;
    gs_texture_t* source = input;
    int slot = 0;
    for (const core::Effect& effect : effects) {
        if (!effect.enabled || effect.mix.value <= 0.0001f) continue;
        if (!targets[slot]) targets[slot] = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (!targets[slot]) break;
        if (effect.kind == "drop_shadow") {
            // Multi-pass shadow: dedicated separable blur + composite shader.
            if (renderDropShadowEffect(targets[slot], source, effect, width, height)) {
                gs_texture_t* out = gs_texrender_get_texture(targets[slot]);
                if (!out) break;
                source = out;
                slot ^= 1;
            }
            continue;
        }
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
        gs_effect_set_int(h.premultiplyOutput, 0);
        // Always bind a valid texture to mask_tex; the shader only samples it when
        // setPassUniforms resolved a mask file and raised mask_mode.
        gs_effect_set_texture(h.maskTex, source);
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
