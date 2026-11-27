#include <Windows.h>
#include <Xinput.h>
#include <MinHook.h>
#include "vr_config.h"
#include "openxr_d3d11.h"
#include "xinput_proxy.h"
#include "engine_hooks.h"
#include "gameplay_vr.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

namespace {

HMODULE g_hSelf = nullptr;
HMODULE g_hRealXInput = nullptr;
std::once_flag g_realInitOnce;
std::atomic<bool> g_shuttingDown{ false };
std::atomic<bool> g_hooksBootstrapped{ false };
HANDLE g_initThread = nullptr;

using FnXInputGetState          = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using FnXInputSetState          = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);
using FnXInputGetCapabilities   = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
using FnXInputEnable            = void(WINAPI*)(BOOL);
using FnXInputGetDSoundGuids    = DWORD(WINAPI*)(DWORD, GUID*, GUID*);
using FnXInputGetBatteryInfo    = DWORD(WINAPI*)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
using FnXInputGetKeystroke      = DWORD(WINAPI*)(DWORD, DWORD, PXINPUT_KEYSTROKE);
using FnXInputGetStateEx        = DWORD(WINAPI*)(DWORD, void*);
using FnXInputWaitGuide         = DWORD(WINAPI*)(DWORD, BOOL, LPVOID);
using FnXInputCancelGuide       = DWORD(WINAPI*)(DWORD);
using FnXInputPowerOff          = DWORD(WINAPI*)(DWORD);

FnXInputGetState        pGetState        = nullptr;
FnXInputSetState        pSetState        = nullptr;
FnXInputGetCapabilities pGetCaps         = nullptr;
FnXInputEnable          pEnable          = nullptr;
FnXInputGetDSoundGuids  pGetDSound       = nullptr;
FnXInputGetBatteryInfo  pGetBattery      = nullptr;
FnXInputGetKeystroke    pGetKeystroke    = nullptr;
FnXInputGetStateEx      pGetStateEx      = nullptr;
FnXInputWaitGuide       pWaitGuide       = nullptr;
FnXInputCancelGuide     pCancelGuide     = nullptr;
FnXInputPowerOff        pPowerOff        = nullptr;

void EnsureRealXInputLoaded() {
    std::call_once(g_realInitOnce, []() {
        char sysDir[MAX_PATH] = {};
        GetSystemDirectoryA(sysDir, MAX_PATH);
        std::string path = std::string(sysDir) + "\\xinput1_3.dll";
        g_hRealXInput = LoadLibraryA(path.c_str());
        if (!g_hRealXInput) return;

        pGetState     = reinterpret_cast<FnXInputGetState>(GetProcAddress(g_hRealXInput, "XInputGetState"));
        pSetState     = reinterpret_cast<FnXInputSetState>(GetProcAddress(g_hRealXInput, "XInputSetState"));
        pGetCaps      = reinterpret_cast<FnXInputGetCapabilities>(GetProcAddress(g_hRealXInput, "XInputGetCapabilities"));
        pEnable       = reinterpret_cast<FnXInputEnable>(GetProcAddress(g_hRealXInput, "XInputEnable"));
        pGetDSound    = reinterpret_cast<FnXInputGetDSoundGuids>(GetProcAddress(g_hRealXInput, "XInputGetDSoundAudioDeviceGuids"));
        pGetBattery   = reinterpret_cast<FnXInputGetBatteryInfo>(GetProcAddress(g_hRealXInput, "XInputGetBatteryInformation"));
        pGetKeystroke = reinterpret_cast<FnXInputGetKeystroke>(GetProcAddress(g_hRealXInput, "XInputGetKeystroke"));
        pGetStateEx   = reinterpret_cast<FnXInputGetStateEx>(GetProcAddress(g_hRealXInput, MAKEINTRESOURCEA(100)));
        pWaitGuide    = reinterpret_cast<FnXInputWaitGuide>(GetProcAddress(g_hRealXInput, MAKEINTRESOURCEA(101)));
        pCancelGuide  = reinterpret_cast<FnXInputCancelGuide>(GetProcAddress(g_hRealXInput, MAKEINTRESOURCEA(102)));
        pPowerOff     = reinterpret_cast<FnXInputPowerOff>(GetProcAddress(g_hRealXInput, MAKEINTRESOURCEA(103)));
    });
}

