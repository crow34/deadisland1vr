#include "gameplay_vr.h"
#include "dide_offsets.h"
#include "engine_hooks.h"
#include "openxr_d3d11.h"
#include "vr_config.h"
#include "vr_math.h"
#include <MinHook.h>
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

using namespace VRMath;

namespace {

// ---------------------------------------------------------------------------
// Engine & GameDll Function Pointers
// ---------------------------------------------------------------------------
using FnCameraFPPDI_Update       = void(__fastcall*)(void* self);
using FnWFC_UpdateReloadTimer    = void(__fastcall*)(void* wfc);
using FnWFC_TryFire              = void(__fastcall*)(void* wfc);
using FnWFC_Fire                 = char(__fastcall*)(void* wfc, bool unk);
using FnWFC_StartReload          = void(__fastcall*)(void* wfc);
using FnWFC_CanReload            = bool(__fastcall*)(void* wfc);
using FnWFC_IsFirearmCheck       = bool(__fastcall*)(void* wfc);
using FnWFC_ReloadAmmoXfer       = void(__fastcall*)(void* wfc);
using FnBulletSpawn              = void(__fastcall*)(void* traceOrBullet, void* shooter, float* startPos, float* endPos, float* dir, float arg6, float arg7);
using FnMelee_Update             = void(__fastcall*)(void* melee, float dt);
using FnMoveCtrl_GetMoveInput    = Vec3*(__fastcall*)(void* moveCtrl, Vec3* outMove);
using FnLookCtrl_GetLookInput    = float*(__fastcall*)(void* lookCtrl, float* outLook2f);
using FnInputsMgr_GetActionVal   = float(__fastcall*)(void* inputsMgr, int actionId);
using FnInputsMgr_Update         = void(__fastcall*)(void* inputsMgr);
using FnInputsMgr_OnKeyboardKey  = void(__fastcall*)(void* inputsMgr, int dikKey, bool isDown);
using FnInputsMgr_OnMouseButton  = void(__fastcall*)(void* inputsMgr, int mouseBtn, int isDown);
using FnInputsMgr_OnGamepadBtn   = void(__fastcall*)(void* inputsMgr, int joyBtn, bool isDown);
using FnInputsMgr_OnGamepadAxis  = void(__fastcall*)(void* inputsMgr, int devIdx, int axis, float val);

using FnPlayerDI_GetVec3             = Vec3*(__fastcall*)(void* player, Vec3* outVec);
using FnPlayerDI_UpdateActiveTriggers = void(__fastcall*)(void* player);
using FnPlayerDI_ScoreTriggerVis     = float(__fastcall*)(void* player, void* target);
using FnHudTriggerElem_UpdatePos     = void(__fastcall*)(void* elem, void* iBaseCam);
using FnHudTriggers_SortCapVisible   = void*(__fastcall*)(void* a1, void* a2, void* a3, void* a4);
using FnPlayerDI_PostTrigUpd         = void(__fastcall*)(void* player);
using FnTriggerController_Update     = void(__fastcall*)(void* ctrl, float dt);
using FnTriggerController_Start      = void(__fastcall*)(void* ctrl);
using FnHudShowHide                  = void(__fastcall*)(void* hudObj, bool instant);

using FnIModel_GetElementID      = int(__fastcall*)(void* modelObj, const char* name);
using FnIModel_GetElemWorldMtx   = const Mtx34*(__fastcall*)(void* modelObj, int elemId);
using FnIModel_SetElemWorldMtx   = void(__fastcall*)(void* modelObj, int elemId, const Mtx34* mtx);
using FnIModel_HideElement       = bool(__fastcall*)(void* modelObj, int elemId);
using FnIBaseCam_SetFloat        = void(__fastcall*)(void* iBaseCam, float val);

FnCameraFPPDI_Update    g_origCameraFPPUpdate    = nullptr;
FnWFC_UpdateReloadTimer g_origUpdateReloadTimer  = nullptr;
FnWFC_TryFire           g_origTryFire            = nullptr;
FnWFC_Fire              g_origFire               = nullptr;
FnWFC_StartReload       g_origStartReload        = nullptr;
FnBulletSpawn           g_origBulletSpawn        = nullptr;
FnMelee_Update          g_origMeleeUpdate        = nullptr;
FnIModel_SetElemWorldMtx g_origSetElemWorldMtx   = nullptr;
FnMoveCtrl_GetMoveInput  g_origGetMoveInput      = nullptr;
FnLookCtrl_GetLookInput  g_origGetLookInput      = nullptr;
FnInputsMgr_GetActionVal g_origGetActionVal      = nullptr;
FnInputsMgr_Update       g_origInputsMgrUpdate   = nullptr;

FnPlayerDI_GetVec3              g_origPlayerGetLookDir        = nullptr;
FnPlayerDI_GetVec3              g_origPlayerGetEyePos         = nullptr;
FnPlayerDI_UpdateActiveTriggers g_origUpdateActiveTriggers    = nullptr;
FnPlayerDI_ScoreTriggerVis      g_origScoreTriggerVis         = nullptr;
FnHudTriggerElem_UpdatePos      g_origHudTriggerElemUpdatePos = nullptr;
FnHudTriggers_SortCapVisible    g_origHudTriggersSortCap      = nullptr;
FnPlayerDI_PostTrigUpd          g_origPostTriggerUpdate       = nullptr;
FnTriggerController_Update      g_origTriggerCtrlUpdate       = nullptr;
FnTriggerController_Start       g_origTriggerCtrlStart        = nullptr;
FnHudShowHide                   g_origHudGroupShowHud         = nullptr;
FnHudShowHide                   g_origHudGroupHideHud         = nullptr;
FnHudShowHide                   g_origHudScreenShowHud        = nullptr;
FnHudShowHide                   g_origHudScreenHideHud        = nullptr;

void* g_pHudScreen = nullptr;
void* g_hudGroups[8] = {};
int   g_hudGroupCount = 0;
bool  g_lastAppliedHudVis = true;
thread_local bool g_inModHudApply = false;

FnInputsMgr_OnKeyboardKey  g_fnInputsOnKey       = nullptr;
FnInputsMgr_OnMouseButton  g_fnInputsOnMouseBtn  = nullptr;
FnInputsMgr_OnGamepadBtn   g_fnInputsOnPadBtn    = nullptr;
FnInputsMgr_OnGamepadAxis  g_fnInputsOnPadAxis   = nullptr;

FnWFC_CanReload         g_fnCanReload            = nullptr;
FnWFC_IsFirearmCheck    g_fnIsFirearmCheck       = nullptr;
FnWFC_ReloadAmmoXfer    g_fnReloadAmmoXfer       = nullptr;
FnIModel_GetElementID   g_fnGetElementID         = nullptr;
FnIModel_GetElemWorldMtx g_fnGetElemWorldMtx     = nullptr;
FnIModel_HideElement    g_fnHideElement          = nullptr;
FnIBaseCam_SetFloat     g_fnCamSetFOV            = nullptr;
FnIBaseCam_SetFloat     g_fnCamSetClipNear       = nullptr;

HMODULE g_hEngine  = nullptr;
HMODULE g_hGameDll = nullptr;
bool    g_hooksInstalled = false;

// ---------------------------------------------------------------------------
// Live Gameplay / Hand / Reload State
// ---------------------------------------------------------------------------
void*   g_localPlayer     = nullptr;
void*   g_localWFC        = nullptr;
void*   g_playerModelObj  = nullptr;
void*   g_cachedBoneModel = nullptr;

int     g_boneRHandHolder = -1;
int     g_boneLHandHolder = -1;
int     g_boneRHand       = -1;
int     g_boneLHand       = -1;
int     g_boneRClavicle   = -1;
int     g_boneLClavicle   = -1;
int     g_boneRUpperArm   = -1;
int     g_boneRForearm    = -1;
int     g_boneLUpperArm   = -1;
int     g_boneLForearm    = -1;
int     g_boneHead        = -1;
int     g_boneHeadNub     = -1;
int     g_boneNeck        = -1;
bool    g_headHiddenOnce  = false;

struct ArmIKState {
    Mtx34 animUpper{};
    Mtx34 animFore{};
    Mtx34 animHand{};
    Mtx34 animHolder{};
    bool  hasAnimUpper = false;
    bool  hasAnimFore = false;
    bool  hasAnimHand = false;
    bool  hasAnimHolder = false;

    bool  hasRestBoneAxes = false;
    bool  hasNeutralBasis = false;
    float upperLen = 0.272f;
    float foreLen  = 0.248f;
    Vec3  localUpperAxis      = { 1.0f, 0.0f, 0.0f };
    Vec3  localForeAxis       = { 1.0f, 0.0f, 0.0f };
    Vec3  localUpperPoleAxis  = { 0.0f, -1.0f, 0.0f };
    Vec3  localForePoleAxis   = { 0.0f, -1.0f, 0.0f };
    Vec3  localForeRefUp      = { 0.0f, 1.0f, 0.0f };
    Vec3  localHandRefUp      = { 0.0f, 1.0f, 0.0f };
    Vec3  localForeDirInHand  = { 0.0f, 0.0f, -1.0f };
    Vec3  localForePoleInHand = { 0.0f, -1.0f, 0.0f };
    Quat  qHandBaseInBody{};
    int   warmupFrames = 0;

    // Temporal stability accumulators (ported from DI2 UEVR ik.lua)
    bool  hasSmEffector     = false;
    Vec3  smEffectorBody    = {};
    bool  hasSmPole         = false;
    Vec3  smPoleWorld       = { 0.0f, -1.0f, 0.0f };
    bool  hasLastUpperPole  = false;
    Vec3  lastUpperPoleWorld = { 0.0f, -1.0f, 0.0f };
    bool  hasLastForePole   = false;
    Vec3  lastForePoleWorld = { 0.0f, -1.0f, 0.0f };
    bool  hasForeTwistPrev  = false;
    float lastForeTwistRad  = 0.0f;

    uint64_t solvedSerial = 0;
    bool  solved = false;
    bool  foreReady = false;
    bool  handReady = false;

    Vec3  shoulderAnimPos{};
    Vec3  elbowAnimPos{};
    Vec3  wristAnimPos{};
    Vec3  elbowIKPos{};
    Vec3  wristIKPos{};
    Vec3  ikForeDirWorld = { 0.0f, 0.0f, -1.0f };
    Vec3  bendDirWorld   = { 0.0f, -1.0f, 0.0f };

    Quat  qDeltaUpper{ 0.0f, 0.0f, 0.0f, 1.0f };
    Quat  qDeltaFore{ 0.0f, 0.0f, 0.0f, 1.0f };
    Quat  qDeltaHand{ 0.0f, 0.0f, 0.0f, 1.0f };
    Quat  qHandTarget{ 0.0f, 0.0f, 0.0f, 1.0f };

    // Explicitly name-verified child bone IDs so we never touch any non-arm/physics bone
    int   upTwistIds[8] = {};
    int   upTwistCount = 0;
    int   foreTwistIds[8] = {};
    float foreTwistWeights[8] = {};
    int   foreTwistCount = 0;
    int   fingerIds[32] = {};
    int   fingerCount = 0;
};
ArmIKState g_armIK[2] = {}; // 0=Left, 1=Right
uint64_t   g_animFrameSerial = 0;
float      g_armIkBlend = 0.0f;
float      g_combatAnimReleaseTimer = 0.0f;
float      g_spawnMeleeGuardTimer = 0.0f;
float      g_turnSwingSuppressTimer = 0.0f;
bool       g_prevPlayerInputEnabled = false;
ULONGLONG  g_lastFirearmUpdateMs = 0;

// Hysteresis torso yaw for anatomical IK framing (ported from DI2 UEVR body_yaw.lua)
float      g_torsoYawRad    = 0.0f;
bool       g_torsoYawInited = false;
bool       g_torsoTurning   = false;

static void ResetArmIKTemporalState() {
    for (int i = 0; i < 2; ++i) {
        g_armIK[i].hasSmEffector    = false;
        g_armIK[i].hasSmPole        = false;
        g_armIK[i].hasLastUpperPole = false;
        g_armIK[i].hasLastForePole  = false;
        g_armIK[i].hasForeTwistPrev = false;
        g_armIK[i].lastForeTwistRad = 0.0f;
        g_armIK[i].solved           = false;
        g_armIK[i].foreReady        = false;
        g_armIK[i].handReady        = false;
    }
}

thread_local bool g_isLocalPlayerFiring = false;
std::atomic<bool> g_allowNativeReloadXfer{ false };
std::atomic<ULONGLONG> g_lastUpdateStepMs{ 0 };

// World poses computed from live Quest 3 tracking + body yaw
float   g_bodyYawRad        = 0.0f;
float   g_snapTurnOffsetRad = 0.0f;
bool    g_bodyYawInited     = false;
bool    g_snapTurnLatched   = false;
Vec3    g_lastFppCamPos     = {};
ULONGLONG g_lastFppUpdateMs = 0;

Vec3    g_lastFppHeadWorldPos = {};
Vec3    g_lastFppHeadWorldFwd = { 0.0f, 0.0f, -1.0f };
bool    g_lastFppHeadValid    = false;
thread_local int g_vrGazeScopeDepth = 0;
thread_local int g_vrWeaponAimScopeDepth = 0;

struct ScopedVRGaze {
    ScopedVRGaze()  { ++g_vrGazeScopeDepth; }
    ~ScopedVRGaze() { --g_vrGazeScopeDepth; }
};

struct ScopedVRWeaponAim {
    ScopedVRWeaponAim()  { ++g_vrWeaponAimScopeDepth; }
    ~ScopedVRWeaponAim() { --g_vrWeaponAimScopeDepth; }
};

Vec3    g_domWorldPos     = {};
Quat    g_domWorldQuat    = {};
Vec3    g_offWorldPos     = {};
Quat    g_offWorldQuat    = {};
Vec3    g_domAimOriginWorld = {};
Vec3    g_domAimDirWorld    = { 0.0f, 0.0f, -1.0f };
bool    g_domAimValid       = false;
Vec3    g_muzzleWorldPos  = {};
Vec3    g_muzzleWorldDir  = { 0.0f, 0.0f, -1.0f };
bool    g_twoHandLocked   = false;

thread_local bool g_vrTriggerEyeOverrideActive = false;
thread_local bool g_vrTriggerDirOverrideActive = false;
thread_local Vec3 g_vrTriggerEyeOverride = {};
thread_local Vec3 g_vrTriggerDirOverride = { 0.0f, 0.0f, -1.0f };

// Equips & Ammo
bool    g_firearmEquipped = false;
int     g_ammoInClip      = -1;
int     g_magCapacity     = -1;
void*   g_lastHeldItem    = nullptr;

// Manual Reload state machine
GameplayVR::ManualReloadStage g_reloadStage = GameplayVR::ManualReloadStage::Idle;
bool    g_prevSecBtn      = false;
bool    g_rackAnchorValid = false;
Vec3    g_rackStartLocalPos = {}; // In weapon-local coords

// Melee swing & XInput pulses
float   g_swingPulseTimer    = 0.0f;
float   g_swingCooldownTimer = 0.0f;
bool    g_prevMeleeSwing     = false;
float   g_rightSwingMps      = 0.0f;
float   g_leftSwingMps       = 0.0f;

// In-Headset VR Configuration Menu State (toggled by Left Thumbstick Click)
bool    g_vrMenuOpen            = false;
int     g_vrMenuPage            = 0;
bool    g_vrMenuAboutOpen       = false;
int     g_vrMenuIndex           = 0;
bool    g_vrMenuBindCapture     = false;
bool    g_vrMenuBindWaitRelease = false;
bool    g_menuReleaseGuard      = false;
bool    g_prevLeftThumbClick    = false;
bool    g_menuNavLatchedY       = false;
bool    g_menuNavLatchedX       = false;
bool    g_prevMenuActBtn        = false;
bool    g_prevMenuBackBtn       = false;

std::atomic<bool>      g_directInputsMgrActive{ false };
std::atomic<bool>      g_playerInputEnabled{ false };
std::atomic<bool>      g_physicalCrouchActive{ false };
std::atomic<bool>      g_escapePulseRequested{ false };
std::atomic<ULONGLONG> g_lastInputsDispatchMs{ 0 };

// Native InputsManagerDI event state (tracked strictly on the main game thread)
struct InputsManagerInfo {
    int  total;
    int  kbm;
    int  mouse;
    int  pad;
    bool hasF;
    bool hasLMB;
    bool hasMMB;
    bool hasLCtrl;
    bool hasPadX;
    int  grpDis[3];
};

struct NativeButtonState {
    int   activeMode            = 0; // 0=none, 1=KBM, 2=PAD
    bool  interactF             = false;
    bool  attack                = false;
    bool  aim                   = false;
    bool  jump                  = false;
    bool  crouch                = false;
    bool  kick                  = false;
    bool  sprint                = false;
    bool  weaponWheel           = false;
    bool  flashlight            = false;
    bool  nextWeaponPrev        = false;
    int   nextWeaponPulseFrames = 0;
    bool  heal                  = false;
    bool  fury                  = false;
    bool  reload                = false;
    bool  dropItem              = false;
    bool  inventory             = false;
    bool  map                   = false;
    bool  padB                  = false;
    bool  padY                  = false;
    float prevAtkAxis           = 0.0f;
    float prevAimAxis           = 0.0f;
};
NativeButtonState g_nativeBtnState = {};

static void* SafeGetInputsManager() {
    if (!g_hGameDll) return nullptr;
    __try {
        uintptr_t base = reinterpret_cast<uintptr_t>(g_hGameDll);
        void* pGame = *reinterpret_cast<void* const*>(base + DideOffsets::GameDll::g_pGame);
        if (!pGame) return nullptr;
        return *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(pGame) +
                                               DideOffsets::GameDll::InputsMgr::pGameToInputsMgr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void* SafeGetLocalPlayer() {
    if (!g_hGameDll) return g_localPlayer;
    __try {
        uintptr_t base = reinterpret_cast<uintptr_t>(g_hGameDll);
        void* pGameDI = *reinterpret_cast<void* const*>(base + DideOffsets::GameDll::g_pGameDI);
        if (pGameDI) {
            void* local = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(pGameDI) +
                                                          DideOffsets::GameDll::Player::pGameToLocalPlayer);
            if (local) {
                g_localPlayer = local;
                return local;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return g_localPlayer;
}

static bool SafeInspectInputsManager(void* inputsMgr, InputsManagerInfo* out) {
    if (!inputsMgr || !out) return false;
    out->total = 0; out->kbm = 0; out->mouse = 0; out->pad = 0;
    out->hasF = false; out->hasLMB = false; out->hasMMB = false;
    out->hasLCtrl = false; out->hasPadX = false;
    out->grpDis[0] = 0; out->grpDis[1] = 0; out->grpDis[2] = 0;
    __try {
        const uint8_t* mgr = reinterpret_cast<const uint8_t*>(inputsMgr);
        for (int g = 0; g < 3; ++g) {
            out->grpDis[g] = *reinterpret_cast<const int*>(mgr + DideOffsets::GameDll::InputsMgr::groupDisableCounts + g * 4);
        }
        void* const* actions = *reinterpret_cast<void* const* const*>(mgr + DideOffsets::GameDll::InputsMgr::pActionsArray);
        int count = *reinterpret_cast<const int*>(mgr + DideOffsets::GameDll::InputsMgr::nActionsCount);
        if (!actions || count < 0) return false;
        if (count > 2048) count = 2048;
        out->total = count;
        for (int i = 0; i < count; ++i) {
            const uint8_t* act = reinterpret_cast<const uint8_t*>(actions[i]);
            if (!act) continue;
            int dev = *reinterpret_cast<const int*>(act + DideOffsets::GameDll::InputAction::iDeviceType);
            int key = *reinterpret_cast<const int*>(act + DideOffsets::GameDll::InputAction::iKeyCode);
            if (dev == -1) {
                ++out->kbm;
                if (key == 0x21) out->hasF = true;
                if (key == 0x1D) out->hasLCtrl = true;
            } else if (dev == -2) {
                ++out->mouse;
                if (key == 0xF000) out->hasLMB = true;
                if (key == 0xF002) out->hasMMB = true;
            } else if (dev == 0 || dev == 1) {
                ++out->pad;
                if (key == 0x0F02) out->hasPadX = true;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void SafeCallOnKeyboardKey(void* mgr, int code, bool down) {
    if (!mgr || !g_fnInputsOnKey) return;
    __try {
        g_fnInputsOnKey(mgr, code, down);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeCallOnMouseButton(void* mgr, int code, int down) {
    if (!mgr || !g_fnInputsOnMouseBtn) return;
    __try {
        g_fnInputsOnMouseBtn(mgr, code, down);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeCallOnGamepadButton(void* mgr, int code, bool down) {
    if (!mgr || !g_fnInputsOnPadBtn) return;
    __try {
        g_fnInputsOnPadBtn(mgr, code, down);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeCallOnGamepadAxis(void* mgr, int dev, int axis, float val) {
    if (!mgr || !g_fnInputsOnPadAxis) return;
    __try {
        g_fnInputsOnPadAxis(mgr, dev, axis, val);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void LogInjectedEdge(const char* devTag, const char* actionName, bool nowDown, int code) {
    static int s_injectLogs = 0;
    if (s_injectLogs < 40) {
        ++s_injectLogs;
        LogVR("[InputsMgr] Inject %s %s=%d (code=0x%X)", devTag, actionName, nowDown ? 1 : 0, code);
    }
}

static void SyncNativeKeyEdge(void* mgr, bool& prevHeld, bool nowHeld, int code, const char* actionName) {
    if (nowHeld != prevHeld) {
        prevHeld = nowHeld;
        SafeCallOnKeyboardKey(mgr, code, nowHeld);
        LogInjectedEdge("KBM", actionName, nowHeld, code);
    }
}

static void SyncNativeMouseEdge(void* mgr, bool& prevHeld, bool nowHeld, int code, const char* actionName) {
    if (nowHeld != prevHeld) {
        prevHeld = nowHeld;
        SafeCallOnMouseButton(mgr, code, nowHeld ? 1 : 0);
        LogInjectedEdge("MOUSE", actionName, nowHeld, code);
    }
}

static void SyncNativePadBtnEdge(void* mgr, bool& prevHeld, bool nowHeld, int code, const char* actionName) {
    if (nowHeld != prevHeld) {
        prevHeld = nowHeld;
        SafeCallOnGamepadButton(mgr, code, nowHeld);
        LogInjectedEdge("PAD", actionName, nowHeld, code);
    }
}

static void SyncNativePadAxis(void* mgr, float& prevVal, float nowVal, int axisCode, const char* actionName) {
    if (std::fabs(nowVal - prevVal) > 0.01f) {
        prevVal = nowVal;
        SafeCallOnGamepadAxis(mgr, 0, axisCode, nowVal);
        LogInjectedEdge("PAD_AXIS", actionName, nowVal > 0.1f, axisCode);
    }
}

static void ReleaseAllNativeInputsForMode(void* mgr, int mode) {
    if (!mgr || mode == 0) {
        g_nativeBtnState = {};
        return;
    }
    if (mode == 1) {
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.interactF,   false, 0x21,   "InteractF");
        SyncNativeMouseEdge(mgr, g_nativeBtnState.attack,      false, 0xF000, "Attack");
        SyncNativeMouseEdge(mgr, g_nativeBtnState.aim,         false, 0xF001, "Aim");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.jump,        false, 0x39,   "Jump");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.crouch,      false, 0x1D,   "Crouch");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.kick,        false, 0x12,   "Kick");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.sprint,      false, 0x2A,   "Sprint");
        SyncNativeMouseEdge(mgr, g_nativeBtnState.weaponWheel, false, 0xF002, "WeaponWheel");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.flashlight,  false, 0x14,   "Flashlight");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.heal,        false, 0x23,   "Heal");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.fury,        false, 0x2C,   "Fury");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.reload,      false, 0x13,   "Reload");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.dropItem,    false, 0x0E,   "DropItem");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.inventory,   false, 0x17,   "Inventory");
        SyncNativeKeyEdge  (mgr, g_nativeBtnState.map,         false, 0x32,   "Map");
    } else if (mode == 2) {
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.interactF,   false, 0x0F02, "InteractF");
        SyncNativePadAxis   (mgr, g_nativeBtnState.prevAtkAxis, 0.0f,  5,      "Attack");
        SyncNativePadAxis   (mgr, g_nativeBtnState.prevAimAxis, 0.0f,  2,      "Aim");
        g_nativeBtnState.attack = false;
        g_nativeBtnState.aim = false;
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.jump,        false, 0x0F00, "Jump");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.crouch,      false, 0x0F09, "Crouch");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.kick,        false, 0x0F04, "Kick");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.sprint,      false, 0x0F08, "Sprint");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.weaponWheel, false, 0x0F05, "WeaponWheel");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.flashlight,  false, 0x0F0B, "Flashlight");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.padB,        false, 0x0F01, "HealOrFury");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.padY,        false, 0x0F03, "ReloadOrDrop");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.inventory,   false, 0x0F0A, "Inventory");
        SyncNativePadBtnEdge(mgr, g_nativeBtnState.map,         false, 0x0F06, "Map");
        g_nativeBtnState.heal = false;
        g_nativeBtnState.fury = false;
        g_nativeBtnState.reload = false;
        g_nativeBtnState.dropItem = false;
    }
    g_nativeBtnState.nextWeaponPrev = false;
    g_nativeBtnState.nextWeaponPulseFrames = 0;
    g_nativeBtnState.activeMode = 0;
}

