#include "openxr_d3d11.h"
#include "gameplay_vr.h"
#include "vr_config.h"
#include <algorithm>
#include <cmath>
#include <cstring>

OpenXRD3D11 g_OpenXR;

static VRMath::Vec3 ToVRVec(const XrVector3f& v) { return { v.x, v.y, v.z }; }
static VRMath::Quat ToVRQuat(const XrQuaternionf& q) { return { q.x, q.y, q.z, q.w }; }

bool OpenXRD3D11::InitInstanceAndSystem() {
    if (m_instance != XR_NULL_HANDLE && m_systemId != XR_NULL_SYSTEM_ID) return true;

    XrResult res = XR_SUCCESS;
    if (m_instance == XR_NULL_HANDLE) {
        uint32_t extCount = 0;
        xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr);
        std::vector<XrExtensionProperties> availExts(extCount, { XR_TYPE_EXTENSION_PROPERTIES });
        if (extCount > 0) {
            xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, availExts.data());
        }
        auto hasExt = [&](const char* name) -> bool {
            for (const auto& ep : availExts) {
                if (std::strcmp(ep.extensionName, name) == 0) return true;
            }
            return false;
        };
        m_hasTouchPlusExt = hasExt("XR_META_touch_controller_plus");

        std::vector<const char*> extensions;
        extensions.push_back(XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        if (m_hasTouchPlusExt) {
            extensions.push_back("XR_META_touch_controller_plus");
        }

        XrInstanceCreateInfo ici = { XR_TYPE_INSTANCE_CREATE_INFO };
        strncpy(ici.applicationInfo.applicationName, "Dead Island DE VR", XR_MAX_APPLICATION_NAME_SIZE - 1);
        ici.applicationInfo.applicationVersion = 1;
        strncpy(ici.applicationInfo.engineName, "Chrome Engine 6 VR", XR_MAX_ENGINE_NAME_SIZE - 1);
        ici.applicationInfo.engineVersion = 1;
        ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
        ici.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        ici.enabledExtensionNames = extensions.data();

        res = xrCreateInstance(&ici, &m_instance);
        if (XR_FAILED(res)) {
            LogVR("xrCreateInstance failed (%d). Check OpenXR active runtime (VDXR / Meta Link / SteamVR).", (int)res);
            return false;
        }
        LogVR("OpenXR xrCreateInstance OK (touchPlusExt=%d)", m_hasTouchPlusExt ? 1 : 0);
    }

    XrSystemGetInfo sgi = { XR_TYPE_SYSTEM_GET_INFO };
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    res = xrGetSystem(m_instance, &sgi, &m_systemId);
    if (XR_FAILED(res)) {
        m_systemId = XR_NULL_SYSTEM_ID;
        static bool s_loggedSysFail = false;
        if (!s_loggedSysFail) {
            s_loggedSysFail = true;
            LogVR("xrGetSystem failed (%d). Waiting for Quest 3 HMD to wake/connect...", (int)res);
        }
        return false;
    }

    uint32_t viewCount = 0;
    XrViewConfigurationView cfgViews[2] = { { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW } };
    res = xrEnumerateViewConfigurationViews(m_instance, m_systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &viewCount, cfgViews);
    if (XR_SUCCEEDED(res) && viewCount == 2) {
        m_eyeWidth  = (uint32_t)(cfgViews[0].recommendedImageRectWidth  * g_Config.renderScale);
        m_eyeHeight = (uint32_t)(cfgViews[0].recommendedImageRectHeight * g_Config.renderScale);
        // Align to 8 pixels for clean engine render targets
        m_eyeWidth  = (m_eyeWidth  + 7u) & ~7u;
        m_eyeHeight = (m_eyeHeight + 7u) & ~7u;
        LogVR("OpenXR stereo view recommended %ux%u -> scaled %ux%u",
              cfgViews[0].recommendedImageRectWidth, cfgViews[0].recommendedImageRectHeight,
              m_eyeWidth, m_eyeHeight);
    }

    // Quest 3 reasonable symmetric defaults prior to first xrLocateViews
    for (int e = 0; e < 2; ++e) {
        m_defaultFov[e].angleLeft  = -0.94f;
        m_defaultFov[e].angleRight =  0.84f;
        m_defaultFov[e].angleUp    =  0.90f;
        m_defaultFov[e].angleDown  = -0.92f;
        if (e == 1) std::swap(m_defaultFov[1].angleLeft, m_defaultFov[1].angleRight);
        // Symmetry sign for right eye (-right..+left)
        m_defaultFov[1].angleLeft  = -0.84f;
        m_defaultFov[1].angleRight =  0.94f;
        m_views[e].type = XR_TYPE_VIEW;
    }

    LogVR("OpenXR Instance & System ready (SystemId=%llu)", (unsigned long long)m_systemId);
    return true;
}

