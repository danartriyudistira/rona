// Metal backend for the standalone Node Editor 3D engine (macOS / Apple Silicon).
// Included inside the anonymous namespace of engine3d.cpp when compiling on Apple.
// Mirrors the Direct3D 11 renderer: PBR-lite shader, glTF textures, node animation,
// skinning, morph targets, up to four direct lights and depth-tested blending.
// Compiled as Objective-C++ without ARC; every ObjC object stored here is owned and
// released explicitly in release()/at the end of renderMetal().

static const char kMetalSource[] = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct CB {
    float4x4 World;
    float4x4 ViewProj;
    float4x4 LightViewProj;
    float4x4 InvViewProj;
    float4 BaseColor;
    float4 Emissive;
    float4 MatParams;
    float4 CameraPos;
    float4 Ambient;
    float4 FrameParams;
    float4 MapParams;
    float4 TextureParams;
    float4 ShadowParams;
    float4 EnvParams;
    float4 ToneParams;
    float4 FogColor;
    float4 FogParams;
    float4 FogHeight;
    float4 LightPosType[8];
    float4 LightDirRange[8];
    float4 LightColorIntensity[8];
    float4 LightCone[8];
};
struct VSOut {
    float4 pos [[position]];
    float3 wpos;
    float3 nrm;
    float2 uv;
    float ao;
};
struct SkyVSOut {
    float4 pos [[position]];
    float2 ndc;
};
static inline float saturatef(float x) { return clamp(x, 0.0f, 1.0f); }
static inline float3 saturate3(float3 x) { return clamp(x, float3(0.0f), float3(1.0f)); }
// CBData stores matrices row-major in the same row-vector convention as the D3D11 shader.
// A raw 16-float row-major matrix loaded into float4x4 puts row i in m[i] (column indexing),
// so summing v[i] * m[i] performs row-vector multiplication: out[j] = sum_i v[i] * M[i][j].
static inline float4 rowMul(float4 v, float4x4 m) {
    return v.x * m[0] + v.y * m[1] + v.z * m[2] + v.w * m[3];
}
static inline float3 sampleEnv(float3 dir, texture2d<float> envTex, sampler samp, float rotRad) {
    float3 d = normalize(dir);
    float u = atan2(d.z, d.x) * 0.15915494309f + 0.5f + rotRad * 0.15915494309f;
    float v = acos(clamp(d.y, -1.0f, 1.0f)) * 0.31830988618f;
    float2 uv = float2(fract(u), clamp(v, 0.001f, 0.999f));
    float3 c = envTex.sample(samp, uv).rgb;
    return pow(max(c, float3(0.0001f)), float3(2.2f));
}
static inline float3 toneMapColor(float3 c, int mode) {
    c = max(c, float3(0.0f));
    if (mode == 1) {
        c = c / (float3(1.0f) + c);
    } else if (mode == 2) {
        c = saturate3(c);
    } else {
        c = (c * (2.51f * c + 0.03f)) / (c * (2.43f * c + 0.59f) + 0.14f);
        c = saturate3(c);
    }
    return pow(c, float3(1.0f / 2.2f));
}
static inline float shadowVisibility(float4 lightClip, depth2d<float> shadowTex,
                                     sampler samp, float bias) {
    float3 ndc = lightClip.xyz / max(lightClip.w, 0.00001f);
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f || ndc.z < 0.0f || ndc.z > 1.0f)
        return 1.0f;
    float2 texel = float2(1.0f / 1024.0f, 1.0f / 1024.0f);
    float sum = 0.0f;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            float w = (3.0f - abs(float(x))) * (3.0f - abs(float(y)));
            float d = shadowTex.sample(samp, uv + float2(x, y) * texel);
            sum += w * ((ndc.z - bias <= d) ? 1.0f : 0.0f);
        }
    }
    return sum / 81.0f;
}
static inline float3 fogColorLinear(constant CB& cb) {
    return pow(max(cb.FogColor.rgb, float3(0.0001f)), float3(2.2f));
}
static inline float fogFactorAt(constant CB& cb, float3 wpos) {
    if (cb.FogParams.x < 0.5f) return 0.0f;
    float dist = length(wpos - cb.CameraPos.xyz);
    float f = 0.0f;
    if (cb.FogParams.x < 1.5f) {
        f = saturatef((dist - cb.FogParams.z) / max(cb.FogParams.w - cb.FogParams.z, 0.0001f));
    } else if (cb.FogParams.x < 2.5f) {
        f = 1.0f - exp(-cb.FogParams.y * dist);
    } else {
        float x = cb.FogParams.y * dist;
        f = 1.0f - exp(-x * x);
    }
    if (cb.FogHeight.x > 0.0001f)
        f *= exp(-cb.FogHeight.x * max(0.0f, wpos.y - cb.FogHeight.y));
    return saturatef(f);
}
vertex VSOut vsMain(uint vid [[vertex_id]],
                    constant CB& cb [[buffer(0)]],
                    const device float* verts [[buffer(1)]]) {
    const device float* v = verts + vid * 9;
    float3 pos = float3(v[0], v[1], v[2]);
    float3 nrm = float3(v[3], v[4], v[5]);
    float2 uv = float2(v[6], v[7]);
    VSOut o;
    float4 wp = rowMul(float4(pos, 1.0f), cb.World);
    o.pos = rowMul(wp, cb.ViewProj);
    o.wpos = wp.xyz;
    o.nrm = rowMul(float4(nrm, 0.0f), cb.World).xyz;
    o.uv = uv;
    o.ao = v[8];
    return o;
}
fragment float4 fsMain(VSOut in [[stage_in]],
                       constant CB& cb [[buffer(0)]],
                       texture2d<float> albedoTex [[texture(0)]],
                       texture2d<float> mrTex [[texture(1)]],
                       texture2d<float> normalTex [[texture(2)]],
                       texture2d<float> occlusionTex [[texture(3)]],
                       texture2d<float> emissiveTex [[texture(4)]],
                       depth2d<float> shadowTex [[texture(5)]],
                       texture2d<float> envTex [[texture(6)]],
                       sampler samp [[sampler(0)]]) {
    float2 uv = in.uv;
    float3 base = cb.BaseColor.rgb;
    float alpha = cb.BaseColor.a * cb.MatParams.z;
    if (cb.FrameParams.z > 0.5f) {
        float4 t = albedoTex.sample(samp, uv);
        if (t.a > 0.001f) base *= (t.rgb / t.a);
        alpha *= t.a;
    }
    alpha = saturatef(alpha);
    if (cb.FrameParams.w > 0.5f && alpha < cb.TextureParams.w) discard_fragment();
    base = pow(max(base, float3(0.0001f)), float3(2.2f));
    float3 N = normalize(in.nrm);
    if (cb.MapParams.y > 0.5f) {
        float3 n = normalTex.sample(samp, uv).xyz * 2.0f - 1.0f;
        n.xy *= cb.TextureParams.x;
        float3 dp1 = dfdx(in.wpos);
        float3 dp2 = dfdy(in.wpos);
        float2 duv1 = dfdx(uv);
        float2 duv2 = dfdy(uv);
        float3 dp2perp = cross(dp2, N);
        float3 dp1perp = cross(N, dp1);
        float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
        float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
        float invmax = rsqrt(max(dot(T, T), dot(B, B)) + 1e-8f);
        T *= invmax;
        B *= invmax;
        float3 mapped = n.x * T - n.y * B + n.z * N;
        if (dot(mapped, mapped) > 1e-8f) N = normalize(mapped);
    }
    float metallic = saturatef(cb.MatParams.x);
    float rough = clamp(cb.MatParams.y, 0.04f, 1.0f);
    if (cb.MapParams.x > 0.5f) {
        float4 mr = mrTex.sample(samp, uv);
        rough = clamp(rough * mr.g, 0.04f, 1.0f);
        metallic = saturatef(metallic * mr.b);
    }
    float3 emissive = cb.Emissive.rgb;
    if (cb.MapParams.w > 0.5f) {
        float3 e = emissiveTex.sample(samp, uv).rgb;
        emissive *= pow(max(e, float3(0.0001f)), float3(2.2f));
    }
    emissive += base * cb.TextureParams.z;
    if (cb.MatParams.w > 0.5f) {
        float3 unlit = pow(max(base, float3(0.0f)), float3(1.0f / 2.2f));
        return float4(unlit.r * alpha, unlit.g * alpha, unlit.b * alpha, alpha);
    }
    float ao = saturatef(in.ao);
    if (cb.MapParams.z > 0.5f) {
        float occ = occlusionTex.sample(samp, uv).r;
        ao *= mix(1.0f, occ, saturatef(cb.TextureParams.y));
    }
    float3 V = normalize(cb.CameraPos.xyz - in.wpos);
    float NdotV = max(dot(N, V), 0.001f);
    float3 diffuseColor = base * (1.0f - metallic);
    float3 F0 = mix(float3(0.04f), base, metallic);
    float3 Lo = float3(0.0f);
    float shadowVis = 1.0f;
    if (cb.ShadowParams.x > 0.5f)
        shadowVis = shadowVisibility(rowMul(float4(in.wpos, 1.0f), cb.LightViewProj),
                                     shadowTex, samp, cb.ShadowParams.y);
    int shadowLight = int(cb.ShadowParams.w + 0.5f);
    int count = int(cb.FrameParams.y + 0.5f);
    for (int li = 0; li < 8; ++li) {
        if (li >= count) break;
        int type = int(cb.LightPosType[li].w + 0.5f);
        float3 L = float3(0.0f, 1.0f, 0.0f);
        float atten = 1.0f;
        if (type == 0) {
            L = normalize(-cb.LightDirRange[li].xyz);
        } else if (type == 1 || type == 2) {
            float3 toLight = cb.LightPosType[li].xyz - in.wpos;
            float dist = length(toLight);
            L = toLight / max(dist, 0.0001f);
            float range = max(cb.LightDirRange[li].w, 0.01f);
            float x = saturatef(dist / range);
            atten = (1.0f - x * x);
            atten *= atten;
            if (type == 2) {
                float cosOuter = cb.LightCone[li].x;
                float cosInner = cb.LightCone[li].y;
                float cd = dot(-L, normalize(cb.LightDirRange[li].xyz));
                atten *= smoothstep(cosOuter, cosInner, cd);
            }
        } else {
            continue;
        }
        if (li == shadowLight)
            atten *= mix(1.0f, shadowVis, saturatef(cb.ShadowParams.z));
        float3 radiance = cb.LightColorIntensity[li].rgb * cb.LightColorIntensity[li].a * atten;
        float NdotL = saturatef(dot(N, L));
        if (NdotL <= 0.0f) continue;
        float3 H = normalize(V + L);
        float NdotH = saturatef(dot(N, H));
        float VdotH = saturatef(dot(V, H));
        float a = rough * rough;
        float a2 = a * a;
        float denom = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
        float D = a2 / max(3.14159265f * denom * denom, 0.0001f);
        float k = (rough + 1.0f) * (rough + 1.0f) / 8.0f;
        float G = (NdotV / (NdotV * (1.0f - k) + k)) *
                  (NdotL / (NdotL * (1.0f - k) + k));
        float3 F = F0 + (1.0f - F0) * pow(1.0f - VdotH, 5.0f);
        float3 spec = D * G * F / max(4.0f * NdotV * NdotL, 0.001f);
        float3 diff = diffuseColor / 3.14159265f;
        Lo += (diff + spec) * radiance * NdotL;
    }
    float3 ambient = base * cb.Ambient.rgb * ao;
    float3 color = ambient + Lo * mix(0.45f, 1.0f, ao) + emissive;
    if (cb.EnvParams.x > 0.5f) {
        float3 R = reflect(-V, N);
        float3 irr = sampleEnv(N, envTex, samp, cb.EnvParams.z);
        float3 refl = sampleEnv(normalize(mix(R, N, rough * rough)), envTex, samp,
                                cb.EnvParams.z);
        float3 Fenv = F0 + (max(float3(1.0f - rough), F0) - F0) * pow(1.0f - NdotV, 5.0f);
        color += diffuseColor * irr * cb.EnvParams.y * ao;
        color += Fenv * refl * cb.EnvParams.y * ao;
    }
    if (cb.FogParams.x > 0.5f) {
        color = mix(color, fogColorLinear(cb), fogFactorAt(cb, in.wpos));
    }
    int mode = int(cb.ToneParams.x + 0.5f);
    color = toneMapColor(color * cb.FrameParams.x, mode);
    return float4(color.r * alpha, color.g * alpha, color.b * alpha, alpha);
}
vertex SkyVSOut skyVS(uint vid [[vertex_id]], constant CB& cb [[buffer(0)]]) {
    float2 uv = float2((vid == 1) ? 3.0f : -1.0f, (vid == 2) ? 3.0f : -1.0f);
    SkyVSOut o;
    o.pos = float4(uv, 0.0f, 1.0f);
    o.ndc = uv;
    return o;
}
fragment float4 skyPS(SkyVSOut i [[stage_in]],
                      constant CB& cb [[buffer(0)]],
                      depth2d<float> shadowTex [[texture(5)]],
                      texture2d<float> envTex [[texture(6)]],
                      sampler samp [[sampler(0)]]) {
    if (cb.EnvParams.x < 0.5f || cb.EnvParams.w < 0.5f) return float4(0.0f);
    float4 clip = float4(i.ndc, 0.5f, 1.0f);
    float4 wp = rowMul(clip, cb.InvViewProj);
    float3 dir = normalize(wp.xyz / wp.w - cb.CameraPos.xyz);
    float3 c = sampleEnv(dir, envTex, samp, cb.EnvParams.z) * cb.EnvParams.y;
    if (cb.FogParams.x > 0.5f) {
        float ff = 0.0f;
        if (cb.FogParams.x < 1.5f) ff = 0.65f;
        else if (cb.FogParams.x < 2.5f) ff = 1.0f - exp(-cb.FogParams.y * 12.0f);
        else { float x = cb.FogParams.y * 12.0f; ff = 1.0f - exp(-x * x); }
        c = mix(c, fogColorLinear(cb), saturatef(ff));
    }
    int mode = int(cb.ToneParams.x + 0.5f);
    c = toneMapColor(c * cb.FrameParams.x, mode);
    return float4(c.r, c.g, c.b, 1.0f);
}
)MSL";
struct MetalRenderTarget {
    id<MTLTexture> color = nil;
    id<MTLTexture> depth = nil;
    id<MTLTexture> msaaColor = nil;
    int w = 0;
    int h = 0;
    int samples = 1;
};

