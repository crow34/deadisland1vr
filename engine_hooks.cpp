#include "engine_hooks.h"
#include "dide_offsets.h"
#include "gameplay_vr.h"
#include "openxr_d3d11.h"
#include "vr_config.h"
#include "xinput_proxy.h"
#include "MinHook.h"
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <atomic>
#include <mutex>

using namespace DideOffsets;

static HMODULE g_hEngine = nullptr;
static HMODULE g_hRd3d11 = nullptr;

static std::atomic<bool> g_engineHooksInstalled{ false };
static std::atomic<bool> g_presentHooked{ false };
static std::atomic<bool> g_dx11HooksInstalled{ false };
static std::mutex g_dx11InitMutex;
alignas(16) static uint8_t g_dummyOvrHmd[256] = {};

// Gameplay-driven yaw override (smooth/snap turn)
static std::mutex g_fppAnchorMutex;
static bool  g_hasYawOverride = false;
static float g_yawOverrideRad = 0.0f;
static VRMath::Vec3 g_fppBasePos = {};
static float g_lastBodyYawRad = 0.0f;
static ULONGLONG g_lastYawOverrideMs = 0;
static VRMath::Vec3 g_lastHeadWorldPos = {};
static VRMath::Quat g_lastHeadWorldQuat = {};
static ULONGLONG g_lastHeadWorldUpdateMs = 0;

// Tracked DX11 SwapChain BackBuffer & Eye Textures
static ID3D11Device*        g_dx11Device = nullptr;
static ID3D11DeviceContext* g_dx11Context = nullptr;
static ID3D11Resource*      g_backBufferRes = nullptr;
static ID3D11Texture2D*     g_monoFallbackTex = nullptr;
static uint32_t             g_monoFallbackW = 0;
static uint32_t             g_monoFallbackH = 0;
static DXGI_FORMAT          g_monoFallbackFmt = DXGI_FORMAT_UNKNOWN;
static bool                 g_isBoundToBackBuffer = false;
static int                  g_boundEyeRTV = -1; // -1 = neither, 0 = RIFT_L, 1 = RIFT_R
static ID3D11Texture2D*     g_capturedEyeTex[2] = { nullptr, nullptr };
static int                  g_eyeCaptureCursor = 0;
static std::atomic<bool>    g_inSpritePass{ false };
static int                  g_riftLBufIdx = -1;
static int                  g_riftRBufIdx = -1;

// Function pointer typedefs
using Fn_COculusInit           = void(__fastcall*)(void* self);
using Fn_CreateDistortionMesh  = void*(__fastcall*)(void* self, int eye);
using Fn_UpdateEyePoses        = void(__fastcall*)(void* self);
using Fn_PrepareEyeCameras     = void(__fastcall*)(void* srcCam);
using Fn_SelectEye             = void*(__fastcall*)(bool rightEye);
using Fn_ExecOculusPPFX        = void(__fastcall*)(void* renderCtx);
using Fn_CmdPPFX_SetRT_Exec    = void(__fastcall*)(void* cmd, void* renderCtx);
using Fn_FindBufferIdx         = int(__fastcall*)(void* texMgr, const char* name);
using Fn_RenderDistortionEye   = void(__fastcall*)(void* self, void* ctx, void* tex);
using Fn_VoidSelf              = void(__fastcall*)(void* self);
using Fn_GetQuat               = void*(__fastcall*)(void* self, void* outQuat);
using Fn_GetHeadMtx            = void*(__fastcall*)(void* self, void* outMtx34);
using Fn_AttachToWindow        = char(__fastcall*)(void* hmd, HWND hwnd, void* r8, void* r9);
using Fn_ApplyVideoInit        = void(__fastcall*)(void* rcx, void* rdx);
using Fn_RdPresentWrapper      = void(__fastcall*)();
using Fn_CInputCtor            = void*(__fastcall*)(void* self, void* hinst, void* hwnd, uint32_t flags);
using Fn_CInputUpdate          = void(__fastcall*)(void* self);
using Fn_CGameInputUpdate      = void(__fastcall*)(void* self);
using Fn_CXInputUpdate         = void(__fastcall*)(void* self);

// Engine internal helpers
using Fn_CBaseCameraCtor       = void*(__fastcall*)(void* mem);
using Fn_CBaseCameraCopy       = void(__fastcall*)(void* dst, const void* src, bool copyProj);
using Fn_SetEyeFovProj         = void(__fastcall*)(const float* ovrFov4, void* cam);
using Fn_Mtx34Inverse          = void(__fastcall*)(void* outMtx, const void* inMtx);
using Fn_Mtx44MulPV            = void(__fastcall*)(void* outMtx44, const void* proj44, const void* view34);
using Fn_CamPlanes             = void(__fastcall*)(void* cam);
using Fn_SetCVarBool           = void(__fastcall*)(void* cvarMgr, void* cvar, bool val);
using Fn_POS_2D_Gen            = uint32_t(__fastcall*)(void* ctx, void* unk, uint8_t* dstBuf, const uint32_t* desc);
using Fn_POS_2D_Alt            = void(__fastcall*)(void* a1, void* ctx, float* out4);

// DX11 hooks
using Fn_Present               = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Fn_OMSetRenderTargets    = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using Fn_PSSetShaderResources  = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using Fn_ClearRTV              = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);

static Fn_COculusInit          o_COculusInit = nullptr;
static Fn_CreateDistortionMesh o_CreateDistortionMesh = nullptr;
static Fn_UpdateEyePoses       o_UpdateEyePoses = nullptr;
static Fn_PrepareEyeCameras    o_PrepareEyeCameras = nullptr;
static Fn_SelectEye            o_SelectEye = nullptr;
static Fn_ExecOculusPPFX       o_ExecOculusPPFX = nullptr;
static Fn_CmdPPFX_SetRT_Exec   o_CmdPPFX_SetRT_Exec = nullptr;
static Fn_RenderDistortionEye  o_RenderDistortionEye = nullptr;
static Fn_VoidSelf             o_BeginFrameTiming = nullptr;
static Fn_VoidSelf             o_EndFrameTiming = nullptr;
static Fn_VoidSelf             o_COculusShutdown = nullptr;
static Fn_GetQuat              o_GetQuat = nullptr;
static Fn_GetHeadMtx           o_GetHeadMtx = nullptr;
static Fn_AttachToWindow       o_AttachToWindow = nullptr;
static Fn_ApplyVideoInit       o_ApplyVideoInit = nullptr;
static Fn_RdPresentWrapper     o_RdPresentWrapper = nullptr;
static void(__fastcall*        o_OvrSet)(void*, float) = nullptr;
static void*(__fastcall*       o_OvrGet2f)(void*, float*) = nullptr;
static Fn_CInputCtor           o_CInputCtor = nullptr;
static Fn_CInputUpdate         o_CInputUpdate = nullptr;
static Fn_CGameInputUpdate     o_CGameInputUpdate = nullptr;
static Fn_CXInputUpdate        o_CXInputUpdate = nullptr;
static Fn_POS_2D_Gen           o_POS_2D_Gen = nullptr;
static Fn_POS_2D_Alt           o_POS_2D_Alt = nullptr;

static Fn_Present              o_Present = nullptr;
static Fn_OMSetRenderTargets   o_OMSetRenderTargets = nullptr;
static Fn_PSSetShaderResources o_PSSetShaderResources = nullptr;
static Fn_ClearRTV             o_ClearRTV = nullptr;

template <typename T>
static T EngPtr(uintptr_t rva) {
    return reinterpret_cast<T>(reinterpret_cast<uintptr_t>(g_hEngine) + rva);
}
template <typename T>
static T RdPtr(uintptr_t rva) {
    return reinterpret_cast<T>(reinterpret_cast<uintptr_t>(g_hRd3d11) + rva);
}

static void* GetOculusHelperSingleton() {
    if (!g_hEngine) return nullptr;
    auto pp = EngPtr<void**>(Engine::g_pOculusHelper);
    return pp ? *pp : nullptr;
}

static void FillFovFromXR(float* outOvrFov4, const XrFovf& xr) {
    // Engine 0x1802dbd70 expects: [0]=+UpTan, [1]=+DownTan, [2]=+LeftTan, [3]=+RightTan
    outOvrFov4[0] = std::tan(std::fabs(xr.angleUp));
    outOvrFov4[1] = std::tan(std::fabs(xr.angleDown));
    outOvrFov4[2] = std::tan(std::fabs(xr.angleLeft));
    outOvrFov4[3] = std::tan(std::fabs(xr.angleRight));
}

