#include "rona/platform/spout_sender.h"

#include <utility>

#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
#include <d3d11.h>
#include <d3dcompiler.h>
#include <graphics/graphics.h>
#include "SpoutDX.h"
#endif

namespace rona::platform {

#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
namespace {

// Fullscreen triangle that copies the composition texture into a BGRA8 target.
// A direct CopyResource cannot be used because OBS canvas textures are typeless
// (DXGI_FORMAT_R8G8B8A8_TYPELESS), which Spout's copy silently leaves black.
const char kConvertHlsl[] = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id == 1) ? 2.0 : 0.0, (id == 2) ? 2.0 : 0.0);
    o.uv = p;
    o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    return o;
}

Texture2D srcTex : register(t0);
SamplerState srcSmp : register(s0);

float4 PSMain(VSOut i) : SV_Target {
    float4 c = srcTex.Sample(srcSmp, i.uv);
    return float4(c.r, c.g, c.b, 1.0);
}
)";

bool compileShader(const char* entry, const char* target, ID3DBlob** blob) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(kConvertHlsl, sizeof(kConvertHlsl) - 1, "rona_spout.hlsl",
                                  nullptr, nullptr, entry, target,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    if (errors) errors->Release();
    return SUCCEEDED(hr) && *blob != nullptr;
}

DXGI_FORMAT sourceViewFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default:
        return format;
    }
}

bool isSupportedViewFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return true;
    default:
        return false;
    }
}

} // namespace
#endif

struct SpoutSender::Impl {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    spoutDX sender;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11DepthStencilState* depthOff = nullptr;
    ID3D11BlendState* blendOpaque = nullptr;
    ID3D11Texture2D* convertTexture = nullptr;
    ID3D11RenderTargetView* convertRtv = nullptr;
    int convertWidth = 0;
    int convertHeight = 0;
    DXGI_FORMAT convertFormat = DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D* sourceTexture = nullptr;
    ID3D11ShaderResourceView* sourceView = nullptr;
    DXGI_FORMAT sourceFormat = DXGI_FORMAT_UNKNOWN;

    bool ensurePipeline(ID3D11Device* newDevice);
    bool ensureConvertTarget(int width, int height, DXGI_FORMAT format);
    bool convert(ID3D11Texture2D* source, int width, int height);
    void releaseGraphics();
#endif
    bool open = false;
    std::string openName;
    int width = 0;
    int height = 0;
    unsigned long long frames = 0;
};

SpoutSender& SpoutSender::instance() {
    // Intentionally process-lifetime: static destruction would run after libobs tears
    // down its D3D11 device, and releasing Spout/DirectX resources then is unsafe.
    static SpoutSender* sender = new SpoutSender();
    return *sender;
}

bool SpoutSender::supported() {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    return true;
#else
    return false;
#endif
}

SpoutSender::~SpoutSender() {
    std::lock_guard<std::mutex> lock(mutex_);
    closeLocked();
    delete impl_;
    impl_ = nullptr;
}

void SpoutSender::configure(bool enabled, const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
    std::string trimmed = name;
    const auto first = trimmed.find_first_not_of(" \t\r\n");
    const auto last = trimmed.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) {
        trimmed.clear();
    } else {
        trimmed = trimmed.substr(first, last - first + 1);
    }
    requestedName_ = trimmed.empty() ? std::string("Rona Output") : std::move(trimmed);
    lastError_.clear();
    // The actual release happens on the render thread in send() when !enabled_.
}

void SpoutSender::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = false;
    lastError_.clear();
}

bool SpoutSender::send(gs_texture_t* texture, int width, int height) {
    std::lock_guard<std::mutex> lock(mutex_);
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    if (!enabled_) {
        closeLocked();
        return false;
    }
    if (!texture || width <= 0 || height <= 0) return false;
    if (!impl_) impl_ = new Impl();
    auto* device = static_cast<ID3D11Device*>(gs_get_device_obj());
    if (!device) {
        lastError_ = "No DirectX 11 device";
        closeLocked();
        return false;
    }
    auto* source = static_cast<ID3D11Texture2D*>(gs_texture_get_obj(texture));
    if (!source) {
        lastError_ = "Composition texture is not a DirectX 11 texture";
        return false;
    }
    if (!impl_->open || impl_->openName != requestedName_) {
        // Release the previous sender as well as any device-specific converter state;
        // the OBS device may be different after a graphics reset.
        closeLocked();
        if (!impl_->ensurePipeline(device)) {
            lastError_ = "Spout could not initialise the DirectX 11 converter";
            return false;
        }
        if (!impl_->sender.OpenDirectX11(device)) {
            lastError_ = "Spout could not open the DirectX 11 device";
            impl_->releaseGraphics();
            return false;
        }
        if (!impl_->sender.SetSenderName(requestedName_.c_str())) {
            impl_->sender.CloseDirectX11();
            impl_->releaseGraphics();
            lastError_ = "Spout rejected the sender name";
            return false;
        }
        impl_->open = true;
        impl_->openName = requestedName_;
    }
    if (!impl_->convert(source, width, height)) {
        lastError_ = "Spout texture conversion failed";
        return false;
    }
    if (!impl_->sender.SendTexture(impl_->convertTexture)) {
        lastError_ = "Spout SendTexture failed";
        return false;
    }
    impl_->width = width;
    impl_->height = height;
    ++impl_->frames;
    lastError_.clear();
    return true;
#else
    (void)texture;
    (void)width;
    (void)height;
    closeLocked();
    return false;
#endif
}