std::string GetModuleDirectory() {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(g_hSelf, buf, MAX_PATH);
    std::string s(buf);
    size_t pos = s.find_last_of("\\/");
    return (pos != std::string::npos) ? s.substr(0, pos) : ".";
}

std::string FormatAddrWithModule(uintptr_t addr) {
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &mod) && mod) {
        char modPath[MAX_PATH] = {};
        GetModuleFileNameA(mod, modPath, MAX_PATH);
        const char* baseName = std::strrchr(modPath, '\\');
        baseName = baseName ? (baseName + 1) : modPath;
        char buf[256] = {};
        snprintf(buf, sizeof(buf), "%s+0x%llX", baseName, (unsigned long long)(addr - reinterpret_cast<uintptr_t>(mod)));
        return buf;
    }
    char buf[64] = {};
    snprintf(buf, sizeof(buf), "0x%016llX", (unsigned long long)addr);
    return buf;
}

LONG WINAPI VRCrashLoggerVEH(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    // Ignore benign C++ / MSVC thread-name / RPC / CLR exceptions
    if (code == 0x406D1388 || code == 0xE06D7363 || code == DBG_PRINTEXCEPTION_C ||
        code == STATUS_BREAKPOINT || code == STATUS_SINGLE_STEP) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    static std::atomic<int> loggedCount{ 0 };
    if (loggedCount.fetch_add(1) < 3) {
        auto* ctx = ep->ContextRecord;
        std::string ripLoc = FormatAddrWithModule(ctx->Rip);
        LogVR("[CRASH] Exc=0x%08X Addr=%p at %s | RCX=0x%llX RDX=0x%llX R8=0x%llX RBX=0x%llX RSP=0x%llX",
              (unsigned)code, ep->ExceptionRecord->ExceptionAddress, ripLoc.c_str(),
              (unsigned long long)ctx->Rcx, (unsigned long long)ctx->Rdx,
              (unsigned long long)ctx->R8,  (unsigned long long)ctx->Rbx,
              (unsigned long long)ctx->Rsp);
        void* frames[16] = {};
        USHORT n = RtlCaptureStackBackTrace(0, 16, frames, nullptr);
        for (USHORT i = 0; i < n; ++i) {
            std::string loc = FormatAddrWithModule(reinterpret_cast<uintptr_t>(frames[i]));
            LogVR("[CRASH]   frame[%2u]: %s", (unsigned)i, loc.c_str());
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI VRBootstrapThread(LPVOID) {
    std::string dir = GetModuleDirectory();
    std::string iniPath = dir + "\\dide_vr.ini";
    LoadVRConfig(iniPath.c_str());
    LogVR("[Bootstrap] xinput1_3.dll VR proxy attached in %s (EnableVR=%d)", dir.c_str(), g_Config.enableVR ? 1 : 0);

    AddVectoredExceptionHandler(1, VRCrashLoggerVEH);

    if (!g_Config.enableVR) {
        LogVR("[Bootstrap] EnableVR=0 in dide_vr.ini; staying inactive.");
        return 0;
    }

    MH_STATUS mh = MH_Initialize();
    LogVR("[Bootstrap] MH_Initialize -> %d", (int)mh);

    // Hook engine_x64_rwdi.dll as early as possible (before ApplyVideoInit skips COculusHelper::Init),
    // then hook gamedll_x64_rwdi.dll and IDXGISwapChain::Present once rd3d11 finishes creating SwapChain.
    bool engineHooked = false;
    bool gameHooked   = false;
    for (int i = 0; i < 3000 && !g_shuttingDown.load(); ++i) {
        if (!engineHooked && GetModuleHandleA("engine_x64_rwdi.dll")) {
            engineHooked = EngineHooks::InstallEngineAndDX11Hooks();
        }
        if (engineHooked && !gameHooked && GetModuleHandleA("gamedll_x64_rwdi.dll")) {
            LogVR("[Bootstrap] gamedll_x64_rwdi.dll detected, installing GameplayVR hooks...");
            gameHooked = GameplayVR::InstallHooks();
        }
        if (engineHooked && GetModuleHandleA("rd3d11_x64_rwdi.dll")) {
            EngineHooks::HookSwapChainPresentIfReady();
        }
        if (engineHooked && gameHooked && !g_hooksBootstrapped.load()) {
            g_hooksBootstrapped.store(true);
            LogVR("[Bootstrap] All Engine and Gameplay VR hooks active.");
        }
        Sleep(10);
    }
    return 0;
}

// Per-frame VR controller -> XINPUT_STATE state
std::mutex g_xrInputMutex;
ULONGLONG g_lastTickMs = 0;
DWORD g_virtualPacket = 1;
WORD g_lastButtons = 0;
bool g_menuHeld = false;
ULONGLONG g_menuHoldStartMs = 0;
bool g_menuRecenteredThisHold = false;
bool g_f8Prev = false;

SHORT FloatAxisToShort(float v) {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return static_cast<SHORT>(v * 32767.0f);
}

BYTE FloatTriggerToByte(float v) {
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return static_cast<BYTE>(v * 255.0f);
}

void UpdateVRGameplayAndSynthesizeXInput(XINPUT_STATE* pState) {
    if (!pState) return;
    std::lock_guard<std::mutex> lock(g_xrInputMutex);

    if (g_hooksBootstrapped.load() && EngineHooks::IsEngineReady()) {
        EngineHooks::HookSwapChainPresentIfReady();
    }

    ULONGLONG nowMs = GetTickCount64();
    float dt = (g_lastTickMs == 0) ? (1.0f / 90.0f) : static_cast<float>(nowMs - g_lastTickMs) * 0.001f;
    if (dt < 0.0005f) dt = 0.0005f;
    if (dt > 0.1f) dt = 0.1f;
    g_lastTickMs = nowMs;

    bool f8Down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (f8Down && !g_f8Prev && g_OpenXR.IsReady()) {
        g_OpenXR.Recenter();
        g_OpenXR.TriggerHaptic(0, 0.5f, 0.04f, 160.0f);
        g_OpenXR.TriggerHaptic(1, 0.5f, 0.04f, 160.0f);
    }
    g_f8Prev = f8Down;

    GameplayVR::UpdatePerFrame(dt);

    if (!g_Config.enableVR || !g_OpenXR.IsReady()) return;

    VRFrameTracking tr{};
    g_OpenXR.GetTrackingSnapshot(tr, nullptr);
    if (!tr.valid && !tr.hands[0].active && !tr.hands[1].active) return;

    int domIdx = g_Config.leftHanded ? 0 : 1;
    int offIdx = g_Config.leftHanded ? 1 : 0;
    const VRControllerState& dom = tr.hands[domIdx];
    const VRControllerState& off = tr.hands[offIdx];
    const VRControllerState& leftCtl = tr.hands[0];

    // Hold Left Menu for >= 0.65s to recenter headset & seated/standing baseline;
    // quick tap sends Start (Pause menu).
    bool emitStartPulse = false;
    if (leftCtl.btnMenu) {
        if (!g_menuHeld) {
            g_menuHeld = true;
            g_menuHoldStartMs = nowMs;
            g_menuRecenteredThisHold = false;
        } else if (!g_menuRecenteredThisHold && (nowMs - g_menuHoldStartMs) >= 650) {
            g_OpenXR.Recenter();
            g_OpenXR.GetTrackingSnapshot(tr, nullptr);
            g_OpenXR.TriggerHaptic(0, 0.65f, 0.05f, 180.0f);
            g_OpenXR.TriggerHaptic(1, 0.65f, 0.05f, 180.0f);
            g_menuRecenteredThisHold = true;
        }
    } else if (g_menuHeld) {
        if (!g_menuRecenteredThisHold) {
            emitStartPulse = true;
            GameplayVR::RequestMenuEscapePulse();
        }
        g_menuHeld = false;
    }

    bool physicalCrouch = tr.valid && GameplayVR::IsInFppGameplay() &&
                          (g_Config.crouchHeightDeltaM > 0.05f) &&
                          (tr.headPos.y <= -g_Config.crouchHeightDeltaM);
    GameplayVR::GameplayVRStatus st = GameplayVR::GetStatus();
    GameplayVR::SetPhysicalCrouchActive(!st.menuOpen && physicalCrouch);

    if (st.menuOpen) {
        // Suppress game controller inputs while the VR Config popup menu is open
        pState->Gamepad = {};
        ++g_virtualPacket;
        pState->dwPacketNumber = g_virtualPacket;
        return;
    }

    if (g_Config.useXboxGamepad) {
        // Pass through physical Xbox Gamepad state untouched (only allow left Quest stick click to open VR Menu)
        ++g_virtualPacket;
        pState->dwPacketNumber = g_virtualPacket;
        return;
    }

    WORD btns = pState->Gamepad.wButtons;

    // Movement thumbstick (off-hand stick = Left Thumbstick X/Y)
    if (std::fabs(off.thumbX) > g_Config.thumbstickDeadzone) {
        pState->Gamepad.sThumbLX = FloatAxisToShort(off.thumbX);
    }
    if (std::fabs(off.thumbY) > g_Config.thumbstickDeadzone) {
        pState->Gamepad.sThumbLY = FloatAxisToShort(off.thumbY);
    }
    // Note: Left Thumbstick Click opens the VR Configuration Menu, so do not forward it as XINPUT_GAMEPAD_LEFT_THUMB.

    {
        static int s_stickLogs = 0;
        if (s_stickLogs < 20 && (std::fabs(off.thumbX) > 0.2f || std::fabs(off.thumbY) > 0.2f ||
                                 std::fabs(dom.thumbX) > 0.2f || std::fabs(dom.thumbY) > 0.2f)) {
            ++s_stickLogs;
            LogVR("[XInput] Stick L=(%.2f,%.2f) R=(%.2f,%.2f) -> sThumbLX=%d sThumbLY=%d dz=%.2f offAct=%d",
                  tr.hands[0].thumbX, tr.hands[0].thumbY, tr.hands[1].thumbX, tr.hands[1].thumbY,
                  (int)pState->Gamepad.sThumbLX, (int)pState->Gamepad.sThumbLY,
                  g_Config.thumbstickDeadzone, off.active ? 1 : 0);
        }
    }

    bool fppGameplay = GameplayVR::IsInFppGameplay();
    bool directInputsMgr = GameplayVR::IsDirectInputsMgrActive();

    if (directInputsMgr && fppGameplay) {
        // Configurable action buttons (Interact F, Attack, Aim, Jump, Crouch, Kick, Sprint, Weapon Wheel)
        // are dispatched natively via InputsManagerDI on the main game thread to prevent double-firing.
    } else if (!fppGameplay) {
        // Dead Island Main Menu / Pause Menu / Inventory / Workbench navigation:
        // Always use standard Quest 3 button layout regardless of gameplay action rebinds.
        if (tr.hands[1].btnPrimary)     btns |= XINPUT_GAMEPAD_A;
        if (tr.hands[1].btnSecondary)   btns |= XINPUT_GAMEPAD_B;
        if (tr.hands[0].btnPrimary)     btns |= XINPUT_GAMEPAD_X;
        if (tr.hands[0].btnSecondary)   btns |= XINPUT_GAMEPAD_Y;
        if (tr.hands[1].grip > 0.55f)   btns |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
        if (tr.hands[0].grip > 0.55f)   btns |= XINPUT_GAMEPAD_LEFT_SHOULDER;
        BYTE rt = FloatTriggerToByte(tr.hands[1].trigger);
        BYTE lt = FloatTriggerToByte(tr.hands[0].trigger);
        if (rt > pState->Gamepad.bRightTrigger) pState->Gamepad.bRightTrigger = rt;
        if (lt > pState->Gamepad.bLeftTrigger)  pState->Gamepad.bLeftTrigger = lt;
    } else {
        // Fallback when FPP gameplay is active before InputsManagerDI initializes
        BYTE rt = FloatTriggerToByte(GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAttack));
        if (GameplayVR::ShouldInjectAttackTrigger()) {
            rt = 255;
        }
        if (rt > pState->Gamepad.bRightTrigger) pState->Gamepad.bRightTrigger = rt;

        if (!(st.inActiveReload && st.manualStage == GameplayVR::ManualReloadStage::MagInserted)) {
            BYTE lt = FloatTriggerToByte(GameplayVR::GetVRButtonAnalog(tr, g_Config.btnAim));
            if (lt > pState->Gamepad.bLeftTrigger) pState->Gamepad.bLeftTrigger = lt;
        }

        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnJump))        btns |= XINPUT_GAMEPAD_A;
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnInteractF))   btns |= XINPUT_GAMEPAD_X;
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnWeaponWheel)) btns |= XINPUT_GAMEPAD_RIGHT_SHOULDER;

        if ((GameplayVR::IsVRButtonPressed(tr, g_Config.btnCrouch) && !st.suppressGameReloadButton) || physicalCrouch) {
            btns |= XINPUT_GAMEPAD_RIGHT_THUMB;
        }

        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnKick) && !st.twoHandStabilized && !st.inActiveReload) {
            btns |= XINPUT_GAMEPAD_LEFT_SHOULDER;
        }

        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnSprint)) {
            btns |= XINPUT_GAMEPAD_LEFT_THUMB;
        }
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnFlashlight)) {
            btns |= XINPUT_GAMEPAD_DPAD_DOWN;
        }
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnHeal) ||
            GameplayVR::IsVRButtonPressed(tr, g_Config.btnFury)) {
            btns |= XINPUT_GAMEPAD_B;
        }
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnReload) ||
            GameplayVR::IsVRButtonPressed(tr, g_Config.btnDropItem)) {
            btns |= XINPUT_GAMEPAD_Y;
        }
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnInventory)) {
            btns |= XINPUT_GAMEPAD_DPAD_UP;
        }
        if (GameplayVR::IsVRButtonPressed(tr, g_Config.btnMap)) {
            btns |= XINPUT_GAMEPAD_BACK;
        }
        static bool s_prevNextWepFallback = false;
        static int  s_nextWepFallbackFrames = 0;
        bool nextWepNow = GameplayVR::IsVRButtonPressed(tr, g_Config.btnNextWeapon);
        if (nextWepNow && !s_prevNextWepFallback) {
            s_nextWepFallbackFrames = 3;
        }
        s_prevNextWepFallback = nextWepNow;
        if (s_nextWepFallbackFrames > 0) {
            btns |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
            --s_nextWepFallbackFrames;
        }
    }

    // Dominant thumbstick vertical flick -> DPad Up/Down (Flashlight / Heal quick slots & Menus)
    if (dom.thumbY > 0.65f && std::fabs(dom.thumbX) < 0.45f) {
        btns |= XINPUT_GAMEPAD_DPAD_UP;
    } else if (dom.thumbY < -0.65f && std::fabs(dom.thumbX) < 0.45f) {
        btns |= XINPUT_GAMEPAD_DPAD_DOWN;
    }

    if (emitStartPulse) {
        btns |= XINPUT_GAMEPAD_START;
    }

    // Forward smooth turn on dominant stick into native sThumbRX so CPlayer character body
    // and walking direction rotate seamlessly alongside the camera. Keep sThumbRY = 0 so head pitch
    // stays 100% physical 6DOF without flatscreen stick drift.
    if (!g_Config.snapTurn && std::fabs(dom.thumbX) > g_Config.thumbstickDeadzone) {
        pState->Gamepad.sThumbRX = FloatAxisToShort(dom.thumbX);
    } else if (g_Config.snapTurn && dom.active) {
        pState->Gamepad.sThumbRX = 0;
    }
    pState->Gamepad.sThumbRY = 0;

    pState->Gamepad.wButtons = btns;

    // Chrome Engine 6's CInputDevice::CommitStates (0x1802f4130) swaps two internal state trees each frame
    // and only emits OnAxis (edi=3 -> 0x1802f502a/0x1802f51fa) when oldFloat != newFloat AND
    // CXInputDevice::Update (0x1802f8c13) sees a new dwPacketNumber. Toggle 1 LSB on non-zero analog
    // axes and increment dwPacketNumber every poll so continuous stick/trigger input emits OnAxis every frame.
    static uint32_t s_parity = 0;
    ++s_parity;
    const SHORT sBit = static_cast<SHORT>(s_parity & 1u);
    const BYTE  bBit = static_cast<BYTE>(s_parity & 1u);
    auto jitterShort = [sBit](SHORT& v) {
        if (v != 0) v = static_cast<SHORT>((v & ~1) | sBit);
    };
    auto jitterByte = [bBit](BYTE& v) {
        if (v != 0) v = static_cast<BYTE>((v & ~1) | bBit);
    };
    jitterShort(pState->Gamepad.sThumbLX);
    jitterShort(pState->Gamepad.sThumbLY);
    jitterShort(pState->Gamepad.sThumbRX);
    jitterShort(pState->Gamepad.sThumbRY);
    jitterByte(pState->Gamepad.bLeftTrigger);
    jitterByte(pState->Gamepad.bRightTrigger);

    ++g_virtualPacket;
    pState->dwPacketNumber = g_virtualPacket;
}

} // namespace