static void SyncOculusHelperFovAndRes(uint8_t* oh) {
    if (!oh) return;
    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    const XrFovf& fL = tr.valid ? tr.eyeFov[0] : g_OpenXR.GetDefaultFov(0);
    const XrFovf& fR = tr.valid ? tr.eyeFov[1] : g_OpenXR.GetDefaultFov(1);

    FillFovFromXR(reinterpret_cast<float*>(oh + Engine::OH::leftFovPort),  fL);
    FillFovFromXR(reinterpret_cast<float*>(oh + Engine::OH::rightFovPort), fR);

    float ipd = tr.valid ? tr.ipdMeters : 0.064f;
    if (ipd < 0.04f || ipd > 0.09f) ipd = 0.064f;
    *reinterpret_cast<float*>(oh + Engine::OH::fIPD) = ipd;

    // Align 2D HUD / sprite convergence offset cleanly at comfortable stereo depth (Z = 1.85m)
    float tanL = std::tan(fL.angleLeft);
    float tanR = std::tan(fL.angleRight);
    if ((tanR - tanL) > 0.05f) {
        float eyeX = -0.5f * ipd;
        constexpr float kHudDepthM = 1.85f;
        float ndcCenterL = (((-eyeX / kHudDepthM) - tanL) / (tanR - tanL)) * 2.0f - 1.0f;
        *reinterpret_cast<float*>(oh + Engine::OH::fHudShiftOffset) = ndcCenterL - 0.15f;
    }

    float vFovL = std::fabs(fL.angleUp) + std::fabs(fL.angleDown);
    float vFovR = std::fabs(fR.angleUp) + std::fabs(fR.angleDown);
    float hFovL = std::fabs(fL.angleLeft) + std::fabs(fL.angleRight);
    float hFovR = std::fabs(fR.angleLeft) + std::fabs(fR.angleRight);
    float cullFovRad = std::max(std::max(vFovL, vFovR), std::max(hFovL, hFovR)) * 1.25f;
    if (cullFovRad < 2.20f) cullFovRad = 2.20f;
    if (cullFovRad > 2.55f) cullFovRad = 2.55f;
    *reinterpret_cast<float*>(oh + Engine::OH::fStereoFovRad) = cullFovRad;

    static bool s_loggedCullFov = false;
    if (!s_loggedCullFov) {
        s_loggedCullFov = true;
        LogVR("[Engine] Wide stereo cullFovRad=%.2f rad (%.1f deg) written to OH+0x7C",
              cullFovRad, cullFovRad * VRMath::kRadToDeg);
    }

    int w = (int)g_OpenXR.GetEyeWidth();
    int h = (int)g_OpenXR.GetEyeHeight();
    *reinterpret_cast<int*>(oh + Engine::OH::eyeTexWidth)       = w;
    *reinterpret_cast<int*>(oh + Engine::OH::eyeTexHeight)      = h;
    int* vpL = reinterpret_cast<int*>(oh + Engine::OH::renderViewportL);
    vpL[0] = 0; vpL[1] = 0; vpL[2] = w; vpL[3] = h;
    int* vpR = reinterpret_cast<int*>(oh + Engine::OH::renderViewportR);
    vpR[0] = 0; vpR[1] = 0; vpR[2] = w; vpR[3] = h;
    *reinterpret_cast<int*>(oh + Engine::OH::eyeResWidth)       = w;
    *reinterpret_cast<int*>(oh + Engine::OH::eyeResHeight)      = h;
    int* eyeRect = reinterpret_cast<int*>(oh + Engine::OH::eyeViewportRect);
    eyeRect[0] = 0; eyeRect[1] = 0; eyeRect[2] = w; eyeRect[3] = h;
    eyeRect[4] = w; eyeRect[5] = h; eyeRect[6] = 0; eyeRect[7] = 0;
}

// ============================================================================
// COculusHelper Hooks
// ============================================================================

static void __fastcall Hook_COculusInit(void* self) {
    LogVR("Hook_COculusInit called (self=%p)", self);
    uint8_t* oh = reinterpret_cast<uint8_t*>(self);

    if (!g_Config.enableVR) {
        o_COculusInit(self);
        return;
    }

    if (!g_OpenXR.InitInstanceAndSystem()) {
        LogVR("OpenXR InitInstanceAndSystem failed inside COculusInit; falling back to flatscreen.");
        o_COculusInit(self);
        return;
    }

    // Enable stereo pipeline cleanly without LibOVR 0.4 HMD handle crashes
    *reinterpret_cast<uint32_t*>(g_dummyOvrHmd + 0x50) = 0x8u; // HmdCaps: ovrHmdCap_ExtendDesktop (checked at engine+0x226001)
    *reinterpret_cast<void**>(oh + Engine::OH::pHmd)           = g_dummyOvrHmd;
    *reinterpret_cast<bool*>(oh + Engine::OH::bCmdOculus)     = true;
    *reinterpret_cast<bool*>(oh + Engine::OH::bOvrInit)       = true;
    *reinterpret_cast<bool*>(oh + Engine::OH::bHmdPresent)    = true;
    *reinterpret_cast<bool*>(oh + Engine::OH::bStereoEnabled) = true;
    *reinterpret_cast<bool*>(oh + Engine::OH::b3DTV)          = false;
    *reinterpret_cast<bool*>(oh + Engine::OH::bOculusCmdLine) = true;
    *reinterpret_cast<bool*>(oh + Engine::OH::bDisableOculus) = false;

    SyncOculusHelperFovAndRes(oh);

    // Allocate Left & Right CBaseCamera (0x250 bytes each) using engine's exact MSVCR100 operator new
    using Fn_EngineNew = void*(__cdecl*)(size_t);
    auto fnEngNew = *EngPtr<Fn_EngineNew*>(Engine::IAT_OperatorNew);
    void* camL = fnEngNew ? fnEngNew(0x250) : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 0x250);
    void* camR = fnEngNew ? fnEngNew(0x250) : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 0x250);
    if (camL) std::memset(camL, 0, 0x250);
    if (camR) std::memset(camR, 0, 0x250);
    auto fnCamCtor = EngPtr<Fn_CBaseCameraCtor>(Engine::CBaseCamera_Ctor);
    if (camL) fnCamCtor(camL);
    if (camR) fnCamCtor(camR);
    *reinterpret_cast<void**>(oh + Engine::OH::pLeftCam)  = camL;
    *reinterpret_cast<void**>(oh + Engine::OH::pRightCam) = camR;

    LogVR("COculusHelper initialized for OpenXR stereo (%ux%u per eye).",
          g_OpenXR.GetEyeWidth(), g_OpenXR.GetEyeHeight());
}

static void ReleaseTrackedDX11Resources() {
    if (g_monoFallbackTex)   { g_monoFallbackTex->Release();   g_monoFallbackTex = nullptr; }
    if (g_capturedEyeTex[0]) { g_capturedEyeTex[0]->Release(); g_capturedEyeTex[0] = nullptr; }
    if (g_capturedEyeTex[1]) { g_capturedEyeTex[1]->Release(); g_capturedEyeTex[1] = nullptr; }
    if (g_backBufferRes)     { g_backBufferRes->Release();     g_backBufferRes = nullptr; }
}

static void __fastcall Hook_COculusShutdown(void* self) {
    ReleaseTrackedDX11Resources();
    g_OpenXR.Shutdown();

    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    if (oh) {
        // Clear dummy pHmd and bOvrInit before native shutdown calls ovrHmd_Destroy / ovr_Shutdown
        *reinterpret_cast<void**>(oh + Engine::OH::pHmd) = nullptr;
        *reinterpret_cast<bool*>(oh + Engine::OH::bOvrInit) = false;
    }
    if (o_COculusShutdown) {
        o_COculusShutdown(self);
    }
}

static void* __fastcall Hook_CreateDistortionMesh(void* self, int eye) {
    // Do NOT invoke LibOVR 0.4 distortion mesh builder; return non-null dummy so engine considers stereo valid
    return nullptr;
}

static char __fastcall Hook_AttachToWindow(void*, HWND, void*, void*) {
    return 1;
}

static void __fastcall Hook_OvrSet(void*, float) {
    // No-op: do not touch LibOVR 0.4 oh->pHmd
}

static void* __fastcall Hook_OvrGet2f(void*, float* out2f) {
    if (out2f) { out2f[0] = 0.0f; out2f[1] = 0.0f; }
    return out2f;
}

static void __fastcall Hook_BeginFrameTiming(void* self) {
    EngineHooks::TryLateInitD3D11();
}

static void __fastcall Hook_EndFrameTiming(void* self) {
    // Handled right before IDXGISwapChain::Present once both eye textures have executed on GPU
}

static void __fastcall Hook_UpdateEyePoses(void* self) {
    SyncOculusHelperFovAndRes(reinterpret_cast<uint8_t*>(self));
}

static void __fastcall Hook_ApplyVideoInit(void* rcx, void* rdx) {
    if (g_Config.enableVR) {
        uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
        if (oh) {
            // Pass the 0x180235e1f gate so engine invokes COculusHelper::Init cleanly even without -oculus
            *reinterpret_cast<bool*>(oh + Engine::OH::b3DTV) = true;
            *reinterpret_cast<bool*>(oh + Engine::OH::bDisableOculus) = false;
            LogVR("[Engine] Forcing COculusHelper::Init during video initialization.");
        }
    }
    o_ApplyVideoInit(rcx, rdx);
}