struct MetalMeshGpu {
    id<MTLBuffer> vb = nil;
    id<MTLBuffer> ib = nil;
    uint32_t indexCount = 0;
    std::shared_ptr<GltfAsset> gltf;
    int gltfMesh = -1;
    int gltfPrimitive = -1;
};

struct MetalEngineState {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLRenderPipelineState> pipeline = nil;
    id<MTLRenderPipelineState> pipelineMsaa = nil;
    id<MTLRenderPipelineState> skyPipeline = nil;
    id<MTLRenderPipelineState> skyPipelineMsaa = nil;
    id<MTLRenderPipelineState> shadowPipeline = nil;
    id<MTLDepthStencilState> depthState = nil;
    id<MTLDepthStencilState> skyDepthState = nil;
    id<MTLDepthStencilState> shadowDepthState = nil;
    id<MTLSamplerState> sampler = nil;
    id<MTLTexture> whiteTex = nil;
    id<MTLTexture> shadowTex = nil;
    std::unordered_map<uint64_t, MetalRenderTarget> targets;
    std::unordered_map<uint64_t, MetalMeshGpu> meshes;
    bool deviceFailed = false;

    void releaseTarget(MetalRenderTarget& t) {
        if (t.color) {
            [t.color release];
            t.color = nil;
        }
        if (t.depth) {
            [t.depth release];
            t.depth = nil;
        }
        if (t.msaaColor) {
            [t.msaaColor release];
            t.msaaColor = nil;
        }
        t.w = t.h = 0;
        t.samples = 1;
    }

    void releaseTargets() {
        for (auto& [key, t] : targets) releaseTarget(t);
        targets.clear();
    }