bool OpenXRD3D11::CreateActions() {
    XrActionSetCreateInfo asci = { XR_TYPE_ACTION_SET_CREATE_INFO };
    strncpy(asci.actionSetName, "gameplay", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    strncpy(asci.localizedActionSetName, "Gameplay Actions", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    asci.priority = 0;
    if (XR_FAILED(xrCreateActionSet(m_instance, &asci, &m_actionSet))) return false;

    xrStringToPath(m_instance, "/user/hand/left",  &m_handPaths[0]);
    xrStringToPath(m_instance, "/user/hand/right", &m_handPaths[1]);

    auto makeAct = [&](const char* name, const char* loc, XrActionType type, XrAction& out, bool bothHands = true) {
        XrActionCreateInfo aci = { XR_TYPE_ACTION_CREATE_INFO };
        strncpy(aci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
        strncpy(aci.localizedActionName, loc, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
        aci.actionType = type;
        aci.countSubactionPaths = bothHands ? 2u : 1u;
        aci.subactionPaths = m_handPaths;
        return XR_SUCCEEDED(xrCreateAction(m_actionSet, &aci, &out));
    };

    makeAct("hand_aim",        "Hand Aim Pose",      XR_ACTION_TYPE_POSE_INPUT,       m_actAimPose);
    makeAct("hand_grip",       "Hand Grip Pose",     XR_ACTION_TYPE_POSE_INPUT,       m_actGripPose);
    makeAct("trigger",         "Trigger",            XR_ACTION_TYPE_FLOAT_INPUT,      m_actTrigger);
    makeAct("squeeze",         "Grip Squeeze",       XR_ACTION_TYPE_FLOAT_INPUT,      m_actGrip);
    makeAct("thumbstick",      "Thumbstick",         XR_ACTION_TYPE_VECTOR2F_INPUT,   m_actThumbstick);
    makeAct("thumbstick_click","Thumbstick Click",   XR_ACTION_TYPE_BOOLEAN_INPUT,    m_actThumbClick);
    makeAct("btn_primary",     "Primary Button",     XR_ACTION_TYPE_BOOLEAN_INPUT,    m_actPrimary);
    makeAct("btn_secondary",   "Secondary Button",   XR_ACTION_TYPE_BOOLEAN_INPUT,    m_actSecondary);
    makeAct("btn_menu",        "Menu Button",        XR_ACTION_TYPE_BOOLEAN_INPUT,    m_actMenu);
    makeAct("haptic",          "Haptic Output",      XR_ACTION_TYPE_VIBRATION_OUTPUT, m_actHaptic);

    auto p = [&](const char* str) -> XrPath {
        XrPath path = XR_NULL_PATH;
        xrStringToPath(m_instance, str, &path);
        return path;
    };

    XrActionSuggestedBinding touchBindings[] = {
        { m_actAimPose,        p("/user/hand/left/input/aim/pose") },
        { m_actAimPose,        p("/user/hand/right/input/aim/pose") },
        { m_actGripPose,       p("/user/hand/left/input/grip/pose") },
        { m_actGripPose,       p("/user/hand/right/input/grip/pose") },
        { m_actTrigger,        p("/user/hand/left/input/trigger/value") },
        { m_actTrigger,        p("/user/hand/right/input/trigger/value") },
        { m_actGrip,           p("/user/hand/left/input/squeeze/value") },
        { m_actGrip,           p("/user/hand/right/input/squeeze/value") },
        { m_actThumbstick,     p("/user/hand/left/input/thumbstick") },
        { m_actThumbstick,     p("/user/hand/right/input/thumbstick") },
        { m_actThumbClick,     p("/user/hand/left/input/thumbstick/click") },
        { m_actThumbClick,     p("/user/hand/right/input/thumbstick/click") },
        { m_actPrimary,        p("/user/hand/left/input/x/click") },
        { m_actPrimary,        p("/user/hand/right/input/a/click") },
        { m_actSecondary,      p("/user/hand/left/input/y/click") },
        { m_actSecondary,      p("/user/hand/right/input/b/click") },
        { m_actMenu,           p("/user/hand/left/input/menu/click") },
        { m_actHaptic,         p("/user/hand/left/output/haptic") },
        { m_actHaptic,         p("/user/hand/right/output/haptic") },
    };

    XrPath touchProfile = p("/interaction_profiles/oculus/touch_controller");
    XrInteractionProfileSuggestedBinding suggested = { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
    suggested.interactionProfile = touchProfile;
    suggested.suggestedBindings = touchBindings;
    suggested.countSuggestedBindings = sizeof(touchBindings) / sizeof(touchBindings[0]);
    XrResult sr = xrSuggestInteractionProfileBindings(m_instance, &suggested);
    LogVR("[OpenXR] xrSuggestInteractionProfileBindings(touch_controller) -> %d", (int)sr);

    if (m_hasTouchPlusExt) {
        suggested.interactionProfile = p("/interaction_profiles/meta/touch_controller_plus");
        XrResult srPlus = xrSuggestInteractionProfileBindings(m_instance, &suggested);
        LogVR("[OpenXR] xrSuggestInteractionProfileBindings(touch_controller_plus) -> %d", (int)srPlus);
    }

    {
        XrActionSuggestedBinding simpleBindings[] = {
            { m_actAimPose,  p("/user/hand/left/input/aim/pose") },
            { m_actAimPose,  p("/user/hand/right/input/aim/pose") },
            { m_actGripPose, p("/user/hand/left/input/grip/pose") },
            { m_actGripPose, p("/user/hand/right/input/grip/pose") },
            { m_actPrimary,  p("/user/hand/left/input/select/click") },
            { m_actPrimary,  p("/user/hand/right/input/select/click") },
            { m_actMenu,     p("/user/hand/left/input/menu/click") },
            { m_actHaptic,   p("/user/hand/left/output/haptic") },
            { m_actHaptic,   p("/user/hand/right/output/haptic") },
        };
        suggested.interactionProfile = p("/interaction_profiles/khr/simple_controller");
        suggested.suggestedBindings = simpleBindings;
        suggested.countSuggestedBindings = sizeof(simpleBindings) / sizeof(simpleBindings[0]);
        XrResult srSimple = xrSuggestInteractionProfileBindings(m_instance, &suggested);
        LogVR("[OpenXR] xrSuggestInteractionProfileBindings(simple_controller) -> %d", (int)srSimple);
    }

    // Attach to session & create pose spaces
    XrSessionActionSetsAttachInfo attachInfo = { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &m_actionSet;
    XrResult ar = xrAttachSessionActionSets(m_session, &attachInfo);
    LogVR("[OpenXR] xrAttachSessionActionSets -> %d", (int)ar);
    if (XR_FAILED(ar)) return false;

    for (int h = 0; h < 2; ++h) {
        XrActionSpaceCreateInfo asciPose = { XR_TYPE_ACTION_SPACE_CREATE_INFO };
        asciPose.action = m_actAimPose;
        asciPose.subactionPath = m_handPaths[h];
        asciPose.poseInActionSpace.orientation.w = 1.0f;
        xrCreateActionSpace(m_session, &asciPose, &m_aimSpaces[h]);

        asciPose.action = m_actGripPose;
        xrCreateActionSpace(m_session, &asciPose, &m_gripSpaces[h]);
    }
    return true;
}

bool OpenXRD3D11::InitSessionAndSwapchains(ID3D11Device* device, ID3D11DeviceContext* context) {
    if (m_session != XR_NULL_HANDLE) return true;
    if (!InitInstanceAndSystem()) return false;
    if (!device || !context) return false;

    m_device = device;
    m_context = context;
    m_overlay.Init(device, context);

    PFN_xrGetD3D11GraphicsRequirementsKHR pfnGetReqs = nullptr;
    xrGetInstanceProcAddr(m_instance, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction*)&pfnGetReqs);
    if (!pfnGetReqs) return false;

    XrGraphicsRequirementsD3D11KHR reqs = { XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    if (XR_FAILED(pfnGetReqs(m_instance, m_systemId, &reqs))) return false;

    XrGraphicsBindingD3D11KHR gb = { XR_TYPE_GRAPHICS_BINDING_D3D11_KHR };
    gb.device = device;

    XrSessionCreateInfo sci = { XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &gb;
    sci.systemId = m_systemId;

    XrResult res = xrCreateSession(m_instance, &sci, &m_session);
    if (XR_FAILED(res)) {
        LogVR("xrCreateSession failed (%d).", (int)res);
        return false;
    }

    XrReferenceSpaceCreateInfo rsci = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    xrCreateReferenceSpace(m_session, &rsci, &m_appSpace);

    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    xrCreateReferenceSpace(m_session, &rsci, &m_viewSpace);

    // Pick swapchain format
    uint32_t fmtCount = 0;
    xrEnumerateSwapchainFormats(m_session, 0, &fmtCount, nullptr);
    std::vector<int64_t> fmts(fmtCount);
    xrEnumerateSwapchainFormats(m_session, fmtCount, &fmtCount, fmts.data());

    const int64_t preferred[] = {
        DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
        DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
        DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_R16G16B16A16_FLOAT
    };
    m_swapchainFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    bool chosen = false;
    for (int64_t pref : preferred) {
        if (std::find(fmts.begin(), fmts.end(), pref) != fmts.end()) {
            m_swapchainFormat = (DXGI_FORMAT)pref;
            chosen = true;
            break;
        }
    }
    if (!chosen && !fmts.empty()) m_swapchainFormat = (DXGI_FORMAT)fmts[0];
    LogVR("OpenXR swapchain format chosen: %d (%ux%u)", (int)m_swapchainFormat, m_eyeWidth, m_eyeHeight);

    for (int e = 0; e < 2; ++e) {
        XrSwapchainCreateInfo swci = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
        swci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        swci.format = (int64_t)m_swapchainFormat;
        swci.sampleCount = 1;
        swci.width = m_eyeWidth;
        swci.height = m_eyeHeight;
        swci.faceCount = 1;
        swci.arraySize = 1;
        swci.mipCount = 1;
        if (XR_FAILED(xrCreateSwapchain(m_session, &swci, &m_swapchains[e].handle))) {
            LogVR("xrCreateSwapchain[%d] failed!", e);
            return false;
        }

        uint32_t imgCount = 0;
        xrEnumerateSwapchainImages(m_swapchains[e].handle, 0, &imgCount, nullptr);
        m_swapchains[e].images.resize(imgCount, { XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
        xrEnumerateSwapchainImages(m_swapchains[e].handle, imgCount, &imgCount,
                                   (XrSwapchainImageBaseHeader*)m_swapchains[e].images.data());

        m_swapchains[e].rtvs.resize(imgCount, nullptr);
        for (uint32_t i = 0; i < imgCount; ++i) {
            D3D11_RENDER_TARGET_VIEW_DESC rtvd = {};
            rtvd.Format = m_swapchainFormat;
            rtvd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            m_device->CreateRenderTargetView(m_swapchains[e].images[i].texture, &rtvd, &m_swapchains[e].rtvs[i]);
        }
    }

    CreateActions();
    PollEvents();
    LogVR("OpenXR Session & D3D11 Swapchains created successfully.");
    return true;
}

void OpenXRD3D11::Shutdown() {
    m_overlay.Shutdown();
    for (int e = 0; e < 2; ++e) {
        for (auto* rtv : m_swapchains[e].rtvs) if (rtv) rtv->Release();
        m_swapchains[e].rtvs.clear();
        m_swapchains[e].images.clear();
        if (m_swapchains[e].handle != XR_NULL_HANDLE) {
            xrDestroySwapchain(m_swapchains[e].handle);
            m_swapchains[e].handle = XR_NULL_HANDLE;
        }
    }
    for (int h = 0; h < 2; ++h) {
        if (m_aimSpaces[h])  { xrDestroySpace(m_aimSpaces[h]);  m_aimSpaces[h]  = XR_NULL_HANDLE; }
        if (m_gripSpaces[h]) { xrDestroySpace(m_gripSpaces[h]); m_gripSpaces[h] = XR_NULL_HANDLE; }
    }
    if (m_actionSet) { xrDestroyActionSet(m_actionSet); m_actionSet = XR_NULL_HANDLE; }
    if (m_viewSpace) { xrDestroySpace(m_viewSpace); m_viewSpace = XR_NULL_HANDLE; }
    if (m_appSpace)  { xrDestroySpace(m_appSpace);  m_appSpace  = XR_NULL_HANDLE; }
    if (m_session)   { xrDestroySession(m_session); m_session   = XR_NULL_HANDLE; }
    if (m_instance)  { xrDestroyInstance(m_instance); m_instance = XR_NULL_HANDLE; }
    {
        std::lock_guard<std::mutex> lock(m_trackingMutex);
        m_renderedViewsQueue.clear();
        m_tracking = {};
    }
    m_sessionRunning = false;
}

void OpenXRD3D11::PollEvents() {
    if (m_instance == XR_NULL_HANDLE) return;
    XrEventDataBuffer ev = { XR_TYPE_EVENT_DATA_BUFFER };
    while (xrPollEvent(m_instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* ssc = (XrEventDataSessionStateChanged*)&ev;
            m_sessionState = ssc->state;
            LogVR("OpenXR SessionState -> %d", (int)m_sessionState);
            if (m_sessionState == XR_SESSION_STATE_READY && m_session != XR_NULL_HANDLE && !m_sessionRunning) {
                XrSessionBeginInfo sbi = { XR_TYPE_SESSION_BEGIN_INFO };
                sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (XR_SUCCEEDED(xrBeginSession(m_session, &sbi))) {
                    m_sessionRunning = true;
                    LogVR("OpenXR Session BEGUN.");
                }
            } else if (m_sessionState == XR_SESSION_STATE_STOPPING && m_sessionRunning) {
                xrEndSession(m_session);
                m_sessionRunning = false;
                LogVR("OpenXR Session STOPPED.");
            }
        } else if (ev.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED && m_session != XR_NULL_HANDLE) {
            char profL[128] = "none";
            char profR[128] = "none";
            XrInteractionProfileState ips = { XR_TYPE_INTERACTION_PROFILE_STATE };
            uint32_t len = 0;
            if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(m_session, m_handPaths[0], &ips)) && ips.interactionProfile != XR_NULL_PATH) {
                xrPathToString(m_instance, ips.interactionProfile, sizeof(profL), &len, profL);
            }
            ips = { XR_TYPE_INTERACTION_PROFILE_STATE };
            if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(m_session, m_handPaths[1], &ips)) && ips.interactionProfile != XR_NULL_PATH) {
                xrPathToString(m_instance, ips.interactionProfile, sizeof(profR), &len, profR);
            }
            LogVR("[OpenXR] Interaction profile changed: L=%s R=%s", profL, profR);
        }
        ev = { XR_TYPE_EVENT_DATA_BUFFER };
    }
}

void OpenXRD3D11::GetTrackingSnapshot(VRFrameTracking& outTracking, XrView outViews[2]) const {
    std::lock_guard<std::mutex> lock(m_trackingMutex);
    outTracking = m_tracking;
    if (outViews) {
        outViews[0] = m_views[0];
        outViews[1] = m_views[1];
    }
}

void OpenXRD3D11::PushRenderedFrameViews(const XrView views[2]) {
    if (!views) return;
    std::lock_guard<std::mutex> lock(m_trackingMutex);
    while (m_renderedViewsQueue.size() >= 2) {
        m_renderedViewsQueue.pop_front();
    }
    m_renderedViewsQueue.push_back({ views[0], views[1] });
}

void OpenXRD3D11::Recenter() {
    std::lock_guard<std::mutex> lock(m_trackingMutex);
    if (!m_tracking.valid) return;
    VRMath::Vec3 rawHeadPos = (ToVRVec(m_views[0].pose.position) + ToVRVec(m_views[1].pose.position)) * 0.5f;
    m_recenterOrigin = rawHeadPos;
    VRMath::Vec3 rawFwd = VRMath::RotateVec(ToVRQuat(m_views[0].pose.orientation), { 0.0f, 0.0f, -1.0f });
    m_recenterYawRad = VRMath::ExtractYawFromForward(rawFwd);
    m_hasRecenteredOnce = true;

    VRMath::Quat recenterRot = VRMath::QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, -m_recenterYawRad);
    for (int e = 0; e < 2; ++e) {
        VRMath::Vec3 relPos = ToVRVec(m_views[e].pose.position) - m_recenterOrigin;
        m_tracking.eyePos[e]  = VRMath::RotateVec(recenterRot, relPos);
        m_tracking.eyeQuat[e] = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(m_views[e].pose.orientation)));
        m_tracking.eyeFov[e]  = m_views[e].fov;
    }
    m_tracking.headPos  = (m_tracking.eyePos[0] + m_tracking.eyePos[1]) * 0.5f;
    m_tracking.headQuat = m_tracking.eyeQuat[0];
    LogVR("OpenXR Recentered (yawOffset=%.2f deg).", m_recenterYawRad * VRMath::kRadToDeg);
}

void OpenXRD3D11::UpdateVelocity(int hand, const VRMath::Vec3& newPos, const VRMath::Quat& newQuat, XrTime timeNs) {
    if (!m_prevHandValid[hand]) {
        m_prevHandPos[hand] = newPos;
        m_prevHandQuat[hand] = newQuat;
        m_prevHandValid[hand] = true;
        m_tracking.hands[hand].velMps = {};
        m_tracking.hands[hand].angSpeedRadSec = 0.0f;
        return;
    }
    if (m_prevTimeNs != 0 && timeNs > m_prevTimeNs) {
        float dt = (float)(timeNs - m_prevTimeNs) * 1e-9f;
        if (dt > 0.001f && dt < 0.25f) {
            VRMath::Vec3 inst = (newPos - m_prevHandPos[hand]) * (1.0f / dt);
            m_tracking.hands[hand].velMps = (m_tracking.hands[hand].velMps * 0.45f) + (inst * 0.55f);

            const VRMath::Quat& pq = m_prevHandQuat[hand];
            float d = std::fabs(pq.x * newQuat.x + pq.y * newQuat.y + pq.z * newQuat.z + pq.w * newQuat.w);
            if (d > 1.0f) d = 1.0f;
            float instAng = (2.0f * std::acos(d)) / dt;
            m_tracking.hands[hand].angSpeedRadSec = (m_tracking.hands[hand].angSpeedRadSec * 0.45f) + (instAng * 0.55f);
        }
    }
    m_prevHandPos[hand] = newPos;
    m_prevHandQuat[hand] = newQuat;
}

void OpenXRD3D11::SyncActions(XrTime predictedTime) {
    if (!m_actionSet || !m_sessionRunning) return;

    XrActiveActionSet aas = { m_actionSet, XR_NULL_PATH };
    XrActionsSyncInfo asi = { XR_TYPE_ACTIONS_SYNC_INFO };
    asi.countActiveActionSets = 1;
    asi.activeActionSets = &aas;
    XrResult syncRes = xrSyncActions(m_session, &asi);
    static bool s_loggedSync = false;
    if (!s_loggedSync) {
        s_loggedSync = true;
        LogVR("[OpenXR] First xrSyncActions -> %d", (int)syncRes);
    }
    {
        static int s_syncCount = 0;
        static XrResult s_lastRes = XR_SUCCESS;
        ++s_syncCount;
        if (syncRes != s_lastRes || s_syncCount == 10 || s_syncCount == 60 || (s_syncCount % 300) == 0) {
            s_lastRes = syncRes;
            XrActionStateGetInfo dg = { XR_TYPE_ACTION_STATE_GET_INFO };
            dg.action = m_actThumbstick;
            dg.subactionPath = m_handPaths[0];
            XrActionStateVector2f dv = { XR_TYPE_ACTION_STATE_VECTOR2F };
            XrResult gr = xrGetActionStateVector2f(m_session, &dg, &dv);
            dg.action = m_actPrimary;
            XrActionStateBoolean db = { XR_TYPE_ACTION_STATE_BOOLEAN };
            xrGetActionStateBoolean(m_session, &dg, &db);

            char profBuf[128] = "none";
            XrInteractionProfileState ips = { XR_TYPE_INTERACTION_PROFILE_STATE };
            if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(m_session, m_handPaths[0], &ips)) && ips.interactionProfile != XR_NULL_PATH) {
                uint32_t len = 0;
                xrPathToString(m_instance, ips.interactionProfile, sizeof(profBuf), &len, profBuf);
            }
            LogVR("[OpenXR] Sync#%d res=%d state=%d prof=%s leftStick(get=%d act=%d val=%.2f,%.2f) leftBtnA(act=%d val=%d)",
                  s_syncCount, (int)syncRes, (int)m_sessionState, profBuf, (int)gr, (int)dv.isActive,
                  dv.currentState.x, dv.currentState.y, (int)db.isActive, (int)db.currentState);
        }
    }
    if (XR_FAILED(syncRes)) return;

    VRMath::Vec3 recenterOrigin = {};
    float recenterYawRad = 0.0f;
    {
        std::lock_guard<std::mutex> lock(m_trackingMutex);
        recenterOrigin = m_recenterOrigin;
        recenterYawRad = m_recenterYawRad;
    }
    VRMath::Quat recenterRot = VRMath::QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, -recenterYawRad);

    VRControllerState localHands[2] = {};
    for (int h = 0; h < 2; ++h) {
        auto& out = localHands[h];
        out.active = false;
        out.poseValid = false;
        XrActionStateGetInfo gi = { XR_TYPE_ACTION_STATE_GET_INFO };
        gi.subactionPath = m_handPaths[h];

        auto getFloat = [&](XrAction act, float def) -> float {
            gi.action = act;
            XrActionStateFloat st = { XR_TYPE_ACTION_STATE_FLOAT };
            if (XR_SUCCEEDED(xrGetActionStateFloat(m_session, &gi, &st)) && st.isActive) {
                out.active = true;
                return st.currentState;
            }
            return def;
        };
        auto getBool = [&](XrAction act) -> bool {
            gi.action = act;
            XrActionStateBoolean st = { XR_TYPE_ACTION_STATE_BOOLEAN };
            if (XR_SUCCEEDED(xrGetActionStateBoolean(m_session, &gi, &st)) && st.isActive) {
                out.active = true;
                return st.currentState == XR_TRUE;
            }
            return false;
        };

        out.trigger      = getFloat(m_actTrigger, 0.0f);
        out.grip         = getFloat(m_actGrip,    0.0f);
        out.thumbClick   = getBool(m_actThumbClick);
        out.btnPrimary   = getBool(m_actPrimary);
        out.btnSecondary = getBool(m_actSecondary);
        if (h == 0) out.btnMenu = getBool(m_actMenu);

        gi.action = m_actThumbstick;
        XrActionStateVector2f v2 = { XR_TYPE_ACTION_STATE_VECTOR2F };
        if (XR_SUCCEEDED(xrGetActionStateVector2f(m_session, &gi, &v2)) && v2.isActive) {
            out.thumbX = v2.currentState.x;
            out.thumbY = v2.currentState.y;
            out.active = true;
        } else {
            out.thumbX = 0.0f;
            out.thumbY = 0.0f;
        }

        // Locate Aim & Grip Spaces independently so either space yields a valid 6DOF hand pose
        bool aimOk = false;
        bool gripOk = false;
        XrSpaceLocation loc = { XR_TYPE_SPACE_LOCATION };
        if (m_aimSpaces[h] && XR_SUCCEEDED(xrLocateSpace(m_aimSpaces[h], m_appSpace, predictedTime, &loc)) &&
            (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
            (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
            VRMath::Vec3 rel = ToVRVec(loc.pose.position) - recenterOrigin;
            out.aimPos  = VRMath::RotateVec(recenterRot, rel);
            out.aimQuat = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(loc.pose.orientation)));
            aimOk = true;
        }
        loc = { XR_TYPE_SPACE_LOCATION };
        if (m_gripSpaces[h] && XR_SUCCEEDED(xrLocateSpace(m_gripSpaces[h], m_appSpace, predictedTime, &loc)) &&
            (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
            (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
            VRMath::Vec3 rel = ToVRVec(loc.pose.position) - recenterOrigin;
            out.gripPos  = VRMath::RotateVec(recenterRot, rel);
            out.gripQuat = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(loc.pose.orientation)));
            gripOk = true;
        }
        if (aimOk || gripOk) {
            if (aimOk && !gripOk) {
                out.gripPos = out.aimPos;
                out.gripQuat = out.aimQuat;
            } else if (gripOk && !aimOk) {
                out.aimPos = out.gripPos;
                out.aimQuat = out.gripQuat;
            }
            out.poseValid = true;
            out.active = true;
            out.poseSource = 1;
            UpdateVelocity(h, out.gripPos, out.gripQuat, predictedTime);
        }
    }

    // Virtual Desktop (VDXR) direct shared-memory fallback (VirtualDesktop.Oculus.DriverData):
    // Ensures Quest 3 controller thumbsticks, triggers, grips, buttons, and poses are always
    // read even if OpenXR action profile binding reports prof=none or inactive subpaths.
    {
        static HANDLE s_hVDMap = nullptr;
        static const uint8_t* s_pVDData = nullptr;
        static ULONGLONG s_lastVDOpenTryMs = 0;
        if (!s_pVDData) {
            ULONGLONG nowMs = GetTickCount64();
            if (s_lastVDOpenTryMs == 0 || (nowMs - s_lastVDOpenTryMs) > 2000) {
                s_lastVDOpenTryMs = nowMs;
                s_hVDMap = OpenFileMappingW(FILE_MAP_READ, FALSE, L"VirtualDesktop.Oculus.DriverData");
                if (s_hVDMap) {
                    s_pVDData = reinterpret_cast<const uint8_t*>(MapViewOfFile(s_hVDMap, FILE_MAP_READ, 0, 0, 0x208));
                    if (s_pVDData) {
                        LogVR("[OpenXR] Mapped VirtualDesktop.Oculus.DriverData shared memory (%p)", s_pVDData);
                    }
                }
            }
        }
        if (s_pVDData) {
            uint16_t vdBtns = *reinterpret_cast<const uint16_t*>(s_pVDData + 0x00);
            uint8_t  vdLT   = s_pVDData[0x04];
            uint8_t  vdRT   = s_pVDData[0x05];
            uint8_t  vdLG   = s_pVDData[0x06];
            uint8_t  vdRG   = s_pVDData[0x07];
            int16_t  vdLX   = *reinterpret_cast<const int16_t*>(s_pVDData + 0x08);
            int16_t  vdLY   = *reinterpret_cast<const int16_t*>(s_pVDData + 0x0A);
            int16_t  vdRX   = *reinterpret_cast<const int16_t*>(s_pVDData + 0x0C);
            int16_t  vdRY   = *reinterpret_cast<const int16_t*>(s_pVDData + 0x0E);
            uint8_t  lConn  = s_pVDData[0x8C];
            uint8_t  rConn  = s_pVDData[0xD0];

            bool anyVDInput = (lConn != 0) || (rConn != 0) || (vdBtns != 0) ||
                              (vdLT != 0) || (vdRT != 0) || (vdLG != 0) || (vdRG != 0) ||
                              (vdLX != 0) || (vdLY != 0) || (vdRX != 0) || (vdRY != 0);
            if (anyVDInput) {
                auto& L = localHands[0];
                auto& R = localHands[1];
                if (lConn || vdLX || vdLY || vdLT || vdLG || (vdBtns & 0x048C)) L.active = true;
                if (rConn || vdRX || vdRY || vdRT || vdRG || (vdBtns & 0x0013)) R.active = true;

                float flx = static_cast<float>(vdLX) / 32767.0f;
                float fly = static_cast<float>(vdLY) / 32767.0f;
                float frx = static_cast<float>(vdRX) / 32767.0f;
                float fry = static_cast<float>(vdRY) / 32767.0f;
                if (std::fabs(flx) > std::fabs(L.thumbX)) L.thumbX = flx;
                if (std::fabs(fly) > std::fabs(L.thumbY)) L.thumbY = fly;
                if (std::fabs(frx) > std::fabs(R.thumbX)) R.thumbX = frx;
                if (std::fabs(fry) > std::fabs(R.thumbY)) R.thumbY = fry;

                float flt = static_cast<float>(vdLT) / 255.0f;
                float frt = static_cast<float>(vdRT) / 255.0f;
                float flg = static_cast<float>(vdLG) / 255.0f;
                float frg = static_cast<float>(vdRG) / 255.0f;
                if (flt > L.trigger) L.trigger = flt;
                if (frt > R.trigger) R.trigger = frt;
                if (flg > L.grip)    L.grip    = flg;
                if (frg > R.grip)    R.grip    = frg;

                if (vdBtns & 0x0001) R.btnPrimary   = true; // A
                if (vdBtns & 0x0002) R.btnSecondary = true; // B
                if (vdBtns & 0x0004) L.btnPrimary   = true; // X
                if (vdBtns & 0x0008) L.btnSecondary = true; // Y
                if (vdBtns & 0x0010) R.thumbClick   = true; // RThumb
                if (vdBtns & 0x0080) L.thumbClick   = true; // LThumb
                if (vdBtns & 0x0400) L.btnMenu      = true; // Menu

                auto vdPosValid = [](const float* p, float qNormSq) -> bool {
                    return (qNormSq > 0.85f && qNormSq < 1.15f) &&
                           std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) &&
                           std::fabs(p[0]) < 10.0f && std::fabs(p[1]) < 10.0f && std::fabs(p[2]) < 10.0f &&
                           (std::fabs(p[0]) > 1e-4f || std::fabs(p[1]) > 1e-4f || std::fabs(p[2]) > 1e-4f);
                };

                const float* qL = reinterpret_cast<const float*>(s_pVDData + 0x4C);
                const float* pL = reinterpret_cast<const float*>(s_pVDData + 0x80);
                float qNormSqL = qL[0]*qL[0] + qL[1]*qL[1] + qL[2]*qL[2] + qL[3]*qL[3];
                if (!L.poseValid && vdPosValid(pL, qNormSqL)) {
                    XrQuaternionf xq = { qL[0], qL[1], qL[2], qL[3] };
                    XrVector3f    xp = { pL[0], pL[1], pL[2] };
                    VRMath::Vec3 rel = ToVRVec(xp) - recenterOrigin;
                    L.gripPos  = L.aimPos  = VRMath::RotateVec(recenterRot, rel);
                    L.gripQuat = L.aimQuat = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(xq)));
                    L.poseValid  = true;
                    L.active     = true;
                    L.poseSource = 2;
                    UpdateVelocity(0, L.gripPos, L.gripQuat, predictedTime);
                }

                const float* qR = reinterpret_cast<const float*>(s_pVDData + 0x90);
                const float* pR = reinterpret_cast<const float*>(s_pVDData + 0xC4);
                float qNormSqR = qR[0]*qR[0] + qR[1]*qR[1] + qR[2]*qR[2] + qR[3]*qR[3];
                if (!R.poseValid && vdPosValid(pR, qNormSqR)) {
                    XrQuaternionf xq = { qR[0], qR[1], qR[2], qR[3] };
                    XrVector3f    xp = { pR[0], pR[1], pR[2] };
                    VRMath::Vec3 rel = ToVRVec(xp) - recenterOrigin;
                    R.gripPos  = R.aimPos  = VRMath::RotateVec(recenterRot, rel);
                    R.gripQuat = R.aimQuat = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(xq)));
                    R.poseValid  = true;
                    R.active     = true;
                    R.poseSource = 2;
                    UpdateVelocity(1, R.gripPos, R.gripQuat, predictedTime);
                }

                static int s_noPoseWarnCnt = 0;
                if (!L.poseValid && !R.poseValid && ++s_noPoseWarnCnt == 120) {
                    LogVR("[OpenXR] WARNING: Active VD input but 6DOF poses invalid (lConn=%u rConn=%u qL=%.3f qR=%.3f). Check Virtual Desktop 'Use Touch controllers as gamepad' is OFF.",
                          (unsigned)lConn, (unsigned)rConn, qNormSqL, qNormSqR);
                }
            }
        }
    }
    for (int h = 0; h < 2; ++h) {
        if (localHands[h].poseValid) {
            static bool s_loggedPose[2] = { false, false };
            if (!s_loggedPose[h]) {
                s_loggedPose[h] = true;
                LogVR("[OpenXR] First valid 6DOF pose hand=%d src=%d pos=(%.2f,%.2f,%.2f)",
                      h, localHands[h].poseSource, localHands[h].gripPos.x, localHands[h].gripPos.y, localHands[h].gripPos.z);
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_trackingMutex);
        localHands[0].velMps = m_tracking.hands[0].velMps;
        localHands[1].velMps = m_tracking.hands[1].velMps;
        localHands[0].angSpeedRadSec = m_tracking.hands[0].angSpeedRadSec;
        localHands[1].angSpeedRadSec = m_tracking.hands[1].angSpeedRadSec;
        m_tracking.hands[0] = localHands[0];
        m_tracking.hands[1] = localHands[1];
    }
    m_prevTimeNs = predictedTime;
}