static void* __fastcall Hook_CInputCtor(void* self, void* hinst, void* hwnd, uint32_t flags) {
    LogVR("[Input] CInput::CInput called (self=%p, flags=0x%X -> forcing |=0x8)", self, flags);
    if (g_Config.enableVR) {
        flags |= 0x8u;
    }
    return o_CInputCtor(self, hinst, hwnd, flags);
}

static void __fastcall Hook_CGameInputUpdate(void* self) {
    static uint32_t s_calls = 0;
    ++s_calls;
    if (s_calls <= 3 || (s_calls % 300 == 0)) {
        const uint8_t* gi = reinterpret_cast<const uint8_t*>(self);
        uint32_t fl = *reinterpret_cast<const uint32_t*>(gi + 0x48);
        uint8_t b4ad7 = gi[0x4AD7];
        uint8_t b4ad8 = gi[0x4AD8];
        LogVR("[Input] CGameInput::Update #%u (tid=%u self=%p fl=0x%X b4AD7=%u b4AD8=%u)",
              s_calls, (unsigned)GetCurrentThreadId(), self, fl, (unsigned)b4ad7, (unsigned)b4ad8);
    }
    o_CGameInputUpdate(self);
}

static void __fastcall Hook_CInputUpdate(void* self) {
    static uint32_t s_calls = 0;
    ++s_calls;
    if (s_calls <= 3) {
        const uint8_t* inp = reinterpret_cast<const uint8_t*>(self);
        uint32_t fl = *reinterpret_cast<const uint32_t*>(inp + 0x48);
        uint32_t devCnt = *reinterpret_cast<const uint32_t*>(inp + 0x58);
        LogVR("[Input] CInput::Update #%u (self=%p fl=0x%X devCnt=%u)", s_calls, self, fl, devCnt);
    }
    o_CInputUpdate(self);
}

static void EnsureEngineXInputIATBound() {
    if (!g_hEngine || !g_Config.enableVR) return;
    static bool s_loggedOriginal = false;
    void** pSet  = EngPtr<void**>(0x007C5F10);
    void** pCaps = EngPtr<void**>(0x007C5F18);
    void** pGet  = EngPtr<void**>(0x007C5F20);
    if (!s_loggedOriginal && pGet && *pGet) {
        s_loggedOriginal = true;
        const uint8_t* fn = reinterpret_cast<const uint8_t*>(*pGet);
        LogVR("[Input] Original IAT XInputGetState=%p bytes=[%02X %02X %02X %02X %02X %02X %02X %02X]",
              *pGet, fn[0], fn[1], fn[2], fn[3], fn[4], fn[5], fn[6], fn[7]);
    }
    auto writeSlot = [](void** slot, void* target) {
        if (!slot || *slot == target) return;
        DWORD oldProt = 0;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
            *slot = target;
            VirtualProtect(slot, sizeof(void*), oldProt, &oldProt);
        }
    };
    writeSlot(pSet,  reinterpret_cast<void*>(&VR_Direct_XInputSetState));
    writeSlot(pCaps, reinterpret_cast<void*>(&VR_Direct_XInputGetCapabilities));
    writeSlot(pGet,  reinterpret_cast<void*>(&VR_Direct_XInputGetState));
}

static void __fastcall Hook_CXInputUpdate(void* self) {
    EnsureEngineXInputIATBound();
    uint8_t* dev = reinterpret_cast<uint8_t*>(self);
    uint32_t userIdx = *reinterpret_cast<uint32_t*>(dev + 0x80);
    uint32_t lastSt  = *reinterpret_cast<uint32_t*>(dev + 0x84);
    uint32_t tickCnt = *reinterpret_cast<uint32_t*>(dev + 0xC4);
    uint8_t  recInit = dev[0x8C];

    // Poll every frame once OpenXR is ready instead of waiting 30 ticks while disconnected
    if (userIdx == 0 && lastSt == 0x48Fu && (tickCnt == 0u || g_OpenXR.IsReady())) {
        *reinterpret_cast<uint32_t*>(dev + 0xC4) = 29u;
    }

    static int s_logIdx0 = 0;
    bool shouldLog = (userIdx == 0 && s_logIdx0 < 4);
    if (shouldLog) {
        ++s_logIdx0;
        uint8_t devDis   = dev[0x60];
        uint8_t globDis  = g_hEngine ? *EngPtr<uint8_t*>(0x00A4DD04) : 255;
        void* iatXGet    = g_hEngine ? *EngPtr<void**>(0x007C5F20) : nullptr;
        void** vtbl      = *reinterpret_cast<void***>(dev);
        LogVR("[Input] CXInputDevice::Update PRE (idx=0 tick=%u lastSt=0x%X rec=%u devDis=%u globDis=%u iat=%p vt15=%p)",
              tickCnt, lastSt, (unsigned)recInit, (unsigned)devDis, (unsigned)globDis, iatXGet, vtbl ? vtbl[15] : nullptr);
    }
    o_CXInputUpdate(self);
    if (shouldLog) {
        uint32_t tickAfter   = *reinterpret_cast<uint32_t*>(dev + 0xC4);
        uint32_t lastStAfter = *reinterpret_cast<uint32_t*>(dev + 0x84);
        uint32_t pktAfter    = *reinterpret_cast<uint32_t*>(dev + 0xA0);
        LogVR("[Input] CXInputDevice::Update POST (tick=%u lastSt=0x%X pkt=%u rec=%u)",
              tickAfter, lastStAfter, pktAfter, (unsigned)dev[0x8C]);
    }
}

static void __fastcall Hook_RdPresentWrapper() {
    if (g_Config.enableVR && !g_dx11HooksInstalled.load()) {
        EngineHooks::TryLateInitD3D11();
    }
    if (g_OpenXR.IsReady()) {
        g_OpenXR.BeginFrame();
    } else if (g_OpenXR.IsInstanceReady()) {
        g_OpenXR.PollEvents();
    }
    o_RdPresentWrapper();
}

static void* __fastcall Hook_SelectEye(bool rightEye) {
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    if (oh && g_OpenXR.IsReady()) {
        // Keep i_pp_OculusOnTV = 1 so oculus.ppfx draws RIFT_L and RIFT_R via TV3d.mat (which binds slot 8
        // on backbuffer and then clears RIFT_L/RIFT_R) and SKIPS CmdPPFX_OculusDistortionMesh!
        void* cvarMgr = *EngPtr<void**>(Engine::g_pCVarMgr);
        void* cvarOnTV = *reinterpret_cast<void**>(oh + Engine::OH::cvar_OculusOnTV);
        if (cvarMgr && cvarOnTV) {
            EngPtr<Fn_SetCVarBool>(Engine::CVarMgr_SetBoolOrValue)(cvarMgr, cvarOnTV, true);
        }
    }
    return o_SelectEye(rightEye);
}

static bool ComputeStereoHudNdcRect(bool rightEye, float kHalfW, float kHalfH, float kDepthM, float yCenterM,
                                      float& outNdcL, float& outNdcR, float& outNdcT, float& outNdcB) {
    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    int eye = rightEye ? 1 : 0;
    const XrFovf& f = tr.valid ? tr.eyeFov[eye] : g_OpenXR.GetDefaultFov(eye);
    float ipd = (tr.valid && tr.ipdMeters >= 0.04f && tr.ipdMeters <= 0.09f) ? tr.ipdMeters : 0.064f;
    float tanL = std::tan(f.angleLeft);
    float tanR = std::tan(f.angleRight);
    float tanD = std::tan(f.angleDown);
    float tanU = std::tan(f.angleUp);
    if ((tanR - tanL) <= 0.05f || (tanU - tanD) <= 0.05f || kDepthM <= 0.1f) return false;

    float eyeX = rightEye ? (+0.5f * ipd) : (-0.5f * ipd);
    float u0   = (((-kHalfW - eyeX) / kDepthM) - tanL) / (tanR - tanL);
    float u1   = (((+kHalfW - eyeX) / kDepthM) - tanL) / (tanR - tanL);
    float vBot = (((yCenterM - kHalfH) / kDepthM) - tanD) / (tanU - tanD);
    float vTop = (((yCenterM + kHalfH) / kDepthM) - tanD) / (tanU - tanD);
    outNdcL = u0 * 2.0f - 1.0f;
    outNdcR = u1 * 2.0f - 1.0f;
    outNdcB = vBot * 2.0f - 1.0f;
    outNdcT = vTop * 2.0f - 1.0f;
    return true;
}