void SpoutSender::closeLocked() {
#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)
    if (impl_) {
        if (impl_->open) {
            impl_->sender.ReleaseSender();
            impl_->sender.CloseDirectX11();
        }
        impl_->releaseGraphics();
    }
#endif
    if (impl_) {
        impl_->open = false;
        impl_->openName.clear();
    }
}

SpoutSender::Status SpoutSender::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Status result;
    result.supported = supported();
    result.enabled = enabled_;
    result.name = requestedName_;
    result.error = lastError_;
    if (impl_) {
        result.active = impl_->open && enabled_;
        if (result.active) {
            result.name = impl_->openName;
            result.width = impl_->width;
            result.height = impl_->height;
            result.frames = impl_->frames;
        }
    }
    return result;
}

#if defined(RONA_HAVE_SPOUT) && defined(_WIN32)

bool SpoutSender::Impl::ensurePipeline(ID3D11Device* newDevice) {
    if (device && device != newDevice) releaseGraphics();
    if (device == newDevice && vs && ps && sampler && rasterizer && depthOff && blendOpaque)
        return true;
    releaseGraphics();
    if (!newDevice) return false;
    device = newDevice;
    device->GetImmediateContext(&context);
    if (!context) {
        releaseGraphics();
        return false;
    }

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    const bool compiled = compileShader("VSMain", "vs_5_0", &vsBlob) &&
                          compileShader("PSMain", "ps_5_0", &psBlob);
    if (compiled) {
        device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr,
                                   &vs);
        device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr,
                                  &ps);
    }
    if (vsBlob) vsBlob->Release();
    if (psBlob) psBlob->Release();
    if (!vs || !ps) {
        releaseGraphics();
        return false;
    }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    device->CreateSamplerState(&sd, &sampler);

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    rd.ScissorEnable = FALSE;
    device->CreateRasterizerState(&rd, &rasterizer);

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    device->CreateDepthStencilState(&dsd, &depthOff);

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device->CreateBlendState(&bd, &blendOpaque);

    if (!sampler || !rasterizer || !depthOff || !blendOpaque) {
        releaseGraphics();
        return false;
    }
    return true;
}

bool SpoutSender::Impl::ensureConvertTarget(int newWidth, int newHeight,
                                            DXGI_FORMAT newFormat) {
    if (convertTexture && convertWidth == newWidth && convertHeight == newHeight &&
        convertFormat == newFormat)
        return true;
    if (convertRtv) {
        convertRtv->Release();
        convertRtv = nullptr;
    }
    if (convertTexture) {
        convertTexture->Release();
        convertTexture = nullptr;
    }
    convertWidth = convertHeight = 0;
    convertFormat = DXGI_FORMAT_UNKNOWN;
    if (!device) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(newWidth);
    td.Height = static_cast<UINT>(newHeight);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = newFormat;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &convertTexture))) {
        convertTexture = nullptr;
        return false;
    }
    if (FAILED(device->CreateRenderTargetView(convertTexture, nullptr, &convertRtv))) {
        convertTexture->Release();
        convertTexture = nullptr;
        return false;
    }
    convertWidth = newWidth;
    convertHeight = newHeight;
    convertFormat = newFormat;
    return true;
}

