#include "rona/ui/raw_presenter.h"

#if defined(_WIN32)
#include <d3d11.h>
#include <d3dcompiler.h>
#include <graphics/graphics.h>
#endif

namespace rona::ui {

#if defined(_WIN32)
namespace {

const char kBlitHlsl[] = R"(
cbuffer Params : register(b0) {
    float4 region; // x, y, w, h in window pixels (top-left origin)
    float4 bg;     // background RGBA
    float4 window; // view width, height, 0, 0
};

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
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
    float2 px = i.uv * window.xy;
    float2 uv = (px - region.xy) / max(region.zw, float2(1.0, 1.0));
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
        return float4(bg.rgb, 1.0);
    float4 c = srcTex.Sample(srcSmp, uv);
    return float4(c.rgb, 1.0);
}
)";

struct BlitParams {
    float region[4];
    float bg[4];
    float window[4];
};

DXGI_FORMAT sourceViewFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return format;
    }
}

bool compileShader(const char* entry, const char* target, ID3DBlob** blob) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(kBlitHlsl, sizeof(kBlitHlsl) - 1, "rona_display.hlsl", nullptr,
                                  nullptr, entry, target, 0, 0, blob, &errors);
    if (errors) errors->Release();
    return SUCCEEDED(hr) && blob && *blob;
}

/// Device-wide blit pipeline shared by all raw presenters. Process-lifetime on purpose:
/// releasing it during static destruction would touch a D3D11 device libobs may already own.
struct BlitPipeline {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11DepthStencilState* depthOff = nullptr;
    ID3D11BlendState* blendOpaque = nullptr;
    ID3D11Buffer* params = nullptr;

    bool ensure(ID3D11Device* newDevice) {
        if (device == newDevice && vs && ps && params) return true;
        release();
        if (!newDevice) return false;
        device = newDevice;
        device->GetImmediateContext(&context);
        if (!context) {
            release();
            return false;
        }
        ID3DBlob* vsBlob = nullptr;
        ID3DBlob* psBlob = nullptr;
        const bool compiled =
            compileShader("VSMain", "vs_4_0", &vsBlob) && compileShader("PSMain", "ps_4_0", &psBlob);
        if (compiled) {
            device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
            device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);
        }
        if (vsBlob) vsBlob->Release();
        if (psBlob) psBlob->Release();
        if (!vs || !ps) {
            release();
            return false;
        }

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MinLOD = 0.0f;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        device->CreateSamplerState(&sd, &sampler);

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        device->CreateRasterizerState(&rd, &rasterizer);

        D3D11_DEPTH_STENCIL_DESC dsd{};
        dsd.DepthEnable = FALSE;
        dsd.StencilEnable = FALSE;
        device->CreateDepthStencilState(&dsd, &depthOff);

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        device->CreateBlendState(&bd, &blendOpaque);

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(BlitParams);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device->CreateBuffer(&cbd, nullptr, &params);

        if (!sampler || !rasterizer || !depthOff || !blendOpaque || !params) {
            release();
            return false;
        }
        return true;
    }

    void release() {
        auto drop = [](auto*& ptr) {
            if (ptr) {
                ptr->Release();
                ptr = nullptr;
            }
        };
        drop(params);
        drop(blendOpaque);
        drop(depthOff);
        drop(rasterizer);
        drop(sampler);
        drop(ps);
        drop(vs);
        drop(context);
        device = nullptr;
    }
};

BlitPipeline& blitPipeline() {
    static BlitPipeline* pipeline = new BlitPipeline();
    return *pipeline;
}

struct StateSnapshot {
    ID3D11InputLayout* inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11Buffer* psCb = nullptr;
    UINT viewportCount = 16;
    D3D11_VIEWPORT viewports[16]{};
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11RenderTargetView* rtvs[8]{};
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11DepthStencilState* depthState = nullptr;
    UINT stencilRef = 0;
    ID3D11BlendState* blendState = nullptr;
    FLOAT blendFactor[4]{};
    UINT sampleMask = 0;

    void save(ID3D11DeviceContext* context) {
        context->IAGetInputLayout(&inputLayout);
        context->IAGetPrimitiveTopology(&topology);
        context->VSGetShader(&vs, nullptr, nullptr);
        context->PSGetShader(&ps, nullptr, nullptr);
        context->GSGetShader(&gs, nullptr, nullptr);
        context->PSGetSamplers(0, 1, &sampler);
        context->PSGetShaderResources(0, 1, &srv);
        context->PSGetConstantBuffers(0, 1, &psCb);
        context->RSGetViewports(&viewportCount, viewports);
        context->RSGetState(&rasterizer);
        context->OMGetRenderTargets(8, rtvs, &dsv);
        context->OMGetDepthStencilState(&depthState, &stencilRef);
        context->OMGetBlendState(&blendState, blendFactor, &sampleMask);
    }