    bool createDevice() {
        if (device) return true;
        if (deviceFailed) return false;
        @autoreleasepool {
            id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
            if (!dev) {
                std::fprintf(stderr, "rona-3d(mtl): no Metal device available\n");
                deviceFailed = true;
                return false;
            }
            device = [dev retain];
            queue = [device newCommandQueue];
            if (!queue) {
                std::fprintf(stderr, "rona-3d(mtl): command queue creation failed\n");
                release();
                deviceFailed = true;
                return false;
            }
            NSError* error = nil;
            MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
            NSString* source = [NSString stringWithUTF8String:kMetalSource];
            id<MTLLibrary> library = [device newLibraryWithSource:source
                                                          options:opts
                                                            error:&error];
            [opts release];
            if (!library) {
                std::fprintf(stderr, "rona-3d(mtl): shader compile failed: %s\n",
                             error ? error.localizedDescription.UTF8String : "?");
                release();
                deviceFailed = true;
                return false;
            }
            id<MTLFunction> vs = [library newFunctionWithName:@"vsMain"];
            id<MTLFunction> fs = [library newFunctionWithName:@"fsMain"];
            id<MTLFunction> skyVs = [library newFunctionWithName:@"skyVS"];
            id<MTLFunction> skyFs = [library newFunctionWithName:@"skyPS"];
            if (!vs || !fs || !skyVs || !skyFs) {
                std::fprintf(stderr, "rona-3d(mtl): shader function lookup failed\n");
                if (vs) [vs release];
                if (fs) [fs release];
                if (skyVs) [skyVs release];
                if (skyFs) [skyFs release];
                [library release];
                release();
                deviceFailed = true;
                return false;
            }
            auto makePipeline = [&](id<MTLFunction> vfn, id<MTLFunction> ffn,
                                    NSUInteger samples, bool depthOnly)
                -> id<MTLRenderPipelineState> {
                MTLRenderPipelineDescriptor* desc =
                    [[MTLRenderPipelineDescriptor alloc] init];
                desc.vertexFunction = vfn;
                desc.fragmentFunction = ffn;
                desc.sampleCount = samples;
                desc.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
                if (depthOnly) {
                    desc.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid;
                } else {
                    desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
                    desc.colorAttachments[0].blendingEnabled = YES;
                    desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
                    desc.colorAttachments[0].destinationRGBBlendFactor =
                        MTLBlendFactorOneMinusSourceAlpha;
                    desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
                    desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
                    desc.colorAttachments[0].destinationAlphaBlendFactor =
                        MTLBlendFactorOneMinusSourceAlpha;
                    desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
                    desc.colorAttachments[0].writeMask = MTLColorWriteMaskAll;
                }
                NSError* perr = nil;
                id<MTLRenderPipelineState> p =
                    [device newRenderPipelineStateWithDescriptor:desc error:&perr];
                [desc release];
                if (!p) {
                    std::fprintf(stderr, "rona-3d(mtl): pipeline creation failed: %s\n",
                                 perr ? perr.localizedDescription.UTF8String : "?");
                }
                return p;
            };
            const bool msaaSupported = [device supportsTextureSampleCount:4];
            pipeline = makePipeline(vs, fs, 1, false);
            skyPipeline = makePipeline(skyVs, skyFs, 1, false);
            shadowPipeline = makePipeline(vs, nil, 1, true);
            if (msaaSupported) {
                pipelineMsaa = makePipeline(vs, fs, 4, false);
                skyPipelineMsaa = makePipeline(skyVs, skyFs, 4, false);
            }
            [vs release];
            [fs release];
            [skyVs release];
            [skyFs release];
            [library release];
            if (!pipeline || !skyPipeline || !shadowPipeline ||
                (msaaSupported && (!pipelineMsaa || !skyPipelineMsaa))) {
                std::fprintf(stderr, "rona-3d(mtl): pipeline creation failed\n");
                release();
                deviceFailed = true;
                return false;
            }
            MTLDepthStencilDescriptor* dd = [[MTLDepthStencilDescriptor alloc] init];
            dd.depthCompareFunction = MTLCompareFunctionLessEqual;
            dd.depthWriteEnabled = YES;
            depthState = [device newDepthStencilStateWithDescriptor:dd];
            [dd release];
            MTLDepthStencilDescriptor* sdd = [[MTLDepthStencilDescriptor alloc] init];
            sdd.depthCompareFunction = MTLCompareFunctionAlways;
            sdd.depthWriteEnabled = NO;
            skyDepthState = [device newDepthStencilStateWithDescriptor:sdd];
            [sdd release];
            MTLDepthStencilDescriptor* shdd = [[MTLDepthStencilDescriptor alloc] init];
            shdd.depthCompareFunction = MTLCompareFunctionLessEqual;
            shdd.depthWriteEnabled = YES;
            shadowDepthState = [device newDepthStencilStateWithDescriptor:shdd];
            [shdd release];
            if (!depthState || !skyDepthState || !shadowDepthState) {
                release();
                deviceFailed = true;
                return false;
            }
            MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
            sd.minFilter = MTLSamplerMinMagFilterLinear;
            sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.mipFilter = MTLSamplerMipFilterLinear;
            sd.maxAnisotropy = 8;
            sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            sampler = [device newSamplerStateWithDescriptor:sd];
            [sd release];
            if (!sampler) {
                release();
                deviceFailed = true;
                return false;
            }
            MTLTextureDescriptor* wd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                             width:1
                                            height:1
                                         mipmapped:NO];
            wd.usage = MTLTextureUsageShaderRead;
            wd.storageMode = MTLStorageModeShared;
            whiteTex = [device newTextureWithDescriptor:wd];
            if (whiteTex) {
                const uint32_t white = 0xFFFFFFFFu;
                [whiteTex replaceRegion:MTLRegionMake2D(0, 0, 1, 1)
                            mipmapLevel:0
                              withBytes:&white
                            bytesPerRow:4];
            }
            if (!whiteTex) {
                release();
                deviceFailed = true;
                return false;
            }
            MTLTextureDescriptor* shd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                             width:1024
                                            height:1024
                                         mipmapped:NO];
            shd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            shd.storageMode = MTLStorageModePrivate;
            shadowTex = [device newTextureWithDescriptor:shd];
            if (!shadowTex) {
                release();
                deviceFailed = true;
                return false;
            }
        }
        return true;
    }

    MetalRenderTarget* ensureTarget(int w, int h, bool wantMsaa = false) {
        const bool msaaSupported = wantMsaa && [device supportsTextureSampleCount:4];
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(w)) << 32) |
            (static_cast<uint64_t>(msaaSupported ? 1u : 0u) << 31) |
            static_cast<uint32_t>(h);
        auto it = targets.find(key);
        if (it != targets.end()) return &it->second;
        if (targets.size() >= 8) {
            for (auto mit = targets.begin(); mit != targets.end(); ++mit) {
                if (mit->first == key) continue;
                releaseTarget(mit->second);
                targets.erase(mit);
                break;
            }
        }
        MetalRenderTarget t;
        @autoreleasepool {
            MTLTextureDescriptor* cd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                             width:static_cast<NSUInteger>(w)
                                            height:static_cast<NSUInteger>(h)
                                         mipmapped:NO];
            cd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
            cd.storageMode = MTLStorageModePrivate;
            t.color = [device newTextureWithDescriptor:cd];
            MTLTextureDescriptor* dd = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
                                             width:static_cast<NSUInteger>(w)
                                            height:static_cast<NSUInteger>(h)
                                         mipmapped:NO];
            dd.usage = MTLTextureUsageRenderTarget;
            dd.storageMode = MTLStorageModePrivate;
            if (msaaSupported) {
                dd.textureType = MTLTextureType2DMultisample;
                dd.sampleCount = 4;
                MTLTextureDescriptor* md = [MTLTextureDescriptor
                    texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                 width:static_cast<NSUInteger>(w)
                                                height:static_cast<NSUInteger>(h)
                                             mipmapped:NO];
                md.textureType = MTLTextureType2DMultisample;
                md.sampleCount = 4;
                md.usage = MTLTextureUsageRenderTarget;
                md.storageMode = MTLStorageModePrivate;
                t.msaaColor = [device newTextureWithDescriptor:md];
                t.samples = 4;
            } else {
                t.samples = 1;
            }
            t.depth = [device newTextureWithDescriptor:dd];
        }
        if (!t.color || !t.depth || (t.samples > 1 && !t.msaaColor)) {
            releaseTarget(t);
            return nullptr;
        }
        t.w = w;
        t.h = h;
        return &targets.emplace(key, t).first->second;
    }

    id<MTLTexture> uploadTexture(const TextureDesc& td) {
        if (!device || td.width <= 0 || td.height <= 0 || !td.bgra) return nil;
        const int stride = td.stride > 0 ? td.stride : td.width * 4;
        id<MTLTexture> tex = nil;
        @autoreleasepool {
            MTLTextureDescriptor* d = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                             width:static_cast<NSUInteger>(td.width)
                                            height:static_cast<NSUInteger>(td.height)
                                         mipmapped:YES];
            d.usage = MTLTextureUsageShaderRead;
            d.storageMode = MTLStorageModeShared;
            tex = [device newTextureWithDescriptor:d];
            if (tex) {
                [tex replaceRegion:MTLRegionMake2D(0, 0, td.width, td.height)
                       mipmapLevel:0
                         withBytes:td.bgra
                       bytesPerRow:static_cast<NSUInteger>(stride)];
                id<MTLCommandBuffer> cb = [queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
                if (blit) {
                    [blit generateMipmapsForTexture:tex];
                    [blit endEncoding];
                }
                [cb commit];
                [cb waitUntilCompleted];
            }
        }
        return tex;
    }

    id<MTLTexture> ensureGltfTexture(GltfTextureData& tex) {
        if (tex.metalTexture) return tex.metalTexture;
        if (tex.bgra.empty() || tex.width <= 0 || tex.height <= 0) return nil;
        TextureDesc td;
        td.width = tex.width;
        td.height = tex.height;
        td.stride = tex.width * 4;
        td.bgra = tex.bgra.data();
        tex.metalTexture = uploadTexture(td);
        return tex.metalTexture;
    }

    MetalMeshGpu* getMesh(const MeshDesc& desc) {
        const uint64_t key = meshKey(desc);
        auto it = meshes.find(key);
        if (it != meshes.end()) return &it->second;

        MeshData data;
        std::shared_ptr<GltfAsset> gltf;
        int gltfMesh = -1, gltfPrim = -1;
        if (desc.customMesh && !desc.customMesh->vertices.empty() &&
            !desc.customMesh->indices.empty()) {
            data.vertices = desc.customMesh->vertices;
            data.indices = desc.customMesh->indices;
        } else if (desc.shape == MeshShape::Gltf) {
            if (desc.assetPath.empty()) return nullptr;
            gltf = getGltfAsset(desc.assetPath);
            if (!gltf || !gltf->ok) return nullptr;
            if (desc.meshIndex < 0 || desc.meshIndex >= static_cast<int>(gltf->meshes.size()))
                return nullptr;
            const auto& prims = gltf->meshes[static_cast<size_t>(desc.meshIndex)];
            if (desc.primitiveIndex < 0 ||
                desc.primitiveIndex >= static_cast<int>(prims.size()))
                return nullptr;
            const GltfPrimitiveData& prim =
                prims[static_cast<size_t>(desc.primitiveIndex)];
            if (prim.mesh.vertices.empty() || prim.mesh.indices.empty()) return nullptr;
            data = prim.mesh;
            gltfMesh = desc.meshIndex;
            gltfPrim = desc.primitiveIndex;
        } else {
            data = makeMesh(desc);
        }
        if (data.vertices.empty() || data.indices.empty()) return nullptr;
        MetalMeshGpu gpu;
        @autoreleasepool {
            gpu.vb = [device newBufferWithBytes:data.vertices.data()
                                         length:data.vertices.size() * sizeof(Vertex)
                                        options:MTLResourceStorageModeShared];
            gpu.ib = [device newBufferWithBytes:data.indices.data()
                                         length:data.indices.size() * sizeof(uint32_t)
                                        options:MTLResourceStorageModeShared];
        }
        if (!gpu.vb || !gpu.ib) {
            if (gpu.vb) [gpu.vb release];
            if (gpu.ib) [gpu.ib release];
            return nullptr;
        }
        gpu.indexCount = static_cast<uint32_t>(data.indices.size());
        gpu.gltf = gltf;
        gpu.gltfMesh = gltfMesh;
        gpu.gltfPrimitive = gltfPrim;
        return &meshes.emplace(key, gpu).first->second;
    }

    void release() {
        releaseTargets();
        for (auto& [key, mesh] : meshes) {
            if (mesh.vb) [mesh.vb release];
            if (mesh.ib) [mesh.ib release];
            mesh.vb = nil;
            mesh.ib = nil;
            mesh.gltf.reset();
        }
        meshes.clear();
        {
            std::lock_guard<std::mutex> lock(gGltfMutex);
            for (auto& [path, asset] : gGltfCache) {
                if (!asset) continue;
                for (GltfTextureData& tex : asset->textures) {
                    if (tex.metalTexture) {
                        [tex.metalTexture release];
                        tex.metalTexture = nil;
                    }
                }
            }
            gGltfCache.clear();
        }
        if (shadowTex) {
            [shadowTex release];
            shadowTex = nil;
        }
        if (whiteTex) {
            [whiteTex release];
            whiteTex = nil;
        }
        if (sampler) {
            [sampler release];
            sampler = nil;
        }
        if (shadowDepthState) {
            [shadowDepthState release];
            shadowDepthState = nil;
        }
        if (skyDepthState) {
            [skyDepthState release];
            skyDepthState = nil;
        }
        if (depthState) {
            [depthState release];
            depthState = nil;
        }
        if (shadowPipeline) {
            [shadowPipeline release];
            shadowPipeline = nil;
        }
        if (skyPipelineMsaa) {
            [skyPipelineMsaa release];
            skyPipelineMsaa = nil;
        }
        if (skyPipeline) {
            [skyPipeline release];
            skyPipeline = nil;
        }
        if (pipelineMsaa) {
            [pipelineMsaa release];
            pipelineMsaa = nil;
        }
        if (pipeline) {
            [pipeline release];
            pipeline = nil;
        }
        if (queue) {
            [queue release];
            queue = nil;
        }
        if (device) {
            [device release];
            device = nil;
        }
        deviceFailed = false;
    }
};