DWORD WINAPI VR_Direct_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    static bool s_loggedAny = false;
    if (!s_loggedAny) {
        s_loggedAny = true;
        LogVR("[XInput] VR_Direct_XInputGetState FIRST CALL (idx=%u pState=%p enableVR=%d)",
              (unsigned)dwUserIndex, pState, g_Config.enableVR ? 1 : 0);
    }
    EnsureRealXInputLoaded();
    DWORD res = ERROR_DEVICE_NOT_CONNECTED;
    if (pGetState) {
        res = pGetState(dwUserIndex, pState);
        if (dwUserIndex == 0 && res != ERROR_SUCCESS && g_Config.enableVR) {
            for (DWORD alt = 1; alt < 4 && res != ERROR_SUCCESS; ++alt) {
                res = pGetState(alt, pState);
            }
        }
    }
    if (res != ERROR_SUCCESS && pState) {
        std::memset(pState, 0, sizeof(XINPUT_STATE));
    }
    if (dwUserIndex == 0 && pState && g_Config.enableVR) {
        {
            static unsigned s_calls = 0;
            ++s_calls;
            if ((s_calls % 600) == 1 && s_calls < 20000) {
                VRFrameTracking t{};
                g_OpenXR.GetTrackingSnapshot(t, nullptr);
                LogVR("[XInput] Poll#%u realRes=%lu ready=%d valid=%d L(act=%d pose=%d th=%.2f,%.2f) R(act=%d pose=%d th=%.2f,%.2f trig=%.2f) realBtn=0x%04X",
                      s_calls, (unsigned long)res, g_OpenXR.IsReady() ? 1 : 0, t.valid ? 1 : 0,
                      t.hands[0].active ? 1 : 0, t.hands[0].poseValid ? 1 : 0, t.hands[0].thumbX, t.hands[0].thumbY,
                      t.hands[1].active ? 1 : 0, t.hands[1].poseValid ? 1 : 0, t.hands[1].thumbX, t.hands[1].thumbY,
                      t.hands[1].trigger, (unsigned)pState->Gamepad.wButtons);
            }
        }
        static bool s_loggedPoll = false;
        if (!s_loggedPoll) {
            s_loggedPoll = true;
            HMODULE hEng = GetModuleHandleA("engine_x64_rwdi.dll");
            uint8_t disableIn = hEng ? *reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(hEng) + 0x00A4DD04) : 255;
            LogVR("[XInput] First Direct XInputGetState(0) polled (OpenXRReady=%d, g_bDisableInput=%u)",
                  g_OpenXR.IsReady() ? 1 : 0, (unsigned)disableIn);
        }
        UpdateVRGameplayAndSynthesizeXInput(pState);
        static bool s_loggedActive = false;
        if (!s_loggedActive && g_OpenXR.IsReady()) {
            const auto& tr = g_OpenXR.GetTracking();
            if (tr.hands[0].active || tr.hands[1].active || tr.hands[0].poseValid || tr.hands[1].poseValid) {
                s_loggedActive = true;
                LogVR("[XInput] OpenXR controllers active (L: act=%d pose=%d thumb=%.2f,%.2f | R: act=%d pose=%d trig=%.2f)",
                      tr.hands[0].active ? 1 : 0, tr.hands[0].poseValid ? 1 : 0, tr.hands[0].thumbX, tr.hands[0].thumbY,
                      tr.hands[1].active ? 1 : 0, tr.hands[1].poseValid ? 1 : 0, tr.hands[1].trigger);
            }
        }
        return ERROR_SUCCESS;
    }
    return res;
}