    void restore(ID3D11DeviceContext* context) {
        ID3D11ShaderResourceView* nullSrv = nullptr;
        context->PSSetShaderResources(0, 1, &nullSrv);
        context->PSSetShaderResources(0, 1, &srv);
        context->PSSetSamplers(0, 1, &sampler);
        context->PSSetConstantBuffers(0, 1, &psCb);
        context->PSSetShader(ps, nullptr, 0);
        context->GSSetShader(gs, nullptr, 0);
        context->VSSetShader(vs, nullptr, 0);
        context->IASetPrimitiveTopology(topology);
        context->IASetInputLayout(inputLayout);
        context->OMSetBlendState(blendState, blendFactor, sampleMask);
        context->OMSetDepthStencilState(depthState, stencilRef);
        context->OMSetRenderTargets(8, rtvs, dsv);
        context->RSSetState(rasterizer);
        context->RSSetViewports(viewportCount, viewports);
        release();
    }

    void release() {
        auto drop = [](auto*& ptr) {
            if (ptr) {
                ptr->Release();
                ptr = nullptr;
            }
        };
        drop(inputLayout);
        drop(vs);
        drop(ps);
        drop(gs);
        drop(sampler);
        drop(srv);
        drop(psCb);
        drop(rasterizer);
        for (ID3D11RenderTargetView*& rtv : rtvs) drop(rtv);
        drop(dsv);
        drop(depthState);
        drop(blendState);
    }
};

} // namespace

struct RawWindowPresenter::Impl {
    void* hwnd = nullptr;
    int width = 0;
    int height = 0;
    IDXGISwapChain* swap = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Device* device = nullptr;

    void dropSwap() {
        if (rtv) {
            rtv->Release();
            rtv = nullptr;
        }
        if (swap) {
            swap->Release();
            swap = nullptr;
        }
        device = nullptr;
        width = height = 0;
    }

    bool acquireBackbuffer() {
        ID3D11Texture2D* back = nullptr;
        if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                   reinterpret_cast<void**>(&back))) ||
            !back) {
            back = nullptr;
            return false;
        }
        const HRESULT hr = device->CreateRenderTargetView(back, nullptr, &rtv);
        back->Release();
        return SUCCEEDED(hr) && rtv != nullptr;
    }

    bool createSwap(void* newHwnd, ID3D11Device* newDevice, int w, int h) {
        dropSwap();
        hwnd = newHwnd;
        device = newDevice;
        if (!device || !hwnd || w <= 0 || h <= 0) return false;

        IDXGIDevice* dxgiDevice = nullptr;
        if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice),
                                          reinterpret_cast<void**>(&dxgiDevice))) ||
            !dxgiDevice)
            return false;
        IDXGIAdapter* adapter = nullptr;
        dxgiDevice->GetAdapter(&adapter);
        dxgiDevice->Release();
        if (!adapter) return false;
        IDXGIFactory* factory = nullptr;
        const HRESULT parentHr =
            adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory));
        adapter->Release();
        if (FAILED(parentHr) || !factory) return false;

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferDesc.Width = static_cast<UINT>(w);
        sd.BufferDesc.Height = static_cast<UINT>(h);
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.OutputWindow = static_cast<HWND>(hwnd);
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Flags = 0;

        const HRESULT hr = factory->CreateSwapChain(device, &sd, &swap);
        factory->MakeWindowAssociation(static_cast<HWND>(hwnd), DXGI_MWA_NO_ALT_ENTER);
        factory->Release();
        if (FAILED(hr) || !swap) {
            dropSwap();
            return false;
        }

        if (!acquireBackbuffer()) {
            dropSwap();
            return false;
        }
        width = w;
        height = h;
        return true;
    }

    bool resize(int w, int h) {
        if (!swap || w <= 0 || h <= 0) return false;
        if (w == width && h == height) return true;
        if (rtv) {
            rtv->Release();
            rtv = nullptr;
        }
        const HRESULT hr = swap->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h),
                                               DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr) || !acquireBackbuffer()) {
            dropSwap();
            return false;
        }
        width = w;
        height = h;
        return true;
    }
};

RawWindowPresenter::RawWindowPresenter() : impl_(new Impl()) {}
RawWindowPresenter::~RawWindowPresenter() {
    release();
    delete impl_;
    impl_ = nullptr;
}

bool RawWindowPresenter::create(void* hwnd, int width, int height) {
    if (!impl_) return false;
    auto* device = static_cast<ID3D11Device*>(gs_get_device_obj());
    if (!device) return false;
    BlitPipeline& pipeline = blitPipeline();
    if (!pipeline.ensure(device)) return false;
    return impl_->createSwap(hwnd, device, width, height);
}