MetalEngineState& metalState() {
    static MetalEngineState s;
    return s;
}

void shutdownMetal() {
    std::lock_guard<std::mutex> lock(renderMutex());
    metalState().release();
}

bool renderMetal(const RenderRequest& request, std::vector<uint8_t>& outBgra, int& outWidth,
                 int& outHeight) {
    if (request.width <= 0 || request.height <= 0) return false;
    @autoreleasepool {
        std::lock_guard<std::mutex> lock(renderMutex());
        MetalEngineState& s = metalState();
        if (!s.createDevice()) return false;

        const float scale = std::clamp(request.internalScale, 0.25f, 2.0f);
        const int rw =
            std::clamp(static_cast<int>(std::lround(request.width * scale)), 16, 4096);
        const int rh =
            std::clamp(static_cast<int>(std::lround(request.height * scale)), 16, 4096);
        MetalRenderTarget* target = s.ensureTarget(rw, rh, request.msaa);
        if (!target) return false;

        id<MTLTexture> envTex = nil;
        const bool hasEnv = request.environment.width > 0 &&
                            request.environment.height > 0 && request.environment.bgra;
        if (hasEnv) envTex = s.uploadTexture(request.environment);

        const Vec3 camPos{request.camera.position[0], request.camera.position[1],
                          request.camera.position[2]};
        const Vec3 camTarget{request.camera.target[0], request.camera.target[1],
                             request.camera.target[2]};
        const float aspect = static_cast<float>(rw) / static_cast<float>(rh);
        const Mat4 view = lookAtRH(camPos, camTarget, {0.0f, 1.0f, 0.0f});
        const Mat4 proj = perspectiveRH(request.camera.fovDeg, aspect, request.camera.nearZ,
                                        request.camera.farZ);
        const Mat4 viewProj = multiply(view, proj);

        float ambient[3] = {request.ambient, request.ambient, request.ambient};
        float lightPosType[8][4]{};
        float lightDirRange[8][4]{};
        float lightColorIntensity[8][4]{};
        float lightCone[8][4]{};
        bool lightCastShadow[8]{};
        int lightCount = 0;
        for (const LightDesc& light : request.lights) {
            if (light.type == LightType::Ambient) {
                for (int k = 0; k < 3; ++k)
                    ambient[k] +=
                        std::clamp(light.intensity, 0.0f, 8.0f) *
                        (k == 0 ? light.color.r : (k == 1 ? light.color.g : light.color.b));
                continue;
            }
            if (lightCount >= 8) break;
            const int li = lightCount++;
            lightCastShadow[li] = light.castShadow;
            lightPosType[li][0] = light.position[0];
            lightPosType[li][1] = light.position[1];
            lightPosType[li][2] = light.position[2];
            lightPosType[li][3] = static_cast<float>(static_cast<int>(light.type));
            const Vec3 dir =
                normalize({light.direction[0], light.direction[1], light.direction[2]});
            lightDirRange[li][0] = dir.x;
            lightDirRange[li][1] = dir.y;
            lightDirRange[li][2] = dir.z;
            lightDirRange[li][3] = std::max(0.01f, light.range);
            lightColorIntensity[li][0] = light.color.r;
            lightColorIntensity[li][1] = light.color.g;
            lightColorIntensity[li][2] = light.color.b;
            lightColorIntensity[li][3] = std::clamp(light.intensity, 0.0f, 16.0f);
            const float inner =
                std::clamp(light.coneInnerDeg, 1.0f, 89.0f) * 0.01745329252f;
            const float outer =
                std::clamp(light.coneOuterDeg, inner + 1.0f, 89.9f) * 0.01745329252f;
            lightCone[li][0] = std::cos(outer);
            lightCone[li][1] = std::cos(inner);
        }

        // Pick the first shadow-casting directional/spot light for the shadow map pass.
        Mat4 shadowViewProj = identity();
        int shadowLightIndex = -1;
        if (request.shadows) {
            Vec3 center{0.0f, 0.0f, 0.0f};
            float radius = 2.0f;
            if (!request.geometries.empty()) {
                Vec3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
                for (const GeometryDesc& g : request.geometries) {
                    const float ext = std::max(
                        0.5f, g.mesh.size * g.scale *
                                  std::max({g.scaleXYZ[0], g.scaleXYZ[1], g.scaleXYZ[2]}) *
                                  1.5f);
                    for (int k = 0; k < 3; ++k) {
                        mn.x = std::min(mn.x, g.position[0] - ext);
                        mn.y = std::min(mn.y, g.position[1] - ext);
                        mn.z = std::min(mn.z, g.position[2] - ext);
                        mx.x = std::max(mx.x, g.position[0] + ext);
                        mx.y = std::max(mx.y, g.position[1] + ext);
                        mx.z = std::max(mx.z, g.position[2] + ext);
                    }
                }
                center = {(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
                const Vec3 half{(mx.x - mn.x) * 0.5f, (mx.y - mn.y) * 0.5f,
                                (mx.z - mn.z) * 0.5f};
                radius = std::max(1.0f, std::sqrt(dot(half, half)));
            }
            for (int li = 0; li < lightCount; ++li) {
                if (!lightCastShadow[li]) continue;
                const int type = static_cast<int>(lightPosType[li][3] + 0.5f);
                if (type != 0 && type != 2) continue;
                const Vec3 dir{lightDirRange[li][0], lightDirRange[li][1],
                               lightDirRange[li][2]};
                if (type == 0) {
                    const Vec3 eye = center - dir * (radius * 3.0f + 5.0f);
                    const Vec3 up = std::fabs(dir.y) > 0.95f ? Vec3{0.0f, 0.0f, 1.0f}
                                                             : Vec3{0.0f, 1.0f, 0.0f};
                    const Mat4 lview = lookAtRH(eye, center, up);
                    const float halfExtent = radius * 1.25f + 0.5f;
                    const Mat4 lproj =
                        orthoRH(halfExtent, halfExtent, 0.1f, radius * 6.0f + 20.0f);
                    shadowViewProj = multiply(lview, lproj);
                } else {
                    const Vec3 eye{lightPosType[li][0], lightPosType[li][1],
                                   lightPosType[li][2]};
                    const Vec3 target = eye + dir * std::max(1.0f, lightDirRange[li][3]);
                    const Mat4 lview = lookAtRH(eye, target, {0.0f, 1.0f, 0.0f});
                    const float outerDeg =
                        std::acos(std::clamp(lightCone[li][0], -1.0f, 1.0f)) * 57.2957795f;
                    const Mat4 lproj = perspectiveRH(std::clamp(outerDeg * 2.0f, 10.0f, 150.0f),
                                                     1.0f, 0.05f,
                                                     std::max(1.0f, lightDirRange[li][3]));
                    shadowViewProj = multiply(lview, lproj);
                }
                shadowLightIndex = li;
                break;
            }
        }
        const bool shadowEnabled = shadowLightIndex >= 0;

        id<MTLCommandBuffer> commandBuffer = [s.queue commandBuffer];

        // Depth-only shadow pass (primitives and static glTF; skinned/morphed meshes cast no
        // shadow in this pass yet).
        if (shadowEnabled) {
            MTLRenderPassDescriptor* spass =
                [MTLRenderPassDescriptor renderPassDescriptor];
            spass.depthAttachment.texture = s.shadowTex;
            spass.depthAttachment.loadAction = MTLLoadActionClear;
            spass.depthAttachment.storeAction = MTLStoreActionStore;
            spass.depthAttachment.clearDepth = 1.0;
            id<MTLRenderCommandEncoder> senc =
                [commandBuffer renderCommandEncoderWithDescriptor:spass];
            if (!senc) {
                if (envTex) [envTex release];
                return false;
            }
            [senc setRenderPipelineState:s.shadowPipeline];
            [senc setDepthStencilState:s.shadowDepthState];
            [senc setCullMode:MTLCullModeNone];
            [senc setFrontFacingWinding:MTLWindingClockwise];
            for (const GeometryDesc& geo : request.geometries) {
                MetalMeshGpu* mesh = s.getMesh(geo.mesh);
                if (!mesh) continue;
                const Mat4 geoWorld = geometryWorldMatrix(geo);
                GltfAsset* gltfAsset = mesh->gltf.get();
                const GltfPrimitiveData* gltfPrim = nullptr;
                if (gltfAsset && mesh->gltfMesh >= 0 && mesh->gltfPrimitive >= 0 &&
                    mesh->gltfMesh < static_cast<int>(gltfAsset->meshes.size())) {
                    const auto& prims =
                        gltfAsset->meshes[static_cast<size_t>(mesh->gltfMesh)];
                    if (mesh->gltfPrimitive < static_cast<int>(prims.size()))
                        gltfPrim = &prims[static_cast<size_t>(mesh->gltfPrimitive)];
                }
                if (gltfPrim && (gltfPrim->skinned || gltfPrim->morphTargetCount > 0))
                    continue;
                std::vector<GltfNodeData> poseLocal;
                std::vector<Mat4> poseWorld;
                if (gltfAsset && !gltfAsset->nodes.empty())
                    evaluateGltfPose(*gltfAsset, geo.mesh.animationIndex, request.time,
                                     geo.mesh.animationSpeed, poseLocal, poseWorld);
                std::vector<int> instanceNodes;
                if (gltfAsset && mesh->gltfMesh >= 0 &&
                    mesh->gltfMesh < static_cast<int>(gltfAsset->meshNodes.size()))
                    instanceNodes =
                        gltfAsset->meshNodes[static_cast<size_t>(mesh->gltfMesh)];
                if (instanceNodes.empty()) instanceNodes.push_back(-1);
                for (const int nodeIndex : instanceNodes) {
                    Mat4 nodeWorld = identity();
                    if (nodeIndex >= 0 && nodeIndex < static_cast<int>(poseWorld.size()))
                        nodeWorld = poseWorld[static_cast<size_t>(nodeIndex)];
                    const Mat4 world = multiply(nodeWorld, geoWorld);
                    CBData shadowCb{};
                    std::memcpy(shadowCb.world, world.m, sizeof(world.m));
                    std::memcpy(shadowCb.viewProj, shadowViewProj.m,
                                sizeof(shadowViewProj.m));
                    [senc setVertexBytes:&shadowCb length:sizeof(CBData) atIndex:0];
                    [senc setVertexBuffer:mesh->vb offset:0 atIndex:1];
                    [senc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                     indexCount:mesh->indexCount
                                      indexType:MTLIndexTypeUInt32
                                    indexBuffer:mesh->ib
                              indexBufferOffset:0];
                }
            }
            [senc endEncoding];
        }

        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        const bool msaa = target->samples > 1 && s.pipelineMsaa && s.skyPipelineMsaa;
        pass.colorAttachments[0].texture = msaa ? target->msaaColor : target->color;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        if (msaa) {
            pass.colorAttachments[0].resolveTexture = target->color;
            pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
        } else {
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        }
        const float ca = std::clamp(request.clearColor.a, 0.0f, 1.0f);
        // BGRA8Unorm attachment: logical RGBA clear colour maps to B,G,R,A memory bytes.
        pass.colorAttachments[0].clearColor = MTLClearColorMake(
            std::clamp(request.clearColor.r, 0.0f, 1.0f) * ca,
            std::clamp(request.clearColor.g, 0.0f, 1.0f) * ca,
            std::clamp(request.clearColor.b, 0.0f, 1.0f) * ca, ca);
        pass.depthAttachment.texture = target->depth;
        pass.depthAttachment.loadAction = MTLLoadActionClear;
        pass.depthAttachment.storeAction = MTLStoreActionDontCare;
        pass.depthAttachment.clearDepth = 1.0;

        id<MTLRenderCommandEncoder> enc =
            [commandBuffer renderCommandEncoderWithDescriptor:pass];
        if (!enc) {
            if (envTex) [envTex release];
            return false;
        }
        [enc setRenderPipelineState:msaa ? s.pipelineMsaa : s.pipeline];
        [enc setDepthStencilState:s.depthState];
        [enc setCullMode:MTLCullModeNone];
        [enc setFrontFacingWinding:MTLWindingClockwise];
        [enc setFragmentSamplerState:s.sampler atIndex:0];

        // Sky / environment background pass (fullscreen triangle, no depth).
        if (hasEnv && request.environmentBackground) {
            CBData skyCb{};
            const Mat4 invVp = invert4(viewProj);
            std::memcpy(skyCb.invViewProj, invVp.m, sizeof(invVp.m));
            skyCb.cameraPos[0] = camPos.x;
            skyCb.cameraPos[1] = camPos.y;
            skyCb.cameraPos[2] = camPos.z;
            skyCb.cameraPos[3] = 1.0f;
            skyCb.envParams[0] = 1.0f;
            skyCb.envParams[1] = std::clamp(request.environmentIntensity, 0.0f, 8.0f);
            skyCb.envParams[2] = request.environmentRotationDeg * 0.01745329252f;
            skyCb.envParams[3] = 1.0f;
            skyCb.toneParams[0] = static_cast<float>(std::clamp(request.toneMap, 0, 2));
            skyCb.frameParams[0] = std::clamp(request.exposure, 0.05f, 8.0f);
            skyCb.fogColor[0] = request.fogColor.r;
            skyCb.fogColor[1] = request.fogColor.g;
            skyCb.fogColor[2] = request.fogColor.b;
            skyCb.fogColor[3] = 1.0f;
            skyCb.fogParams[0] = static_cast<float>(std::clamp(request.fogMode, 0, 3));
            skyCb.fogParams[1] = std::max(0.0f, request.fogDensity);
            skyCb.fogParams[2] = request.fogStart;
            skyCb.fogParams[3] = std::max(request.fogStart + 0.01f, request.fogEnd);
            skyCb.fogHeight[0] = std::max(0.0f, request.fogHeightFalloff);
            skyCb.fogHeight[1] = request.fogHeightBase;
            skyCb.fogHeight[2] = 0.0f;
            skyCb.fogHeight[3] = 0.0f;
            [enc setRenderPipelineState:msaa ? s.skyPipelineMsaa : s.skyPipeline];
            [enc setDepthStencilState:s.skyDepthState];
            [enc setVertexBytes:&skyCb length:sizeof(CBData) atIndex:0];
            [enc setFragmentBytes:&skyCb length:sizeof(CBData) atIndex:0];
            [enc setFragmentTexture:s.shadowTex atIndex:5];
            [enc setFragmentTexture:(hasEnv ? envTex : s.whiteTex) atIndex:6];
            [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [enc setRenderPipelineState:msaa ? s.pipelineMsaa : s.pipeline];
            [enc setDepthStencilState:s.depthState];
        }

        std::vector<id<MTLBuffer>> tempBuffers;
        for (const GeometryDesc& geo : request.geometries) {
            MetalMeshGpu* mesh = s.getMesh(geo.mesh);
            if (!mesh) continue;

            GltfAsset* gltfAsset = mesh->gltf.get();
            const GltfPrimitiveData* gltfPrim = nullptr;
            if (gltfAsset && mesh->gltfMesh >= 0 && mesh->gltfPrimitive >= 0 &&
                mesh->gltfMesh < static_cast<int>(gltfAsset->meshes.size())) {
                const auto& prims = gltfAsset->meshes[static_cast<size_t>(mesh->gltfMesh)];
                if (mesh->gltfPrimitive < static_cast<int>(prims.size()))
                    gltfPrim = &prims[static_cast<size_t>(mesh->gltfPrimitive)];
            }

            MaterialDesc mat = geo.material;
            if (geo.useAssetMaterial && gltfAsset) {
                if (gltfPrim && gltfPrim->materialIndex >= 0 &&
                    gltfPrim->materialIndex < static_cast<int>(gltfAsset->materials.size()))
                    mat = gltfAsset->materials[static_cast<size_t>(gltfPrim->materialIndex)];
                else {
                    mat = MaterialDesc{};
                    mat.useTexture = false;
                }
            }

            GltfAsset* mapAsset = nullptr;
            if (geo.useAssetMaterial && gltfAsset)
                mapAsset = gltfAsset;
            else if (!mat.gltfPath.empty()) {
                auto found = getGltfAsset(mat.gltfPath);
                mapAsset = found.get();
            }
            auto resolveTex = [&](int texIndex) -> id<MTLTexture> {
                if (!mapAsset || !mapAsset->ok || texIndex < 0 ||
                    texIndex >= static_cast<int>(mapAsset->textures.size()))
                    return nil;
                return s.ensureGltfTexture(mapAsset->textures[static_cast<size_t>(texIndex)]);
            };
            id<MTLTexture> baseTex = resolveTex(mat.gltfBaseColorTexture);
            id<MTLTexture> mrTex = resolveTex(mat.gltfMetallicRoughnessTexture);
            id<MTLTexture> normalTex = resolveTex(mat.gltfNormalTexture);
            id<MTLTexture> occTex = resolveTex(mat.gltfOcclusionTexture);
            id<MTLTexture> emissiveTex = resolveTex(mat.gltfEmissiveTexture);
            if (!mat.useTexture) baseTex = nil;

            id<MTLTexture> tempTex = nil;
            const bool hasNodeTexDesc = mat.useTexture && mat.texture.width > 0 &&
                                        mat.texture.height > 0 && mat.texture.bgra;
            if (hasNodeTexDesc) {
                baseTex = nil;
                tempTex = s.uploadTexture(mat.texture);
                if (tempTex) baseTex = tempTex;
            }
            id<MTLTexture> tempMapTex[4] = {nil, nil, nil, nil};
            auto applyNodeMap = [&](const TextureDesc& desc, id<MTLTexture>& tex, int slot) {
                if (desc.width <= 0 || desc.height <= 0 || !desc.bgra) return;
                id<MTLTexture> created = s.uploadTexture(desc);
                if (created) {
                    if (tempMapTex[slot]) [tempMapTex[slot] release];
                    tempMapTex[slot] = created;
                    tex = created;
                }
            };
            applyNodeMap(mat.metallicRoughnessTexture, mrTex, 0);
            applyNodeMap(mat.normalTexture, normalTex, 1);
            applyNodeMap(mat.occlusionTexture, occTex, 2);
            applyNodeMap(mat.emissiveTexture, emissiveTex, 3);
            const bool hasBaseTex = baseTex != nil;
            const bool hasMR = mrTex != nil;
            const bool hasNormal = normalTex != nil;
            const bool hasOcclusion = occTex != nil;
            const bool hasEmissive = emissiveTex != nil;
            id<MTLTexture> bound[7] = {hasBaseTex ? baseTex : s.whiteTex,
                                       hasMR ? mrTex : s.whiteTex,
                                       hasNormal ? normalTex : s.whiteTex,
                                       hasOcclusion ? occTex : s.whiteTex,
                                       hasEmissive ? emissiveTex : s.whiteTex,
                                       s.shadowTex,
                                       hasEnv ? envTex : s.whiteTex};
            [enc setFragmentTextures:bound withRange:NSMakeRange(0, 7)];

            const Mat4 geoWorld = geometryWorldMatrix(geo);

            std::vector<GltfNodeData> poseLocal;
            std::vector<Mat4> poseWorld;
            if (gltfAsset && !gltfAsset->nodes.empty()) {
                evaluateGltfPose(*gltfAsset, geo.mesh.animationIndex, request.time,
                                 geo.mesh.animationSpeed, poseLocal, poseWorld);
            }

            std::vector<int> instanceNodes;
            if (gltfAsset && mesh->gltfMesh >= 0 &&
                mesh->gltfMesh < static_cast<int>(gltfAsset->meshNodes.size())) {
                instanceNodes = gltfAsset->meshNodes[static_cast<size_t>(mesh->gltfMesh)];
            }
            if (instanceNodes.empty()) instanceNodes.push_back(-1);

            CBData baseCb{};
            std::memcpy(baseCb.viewProj, viewProj.m, sizeof(viewProj.m));
            baseCb.baseColor[0] = mat.baseColor.r;
            baseCb.baseColor[1] = mat.baseColor.g;
            baseCb.baseColor[2] = mat.baseColor.b;
            baseCb.baseColor[3] = mat.baseColor.a;
            baseCb.emissive[0] = mat.emissiveColor.r;
            baseCb.emissive[1] = mat.emissiveColor.g;
            baseCb.emissive[2] = mat.emissiveColor.b;
            baseCb.emissive[3] = 1.0f;
            baseCb.matParams[0] = std::clamp(mat.metallic, 0.0f, 1.0f);
            baseCb.matParams[1] = std::clamp(mat.roughness, 0.04f, 1.0f);
            baseCb.matParams[2] = std::clamp(mat.opacity, 0.01f, 1.0f);
            baseCb.matParams[3] = mat.unlit ? 1.0f : 0.0f;
            baseCb.cameraPos[0] = camPos.x;
            baseCb.cameraPos[1] = camPos.y;
            baseCb.cameraPos[2] = camPos.z;
            baseCb.cameraPos[3] = 1.0f;
            baseCb.ambient[0] = ambient[0];
            baseCb.ambient[1] = ambient[1];
            baseCb.ambient[2] = ambient[2];
            baseCb.ambient[3] = 1.0f;
            baseCb.frameParams[0] = std::clamp(request.exposure, 0.05f, 8.0f);
            baseCb.frameParams[1] = static_cast<float>(lightCount);
            baseCb.frameParams[2] = hasBaseTex ? 1.0f : 0.0f;
            baseCb.frameParams[3] = mat.alphaMask ? 1.0f : 0.0f;
            baseCb.mapParams[0] = hasMR ? 1.0f : 0.0f;
            baseCb.mapParams[1] = hasNormal ? 1.0f : 0.0f;
            baseCb.mapParams[2] = hasOcclusion ? 1.0f : 0.0f;
            baseCb.mapParams[3] = hasEmissive ? 1.0f : 0.0f;
            baseCb.textureParams[0] = mat.gltfNormalScale;
            baseCb.textureParams[1] = mat.gltfOcclusionStrength;
            baseCb.textureParams[2] = std::max(0.0f, mat.emission);
            baseCb.textureParams[3] = std::clamp(mat.alphaCutoff, 0.0f, 1.0f);
            std::memcpy(baseCb.lightViewProj, shadowViewProj.m, sizeof(shadowViewProj.m));
            const Mat4 invVp = invert4(viewProj);
            std::memcpy(baseCb.invViewProj, invVp.m, sizeof(invVp.m));
            baseCb.shadowParams[0] = shadowEnabled ? 1.0f : 0.0f;
            baseCb.shadowParams[1] = std::max(0.0001f, request.shadowBias);
            baseCb.shadowParams[2] = std::clamp(request.shadowStrength, 0.0f, 1.0f);
            baseCb.shadowParams[3] =
                shadowEnabled ? static_cast<float>(shadowLightIndex) : -1.0f;
            baseCb.envParams[0] = hasEnv ? 1.0f : 0.0f;
            baseCb.envParams[1] = std::clamp(request.environmentIntensity, 0.0f, 8.0f);
            baseCb.envParams[2] = request.environmentRotationDeg * 0.01745329252f;
            baseCb.envParams[3] = (hasEnv && request.environmentBackground) ? 1.0f : 0.0f;
            baseCb.toneParams[0] = static_cast<float>(std::clamp(request.toneMap, 0, 2));
            baseCb.fogColor[0] = request.fogColor.r;
            baseCb.fogColor[1] = request.fogColor.g;
            baseCb.fogColor[2] = request.fogColor.b;
            baseCb.fogColor[3] = 1.0f;
            baseCb.fogParams[0] = static_cast<float>(std::clamp(request.fogMode, 0, 3));
            baseCb.fogParams[1] = std::max(0.0f, request.fogDensity);
            baseCb.fogParams[2] = request.fogStart;
            baseCb.fogParams[3] = std::max(request.fogStart + 0.01f, request.fogEnd);
            baseCb.fogHeight[0] = std::max(0.0f, request.fogHeightFalloff);
            baseCb.fogHeight[1] = request.fogHeightBase;
            baseCb.fogHeight[2] = 0.0f;
            baseCb.fogHeight[3] = 0.0f;
            std::memcpy(baseCb.lightPosType, lightPosType, sizeof(lightPosType));
            std::memcpy(baseCb.lightDirRange, lightDirRange, sizeof(lightDirRange));
            std::memcpy(baseCb.lightColorIntensity, lightColorIntensity,
                        sizeof(lightColorIntensity));
            std::memcpy(baseCb.lightCone, lightCone, sizeof(lightCone));

            for (const int nodeIndex : instanceNodes) {
                Mat4 nodeWorld = identity();
                if (nodeIndex >= 0 && nodeIndex < static_cast<int>(poseWorld.size()))
                    nodeWorld = poseWorld[static_cast<size_t>(nodeIndex)];

                static const std::vector<Vertex> kEmptyVerts;
                const auto& rawVerts = gltfPrim ? gltfPrim->mesh.vertices : kEmptyVerts;
                std::vector<Vertex> morphedVerts;
                bool morphApplied = false;
                if (gltfPrim && gltfPrim->morphTargetCount > 0 && nodeIndex >= 0 &&
                    nodeIndex < static_cast<int>(poseLocal.size())) {
                    const auto& weights =
                        poseLocal[static_cast<size_t>(nodeIndex)].morphWeights;
                    const size_t targets = static_cast<size_t>(gltfPrim->morphTargetCount);
                    bool anyWeight = false;
                    for (size_t t = 0; t < targets; ++t) {
                        if (t < weights.size() && std::fabs(weights[t]) > 1e-6f) {
                            anyWeight = true;
                            break;
                        }
                    }
                    if (anyWeight && !rawVerts.empty()) {
                        morphedVerts = rawVerts;
                        const size_t vcount = rawVerts.size();
                        for (size_t t = 0; t < targets; ++t) {
                            const float w = t < weights.size() ? weights[t] : 0.0f;
                            if (std::fabs(w) <= 1e-6f) continue;
                            const size_t base = t * vcount * 3;
                            if (base + vcount * 3 > gltfPrim->morphPositions.size())
                                continue;
                            for (size_t vi = 0; vi < vcount; ++vi) {
                                const size_t pi = base + vi * 3;
                                Vertex& v = morphedVerts[vi];
                                v.x += w * gltfPrim->morphPositions[pi];
                                v.y += w * gltfPrim->morphPositions[pi + 1];
                                v.z += w * gltfPrim->morphPositions[pi + 2];
                                if (pi + 2 < gltfPrim->morphNormals.size()) {
                                    v.nx += w * gltfPrim->morphNormals[pi];
                                    v.ny += w * gltfPrim->morphNormals[pi + 1];
                                    v.nz += w * gltfPrim->morphNormals[pi + 2];
                                }
                            }
                        }
                        for (Vertex& v : morphedVerts) {
                            const Vec3 nn = normalize(Vec3{v.nx, v.ny, v.nz});
                            v.nx = nn.x;
                            v.ny = nn.y;
                            v.nz = nn.z;
                        }
                        morphApplied = true;
                    }
                }

                const bool skinned =
                    gltfAsset && gltfPrim && gltfPrim->skinned && nodeIndex >= 0 &&
                    nodeIndex < static_cast<int>(gltfAsset->nodes.size()) &&
                    gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex >= 0 &&
                    gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex <
                        static_cast<int>(gltfAsset->skins.size()) &&
                    !gltfPrim->skinJoints.empty() && !poseWorld.empty();

                Mat4 world;
                id<MTLBuffer> vertexBuffer = mesh->vb;
                std::vector<Vertex> dynamicVerts;
                if (skinned) {
                    const GltfSkinData& skin = gltfAsset->skins[static_cast<size_t>(
                        gltfAsset->nodes[static_cast<size_t>(nodeIndex)].skinIndex)];
                    std::vector<Mat4> skinMats(skin.joints.size(), identity());
                    for (size_t j = 0; j < skin.joints.size(); ++j) {
                        const int jointNode = skin.joints[j];
                        const Mat4 jointWorld =
                            (jointNode >= 0 && jointNode < static_cast<int>(poseWorld.size()))
                                ? poseWorld[static_cast<size_t>(jointNode)]
                                : identity();
                        const Mat4& ibm =
                            j < skin.inverseBind.size() ? skin.inverseBind[j] : identity();
                        skinMats[j] = multiply(ibm, jointWorld);
                    }
                    const auto& srcVerts = morphApplied ? morphedVerts : rawVerts;
                    std::vector<Vertex> skinnedVerts(srcVerts.size());
                    for (size_t vi = 0; vi < srcVerts.size(); ++vi) {
                        const Vertex& v = srcVerts[vi];
                        Vec3 pos{0.0f, 0.0f, 0.0f};
                        Vec3 nrm{0.0f, 0.0f, 0.0f};
                        for (int k = 0; k < 4; ++k) {
                            const float w =
                                gltfPrim->skinWeights[vi * 4 + static_cast<size_t>(k)];
                            if (w <= 1e-6f) continue;
                            const uint16_t jSlot =
                                gltfPrim->skinJoints[vi * 4 + static_cast<size_t>(k)];
                            if (jSlot >= skinMats.size()) continue;
                            const Mat4& sm = skinMats[jSlot];
                            const Vec3 tp = transformPoint(sm, Vec3{v.x, v.y, v.z});
                            const Vec3 tn = transformDir(sm, Vec3{v.nx, v.ny, v.nz});
                            pos = pos + tp * w;
                            nrm = nrm + tn * w;
                        }
                        const Vec3 nn = normalize(nrm);
                        skinnedVerts[vi] = {pos.x, pos.y, pos.z, nn.x, nn.y, nn.z, v.u, v.v};
                    }
                    dynamicVerts = std::move(skinnedVerts);
                    world = geoWorld; // skinned vertices are already in world space
                } else {
                    world = multiply(nodeWorld, geoWorld);
                    if (morphApplied) dynamicVerts = std::move(morphedVerts);
                }
                if (!dynamicVerts.empty()) {
                    id<MTLBuffer> dyn =
                        [s.device newBufferWithBytes:dynamicVerts.data()
                                              length:dynamicVerts.size() * sizeof(Vertex)
                                             options:MTLResourceStorageModeShared];
                    if (dyn) {
                        tempBuffers.push_back(dyn);
                        vertexBuffer = dyn;
                    }
                }

                CBData cb = baseCb;
                std::memcpy(cb.world, world.m, sizeof(world.m));
                [enc setVertexBytes:&cb length:sizeof(CBData) atIndex:0];
                [enc setFragmentBytes:&cb length:sizeof(CBData) atIndex:0];
                [enc setVertexBuffer:vertexBuffer offset:0 atIndex:1];
                [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                indexCount:mesh->indexCount
                                 indexType:MTLIndexTypeUInt32
                               indexBuffer:mesh->ib
                         indexBufferOffset:0];
            }

            if (tempTex) [tempTex release];
            for (int k = 0; k < 4; ++k) {
                if (tempMapTex[k]) [tempMapTex[k] release];
            }
        }
        [enc endEncoding];

        const NSUInteger bytesPerRow =
            ((static_cast<NSUInteger>(rw) * 4u + 255u) / 256u) * 256u;
        id<MTLBuffer> readBuf =
            [s.device newBufferWithLength:bytesPerRow * static_cast<NSUInteger>(rh)
                                  options:MTLResourceStorageModeShared];
        if (!readBuf) {
            if (envTex) [envTex release];
            for (id<MTLBuffer> b : tempBuffers) [b release];
            return false;
        }
        id<MTLBlitCommandEncoder> blit = [commandBuffer blitCommandEncoder];
        if (!blit) {
            if (envTex) [envTex release];
            [readBuf release];
            for (id<MTLBuffer> b : tempBuffers) [b release];
            return false;
        }
        [blit copyFromTexture:target->color
                  sourceSlice:0
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(static_cast<NSUInteger>(rw),
                                          static_cast<NSUInteger>(rh), 1)
                     toBuffer:readBuf
            destinationOffset:0
       destinationBytesPerRow:bytesPerRow
     destinationBytesPerImage:bytesPerRow * static_cast<NSUInteger>(rh)];
        [blit endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];
        if (envTex) [envTex release];
        const bool failed = commandBuffer.status == MTLCommandBufferStatusError;
        if (failed) {
            std::fprintf(stderr, "rona-3d(mtl): command buffer failed: %s\n",
                         commandBuffer.error
                             ? commandBuffer.error.localizedDescription.UTF8String
                             : "?");
        }
        outWidth = rw;
        outHeight = rh;
        outBgra.resize(static_cast<size_t>(rw) * static_cast<size_t>(rh) * 4);
        if (!failed) {
            const uint8_t* src = static_cast<const uint8_t*>(readBuf.contents);
            for (int y = 0; y < rh; ++y) {
                std::memcpy(outBgra.data() + static_cast<size_t>(y) * rw * 4,
                            src + static_cast<size_t>(y) * bytesPerRow,
                            static_cast<size_t>(rw) * 4);
            }
        }
        [readBuf release];
        for (id<MTLBuffer> b : tempBuffers) [b release];
        if (failed) return false;

        if (std::getenv("RONA_3D_DEBUG")) {
            static int lastW = -1, lastH = -1;
            static double lastTime = -1000.0;
            if (rw != lastW || rh != lastH || std::fabs(request.time - lastTime) >= 1.0) {
                lastW = rw;
                lastH = rh;
                lastTime = request.time;
                size_t nonzero = 0;
                uint64_t hash = 1469598103934665603ull;
                for (size_t i = 0; i + 3 < outBgra.size(); i += 4) {
                    if (outBgra[i] || outBgra[i + 1] || outBgra[i + 2] || outBgra[i + 3])
                        ++nonzero;
                    hash ^= static_cast<uint64_t>(outBgra[i]) |
                            (static_cast<uint64_t>(outBgra[i + 1]) << 8) |
                            (static_cast<uint64_t>(outBgra[i + 2]) << 16);
                    hash *= 1099511628211ull;
                }
                const size_t mid = (static_cast<size_t>(rh / 2) * rw + rw / 2) * 4;
                std::fprintf(stderr,
                             "rona-3d: rendered %dx%d time=%.2f pixels_nonzero=%zu "
                             "mid=(%u,%u,%u,%u) hash=%llx\n",
                             rw, rh, request.time, nonzero, outBgra[mid], outBgra[mid + 1],
                             outBgra[mid + 2], outBgra[mid + 3],
                             static_cast<unsigned long long>(hash));
            }
        }
        return true;
    }
}