static bool SafeQueryViewportUIRes(uint32_t& out39C, uint32_t& out3A0, uint32_t& outCrW, uint32_t& outCrH) {
    out39C = 0; out3A0 = 0; outCrW = 0; outCrH = 0;
    if (!g_hEngine) return false;
    __try {
        void* vpMgr = *EngPtr<void**>(Engine::g_pViewportMgr);
        if (!vpMgr) return false;
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(vpMgr);
        out39C = *reinterpret_cast<const uint32_t*>(bytes + 0x39C);
        out3A0 = *reinterpret_cast<const uint32_t*>(bytes + 0x3A0);
        uintptr_t* vtbl = *reinterpret_cast<uintptr_t**>(vpMgr);
        if (vtbl) {
            using FnGetDim = uint32_t(__fastcall*)(void*);
            auto fnW = reinterpret_cast<FnGetDim>(vtbl[0x118 / 8]);
            auto fnH = reinterpret_cast<FnGetDim>(vtbl[0x120 / 8]);
            if (fnW) outCrW = fnW(vpMgr);
            if (fnH) outCrH = fnH(vpMgr);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void RemapPos2DConstant(float* out4, const char* tag) {
    if (!out4 || !g_Config.enableVR || !g_OpenXR.IsReady()) return;
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    if (!oh || !*reinterpret_cast<bool*>(oh + Engine::OH::bStereoEnabled)) return;
    if (*reinterpret_cast<bool*>(oh + Engine::OH::bExecutingOculusPPFX)) return;
    if (g_boundEyeRTV < 0 && !g_inSpritePass.load()) return;

    float orig0 = out4[0], orig1 = out4[1], orig2 = out4[2], orig3 = out4[3];
    // Pixel-space 2D HUD constants have small scale (+2/W, -2/H); leave normalized fullscreen [-1..1] quads untouched.
    if (orig0 <= 0.0f || orig0 >= 0.02f || orig1 >= 0.0f || orig1 <= -0.02f) {
        return;
    }

    // Exact canvas dimensions mapped by the shader's orig[0..1] (+2/canvasW, -2/canvasH)
    float uiW = 2.0f / orig0;
    float uiH = -2.0f / orig1;
    if (uiW <= 64.0f || uiH <= 64.0f) return;

    constexpr float kHudDepthM = 1.85f;
    constexpr float kHalfW     = 0.90f;
    float kHalfH = kHalfW * (uiH / uiW);
    bool rightEye = (g_boundEyeRTV >= 0)
        ? (g_boundEyeRTV == 1)
        : (*reinterpret_cast<bool*>(oh + Engine::OH::bRightEyeSelected) != false);

    float ndcL = -0.6f, ndcR = 0.6f, ndcT = 0.5f, ndcB = -0.5f;
    if (!ComputeStereoHudNdcRect(rightEye, kHalfW, kHalfH, kHudDepthM, -0.02f, ndcL, ndcR, ndcT, ndcB)) {
        return;
    }

    static bool s_loggedGen = false;
    static bool s_loggedAlt = false;
    bool* pLogged = (tag[7] == 'A') ? &s_loggedAlt : &s_loggedGen;
    if (!*pLogged) {
        *pLogged = true;
        LogVR("[HUD-VR] %s orig=(%.6f,%.6f,%.3f,%.3f) ui=(%.0fx%.0f) boundEye=%d -> ndc=[%.3f..%.3f, %.3f..%.3f]",
              tag, orig0, orig1, orig2, orig3, uiW, uiH, g_boundEyeRTV,
              ndcL, ndcR, ndcB, ndcT);
    }

    if (!g_Config.showGameHud && GameplayVR::IsInLiveFppHudHideAllowed()) {
        out4[0] = 0.0f;
        out4[1] = 0.0f;
        out4[2] = -10.0f;
        out4[3] = -10.0f;
        return;
    }

    out4[0] = orig0 * 0.5f * (ndcR - ndcL);
    out4[1] = orig1 * 0.5f * (ndcT - ndcB);
    out4[2] = ndcL;
    out4[3] = ndcT;
}

static uint32_t __fastcall Hook_POS_2D_Gen(void* ctx, void* unk, uint8_t* dstBuf, const uint32_t* desc) {
    uint32_t res = o_POS_2D_Gen(ctx, unk, dstBuf, desc);
    if (dstBuf && desc) {
        size_t offBytes = static_cast<size_t>(desc[2]) >> 8;
        float* out4 = reinterpret_cast<float*>(dstBuf + offBytes);
        RemapPos2DConstant(out4, "POS_2D_Gen");
    }
    return res;
}

static void __fastcall Hook_POS_2D_Alt(void* a1, void* ctx, float* out4) {
    o_POS_2D_Alt(a1, ctx, out4);
    if (out4) {
        RemapPos2DConstant(out4, "POS_2D_Alt");
    }
}

static void __fastcall Hook_ExecOculusPPFX(void* renderCtx) {
    static int s_ppfxCallLogs = 0;
    if (GameplayVR::IsInFppGameplay() && s_ppfxCallLogs < 5 && g_hEngine) {
        ++s_ppfxCallLogs;
        uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
        uintptr_t rva = (retAddr >= reinterpret_cast<uintptr_t>(g_hEngine)) ? (retAddr - reinterpret_cast<uintptr_t>(g_hEngine)) : 0;
        LogVR("[HUD-VR] ExecOculusPPFX callerRVA=0x%llX eyeSubmitted=[%d,%d] inSprite=%d",
              (unsigned long long)rva, g_OpenXR.IsEyeSubmitted(0) ? 1 : 0, g_OpenXR.IsEyeSubmitted(1) ? 1 : 0, g_inSpritePass.load() ? 1 : 0);
    }
    g_inSpritePass.store(false);
    // Also guarantee i_pp_OculusOnTV = 1 right before executing oculus.ppfx
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    if (oh && g_OpenXR.IsReady()) {
        void* cvarMgr = *EngPtr<void**>(Engine::g_pCVarMgr);
        void* cvarOnTV = *reinterpret_cast<void**>(oh + Engine::OH::cvar_OculusOnTV);
        if (cvarMgr && cvarOnTV) {
            EngPtr<Fn_SetCVarBool>(Engine::CVarMgr_SetBoolOrValue)(cvarMgr, cvarOnTV, true);
        }
    }
    o_ExecOculusPPFX(renderCtx);
}

static void __fastcall Hook_CmdPPFX_SetRT_Exec(void* cmd, void* renderCtx) {
    if (g_inSpritePass.load() && cmd && g_Config.enableVR && g_OpenXR.IsReady()) {
        int rtIdx = *reinterpret_cast<const int*>(reinterpret_cast<const uint8_t*>(cmd) + 0x10);
        if (rtIdx < 0) {
            uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
            if (oh && !oh[Engine::OH::bExecutingOculusPPFX]) {
                if (g_riftLBufIdx < 0 || g_riftRBufIdx < 0) {
                    void* texMgr = *EngPtr<void**>(Engine::g_pTexMgr);
                    auto fnFindBuf = EngPtr<Fn_FindBufferIdx>(Engine::TexMgr_FindBufferIdxByName);
                    if (texMgr && fnFindBuf) {
                        g_riftLBufIdx = fnFindBuf(texMgr, "RIFT_L");
                        g_riftRBufIdx = fnFindBuf(texMgr, "RIFT_R");
                    }
                }
                int targetIdx = oh[Engine::OH::bRightEyeSelected] ? g_riftRBufIdx : g_riftLBufIdx;
                if (targetIdx >= 0) {
                    static bool s_loggedRedirect = false;
                    if (!s_loggedRedirect) {
                        s_loggedRedirect = true;
                        LogVR("[HUD-VR] Redirecting sprite53 SetRenderTarget(backbuffer) -> RIFT_L(idx=%d) / RIFT_R(idx=%d) hudShift=%.3f",
                              g_riftLBufIdx, g_riftRBufIdx, *reinterpret_cast<const float*>(oh + Engine::OH::fHudShiftOffset));
                    }
                    alignas(8) uint8_t cmdCopy[0x28];
                    std::memcpy(cmdCopy, cmd, sizeof(cmdCopy));
                    *reinterpret_cast<int*>(cmdCopy + 0x10) = targetIdx;
                    *reinterpret_cast<uint32_t*>(cmdCopy + 0x14) = 0u;
                    *reinterpret_cast<uint32_t*>(cmdCopy + 0x20) &= ~0x1Cu; // Never clear color/depth/stencil so 3D scene stays intact
                    o_CmdPPFX_SetRT_Exec(cmdCopy, renderCtx);
                    return;
                }
            }
        }
    }
    o_CmdPPFX_SetRT_Exec(cmd, renderCtx);
}

static void __fastcall Hook_RenderDistortionEye(void* self, void* ctx, void* tex) {
    // No-op: OpenXR runtime handles barrel distortion
}

static void* __fastcall Hook_GetQuat(void* self, void* outQuat) {
    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (tr.valid && outQuat) {
        float* q = reinterpret_cast<float*>(outQuat);
        q[0] = tr.headQuat.x;
        q[1] = tr.headQuat.y;
        q[2] = tr.headQuat.z;
        q[3] = tr.headQuat.w;
        return outQuat;
    }
    return o_GetQuat(self, outQuat);
}

static void* __fastcall Hook_GetHeadMtx(void* self, void* outMtx34) {
    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (tr.valid && outMtx34) {
        VRMath::Mtx34 m;
        VRMath::QuatToMtx34(tr.headQuat, tr.headPos * g_Config.worldScale, m);
        std::memcpy(outMtx34, m.m, sizeof(m));
        return outMtx34;
    }
    return o_GetHeadMtx(self, outMtx34);
}

static void __fastcall Hook_PrepareEyeCameras(void* srcCam) {
    if (!srcCam) return;
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    VRFrameTracking tr{};
    XrView usedViews[2] = {};
    g_OpenXR.GetTrackingSnapshot(tr, usedViews);
    if (oh) {
        SyncOculusHelperFovAndRes(oh);
    }
    if (!oh || !tr.valid) {
        o_PrepareEyeCameras(srcCam);
        return;
    }

    uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
    uintptr_t callerRVA = (g_hEngine && retAddr >= reinterpret_cast<uintptr_t>(g_hEngine))
        ? (retAddr - reinterpret_cast<uintptr_t>(g_hEngine))
        : 0;
    g_inSpritePass.store(callerRVA == 0x228700);

    // Read base camera world transform (CBaseCamera+0x40) BEFORE modifying anything
    const uint8_t* srcBytes = reinterpret_cast<const uint8_t*>(srcCam);
    const VRMath::Mtx34* srcWorld = reinterpret_cast<const VRMath::Mtx34*>(srcBytes + Engine::Cam::mtxWorld34);
    VRMath::Vec3 srcPos = VRMath::Mtx34GetPos(*srcWorld);
    VRMath::Vec3 srcUp  = VRMath::Mtx34GetUp(*srcWorld);
    VRMath::Vec3 srcFwd = VRMath::Mtx34GetForward(*srcWorld);
    uint8_t srcOrtho = srcBytes[Engine::Cam::bFlagOrtho];
    uint8_t srcRH    = srcBytes[Engine::Cam::bFlagRH];
    float   srcNear  = *reinterpret_cast<const float*>(srcBytes + 0x160);
    float   srcFar   = *reinterpret_cast<const float*>(srcBytes + 0x164);

    // Log each distinct (callerRVA, ortho, upNeg) camera pass once for full visibility
    {
        struct SeenPass { uintptr_t rva; uint8_t ortho; uint8_t upNeg; };
        static SeenPass s_seen[16] = {};
        static int s_seenCount = 0;
        uint8_t upNeg = (srcUp.y < -0.5f) ? 1 : 0;
        bool found = false;
        for (int i = 0; i < s_seenCount; ++i) {
            if (s_seen[i].rva == callerRVA && s_seen[i].ortho == srcOrtho && s_seen[i].upNeg == upNeg) {
                found = true;
                break;
            }
        }
        if (!found && s_seenCount < 16) {
            s_seen[s_seenCount++] = { callerRVA, srcOrtho, upNeg };
            LogVR("[StereoDiag-Pass] #%d callerRVA=0x%llX srcPos=(%.2f,%.2f,%.2f) srcUp=(%.2f,%.2f,%.2f) srcFwd=(%.2f,%.2f,%.2f) near=%.3f far=%.1f RH=%u Ortho=%u",
                  s_seenCount, (unsigned long long)callerRVA,
                  srcPos.x, srcPos.y, srcPos.z,
                  srcUp.x, srcUp.y, srcUp.z,
                  srcFwd.x, srcFwd.y, srcFwd.z,
                  srcNear, srcFar, (unsigned)srcRH, (unsigned)srcOrtho);
        }
    }

    // 2D UI / Menu sprite cameras (orthographic or inverted-Y screen space like Up=(0,-1,0))
    // or non-upright top-down helper cameras must preserve srcCam's own basis with clean stereo framing.
    bool is2DUIPass = (srcOrtho != 0) || (srcUp.y < -0.5f) || (std::fabs(srcUp.y) < 0.25f && std::fabs(srcFwd.y) > 0.9f);
    if (is2DUIPass) {
        uint8_t* camL = *reinterpret_cast<uint8_t**>(oh + Engine::OH::pLeftCam);
        uint8_t* camR = *reinterpret_cast<uint8_t**>(oh + Engine::OH::pRightCam);
        if (srcOrtho == 0 && srcUp.y < -0.5f && srcPos.z > 10.0f && srcPos.x > 100.0f && camL && camR) {
            auto fnCamCopy = EngPtr<Fn_CBaseCameraCopy>(Engine::CBaseCamera_Copy);
            auto fnSetFov  = EngPtr<Fn_SetEyeFovProj>(Engine::COculusHelper_SetEyeFovProj);
            auto fnMtxInv  = EngPtr<Fn_Mtx34Inverse>(Engine::Mtx34_Inverse);
            auto fnMulPV   = EngPtr<Fn_Mtx44MulPV>(Engine::Mtx44_MulProjectionView);
            auto fnPlanes1 = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes1);
            auto fnPlanes2 = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes2);
            auto fnPlanes3 = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes3);

            fnCamCopy(camL, srcCam, true);
            fnCamCopy(camR, srcCam, true);

            if (*reinterpret_cast<float*>(camL + 0x164) < 5000.0f) *reinterpret_cast<float*>(camL + 0x164) = 100000.0f;
            if (*reinterpret_cast<float*>(camR + 0x164) < 5000.0f) *reinterpret_cast<float*>(camR + 0x164) = 100000.0f;

            fnSetFov(reinterpret_cast<float*>(oh + Engine::OH::leftFovPort),  camL);
            fnSetFov(reinterpret_cast<float*>(oh + Engine::OH::rightFovPort), camR);

            float ipd = (tr.ipdMeters >= 0.04f && tr.ipdMeters <= 0.09f) ? tr.ipdMeters : 0.064f;
            constexpr float kHudDepthM = 1.85f;
            constexpr float kHudHalfW  = 0.90f;
            float scaleU    = srcPos.x / kHudHalfW;
            float camZ      = kHudDepthM * scaleU;
            float eyeShiftX = (0.5f * ipd) * scaleU;

            bool hideHudNow = (!g_Config.showGameHud && callerRVA == 0x228700 && GameplayVR::IsInLiveFppHudHideAllowed());
            if (hideHudNow) {
                camZ = -50000.0f;
            }

            VRMath::Vec3 srcRight    = VRMath::Mtx34GetRight(*srcWorld);
            VRMath::Vec3 canvasCenter = { srcPos.x, srcPos.y, 0.0f };
            VRMath::Vec3 camBase      = canvasCenter - (srcFwd * camZ) + (srcUp * (0.02f * scaleU));

            VRMath::Mtx34* wL = reinterpret_cast<VRMath::Mtx34*>(camL + Engine::Cam::mtxWorld34);
            VRMath::Mtx34* wR = reinterpret_cast<VRMath::Mtx34*>(camR + Engine::Cam::mtxWorld34);
            VRMath::Vec3 posL = camBase - (srcRight * eyeShiftX);
            VRMath::Vec3 posR = camBase + (srcRight * eyeShiftX);
            wL->m[3] = posL.x; wL->m[7] = posL.y; wL->m[11] = posL.z;
            wR->m[3] = posR.x; wR->m[7] = posR.y; wR->m[11] = posR.z;

            uint8_t* uiCams[2] = { camL, camR };
            for (int e = 0; e < 2; ++e) {
                fnMtxInv(uiCams[e] + Engine::Cam::mtxView34, uiCams[e] + Engine::Cam::mtxWorld34);
                fnMulPV(uiCams[e] + Engine::Cam::mtxCombined44,
                        uiCams[e] + Engine::Cam::mtxProj44,
                        uiCams[e] + Engine::Cam::mtxView34);
                fnPlanes1(uiCams[e]);
                fnPlanes2(uiCams[e]);
                fnPlanes3(uiCams[e]);
            }

            static bool s_loggedXuiStereo = false;
            if (!s_loggedXuiStereo) {
                s_loggedXuiStereo = true;
                LogVR("[HUD-VR] XUI stereo camera framed (callerRVA=0x%llX srcPos=(%.1f,%.1f,%.1f) -> camZ=%.1f eyeShiftX=%.2f)",
                      (unsigned long long)callerRVA, srcPos.x, srcPos.y, srcPos.z, camZ, eyeShiftX);
            }
            return;
        }
        o_PrepareEyeCameras(srcCam);
        return;
    }

    uint8_t* camL = *reinterpret_cast<uint8_t**>(oh + Engine::OH::pLeftCam);
    uint8_t* camR = *reinterpret_cast<uint8_t**>(oh + Engine::OH::pRightCam);
    if (!camL || !camR) {
        o_PrepareEyeCameras(srcCam);
        return;
    }

    auto fnCamCopy   = EngPtr<Fn_CBaseCameraCopy>(Engine::CBaseCamera_Copy);
    auto fnSetFov    = EngPtr<Fn_SetEyeFovProj>(Engine::COculusHelper_SetEyeFovProj);
    auto fnMtxInv    = EngPtr<Fn_Mtx34Inverse>(Engine::Mtx34_Inverse);
    auto fnMulPV     = EngPtr<Fn_Mtx44MulPV>(Engine::Mtx44_MulProjectionView);
    auto fnPlanes1   = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes1);
    auto fnPlanes2   = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes2);
    auto fnPlanes3   = EngPtr<Fn_CamPlanes>(Engine::CBaseCamera_UpdatePlanes3);

    // Clone srcCam parameters (near/far clip, flags, base anchor)
    fnCamCopy(camL, srcCam, true);
    fnCamCopy(camR, srcCam, true);

    // Tighten near clip plane for close VR hands/weapons/assets without collapsing depth precision
    if (srcNear > 0.05f && srcNear < 2.0f) {
        *reinterpret_cast<float*>(camL + 0x160) = 0.05f;
        *reinterpret_cast<float*>(camR + 0x160) = 0.05f;
    } else if (srcNear > 0.0f && srcNear < 0.03f) {
        *reinterpret_cast<float*>(camL + 0x160) = 0.03f;
        *reinterpret_cast<float*>(camR + 0x160) = 0.03f;
    }

    fnSetFov(reinterpret_cast<float*>(oh + Engine::OH::leftFovPort),  camL);
    fnSetFov(reinterpret_cast<float*>(oh + Engine::OH::rightFovPort), camR);

    ULONGLONG nowMs = GetTickCount64();
    bool fppRecent = false;
    float yawOverride = 0.0f;
    VRMath::Vec3 fppBasePos = {};
    {
        std::lock_guard<std::mutex> lock(g_fppAnchorMutex);
        fppRecent = g_hasYawOverride && ((nowMs - g_lastYawOverrideMs) < 200ull);
        yawOverride = g_yawOverrideRad;
        fppBasePos = g_fppBasePos;
    }
    float bodyYaw = fppRecent ? yawOverride : VRMath::ExtractYawFromForward(srcFwd);
    VRMath::Vec3 anchorPos = fppRecent ? fppBasePos : srcPos;
    g_lastBodyYawRad = bodyYaw;

    VRMath::Quat bodyRot = VRMath::QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, bodyYaw);

    // Anchor: anchorPos represents standing eye height in game world; HMD delta is relative to recentered eye baseline
    VRMath::Vec3 headWorldDelta = VRMath::RotateVec(bodyRot, tr.headPos * g_Config.worldScale);
    g_lastHeadWorldPos  = anchorPos + headWorldDelta;
    g_lastHeadWorldQuat = VRMath::QuatNormalize(VRMath::QuatMul(bodyRot, tr.headQuat));
    g_lastHeadWorldUpdateMs = nowMs;

    uint8_t* cams[2] = { camL, camR };
    for (int e = 0; e < 2; ++e) {
        VRMath::Vec3 eyeDelta = VRMath::RotateVec(bodyRot, tr.eyePos[e] * g_Config.worldScale);
        VRMath::Vec3 eyePos   = anchorPos + eyeDelta;
        VRMath::Quat eyeQuat  = VRMath::QuatNormalize(VRMath::QuatMul(bodyRot, tr.eyeQuat[e]));

        VRMath::Mtx34* eyeWorld = reinterpret_cast<VRMath::Mtx34*>(cams[e] + Engine::Cam::mtxWorld34);
        VRMath::QuatToMtx34(eyeQuat, eyePos, *eyeWorld);

        fnMtxInv(cams[e] + Engine::Cam::mtxView34, eyeWorld);
        fnMulPV(cams[e] + Engine::Cam::mtxCombined44,
                cams[e] + Engine::Cam::mtxProj44,
                cams[e] + Engine::Cam::mtxView34);
        fnPlanes1(cams[e]);
        fnPlanes2(cams[e]);
        fnPlanes3(cams[e]);
    }

    g_OpenXR.PushRenderedFrameViews(usedViews);

    static bool s_loggedCamDiag = false;
    if (!s_loggedCamDiag) {
        s_loggedCamDiag = true;
        const float* pL = reinterpret_cast<const float*>(camL + Engine::Cam::mtxProj44);
        const float* pR = reinterpret_cast<const float*>(camR + Engine::Cam::mtxProj44);
        const float* w  = reinterpret_cast<const float*>(camL + Engine::Cam::mtxWorld34);
        float cullFov = *reinterpret_cast<const float*>(oh + Engine::OH::fStereoFovRad);
        LogVR("[StereoDiag-3D] callerRVA=0x%llX fpp=%d srcPos=(%.2f,%.2f,%.2f) ipd=%.4f near=%.3f->%.3f cullFov=%.2f pL=[%.3f,%.3f,%.3f,%.3f] pR02=%.3f up=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f)",
              (unsigned long long)callerRVA, fppRecent ? 1 : 0,
              srcPos.x, srcPos.y, srcPos.z, tr.ipdMeters,
              srcNear, *reinterpret_cast<const float*>(camL + 0x160), cullFov,
              pL[0], pL[2], pL[5], pL[6], pR[2],
              w[1], w[5], w[9], -w[2], -w[6], -w[10]);
    }
}