static bool AnyBindableButtonDown(const VRFrameTracking& tr) {
    for (int b = 0; b < VRBtn_None; ++b) {
        if (GameplayVR::IsVRButtonPressed(tr, b)) return true;
    }
    return false;
}

static void DispatchNativeInputsManager(void* inputsMgr) {
    static thread_local bool s_inDispatch = false;
    if (!inputsMgr || s_inDispatch) return;
    s_inDispatch = true;

    InputsManagerInfo info{};
    bool ok = SafeInspectInputsManager(inputsMgr, &info);
    if (!ok) {
        s_inDispatch = false;
        return;
    }

    static bool s_loggedInputsSummary = false;
    if (!s_loggedInputsSummary && info.total > 0) {
        s_loggedInputsSummary = true;
        LogVR("[GameplayVR] InputsManagerDI active (%p): total=%d kbm=%d mouse=%d pad=%d hasF=%d hasLMB=%d hasMMB=%d hasLCtrl=%d hasPadX=%d grpDis=[%d,%d,%d]",
              inputsMgr, info.total, info.kbm, info.mouse, info.pad,
              info.hasF ? 1 : 0, info.hasLMB ? 1 : 0, info.hasMMB ? 1 : 0,
              info.hasLCtrl ? 1 : 0, info.hasPadX ? 1 : 0,
              info.grpDis[0], info.grpDis[1], info.grpDis[2]);
    }

    bool hasKbm = (info.kbm > 0 || info.hasF);
    bool hasPad = (info.pad > 0);
    g_directInputsMgrActive.store(hasKbm || hasPad);
    g_lastInputsDispatchMs.store(GetTickCount64());

    bool prevPlayerEnabled = g_playerInputEnabled.exchange(info.grpDis[1] == 0);
    static int s_grpDisTransLogs = 0;
    if ((info.grpDis[1] == 0) != prevPlayerEnabled && s_grpDisTransLogs < 12) {
        ++s_grpDisTransLogs;
        LogVR("[GameplayVR] Player input gate grpDis=[%d,%d,%d] -> playerEnabled=%d",
              info.grpDis[0], info.grpDis[1], info.grpDis[2], (info.grpDis[1] == 0) ? 1 : 0);
    }

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);

    bool active = g_hooksInstalled && g_Config.enableVR && g_OpenXR.IsReady() &&
                  tr.valid && !g_vrMenuOpen && !g_Config.useXboxGamepad && !g_menuReleaseGuard &&
                  (hasKbm || hasPad);

    int desiredMode = 0;
    if (active) {
        desiredMode = hasKbm ? 1 : 2;
    }

    if (g_nativeBtnState.activeMode != 0 && g_nativeBtnState.activeMode != desiredMode) {
        ReleaseAllNativeInputsForMode(inputsMgr, g_nativeBtnState.activeMode);
    }

    if (!active || desiredMode == 0) {
        g_escapePulseRequested.store(false);
        s_inDispatch = false;
        return;
    }

    g_nativeBtnState.activeMode = desiredMode;

    bool playerEnabled = (info.grpDis[1] == 0);
    bool fpp = GameplayVR::IsInFppGameplay();
    bool inGame = fpp && playerEnabled;

    bool interactDown = playerEnabled && (fpp || g_localPlayer != nullptr) &&
                        GameplayVR::IsVRButtonPressed(tr, g_Config.btnInteractF);

    bool swingActive = (g_swingPulseTimer > 0.0f);
    bool atkPressed = GameplayVR::IsVRButtonPressed(tr, g_Config.btnAttack);
    bool attackDown = inGame && (atkPressed || swingActive);
    float rawAtkAnalog = GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAttack);
    float swingVal = swingActive ? 1.0f : 0.0f;
    float attackAnalog = inGame ? ((rawAtkAnalog > swingVal) ? rawAtkAnalog : swingVal) : 0.0f;

    bool canAim = inGame && (g_reloadStage != GameplayVR::ManualReloadStage::MagInserted);
    bool aimDown = canAim && GameplayVR::IsVRButtonPressed(tr, g_Config.btnAim);
    float aimAnalog = canAim ? GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAim) : 0.0f;

    bool jumpDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnJump);
    bool crouchDown = inGame && ((GameplayVR::IsVRButtonPressed(tr, g_Config.btnCrouch) &&
                                  !(g_Config.manualReloadEnabled && g_firearmEquipped)) ||
                                 g_physicalCrouchActive.load());
    bool kickDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnKick) &&
                    !g_twoHandLocked && (g_reloadStage == GameplayVR::ManualReloadStage::Idle);
    bool sprintDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnSprint);
    bool wheelDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnWeaponWheel);
    bool flashDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnFlashlight);

    bool nextWepNow = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnNextWeapon);
    if (nextWepNow && !g_nativeBtnState.nextWeaponPrev) {
        g_nativeBtnState.nextWeaponPulseFrames = 3;
    }
    g_nativeBtnState.nextWeaponPrev = nextWepNow;
    bool nextWepPulse = (g_nativeBtnState.nextWeaponPulseFrames > 0);
    if (g_nativeBtnState.nextWeaponPulseFrames > 0) {
        --g_nativeBtnState.nextWeaponPulseFrames;
    }
    bool wheelOrNext = wheelDown || nextWepPulse;

    bool healDown   = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnHeal);
    bool furyDown   = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnFury);
    bool reloadDown = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnReload);
    bool dropDown   = inGame && GameplayVR::IsVRButtonPressed(tr, g_Config.btnDropItem);
    bool invDown    = GameplayVR::IsVRButtonPressed(tr, g_Config.btnInventory);
    bool mapDown    = GameplayVR::IsVRButtonPressed(tr, g_Config.btnMap);
    bool escPulse   = g_escapePulseRequested.exchange(false);

    if (desiredMode == 1) {
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.interactF,   interactDown, 0x21,   "InteractF");
        SyncNativeMouseEdge(inputsMgr, g_nativeBtnState.attack,      attackDown,   0xF000, "Attack");
        SyncNativeMouseEdge(inputsMgr, g_nativeBtnState.aim,         aimDown,      0xF001, "Aim");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.jump,        jumpDown,     0x39,   "Jump");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.crouch,      crouchDown,   0x1D,   "Crouch");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.kick,        kickDown,     0x12,   "Kick");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.sprint,      sprintDown,   0x2A,   "Sprint");
        SyncNativeMouseEdge(inputsMgr, g_nativeBtnState.weaponWheel, wheelOrNext,  0xF002, "WeaponWheel");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.flashlight,  flashDown,    0x14,   "Flashlight");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.heal,        healDown,     0x23,   "Heal");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.fury,        furyDown,     0x2C,   "Fury");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.reload,      reloadDown,   0x13,   "Reload");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.dropItem,    dropDown,     0x0E,   "DropItem");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.inventory,   invDown,      0x17,   "Inventory");
        SyncNativeKeyEdge  (inputsMgr, g_nativeBtnState.map,         mapDown,      0x32,   "Map");
        if (escPulse) {
            SafeCallOnKeyboardKey(inputsMgr, 0x01, true);
            SafeCallOnKeyboardKey(inputsMgr, 0x01, false);
            LogInjectedEdge("KBM", "EscapePulse", true, 0x01);
        }
    } else {
        float atkAxisVal = attackDown ? ((attackAnalog > 0.5f) ? attackAnalog : 1.0f) : 0.0f;
        float aimAxisVal = aimDown ? ((aimAnalog > 0.5f) ? aimAnalog : 1.0f) : 0.0f;
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.interactF,   interactDown, 0x0F02, "InteractF");
        SyncNativePadAxis   (inputsMgr, g_nativeBtnState.prevAtkAxis, atkAxisVal,   5,      "Attack");
        SyncNativePadAxis   (inputsMgr, g_nativeBtnState.prevAimAxis, aimAxisVal,   2,      "Aim");
        g_nativeBtnState.attack = attackDown;
        g_nativeBtnState.aim = aimDown;
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.jump,        jumpDown,     0x0F00, "Jump");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.crouch,      crouchDown,   0x0F09, "Crouch");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.kick,        kickDown,     0x0F04, "Kick");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.sprint,      sprintDown,   0x0F08, "Sprint");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.weaponWheel, wheelOrNext,  0x0F05, "WeaponWheel");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.flashlight,  flashDown,    0x0F0B, "Flashlight");
        bool padBDown = healDown || furyDown;
        bool padYDown = reloadDown || dropDown;
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.padB,        padBDown,     0x0F01, "HealOrFury");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.padY,        padYDown,     0x0F03, "ReloadOrDrop");
        g_nativeBtnState.heal = healDown;
        g_nativeBtnState.fury = furyDown;
        g_nativeBtnState.reload = reloadDown;
        g_nativeBtnState.dropItem = dropDown;
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.inventory,   invDown,      0x0F0A, "Inventory");
        SyncNativePadBtnEdge(inputsMgr, g_nativeBtnState.map,         mapDown,      0x0F06, "Map");
        if (escPulse) {
            SafeCallOnGamepadButton(inputsMgr, 0x0F07, true);
            SafeCallOnGamepadButton(inputsMgr, 0x0F07, false);
            LogInjectedEdge("PAD", "StartPulse", true, 0x0F07);
        }
    }

    s_inDispatch = false;
}

