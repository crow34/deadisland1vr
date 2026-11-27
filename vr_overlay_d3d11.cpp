#include "vr_overlay_d3d11.h"
#include "openxr_d3d11.h"
#include "vr_config.h"
#include "gameplay_vr.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <vector>

static const char* kMenuQuadVS = R"(
cbuffer MenuBoundsCB : register(b0) {
    float4 ndcBounds; // x=ndcL, y=ndcR, z=ndcT, w=ndcB
};
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv[6] = {
        float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(0.0f, 1.0f),
        float2(0.0f, 1.0f), float2(1.0f, 0.0f), float2(1.0f, 1.0f)
    };
    float2 u = uv[id];
    o.uv = u;
    float2 ndc = float2(lerp(ndcBounds.x, ndcBounds.y, u.x), lerp(ndcBounds.z, ndcBounds.w, u.y));
    o.pos = float4(ndc, 0.0f, 1.0f);
    return o;
}
)";

static const char* kMenuQuadPS = R"(
Texture2D<float4> srcTex : register(t0);
SamplerState samp : register(s0);
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return srcTex.Sample(samp, uv);
}
)";

static const char* kLaserVS = R"(
cbuffer LaserCB : register(b0) {
    float4 segPts; // x=x0, y=y0, z=x1, w=y1
    float4 color;  // r, g, b, a
    float4 params; // x=halfWidthNdc, y=dotHalfNdc, z=0, w=0
};
struct VSOut {
    float4 pos  : SV_Position;
    float3 edge : TEXCOORD0; // x, y, kind (0=beam, 1=dot)
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv[6] = {
        float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(0.0f, 1.0f),
        float2(0.0f, 1.0f), float2(1.0f, 0.0f), float2(1.0f, 1.0f)
    };
    float2 u = uv[id % 6u];
    float2 p0 = segPts.xy;
    float2 p1 = segPts.zw;
    if (id < 6u) {
        float2 d = p1 - p0;
        float len = length(d);
        float2 dir = (len > 1e-5f) ? (d / len) : float2(0.0f, 1.0f);
        float2 perp = float2(-dir.y, dir.x) * params.x;
        float2 p = lerp(p0, p1, u.x) + perp * (u.y * 2.0f - 1.0f);
        o.pos = float4(p, 0.0f, 1.0f);
        o.edge = float3(u.x, u.y, 0.0f);
    } else {
        float2 dotOff = (u * 2.0f - 1.0f) * params.y;
        o.pos = float4(p1 + dotOff, 0.0f, 1.0f);
        o.edge = float3(u.x, u.y, 1.0f);
    }
    return o;
}
)";

static const char* kLaserPS = R"(
cbuffer LaserCB : register(b0) {
    float4 segPts;
    float4 color;
    float4 params;
};
float4 main(float4 pos : SV_Position, float3 edge : TEXCOORD0) : SV_Target {
    if (edge.z < 0.5f) {
        float across = abs(edge.y * 2.0f - 1.0f);
        float glow = pow(saturate(1.0f - across), 1.6f);
        float fadeTip = saturate(edge.x * 12.0f) * saturate((1.0f - edge.x) * 2.5f + 0.35f);
        float3 c = lerp(color.rgb, float3(1.0f, 1.0f, 1.0f), glow * 0.45f);
        return float4(c, saturate(color.a * glow * fadeTip));
    } else {
        float r = length(edge.xy * 2.0f - 1.0f);
        float dotAlpha = saturate(1.0f - r);
        float3 c = lerp(color.rgb, float3(1.0f, 1.0f, 1.0f), saturate(1.0f - r * 1.8f));
        return float4(c, saturate(color.a * dotAlpha * 1.15f));
    }
}
)";

static const char* kBlitVS = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}
)";

static const char* kBlitFlipYVS = R"(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = float2(uv.x, 1.0f - uv.y);
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}
)";

static const char* kBlitPS = R"(
Texture2D<float4> srcTex : register(t0);
SamplerState samp : register(s0);
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return float4(srcTex.Sample(samp, uv).rgb, 1.0f);
}
)";

static const char* kBlitLinearToSrgbPS = R"(
Texture2D<float4> srcTex : register(t0);
SamplerState samp : register(s0);
float3 LinearToSrgb(float3 c) {
    c = max(c, float3(0.0f, 0.0f, 0.0f));
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return lerp(hi, lo, step(c, float3(0.0031308f, 0.0031308f, 0.0031308f)));
}
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float3 rgb = srcTex.Sample(samp, uv).rgb;
    return float4(LinearToSrgb(rgb), 1.0f);
}
)";