bool RawWindowPresenter::resize(int width, int height) {
    if (!impl_ || !impl_->swap) return false;
    return impl_->resize(width, height);
}

void RawWindowPresenter::release() {
    if (impl_) impl_->dropSwap();
}

bool RawWindowPresenter::valid() const {
    return impl_ && impl_->swap && impl_->rtv;
}

int RawWindowPresenter::width() const {
    return impl_ ? impl_->width : 0;
}

int RawWindowPresenter::height() const {
    return impl_ ? impl_->height : 0;
}

bool RawWindowPresenter::present(void* gsTexture, float regionX, float regionY, float regionW,
                                 float regionH, int viewW, int viewH, uint32_t backgroundArgb) {
    if (!impl_ || !impl_->swap || !impl_->rtv || !gsTexture || viewW <= 0 || viewH <= 0)
        return false;
    auto* device = static_cast<ID3D11Device*>(gs_get_device_obj());
    if (!device) return false;
    if (impl_->device != device) {
        // The OBS device was rebuilt; the old swap chain belongs to the old device.
        void* hwnd = impl_->hwnd;
        const int w = impl_->width;
        const int h = impl_->height;
        if (!impl_->createSwap(hwnd, device, w, h)) return false;
    }
    BlitPipeline& pipeline = blitPipeline();
    if (!pipeline.ensure(device)) return false;

    auto* source =
        static_cast<ID3D11Texture2D*>(gs_texture_get_obj(static_cast<gs_texture_t*>(gsTexture)));
    if (!source) return false;
    D3D11_TEXTURE2D_DESC sd{};
    source->GetDesc(&sd);
    const DXGI_FORMAT viewFormat = sourceViewFormat(sd.Format);
    switch (viewFormat) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        break;
    default:
        return false;
    }

    ID3D11ShaderResourceView* srv = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = viewFormat;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateShaderResourceView(source, &srvDesc, &srv)) || !srv) return false;

    BlitParams params{};
    params.region[0] = regionX;
    params.region[1] = regionY;
    params.region[2] = regionW;
    params.region[3] = regionH;
    params.bg[0] = static_cast<float>((backgroundArgb >> 16) & 0xFFu) / 255.0f;
    params.bg[1] = static_cast<float>((backgroundArgb >> 8) & 0xFFu) / 255.0f;
    params.bg[2] = static_cast<float>(backgroundArgb & 0xFFu) / 255.0f;
    params.bg[3] = 1.0f;
    params.window[0] = static_cast<float>(viewW);
    params.window[1] = static_cast<float>(viewH);
    params.window[2] = 0.0f;
    params.window[3] = 0.0f;

    ID3D11DeviceContext* context = pipeline.context;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(pipeline.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        srv->Release();
        return false;
    }
    *static_cast<BlitParams*>(mapped.pData) = params;
    context->Unmap(pipeline.params, 0);

    StateSnapshot state;
    state.save(context);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<FLOAT>(impl_->width);
    vp.Height = static_cast<FLOAT>(impl_->height);
    vp.MaxDepth = 1.0f;
    const FLOAT neutralBlendFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    context->OMSetRenderTargets(1, &impl_->rtv, nullptr);
    context->OMSetDepthStencilState(pipeline.depthOff, 0);
    context->OMSetBlendState(pipeline.blendOpaque, neutralBlendFactor, 0xFFFFFFFF);
    context->RSSetState(pipeline.rasterizer);
    context->RSSetViewports(1, &vp);
    context->GSSetShader(nullptr, nullptr, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(pipeline.vs, nullptr, 0);
    context->PSSetShader(pipeline.ps, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &pipeline.params);
    context->PSSetSamplers(0, 1, &pipeline.sampler);
    context->PSSetShaderResources(0, 1, &srv);
    context->Draw(3, 0);

    state.restore(context);
    srv->Release();

    const HRESULT hr = impl_->swap->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        impl_->dropSwap();
        return false;
    }
    return SUCCEEDED(hr) || hr == DXGI_STATUS_OCCLUDED;
}

#else

struct RawWindowPresenter::Impl {};
RawWindowPresenter::RawWindowPresenter() = default;
RawWindowPresenter::~RawWindowPresenter() = default;
bool RawWindowPresenter::create(void*, int, int) { return false; }
bool RawWindowPresenter::resize(int, int) { return false; }
void RawWindowPresenter::release() {}
bool RawWindowPresenter::present(void*, float, float, float, float, int, int, uint32_t) {
    return false;
}
bool RawWindowPresenter::valid() const { return false; }
int RawWindowPresenter::width() const { return 0; }
int RawWindowPresenter::height() const { return 0; }

#endif

} // namespace rona::ui