// ---------------------------------------------------------------------------
// SEH-guarded helpers (no C++ objects with destructors inside __try)
// ---------------------------------------------------------------------------
static void* SafeReadOwnerPlayer(void* ctrlPtr) {
    if (!ctrlPtr) return nullptr;
    __try {
        return *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ctrlPtr) + DideOffsets::GameDll::WFC::pOwnerPlayer);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void* SafeGetPlayerModelObj(void* player) {
    if (!player) return nullptr;
    __try {
        uint8_t* sub = reinterpret_cast<uint8_t*>(player) + DideOffsets::GameDll::Player::ControlObjOffset;
        void** vtbl = *reinterpret_cast<void***>(sub);
        if (!vtbl || !vtbl[1]) return nullptr;
        using FnGetVis = void* (__fastcall*)(void*);
        return reinterpret_cast<FnGetVis>(vtbl[1])(sub);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void SafeQueryHeldFirearm(void* player, int handIdx, void** outItem, int* outType, int* outMagCap, int* outAmmo) {
    *outItem = nullptr;
    *outType = -1;
    *outMagCap = -1;
    *outAmmo = -1;
    if (!player) return;
    __try {
        uintptr_t* vtbl = *reinterpret_cast<uintptr_t**>(player);
        if (!vtbl) return;
        using FnGetHeldItem = void* (__fastcall*)(void*, int);
        auto fnGetItem = reinterpret_cast<FnGetHeldItem>(vtbl[DideOffsets::GameDll::Player::vtbl_GetHeldItem / 8]);
        if (!fnGetItem) return;
        void* item = fnGetItem(player, handIdx);
        *outItem = item;
        if (!item) return;

        void* desc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(item) + DideOffsets::GameDll::FirearmDesc::ItemDescOffset);
        if (!desc) return;
        uintptr_t* dvtbl = *reinterpret_cast<uintptr_t**>(desc);
        if (!dvtbl) return;

        using FnGetInt = int(__fastcall*)(void*);
        auto fnType   = reinterpret_cast<FnGetInt>(dvtbl[DideOffsets::GameDll::FirearmDesc::vtbl_GetItemType / 8]);
        auto fnMagCap = reinterpret_cast<FnGetInt>(dvtbl[DideOffsets::GameDll::FirearmDesc::vtbl_GetMagCapacity / 8]);
        auto fnAmmo   = reinterpret_cast<FnGetInt>(dvtbl[DideOffsets::GameDll::FirearmDesc::vtbl_GetAmmoInClip / 8]);
        if (fnType)   *outType   = fnType(desc);
        if (fnMagCap) *outMagCap = fnMagCap(desc);
        if (fnAmmo)   *outAmmo   = fnAmmo(desc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outItem = nullptr;
    }
}

static int SafeReadWFCInt(void* wfc, size_t offset) {
    if (!wfc) return 0;
    __try {
        return *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(wfc) + offset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void SafeWriteWFCInt(void* wfc, size_t offset, int val) {
    if (!wfc) return;
    __try {
        *reinterpret_cast<int*>(reinterpret_cast<uint8_t*>(wfc) + offset) = val;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeWriteWFCFloat(void* wfc, size_t offset, float val) {
    if (!wfc) return;
    __try {
        *reinterpret_cast<float*>(reinterpret_cast<uint8_t*>(wfc) + offset) = val;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static bool SafeCallCanReload(void* wfc) {
    if (!wfc || !g_fnCanReload) return false;
    __try {
        return g_fnCanReload(wfc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeCallIsFirearmCheck(void* wfc) {
    if (!wfc || !g_fnIsFirearmCheck) return false;
    __try {
        return g_fnIsFirearmCheck(wfc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void SafeCallReloadAmmoXfer(void* wfc) {
    if (!wfc || !g_fnReloadAmmoXfer) return;
    __try {
        g_fnReloadAmmoXfer(wfc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeCallFromForwardUpPos(void* cam, const Vec3& negFwd, const Vec3& up, const Vec3& pos) {
    if (!cam) return;
    __try {
        uintptr_t* vtbl = *reinterpret_cast<uintptr_t**>(cam);
        if (!vtbl) return;
        using FnFFUP = void(__fastcall*)(void*, const Vec3*, const Vec3*, const Vec3*);
        auto fn = reinterpret_cast<FnFFUP>(vtbl[0x30 / 8]); // verified at gamedll+0x8f78e
        if (fn) fn(cam, &negFwd, &up, &pos);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static bool SafeReadCamWorldMtx(void* iBaseCam, Mtx34& out) {
    if (!iBaseCam) return false;
    __try {
        void* cBaseCam = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(iBaseCam) + 0x08);
        if (!cBaseCam) return false;
        out = *reinterpret_cast<const Mtx34*>(reinterpret_cast<const uint8_t*>(cBaseCam) + DideOffsets::Engine::Cam::mtxWorld34);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static Vec3 GetSafeHeadWorldPos() {
    ULONGLONG nowMs = GetTickCount64();
    ULONGLONG headMs = EngineHooks::GetLastHeadWorldUpdateMs();
    if (headMs != 0 && (nowMs - headMs) < 250ull) {
        return EngineHooks::GetLastHeadWorldPos();
    }
    return g_lastFppCamPos;
}

static bool SafeGetElementWorldMatrix(void* modelObj, int elemId, Mtx34& out) {
    if (!modelObj || elemId < 0 || !g_fnGetElemWorldMtx) return false;
    __try {
        const Mtx34* ptr = g_fnGetElemWorldMtx(modelObj, elemId);
        if (!ptr) return false;
        out = *ptr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void EnsureBoneIdsCached(void* modelObj) {
    if (!modelObj || modelObj == g_cachedBoneModel || !g_fnGetElementID) return;
    __try {
        int eyeCam = g_fnGetElementID(modelObj, "EyeCamera");
        int rhh    = g_fnGetElementID(modelObj, "Bip01 R HandHolder");
        int lhh    = g_fnGetElementID(modelObj, "Bip01 L HandHolder");
        int rh     = g_fnGetElementID(modelObj, "Bip01 R Hand");
        int lh     = g_fnGetElementID(modelObj, "Bip01 L Hand");
        int rclav  = g_fnGetElementID(modelObj, "Bip01 R Clavicle");
        int lclav  = g_fnGetElementID(modelObj, "Bip01 L Clavicle");
        int rua    = g_fnGetElementID(modelObj, "Bip01 R UpperArm");
        if (rua < 0) rua = g_fnGetElementID(modelObj, "Bip01 R Upperarm");
        int rfa    = g_fnGetElementID(modelObj, "Bip01 R Forearm");
        if (rfa < 0) rfa = g_fnGetElementID(modelObj, "Bip01 R ForeArm");
        int lua    = g_fnGetElementID(modelObj, "Bip01 L UpperArm");
        if (lua < 0) lua = g_fnGetElementID(modelObj, "Bip01 L Upperarm");
        int lfa    = g_fnGetElementID(modelObj, "Bip01 L Forearm");
        if (lfa < 0) lfa = g_fnGetElementID(modelObj, "Bip01 L ForeArm");
        int hd     = g_fnGetElementID(modelObj, "Bip01 Head");
        int hdn    = g_fnGetElementID(modelObj, "Bip01 HeadNub");
        int nk     = g_fnGetElementID(modelObj, "Bip01 Neck");

        // Reject non-player/dummy models lacking Bip01/EyeCamera bones
        if (eyeCam < 0 && rhh < 0 && hd < 0) {
            return;
        }

        g_cachedBoneModel = modelObj;
        g_playerModelObj  = modelObj;
        g_boneRHandHolder = rhh;
        g_boneLHandHolder = lhh;
        g_boneRHand       = rh;
        g_boneLHand       = lh;
        g_boneRClavicle   = rclav;
        g_boneLClavicle   = lclav;
        g_boneRUpperArm   = rua;
        g_boneRForearm    = rfa;
        g_boneLUpperArm   = lua;
        g_boneLForearm    = lfa;
        g_boneHead        = hd;
        g_boneHeadNub     = hdn;
        g_boneNeck        = nk;
        g_headHiddenOnce  = false;
        g_armIK[0] = {};
        g_armIK[1] = {};

        auto addUniqueId = [](int* arr, int& cnt, int maxCnt, int id) {
            if (id < 0 || cnt >= maxCnt) return;
            for (int i = 0; i < cnt; ++i) if (arr[i] == id) return;
            arr[cnt++] = id;
        };
        const char* sideStr[2] = { "L", "R" };
        for (int s = 0; s < 2; ++s) {
            ArmIKState& ik = g_armIK[s];
            char bname[64];
            const char* upFmts[] = {
                "Bip01 %s UpArmTwist", "Bip01 %s UpArmTwist1", "Bip01 %s UpArmTwist2",
                "Bip01 %s UpperArmTwist", "Bip01 %s UpperArmTwist1", "Bip01 %s UpperArmTwist2"
            };
            for (const char* fmt : upFmts) {
                snprintf(bname, sizeof(bname), fmt, sideStr[s]);
                addUniqueId(ik.upTwistIds, ik.upTwistCount, 8, g_fnGetElementID(modelObj, bname));
            }
            const char* faFmts[] = {
                "Bip01 %s ForeTwist", "Bip01 %s ForeTwist1", "Bip01 %s ForeTwist2", "Bip01 %s ForeTwist3",
                "Bip01 %s ForearmTwist", "Bip01 %s ForearmTwist1", "Bip01 %s ForearmTwist2", "Bip01 %s ForearmTwist3"
            };
            for (const char* fmt : faFmts) {
                snprintf(bname, sizeof(bname), fmt, sideStr[s]);
                addUniqueId(ik.foreTwistIds, ik.foreTwistCount, 8, g_fnGetElementID(modelObj, bname));
            }
            for (int f = 0; f < 5; ++f) {
                snprintf(bname, sizeof(bname), "Bip01 %s Finger%d", sideStr[s], f);
                addUniqueId(ik.fingerIds, ik.fingerCount, 32, g_fnGetElementID(modelObj, bname));
                snprintf(bname, sizeof(bname), "Bip01 %s Finger%d1", sideStr[s], f);
                addUniqueId(ik.fingerIds, ik.fingerCount, 32, g_fnGetElementID(modelObj, bname));
                snprintf(bname, sizeof(bname), "Bip01 %s Finger%d2", sideStr[s], f);
                addUniqueId(ik.fingerIds, ik.fingerCount, 32, g_fnGetElementID(modelObj, bname));
                snprintf(bname, sizeof(bname), "Bip01 %s Finger%dNub", sideStr[s], f);
                addUniqueId(ik.fingerIds, ik.fingerCount, 32, g_fnGetElementID(modelObj, bname));
            }
        }

        // Hide only Head/HeadNub (never Bip01 Neck, which shares collar/shoulder vertices)
        if (g_Config.hideHeadArmsClipping && g_fnHideElement) {
            if (g_boneHead >= 0)    g_fnHideElement(modelObj, g_boneHead);
            if (g_boneHeadNub >= 0) g_fnHideElement(modelObj, g_boneHeadNub);
            g_headHiddenOnce = true;
        }
        static bool s_loggedBones = false;
        if (!s_loggedBones) {
            s_loggedBones = true;
            LogVR("[GameplayVR] Player skeleton found (model=%p EyeCam=%d): Head=%d Neck=%d R(Clav=%d UA=%d FA=%d H=%d HH=%d tw=%d fg=%d) L(Clav=%d UA=%d FA=%d H=%d HH=%d tw=%d fg=%d)",
                  modelObj, eyeCam, g_boneHead, g_boneNeck,
                  g_boneRClavicle, g_boneRUpperArm, g_boneRForearm, g_boneRHand, g_boneRHandHolder, g_armIK[1].foreTwistCount, g_armIK[1].fingerCount,
                  g_boneLClavicle, g_boneLUpperArm, g_boneLForearm, g_boneLHand, g_boneLHandHolder, g_armIK[0].foreTwistCount, g_armIK[0].fingerCount);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_cachedBoneModel = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Compute World Poses of Hands & Gun Muzzle from Quest 3 OpenXR Tracking
// ---------------------------------------------------------------------------
static void UpdateWorldHandPoses() {
    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (!tr.valid) return;

    int domIdx = g_Config.leftHanded ? 0 : 1;
    int offIdx = g_Config.leftHanded ? 1 : 0;

    const VRControllerState& dom = tr.hands[domIdx];
    const VRControllerState& off = tr.hands[offIdx];

    Vec3 headWorld = GetSafeHeadWorldPos();
    Quat qBody = QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, g_bodyYawRad);

    Quat qPitch = QuatFromAxisAngle({ 1.0f, 0.0f, 0.0f }, g_Config.weaponPitchOffsetDeg * kDegToRad);
    Vec3 gripLocalOff = { g_Config.weaponOffsetX, g_Config.weaponOffsetY, g_Config.weaponOffsetZ };

    Vec3 aimOriginWorld = headWorld;
    Vec3 aimDirWorld    = RotateVec(qBody, { 0.0f, 0.0f, -1.0f });
    g_domAimValid       = false;

    if (dom.poseValid) {
        Quat qDomXr = QuatNormalize(QuatMul(dom.gripQuat, qPitch));
        g_domWorldQuat = QuatNormalize(QuatMul(qBody, qDomXr));
        Vec3 relHead = (dom.gripPos - tr.headPos) * g_Config.worldScale;
        g_domWorldPos = headWorld + RotateVec(qBody, relHead) + RotateVec(g_domWorldQuat, gripLocalOff);

        Vec3 relAim = (dom.aimPos - tr.headPos) * g_Config.worldScale;
        aimOriginWorld = headWorld + RotateVec(qBody, relAim);
        Quat aimWorldQ = QuatNormalize(QuatMul(qBody, dom.aimQuat));
        aimDirWorld    = Normalize(RotateVec(aimWorldQ, { 0.0f, 0.0f, -1.0f }));
        g_domAimOriginWorld = aimOriginWorld;
        g_domAimDirWorld    = aimDirWorld;
        g_domAimValid       = true;
    }

    if (off.poseValid) {
        Quat qOffXr = QuatNormalize(QuatMul(off.gripQuat, qPitch));
        g_offWorldQuat = QuatNormalize(QuatMul(qBody, qOffXr));
        Vec3 relHead = (off.gripPos - tr.headPos) * g_Config.worldScale;
        g_offWorldPos = headWorld + RotateVec(qBody, relHead);
    }

    // Two-hand stabilization when holding a firearm and off-hand grips forend
    bool prevTwoHand = g_twoHandLocked;
    g_twoHandLocked = false;
    if (g_firearmEquipped && dom.poseValid && off.poseValid && off.grip > 0.55f &&
        g_reloadStage == GameplayVR::ManualReloadStage::Idle) {
        Vec3 forendIdeal = g_domWorldPos + aimDirWorld * 0.28f;
        float distForend = Length(g_offWorldPos - forendIdeal);
        if (distForend < 0.36f) {
            g_twoHandLocked = true;
            Vec3 aimDir = Normalize(g_offWorldPos - g_domWorldPos);
            Vec3 upHint = RotateVec(g_domWorldQuat, { 0.0f, 1.0f, 0.0f });
            Mtx34 stabilized;
            ForwardUpPosToMtx34(aimDir, upHint, g_domWorldPos, stabilized);
            g_domWorldQuat   = Mtx34ToQuat(stabilized);
            g_offWorldPos    = g_domWorldPos + aimDir * 0.28f;
            g_offWorldQuat   = g_domWorldQuat;
            g_muzzleWorldDir = aimDir;
            g_muzzleWorldPos = g_domWorldPos + aimDir * 0.24f;
            if (!prevTwoHand) {
                g_OpenXR.TriggerHaptic(offIdx, 0.35f, 0.025f, 140.0f);
            }
            return;
        }
    }

    g_muzzleWorldDir = aimDirWorld;
    g_muzzleWorldPos = aimOriginWorld + aimDirWorld * 0.20f;
}

// ---------------------------------------------------------------------------
// Detours
// ---------------------------------------------------------------------------
static void ApplyGameHudVisibilityOnMainThread();

void __fastcall Hook_CameraFPPDI_Update(void* self) {
    ++g_animFrameSerial;
    g_origCameraFPPUpdate(self);

    if (!g_Config.enableVR || !g_OpenXR.IsReady()) {
        g_lastFppHeadValid = false;
        EngineHooks::SetGameplayBodyYawOverride(false, 0.0f);
        return;
    }

    Mtx34 camMtx{};
    if (!SafeReadCamWorldMtx(self, camMtx)) return;

    Vec3 camPos = Mtx34GetPos(camMtx);
    Vec3 camFwd = Mtx34GetForward(camMtx);

    static bool s_loggedCam = false;
    if (!s_loggedCam) {
        s_loggedCam = true;
        LogVR("[GameplayVR] First FPP camera pos=(%.2f, %.2f, %.2f) fwd=(%.2f, %.2f, %.2f)",
              camPos.x, camPos.y, camPos.z, camFwd.x, camFwd.y, camFwd.z);
    }

    g_lastFppCamPos = camPos;
    g_lastFppUpdateMs = GetTickCount64();

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);

    if (!g_bodyYawInited && tr.valid) {
        g_bodyYawInited = true;
        // Re-anchor HMD vertical & horizontal baseline when gameplay begins so seated/standing
        // never offsets the camera above the character's eye level.
        g_OpenXR.Recenter();
        g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    }

    // Track CPlayer's live world yaw (updated natively via mouse or sThumbRX smooth turn)
    // plus any snap-turn offset, keeping character movement, legs, and camera aligned.
    g_bodyYawRad = ExtractYawFromForward(camFwd) + g_snapTurnOffsetRad;

    GameplayVR::TickAuto();

    // Main-thread HUD visibility synchronization and fallback in case InputsManagerDI::Update was not reached directly
    ApplyGameHudVisibilityOnMainThread();
    if ((GetTickCount64() - g_lastInputsDispatchMs.load()) > 100ull) {
        if (void* mgr = SafeGetInputsManager()) {
            DispatchNativeInputsManager(mgr);
        }
    }

    // Raise character eye height slightly (default +0.08m, configurable in popup menu)
    Vec3 raisedCamPos = camPos;
    raisedCamPos.y += g_Config.eyeHeightOffsetM;

    // Record raw CPlayer eye anchor + body yaw for stereo eye synthesis BEFORE applying HMD pose
    // and wide stereo culling frustum to IBaseCamera (which 0x1802a7600 culls the scene against).
    EngineHooks::SetGameplayBodyYawOverride(true, g_bodyYawRad, raisedCamPos);

    if (g_fnCamSetClipNear) g_fnCamSetClipNear(self, 0.05f);
    if (g_fnCamSetFOV)      g_fnCamSetFOV(self, 130.0f);

    if (tr.valid) {
        Quat bodyRot    = QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, g_bodyYawRad);
        Vec3 headPos    = raisedCamPos + RotateVec(bodyRot, tr.headPos * g_Config.worldScale);
        Quat headQuat   = QuatNormalize(QuatMul(bodyRot, tr.headQuat));
        Vec3 headNegFwd = RotateVec(headQuat, { 0.0f, 0.0f, 1.0f });
        Vec3 headUp     = RotateVec(headQuat, { 0.0f, 1.0f, 0.0f });
        SafeCallFromForwardUpPos(self, headNegFwd, headUp, headPos);

        g_lastFppHeadWorldPos = headPos;
        g_lastFppHeadWorldFwd = Normalize(RotateVec(headQuat, { 0.0f, 0.0f, -1.0f }));
        g_lastFppHeadValid    = true;
    } else {
        float sy = std::sin(g_bodyYawRad);
        float cy = std::cos(g_bodyYawRad);
        Vec3 flatNegFwd = { sy, 0.0f, cy };
        Vec3 flatUp     = { 0.0f, 1.0f, 0.0f };
        SafeCallFromForwardUpPos(self, flatNegFwd, flatUp, raisedCamPos);

        g_lastFppHeadWorldPos = raisedCamPos;
        g_lastFppHeadWorldFwd = { -sy, 0.0f, -cy };
        g_lastFppHeadValid    = true;
    }
}

Vec3* __fastcall Hook_PlayerDI_GetLookDir(void* player, Vec3* outDir) {
    // STRICTLY scoped to trigger gaze and weapon aim: never intercept physics/movement/climb/spawn callers!
    if ((g_vrGazeScopeDepth > 0 || g_vrWeaponAimScopeDepth > 0) &&
        g_Config.enableVR && g_OpenXR.IsReady() && g_lastFppHeadValid &&
        GameplayVR::IsInFppGameplay() && outDir != nullptr) {
        void* local = SafeGetLocalPlayer();
        if (local && player == local) {
            if (g_vrGazeScopeDepth > 0 && g_vrTriggerDirOverrideActive) {
                *outDir = g_vrTriggerDirOverride;
                return outDir;
            }
            if (g_vrWeaponAimScopeDepth > 0 && g_Config.motionControlsEnabled && !g_Config.useXboxGamepad) {
                *outDir = g_muzzleWorldDir;
                return outDir;
            }
            if (g_vrGazeScopeDepth > 0) {
                *outDir = g_lastFppHeadWorldFwd;
                static bool s_loggedVRGaze = false;
                if (!s_loggedVRGaze) {
                    s_loggedVRGaze = true;
                    LogVR("[GameplayVR] VR HMD gaze active for interactive items: eye=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f)",
                          g_lastFppHeadWorldPos.x, g_lastFppHeadWorldPos.y, g_lastFppHeadWorldPos.z,
                          g_lastFppHeadWorldFwd.x, g_lastFppHeadWorldFwd.y, g_lastFppHeadWorldFwd.z);
                }
                return outDir;
            }
        }
    }
    return g_origPlayerGetLookDir(player, outDir);
}

Vec3* __fastcall Hook_PlayerDI_GetEyePos(void* player, Vec3* outPos) {
    // STRICTLY scoped to trigger gaze and weapon aim: never intercept physics/movement/climb/spawn callers!
    if ((g_vrGazeScopeDepth > 0 || g_vrWeaponAimScopeDepth > 0) &&
        g_Config.enableVR && g_OpenXR.IsReady() &&
        g_lastFppHeadValid && GameplayVR::IsInFppGameplay() && outPos != nullptr) {
        void* local = SafeGetLocalPlayer();
        if (local && player == local) {
            Vec3 nativeEye{};
            g_origPlayerGetEyePos(player, &nativeEye);
            Vec3 desired = (g_vrGazeScopeDepth > 0 && g_vrTriggerEyeOverrideActive)
                ? g_vrTriggerEyeOverride
                : g_lastFppHeadWorldPos;
            // Guard against stale head position across respawns or teleports
            if (Length(desired - nativeEye) <= 1.25f) {
                *outPos = desired;
                return outPos;
            }
            *outPos = nativeEye;
            return outPos;
        }
    }
    return g_origPlayerGetEyePos(player, outPos);
}

static bool SafeHasAnyActivePlayerTrigger(void* player) {
    if (!player) return false;
    __try {
        // Verified at gamedll+0x683726 & 0x6839d0: PlayerDI+0x1988 holds 8 trigger slots of 0x30 bytes each
        const uint8_t* slots = reinterpret_cast<const uint8_t*>(player) + 0x1988;
        for (int i = 0; i < 8; ++i) {
            void* trig = *reinterpret_cast<void* const*>(slots + i * 0x30);
            if (trig != nullptr) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

static bool SafeReadHudElemTriggerWorldPos(void* elem, void* iBaseCam, Vec3& outTrigPos, Vec3& outCamPos) {
    if (!elem || !iBaseCam) return false;
    __try {
        const uint8_t* camBytes = reinterpret_cast<const uint8_t*>(iBaseCam);
        const Mtx34* camWorld = reinterpret_cast<const Mtx34*>(camBytes + DideOffsets::Engine::Cam::mtxWorld34);
        outCamPos = Mtx34GetPos(*camWorld);

        const uint8_t* eb = reinterpret_cast<const uint8_t*>(elem);
        if (*reinterpret_cast<void* const*>(eb + 0x68) == nullptr) return false;
        void* trigObj = *reinterpret_cast<void* const*>(eb + 0x70);
        if (!trigObj) return false;
        uintptr_t* vtbl = *reinterpret_cast<uintptr_t**>(trigObj);
        if (!vtbl) return false;
        using FnGetTrigPos = Vec3*(__fastcall*)(void*, Vec3*);
        auto fnPos = reinterpret_cast<FnGetTrigPos>(vtbl[0x338 / 8]); // verified at gamedll+0x1add75
        if (!fnPos) return false;
        Vec3 pos{};
        fnPos(trigObj, &pos);
        outTrigPos = pos;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall Hook_PlayerDI_UpdateActiveTriggers(void* player) {
    ScopedVRGaze scope;
    void* local = SafeGetLocalPlayer();
    if (!g_Config.enableVR || !g_OpenXR.IsReady() || !g_lastFppHeadValid ||
        !GameplayVR::IsInFppGameplay() || !local || player != local) {
        g_origUpdateActiveTriggers(player);
        return;
    }

    // Pass 1: HMD Gaze (remove extra VR eyeHeightOffsetM when looking downward so floor switches/hatches stay in reach)
    Vec3 baseEye = g_lastFppHeadWorldPos;
    if (g_lastFppHeadWorldFwd.y < -0.12f) {
        float downFactor = std::min(1.0f, (-g_lastFppHeadWorldFwd.y - 0.12f) / 0.50f);
        baseEye.y -= (std::max(0.0f, g_Config.eyeHeightOffsetM) + 0.22f * downFactor);
    }
    g_vrTriggerEyeOverride = baseEye;
    g_vrTriggerDirOverride = g_lastFppHeadWorldFwd;
    g_vrTriggerEyeOverrideActive = true;
    g_vrTriggerDirOverrideActive = true;
    g_origUpdateActiveTriggers(player);
    g_vrTriggerEyeOverrideActive = false;
    g_vrTriggerDirOverrideActive = false;

    // Pass 2: If HMD center missed, let the Quest 3 controller laser ray detect scenery triggers (e.g. lift shaft hatch)
    if (!SafeHasAnyActivePlayerTrigger(player) &&
        g_Config.motionControlsEnabled && !g_Config.useXboxGamepad && g_domAimValid) {
        Vec3 laserEye = g_lastFppHeadWorldPos + (g_domAimOriginWorld - g_lastFppHeadWorldPos) * 0.35f;
        if (g_domAimDirWorld.y < -0.15f) {
            laserEye.y -= 0.18f;
        }
        Vec3 laserTarget = g_domAimOriginWorld + g_domAimDirWorld * 1.65f;
        Vec3 laserDir = Normalize(laserTarget - laserEye);
        if (Dot(laserDir, g_lastFppHeadWorldFwd) > 0.30f) {
            g_vrTriggerEyeOverride = laserEye;
            g_vrTriggerDirOverride = laserDir;
            g_vrTriggerEyeOverrideActive = true;
            g_vrTriggerDirOverrideActive = true;
            g_origUpdateActiveTriggers(player);
            g_vrTriggerEyeOverrideActive = false;
            g_vrTriggerDirOverrideActive = false;
        }
    }

    // Pass 3: Downward floor-hatch comfort assist when looking down in VR headset
    if (!SafeHasAnyActivePlayerTrigger(player) && g_lastFppHeadWorldFwd.y < -0.20f) {
        Vec3 downEye = baseEye;
        downEye.y -= 0.12f;
        Vec3 downDir = Normalize({ g_lastFppHeadWorldFwd.x, g_lastFppHeadWorldFwd.y - 0.34f, g_lastFppHeadWorldFwd.z });
        g_vrTriggerEyeOverride = downEye;
        g_vrTriggerDirOverride = downDir;
        g_vrTriggerEyeOverrideActive = true;
        g_vrTriggerDirOverrideActive = true;
        g_origUpdateActiveTriggers(player);
        g_vrTriggerEyeOverrideActive = false;
        g_vrTriggerDirOverrideActive = false;
    }
}

float __fastcall Hook_PlayerDI_ScoreTriggerVis(void* player, void* target) {
    ScopedVRGaze scope;
    float score = g_origScoreTriggerVis(player, target);
    if (score <= 0.0f && g_Config.enableVR && g_OpenXR.IsReady() && g_lastFppHeadValid &&
        GameplayVR::IsInFppGameplay() && g_Config.motionControlsEnabled && !g_Config.useXboxGamepad && g_domAimValid) {
        void* local = SafeGetLocalPlayer();
        if (local && player == local) {
            Vec3 laserEye = g_lastFppHeadWorldPos + (g_domAimOriginWorld - g_lastFppHeadWorldPos) * 0.35f;
            if (g_domAimDirWorld.y < -0.15f) laserEye.y -= 0.18f;
            Vec3 laserDir = Normalize((g_domAimOriginWorld + g_domAimDirWorld * 1.65f) - laserEye);
            g_vrTriggerEyeOverride = laserEye;
            g_vrTriggerDirOverride = laserDir;
            g_vrTriggerEyeOverrideActive = true;
            g_vrTriggerDirOverrideActive = true;
            score = g_origScoreTriggerVis(player, target);
            g_vrTriggerEyeOverrideActive = false;
            g_vrTriggerDirOverrideActive = false;
        }
    }
    return score;
}

void __fastcall Hook_HudTriggerElem_UpdatePos(void* elem, void* iBaseCam) {
    ScopedVRGaze scope;
    // Native HudTriggerElem::UpdatePos (gamedll+0x1adfb2) hides active prompts whenever dot(toTrig, lookDir) <= 0.98 (11.4 deg),
    // which hides floor hatch prompts when looking comfortably down with eyes or aiming with controller laser in VR.
    if (g_Config.enableVR && g_OpenXR.IsReady() && g_lastFppHeadValid && GameplayVR::IsInFppGameplay()) {
        Vec3 trigPos{}, camPos{};
        if (SafeReadHudElemTriggerWorldPos(elem, iBaseCam, trigPos, camPos)) {
            Vec3 diff = trigPos - camPos;
            if (LengthSq(diff) > 1e-4f) {
                Vec3 dirToTrig = Normalize(diff);
                bool inView = (Dot(dirToTrig, g_lastFppHeadWorldFwd) > 0.30f) ||
                              (g_domAimValid && Dot(dirToTrig, g_domAimDirWorld) > 0.55f);
                if (inView) {
                    g_vrTriggerDirOverride = dirToTrig;
                    g_vrTriggerDirOverrideActive = true;
                    g_origHudTriggerElemUpdatePos(elem, iBaseCam);
                    g_vrTriggerDirOverrideActive = false;
                    return;
                }
            }
        }
    }
    g_origHudTriggerElemUpdatePos(elem, iBaseCam);
}

void* __fastcall Hook_HudTriggers_SortCapVisible(void* a1, void* a2, void* a3, void* a4) {
    ScopedVRGaze scope;
    return g_origHudTriggersSortCap(a1, a2, a3, a4);
}

void __fastcall Hook_PlayerDI_PostTriggerUpdate(void* player) {
    ScopedVRGaze scope;
    g_origPostTriggerUpdate(player);
}

void __fastcall Hook_TriggerController_Update(void* ctrl, float dt) {
    ScopedVRGaze scope;
    g_origTriggerCtrlUpdate(ctrl, dt);
}

void __fastcall Hook_TriggerController_Start(void* ctrl) {
    ScopedVRGaze scope;
    static int s_trigStartLogs = 0;
    if (s_trigStartLogs < 10) {
        ++s_trigStartLogs;
        LogVR("[GameplayVR] TriggerController::Start fired (ctrl=%p)", ctrl);
    }
    g_origTriggerCtrlStart(ctrl);
}

static void RecordHudGroup(void* hudGroup) {
    if (!hudGroup) return;
    for (int i = 0; i < g_hudGroupCount; ++i) {
        if (g_hudGroups[i] == hudGroup) return;
    }
    if (g_hudGroupCount < 8) {
        g_hudGroups[g_hudGroupCount++] = hudGroup;
    }
}

static void SafeCallHudShowHide(FnHudShowHide fn, void* obj, bool instant) {
    if (!fn || !obj) return;
    __try {
        fn(obj, instant);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void ApplyGameHudVisibilityOnMainThread() {
    if (g_Config.showGameHud == g_lastAppliedHudVis) return;
    if (!g_pHudScreen && g_hudGroupCount == 0) return;

    g_inModHudApply = true;
    g_lastAppliedHudVis = g_Config.showGameHud;
    if (g_Config.showGameHud) {
        SafeCallHudShowHide(g_origHudScreenShowHud, g_pHudScreen, true);
        for (int i = 0; i < g_hudGroupCount; ++i) {
            SafeCallHudShowHide(g_origHudGroupShowHud, g_hudGroups[i], true);
        }
    } else {
        SafeCallHudShowHide(g_origHudScreenHideHud, g_pHudScreen, true);
        for (int i = 0; i < g_hudGroupCount; ++i) {
            SafeCallHudShowHide(g_origHudGroupHideHud, g_hudGroups[i], true);
        }
    }
    g_inModHudApply = false;
    LogVR("[GameplayVR] Applied Game HUD visibility -> %s (screen=%p groups=%d)",
          g_Config.showGameHud ? "SHOW" : "HIDE", g_pHudScreen, g_hudGroupCount);
}

void __fastcall Hook_HudScreen_ShowHud(void* hud, bool instant) {
    g_pHudScreen = hud;
    if (!g_inModHudApply && !g_Config.showGameHud) {
        g_lastAppliedHudVis = false;
        g_origHudScreenHideHud(hud, true);
        return;
    }
    g_origHudScreenShowHud(hud, instant);
}

void __fastcall Hook_HudScreen_HideHud(void* hud, bool instant) {
    g_pHudScreen = hud;
    g_origHudScreenHideHud(hud, instant);
}

void __fastcall Hook_HudGroup_ShowHud(void* hudGroup, bool instant) {
    RecordHudGroup(hudGroup);
    if (!g_inModHudApply && !g_Config.showGameHud) {
        g_lastAppliedHudVis = false;
        g_origHudGroupHideHud(hudGroup, true);
        return;
    }
    g_origHudGroupShowHud(hudGroup, instant);
}

void __fastcall Hook_HudGroup_HideHud(void* hudGroup, bool instant) {
    RecordHudGroup(hudGroup);
    g_origHudGroupHideHud(hudGroup, instant);
}

void __fastcall Hook_WeaponFire_UpdateReloadTimer(void* wfc) {
    if (wfc) {
        void* owner = SafeReadOwnerPlayer(wfc);
        if (owner) {
            g_localWFC = wfc;
            g_localPlayer = owner;
            void* m = SafeGetPlayerModelObj(owner);
            if (m) EnsureBoneIdsCached(m);

            g_firearmEquipped = SafeCallIsFirearmCheck(wfc);
            if (g_firearmEquipped) {
                g_lastFirearmUpdateMs = GetTickCount64();
            }
            void* heldItem = nullptr;
            int itemType = -1, magCap = -1, ammo = -1;
            int handIdx = SafeReadWFCInt(wfc, DideOffsets::GameDll::WFC::iHandIndex);
            SafeQueryHeldFirearm(owner, handIdx, &heldItem, &itemType, &magCap, &ammo);
            if (heldItem != g_lastHeldItem) {
                g_lastHeldItem = heldItem;
                g_reloadStage = GameplayVR::ManualReloadStage::Idle;
                g_rackAnchorValid = false;
            }
            g_magCapacity = magCap;
            g_ammoInClip  = ammo;
        }
    }

    // Suppress flatscreen reload lockup when VR Manual Reload is enabled
    if (wfc == g_localWFC && g_Config.enableVR && g_OpenXR.IsReady() &&
        g_Config.manualReloadEnabled && g_firearmEquipped && !g_allowNativeReloadXfer.load()) {
        int relState = SafeReadWFCInt(wfc, DideOffsets::GameDll::WFC::eReloadState);
        if (relState != 0) {
            SafeWriteWFCInt(wfc, DideOffsets::GameDll::WFC::eReloadState, 0);
            SafeWriteWFCFloat(wfc, DideOffsets::GameDll::WFC::fReloadDuration, 0.0f);
        }
    }

    g_origUpdateReloadTimer(wfc);
}

void __fastcall Hook_WeaponFire_StartReload(void* wfc) {
    if (wfc == g_localWFC && g_Config.enableVR && g_OpenXR.IsReady() &&
        g_Config.manualReloadEnabled && g_firearmEquipped && !g_allowNativeReloadXfer.load()) {
        // Intercept automatic/button-triggered flatscreen reload -> eject magazine into manual reload
        if (g_reloadStage == GameplayVR::ManualReloadStage::Idle && SafeCallCanReload(wfc)) {
            g_reloadStage = GameplayVR::ManualReloadStage::MagEjected;
            int domIdx = g_Config.leftHanded ? 0 : 1;
            g_OpenXR.TriggerHaptic(domIdx, 0.55f, 0.04f, 120.0f);
        }
        return; // Do NOT run native reload animation
    }
    g_origStartReload(wfc);
}

void __fastcall Hook_WeaponFire_TryFire(void* wfc) {
    if (wfc == g_localWFC && g_Config.enableVR && g_OpenXR.IsReady() &&
        g_Config.manualReloadEnabled && g_firearmEquipped) {
        if (g_reloadStage != GameplayVR::ManualReloadStage::Idle) {
            return; // Chamber not ready / mag ejected
        }
        // Check if clip empty without auto-starting flatscreen reload
        if (g_ammoInClip == 0) {
            return;
        }
    }
    g_origTryFire(wfc);
}

char __fastcall Hook_WeaponFire_Fire(void* wfc, bool unk) {
    bool isLocal = (wfc == g_localWFC && g_Config.enableVR && g_OpenXR.IsReady());
    if (isLocal && g_Config.manualReloadEnabled && g_firearmEquipped &&
        g_reloadStage != GameplayVR::ManualReloadStage::Idle) {
        int domIdx = g_Config.leftHanded ? 0 : 1;
        g_OpenXR.TriggerHaptic(domIdx, 0.25f, 0.02f, 90.0f);
        return 0;
    }

    if (isLocal) {
        UpdateWorldHandPoses();
        g_isLocalPlayerFiring = true;
    }

    char fired = g_origFire(wfc, unk);
    g_isLocalPlayerFiring = false;

    if (isLocal && fired != 0) {
        int domIdx = g_Config.leftHanded ? 0 : 1;
        int offIdx = g_Config.leftHanded ? 1 : 0;
        g_OpenXR.TriggerHaptic(domIdx, 0.88f, 0.055f, 190.0f);
        if (g_twoHandLocked) {
            g_OpenXR.TriggerHaptic(offIdx, 0.45f, 0.040f, 150.0f);
        }
    }
    return fired;
}

void __fastcall Hook_BulletSpawn(void* traceOrBullet, void* shooter, float* startPos, float* endPos, float* dir, float arg6, float arg7) {
    if (g_isLocalPlayerFiring && g_Config.enableVR && g_OpenXR.IsReady() && startPos && endPos && dir) {
        Vec3 origDelta = { endPos[0] - startPos[0], endPos[1] - startPos[1], endPos[2] - startPos[2] };
        float range = Length(origDelta);
        if (range < 1.0f || range > 5000.0f) range = 150.0f;

        startPos[0] = g_muzzleWorldPos.x;
        startPos[1] = g_muzzleWorldPos.y;
        startPos[2] = g_muzzleWorldPos.z;

        dir[0] = g_muzzleWorldDir.x;
        dir[1] = g_muzzleWorldDir.y;
        dir[2] = g_muzzleWorldDir.z;

        endPos[0] = g_muzzleWorldPos.x + g_muzzleWorldDir.x * range;
        endPos[1] = g_muzzleWorldPos.y + g_muzzleWorldDir.y * range;
        endPos[2] = g_muzzleWorldPos.z + g_muzzleWorldDir.z * range;
    }
    g_origBulletSpawn(traceOrBullet, shooter, startPos, endPos, dir, arg6, arg7);
}

void __fastcall Hook_Melee_Update(void* melee, float dt) {
    bool useMotionAim = false;
    if (melee) {
        void* owner = SafeReadOwnerPlayer(melee);
        if (owner) {
            g_localPlayer = owner;
            // Melee controller active -> clear stale firearm flag if player switched from firearm to melee/fists
            if ((GetTickCount64() - g_lastFirearmUpdateMs) > 120ull) {
                g_firearmEquipped = false;
            }
            void* m = SafeGetPlayerModelObj(owner);
            if (m) EnsureBoneIdsCached(m);
            if (g_Config.enableVR && g_OpenXR.IsReady() && g_Config.motionControlsEnabled &&
                !g_Config.useXboxGamepad && GameplayVR::IsInFppGameplay()) {
                VRFrameTracking tr{};
                g_OpenXR.GetTrackingSnapshot(tr, nullptr);
                int domIdx = g_Config.leftHanded ? 0 : 1;
                if (tr.valid && tr.hands[domIdx].poseValid) {
                    UpdateWorldHandPoses();
                    useMotionAim = true;
                }
            }
        }
    }
    if (useMotionAim) {
        ScopedVRWeaponAim scope;
        g_origMeleeUpdate(melee, dt);
        return;
    }
    g_origMeleeUpdate(melee, dt);
}

// ---------------------------------------------------------------------------
// Direct Quest 3 Locomotion & Action Hooks (MoveController::GetMoveInput + InputsManagerDI::GetActionValue)
// ---------------------------------------------------------------------------
static float ApplyVRDeadzone(float val, float dz) {
    float a = std::fabs(val);
    if (a <= dz) return 0.0f;
    float norm = (a - dz) / (1.0f - dz);
    if (norm > 1.0f) norm = 1.0f;
    return (val >= 0.0f) ? norm : -norm;
}

void __fastcall Hook_InputsMgr_Update(void* inputsMgr) {
    ApplyGameHudVisibilityOnMainThread();
    if (inputsMgr && g_Config.enableVR && g_OpenXR.IsReady()) {
        DispatchNativeInputsManager(inputsMgr);
    }
    g_origInputsMgrUpdate(inputsMgr);
}

float __fastcall Hook_InputsMgr_GetActionValue(void* inputsMgr, int actionId) {
    float baseVal = g_origGetActionVal ? g_origGetActionVal(inputsMgr, actionId) : 0.0f;
    if (!g_Config.enableVR || !g_OpenXR.IsReady()) return baseVal;
    if (g_vrMenuOpen || g_menuReleaseGuard) return 0.0f; // Pause gameplay inputs while VR config menu is open
    if (g_Config.useXboxGamepad) return baseVal;

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (!tr.valid) return baseVal;

    int domIdx = g_Config.leftHanded ? 0 : 1;
    int offIdx = g_Config.leftHanded ? 1 : 0;
    const VRControllerState& dom = tr.hands[domIdx];
    const VRControllerState& off = tr.hands[offIdx];
    float dz = g_Config.thumbstickDeadzone;
    float lx = ApplyVRDeadzone(off.thumbX, dz);
    float ly = ApplyVRDeadzone(off.thumbY, dz);
    float rx = ApplyVRDeadzone(dom.thumbX, dz);
    float ry = ApplyVRDeadzone(dom.thumbY, dz);

    float vrVal = 0.0f;
    switch (actionId) {
        case 4: // MoveForward
            if (ly > 0.0f) vrVal = ly;
            break;
        case 5: // MoveBackward
            if (ly < 0.0f) vrVal = -ly;
            break;
        case 6: // MoveLeft (Chrome Engine: MoveController negates X, so swap 6 & 7!)
            if (lx > 0.0f) vrVal = lx;
            break;
        case 7: // MoveRight
            if (lx < 0.0f) vrVal = -lx;
            break;
        case 9:   // _ACTION_FIRE_LHAND_WEAPON
        case 68:  // _ACTION_ATTACK
        case 159: // _ACTION_ATTACK_TRIGGER_R
        case 161: // _ACTION_FIRE_WEAPON
        case 170: // _ACTION_MELEE_ATTACK
        {
            float atk = GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAttack);
            if (atk > 0.35f) vrVal = atk;
            if (g_swingPulseTimer > 0.0f) vrVal = 1.0f;
            break;
        }
        case 10:  // _ACTION_FIRE_RHAND_WEAPON
        case 18:  // _ACTION_WEAPON_THROW
        case 61:  // _ACTION_COMBAT_MODE
        case 139: // _ACTION_WEAPON_ZOOM
        case 160: // _ACTION_ATTACK_TRIGGER_L
        {
            if (g_reloadStage != GameplayVR::ManualReloadStage::MagInserted) {
                float aim = GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAim);
                if (aim > 0.35f) vrVal = aim;
            }
            break;
        }
        case 11:  // _ACTION_JUMP
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnJump)) vrVal = 1.0f;
            break;
        case 15:  // _ACTION_DUCK
            if ((GameplayVR::IsVRButtonPressed(tr, g_Config.btnCrouch) && !(g_Config.manualReloadEnabled && g_firearmEquipped)) ||
                g_physicalCrouchActive.load()) {
                vrVal = 1.0f;
            }
            break;
        case 17:  // _ACTION_SPRINT
        case 150: // _ACTION_RAM
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnSprint)) vrVal = 1.0f;
            break;
        case 20:  // _ACTION_EXECUTE_TRIGGER (Interact F)
        case 129: // _ACTION_EXIT_BREAKINGDOOR
        case 152: // _ACTION_VEHICLE_LEAVE
        case 162: // _ACTION_LEAVE_STATIONARY_CANNON
        case 184: // _ACTION_SWAP_TRIGGER
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnInteractF)) vrVal = 1.0f;
            break;
        case 29:  // _ACTION_KICK
        case 147: // _ACTION_STOMP
        case 167: // _ACTION_KICK (alt)
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnKick) &&
                !g_twoHandLocked && (g_reloadStage == GameplayVR::ManualReloadStage::Idle)) {
                vrVal = 1.0f;
            }
            break;
        case 60:  // _ACTION_QUICK_INVENTORY (Weapon Wheel)
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnWeaponWheel)) vrVal = 1.0f;
            break;
        case 143: // _ACTION_TOGGLE_FLASHLIGHT
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnFlashlight)) vrVal = 1.0f;
            break;
        case 19:  // _ACTION_SWITCH_WEAPONS
        case 31:  // _ACTION_WEAPON_NEXT
        case 64:  // _ACTION_NEXT_ITEM
            if (g_nativeBtnState.nextWeaponPulseFrames > 0) vrVal = 1.0f;
            break;
        case 71:  // _ACTION_HEAL
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnHeal)) vrVal = 1.0f;
            break;
        case 154: // _ACTION_FURY_MODE
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnFury)) vrVal = 1.0f;
            break;
        case 21:  // _ACTION_RELOAD
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnReload)) vrVal = 1.0f;
            break;
        case 62:  // _ACTION_DROP_ITEM
        case 135: // _ACTION_DROP_CARRYING_ITEM
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnDropItem)) vrVal = 1.0f;
            break;
        case 70:  // _ACTION_INVENTORY
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnInventory)) vrVal = 1.0f;
            break;
        case 8:   // _ACTION_MAP
            if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnMap)) vrVal = 1.0f;
            break;
        case 50:  // LookPitchUp (0x32)
            if (!g_Config.snapTurn && ry > 0.0f) vrVal = ry;
            break;
        case 51:  // LookPitchDown (0x33)
            if (!g_Config.snapTurn && ry < 0.0f) vrVal = -ry;
            break;
        case 52:  // LookLeft (0x34)
            if (!g_Config.snapTurn && rx < 0.0f) vrVal = -rx;
            break;
        case 53:  // LookRight (0x35)
            if (!g_Config.snapTurn && rx > 0.0f) vrVal = rx;
            break;
        default:
            break;
    }
    return (vrVal > baseVal) ? vrVal : baseVal;
}

float* __fastcall Hook_LookController_GetLookInput(void* lookCtrl, float* outLook2f) {
    float* res = g_origGetLookInput(lookCtrl, outLook2f);
    if (!outLook2f || !g_Config.enableVR || !g_OpenXR.IsReady()) return res;
    if (g_vrMenuOpen) {
        outLook2f[0] = 0.0f;
        outLook2f[1] = 0.0f;
        return res;
    }
    if (g_Config.useXboxGamepad || g_Config.snapTurn) return res;

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (tr.valid) {
        int domIdx = g_Config.leftHanded ? 0 : 1;
        const VRControllerState& dom = tr.hands[domIdx];
        float dz = g_Config.thumbstickDeadzone;
        float rx = ApplyVRDeadzone(dom.thumbX, dz);
        float ry = ApplyVRDeadzone(dom.thumbY, dz);
        float speedScale = g_Config.smoothTurnSpeedDegSec / 110.0f;
        if (std::fabs(rx) > 0.001f) {
            outLook2f[0] = rx * speedScale;
        }
        if (std::fabs(ry) > 0.001f && std::fabs(outLook2f[1]) < 0.001f) {
            outLook2f[1] = ry * 0.5f;
        }
    }
    return res;
}

Vec3* __fastcall Hook_MoveController_GetMoveInput(void* moveCtrl, Vec3* outMove) {
    Vec3* res = g_origGetMoveInput(moveCtrl, outMove);
    if (!outMove || !g_Config.enableVR || !g_OpenXR.IsReady()) return res;
    if (g_vrMenuOpen) {
        outMove->x = 0.0f;
        outMove->y = 0.0f;
        outMove->z = 0.0f;
        return res;
    }
    if (g_Config.useXboxGamepad) return res;

    if (moveCtrl) {
        void* owner = SafeReadOwnerPlayer(moveCtrl);
        if (owner) {
            g_localPlayer = owner;
        }
    }

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (tr.valid) {
        int offIdx = g_Config.leftHanded ? 1 : 0;
        const VRControllerState& off = tr.hands[offIdx];
        float dz = g_Config.thumbstickDeadzone;
        float lx = ApplyVRDeadzone(off.thumbX, dz);
        float ly = ApplyVRDeadzone(off.thumbY, dz);

        if (std::fabs(lx) > 0.001f || std::fabs(ly) > 0.001f) {
            // In Dead Island Chrome Engine 6, MoveController's local X axis is +Left / -Right!
            // Negate thumbstick X so pushing Left (-lx) sets outMove->x > 0 (moves character Left)
            // and pushing Right (+lx) sets outMove->x < 0 (moves character Right).
            float moveX = -lx;
            float moveZ =  ly;
            if (g_Config.snapTurn && std::fabs(g_snapTurnOffsetRad) > 0.001f) {
                float c = std::cos(g_snapTurnOffsetRad);
                float s = std::sin(g_snapTurnOffsetRad);
                float rotX = moveX * c + moveZ * s;
                float rotZ = -moveX * s + moveZ * c;
                moveX = rotX;
                moveZ = rotZ;
            }
            if (std::fabs(moveX) > std::fabs(outMove->x)) outMove->x = moveX;
            if (std::fabs(moveZ) > std::fabs(outMove->z)) outMove->z = moveZ;
            float lenSq = outMove->x * outMove->x + outMove->z * outMove->z;
            if (lenSq > 1.0f) {
                float invLen = 1.0f / std::sqrt(lenSq);
                outMove->x *= invLen;
                outMove->z *= invLen;
            }
            static ULONGLONG s_lastMoveLogMs = 0;
            ULONGLONG nowMs = GetTickCount64();
            if (nowMs - s_lastMoveLogMs > 1000) {
                s_lastMoveLogMs = nowMs;
                LogVR("[GameplayVR] MoveController::GetMoveInput VR stick=(%.2f, %.2f) -> outMove=(%.2f, %.2f, %.2f)",
                      off.thumbX, off.thumbY, outMove->x, outMove->y, outMove->z);
            }
        }
    }
    return res;
}

static Vec3 ComputeStabilizedPoleStep(const Vec3& desiredPoleIn, const Vec3& axisDir,
                                      bool& hasLastPole, Vec3& lastPoleWorld, float maxDeltaDeg) {
    // Ported from DI2 UEVR ik.lua (alignBoneAxisToDirCSEnhanced):
    // poleProjMinLen = 0.30, hemisphere lock, and maxTwistDeltaDeg = 12 deg/frame.
    Vec3 p = ProjectOnPlane(desiredPoleIn, axisDir);
    float len = Length(p);
    if (len < 0.30f) {
        if (hasLastPole) {
            Vec3 fallback = ProjectOnPlane(lastPoleWorld, axisDir);
            if (LengthSq(fallback) > 1e-5f) {
                p = Normalize(fallback);
            } else {
                Vec3 ortho = (std::fabs(axisDir.y) < 0.8f) ? Vec3{ 0.0f, -1.0f, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
                p = Normalize(ProjectOnPlane(ortho, axisDir));
            }
        } else if (len > 1e-4f) {
            p = p * (1.0f / len);
        } else {
            Vec3 ortho = (std::fabs(axisDir.y) < 0.8f) ? Vec3{ 0.0f, -1.0f, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
            p = Normalize(ProjectOnPlane(ortho, axisDir));
        }
    } else {
        p = p * (1.0f / len);
    }

    if (hasLastPole) {
        if (Dot(p, lastPoleWorld) < 0.0f) {
            p = p * -1.0f;
        }
        Vec3 prevProj = ProjectOnPlane(lastPoleWorld, axisDir);
        if (LengthSq(prevProj) > 1e-5f) {
            prevProj = Normalize(prevProj);
            float stepRad = SignedAngleAroundAxis(prevProj, p, axisDir);
            float maxRad  = maxDeltaDeg * kDegToRad;
            if (stepRad >  maxRad) stepRad =  maxRad;
            if (stepRad < -maxRad) stepRad = -maxRad;
            p = Normalize(RotateVec(QuatFromAxisAngle(axisDir, stepRad), prevProj));
        }
    }

    lastPoleWorld = p;
    hasLastPole   = true;
    return p;
}

static void TryCalibrateArmRestPose(int armIdx, const Quat& qBody) {
    ArmIKState& ik = g_armIK[armIdx];
    if (ik.hasRestBoneAxes) return;
    if (!ik.hasAnimUpper || !ik.hasAnimFore || !ik.hasAnimHand) return;

    // Only calibrate during live player-controlled FPP idle gameplay (never during cutscenes or scripted animations)
    if (!g_playerInputEnabled.load() || g_swingPulseTimer > 0.0f ||
        g_combatAnimReleaseTimer > 0.0f || g_reloadStage != GameplayVR::ManualReloadStage::Idle) {
        ik.warmupFrames = 0;
        return;
    }

    Vec3 shoulderPos  = Mtx34GetPos(ik.animUpper);
    Vec3 animElbowPos = Mtx34GetPos(ik.animFore);
    Vec3 animWristPos = Mtx34GetPos(ik.animHand);

    float d1 = Length(animElbowPos - shoulderPos);
    float d2 = Length(animWristPos - animElbowPos);
    if (d1 < 0.14f || d1 > 0.58f || d2 < 0.14f || d2 > 0.58f) {
        return;
    }

    Quat qBodyInv = QuatConjugate(qBody);
    Quat qHandAnim = Mtx34ToQuat(ik.animHand);
    Vec3 handAxisWorld = Normalize(RotateVec(qHandAnim, { 1.0f, 0.0f, 0.0f }));
    Vec3 handAxisBody  = RotateVec(qBodyInv, handAxisWorld);
    // Verify hand is in a normal forward/ready FPP posture (-Z is forward in body space)
    if (handAxisBody.z > 0.35f) {
        return;
    }

    if (ik.warmupFrames < 8) {
        ++ik.warmupFrames;
        return;
    }

    ik.upperLen = d1;
    ik.foreLen  = d2;
    Quat qUpper0 = Mtx34ToQuat(ik.animUpper);
    Quat qFore0  = Mtx34ToQuat(ik.animFore);
    Vec3 upperAxisWorld0 = Normalize(animElbowPos - shoulderPos);
    Vec3 foreAxisWorld0  = Normalize(animWristPos - animElbowPos);
    ik.localUpperAxis = Normalize(RotateVec(QuatConjugate(qUpper0), upperAxisWorld0));
    ik.localForeAxis  = Normalize(RotateVec(QuatConjugate(qFore0),  foreAxisWorld0));
    ik.qHandBaseInBody = QuatNormalize(QuatMul(qBodyInv, qHandAnim));

    // Calibrate perpendicular pole and twist reference axes in bone-local space (DI2 UEVR ik.lua)
    float sideSign = (armIdx == 1) ? 1.0f : -1.0f;
    Vec3 calPoleWorld = RotateVec(qBody, { 0.45f * sideSign, -0.75f, 0.48f });
    Vec3 upperPole0 = ProjectOnPlane(calPoleWorld, upperAxisWorld0);
    upperPole0 = (LengthSq(upperPole0) > 1e-5f) ? Normalize(upperPole0) : Vec3{ 0.0f, -1.0f, 0.0f };
    Vec3 forePole0  = ProjectOnPlane(calPoleWorld, foreAxisWorld0);
    forePole0  = (LengthSq(forePole0) > 1e-5f) ? Normalize(forePole0) : Vec3{ 0.0f, -1.0f, 0.0f };
    ik.localUpperPoleAxis = Normalize(RotateVec(QuatConjugate(qUpper0), upperPole0));
    ik.localForePoleAxis  = Normalize(RotateVec(QuatConjugate(qFore0),  forePole0));

    Vec3 refUp0 = ProjectOnPlane(RotateVec(qBody, { 0.0f, 1.0f, 0.0f }), foreAxisWorld0);
    refUp0 = (LengthSq(refUp0) > 1e-5f) ? Normalize(refUp0) : forePole0;
    ik.localForeRefUp = Normalize(RotateVec(QuatConjugate(qFore0),    refUp0));
    ik.localHandRefUp = Normalize(RotateVec(QuatConjugate(qHandAnim), refUp0));

    // For FOREARMS mode: neutral forearm direction & pole in hand-local space
    ik.localForeDirInHand  = Normalize(RotateVec(QuatConjugate(qHandAnim), foreAxisWorld0));
    ik.localForePoleInHand = Normalize(RotateVec(QuatConjugate(qHandAnim), forePole0));

    // Sort ForeTwist bones from elbow toward wrist so twist weights (e.g. 0.25, 0.50, 0.75) distribute anatomically
    if (ik.foreTwistCount > 0 && g_playerModelObj) {
        float dists[8] = {};
        for (int i = 0; i < ik.foreTwistCount; ++i) {
            Mtx34 tm{};
            if (SafeGetElementWorldMatrix(g_playerModelObj, ik.foreTwistIds[i], tm)) {
                dists[i] = Length(Mtx34GetPos(tm) - animElbowPos);
            } else {
                dists[i] = static_cast<float>(i + 1) * 0.05f;
            }
        }
        for (int i = 0; i < ik.foreTwistCount; ++i) {
            for (int j = i + 1; j < ik.foreTwistCount; ++j) {
                if (dists[j] < dists[i]) {
                    std::swap(dists[i], dists[j]);
                    std::swap(ik.foreTwistIds[i], ik.foreTwistIds[j]);
                }
            }
        }
        for (int i = 0; i < ik.foreTwistCount; ++i) {
            ik.foreTwistWeights[i] = static_cast<float>(i + 1) / static_cast<float>(ik.foreTwistCount + 1);
        }
    }

    ik.hasRestBoneAxes = true;
    ik.hasNeutralBasis = true;

    LogVR("[GameplayVR] Calibrated Stabilized Arm IK (arm=%d L1=%.3f L2=%.3f foreTwists=%d upperAxis=(%.2f,%.2f,%.2f) foreAxis=(%.2f,%.2f,%.2f))",
          armIdx, ik.upperLen, ik.foreLen, ik.foreTwistCount,
          ik.localUpperAxis.x, ik.localUpperAxis.y, ik.localUpperAxis.z,
          ik.localForeAxis.x,  ik.localForeAxis.y,  ik.localForeAxis.z);
}

static bool BeginArm2BoneIKOnUpperArm(int armIdx, const Mtx34& upperAnimMtx,
                                      const Vec3& targetPos, const Quat& targetQuat, const Quat& qTorso) {
    ArmIKState& ik = g_armIK[armIdx];
    ik.solved    = false;
    ik.foreReady = false;
    ik.handReady = false;
    if (!ik.hasRestBoneAxes) return false;

    Vec3 shoulderPos = Mtx34GetPos(upperAnimMtx);
    Vec3 rawToTgt = targetPos - shoulderPos;
    float rawD = Length(rawToTgt);
    // Reject implausible / lost-tracking controller positions so arms never stretch across the scene
    if (rawD > 1.05f) {
        return false;
    }

    // 1. Body/torso-space effector smoothing (DI2 UEVR ik.lua) — damps root-motion jitter without world lag
    Quat qTorsoInv = QuatConjugate(qTorso);
    Vec3 effLocalRaw = RotateVec(qTorsoInv, rawToTgt);
    if (!ik.hasSmEffector || Length(effLocalRaw - ik.smEffectorBody) > 0.35f) {
        ik.smEffectorBody = effLocalRaw;
        ik.hasSmEffector  = true;
    } else {
        ik.smEffectorBody = ik.smEffectorBody + (effLocalRaw - ik.smEffectorBody) * 0.72f;
    }
    Vec3 toTgt = RotateVec(qTorso, ik.smEffectorBody);
    float smD  = Length(toTgt);

    float L1 = ik.upperLen;
    float L2 = ik.foreLen;
    Vec3 dir = (smD > 1e-4f) ? (toTgt * (1.0f / smD)) : RotateVec(qTorso, { 0.0f, 0.0f, -1.0f });

    float minD = std::max(0.08f, std::fabs(L1 - L2) + 0.03f);
    float maxD = (L1 + L2) * 0.985f;
    float d    = std::max(minD, std::min(maxD, smD));
    Vec3 wristPos = shoulderPos + dir * d;

    float cosA = std::max(-1.0f, std::min(1.0f, (L1 * L1 + d * d - L2 * L2) / (2.0f * L1 * d)));
    float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));

    // 2. Torso-space anchor pole + wrist-to-elbow coupling (0.35, ±75 deg) + adaptive pole smoothing (0.72 / 0.90)
    float sideSign = (armIdx == 1) ? 1.0f : -1.0f;
    Vec3 anchorPole = Normalize(RotateVec(qTorso, { 0.45f * sideSign, -0.75f, 0.48f }));
    Vec3 ctrlOutDir = Normalize(RotateVec(targetQuat, { 0.45f * sideSign, -0.89f, 0.0f }));
    float wristTwist = SignedAngleAroundAxis(anchorPole, ctrlOutDir, dir);
    float maxWristCouple = 75.0f * kDegToRad;
    wristTwist = std::max(-maxWristCouple, std::min(maxWristCouple, wristTwist));
    Vec3 coupledPole = RotateVec(QuatFromAxisAngle(dir, wristTwist * 0.35f), anchorPole);

    Vec3 poleOrtho = ProjectOnPlane(coupledPole, dir);
    float perpLen = Length(poleOrtho);
    float smoothKeep = (perpLen < 0.30f) ? 0.90f : 0.72f;
    Vec3 candidatePole = (perpLen > 1e-4f)
        ? (poleOrtho * (1.0f / perpLen))
        : (ik.hasSmPole ? ik.smPoleWorld : Vec3{ 0.0f, -1.0f, 0.0f });

    if (ik.hasSmPole) {
        if (Dot(candidatePole, ik.smPoleWorld) < 0.0f) {
            candidatePole = ik.smPoleWorld;
        }
        Vec3 blended = ik.smPoleWorld * smoothKeep + candidatePole * (1.0f - smoothKeep);
        blended = ProjectOnPlane(blended, dir);
        ik.smPoleWorld = (LengthSq(blended) > 1e-5f) ? Normalize(blended) : candidatePole;
    } else {
        ik.smPoleWorld = candidatePole;
        ik.hasSmPole   = true;
    }
    Vec3 bendDir = ik.smPoleWorld;
    ik.bendDirWorld = bendDir;

    Vec3 elbowPos = shoulderPos + dir * (L1 * cosA) + bendDir * (L1 * sinA);

    // 3. UpperArm swing + axial pole-twist stabilization (DI2 UEVR ik.lua alignBoneAxisToDirCSEnhanced)
    Quat qUpperAnim  = Mtx34ToQuat(upperAnimMtx);
    Vec3 curUpperDir = Normalize(RotateVec(qUpperAnim, ik.localUpperAxis));
    Vec3 ikUpperDir  = Normalize(elbowPos - shoulderPos);
    Quat qSwingUpper = QuatFromTwoVectors(curUpperDir, ikUpperDir);
    Quat qAfterSwing = QuatNormalize(QuatMul(qSwingUpper, qUpperAnim));
    Vec3 curPole     = RotateVec(qAfterSwing, ik.localUpperPoleAxis);
    Vec3 stablePole  = ComputeStabilizedPoleStep(bendDir, ikUpperDir, ik.hasLastUpperPole, ik.lastUpperPoleWorld, 12.0f);
    float alignTwist = SignedAngleAroundAxis(curPole, stablePole, ikUpperDir);

    ik.shoulderAnimPos = shoulderPos;
    ik.elbowIKPos      = elbowPos;
    ik.wristIKPos      = wristPos;
    ik.qDeltaUpper     = QuatNormalize(QuatMul(QuatFromAxisAngle(ikUpperDir, alignTwist), qSwingUpper));
    ik.qHandTarget     = QuatNormalize(QuatMul(targetQuat, ik.qHandBaseInBody));
    ik.solvedSerial    = g_animFrameSerial;
    ik.solved          = true;

    static bool s_loggedIKActive[2] = { false, false };
    if (!s_loggedIKActive[armIdx]) {
        s_loggedIKActive[armIdx] = true;
        LogVR("[GameplayVR] Stabilized 2-Bone Arm+Twist+Finger IK active (arm=%d L1=%.3f L2=%.3f shoulder=(%.2f,%.2f,%.2f) tgt=(%.2f,%.2f,%.2f))",
              armIdx, L1, L2, shoulderPos.x, shoulderPos.y, shoulderPos.z,
              targetPos.x, targetPos.y, targetPos.z);
    }
    return true;
}

static bool IsFiniteMtx34(const Mtx34& m) {
    for (int i = 0; i < 12; ++i) {
        if (!std::isfinite(m.m[i])) return false;
    }
    return true;
}

static int FindBoneIndex(const int* arr, int cnt, int id) {
    for (int i = 0; i < cnt; ++i) {
        if (arr[i] == id) return i;
    }
    return -1;
}

static bool TransformArmSubtreeElement(int armIdx, int elemId, int clavId, int uaId, int faId, int hId, int hhId,
                                       const Mtx34& animMtx, const Vec3& targetPos, const Quat& targetQuat,
                                       const Quat& qBody, const Quat& qTorso, float ikWeight, Mtx34& outMtx) {
    if (uaId < 0 || faId < 0 || hId < 0 || elemId < 0) {
        return false;
    }

    ArmIKState& ik = g_armIK[armIdx];
    bool isClavicle  = (clavId >= 0 && elemId == clavId);
    bool isUpTwist   = (FindBoneIndex(ik.upTwistIds,   ik.upTwistCount,   elemId) >= 0);
    int  foreTwIdx   =  FindBoneIndex(ik.foreTwistIds, ik.foreTwistCount, elemId);
    bool isForeTwist = (foreTwIdx >= 0);
    bool isFinger    = (FindBoneIndex(ik.fingerIds,    ik.fingerCount,    elemId) >= 0);
    bool isHolder    = (hhId >= 0 && elemId == hhId);

    if (!isClavicle && elemId != uaId && elemId != faId && elemId != hId && !isHolder &&
        !isUpTwist && !isForeTwist && !isFinger) {
        return false;
    }

    if (elemId == uaId) { ik.animUpper  = animMtx; ik.hasAnimUpper  = true; }
    if (elemId == faId) { ik.animFore   = animMtx; ik.hasAnimFore   = true; }
    if (elemId == hId)  {
        ik.animHand = animMtx;
        ik.hasAnimHand = true;
        if (!ik.hasRestBoneAxes) {
            TryCalibrateArmRestPose(armIdx, qBody);
        }
    }
    if (isHolder) { ik.animHolder = animMtx; ik.hasAnimHolder = true; }

    if (!ik.hasRestBoneAxes || ikWeight <= 0.001f) {
        return false;
    }

    bool forearmsOnly = (g_Config.handsMode == 2);

    // FOREARMS mode (DI2 UEVR main.lua / body.lua): cleanly scale Clavicle, UpperArm & UpArmTwist in-place to 0.001
    if (forearmsOnly) {
        if (isClavicle || elemId == uaId || isUpTwist) {
            float s = std::max(0.001f, 1.0f - 0.999f * ikWeight);
            ScaleMtx34InPlace(animMtx, s, outMtx);
            return IsFiniteMtx34(outMtx);
        }
        if (elemId == faId) {
            if (Length(targetPos - GetSafeHeadWorldPos()) > 1.15f) {
                return false;
            }
            ik.qHandTarget  = QuatNormalize(QuatMul(targetQuat, ik.qHandBaseInBody));
            Vec3 ikForeDir  = Normalize(RotateVec(ik.qHandTarget, ik.localForeDirInHand));
            Vec3 desPole    = Normalize(RotateVec(ik.qHandTarget, ik.localForePoleInHand));
            ik.wristIKPos   = targetPos;
            ik.elbowIKPos   = targetPos - ikForeDir * ik.foreLen;
            ik.elbowAnimPos = Mtx34GetPos(animMtx);
            ik.ikForeDirWorld = ikForeDir;

            Quat qForeAnim   = Mtx34ToQuat(animMtx);
            Vec3 curForeDir  = Normalize(RotateVec(qForeAnim, ik.localForeAxis));
            Quat qSwingFore  = QuatFromTwoVectors(curForeDir, ikForeDir);
            Quat qAfterSwing = QuatNormalize(QuatMul(qSwingFore, qForeAnim));
            Vec3 curForePole = RotateVec(qAfterSwing, ik.localForePoleAxis);
            float alignTwist = SignedAngleAroundAxis(curForePole, desPole, ikForeDir);

            ik.qDeltaFore       = QuatNormalize(QuatMul(QuatFromAxisAngle(ikForeDir, alignTwist), qSwingFore));
            ik.lastForeTwistRad = 0.0f;
            ik.solvedSerial     = g_animFrameSerial;
            ik.solved           = true;
            ik.foreReady        = true;
            ik.handReady        = false;
            ApplyRigidDeltaMtx34(animMtx, ik.elbowAnimPos, ik.elbowIKPos, ik.qDeltaFore, ikWeight, outMtx);
            return IsFiniteMtx34(outMtx);
        }
    } else {
        if (isClavicle) {
            return false; // Leave clavicle intact in full IK ARMS mode
        }
        if (elemId == uaId) {
            if (!BeginArm2BoneIKOnUpperArm(armIdx, animMtx, targetPos, targetQuat, qTorso)) {
                return false;
            }
            ApplyRigidDeltaMtx34(animMtx, ik.shoulderAnimPos, ik.shoulderAnimPos, ik.qDeltaUpper, ikWeight, outMtx);
            return IsFiniteMtx34(outMtx);
        }
    }

    if (!ik.solved || ik.solvedSerial != g_animFrameSerial) {
        return false;
    }

    if (isUpTwist) {
        ApplyRigidDeltaMtx34(animMtx, ik.shoulderAnimPos, ik.shoulderAnimPos, ik.qDeltaUpper, ikWeight, outMtx);
        return IsFiniteMtx34(outMtx);
    }

    if (elemId == faId) {
        ik.elbowAnimPos = Mtx34GetPos(animMtx);
        Quat qForeAnim  = Mtx34ToQuat(animMtx);
        Vec3 curForeDir = Normalize(RotateVec(qForeAnim, ik.localForeAxis));
        Vec3 ikForeDir  = Normalize(ik.wristIKPos - ik.elbowIKPos);
        ik.ikForeDirWorld = ikForeDir;

        Quat qSwingFore  = QuatFromTwoVectors(curForeDir, ikForeDir);
        Quat qAfterSwing = QuatNormalize(QuatMul(qSwingFore, qForeAnim));
        Vec3 curForePole = RotateVec(qAfterSwing, ik.localForePoleAxis);
        Vec3 stablePole  = ComputeStabilizedPoleStep(ik.bendDirWorld, ikForeDir, ik.hasLastForePole, ik.lastForePoleWorld, 12.0f);
        float alignTwist = SignedAngleAroundAxis(curForePole, stablePole, ikForeDir);
        ik.qDeltaFore    = QuatNormalize(QuatMul(QuatFromAxisAngle(ikForeDir, alignTwist), qSwingFore));

        // Forearm pronation/supination twist distribution (DI2 UEVR ik.lua twistForearm):
        // Reject >= 45 deg/frame tracking spikes and clamp smoothly within ±75 deg.
        Quat qForeFinal = QuatNormalize(QuatMul(ik.qDeltaFore, qForeAnim));
        Vec3 foreRefNow = RotateVec(qForeFinal, ik.localForeRefUp);
        Vec3 handRefNow = RotateVec(ik.qHandTarget, ik.localHandRefUp);
        float maxTwist  = 75.0f * kDegToRad;
        float rawTwist  = std::max(-maxTwist, std::min(maxTwist, SignedAngleAroundAxis(foreRefNow, handRefNow, ikForeDir)));
        if (!ik.hasForeTwistPrev) {
            ik.lastForeTwistRad = rawTwist;
            ik.hasForeTwistPrev = true;
        } else {
            float delta = WrapAngleRad(rawTwist - ik.lastForeTwistRad);
            if (std::fabs(delta) < 45.0f * kDegToRad) {
                ik.lastForeTwistRad = std::max(-maxTwist, std::min(maxTwist, ik.lastForeTwistRad + delta * 0.55f));
            }
        }

        ik.foreReady = true;
        ApplyRigidDeltaMtx34(animMtx, ik.elbowAnimPos, ik.elbowIKPos, ik.qDeltaFore, ikWeight, outMtx);
        return IsFiniteMtx34(outMtx);
    }

    if (isForeTwist) {
        if (!ik.foreReady) return false;
        float twWeight = (foreTwIdx >= 0 && foreTwIdx < 8) ? ik.foreTwistWeights[foreTwIdx] : 0.5f;
        Quat qDeltaTwist = ik.qDeltaFore;
        if (std::fabs(ik.lastForeTwistRad * twWeight) > 1e-4f) {
            Quat qTwist = QuatFromAxisAngle(ik.ikForeDirWorld, ik.lastForeTwistRad * twWeight);
            qDeltaTwist = QuatNormalize(QuatMul(qTwist, ik.qDeltaFore));
        }
        ApplyRigidDeltaMtx34(animMtx, ik.elbowAnimPos, ik.elbowIKPos, qDeltaTwist, ikWeight, outMtx);
        return IsFiniteMtx34(outMtx);
    }

    if (elemId == hId) {
        ik.wristAnimPos = Mtx34GetPos(animMtx);
        Quat qHandAnim  = Mtx34ToQuat(animMtx);
        ik.qDeltaHand   = QuatNormalize(QuatMul(ik.qHandTarget, QuatConjugate(qHandAnim)));
        ik.handReady    = true;
        ApplyRigidDeltaMtx34(animMtx, ik.wristAnimPos, ik.wristIKPos, ik.qDeltaHand, ikWeight, outMtx);
        return IsFiniteMtx34(outMtx);
    }

    // Name-verified Finger bones + HandHolder weapon attachment move as one intact rigid unit with the palm
    if (!ik.handReady) return false;
    ApplyRigidDeltaMtx34(animMtx, ik.wristAnimPos, ik.wristIKPos, ik.qDeltaHand, ikWeight, outMtx);
    return IsFiniteMtx34(outMtx);
}

void __fastcall Hook_IModel_SetElementWorldMatrix(void* modelObj, int elemId, const Mtx34* mtx) {
    if (modelObj && g_Config.enableVR && g_OpenXR.IsReady() && mtx) {
        if (modelObj != g_playerModelObj && g_fnGetElementID) {
            // Check each distinct modelObj once for FPP player EyeCamera bone
            static void* s_rejected[32] = {};
            static int s_rejCount = 0;
            bool rejected = false;
            for (int i = 0; i < s_rejCount; ++i) {
                if (s_rejected[i] == modelObj) { rejected = true; break; }
            }
            if (!rejected) {
                EnsureBoneIdsCached(modelObj);
                if (modelObj != g_playerModelObj && s_rejCount < 32) {
                    s_rejected[s_rejCount++] = modelObj;
                }
            }
        }
    }
    if (modelObj && modelObj == g_playerModelObj && g_Config.enableVR && g_OpenXR.IsReady() && mtx) {
        EnsureBoneIdsCached(modelObj);

        Mtx34 overrideMtx = *mtx;
        // DI2 UEVR body.lua technique: scale Head/HeadNub to 0.001 in-place (never teleport Head or Neck!)
        if (g_Config.hideHeadArmsClipping && (elemId == g_boneHead || elemId == g_boneHeadNub)) {
            ScaleMtx34InPlace(*mtx, 0.001f, overrideMtx);
            g_origSetElemWorldMtx(modelObj, elemId, &overrideMtx);
            return;
        }

        if (g_Config.handsMode != 0 && g_Config.motionControlsEnabled && !g_Config.useXboxGamepad &&
            GameplayVR::IsInFppGameplay() && g_playerInputEnabled.load()) {
            VRFrameTracking tr{};
            g_OpenXR.GetTrackingSnapshot(tr, nullptr);
            if (tr.valid) {
                UpdateWorldHandPoses();
                Quat qBody  = QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, g_bodyYawRad);
                Quat qTorso = QuatFromAxisAngle({ 0.0f, 1.0f, 0.0f }, g_torsoYawInited ? g_torsoYawRad : g_bodyYawRad);
                int rHandSrc = g_Config.leftHanded ? 0 : 1; // 1 = Right OpenXR hand -> always maps to Bip01 R arm when right-handed
                bool rValid = tr.hands[1].poseValid;
                bool lValid = tr.hands[0].poseValid;
                Vec3 rTgtPos = (rHandSrc == 1) ? g_domWorldPos : g_offWorldPos;
                Quat rTgtQ   = (rHandSrc == 1) ? g_domWorldQuat : g_offWorldQuat;
                Vec3 lTgtPos = (rHandSrc == 1) ? g_offWorldPos : g_domWorldPos;
                Quat lTgtQ   = (rHandSrc == 1) ? g_offWorldQuat : g_domWorldQuat;

                Mtx34 ikOut{};
                if (rValid && TransformArmSubtreeElement(1, elemId, g_boneRClavicle, g_boneRUpperArm, g_boneRForearm, g_boneRHand, g_boneRHandHolder,
                                                         *mtx, rTgtPos, rTgtQ, qBody, qTorso, g_armIkBlend, ikOut)) {
                    g_origSetElemWorldMtx(modelObj, elemId, &ikOut);
                    return;
                }
                if (lValid && TransformArmSubtreeElement(0, elemId, g_boneLClavicle, g_boneLUpperArm, g_boneLForearm, g_boneLHand, g_boneLHandHolder,
                                                         *mtx, lTgtPos, lTgtQ, qBody, qTorso, g_armIkBlend, ikOut)) {
                    g_origSetElemWorldMtx(modelObj, elemId, &ikOut);
                    return;
                }
            }
        }
    }
    g_origSetElemWorldMtx(modelObj, elemId, mtx);
}

} // namespace

// ---------------------------------------------------------------------------
// Public GameplayVR API
// ---------------------------------------------------------------------------
namespace GameplayVR {

bool InstallHooks() {
    if (g_hooksInstalled) return true;

    g_hEngine  = GetModuleHandleA("engine_x64_rwdi.dll");
    g_hGameDll = GetModuleHandleA("gamedll_x64_rwdi.dll");
    if (!g_hEngine || !g_hGameDll) return false;

    auto engBase  = reinterpret_cast<uintptr_t>(g_hEngine);
    auto gameBase = reinterpret_cast<uintptr_t>(g_hGameDll);

    // Resolve exported Engine helpers by mangled symbol first, RVA fallback second
    void* pGetElemId = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?GetElementID@IModelObject@@QEBAHPEBD@Z"));
    if (!pGetElemId) pGetElemId = reinterpret_cast<void*>(engBase + DideOffsets::Engine::IModelObject_GetElementID);
    g_fnGetElementID = reinterpret_cast<FnIModel_GetElementID>(pGetElemId);

    void* pGetElemWorldMtx = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?GetElementWorldMatrix@IModelObject@@QEBAAEBVmtx34@@H@Z"));
    if (!pGetElemWorldMtx) pGetElemWorldMtx = reinterpret_cast<void*>(engBase + DideOffsets::Engine::IModelObject_GetElementWorldMatrix);
    g_fnGetElemWorldMtx = reinterpret_cast<FnIModel_GetElemWorldMtx>(pGetElemWorldMtx);

    void* pHideElem = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?HideElement@IModelObject@@QEAA_NH@Z"));
    if (!pHideElem) pHideElem = reinterpret_cast<void*>(engBase + DideOffsets::Engine::IModelObject_HideElement);
    g_fnHideElement = reinterpret_cast<FnIModel_HideElement>(pHideElem);

    void* pSetElemMtx = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?SetElementWorldMatrix@IModelObject@@QEAAXHAEBVmtx34@@@Z"));
    if (!pSetElemMtx) pSetElemMtx = reinterpret_cast<void*>(engBase + DideOffsets::Engine::IModelObject_SetElementWorldMatrix);

    void* pSetFOV = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?SetFOV@IBaseCamera@@QEAAXM@Z"));
    if (!pSetFOV) pSetFOV = reinterpret_cast<void*>(engBase + 0x00122310);
    g_fnCamSetFOV = reinterpret_cast<FnIBaseCam_SetFloat>(pSetFOV);

    void* pSetNear = reinterpret_cast<void*>(GetProcAddress(g_hEngine, "?SetClipNear@IBaseCamera@@QEAAXM@Z"));
    if (!pSetNear) pSetNear = reinterpret_cast<void*>(engBase + 0x00122290);
    g_fnCamSetClipNear = reinterpret_cast<FnIBaseCam_SetFloat>(pSetNear);

    // GameDll helpers
    g_fnCanReload        = reinterpret_cast<FnWFC_CanReload>(gameBase + DideOffsets::GameDll::WeaponFire_CanReload);
    g_fnIsFirearmCheck   = reinterpret_cast<FnWFC_IsFirearmCheck>(gameBase + DideOffsets::GameDll::WeaponFire_IsFirearmCheck);
    g_fnReloadAmmoXfer   = reinterpret_cast<FnWFC_ReloadAmmoXfer>(gameBase + DideOffsets::GameDll::WeaponFire_ReloadAmmoXfer);
    g_fnInputsOnKey      = reinterpret_cast<FnInputsMgr_OnKeyboardKey>(gameBase + DideOffsets::GameDll::InputsMgr_OnKeyboardKey);
    g_fnInputsOnMouseBtn = reinterpret_cast<FnInputsMgr_OnMouseButton>(gameBase + DideOffsets::GameDll::InputsMgr_OnMouseButton);
    g_fnInputsOnPadBtn   = reinterpret_cast<FnInputsMgr_OnGamepadBtn>(gameBase + DideOffsets::GameDll::InputsMgr_OnGamepadButton);
    g_fnInputsOnPadAxis  = reinterpret_cast<FnInputsMgr_OnGamepadAxis>(gameBase + DideOffsets::GameDll::InputsMgr_OnGamepadAxis);

    // Install MinHook detours
    MH_STATUS s1 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::CameraFPPDI_Update),
        &Hook_CameraFPPDI_Update, reinterpret_cast<void**>(&g_origCameraFPPUpdate));
    MH_STATUS s2 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::WeaponFire_UpdateReloadTmr),
        &Hook_WeaponFire_UpdateReloadTimer, reinterpret_cast<void**>(&g_origUpdateReloadTimer));
    MH_STATUS s3 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::WeaponFire_StartReload),
        &Hook_WeaponFire_StartReload, reinterpret_cast<void**>(&g_origStartReload));
    MH_STATUS s4 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::WeaponFire_TryFire),
        &Hook_WeaponFire_TryFire, reinterpret_cast<void**>(&g_origTryFire));
    MH_STATUS s5 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::WeaponFire_Fire),
        &Hook_WeaponFire_Fire, reinterpret_cast<void**>(&g_origFire));
    MH_STATUS s6 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::BulletSpawn),
        &Hook_BulletSpawn, reinterpret_cast<void**>(&g_origBulletSpawn));
    MH_STATUS s7 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::NewWeaponMelee_Update),
        &Hook_Melee_Update, reinterpret_cast<void**>(&g_origMeleeUpdate));
    MH_STATUS s8 = MH_CreateHook(pSetElemMtx,
        &Hook_IModel_SetElementWorldMatrix, reinterpret_cast<void**>(&g_origSetElemWorldMtx));
    MH_STATUS s9 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::MoveController_GetMoveInput),
        &Hook_MoveController_GetMoveInput, reinterpret_cast<void**>(&g_origGetMoveInput));
    MH_STATUS s10 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::InputsMgr_GetActionValue),
        &Hook_InputsMgr_GetActionValue, reinterpret_cast<void**>(&g_origGetActionVal));
    MH_STATUS s11 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::LookController_GetLookInput),
        &Hook_LookController_GetLookInput, reinterpret_cast<void**>(&g_origGetLookInput));
    MH_STATUS s12 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::InputsMgr_Update),
        &Hook_InputsMgr_Update, reinterpret_cast<void**>(&g_origInputsMgrUpdate));

    MH_STATUS s13 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::PlayerDI_GetLookDir),
        &Hook_PlayerDI_GetLookDir, reinterpret_cast<void**>(&g_origPlayerGetLookDir));
    MH_STATUS s14 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::PlayerDI_GetEyePos),
        &Hook_PlayerDI_GetEyePos, reinterpret_cast<void**>(&g_origPlayerGetEyePos));
    MH_STATUS s15 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::PlayerDI_UpdateActiveTriggers),
        &Hook_PlayerDI_UpdateActiveTriggers, reinterpret_cast<void**>(&g_origUpdateActiveTriggers));
    MH_STATUS s16 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::PlayerDI_ScoreTriggerVis),
        &Hook_PlayerDI_ScoreTriggerVis, reinterpret_cast<void**>(&g_origScoreTriggerVis));
    MH_STATUS s17 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudTriggerElem_UpdatePos),
        &Hook_HudTriggerElem_UpdatePos, reinterpret_cast<void**>(&g_origHudTriggerElemUpdatePos));
    MH_STATUS s18 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudTriggers_SortCapVisible),
        &Hook_HudTriggers_SortCapVisible, reinterpret_cast<void**>(&g_origHudTriggersSortCap));
    MH_STATUS s19 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::TriggerController_Update),
        &Hook_TriggerController_Update, reinterpret_cast<void**>(&g_origTriggerCtrlUpdate));
    MH_STATUS s20 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::PlayerDI_PostTriggerUpdate),
        &Hook_PlayerDI_PostTriggerUpdate, reinterpret_cast<void**>(&g_origPostTriggerUpdate));
    MH_STATUS s21 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::TriggerController_Start),
        &Hook_TriggerController_Start, reinterpret_cast<void**>(&g_origTriggerCtrlStart));
    MH_STATUS s22 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudGroup_ShowHud),
        &Hook_HudGroup_ShowHud, reinterpret_cast<void**>(&g_origHudGroupShowHud));
    MH_STATUS s23 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudGroup_HideHud),
        &Hook_HudGroup_HideHud, reinterpret_cast<void**>(&g_origHudGroupHideHud));
    MH_STATUS s24 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudScreen_ShowHud),
        &Hook_HudScreen_ShowHud, reinterpret_cast<void**>(&g_origHudScreenShowHud));
    MH_STATUS s25 = MH_CreateHook(reinterpret_cast<void*>(gameBase + DideOffsets::GameDll::HudScreen_HideHud),
        &Hook_HudScreen_HideHud, reinterpret_cast<void**>(&g_origHudScreenHideHud));

    MH_EnableHook(MH_ALL_HOOKS);

    LogVR("[GameplayVR] Hooks installed: Cam=%d ReloadTmr=%d StartRel=%d TryFire=%d Fire=%d Bullet=%d Melee=%d BoneMtx=%d MoveIn=%d ActVal=%d LookIn=%d InputsUpd=%d",
          (int)s1, (int)s2, (int)s3, (int)s4, (int)s5, (int)s6, (int)s7, (int)s8, (int)s9, (int)s10, (int)s11, (int)s12);
    LogVR("[GameplayVR] Interactive-item gaze hooks installed: LookDir=%d EyePos=%d UpdTrig=%d ScoreTrig=%d HudTrigPos=%d HudTrigCap=%d TrigCtrl=%d PostTrig=%d TrigStart=%d",
          (int)s13, (int)s14, (int)s15, (int)s16, (int)s17, (int)s18, (int)s19, (int)s20, (int)s21);
    LogVR("[GameplayVR] HUD Show/Hide hooks installed: GrpShow=%d GrpHide=%d ScrShow=%d ScrHide=%d",
          (int)s22, (int)s23, (int)s24, (int)s25);

    g_hooksInstalled = (s1 == MH_OK && s6 == MH_OK);
    return g_hooksInstalled;
}