bool OpenXRD3D11::BeginFrame() {
    PollEvents();
    if (!m_sessionRunning || m_frameBegun) return false;

    m_frameState = { XR_TYPE_FRAME_STATE };
    XrFrameWaitInfo fwi = { XR_TYPE_FRAME_WAIT_INFO };
    if (XR_FAILED(xrWaitFrame(m_session, &fwi, &m_frameState))) return false;

    XrFrameBeginInfo fbi = { XR_TYPE_FRAME_BEGIN_INFO };
    if (XR_FAILED(xrBeginFrame(m_session, &fbi))) return false;

    m_frameBegun = true;
    m_eyeSubmitted[0] = m_eyeSubmitted[1] = false;

    XrViewLocateInfo vli = { XR_TYPE_VIEW_LOCATE_INFO };
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = m_frameState.predictedDisplayTime;
    vli.space = m_appSpace;

    XrView localViews[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    XrViewState vs = { XR_TYPE_VIEW_STATE };
    uint32_t vc = 0;
    if (XR_SUCCEEDED(xrLocateViews(m_session, &vli, &vs, 2, &vc, localViews)) && vc == 2 &&
        (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) &&
        (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)) {

        std::lock_guard<std::mutex> lock(m_trackingMutex);
        m_views[0] = localViews[0];
        m_views[1] = localViews[1];

        if (!m_hasRecenteredOnce) {
            m_recenterOrigin = ToVRVec(m_views[0].pose.position) * 0.5f + ToVRVec(m_views[1].pose.position) * 0.5f;
            m_hasRecenteredOnce = true;
        }

        VRMath::Quat recenterRot = VRMath::QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, -m_recenterYawRad);
        for (int e = 0; e < 2; ++e) {
            VRMath::Vec3 relPos = ToVRVec(m_views[e].pose.position) - m_recenterOrigin;
            m_tracking.eyePos[e]  = VRMath::RotateVec(recenterRot, relPos);
            m_tracking.eyeQuat[e] = VRMath::QuatNormalize(VRMath::QuatMul(recenterRot, ToVRQuat(m_views[e].pose.orientation)));
            m_tracking.eyeFov[e]  = m_views[e].fov;
        }
        m_tracking.headPos  = (m_tracking.eyePos[0] + m_tracking.eyePos[1]) * 0.5f;
        m_tracking.headQuat = m_tracking.eyeQuat[0];
        m_tracking.ipdMeters = VRMath::Length(m_tracking.eyePos[1] - m_tracking.eyePos[0]);
        if (m_tracking.ipdMeters < 0.04f || m_tracking.ipdMeters > 0.09f) m_tracking.ipdMeters = 0.064f;
        m_tracking.valid = true;
    }

    SyncActions(m_frameState.predictedDisplayTime);
    return true;
}