// ============================================================================
// DX11 Hooks (capture RIFT_L & RIFT_R cleanly on execution thread + Present)
// ============================================================================

static ID3D11Texture2D* CopyBackbufferToSRVTexture(IDXGISwapChain* sc) {
    if (!sc || !g_dx11Device || !g_dx11Context) return nullptr;
    ID3D11Texture2D* bb = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb) return nullptr;

    D3D11_TEXTURE2D_DESC bbd = {};
    bb->GetDesc(&bbd);
    DXGI_FORMAT safeFmt = bbd.Format;
    if (safeFmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) safeFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (safeFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) safeFmt = DXGI_FORMAT_B8G8R8A8_UNORM;

    if (!g_monoFallbackTex || g_monoFallbackW != bbd.Width || g_monoFallbackH != bbd.Height || g_monoFallbackFmt != safeFmt) {
        if (g_monoFallbackTex) { g_monoFallbackTex->Release(); g_monoFallbackTex = nullptr; }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = bbd.Width;
        td.Height = bbd.Height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = safeFmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(g_dx11Device->CreateTexture2D(&td, nullptr, &g_monoFallbackTex))) {
            g_monoFallbackW = bbd.Width;
            g_monoFallbackH = bbd.Height;
            g_monoFallbackFmt = safeFmt;
        }
    }

    if (g_monoFallbackTex) {
        if (bbd.SampleDesc.Count > 1) {
            g_dx11Context->ResolveSubresource(g_monoFallbackTex, 0, bb, 0, safeFmt);
        } else {
            g_dx11Context->CopyResource(g_monoFallbackTex, bb);
        }
    }
    bb->Release();
    return g_monoFallbackTex;
}