bool VROverlayD3D11::Init(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (m_initialized) return true;
    if (!device || !context) return false;

    m_device = device;
    m_context = context;

    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;

    auto compile = [&](const char* src, const char* target, ID3DBlob** out) -> bool {
        HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, "main", target, 0, 0, out, &err);
        if (FAILED(hr)) {
            if (err) {
                LogVR("D3DCompile error (%s): %s", target, (const char*)err->GetBufferPointer());
                err->Release();
                err = nullptr;
            }
            return false;
        }
        if (err) { err->Release(); err = nullptr; }
        return true;
    };

    if (!compile(kBlitVS, "vs_5_0", &blob)) return false;
    HRESULT hr = m_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vs);
    blob->Release();
    if (FAILED(hr)) return false;

    if (!compile(kBlitFlipYVS, "vs_5_0", &blob)) return false;
    hr = m_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vsFlipY);
    blob->Release();
    if (FAILED(hr)) return false;

    if (!compile(kBlitPS, "ps_5_0", &blob)) return false;
    hr = m_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_psCopy);
    blob->Release();
    if (FAILED(hr)) return false;

    if (!compile(kBlitLinearToSrgbPS, "ps_5_0", &blob)) return false;
    hr = m_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_psLinearToSrgb);
    blob->Release();
    if (FAILED(hr)) return false;

    if (compile(kMenuQuadVS, "vs_5_0", &blob)) {
        m_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vsMenu);
        blob->Release();
    }
    if (compile(kMenuQuadPS, "ps_5_0", &blob)) {
        m_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_psMenu);
        blob->Release();
    }
    if (compile(kLaserVS, "vs_5_0", &blob)) {
        m_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vsLaser);
        blob->Release();
    }
    if (compile(kLaserPS, "ps_5_0", &blob)) {
        m_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_psLaser);
        blob->Release();
    }

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    m_device->CreateSamplerState(&sd, &m_sampler);

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    m_device->CreateRasterizerState(&rd, &m_rs);

    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    m_device->CreateBlendState(&bd, &m_bs);

    D3D11_BLEND_DESC bda = {};
    bda.RenderTarget[0].BlendEnable = TRUE;
    bda.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bda.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bda.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bda.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bda.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bda.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bda.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    m_device->CreateBlendState(&bda, &m_bsAlpha);

    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    m_device->CreateDepthStencilState(&dsd, &m_dss);

    D3D11_TEXTURE2D_DESC mtd = {};
    mtd.Width = 512;
    mtd.Height = 512;
    mtd.MipLevels = 1;
    mtd.ArraySize = 1;
    mtd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    mtd.SampleDesc.Count = 1;
    mtd.Usage = D3D11_USAGE_DYNAMIC;
    mtd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    mtd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (SUCCEEDED(m_device->CreateTexture2D(&mtd, nullptr, &m_menuTex)) && m_menuTex) {
        m_device->CreateShaderResourceView(m_menuTex, nullptr, &m_menuSRV);
    }

    D3D11_BUFFER_DESC cbd = {};
    cbd.ByteWidth = 16;
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    m_device->CreateBuffer(&cbd, nullptr, &m_cbMenu);

    D3D11_BUFFER_DESC lbd = {};
    lbd.ByteWidth = 48; // 3x float4
    lbd.Usage = D3D11_USAGE_DYNAMIC;
    lbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    lbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    m_device->CreateBuffer(&lbd, nullptr, &m_cbLaser);

    m_initialized = true;
    LogVR("VROverlayD3D11 initialized successfully.");
    return true;
}

void VROverlayD3D11::Shutdown() {
    for (int i = 0; i < kMaxCachedSRVs; ++i) {
        if (m_srvCache[i].srv) { m_srvCache[i].srv->Release(); m_srvCache[i].srv = nullptr; }
        m_srvCache[i].tex = nullptr;
    }
    if (m_cbLaser) { m_cbLaser->Release(); m_cbLaser = nullptr; }
    if (m_cbMenu)  { m_cbMenu->Release();  m_cbMenu = nullptr; }
    if (m_menuSRV) { m_menuSRV->Release(); m_menuSRV = nullptr; }
    if (m_menuTex) { m_menuTex->Release(); m_menuTex = nullptr; }
    if (m_cachedBBRtv) { m_cachedBBRtv->Release(); m_cachedBBRtv = nullptr; m_cachedBB = nullptr; }
    if (m_dss) { m_dss->Release(); m_dss = nullptr; }
    if (m_bsAlpha) { m_bsAlpha->Release(); m_bsAlpha = nullptr; }
    if (m_bs)  { m_bs->Release();  m_bs  = nullptr; }
    if (m_rs)  { m_rs->Release();  m_rs  = nullptr; }
    if (m_sampler) { m_sampler->Release(); m_sampler = nullptr; }
    if (m_psLaser) { m_psLaser->Release(); m_psLaser = nullptr; }
    if (m_psMenu) { m_psMenu->Release(); m_psMenu = nullptr; }
    if (m_psLinearToSrgb) { m_psLinearToSrgb->Release(); m_psLinearToSrgb = nullptr; }
    if (m_psCopy) { m_psCopy->Release(); m_psCopy = nullptr; }
    if (m_vsLaser) { m_vsLaser->Release(); m_vsLaser = nullptr; }
    if (m_vsMenu) { m_vsMenu->Release(); m_vsMenu = nullptr; }
    if (m_vsFlipY) { m_vsFlipY->Release(); m_vsFlipY = nullptr; }
    if (m_vs) { m_vs->Release(); m_vs = nullptr; }
    m_initialized = false;
}

static DXGI_FORMAT MakeTypedFormatForSRV(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:      return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:      return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:  return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:   return DXGI_FORMAT_R10G10B10A2_UNORM;
        default: return fmt;
    }
}

