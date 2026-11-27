#pragma once
#include <d3d11.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "vr_math.h"
#include "vr_overlay_d3d11.h"
#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

struct VRControllerState {
    bool   active      = false;
    bool   poseValid   = false;
    VRMath::Vec3  aimPos   = {};
    VRMath::Quat  aimQuat  = {};
    VRMath::Vec3  gripPos  = {};
    VRMath::Quat  gripQuat = {};
    VRMath::Vec3  velMps   = {}; // linear velocity in VR stage/local space
    float  angSpeedRadSec  = 0.0f;
    int    poseSource      = 0;  // 0=none, 1=OpenXR, 2=VDDriverData
    float  trigger     = 0.0f;
    float  grip        = 0.0f;
    float  thumbX      = 0.0f;
    float  thumbY      = 0.0f;
    bool   thumbClick  = false;
    bool   btnPrimary  = false; // A / X
    bool   btnSecondary= false; // B / Y
    bool   btnMenu     = false; // Left Menu button
};

struct VRFrameTracking {
    bool   valid            = false;
    VRMath::Vec3  headPos   = { 0.0f, 1.65f, 0.0f };
    VRMath::Quat  headQuat  = {};
    float  ipdMeters        = 0.064f;
    VRMath::Vec3  eyePos[2] = {};
    VRMath::Quat  eyeQuat[2]= {};
    XrFovf eyeFov[2]        = {};
    VRControllerState hands[2] = {}; // 0 = left, 1 = right
};

class OpenXRD3D11 {
public:
    bool InitInstanceAndSystem();
    bool InitSessionAndSwapchains(ID3D11Device* device, ID3D11DeviceContext* context);
    void Shutdown();

    bool IsInstanceReady() const { return m_instance != XR_NULL_HANDLE; }
    bool IsSessionRunning() const { return m_sessionRunning; }
    bool IsReady() const { return m_session != XR_NULL_HANDLE && m_sessionRunning; }

    uint32_t GetEyeWidth()  const { return m_eyeWidth; }
    uint32_t GetEyeHeight() const { return m_eyeHeight; }
    const XrFovf& GetDefaultFov(int eye) const { return m_defaultFov[eye]; }

    void PollEvents();
    bool BeginFrame(); // xrWaitFrame + xrBeginFrame + locate views & actions
    bool SubmitEye(int eye, ID3D11Texture2D* srcEyeTex, bool flipY = true);
    bool IsFrameBegun() const { return m_frameBegun; }
    bool IsEyeSubmitted(int eye) const { return (eye >= 0 && eye < 2) ? m_eyeSubmitted[eye] : false; }
    void EndFrame();

    const VRFrameTracking& GetTracking() const { return m_tracking; }
    void GetTrackingSnapshot(VRFrameTracking& outTracking, XrView outViews[2]) const;
    void PushRenderedFrameViews(const XrView views[2]);
    void Recenter();
    void TriggerHaptic(int hand, float amplitude, float durationSec = 0.04f, float freqHz = 160.0f);

    VROverlayD3D11& GetOverlay() { return m_overlay; }

private:
    bool CreateActions();
    void SyncActions(XrTime predictedTime);
    void UpdateVelocity(int hand, const VRMath::Vec3& newPos, const VRMath::Quat& newQuat, XrTime timeNs);

    XrInstance m_instance = XR_NULL_HANDLE;
    bool       m_hasTouchPlusExt = false;
    XrSystemId m_systemId = XR_NULL_SYSTEM_ID;
    XrSession  m_session  = XR_NULL_HANDLE;
    XrSessionState m_sessionState = XR_SESSION_STATE_UNKNOWN;
    bool       m_sessionRunning = false;

    XrSpace    m_appSpace  = XR_NULL_HANDLE; // LOCAL space
    XrSpace    m_viewSpace = XR_NULL_HANDLE; // VIEW space

    uint32_t   m_eyeWidth  = 2064; // Quest 3 fallback before query
    uint32_t   m_eyeHeight = 2208;
    DXGI_FORMAT m_swapchainFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

    struct EyeSwapchain {
        XrSwapchain handle = XR_NULL_HANDLE;
        std::vector<XrSwapchainImageD3D11KHR> images;
        std::vector<ID3D11RenderTargetView*> rtvs;
    } m_swapchains[2];

    XrFovf     m_defaultFov[2] = {};
    XrView     m_views[2] = {};
    XrFrameState m_frameState = { XR_TYPE_FRAME_STATE };
    bool       m_frameBegun = false;
    bool       m_eyeSubmitted[2] = { false, false };

    // Reference calibration offset (set on Recenter)
    float      m_recenterYawRad = 0.0f;
    VRMath::Vec3 m_recenterOrigin = {};
    bool       m_hasRecenteredOnce = false;

    // Actions
    XrActionSet m_actionSet = XR_NULL_HANDLE;
    XrPath      m_handPaths[2] = {};
    XrAction    m_actAimPose = XR_NULL_HANDLE;
    XrAction    m_actGripPose = XR_NULL_HANDLE;
    XrAction    m_actTrigger = XR_NULL_HANDLE;
    XrAction    m_actGrip = XR_NULL_HANDLE;
    XrAction    m_actThumbstick = XR_NULL_HANDLE;
    XrAction    m_actThumbClick = XR_NULL_HANDLE;
    XrAction    m_actPrimary = XR_NULL_HANDLE;   // X / A
    XrAction    m_actSecondary = XR_NULL_HANDLE; // Y / B
    XrAction    m_actMenu = XR_NULL_HANDLE;
    XrAction    m_actHaptic = XR_NULL_HANDLE;
    XrSpace     m_aimSpaces[2] = {};
    XrSpace     m_gripSpaces[2] = {};

    VRFrameTracking m_tracking = {};
    VRMath::Vec3    m_prevHandPos[2] = {};
    VRMath::Quat    m_prevHandQuat[2] = {};
    bool            m_prevHandValid[2] = { false, false };
    XrTime          m_prevTimeNs = 0;
    mutable std::mutex m_trackingMutex;
    std::deque<std::array<XrView, 2>> m_renderedViewsQueue;

    ID3D11Device*        m_device = nullptr;
    ID3D11DeviceContext* m_context = nullptr;
    VROverlayD3D11       m_overlay;
};

extern OpenXRD3D11 g_OpenXR;