bool OpenXRD3D11::SubmitEye(int eye, ID3D11Texture2D* srcEyeTex, bool flipY) {
    // Flip V only when caller explicitly requests it (pre-stereo 2D vs RIFT_L/R)
    // Keeping default flipY=false for standard D3D11 top-down stereo.
    if (!m_frameBegun || eye < 0 || eye > 1 || !srcEyeTex) return false;
    auto& sc = m_swapchains[eye];
    if (sc.handle == XR_NULL_HANDLE) return false;

    uint32_t imgIdx = 0;
    XrSwapchainImageAcquireInfo acq = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(xrAcquireSwapchainImage(sc.handle, &acq, &imgIdx))) return false;

    XrSwapchainImageWaitInfo wait = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wait.timeout = XR_INFINITE_DURATION;
    if (XR_SUCCEEDED(xrWaitSwapchainImage(sc.handle, &wait))) {
        D3D11_TEXTURE2D_DESC sd = {};
        srcEyeTex->GetDesc(&sd);
        if (!flipY && sd.Width == m_eyeWidth && sd.Height == m_eyeHeight && sd.Format == m_swapchainFormat && sd.SampleDesc.Count == 1) {
            m_context->CopyResource(sc.images[imgIdx].texture, srcEyeTex);
        } else if (sc.rtvs[imgIdx]) {
            bool srcFloat = (sd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || sd.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS);
            bool dstSrgb = (m_swapchainFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || m_swapchainFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
            m_overlay.BlitTexture(srcEyeTex, sc.rtvs[imgIdx], m_eyeWidth, m_eyeHeight, srcFloat && !dstSrgb, flipY);
        }
        if (!GameplayVR::IsMenuOpen() && GameplayVR::IsInFppGameplay() &&
            g_Config.showLaserSight && g_Config.motionControlsEnabled && !g_Config.useXboxGamepad &&
            sc.rtvs[imgIdx]) {
            VRFrameTracking tr{};
            {
                std::lock_guard<std::mutex> lock(m_trackingMutex);
                tr = m_tracking;
            }
            int domIdx = g_Config.leftHanded ? 0 : 1;
            const VRControllerState& dom = tr.hands[domIdx];
            if (tr.valid && dom.poseValid) {
                VRMath::Vec3 aimFwd = VRMath::Normalize(VRMath::RotateVec(dom.aimQuat, { 0.0f, 0.0f, -1.0f }));
                VRMath::Vec3 p0 = dom.aimPos + aimFwd * 0.06f;
                VRMath::Vec3 p1 = dom.aimPos + aimFwd * 3.50f;

                VRMath::Quat eyeInv = VRMath::QuatConjugate(tr.eyeQuat[eye]);
                VRMath::Vec3 v0 = VRMath::RotateVec(eyeInv, p0 - tr.eyePos[eye]);
                VRMath::Vec3 v1 = VRMath::RotateVec(eyeInv, p1 - tr.eyePos[eye]);

                constexpr float kClipZ = -0.08f;
                if (!(v0.z > kClipZ && v1.z > kClipZ)) {
                    if (v0.z > kClipZ && std::fabs(v1.z - v0.z) > 1e-5f) {
                        float t = (kClipZ - v0.z) / (v1.z - v0.z);
                        v0 = v0 + (v1 - v0) * t;
                    } else if (v1.z > kClipZ && std::fabs(v0.z - v1.z) > 1e-5f) {
                        float t = (kClipZ - v1.z) / (v0.z - v1.z);
                        v1 = v1 + (v0 - v1) * t;
                    }
                    const XrFovf& f = tr.eyeFov[eye];
                    float tanL = std::tan(f.angleLeft);
                    float tanR = std::tan(f.angleRight);
                    float tanD = std::tan(f.angleDown);
                    float tanU = std::tan(f.angleUp);
                    if ((tanR - tanL) > 0.05f && (tanU - tanD) > 0.05f && v0.z < -0.01f && v1.z < -0.01f) {
                        auto proj = [&](const VRMath::Vec3& v, float& nx, float& ny) {
                            float depth = -v.z;
                            float u  = ((v.x / depth) - tanL) / (tanR - tanL);
                            float vv = ((v.y / depth) - tanD) / (tanU - tanD);
                            nx = u  * 2.0f - 1.0f;
                            ny = vv * 2.0f - 1.0f;
                        };
                        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
                        proj(v0, x0, y0);
                        proj(v1, x1, y1);
                        if (GameplayVR::IsFirearmEquipped()) {
                            m_overlay.RenderStereoLaser(sc.rtvs[imgIdx], m_eyeWidth, m_eyeHeight,
                                                        x0, y0, x1, y1, 0.0022f, 1.0f, 0.14f, 0.10f, 0.85f);
                        } else {
                            m_overlay.RenderStereoLaser(sc.rtvs[imgIdx], m_eyeWidth, m_eyeHeight,
                                                        x0, y0, x1, y1, 0.0018f, 0.20f, 0.95f, 0.72f, 0.55f);
                        }
                    }
                }
            }
        }
        if (GameplayVR::IsMenuOpen() && sc.rtvs[imgIdx]) {
            XrFovf f = m_defaultFov[eye];
            float ipd = 0.064f;
            {
                std::lock_guard<std::mutex> lock(m_trackingMutex);
                if (m_tracking.valid) {
                    f = m_views[eye].fov;
                    ipd = m_tracking.ipdMeters;
                }
            }
            if (ipd < 0.04f || ipd > 0.09f) ipd = 0.064f;
            float tanL = std::tan(f.angleLeft);
            float tanR = std::tan(f.angleRight);
            float tanD = std::tan(f.angleDown);
            float tanU = std::tan(f.angleUp);
            if ((tanR - tanL) > 0.05f && (tanU - tanD) > 0.05f) {
                float eyeX = (eye == 0) ? (-0.5f * ipd) : (+0.5f * ipd);
                constexpr float kMenuZ = 1.65f;
                constexpr float kHalfW = 0.55f;
                constexpr float kHalfH = 0.44f;
                float u0   = (((-kHalfW - eyeX) / kMenuZ) - tanL) / (tanR - tanL);
                float u1   = (((+kHalfW - eyeX) / kMenuZ) - tanL) / (tanR - tanL);
                float vBot = (((-kHalfH) / kMenuZ) - tanD) / (tanU - tanD);
                float vTop = (((+kHalfH) / kMenuZ) - tanD) / (tanU - tanD);
                float ndcL = u0 * 2.0f - 1.0f;
                float ndcR = u1 * 2.0f - 1.0f;
                float ndcB = vBot * 2.0f - 1.0f;
                float ndcT = vTop * 2.0f - 1.0f;
                m_overlay.RenderVRMenu(sc.rtvs[imgIdx], m_eyeWidth, m_eyeHeight, ndcL, ndcR, ndcT, ndcB);
            }
        }
    }

    XrSwapchainImageReleaseInfo rel = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    xrReleaseSwapchainImage(sc.handle, &rel);
    m_eyeSubmitted[eye] = true;
    return true;
}