ID3D11ShaderResourceView* VROverlayD3D11::GetOrCreateSRV(ID3D11Texture2D* tex) {
    if (!tex || !m_device) return nullptr;
    for (int i = 0; i < kMaxCachedSRVs; ++i) {
        if (m_srvCache[i].tex == tex && m_srvCache[i].srv) return m_srvCache[i].srv;
    }
    D3D11_TEXTURE2D_DESC td = {};
    tex->GetDesc(&td);

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format = MakeTypedFormatForSRV(td.Format);
    if (td.SampleDesc.Count > 1) {
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    } else {
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        srvd.Texture2D.MostDetailedMip = 0;
    }

    ID3D11ShaderResourceView* srv = nullptr;
    HRESULT hr = m_device->CreateShaderResourceView(tex, &srvd, &srv);
    if (FAILED(hr)) {
        hr = m_device->CreateShaderResourceView(tex, nullptr, &srv);
        if (FAILED(hr)) return nullptr;
    }

    int idx = m_srvNext++ % kMaxCachedSRVs;
    if (m_srvCache[idx].srv) m_srvCache[idx].srv->Release();
    m_srvCache[idx].tex = tex;
    m_srvCache[idx].srv = srv;
    return srv;
}

void VROverlayD3D11::BlitTexture(ID3D11Texture2D* srcTex, ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH, bool applyGammaToUnorm, bool flipY) {
    if (!m_initialized || !srcTex || !dstRtv || !m_context) return;

    ID3D11ShaderResourceView* srv = GetOrCreateSRV(srcTex);
    if (!srv) return;

    // Save minimal D3D11 state so we never disturb Chrome Engine's state tracking
    ID3D11RenderTargetView* oldRTVs[4] = {};
    ID3D11DepthStencilView* oldDSV = nullptr;
    m_context->OMGetRenderTargets(4, oldRTVs, &oldDSV);

    D3D11_VIEWPORT oldVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT numVPs = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    m_context->RSGetViewports(&numVPs, oldVPs);

    ID3D11VertexShader* oldVS = nullptr;
    ID3D11PixelShader*  oldPS = nullptr;
    ID3D11InputLayout*  oldIL = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11ShaderResourceView* oldSRV0 = nullptr;
    ID3D11SamplerState* oldSamp0 = nullptr;
    ID3D11RasterizerState* oldRS = nullptr;
    ID3D11BlendState* oldBS = nullptr;
    FLOAT oldBF[4] = {};
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDSS = nullptr;
    UINT oldStencil = 0;

    m_context->VSGetShader(&oldVS, nullptr, nullptr);
    m_context->PSGetShader(&oldPS, nullptr, nullptr);
    m_context->IAGetInputLayout(&oldIL);
    m_context->IAGetPrimitiveTopology(&oldTopo);
    m_context->PSGetShaderResources(0, 1, &oldSRV0);
    m_context->PSGetSamplers(0, 1, &oldSamp0);
    m_context->RSGetState(&oldRS);
    m_context->OMGetBlendState(&oldBS, oldBF, &oldMask);
    m_context->OMGetDepthStencilState(&oldDSS, &oldStencil);

    // Draw fullscreen triangle
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dstW, (float)dstH, 0.0f, 1.0f };
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rs);
    m_context->OMSetRenderTargets(1, &dstRtv, nullptr);
    m_context->OMSetBlendState(m_bs, nullptr, 0xFFFFFFFF);
    m_context->OMSetDepthStencilState(m_dss, 0);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(flipY ? m_vsFlipY : m_vs, nullptr, 0);
    m_context->PSSetShader(applyGammaToUnorm ? m_psLinearToSrgb : m_psCopy, nullptr, 0);
    m_context->PSSetShaderResources(0, 1, &srv);
    m_context->PSSetSamplers(0, 1, &m_sampler);
    m_context->Draw(3, 0);

    // Unbind SRV before restoring
    ID3D11ShaderResourceView* nullSRV = nullptr;
    m_context->PSSetShaderResources(0, 1, &nullSRV);

    // Restore state
    m_context->OMSetRenderTargets(4, oldRTVs, oldDSV);
    for (int i = 0; i < 4; ++i) if (oldRTVs[i]) oldRTVs[i]->Release();
    if (oldDSV) oldDSV->Release();
    if (numVPs > 0) m_context->RSSetViewports(numVPs, oldVPs);
    m_context->VSSetShader(oldVS, nullptr, 0); if (oldVS) oldVS->Release();
    m_context->PSSetShader(oldPS, nullptr, 0); if (oldPS) oldPS->Release();
    m_context->IASetInputLayout(oldIL); if (oldIL) oldIL->Release();
    m_context->IASetPrimitiveTopology(oldTopo);
    m_context->PSSetShaderResources(0, 1, &oldSRV0); if (oldSRV0) oldSRV0->Release();
    m_context->PSSetSamplers(0, 1, &oldSamp0); if (oldSamp0) oldSamp0->Release();
    m_context->RSSetState(oldRS); if (oldRS) oldRS->Release();
    m_context->OMSetBlendState(oldBS, oldBF, oldMask); if (oldBS) oldBS->Release();
    m_context->OMSetDepthStencilState(oldDSS, oldStencil); if (oldDSS) oldDSS->Release();
}