DWORD WINAPI VR_Direct_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    EnsureRealXInputLoaded();
    if (dwUserIndex == 0 && pVibration && g_Config.enableVR && g_OpenXR.IsReady()) {
        float lAmp = static_cast<float>(pVibration->wLeftMotorSpeed) / 65535.0f;
        float rAmp = static_cast<float>(pVibration->wRightMotorSpeed) / 65535.0f;
        if (lAmp > 0.05f) g_OpenXR.TriggerHaptic(0, lAmp * 0.6f, 0.03f, 140.0f);
        if (rAmp > 0.05f) g_OpenXR.TriggerHaptic(1, rAmp * 0.6f, 0.03f, 160.0f);
    }
    if (pSetState) return pSetState(dwUserIndex, pVibration);
    return ERROR_SUCCESS;
}

DWORD WINAPI VR_Direct_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities) {
    EnsureRealXInputLoaded();
    if (pGetCaps) {
        DWORD res = pGetCaps(dwUserIndex, dwFlags, pCapabilities);
        if (res == ERROR_SUCCESS) return res;
    }
    if (dwUserIndex == 0 && pCapabilities && g_Config.enableVR) {
        std::memset(pCapabilities, 0, sizeof(XINPUT_CAPABILITIES));
        pCapabilities->Type = XINPUT_DEVTYPE_GAMEPAD;
        pCapabilities->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
        pCapabilities->Flags = XINPUT_CAPS_FFB_SUPPORTED;
        pCapabilities->Gamepad.wButtons = 0xF3FF;
        pCapabilities->Gamepad.bLeftTrigger = 0xFF;
        pCapabilities->Gamepad.bRightTrigger = 0xFF;
        pCapabilities->Gamepad.sThumbLX = 32767;
        pCapabilities->Gamepad.sThumbLY = 32767;
        pCapabilities->Gamepad.sThumbRX = 32767;
        pCapabilities->Gamepad.sThumbRY = 32767;
        pCapabilities->Vibration.wLeftMotorSpeed = 0xFFFF;
        pCapabilities->Vibration.wRightMotorSpeed = 0xFFFF;
        return ERROR_SUCCESS;
    }
    return ERROR_DEVICE_NOT_CONNECTED;
}