void OpenXRD3D11::EndFrame() {
    if (!m_frameBegun) return;
    m_frameBegun = false;

    XrView submitViews[2] = {};
    {
        std::lock_guard<std::mutex> lock(m_trackingMutex);
        submitViews[0] = m_views[0];
        submitViews[1] = m_views[1];
        if (!m_renderedViewsQueue.empty()) {
            submitViews[0] = m_renderedViewsQueue.front()[0];
            submitViews[1] = m_renderedViewsQueue.front()[1];
            m_renderedViewsQueue.pop_front();
        }
    }

    XrCompositionLayerProjectionView projViews[2] = {};
    for (int e = 0; e < 2; ++e) {
        projViews[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
        projViews[e].pose = submitViews[e].pose;
        projViews[e].fov  = submitViews[e].fov;
        projViews[e].subImage.swapchain = m_swapchains[e].handle;
        projViews[e].subImage.imageRect.offset = { 0, 0 };
        projViews[e].subImage.imageRect.extent = { (int32_t)m_eyeWidth, (int32_t)m_eyeHeight };
        projViews[e].subImage.imageArrayIndex = 0;
    }

    XrCompositionLayerProjection projLayer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    projLayer.space = m_appSpace;
    projLayer.viewCount = 2;
    projLayer.views = projViews;

    const XrCompositionLayerBaseHeader* layers[] = { (const XrCompositionLayerBaseHeader*)&projLayer };

    XrFrameEndInfo fei = { XR_TYPE_FRAME_END_INFO };
    fei.displayTime = m_frameState.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = (m_eyeSubmitted[0] && m_eyeSubmitted[1] && m_frameState.shouldRender) ? 1u : 0u;
    fei.layers = fei.layerCount ? layers : nullptr;

    static bool s_loggedFirstLayer = false;
    if (!s_loggedFirstLayer && fei.layerCount == 1u) {
        s_loggedFirstLayer = true;
        LogVR("OpenXR xrEndFrame submitting live stereo layer (%ux%u, shouldRender=%d).",
              m_eyeWidth, m_eyeHeight, (int)m_frameState.shouldRender);
    }

    XrResult er = xrEndFrame(m_session, &fei);
    if (XR_FAILED(er)) {
        static int s_errCount = 0;
        if (s_errCount++ < 5) LogVR("xrEndFrame failed (%d)", (int)er);
    }
}

void OpenXRD3D11::TriggerHaptic(int hand, float amplitude, float durationSec, float freqHz) {
    if (!m_sessionRunning || m_actHaptic == XR_NULL_HANDLE || hand < 0 || hand > 1) return;
    XrHapticVibration vib = { XR_TYPE_HAPTIC_VIBRATION };
    vib.amplitude = std::max(0.0f, std::min(1.0f, amplitude));
    vib.duration  = (XrDuration)(durationSec * 1e9f);
    vib.frequency = freqHz;

    XrHapticActionInfo hai = { XR_TYPE_HAPTIC_ACTION_INFO };
    hai.action = m_actHaptic;
    hai.subactionPath = m_handPaths[hand];
    xrApplyHapticFeedback(m_session, &hai, (const XrHapticBaseHeader*)&vib);
}