void Uninstall() {
    g_directInputsMgrActive.store(false);
    g_nativeBtnState = {};
    g_lastFppHeadValid = false;
    g_hooksInstalled = false;
    g_localPlayer = nullptr;
    g_localWFC = nullptr;
    g_playerModelObj = nullptr;
}

void UpdatePerFrame(float dtSec) {
    static std::mutex g_updateFrameMutex;
    std::lock_guard<std::mutex> lock(g_updateFrameMutex);

    if (!g_hooksInstalled || !g_Config.enableVR || !g_OpenXR.IsReady()) {
        return;
    }

    g_lastUpdateStepMs.store(GetTickCount64());

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (!tr.valid) {
        return;
    }

    int domIdx = g_Config.leftHanded ? 0 : 1;
    int offIdx = g_Config.leftHanded ? 1 : 0;
    const VRControllerState& dom = tr.hands[domIdx];
    const VRControllerState& off = tr.hands[offIdx];

    bool actBtnNow = tr.hands[0].btnPrimary || tr.hands[1].btnPrimary ||
                     (tr.hands[0].trigger > 0.65f) || (tr.hands[1].trigger > 0.65f);

    // 0. In-Headset VR Configuration Menu (Toggled by Left Controller Thumbstick Click)
    bool leftClickNow = tr.hands[0].thumbClick;
    if (leftClickNow && !g_prevLeftThumbClick) {
        if (g_vrMenuOpen && g_vrMenuBindCapture) {
            g_vrMenuBindCapture = false;
            g_vrMenuBindWaitRelease = false;
            g_OpenXR.TriggerHaptic(0, 0.35f, 0.03f, 120.0f);
            LogVR("[GameplayVR] Press-to-Bind cancelled via Left Thumbstick Click");
        } else {
            g_vrMenuOpen = !g_vrMenuOpen;
            g_vrMenuPage = 0;
            g_vrMenuIndex = 0;
            g_vrMenuAboutOpen = false;
            g_vrMenuBindCapture = false;
            g_vrMenuBindWaitRelease = false;
            if (!g_vrMenuOpen) {
                g_menuReleaseGuard = true;
            }
            g_OpenXR.TriggerHaptic(0, 0.55f, 0.04f, 160.0f);
            LogVR("[GameplayVR] VR Configuration Menu %s (Left Thumbstick Click)", g_vrMenuOpen ? "OPENED" : "CLOSED");
        }
        g_prevMenuActBtn = actBtnNow;
        g_prevMenuBackBtn = tr.hands[1].btnSecondary;
    }
    g_prevLeftThumbClick = leftClickNow;

    if (g_vrMenuOpen) {
        int* allBtnFields[16] = {
            &g_Config.btnInteractF,
            &g_Config.btnAttack,
            &g_Config.btnAim,
            &g_Config.btnJump,
            &g_Config.btnCrouch,
            &g_Config.btnKick,
            &g_Config.btnSprint,
            &g_Config.btnWeaponWheel,
            &g_Config.btnFlashlight,
            &g_Config.btnNextWeapon,
            &g_Config.btnHeal,
            &g_Config.btnFury,
            &g_Config.btnReload,
            &g_Config.btnDropItem,
            &g_Config.btnInventory,
            &g_Config.btnMap,
        };
        static const char* kAllFieldNames[16] = {
            "Interact(F)", "Attack", "Aim", "Jump", "Crouch", "Kick", "Sprint", "WeaponWheel",
            "Flashlight(T)", "NextWeapon", "Heal(H)", "Fury(Z)", "Reload(R)", "DropItem(Back)", "Inventory(I)", "Map(M)"
        };

        // Interactive Press-to-Bind Capture Mode on Pages 1 and 2
        if ((g_vrMenuPage == 1 || g_vrMenuPage == 2) && g_vrMenuBindCapture) {
            if (g_vrMenuIndex < 0 || g_vrMenuIndex >= 8) {
                g_vrMenuBindCapture = false;
                g_vrMenuBindWaitRelease = false;
                return;
            }
            int slotIdx = (g_vrMenuPage == 2) ? (8 + g_vrMenuIndex) : g_vrMenuIndex;
            if (g_vrMenuBindWaitRelease) {
                if (!AnyBindableButtonDown(tr)) {
                    g_vrMenuBindWaitRelease = false;
                }
                g_prevMenuActBtn = actBtnNow;
                g_prevMenuBackBtn = tr.hands[1].btnSecondary;
                return;
            }
            for (int b = 0; b < VRBtn_None; ++b) {
                if (IsVRButtonPressed(tr, b)) {
                    int oldBtn = *allBtnFields[slotIdx];
                    *allBtnFields[slotIdx] = b;
                    // Auto-swap duplicates across all 16 actions so bindings stay conflict-free
                    for (int j = 0; j < 16; ++j) {
                        if (j != slotIdx && *allBtnFields[j] == b) {
                            *allBtnFields[j] = oldBtn;
                            LogVR("[GameplayVR] Auto-swapped %s -> %s (%d)",
                                  kAllFieldNames[j], GetVRButtonName(oldBtn), oldBtn);
                        }
                    }
                    SaveVRConfig();
                    g_OpenXR.TriggerHaptic(0, 0.70f, 0.05f, 180.0f);
                    g_OpenXR.TriggerHaptic(1, 0.70f, 0.05f, 180.0f);
                    LogVR("[GameplayVR] Press-to-Bind %s -> %s (%d)",
                          kAllFieldNames[slotIdx], GetVRButtonName(b), b);
                    g_vrMenuBindCapture = false;
                    g_vrMenuBindWaitRelease = false;
                    g_prevMenuActBtn = true;
                    g_prevMenuBackBtn = true;
                    return;
                }
            }
            g_prevMenuActBtn = actBtnNow;
            g_prevMenuBackBtn = tr.hands[1].btnSecondary;
            return;
        }

        const int pageItems = (g_vrMenuPage == 0) ? 12 : 10;
        float navY = (std::fabs(tr.hands[0].thumbY) > std::fabs(tr.hands[1].thumbY)) ? tr.hands[0].thumbY : tr.hands[1].thumbY;
        float navX = (std::fabs(tr.hands[0].thumbX) > std::fabs(tr.hands[1].thumbX)) ? tr.hands[0].thumbX : tr.hands[1].thumbX;

        if (std::fabs(navY) > 0.50f) {
            if (!g_menuNavLatchedY) {
                g_menuNavLatchedY = true;
                if (navY > 0.0f) {
                    g_vrMenuIndex = (g_vrMenuIndex + pageItems - 1) % pageItems;
                } else {
                    g_vrMenuIndex = (g_vrMenuIndex + 1) % pageItems;
                }
                g_OpenXR.TriggerHaptic(0, 0.30f, 0.02f, 140.0f);
            }
        } else {
            g_menuNavLatchedY = false;
        }

        int stickChangeDir = 0;
        if (std::fabs(navX) > 0.50f) {
            if (!g_menuNavLatchedX) {
                g_menuNavLatchedX = true;
                stickChangeDir = (navX > 0.0f) ? 1 : -1;
            }
        } else {
            g_menuNavLatchedX = false;
        }

        bool confirmPressed = (actBtnNow && !g_prevMenuActBtn);
        g_prevMenuActBtn = actBtnNow;

        bool backBtnNow = tr.hands[1].btnSecondary;
        if (backBtnNow && !g_prevMenuBackBtn) {
            g_OpenXR.TriggerHaptic(1, 0.35f, 0.025f, 150.0f);
            if (g_vrMenuPage == 2) {
                g_vrMenuPage = 1;
                g_vrMenuIndex = 8;
            } else if (g_vrMenuPage == 1) {
                g_vrMenuPage = 0;
                g_vrMenuIndex = 8;
            } else {
                g_vrMenuOpen = false;
                g_menuReleaseGuard = true;
                LogVR("[GameplayVR] VR Configuration Menu CLOSED (Right B)");
            }
            g_prevMenuBackBtn = backBtnNow;
            return;
        }
        g_prevMenuBackBtn = backBtnNow;

        int changeDir = (stickChangeDir != 0) ? stickChangeDir : (confirmPressed ? 1 : 0);
        if (changeDir != 0) {
            g_OpenXR.TriggerHaptic(0, 0.45f, 0.03f, 170.0f);
            if (g_vrMenuPage == 0) {
                switch (g_vrMenuIndex) {
                    case 0: // Control Input: Quest 3 Controllers / Xbox Gamepad
                        g_Config.useXboxGamepad = !g_Config.useXboxGamepad;
                        SaveVRConfig();
                        break;
                    case 1: // Motion Hands Mode: IK Arms / Forearms / Off (ported from DI2 UEVR)
                        g_Config.handsMode = (g_Config.handsMode + changeDir + 3) % 3;
                        g_Config.motionControlsEnabled = (g_Config.handsMode != 0);
                        ResetArmIKTemporalState();
                        SaveVRConfig();
                        LogVR("[GameplayVR] Menu cycled Motion Hands Mode -> %s (%d)",
                              (g_Config.handsMode == 2) ? "FOREARMS" : (g_Config.handsMode == 1) ? "IK ARMS" : "OFF",
                              g_Config.handsMode);
                        break;
                    case 2: // Laser Sight: On / Off
                        g_Config.showLaserSight = !g_Config.showLaserSight;
                        SaveVRConfig();
                        break;
                    case 3: // Turn Mode: Smooth Turn / Snap Turn
                        g_Config.snapTurn = !g_Config.snapTurn;
                        if (!g_Config.snapTurn) g_snapTurnOffsetRad = 0.0f;
                        SaveVRConfig();
                        break;
                    case 4: // Turn Speed / Snap Angle
                        if (g_Config.snapTurn) {
                            g_Config.snapTurnAngleDeg += changeDir * 15.0f;
                            if (g_Config.snapTurnAngleDeg < 15.0f) g_Config.snapTurnAngleDeg = 90.0f;
                            if (g_Config.snapTurnAngleDeg > 90.0f) g_Config.snapTurnAngleDeg = 15.0f;
                        } else {
                            g_Config.smoothTurnSpeedDegSec += changeDir * 20.0f;
                            if (g_Config.smoothTurnSpeedDegSec < 50.0f)  g_Config.smoothTurnSpeedDegSec = 250.0f;
                            if (g_Config.smoothTurnSpeedDegSec > 250.0f) g_Config.smoothTurnSpeedDegSec = 50.0f;
                        }
                        SaveVRConfig();
                        break;
                    case 5: // Character Eye Height Offset
                        g_Config.eyeHeightOffsetM += changeDir * 0.02f;
                        if (g_Config.eyeHeightOffsetM < -0.20f) g_Config.eyeHeightOffsetM = -0.20f;
                        if (g_Config.eyeHeightOffsetM >  0.30f) g_Config.eyeHeightOffsetM =  0.30f;
                        g_Config.eyeHeightOffsetM = std::round(g_Config.eyeHeightOffsetM * 50.0f) / 50.0f;
                        if (std::fabs(g_Config.eyeHeightOffsetM) < 0.001f) g_Config.eyeHeightOffsetM = 0.0f;
                        SaveVRConfig();
                        break;
                    case 6: // Game HUD Visibility: Show / Hide
                        g_Config.showGameHud = !g_Config.showGameHud;
                        SaveVRConfig();
                        LogVR("[GameplayVR] Menu toggled Game HUD -> %s", g_Config.showGameHud ? "SHOW" : "HIDE");
                        break;
                    case 7: // Physical Melee: On / Off
                        g_Config.physicalMeleeEnabled = !g_Config.physicalMeleeEnabled;
                        SaveVRConfig();
                        break;
                    case 8: // Configure Quest 3 Buttons >>
                        g_vrMenuPage = 1;
                        g_vrMenuIndex = 0;
                        g_vrMenuAboutOpen = false;
                        g_vrMenuBindCapture = false;
                        g_vrMenuBindWaitRelease = false;
                        break;
                    case 9: // Recenter HMD View
                        g_OpenXR.Recenter();
                        break;
                    case 10: // About VR Mod ("Mod by Martin Wood")
                        g_vrMenuAboutOpen = !g_vrMenuAboutOpen;
                        break;
                    case 11: // Resume Game
                        g_vrMenuOpen = false;
                        g_menuReleaseGuard = true;
                        LogVR("[GameplayVR] VR Configuration Menu CLOSED (Resume Game)");
                        break;
                }
            } else if (g_vrMenuPage == 1) {
                if (g_vrMenuIndex >= 0 && g_vrMenuIndex < 8) {
                    if (confirmPressed) {
                        g_vrMenuBindCapture = true;
                        g_vrMenuBindWaitRelease = true;
                        g_OpenXR.TriggerHaptic(0, 0.50f, 0.04f, 160.0f);
                        LogVR("[GameplayVR] Entering Press-to-Bind capture for %s", kAllFieldNames[g_vrMenuIndex]);
                        return;
                    } else if (stickChangeDir != 0) {
                        int cur = *allBtnFields[g_vrMenuIndex];
                        int next = (cur + stickChangeDir + VRBtn_Count) % VRBtn_Count;
                        *allBtnFields[g_vrMenuIndex] = next;
                        if (next != VRBtn_None) {
                            for (int j = 0; j < 16; ++j) {
                                if (j != g_vrMenuIndex && *allBtnFields[j] == next) *allBtnFields[j] = cur;
                            }
                        }
                        SaveVRConfig();
                        LogVR("[GameplayVR] Cycled %s -> %s (%d)",
                              kAllFieldNames[g_vrMenuIndex], GetVRButtonName(next), next);
                    }
                } else if (g_vrMenuIndex == 8) {
                    g_vrMenuPage = 2;
                    g_vrMenuIndex = 0;
                    g_vrMenuBindCapture = false;
                    g_vrMenuBindWaitRelease = false;
                } else if (g_vrMenuIndex == 9) {
                    g_vrMenuPage = 0;
                    g_vrMenuIndex = 8;
                }
            } else {
                if (g_vrMenuIndex >= 0 && g_vrMenuIndex < 8) {
                    int slotIdx = 8 + g_vrMenuIndex;
                    if (confirmPressed) {
                        g_vrMenuBindCapture = true;
                        g_vrMenuBindWaitRelease = true;
                        g_OpenXR.TriggerHaptic(0, 0.50f, 0.04f, 160.0f);
                        LogVR("[GameplayVR] Entering Press-to-Bind capture for %s", kAllFieldNames[slotIdx]);
                        return;
                    } else if (stickChangeDir != 0) {
                        int cur = *allBtnFields[slotIdx];
                        int next = (cur + stickChangeDir + VRBtn_Count) % VRBtn_Count;
                        *allBtnFields[slotIdx] = next;
                        if (next != VRBtn_None) {
                            for (int j = 0; j < 16; ++j) {
                                if (j != slotIdx && *allBtnFields[j] == next) *allBtnFields[j] = cur;
                            }
                        }
                        SaveVRConfig();
                        LogVR("[GameplayVR] Cycled %s -> %s (%d)",
                              kAllFieldNames[slotIdx], GetVRButtonName(next), next);
                    }
                } else if (g_vrMenuIndex == 8) {
                    ResetDefaultVRButtons();
                    g_OpenXR.TriggerHaptic(0, 0.65f, 0.045f, 180.0f);
                    LogVR("[GameplayVR] Reset Quest 3 button bindings to defaults");
                } else if (g_vrMenuIndex == 9) {
                    g_vrMenuPage = 1;
                    g_vrMenuIndex = 8;
                }
            }
        }
        return;
    }

    if (g_menuReleaseGuard && !AnyBindableButtonDown(tr)) {
        g_menuReleaseGuard = false;
    }

    g_prevMenuBackBtn = tr.hands[1].btnSecondary;
    g_prevMenuActBtn = actBtnNow;

    // 1. Snap Turn or Smooth Turn on Dominant Thumbstick X (plus native LookController::GetLookInput)
    float turnX = dom.thumbX;
    bool snapTurnedThisFrame = false;
    if (!g_Config.useXboxGamepad) {
        if (g_Config.snapTurn) {
            if (std::fabs(turnX) > g_Config.thumbstickDeadzone) {
                if (!g_snapTurnLatched && std::fabs(turnX) > 0.55f) {
                    float dirSign = (turnX > 0.0f) ? -1.0f : 1.0f;
                    g_snapTurnOffsetRad += dirSign * (g_Config.snapTurnAngleDeg * kDegToRad);
                    g_bodyYawRad += dirSign * (g_Config.snapTurnAngleDeg * kDegToRad);
                    g_snapTurnLatched = true;
                    snapTurnedThisFrame = true;
                }
            } else {
                g_snapTurnLatched = false;
            }
        } else {
            g_snapTurnLatched = false;
        }
    }

    // Track turn-rate suppression timer so turning doesn't trigger phantom physical melee swings
    if (snapTurnedThisFrame) {
        g_turnSwingSuppressTimer = 0.28f;
    } else if (!g_Config.snapTurn && !g_Config.useXboxGamepad && std::fabs(turnX) > 0.22f) {
        g_turnSwingSuppressTimer = std::max(g_turnSwingSuppressTimer, 0.15f);
    } else if (g_turnSwingSuppressTimer > 0.0f) {
        g_turnSwingSuppressTimer = std::max(0.0f, g_turnSwingSuppressTimer - dtSec);
    }

    UpdateWorldHandPoses();

    // Clear stale firearm state if WeaponFire controller hasn't ticked recently (e.g. switched to fists/melee)
    if (g_firearmEquipped && (GetTickCount64() - g_lastFirearmUpdateMs) > 180ull) {
        g_firearmEquipped = false;
    }

    // 2. Hysteresis Torso Yaw Follow for IK Framing (ported from DI2 UEVR body_yaw.lua: 45 deg trigger, 3 deg stop)
    bool playerEnabledNow = g_playerInputEnabled.load();
    if (g_lastFppHeadValid && playerEnabledNow) {
        float headWorldYaw = ExtractYawFromForward(g_lastFppHeadWorldFwd);
        if (!g_torsoYawInited) {
            g_torsoYawRad    = headWorldYaw;
            g_torsoYawInited = true;
            g_torsoTurning   = false;
        } else {
            float diff = WrapAngleRad(headWorldYaw - g_torsoYawRad);
            if (!g_torsoTurning && std::fabs(diff) >= 45.0f * kDegToRad) {
                g_torsoTurning = true;
            }
            if (g_torsoTurning) {
                if (std::fabs(diff) <= 3.0f * kDegToRad) {
                    g_torsoYawRad  = headWorldYaw;
                    g_torsoTurning = false;
                } else {
                    float maxStep = (200.0f * kDegToRad) * dtSec;
                    float step    = std::max(-maxStep, std::min(maxStep, diff));
                    g_torsoYawRad = WrapAngleRad(g_torsoYawRad + step);
                }
            }
        }
    } else {
        g_torsoYawInited = false;
        g_torsoTurning   = false;
    }

    // 3. Anti-Glitch Physical Melee Swing Detection & Combat Animation IK Blend (ported from DI2 UEVR melee.lua)
    g_rightSwingMps = Length(tr.hands[1].velMps);
    g_leftSwingMps  = Length(tr.hands[0].velMps);
    if (g_swingPulseTimer > 0.0f) {
        g_swingPulseTimer -= dtSec;
        if (g_swingPulseTimer < 0.0f) g_swingPulseTimer = 0.0f;
    }
    if (g_swingCooldownTimer > 0.0f) {
        g_swingCooldownTimer -= dtSec;
        if (g_swingCooldownTimer < 0.0f) g_swingCooldownTimer = 0.0f;
    }
    if (g_combatAnimReleaseTimer > 0.0f) {
        g_combatAnimReleaseTimer -= dtSec;
        if (g_combatAnimReleaseTimer < 0.0f) g_combatAnimReleaseTimer = 0.0f;
    }

    if (playerEnabledNow && !g_prevPlayerInputEnabled) {
        g_spawnMeleeGuardTimer = 1.0f;
        ResetArmIKTemporalState();
    }
    g_prevPlayerInputEnabled = playerEnabledNow;
    if (g_spawnMeleeGuardTimer > 0.0f) {
        g_spawnMeleeGuardTimer -= dtSec;
        if (g_spawnMeleeGuardTimer < 0.0f) g_spawnMeleeGuardTimer = 0.0f;
    }

    // Require genuine linear arm motion (not wrist flicks or turning) + 0.50s cooldown (DI2 UEVR gesture_parameters.json)
    float domLin = Length(dom.velMps);
    float offLin = Length(off.velMps);
    float domSwingMetric = domLin + dom.angSpeedRadSec * 0.08f;
    float offSwingMetric = offLin + off.angSpeedRadSec * 0.08f;
    bool domTrig = dom.poseValid && (domLin >= 1.15f) && (domSwingMetric >= g_Config.meleeSwingThresholdMps);
    bool offTrig = off.poseValid && (offLin >= 1.25f) && (offSwingMetric >= g_Config.meleeSwingThresholdMps * 1.15f);
    bool meleeSwingNow = playerEnabledNow && (g_spawnMeleeGuardTimer <= 0.0f) && (g_turnSwingSuppressTimer <= 0.0f) &&
                         g_Config.physicalMeleeEnabled && !g_Config.useXboxGamepad && !g_firearmEquipped &&
                         (domTrig || offTrig);
    if (meleeSwingNow && !g_prevMeleeSwing && g_swingCooldownTimer <= 0.0f) {
        bool heavyHold = (dom.grip > 0.65f || dom.trigger > 0.55f);
        g_swingPulseTimer    = heavyHold ? 0.36f : 0.16f;
        g_swingCooldownTimer = 0.50f;
        g_combatAnimReleaseTimer = heavyHold ? 0.58f : 0.44f;
        float peakMetric = domTrig ? domSwingMetric : offSwingMetric;
        float amp = std::max(0.45f, std::min(0.90f, 0.40f + 0.15f * peakMetric));
        g_OpenXR.TriggerHaptic(domTrig ? domIdx : offIdx, amp, 0.045f, 150.0f);
    }
    g_prevMeleeSwing = meleeSwingNow;

    // Release arm IK smoothly during melee attacks, kicks, and scenery interactions so native combat/hatch animations execute cleanly
    bool meleeAtkBtn = !g_firearmEquipped && !g_Config.useXboxGamepad && IsVRButtonPressed(tr, g_Config.btnAttack);
    bool kickOrInteractBtn = !g_Config.useXboxGamepad &&
                             (IsVRButtonPressed(tr, g_Config.btnKick) || IsVRButtonPressed(tr, g_Config.btnInteractF));
    if (meleeAtkBtn || g_swingPulseTimer > 0.0f) {
        g_combatAnimReleaseTimer = std::max(g_combatAnimReleaseTimer, 0.44f);
    } else if (kickOrInteractBtn) {
        g_combatAnimReleaseTimer = std::max(g_combatAnimReleaseTimer, 0.35f);
    }

    if (!playerEnabledNow || !GameplayVR::IsInFppGameplay()) {
        g_armIkBlend = 0.0f;
        ResetArmIKTemporalState();
    } else if (g_combatAnimReleaseTimer > 0.0f) {
        g_armIkBlend = std::max(0.0f, g_armIkBlend - dtSec * 18.0f);
        if (g_armIkBlend <= 0.01f) {
            ResetArmIKTemporalState();
        }
    } else {
        g_armIkBlend = std::min(1.0f, g_armIkBlend + dtSec * 6.5f);
    }

    // 3. Manual Reloading State Machine
    if (!g_Config.manualReloadEnabled || !g_firearmEquipped || !g_localWFC) {
        g_reloadStage = ManualReloadStage::Idle;
        g_rackAnchorValid = false;
        g_prevSecBtn = dom.btnSecondary;
        return;
    }

    bool secPressedEdge = dom.btnSecondary && !g_prevSecBtn;
    g_prevSecBtn = dom.btnSecondary;

    // Distance between off-hand and dominant weapon grip/magwell
    float offToGunDist = (dom.poseValid && off.poseValid) ? Length(off.gripPos - dom.gripPos) : 99.0f;

    // Left hip / chest ammo pouch in head-yaw space
    float offPouchY = off.gripPos.y - tr.headPos.y;
    bool offInPouchZone = off.poseValid && (offPouchY < -0.20f) && (offPouchY > -0.95f) && (offToGunDist > 0.22f);

    switch (g_reloadStage) {
        case ManualReloadStage::Idle: {
            if (secPressedEdge && SafeCallCanReload(g_localWFC)) {
                g_reloadStage = ManualReloadStage::MagEjected;
                g_OpenXR.TriggerHaptic(domIdx, 0.65f, 0.045f, 140.0f);
            }
            break;
        }
        case ManualReloadStage::MagEjected: {
            // Grab fresh magazine from hip/chest pouch with off-hand grip
            if (offInPouchZone && off.grip > 0.55f) {
                g_reloadStage = ManualReloadStage::MagHeld;
                g_OpenXR.TriggerHaptic(offIdx, 0.55f, 0.04f, 160.0f);
            } else if (secPressedEdge && g_ammoInClip > 0) {
                // Allow quick chamber-cancel if mag wasn't empty
                g_reloadStage = ManualReloadStage::Idle;
            }
            break;
        }
        case ManualReloadStage::MagHeld: {
            if (off.grip < 0.25f) {
                // Dropped mag before inserting
                g_reloadStage = ManualReloadStage::MagEjected;
                break;
            }
            if (offToGunDist < 0.20f) {
                // Insert magazine into weapon magwell -> commit native ammo transfer!
                g_allowNativeReloadXfer.store(true);
                SafeCallReloadAmmoXfer(g_localWFC);
                SafeWriteWFCInt(g_localWFC, DideOffsets::GameDll::WFC::eReloadState, 0);
                g_allowNativeReloadXfer.store(false);

                g_OpenXR.TriggerHaptic(domIdx, 0.78f, 0.05f, 200.0f);
                g_OpenXR.TriggerHaptic(offIdx, 0.78f, 0.05f, 200.0f);

                if (g_Config.requireSlideRack) {
                    g_reloadStage = ManualReloadStage::MagInserted;
                    g_rackAnchorValid = false;
                } else {
                    g_reloadStage = ManualReloadStage::Idle;
                }
            }
            break;
        }
        case ManualReloadStage::MagInserted: {
            // Rack slide / pump / bolt by gripping near receiver & pulling backward along gun axis
            if (dom.poseValid && off.poseValid && offToGunDist < 0.24f && (off.grip > 0.50f || off.trigger > 0.50f)) {
                Vec3 rel = off.gripPos - dom.gripPos;
                Vec3 domFwdXr = Normalize(RotateVec(dom.gripQuat, { 0.0f, 0.0f, -1.0f }));
                if (!g_rackAnchorValid) {
                    g_rackAnchorValid = true;
                    g_rackStartLocalPos = rel;
                } else {
                    Vec3 pullVec = rel - g_rackStartLocalPos;
                    float pullBackDist = Dot(pullVec, domFwdXr * -1.0f);
                    float pullSpeed = Length(off.velMps);
                    if (pullBackDist >= 0.075f || (pullBackDist >= 0.04f && pullSpeed > 0.9f)) {
                        g_reloadStage = ManualReloadStage::Idle;
                        g_rackAnchorValid = false;
                        g_OpenXR.TriggerHaptic(domIdx, 0.92f, 0.06f, 220.0f);
                        g_OpenXR.TriggerHaptic(offIdx, 0.65f, 0.04f, 180.0f);
                    }
                }
            } else {
                g_rackAnchorValid = false;
            }
            break;
        }
    }
}