static HRESULT STDMETHODCALLTYPE Hook_Present(IDXGISwapChain* sc, UINT syncInterval, UINT flags) {
    if (g_Config.enableVR && !g_dx11HooksInstalled.load()) {
        EngineHooks::TryLateInitD3D11();
    }
    if (g_OpenXR.IsReady() && g_OpenXR.IsFrameBegun()) {
        // If 3D stereo eyes weren't submitted (e.g., intro videos, loading screens, or 2D Main Menu),
        // mirror the live desktop backbuffer cleanly into both eyes so menus are visible in headset.
        if (!g_OpenXR.IsEyeSubmitted(0) || !g_OpenXR.IsEyeSubmitted(1)) {
            ID3D11Texture2D* monoTex = CopyBackbufferToSRVTexture(sc);
            if (monoTex) {
                static bool s_loggedMono = false;
                if (!s_loggedMono) {
                    s_loggedMono = true;
                    LogVR("[DX11] Submitting 2D/Menu backbuffer fallback (%ux%u) to OpenXR.", g_monoFallbackW, g_monoFallbackH);
                }
                if (!g_OpenXR.IsEyeSubmitted(0)) g_OpenXR.SubmitEye(0, monoTex, false);
                if (!g_OpenXR.IsEyeSubmitted(1)) g_OpenXR.SubmitEye(1, monoTex, false);
            }
        }
        g_OpenXR.EndFrame();
    }
    g_eyeCaptureCursor = 0;

    HRESULT hr = o_Present(sc, g_OpenXR.IsReady() ? 0u : syncInterval, flags);

    if (g_OpenXR.IsReady()) {
        // Kick off next OpenXR frame timing strictly on the DX11 render thread
        g_OpenXR.BeginFrame();
        GameplayVR::TickAuto();
    } else if (g_OpenXR.IsInstanceReady()) {
        g_OpenXR.PollEvents();
    }
    return hr;
}