// ---------------------------------------------------------------------------
// Exported XInput 1.3 Proxy Entrypoints
// ---------------------------------------------------------------------------
extern "C" {

DWORD WINAPI Proxy_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    return VR_Direct_XInputGetState(dwUserIndex, pState);
}

DWORD WINAPI Proxy_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    return VR_Direct_XInputSetState(dwUserIndex, pVibration);
}

DWORD WINAPI Proxy_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities) {
    return VR_Direct_XInputGetCapabilities(dwUserIndex, dwFlags, pCapabilities);
}

void WINAPI Proxy_XInputEnable(BOOL enable) {
    EnsureRealXInputLoaded();
    if (pEnable) pEnable(enable);
}

DWORD WINAPI Proxy_XInputGetDSoundAudioDeviceGuids(DWORD dwUserIndex, GUID* pRender, GUID* pCapture) {
    EnsureRealXInputLoaded();
    if (pGetDSound) return pGetDSound(dwUserIndex, pRender, pCapture);
    return ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType, XINPUT_BATTERY_INFORMATION* pBattery) {
    EnsureRealXInputLoaded();
    if (pGetBattery) return pGetBattery(dwUserIndex, devType, pBattery);
    return ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI Proxy_XInputGetKeystroke(DWORD dwUserIndex, DWORD dwReserved, PXINPUT_KEYSTROKE pKeystroke) {
    EnsureRealXInputLoaded();
    if (pGetKeystroke) return pGetKeystroke(dwUserIndex, dwReserved, pKeystroke);
    return ERROR_EMPTY;
}

DWORD WINAPI Proxy_XInputGetStateEx(DWORD dwUserIndex, void* pState) {
    EnsureRealXInputLoaded();
    DWORD res = ERROR_DEVICE_NOT_CONNECTED;
    if (pGetStateEx) {
        res = pGetStateEx(dwUserIndex, pState);
    } else if (pGetState) {
        res = pGetState(dwUserIndex, reinterpret_cast<XINPUT_STATE*>(pState));
    }
    if (res != ERROR_SUCCESS && pState) {
        std::memset(pState, 0, sizeof(XINPUT_STATE));
    }
    if (dwUserIndex == 0 && pState && g_Config.enableVR) {
        UpdateVRGameplayAndSynthesizeXInput(reinterpret_cast<XINPUT_STATE*>(pState));
        if (g_OpenXR.IsReady()) {
            return ERROR_SUCCESS;
        }
    }
    return res;
}

DWORD WINAPI Proxy_XInputWaitForGuideButton(DWORD dwUserIndex, BOOL dwFlag, LPVOID pVoid) {
    EnsureRealXInputLoaded();
    if (pWaitGuide) return pWaitGuide(dwUserIndex, dwFlag, pVoid);
    return ERROR_SUCCESS;
}

DWORD WINAPI Proxy_XInputCancelGuideButtonWait(DWORD dwUserIndex) {
    EnsureRealXInputLoaded();
    if (pCancelGuide) return pCancelGuide(dwUserIndex);
    return ERROR_SUCCESS;
}

DWORD WINAPI Proxy_XInputPowerOffController(DWORD dwUserIndex) {
    EnsureRealXInputLoaded();
    if (pPowerOff) return pPowerOff(dwUserIndex);
    return ERROR_SUCCESS;
}

} // extern "C"

BOOL WINAPI DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_hSelf = hModule;
        DisableThreadLibraryCalls(hModule);
        g_initThread = CreateThread(nullptr, 0, VRBootstrapThread, nullptr, 0, nullptr);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        g_shuttingDown.store(true);
        if (g_initThread) {
            WaitForSingleObject(g_initThread, 500);
            CloseHandle(g_initThread);
            g_initThread = nullptr;
        }
        GameplayVR::Uninstall();
        EngineHooks::Uninstall();
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        CloseVRLog();
        if (g_hRealXInput) {
            FreeLibrary(g_hRealXInput);
            g_hRealXInput = nullptr;
        }
    }
    return TRUE;
}