void TickAuto() {
    static ULONGLONG s_lastAutoMs = 0;
    ULONGLONG nowMs = GetTickCount64();
    if ((nowMs - g_lastUpdateStepMs.load()) < 5ull) return;
    float dt = (s_lastAutoMs == 0) ? (1.0f / 90.0f) : static_cast<float>(nowMs - s_lastAutoMs) * 0.001f;
    if (dt < 0.0005f) dt = 0.0005f;
    if (dt > 0.1f) dt = 0.1f;
    s_lastAutoMs = nowMs;
    UpdatePerFrame(dt);
}

GameplayVRStatus GetStatus() {
    GameplayVRStatus st{};
    st.hooksInstalled = g_hooksInstalled;
    st.firearmEquipped = g_firearmEquipped;
    st.inActiveReload = (g_reloadStage != ManualReloadStage::Idle);
    st.twoHandStabilized = g_twoHandLocked;
    st.ammoInClip = g_ammoInClip;
    st.magCapacity = g_magCapacity;
    st.manualStage = g_reloadStage;
    st.weaponYawRad = g_bodyYawRad;
    st.rightSwingSpeedMps = g_rightSwingMps;
    st.leftSwingSpeedMps = g_leftSwingMps;
    st.suppressGameReloadButton = ShouldSuppressGameReloadButton();
    st.menuOpen = g_vrMenuOpen;
    st.menuAboutOpen = g_vrMenuAboutOpen;
    st.menuSelectedIndex = g_vrMenuIndex;
    return st;
}