static void STDMETHODCALLTYPE Hook_OMSetRenderTargets(
    ID3D11DeviceContext* ctx, UINT numViews, ID3D11RenderTargetView* const* ppRTVs, ID3D11DepthStencilView* pDSV)
{
    g_isBoundToBackBuffer = false;
    g_boundEyeRTV = -1;
    if (numViews >= 1 && ppRTVs && ppRTVs[0]) {
        ID3D11Resource* res = nullptr;
        ppRTVs[0]->GetResource(&res);
        if (res) {
            if (res == g_backBufferRes) {
                g_isBoundToBackBuffer = true;
            } else if (res == g_capturedEyeTex[0]) {
                g_boundEyeRTV = 0;
            } else if (res == g_capturedEyeTex[1]) {
                g_boundEyeRTV = 1;
            }
            res->Release();
        }
    }
    o_OMSetRenderTargets(ctx, numViews, ppRTVs, pDSV);
}

static void STDMETHODCALLTYPE Hook_PSSetShaderResources(
    ID3D11DeviceContext* ctx, UINT startSlot, UINT numViews, ID3D11ShaderResourceView* const* ppSRVs)
{
    if (g_isBoundToBackBuffer && ppSRVs && numViews > 0 && g_OpenXR.IsReady()) {
        const uint32_t targetW = g_OpenXR.GetEyeWidth();
        const uint32_t targetH = g_OpenXR.GetEyeHeight();
        for (UINT i = 0; i < numViews; ++i) {
            if (!ppSRVs[i]) continue;
            ID3D11Resource* res = nullptr;
            ppSRVs[i]->GetResource(&res);
            if (!res) continue;

            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex) {
                D3D11_TEXTURE2D_DESC desc = {};
                tex->GetDesc(&desc);
                bool validEyeFmt = (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                                    desc.Format == DXGI_FORMAT_R11G11B10_FLOAT ||
                                    desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                                    desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                    desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                                    desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
                if (desc.Width == targetW && desc.Height == targetH &&
                    (desc.BindFlags & D3D11_BIND_RENDER_TARGET) && validEyeFmt)
                {
                    // In oculus.ppfx order: RIFT_L is drawn onto backbuffer first, then RIFT_R
                    if (g_eyeCaptureCursor == 0) {
                        if (g_capturedEyeTex[0] != tex) {
                            if (g_capturedEyeTex[0]) g_capturedEyeTex[0]->Release();
                            g_capturedEyeTex[0] = tex;
                            tex->AddRef();
                            LogVR("Captured RIFT_L texture (%ux%u fmt=%d)", desc.Width, desc.Height, (int)desc.Format);
                        }
                        if (g_OpenXR.IsFrameBegun() && !g_OpenXR.IsEyeSubmitted(0)) {
                            g_OpenXR.SubmitEye(0, tex, false);
                        }
                        g_eyeCaptureCursor = 1;
                    } else if (g_eyeCaptureCursor == 1 && tex != g_capturedEyeTex[0]) {
                        if (g_capturedEyeTex[1] != tex) {
                            if (g_capturedEyeTex[1]) g_capturedEyeTex[1]->Release();
                            g_capturedEyeTex[1] = tex;
                            tex->AddRef();
                            LogVR("Captured RIFT_R texture (%ux%u fmt=%d)", desc.Width, desc.Height, (int)desc.Format);
                        }
                        if (g_OpenXR.IsFrameBegun() && !g_OpenXR.IsEyeSubmitted(1)) {
                            g_OpenXR.SubmitEye(1, tex, false);
                        }
                        g_eyeCaptureCursor = 2;
                    }
                }
                tex->Release();
            }
            res->Release();
        }
    }
    o_PSSetShaderResources(ctx, startSlot, numViews, ppSRVs);
}

static void STDMETHODCALLTYPE Hook_ClearRTV(
    ID3D11DeviceContext* ctx, ID3D11RenderTargetView* pRTV, const FLOAT colorRGBA[4])
{
    // Safety net: if RIFT_L or RIFT_R is about to be cleared and wasn't submitted yet during PSSetShaderResources,
    // capture & submit BEFORE ClearRenderTargetView wipes it to black!
    if (pRTV && g_OpenXR.IsReady() && g_OpenXR.IsFrameBegun() && (g_capturedEyeTex[0] || g_capturedEyeTex[1])) {
        ID3D11Resource* res = nullptr;
        pRTV->GetResource(&res);
        if (res) {
            if (res == g_capturedEyeTex[0] && !g_OpenXR.IsEyeSubmitted(0)) {
                g_OpenXR.SubmitEye(0, g_capturedEyeTex[0], false);
            } else if (res == g_capturedEyeTex[1] && !g_OpenXR.IsEyeSubmitted(1)) {
                g_OpenXR.SubmitEye(1, g_capturedEyeTex[1], false);
            }
            res->Release();
        }
    }
    o_ClearRTV(ctx, pRTV, colorRGBA);
}

void EngineHooks::HookSwapChainPresentIfReady() {
    if (g_presentHooked.load() || !g_Config.enableVR) return;
    if (!g_hRd3d11) {
        g_hRd3d11 = GetModuleHandleA("rd3d11_x64_rwdi.dll");
        if (!g_hRd3d11) return;
    }
    auto* pSwapChain = *RdPtr<IDXGISwapChain**>(Rd3d11::g_pSwapChain);
    auto* pDevice    = *RdPtr<ID3D11Device**>(Rd3d11::g_pDevice);
    auto* pContext   = *RdPtr<ID3D11DeviceContext**>(Rd3d11::g_pDeviceContext);
    if (!pSwapChain || !pDevice || !pContext) return;

    void** scVtbl = *reinterpret_cast<void***>(pSwapChain);
    if (!scVtbl || !scVtbl[8]) return;

    MH_STATUS st = MH_CreateHook(scVtbl[8], (LPVOID)&Hook_Present, (LPVOID*)&o_Present);
    if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
        MH_EnableHook(scVtbl[8]);
        g_presentHooked.store(true);
        LogVR("[DX11] Hooked IDXGISwapChain::Present (%p) cleanly.", scVtbl[8]);
    }
}

void EngineHooks::TryLateInitD3D11() {
    if (g_dx11HooksInstalled.load() || !g_Config.enableVR) return;
    std::lock_guard<std::mutex> lock(g_dx11InitMutex);
    if (g_dx11HooksInstalled.load()) return;

    if (!g_hRd3d11) {
        g_hRd3d11 = GetModuleHandleA("rd3d11_x64_rwdi.dll");
        if (!g_hRd3d11) return;
    }

    auto* pSwapChain = *RdPtr<IDXGISwapChain**>(Rd3d11::g_pSwapChain);
    auto* pDevice    = *RdPtr<ID3D11Device**>(Rd3d11::g_pDevice);
    auto* pContext   = *RdPtr<ID3D11DeviceContext**>(Rd3d11::g_pDeviceContext);
    if (!pSwapChain || !pDevice || !pContext) return;

    static ULONGLONG s_lastTryMs = 0;
    ULONGLONG nowMs = GetTickCount64();
    if (s_lastTryMs != 0 && (nowMs - s_lastTryMs) < 500) return;
    s_lastTryMs = nowMs;

    static bool s_loggedFound = false;
    if (!s_loggedFound) {
        s_loggedFound = true;
        LogVR("[DX11] Found SwapChain=%p Device=%p Context=%p; initializing OpenXR session...",
              pSwapChain, pDevice, pContext);
    }

    g_dx11Device = pDevice;
    g_dx11Context = pContext;

    if (!g_backBufferRes) {
        HRESULT hr = pSwapChain->GetBuffer(0, __uuidof(ID3D11Resource), (void**)&g_backBufferRes);
        LogVR("[DX11] GetBuffer(0) -> hr=0x%08X res=%p", (unsigned)hr, g_backBufferRes);
    }

    if (!g_OpenXR.InitSessionAndSwapchains(pDevice, pContext)) {
        static bool s_loggedDefer = false;
        if (!s_loggedDefer) {
            s_loggedDefer = true;
            LogVR("[DX11] InitSessionAndSwapchains deferred/failed (waiting for HMD active...).");
        }
        return;
    }

    // Ensure COculusHelper stereo cameras & CVars are active even if ApplyVideoInit ran before attach
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    if (oh && !*reinterpret_cast<bool*>(oh + Engine::OH::bStereoEnabled)) {
        Hook_COculusInit(oh);
    }
    if (oh) {
        void* cvarMgr = *EngPtr<void**>(Engine::g_pCVarMgr);
        void* cvarEnable = *reinterpret_cast<void**>(oh + Engine::OH::cvar_OculusEnable);
        void* cvarOnTV = *reinterpret_cast<void**>(oh + Engine::OH::cvar_OculusOnTV);
        if (cvarMgr && cvarEnable) {
            EngPtr<Fn_SetCVarBool>(Engine::CVarMgr_SetBoolOrValue)(cvarMgr, cvarEnable, true);
        }
        if (cvarMgr && cvarOnTV) {
            EngPtr<Fn_SetCVarBool>(Engine::CVarMgr_SetBoolOrValue)(cvarMgr, cvarOnTV, true);
        }
    }

    // Hook IDXGISwapChain::Present (slot 8) & ID3D11DeviceContext methods (slots 8, 33, 50)
    void** scVtbl  = *reinterpret_cast<void***>(pSwapChain);
    void** ctxVtbl = *reinterpret_cast<void***>(pContext);

    MH_CreateHook(scVtbl[8],   (LPVOID)&Hook_Present,            (LPVOID*)&o_Present);
    MH_CreateHook(ctxVtbl[8],  (LPVOID)&Hook_PSSetShaderResources,(LPVOID*)&o_PSSetShaderResources);
    MH_CreateHook(ctxVtbl[33], (LPVOID)&Hook_OMSetRenderTargets,  (LPVOID*)&o_OMSetRenderTargets);
    MH_CreateHook(ctxVtbl[50], (LPVOID)&Hook_ClearRTV,            (LPVOID*)&o_ClearRTV);

    MH_EnableHook(scVtbl[8]);
    MH_EnableHook(ctxVtbl[8]);
    MH_EnableHook(ctxVtbl[33]);
    MH_EnableHook(ctxVtbl[50]);

    g_dx11HooksInstalled.store(true);
    LogVR("[DX11] SwapChain & Context hooks installed cleanly.");

    if (g_hEngine) {
        void* gameInput = *EngPtr<void**>(0x00A4FA68);
        void* iatXGet = *EngPtr<void**>(0x007C5F20);
        if (gameInput) {
            uint32_t fl = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(gameInput) + 0x18);
            uint32_t devCnt = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(gameInput) + 0x58);
            LogVR("[Input] g_pGameInput=%p flags=0x%X devices=%u IAT_XInputGetState=%p", gameInput, fl, devCnt, iatXGet);
        } else {
            LogVR("[Input] g_pGameInput=nullptr at TryLateInitD3D11 (IAT_XInputGetState=%p)", iatXGet);
        }
    }
}