void VROverlayD3D11::BlitToBackbuffer(ID3D11Texture2D* srcTex, IDXGISwapChain* swapChain) {
    if (!m_initialized || !srcTex || !swapChain) return;
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return;

    if (bb != m_cachedBB) {
        if (m_cachedBBRtv) { m_cachedBBRtv->Release(); m_cachedBBRtv = nullptr; }
        m_cachedBB = bb;
        m_device->CreateRenderTargetView(bb, nullptr, &m_cachedBBRtv);
    }
    D3D11_TEXTURE2D_DESC bbd = {};
    bb->GetDesc(&bbd);
    if (m_cachedBBRtv) {
        D3D11_TEXTURE2D_DESC sd = {};
        srcTex->GetDesc(&sd);
        bool srcFloat = (sd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || sd.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS);
        bool dstSrgb = (bbd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || bbd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        BlitTexture(srcTex, m_cachedBBRtv, bbd.Width, bbd.Height, srcFloat && !dstSrgb);
        RenderVRMenu(m_cachedBBRtv, bbd.Width, bbd.Height);
    }
    bb->Release();
}

// ---------------------------------------------------------------------------
// 5x7 Bitmap Font & VR Config Popup Menu Renderer (512x384 RGBA)
// ---------------------------------------------------------------------------
static void GetGlyph5x7(char c, uint8_t outRows[7]) {
    memset(outRows, 0, 7);
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    switch (c) {
        case 'A': { uint8_t r[7]={0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}; memcpy(outRows,r,7); break; }
        case 'B': { uint8_t r[7]={0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}; memcpy(outRows,r,7); break; }
        case 'C': { uint8_t r[7]={0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case 'D': { uint8_t r[7]={0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}; memcpy(outRows,r,7); break; }
        case 'E': { uint8_t r[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}; memcpy(outRows,r,7); break; }
        case 'F': { uint8_t r[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}; memcpy(outRows,r,7); break; }
        case 'G': { uint8_t r[7]={0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case 'H': { uint8_t r[7]={0x11,0x11,0x11,0x1F,0x11,0x11,0x11}; memcpy(outRows,r,7); break; }
        case 'I': { uint8_t r[7]={0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}; memcpy(outRows,r,7); break; }
        case 'J': { uint8_t r[7]={0x07,0x02,0x02,0x02,0x02,0x12,0x0C}; memcpy(outRows,r,7); break; }
        case 'K': { uint8_t r[7]={0x11,0x12,0x14,0x18,0x14,0x12,0x11}; memcpy(outRows,r,7); break; }
        case 'L': { uint8_t r[7]={0x10,0x10,0x10,0x10,0x10,0x10,0x1F}; memcpy(outRows,r,7); break; }
        case 'M': { uint8_t r[7]={0x11,0x1B,0x15,0x15,0x11,0x11,0x11}; memcpy(outRows,r,7); break; }
        case 'N': { uint8_t r[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; memcpy(outRows,r,7); break; }
        case 'O': { uint8_t r[7]={0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case 'P': { uint8_t r[7]={0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}; memcpy(outRows,r,7); break; }
        case 'Q': { uint8_t r[7]={0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}; memcpy(outRows,r,7); break; }
        case 'R': { uint8_t r[7]={0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}; memcpy(outRows,r,7); break; }
        case 'S': { uint8_t r[7]={0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}; memcpy(outRows,r,7); break; }
        case 'T': { uint8_t r[7]={0x1F,0x04,0x04,0x04,0x04,0x04,0x04}; memcpy(outRows,r,7); break; }
        case 'U': { uint8_t r[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case 'V': { uint8_t r[7]={0x11,0x11,0x11,0x11,0x11,0x0A,0x04}; memcpy(outRows,r,7); break; }
        case 'W': { uint8_t r[7]={0x11,0x11,0x11,0x15,0x15,0x1B,0x11}; memcpy(outRows,r,7); break; }
        case 'X': { uint8_t r[7]={0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}; memcpy(outRows,r,7); break; }
        case 'Y': { uint8_t r[7]={0x11,0x11,0x0A,0x04,0x04,0x04,0x04}; memcpy(outRows,r,7); break; }
        case 'Z': { uint8_t r[7]={0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}; memcpy(outRows,r,7); break; }
        case '0': { uint8_t r[7]={0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case '1': { uint8_t r[7]={0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}; memcpy(outRows,r,7); break; }
        case '2': { uint8_t r[7]={0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}; memcpy(outRows,r,7); break; }
        case '3': { uint8_t r[7]={0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case '4': { uint8_t r[7]={0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}; memcpy(outRows,r,7); break; }
        case '5': { uint8_t r[7]={0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case '6': { uint8_t r[7]={0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case '7': { uint8_t r[7]={0x1F,0x01,0x02,0x04,0x08,0x08,0x08}; memcpy(outRows,r,7); break; }
        case '8': { uint8_t r[7]={0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}; memcpy(outRows,r,7); break; }
        case '9': { uint8_t r[7]={0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}; memcpy(outRows,r,7); break; }
        case ':': { uint8_t r[7]={0x00,0x04,0x04,0x00,0x04,0x04,0x00}; memcpy(outRows,r,7); break; }
        case '.': { uint8_t r[7]={0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}; memcpy(outRows,r,7); break; }
        case ',': { uint8_t r[7]={0x00,0x00,0x00,0x00,0x04,0x04,0x08}; memcpy(outRows,r,7); break; }
        case '-': { uint8_t r[7]={0x00,0x00,0x00,0x1F,0x00,0x00,0x00}; memcpy(outRows,r,7); break; }
        case '+': { uint8_t r[7]={0x00,0x04,0x04,0x1F,0x04,0x04,0x00}; memcpy(outRows,r,7); break; }
        case '/': { uint8_t r[7]={0x01,0x02,0x02,0x04,0x08,0x08,0x10}; memcpy(outRows,r,7); break; }
        case '<': { uint8_t r[7]={0x02,0x04,0x08,0x10,0x08,0x04,0x02}; memcpy(outRows,r,7); break; }
        case '>': { uint8_t r[7]={0x08,0x04,0x02,0x01,0x02,0x04,0x08}; memcpy(outRows,r,7); break; }
        case '[': { uint8_t r[7]={0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}; memcpy(outRows,r,7); break; }
        case ']': { uint8_t r[7]={0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}; memcpy(outRows,r,7); break; }
        case '(': { uint8_t r[7]={0x02,0x04,0x08,0x08,0x08,0x04,0x02}; memcpy(outRows,r,7); break; }
        case ')': { uint8_t r[7]={0x08,0x04,0x02,0x02,0x02,0x04,0x08}; memcpy(outRows,r,7); break; }
        case '!': { uint8_t r[7]={0x04,0x04,0x04,0x04,0x04,0x00,0x04}; memcpy(outRows,r,7); break; }
        default: break;
    }
}

static void DrawRectRGBA(uint32_t* pixels, int W, int H, int x0, int y0, int w, int h, uint32_t rgba) {
    for (int y = y0; y < y0 + h; ++y) {
        if (y < 0 || y >= H) continue;
        for (int x = x0; x < x0 + w; ++x) {
            if (x < 0 || x >= W) continue;
            pixels[y * W + x] = rgba;
        }
    }
}

static void DrawText5x7(uint32_t* pixels, int W, int H, int x, int y, const char* text, int scale, uint32_t rgba) {
    if (!text) return;
    int curX = x;
    for (const char* p = text; *p; ++p) {
        uint8_t rows[7];
        GetGlyph5x7(*p, rows);
        for (int ry = 0; ry < 7; ++ry) {
            uint8_t row = rows[ry];
            for (int rx = 0; rx < 5; ++rx) {
                if (row & (0x10 >> rx)) {
                    DrawRectRGBA(pixels, W, H, curX + rx * scale, y + ry * scale, scale, scale, rgba);
                }
            }
        }
        curX += 6 * scale;
    }
}

void VROverlayD3D11::UpdateMenuTexture() {
    if (!m_menuTex || !m_context) return;
    constexpr int W = 512;
    constexpr int H = 512;
    std::vector<uint32_t> px(W * H, 0xEE1E1814u); // dark slate translucent background

    uint32_t colBorder   = 0xFF40B8FFu; // warm amber/orange in RGBA
    uint32_t colHeaderBg = 0xFF382A20u;
    uint32_t colTitle    = 0xFF60D8FFu;
    uint32_t colText     = 0xFFF0F0F0u;
    uint32_t colSubtle   = 0xFFB0B0B0u;
    uint32_t colSelBg    = 0xFF285888u;
    uint32_t colSelText  = 0xFF40FFFFu;
    uint32_t colCapBg    = 0xFF184898u;
    uint32_t colCapText  = 0xFF40EEFFu;

    DrawRectRGBA(px.data(), W, H, 0, 0, W, 4, colBorder);
    DrawRectRGBA(px.data(), W, H, 0, H - 4, W, 4, colBorder);
    DrawRectRGBA(px.data(), W, H, 0, 0, 4, H, colBorder);
    DrawRectRGBA(px.data(), W, H, W - 4, 0, 4, H, colBorder);
    DrawRectRGBA(px.data(), W, H, 4, 4, W - 8, 44, colHeaderBg);
    DrawRectRGBA(px.data(), W, H, 4, 48, W - 8, 2, colBorder);

    int page = GameplayVR::GetMenuPage();
    int sel = GameplayVR::GetMenuSelectedIndex();
    bool aboutOpen = GameplayVR::IsMenuAboutOpen();
    bool bindCap = GameplayVR::IsMenuBindCaptureActive();

    if (page == 0) {
        DrawText5x7(px.data(), W, H, 88, 18, "DEAD ISLAND VR CONFIGURATION", 2, colTitle);
    } else if (page == 1) {
        DrawText5x7(px.data(), W, H, 36, 18, "QUEST 3 BUTTONS (1/2) CORE", 2, colTitle);
    } else {
        DrawText5x7(px.data(), W, H, 36, 18, "QUEST 3 BUTTONS (2/2) GEAR", 2, colTitle);
    }

    int numRows = (page == 0) ? 12 : 10;
    char lines[12][64] = {};
    if (page == 0) {
        snprintf(lines[0],  64, "CONTROL INPUT: < %s >", g_Config.useXboxGamepad ? "XBOX GAMEPAD" : "QUEST 3 CONTROLLERS");
        const char* handsModeStr = (g_Config.handsMode == 2) ? "FOREARMS"
                                 : (g_Config.handsMode == 1) ? "IK ARMS"
                                 : "OFF";
        snprintf(lines[1],  64, "MOTION HANDS:  < %s >", handsModeStr);
        snprintf(lines[2],  64, "LASER SIGHT:   < %s >", g_Config.showLaserSight ? "ON" : "OFF");
        snprintf(lines[3],  64, "TURN MODE:     < %s >", g_Config.snapTurn ? "SNAP TURN" : "SMOOTH TURN");
        if (g_Config.snapTurn) {
            snprintf(lines[4], 64, "SNAP ANGLE:    < %.0f DEG >", g_Config.snapTurnAngleDeg);
        } else {
            snprintf(lines[4], 64, "TURN SPEED:    < %.0f DEG/S >", g_Config.smoothTurnSpeedDegSec);
        }
        snprintf(lines[5],  64, "EYE HEIGHT:    < %+.2f M >", g_Config.eyeHeightOffsetM);
        snprintf(lines[6],  64, "GAME HUD:      < %s >", g_Config.showGameHud ? "SHOW" : "HIDE");
        snprintf(lines[7],  64, "MELEE SWING:   < %s >", g_Config.physicalMeleeEnabled ? "ON" : "OFF");
        snprintf(lines[8],  64, "CONFIGURE QUEST 3 BUTTONS  >>");
        snprintf(lines[9],  64, "RECENTER HMD VIEW NOW");
        snprintf(lines[10], 64, "ABOUT VR MOD");
        snprintf(lines[11], 64, "RESUME GAME");
    } else if (page == 1) {
        const char* kLabels[8] = {
            "INTERACT (F):   ",
            "ATTACK / FIRE:  ",
            "AIM / THROW:    ",
            "JUMP (SPACE):   ",
            "CROUCH (CTRL):  ",
            "KICK (E):       ",
            "SPRINT (SHIFT): ",
            "WEAPON WHEEL:   "
        };
        const int kVals[8] = {
            g_Config.btnInteractF,
            g_Config.btnAttack,
            g_Config.btnAim,
            g_Config.btnJump,
            g_Config.btnCrouch,
            g_Config.btnKick,
            g_Config.btnSprint,
            g_Config.btnWeaponWheel
        };
        for (int i = 0; i < 8; ++i) {
            if (bindCap && sel == i) {
                snprintf(lines[i], 64, "%s[ PRESS BUTTON... ]", kLabels[i]);
            } else {
                snprintf(lines[i], 64, "%s< %s >", kLabels[i], GetVRButtonName(kVals[i]));
            }
        }
        snprintf(lines[8], 64, "MORE BUTTONS (FLASHLIGHT/GEAR) >>");
        snprintf(lines[9], 64, "<< BACK TO MAIN SETTINGS");
    } else {
        const char* kLabels[8] = {
            "FLASHLIGHT (T): ",
            "NEXT WEAPON:    ",
            "HEAL MEDKIT (H):",
            "FURY MODE (Z):  ",
            "RELOAD (R):     ",
            "DROP ITEM (BK): ",
            "INVENTORY (I):  ",
            "MAP (M):        "
        };
        const int kVals[8] = {
            g_Config.btnFlashlight,
            g_Config.btnNextWeapon,
            g_Config.btnHeal,
            g_Config.btnFury,
            g_Config.btnReload,
            g_Config.btnDropItem,
            g_Config.btnInventory,
            g_Config.btnMap
        };
        for (int i = 0; i < 8; ++i) {
            if (bindCap && sel == i) {
                snprintf(lines[i], 64, "%s[ PRESS BUTTON... ]", kLabels[i]);
            } else {
                snprintf(lines[i], 64, "%s< %s >", kLabels[i], GetVRButtonName(kVals[i]));
            }
        }
        snprintf(lines[8], 64, "RESET DEFAULT BUTTONS");
        snprintf(lines[9], 64, "<< BACK TO CORE BUTTONS (1/2)");
    }

    int rowStep = (page == 0) ? 26 : 29;
    int boxH    = (page == 0) ? 22 : 24;
    for (int i = 0; i < numRows; ++i) {
        int ry = 54 + i * rowStep;
        uint32_t textCol = colText;
        if (i == sel) {
            bool isCapRow = ((page == 1 || page == 2) && bindCap && i < 8);
            uint32_t bgCol = isCapRow ? colCapBg : colSelBg;
            textCol = isCapRow ? colCapText : colSelText;
            DrawRectRGBA(px.data(), W, H, 10, ry - 3, W - 20, boxH, bgCol);
            DrawText5x7(px.data(), W, H, 16, ry + 1, ">", 2, textCol);
        }
        DrawText5x7(px.data(), W, H, 32, ry + 1, lines[i], 2, textCol);
    }

    DrawRectRGBA(px.data(), W, H, 16, 374, W - 32, 82, 0xFF34281Eu);
    DrawRectRGBA(px.data(), W, H, 16, 374, W - 32, 2, colBorder);
    if (page == 0) {
        if (aboutOpen || sel == 10) {
            DrawText5x7(px.data(), W, H, 94, 386, "MOD BY MARTIN WOOD", 3, colSelText);
            DrawText5x7(px.data(), W, H, 100, 420, "OPENXR 6DOF STEREO VR MOD", 2, colText);
        } else {
            VRFrameTracking tr{};
            g_OpenXR.GetTrackingSnapshot(tr, nullptr);
            bool lPose = tr.hands[0].poseValid;
            bool rPose = tr.hands[1].poseValid;
            char stLine[64] = {};
            if (lPose || rPose) {
                snprintf(stLine, 64, "6DOF HANDS: L=%s R=%s", lPose ? "TRACKED" : "OFF", rPose ? "TRACKED" : "OFF");
                DrawText5x7(px.data(), W, H, 58, 390, stLine, 2, colSelText);
                DrawText5x7(px.data(), W, H, 58, 418, "MOVE HANDS TO AIM GUNS AND MELEE", 2, colText);
            } else {
                DrawText5x7(px.data(), W, H, 46, 390, "NO 6DOF POSE (ONLY STICKS/BTNS)", 2, 0xFF6080FFu);
                DrawText5x7(px.data(), W, H, 46, 418, "TURN OFF VD TOUCH-AS-GAMEPAD!", 2, colText);
            }
        }
    } else {
        if (bindCap) {
            DrawText5x7(px.data(), W, H, 46, 390, "PRESS ANY QUEST 3 BUTTON TO BIND!", 2, colCapText);
            DrawText5x7(px.data(), W, H, 46, 418, "DUPLICATES AUTO-SWAP. L-CLK:CANCEL", 2, colText);
        } else {
            DrawText5x7(px.data(), W, H, 46, 390, "PRESS A/TRIG TO BIND, L/R TO CYCLE", 2, colSelText);
            DrawText5x7(px.data(), W, H, 46, 418, "INTERACT SENDS NATIVE F + HOLD-F", 2, colText);
        }
    }

    DrawRectRGBA(px.data(), W, H, 4, H - 42, W - 8, 2, colBorder);
    if (page == 0) {
        DrawText5x7(px.data(), W, H, 28, H - 28, "L-CLK:MENU UP/DN:SEL L/R/A:SET B:CLOSE", 2, colSubtle);
    } else if (bindCap) {
        DrawText5x7(px.data(), W, H, 34, H - 28, "PRESS ANY QUEST BUTTON!  L-CLK:CANCEL", 2, colCapText);
    } else {
        DrawText5x7(px.data(), W, H, 40, H - 28, "UP/DN:SEL  L/R:CYCLE  A:BIND  B:BACK", 2, colSubtle);
    }

    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(m_context->Map(m_menuTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        for (int y = 0; y < H; ++y) {
            memcpy(static_cast<uint8_t*>(ms.pData) + y * ms.RowPitch, &px[y * W], W * sizeof(uint32_t));
        }
        m_context->Unmap(m_menuTex, 0);
    }
}

void VROverlayD3D11::RenderStereoLaser(ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH,
                                        float x0, float y0, float x1, float y1, float halfWidthNdc,
                                        float r, float g, float b, float a) {
    if (!m_initialized || !dstRtv || !m_vsLaser || !m_psLaser || !m_cbLaser || !m_context) return;

    struct LaserCBData {
        float segPts[4];
        float color[4];
        float params[4];
    };
    D3D11_MAPPED_SUBRESOURCE cbMs = {};
    if (SUCCEEDED(m_context->Map(m_cbLaser, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMs))) {
        auto* data = reinterpret_cast<LaserCBData*>(cbMs.pData);
        data->segPts[0] = x0;
        data->segPts[1] = y0;
        data->segPts[2] = x1;
        data->segPts[3] = y1;
        data->color[0]  = r;
        data->color[1]  = g;
        data->color[2]  = b;
        data->color[3]  = a;
        data->params[0] = halfWidthNdc;
        data->params[1] = halfWidthNdc * 3.0f;
        data->params[2] = 0.0f;
        data->params[3] = 0.0f;
        m_context->Unmap(m_cbLaser, 0);
    }

    ID3D11RenderTargetView* oldRTVs[4] = {};
    ID3D11DepthStencilView* oldDSV = nullptr;
    m_context->OMGetRenderTargets(4, oldRTVs, &oldDSV);

    D3D11_VIEWPORT oldVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT numVPs = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    m_context->RSGetViewports(&numVPs, oldVPs);

    ID3D11VertexShader* oldVS = nullptr;
    ID3D11PixelShader*  oldPS = nullptr;
    ID3D11Buffer*       oldVSCB0 = nullptr;
    ID3D11Buffer*       oldPSCB0 = nullptr;
    ID3D11InputLayout*  oldIL = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11RasterizerState* oldRS = nullptr;
    ID3D11BlendState* oldBS = nullptr;
    FLOAT oldBF[4] = {};
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDSS = nullptr;
    UINT oldStencil = 0;

    m_context->VSGetShader(&oldVS, nullptr, nullptr);
    m_context->VSGetConstantBuffers(0, 1, &oldVSCB0);
    m_context->PSGetShader(&oldPS, nullptr, nullptr);
    m_context->PSGetConstantBuffers(0, 1, &oldPSCB0);
    m_context->IAGetInputLayout(&oldIL);
    m_context->IAGetPrimitiveTopology(&oldTopo);
    m_context->RSGetState(&oldRS);
    m_context->OMGetBlendState(&oldBS, oldBF, &oldMask);
    m_context->OMGetDepthStencilState(&oldDSS, &oldStencil);

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dstW, (float)dstH, 0.0f, 1.0f };
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rs);
    m_context->OMSetRenderTargets(1, &dstRtv, nullptr);
    m_context->OMSetBlendState(m_bsAlpha ? m_bsAlpha : m_bs, nullptr, 0xFFFFFFFF);
    m_context->OMSetDepthStencilState(m_dss, 0);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_vsLaser, nullptr, 0);
    m_context->VSSetConstantBuffers(0, 1, &m_cbLaser);
    m_context->PSSetShader(m_psLaser, nullptr, 0);
    m_context->PSSetConstantBuffers(0, 1, &m_cbLaser);
    m_context->Draw(12, 0);

    m_context->OMSetRenderTargets(4, oldRTVs, oldDSV);
    for (int i = 0; i < 4; ++i) if (oldRTVs[i]) oldRTVs[i]->Release();
    if (oldDSV) oldDSV->Release();
    if (numVPs > 0) m_context->RSSetViewports(numVPs, oldVPs);
    m_context->VSSetShader(oldVS, nullptr, 0); if (oldVS) oldVS->Release();
    m_context->VSSetConstantBuffers(0, 1, &oldVSCB0); if (oldVSCB0) oldVSCB0->Release();
    m_context->PSSetShader(oldPS, nullptr, 0); if (oldPS) oldPS->Release();
    m_context->PSSetConstantBuffers(0, 1, &oldPSCB0); if (oldPSCB0) oldPSCB0->Release();
    m_context->IASetInputLayout(oldIL); if (oldIL) oldIL->Release();
    m_context->IASetPrimitiveTopology(oldTopo);
    m_context->RSSetState(oldRS); if (oldRS) oldRS->Release();
    m_context->OMSetBlendState(oldBS, oldBF, oldMask); if (oldBS) oldBS->Release();
    m_context->OMSetDepthStencilState(oldDSS, oldStencil); if (oldDSS) oldDSS->Release();
}

void VROverlayD3D11::RenderVRMenu(ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH,
                                 float ndcL, float ndcR, float ndcT, float ndcB) {
    if (!m_initialized || !GameplayVR::IsMenuOpen() || !dstRtv || !m_vsMenu || !m_psMenu || !m_menuSRV || !m_cbMenu) return;

    UpdateMenuTexture();

    D3D11_MAPPED_SUBRESOURCE cbMs = {};
    if (SUCCEEDED(m_context->Map(m_cbMenu, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMs))) {
        float bounds[4] = { ndcL, ndcR, ndcT, ndcB };
        memcpy(cbMs.pData, bounds, sizeof(bounds));
        m_context->Unmap(m_cbMenu, 0);
    }

    ID3D11RenderTargetView* oldRTVs[4] = {};
    ID3D11DepthStencilView* oldDSV = nullptr;
    m_context->OMGetRenderTargets(4, oldRTVs, &oldDSV);

    D3D11_VIEWPORT oldVPs[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT numVPs = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    m_context->RSGetViewports(&numVPs, oldVPs);

    ID3D11VertexShader* oldVS = nullptr;
    ID3D11PixelShader*  oldPS = nullptr;
    ID3D11Buffer*       oldVSCB0 = nullptr;
    ID3D11InputLayout*  oldIL = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY oldTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11ShaderResourceView* oldSRV0 = nullptr;
    ID3D11SamplerState* oldSamp0 = nullptr;
    ID3D11RasterizerState* oldRS = nullptr;
    ID3D11BlendState* oldBS = nullptr;
    FLOAT oldBF[4] = {};
    UINT oldMask = 0;
    ID3D11DepthStencilState* oldDSS = nullptr;
    UINT oldStencil = 0;

    m_context->VSGetShader(&oldVS, nullptr, nullptr);
    m_context->VSGetConstantBuffers(0, 1, &oldVSCB0);
    m_context->PSGetShader(&oldPS, nullptr, nullptr);
    m_context->IAGetInputLayout(&oldIL);
    m_context->IAGetPrimitiveTopology(&oldTopo);
    m_context->PSGetShaderResources(0, 1, &oldSRV0);
    m_context->PSGetSamplers(0, 1, &oldSamp0);
    m_context->RSGetState(&oldRS);
    m_context->OMGetBlendState(&oldBS, oldBF, &oldMask);
    m_context->OMGetDepthStencilState(&oldDSS, &oldStencil);

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)dstW, (float)dstH, 0.0f, 1.0f };
    m_context->RSSetViewports(1, &vp);
    m_context->RSSetState(m_rs);
    m_context->OMSetRenderTargets(1, &dstRtv, nullptr);
    m_context->OMSetBlendState(m_bsAlpha ? m_bsAlpha : m_bs, nullptr, 0xFFFFFFFF);
    m_context->OMSetDepthStencilState(m_dss, 0);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_vsMenu, nullptr, 0);
    m_context->VSSetConstantBuffers(0, 1, &m_cbMenu);
    m_context->PSSetShader(m_psMenu, nullptr, 0);
    m_context->PSSetShaderResources(0, 1, &m_menuSRV);
    m_context->PSSetSamplers(0, 1, &m_sampler);
    m_context->Draw(6, 0);

    ID3D11ShaderResourceView* nullSRV = nullptr;
    m_context->PSSetShaderResources(0, 1, &nullSRV);

    m_context->OMSetRenderTargets(4, oldRTVs, oldDSV);
    for (int i = 0; i < 4; ++i) if (oldRTVs[i]) oldRTVs[i]->Release();
    if (oldDSV) oldDSV->Release();
    if (numVPs > 0) m_context->RSSetViewports(numVPs, oldVPs);
    m_context->VSSetShader(oldVS, nullptr, 0); if (oldVS) oldVS->Release();
    m_context->VSSetConstantBuffers(0, 1, &oldVSCB0); if (oldVSCB0) oldVSCB0->Release();
    m_context->PSSetShader(oldPS, nullptr, 0); if (oldPS) oldPS->Release();
    m_context->IASetInputLayout(oldIL); if (oldIL) oldIL->Release();
    m_context->IASetPrimitiveTopology(oldTopo);
    m_context->PSSetShaderResources(0, 1, &oldSRV0); if (oldSRV0) oldSRV0->Release();
    m_context->PSSetSamplers(0, 1, &oldSamp0); if (oldSamp0) oldSamp0->Release();
    m_context->RSSetState(oldRS); if (oldRS) oldRS->Release();
    m_context->OMSetBlendState(oldBS, oldBF, oldMask); if (oldBS) oldBS->Release();
    m_context->OMSetDepthStencilState(oldDSS, oldStencil); if (oldDSS) oldDSS->Release();
}