bool IsMenuOpen() {
    return g_vrMenuOpen;
}

int GetMenuPage() {
    return g_vrMenuPage;
}

int GetMenuSelectedIndex() {
    return g_vrMenuIndex;
}

bool IsMenuAboutOpen() {
    return g_vrMenuAboutOpen;
}

bool IsMenuBindCaptureActive() {
    return g_vrMenuBindCapture;
}

bool IsDirectInputsMgrActive() {
    return g_directInputsMgrActive.load();
}

bool IsInFppGameplay() {
    return (GetTickCount64() - g_lastFppUpdateMs) < 500ull;
}

bool IsInLiveFppHudHideAllowed() {
    return IsInFppGameplay() && g_playerInputEnabled.load();
}

bool IsFirearmEquipped() {
    return g_firearmEquipped;
}

void SetPhysicalCrouchActive(bool active) {
    g_physicalCrouchActive.store(active);
}

void RequestMenuEscapePulse() {
    g_escapePulseRequested.store(true);
}

float GetVRButtonAnalog(const VRFrameTracking& tr, int btnId) {
    switch (btnId) {
        case VRBtn_RightA:     return tr.hands[1].btnPrimary ? 1.0f : 0.0f;
        case VRBtn_RightB:     return tr.hands[1].btnSecondary ? 1.0f : 0.0f;
        case VRBtn_LeftX:      return tr.hands[0].btnPrimary ? 1.0f : 0.0f;
        case VRBtn_LeftY:      return tr.hands[0].btnSecondary ? 1.0f : 0.0f;
        case VRBtn_RightTrig:  return tr.hands[1].trigger;
        case VRBtn_LeftTrig:   return tr.hands[0].trigger;
        case VRBtn_RightGrip:  return tr.hands[1].grip;
        case VRBtn_LeftGrip:   return tr.hands[0].grip;
        case VRBtn_RightStick: return tr.hands[1].thumbClick ? 1.0f : 0.0f;
        default:               return 0.0f;
    }
}

