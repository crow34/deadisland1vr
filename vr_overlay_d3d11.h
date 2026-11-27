#pragma once
#include <d3d11.h>
#include <dxgi.h>
#include <cstdint>

class VROverlayD3D11 {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context);
    void Shutdown();

    // Copies/converts source texture (e.g. R16G16B16A16_FLOAT or R8G8B8A8_*)
    // to target RTV/Texture using a fullscreen shader so sRGB/linear/format differences never crash CopyResource.
    void BlitTexture(ID3D11Texture2D* srcTex, ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH, bool applyGammaToUnorm = false, bool flipY = false);
    void BlitToBackbuffer(ID3D11Texture2D* srcTex, IDXGISwapChain* swapChain);
    void RenderVRMenu(ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH,
                      float ndcL = -0.46f, float ndcR = 0.46f, float ndcT = 0.40f, float ndcB = -0.40f);
    void RenderStereoLaser(ID3D11RenderTargetView* dstRtv, uint32_t dstW, uint32_t dstH,
                           float x0, float y0, float x1, float y1, float halfWidthNdc,
                           float r, float g, float b, float a);

private:
    ID3D11ShaderResourceView* GetOrCreateSRV(ID3D11Texture2D* tex);
    void UpdateMenuTexture();

    ID3D11Device*        m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    ID3D11VertexShader*  m_vs = nullptr;
    ID3D11VertexShader*  m_vsFlipY = nullptr;
    ID3D11VertexShader*  m_vsMenu = nullptr;
    ID3D11VertexShader*  m_vsLaser = nullptr;
    ID3D11PixelShader*   m_psCopy = nullptr;
    ID3D11PixelShader*   m_psLinearToSrgb = nullptr;
    ID3D11PixelShader*   m_psMenu = nullptr;
    ID3D11PixelShader*   m_psLaser = nullptr;
    ID3D11SamplerState*  m_sampler = nullptr;
    ID3D11RasterizerState* m_rs = nullptr;
    ID3D11BlendState*    m_bs = nullptr;
    ID3D11BlendState*    m_bsAlpha = nullptr;
    ID3D11DepthStencilState* m_dss = nullptr;
    ID3D11Texture2D*     m_menuTex = nullptr;
    ID3D11ShaderResourceView* m_menuSRV = nullptr;
    ID3D11Buffer*        m_cbMenu = nullptr;
    ID3D11Buffer*        m_cbLaser = nullptr;

    struct SRVCacheEntry {
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
    };
    static constexpr int kMaxCachedSRVs = 16;
    SRVCacheEntry m_srvCache[kMaxCachedSRVs] = {};
    int m_srvNext = 0;

    ID3D11Texture2D* m_cachedBB = nullptr;
    ID3D11RenderTargetView* m_cachedBBRtv = nullptr;
    bool m_initialized = false;
};