bool SpoutSender::Impl::convert(ID3D11Texture2D* source, int width, int height) {
    if (!device || !context || !source) return false;

    D3D11_TEXTURE2D_DESC sd{};
    source->GetDesc(&sd);
    const DXGI_FORMAT viewFormat = sourceViewFormat(sd.Format);
    if (!isSupportedViewFormat(viewFormat)) return false;

    const bool srgb = viewFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                      viewFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const DXGI_FORMAT targetFormat =
        srgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (!ensureConvertTarget(width, height, targetFormat)) return false;

    if (!sourceView || sourceTexture != source || sourceFormat != viewFormat) {
        if (sourceView) {
            sourceView->Release();
            sourceView = nullptr;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = viewFormat;
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(source, &srv, &sourceView))) {
            sourceView = nullptr;
            sourceTexture = nullptr;
            sourceFormat = DXGI_FORMAT_UNKNOWN;
            return false;
        }
        sourceTexture = source;
        sourceFormat = viewFormat;
    }

    // Save every pipeline slot this blit touches, then restore it byte-for-byte so
    // libobs' own graphics state cache stays valid.
    ID3D11InputLayout* oldInputLayout = nullptr;
    context->IAGetInputLayout(&oldInputLayout);
    D3D11_PRIMITIVE_TOPOLOGY oldTopology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    context->IAGetPrimitiveTopology(&oldTopology);

    ID3D11VertexShader* oldVs = nullptr;
    context->VSGetShader(&oldVs, nullptr, nullptr);
    ID3D11PixelShader* oldPs = nullptr;
    context->PSGetShader(&oldPs, nullptr, nullptr);

    ID3D11SamplerState* oldSampler = nullptr;
    context->PSGetSamplers(0, 1, &oldSampler);
    ID3D11ShaderResourceView* oldSrv = nullptr;
    context->PSGetShaderResources(0, 1, &oldSrv);

    UINT viewportCount = 16;
    D3D11_VIEWPORT oldViewports[16]{};
    context->RSGetViewports(&viewportCount, oldViewports);
    ID3D11RasterizerState* oldRasterizer = nullptr;
    context->RSGetState(&oldRasterizer);

    ID3D11RenderTargetView* oldRtvs[8]{};
    ID3D11DepthStencilView* oldDsv = nullptr;
    context->OMGetRenderTargets(8, oldRtvs, &oldDsv);
    ID3D11DepthStencilState* oldDepthState = nullptr;
    UINT oldStencilRef = 0;
    context->OMGetDepthStencilState(&oldDepthState, &oldStencilRef);
    ID3D11BlendState* oldBlendState = nullptr;
    FLOAT oldBlendFactor[4]{};
    UINT oldSampleMask = 0;
    context->OMGetBlendState(&oldBlendState, oldBlendFactor, &oldSampleMask);

    ID3D11GeometryShader* oldGs = nullptr;
    context->GSGetShader(&oldGs, nullptr, nullptr);

    // Switch the output merger and rasterizer first: binding the source as a shader
    // resource while it is still the active render target would drop/corrupt the SRV.
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<FLOAT>(width);
    vp.Height = static_cast<FLOAT>(height);
    vp.MaxDepth = 1.0f;
    context->OMSetRenderTargets(1, &convertRtv, nullptr);
    context->OMSetDepthStencilState(depthOff, 0);
    context->OMSetBlendState(blendOpaque, oldBlendFactor, 0xFFFFFFFF);
    context->RSSetState(rasterizer);
    context->RSSetViewports(1, &vp);

    context->GSSetShader(nullptr, nullptr, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->PSSetSamplers(0, 1, &sampler);
    context->PSSetShaderResources(0, 1, &sourceView);
    context->Draw(3, 0);

    // Restore the pipeline state saved above.
    ID3D11ShaderResourceView* nullSrv = nullptr;
    context->PSSetShaderResources(0, 1, &nullSrv);
    context->PSSetShaderResources(0, 1, &oldSrv);
    context->PSSetSamplers(0, 1, &oldSampler);
    context->PSSetShader(oldPs, nullptr, 0);
    context->GSSetShader(oldGs, nullptr, 0);
    context->VSSetShader(oldVs, nullptr, 0);
    context->IASetPrimitiveTopology(oldTopology);
    context->IASetInputLayout(oldInputLayout);
    context->OMSetBlendState(oldBlendState, oldBlendFactor, oldSampleMask);
    context->OMSetDepthStencilState(oldDepthState, oldStencilRef);
    context->OMSetRenderTargets(8, oldRtvs, oldDsv);
    context->RSSetState(oldRasterizer);
    context->RSSetViewports(viewportCount, oldViewports);

    if (oldInputLayout) oldInputLayout->Release();
    if (oldVs) oldVs->Release();
    if (oldPs) oldPs->Release();
    if (oldGs) oldGs->Release();
    if (oldSampler) oldSampler->Release();
    if (oldSrv) oldSrv->Release();
    if (oldRasterizer) oldRasterizer->Release();
    for (ID3D11RenderTargetView* rtv : oldRtvs)
        if (rtv) rtv->Release();
    if (oldDsv) oldDsv->Release();
    if (oldDepthState) oldDepthState->Release();
    if (oldBlendState) oldBlendState->Release();
    return true;
}

void SpoutSender::Impl::releaseGraphics() {
    if (sourceView) {
        sourceView->Release();
        sourceView = nullptr;
    }
    sourceTexture = nullptr;
    sourceFormat = DXGI_FORMAT_UNKNOWN;
    if (convertRtv) {
        convertRtv->Release();
        convertRtv = nullptr;
    }
    if (convertTexture) {
        convertTexture->Release();
        convertTexture = nullptr;
    }
    convertWidth = convertHeight = 0;
    convertFormat = DXGI_FORMAT_UNKNOWN;
    if (blendOpaque) {
        blendOpaque->Release();
        blendOpaque = nullptr;
    }
    if (depthOff) {
        depthOff->Release();
        depthOff = nullptr;
    }
    if (rasterizer) {
        rasterizer->Release();
        rasterizer = nullptr;
    }
    if (sampler) {
        sampler->Release();
        sampler = nullptr;
    }
    if (ps) {
        ps->Release();
        ps = nullptr;
    }
    if (vs) {
        vs->Release();
        vs = nullptr;
    }
    if (context) {
        context->Release();
        context = nullptr;
    }
    device = nullptr;
}

#endif

} // namespace rona::platform