bool EngineHooks::InstallEngineAndDX11Hooks() {
    if (g_engineHooksInstalled.load()) return true;
    g_hEngine = GetModuleHandleA("engine_x64_rwdi.dll");
    g_hRd3d11 = GetModuleHandleA("rd3d11_x64_rwdi.dll");
    if (!g_hEngine) return false;

    auto hookEng = [&](uintptr_t rva, LPVOID detour, LPVOID* orig, const char* name) {
        LPVOID target = EngPtr<LPVOID>(rva);
        MH_STATUS st = MH_CreateHook(target, detour, orig);
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            MH_EnableHook(target);
        } else {
            LogVR("Failed to hook %s at RVA 0x%llx (status=%d)", name, (unsigned long long)rva, (int)st);
        }
    };

    hookEng(Engine::COculusHelper_Init,              (LPVOID)&Hook_COculusInit,        (LPVOID*)&o_COculusInit,         "COculusHelper::Init");
    hookEng(Engine::COculusHelper_Shutdown,          (LPVOID)&Hook_COculusShutdown,    (LPVOID*)&o_COculusShutdown,     "COculusHelper::Shutdown");
    hookEng(Engine::COculusHelper_CreateDistMeshes,  (LPVOID)&Hook_CreateDistortionMesh,(LPVOID*)&o_CreateDistortionMesh,"CreateDistortionMeshes");
    hookEng(Engine::COculusHelper_UpdateEyePoses,    (LPVOID)&Hook_UpdateEyePoses,     (LPVOID*)&o_UpdateEyePoses,      "UpdateEyePoses");
    hookEng(Engine::COculusHelper_PrepareEyeCameras, (LPVOID)&Hook_PrepareEyeCameras,  (LPVOID*)&o_PrepareEyeCameras,   "PrepareEyeCameras");
    hookEng(Engine::COculusHelper_SelectEye,         (LPVOID)&Hook_SelectEye,          (LPVOID*)&o_SelectEye,           "SelectEye");
    hookEng(Engine::COculusHelper_ExecOculusPPFX,    (LPVOID)&Hook_ExecOculusPPFX,     (LPVOID*)&o_ExecOculusPPFX,      "ExecuteOculusPPFX");
    hookEng(Engine::CmdPPFX_SetRenderTarget_Exec,    (LPVOID)&Hook_CmdPPFX_SetRT_Exec, (LPVOID*)&o_CmdPPFX_SetRT_Exec,  "CmdPPFX_SetRenderTarget::Execute");
    hookEng(Engine::POS_2D_Gen,                      (LPVOID)&Hook_POS_2D_Gen,         (LPVOID*)&o_POS_2D_Gen,          "POS_2D_Gen");
    hookEng(Engine::POS_2D_Alt,                      (LPVOID)&Hook_POS_2D_Alt,         (LPVOID*)&o_POS_2D_Alt,          "POS_2D_Alt");
    hookEng(Engine::COculusHelper_RenderDistEye,     (LPVOID)&Hook_RenderDistortionEye,(LPVOID*)&o_RenderDistortionEye, "RenderDistortionEye");
    hookEng(Engine::COculusHelper_BeginFrameTiming,  (LPVOID)&Hook_BeginFrameTiming,   (LPVOID*)&o_BeginFrameTiming,    "BeginFrameTiming");
    hookEng(Engine::COculusHelper_EndFrameTiming,    (LPVOID)&Hook_EndFrameTiming,     (LPVOID*)&o_EndFrameTiming,      "EndFrameTiming");
    hookEng(Engine::COculusHelper_GetQuat,           (LPVOID)&Hook_GetQuat,            (LPVOID*)&o_GetQuat,             "GetQuat");
    hookEng(Engine::COculusHelper_GetHeadMtx,        (LPVOID)&Hook_GetHeadMtx,         (LPVOID*)&o_GetHeadMtx,          "GetHeadMtx");
    hookEng(Engine::COculusHelper_OvrSet,            (LPVOID)&Hook_OvrSet,             (LPVOID*)&o_OvrSet,              "OvrSet");
    hookEng(Engine::COculusHelper_OvrGet2f,          (LPVOID)&Hook_OvrGet2f,           (LPVOID*)&o_OvrGet2f,            "OvrGet2f");
    hookEng(Engine::ovrHmd_AttachToWindowWrapper,    (LPVOID)&Hook_AttachToWindow,     (LPVOID*)&o_AttachToWindow,      "AttachToWindow");
    hookEng(Engine::ApplyVideoInit,                  (LPVOID)&Hook_ApplyVideoInit,     (LPVOID*)&o_ApplyVideoInit,      "ApplyVideoInit");
    hookEng(0x002F4650,                              (LPVOID)&Hook_CInputCtor,         (LPVOID*)&o_CInputCtor,          "CInput::CInput");
    hookEng(0x00273930,                              (LPVOID)&Hook_CGameInputUpdate,     (LPVOID*)&o_CGameInputUpdate,    "CGameInput::Update");
    hookEng(0x002F52F0,                              (LPVOID)&Hook_CInputUpdate,         (LPVOID*)&o_CInputUpdate,        "CInput::Update");
    hookEng(0x002F8B50,                              (LPVOID)&Hook_CXInputUpdate,      (LPVOID*)&o_CXInputUpdate,       "CXInputDevice::Update");
    EnsureEngineXInputIATBound();

    g_engineHooksInstalled.store(true);
    LogVR("Engine COculusHelper hooks installed cleanly.");
    return true;
}

void EngineHooks::Uninstall() {
    // OpenXR & D3D11 teardown already ran cleanly inside Hook_COculusShutdown before DLL_PROCESS_DETACH.
    // Avoid calling into VirtualDesktop/D3D11 driver DLLs under DllMain loader lock.
    g_monoFallbackTex = nullptr;
    g_capturedEyeTex[0] = nullptr;
    g_capturedEyeTex[1] = nullptr;
    g_backBufferRes = nullptr;
}

bool EngineHooks::IsEngineReady() { return g_engineHooksInstalled.load(); }
bool EngineHooks::IsStereoActive() {
    uint8_t* oh = reinterpret_cast<uint8_t*>(GetOculusHelperSingleton());
    return oh && *reinterpret_cast<bool*>(oh + Engine::OH::bStereoEnabled);
}

void EngineHooks::SetGameplayBodyYawOverride(bool active, float yawRad, const VRMath::Vec3& basePos) {
    std::lock_guard<std::mutex> lock(g_fppAnchorMutex);
    g_hasYawOverride = active;
    g_yawOverrideRad = yawRad;
    if (active) {
        g_fppBasePos = basePos;
        g_lastYawOverrideMs = GetTickCount64();
    }
}
float EngineHooks::GetCurrentBodyYawRad() { return g_lastBodyYawRad; }
VRMath::Vec3 EngineHooks::GetLastHeadWorldPos() { return g_lastHeadWorldPos; }
VRMath::Quat EngineHooks::GetLastHeadWorldQuat() { return g_lastHeadWorldQuat; }
ULONGLONG EngineHooks::GetLastHeadWorldUpdateMs() { return g_lastHeadWorldUpdateMs; }