bool IsVRButtonPressed(const VRFrameTracking& tr, int btnId) {
    switch (btnId) {
        case VRBtn_RightA:     return tr.hands[1].btnPrimary;
        case VRBtn_RightB:     return tr.hands[1].btnSecondary;
        case VRBtn_LeftX:      return tr.hands[0].btnPrimary;
        case VRBtn_LeftY:      return tr.hands[0].btnSecondary;
        case VRBtn_RightTrig:  return tr.hands[1].trigger > 0.55f;
        case VRBtn_LeftTrig:   return tr.hands[0].trigger > 0.55f;
        case VRBtn_RightGrip:  return tr.hands[1].grip > 0.55f;
        case VRBtn_LeftGrip:   return tr.hands[0].grip > 0.55f;
        case VRBtn_RightStick: return tr.hands[1].thumbClick;
        default:               return false;
    }
}

bool ShouldSuppressGameReloadButton() {
    return g_Config.enableVR && g_OpenXR.IsReady() && g_Config.manualReloadEnabled && g_firearmEquipped;
}

bool ShouldInjectAttackTrigger() {
    return g_swingPulseTimer > 0.0f;
}

bool ShouldInjectAltAction() {
    return false;
}

void OnXInputMenuCombo() {
    if (g_OpenXR.IsReady()) {
        g_OpenXR.Recenter();
    }
}

} // namespace GameplayVR
