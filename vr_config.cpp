#include "vr_config.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

VRConfig g_Config;

static FILE* g_LogFile = nullptr;
static std::mutex g_LogMutex;
static std::string g_IniPath;

void LogVR(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (!g_LogFile) {
        char modPath[MAX_PATH] = {};
        HMODULE hm = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&LogVR), &hm);
        if (hm) GetModuleFileNameA(hm, modPath, MAX_PATH);
        std::string p(modPath);
        auto slash = p.find_last_of("\\/");
        std::string logPath = (slash != std::string::npos ? p.substr(0, slash + 1) : "") + "dide_vr.log";
        g_LogFile = fopen(logPath.c_str(), "w");
    }
    if (g_LogFile) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_LogFile, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list args;
        va_start(args, fmt);
        vfprintf(g_LogFile, fmt, args);
        va_end(args);
        fprintf(g_LogFile, "\n");
        fflush(g_LogFile);
    }
}

void CloseVRLog() {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (g_LogFile) {
        fclose(g_LogFile);
        g_LogFile = nullptr;
    }
}

const char* GetVRButtonName(int btnId) {
    switch (btnId) {
        case VRBtn_RightA:     return "RIGHT A";
        case VRBtn_RightB:     return "RIGHT B";
        case VRBtn_LeftX:      return "LEFT X";
        case VRBtn_LeftY:      return "LEFT Y";
        case VRBtn_RightTrig:  return "R-TRIGGER";
        case VRBtn_LeftTrig:   return "L-TRIGGER";
        case VRBtn_RightGrip:  return "R-GRIP";
        case VRBtn_LeftGrip:   return "L-GRIP";
        case VRBtn_RightStick: return "R-STICK CLK";
        case VRBtn_None:       return "UNBOUND";
        default:               return "UNKNOWN";
    }
}

static bool ReadBool(const char* sec, const char* key, bool def, const char* path) {
    char buf[32] = {};
    GetPrivateProfileStringA(sec, key, def ? "1" : "0", buf, sizeof(buf), path);
    return buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y' || buf[0] == 'Y';
}

static int ReadInt(const char* sec, const char* key, int def, const char* path) {
    return static_cast<int>(GetPrivateProfileIntA(sec, key, def, path));
}

static int ClampBtn(int v) {
    if (v < 0 || v >= VRBtn_Count) return VRBtn_None;
    return v;
}

static float ReadFloat(const char* sec, const char* key, float def, const char* path) {
    char buf[64] = {};
    char defStr[64] = {};
    snprintf(defStr, sizeof(defStr), "%.4f", def);
    GetPrivateProfileStringA(sec, key, defStr, buf, sizeof(buf), path);
    return static_cast<float>(atof(buf));
}

void LoadVRConfig(const char* iniPath) {
    if (iniPath) g_IniPath = iniPath;
    if (GetFileAttributesA(iniPath) == INVALID_FILE_ATTRIBUTES) {
        SaveVRConfig();
    }

    g_Config.enableVR               = ReadBool ("General",  "EnableVR",               g_Config.enableVR,               iniPath);
    g_Config.renderScale            = ReadFloat("General",  "RenderScale",            g_Config.renderScale,            iniPath);
    g_Config.worldScale             = ReadFloat("General",  "WorldScale",             g_Config.worldScale,             iniPath);
    g_Config.eyeHeightOffsetM       = ReadFloat("General",  "EyeHeightOffsetM",       g_Config.eyeHeightOffsetM,       iniPath);
    g_Config.showSpectatorMirror    = ReadBool ("General",  "ShowSpectatorMirror",    g_Config.showSpectatorMirror,    iniPath);
    g_Config.showGameHud            = ReadBool ("General",  "ShowGameHud",            g_Config.showGameHud,            iniPath);
    g_Config.hideCrosshair2D        = ReadBool ("General",  "HideCrosshair2D",        g_Config.hideCrosshair2D,        iniPath);
    g_Config.showLaserSight         = ReadBool ("General",  "ShowLaserSight",         g_Config.showLaserSight,         iniPath);
    g_Config.hideHeadArmsClipping   = ReadBool ("General",  "HideHeadArmsClipping",   g_Config.hideHeadArmsClipping,   iniPath);

    g_Config.useXboxGamepad         = ReadBool ("Controls", "UseXboxGamepad",         g_Config.useXboxGamepad,         iniPath);
    g_Config.motionControlsEnabled  = ReadBool ("Controls", "MotionControls",         g_Config.motionControlsEnabled,  iniPath);
    g_Config.handsMode              = ReadInt  ("Controls", "HandsMode",              g_Config.motionControlsEnabled ? 1 : 0, iniPath);
    if (g_Config.handsMode < 0 || g_Config.handsMode > 2) g_Config.handsMode = g_Config.motionControlsEnabled ? 1 : 0;
    g_Config.motionControlsEnabled  = (g_Config.handsMode != 0);
    g_Config.leftHanded             = ReadBool ("Controls", "LeftHanded",             g_Config.leftHanded,             iniPath);
    g_Config.snapTurn               = ReadBool ("Controls", "SnapTurn",               g_Config.snapTurn,               iniPath);
    g_Config.snapTurnAngleDeg       = ReadFloat("Controls", "SnapTurnAngleDeg",       g_Config.snapTurnAngleDeg,       iniPath);
    g_Config.smoothTurnSpeedDegSec  = ReadFloat("Controls", "SmoothTurnSpeedDegSec",  g_Config.smoothTurnSpeedDegSec,  iniPath);
    g_Config.thumbstickDeadzone     = ReadFloat("Controls", "ThumbstickDeadzone",     g_Config.thumbstickDeadzone,     iniPath);
    g_Config.crouchHeightDeltaM     = ReadFloat("Controls", "CrouchHeightDeltaM",     g_Config.crouchHeightDeltaM,     iniPath);

    g_Config.manualReloadEnabled    = ReadBool ("Weapons",  "ManualReloadEnabled",    g_Config.manualReloadEnabled,    iniPath);
    g_Config.requireSlideRack       = ReadBool ("Weapons",  "RequireSlideRack",       g_Config.requireSlideRack,       iniPath);
    g_Config.physicalMeleeEnabled   = ReadBool ("Weapons",  "PhysicalMeleeEnabled",   g_Config.physicalMeleeEnabled,   iniPath);
    g_Config.meleeSwingThresholdMps = ReadFloat("Weapons",  "MeleeSwingThresholdMps", g_Config.meleeSwingThresholdMps, iniPath);
    g_Config.weaponPitchOffsetDeg   = ReadFloat("Weapons",  "WeaponPitchOffsetDeg",   g_Config.weaponPitchOffsetDeg,   iniPath);
    g_Config.weaponOffsetX          = ReadFloat("Weapons",  "WeaponOffsetX",          g_Config.weaponOffsetX,          iniPath);
    g_Config.weaponOffsetY          = ReadFloat("Weapons",  "WeaponOffsetY",          g_Config.weaponOffsetY,          iniPath);
    g_Config.weaponOffsetZ          = ReadFloat("Weapons",  "WeaponOffsetZ",          g_Config.weaponOffsetZ,          iniPath);

    bool hasButtonMap = (static_cast<int>(GetPrivateProfileIntA("ButtonMap", "BtnInteractF", -1, iniPath)) >= 0);
    g_Config.btnInteractF           = ClampBtn(ReadInt("ButtonMap", "BtnInteractF",   g_Config.btnInteractF,   iniPath));
    g_Config.btnAttack              = ClampBtn(ReadInt("ButtonMap", "BtnAttack",      g_Config.btnAttack,      iniPath));
    g_Config.btnAim                 = ClampBtn(ReadInt("ButtonMap", "BtnAim",         g_Config.btnAim,         iniPath));
    g_Config.btnJump                = ClampBtn(ReadInt("ButtonMap", "BtnJump",        g_Config.btnJump,        iniPath));
    g_Config.btnCrouch              = ClampBtn(ReadInt("ButtonMap", "BtnCrouch",      g_Config.btnCrouch,      iniPath));
    g_Config.btnKick                = ClampBtn(ReadInt("ButtonMap", "BtnKick",        g_Config.btnKick,        iniPath));
    g_Config.btnSprint              = ClampBtn(ReadInt("ButtonMap", "BtnSprint",      g_Config.btnSprint,      iniPath));
    g_Config.btnWeaponWheel         = ClampBtn(ReadInt("ButtonMap", "BtnWeaponWheel", g_Config.btnWeaponWheel, iniPath));
    g_Config.btnFlashlight          = ClampBtn(ReadInt("ButtonMap", "BtnFlashlight",  g_Config.btnFlashlight,  iniPath));
    g_Config.btnNextWeapon          = ClampBtn(ReadInt("ButtonMap", "BtnNextWeapon",  g_Config.btnNextWeapon,  iniPath));
    g_Config.btnHeal                = ClampBtn(ReadInt("ButtonMap", "BtnHeal",        g_Config.btnHeal,        iniPath));
    g_Config.btnFury                = ClampBtn(ReadInt("ButtonMap", "BtnFury",        g_Config.btnFury,        iniPath));
    g_Config.btnReload              = ClampBtn(ReadInt("ButtonMap", "BtnReload",      g_Config.btnReload,      iniPath));
    g_Config.btnDropItem            = ClampBtn(ReadInt("ButtonMap", "BtnDropItem",    g_Config.btnDropItem,    iniPath));
    g_Config.btnInventory           = ClampBtn(ReadInt("ButtonMap", "BtnInventory",   g_Config.btnInventory,   iniPath));
    g_Config.btnMap                 = ClampBtn(ReadInt("ButtonMap", "BtnMap",         g_Config.btnMap,         iniPath));

    if (g_Config.renderScale < 0.5f) g_Config.renderScale = 0.5f;
    if (g_Config.renderScale > 2.0f) g_Config.renderScale = 2.0f;
    if (g_Config.eyeHeightOffsetM < -0.30f) g_Config.eyeHeightOffsetM = -0.30f;
    if (g_Config.eyeHeightOffsetM >  0.40f) g_Config.eyeHeightOffsetM =  0.40f;

    if (!hasButtonMap) {
        SaveVRConfig();
    }

    // Resolve conflicting bindings (two actions on one button fire together and cancel
    // each other, e.g. Interact + WeaponWheel). Core actions keep their default button.
    {
        int* f[16] = { &g_Config.btnInteractF, &g_Config.btnAttack, &g_Config.btnAim, &g_Config.btnJump,
                       &g_Config.btnCrouch, &g_Config.btnKick, &g_Config.btnSprint, &g_Config.btnWeaponWheel,
                       &g_Config.btnFlashlight, &g_Config.btnNextWeapon, &g_Config.btnHeal, &g_Config.btnFury,
                       &g_Config.btnReload, &g_Config.btnDropItem, &g_Config.btnInventory, &g_Config.btnMap };
        const int def[16] = { VRBtn_LeftX, VRBtn_RightTrig, VRBtn_LeftTrig, VRBtn_RightA,
                              VRBtn_RightB, VRBtn_LeftGrip, VRBtn_RightGrip, VRBtn_LeftY,
                              VRBtn_RightStick, VRBtn_None, VRBtn_None, VRBtn_None,
                              VRBtn_None, VRBtn_None, VRBtn_None, VRBtn_None };
        bool changed = false;
        for (int i = 0; i < 16; ++i) {
            if (*f[i] == VRBtn_None) continue;
            for (int j = i + 1; j < 16; ++j) {
                if (*f[j] != *f[i]) continue;
                // Move whichever of the pair is NOT on its default button
                int moveIdx = (*f[i] == def[i]) ? j : i;
                int target = def[moveIdx];
                bool targetFree = true;
                for (int k = 0; k < 16; ++k) if (k != moveIdx && *f[k] == target) targetFree = false;
                *f[moveIdx] = targetFree ? target : VRBtn_None;
                changed = true;
            }
        }
        if (changed) SaveVRConfig();
    }
}

void SaveVRConfig() {
    if (g_IniPath.empty()) return;
    FILE* f = fopen(g_IniPath.c_str(), "w");
    if (!f) return;
    fprintf(f,
        "[General]\n"
        "EnableVR=%d\n"
        "RenderScale=%.2f\n"
        "WorldScale=%.2f\n"
        "EyeHeightOffsetM=%.2f\n"
        "ShowSpectatorMirror=%d\n"
        "ShowGameHud=%d\n"
        "HideCrosshair2D=%d\n"
        "ShowLaserSight=%d\n"
        "HideHeadArmsClipping=%d\n\n"
        "[Controls]\n"
        "UseXboxGamepad=%d\n"
        "MotionControls=%d\n"
        "HandsMode=%d\n"
        "LeftHanded=%d\n"
        "SnapTurn=%d\n"
        "SnapTurnAngleDeg=%.1f\n"
        "SmoothTurnSpeedDegSec=%.1f\n"
        "ThumbstickDeadzone=%.2f\n"
        "CrouchHeightDeltaM=%.2f\n\n"
        "[Weapons]\n"
        "ManualReloadEnabled=%d\n"
        "RequireSlideRack=%d\n"
        "PhysicalMeleeEnabled=%d\n"
        "MeleeSwingThresholdMps=%.2f\n"
        "WeaponPitchOffsetDeg=%.1f\n"
        "WeaponOffsetX=%.2f\n"
        "WeaponOffsetY=%.2f\n"
        "WeaponOffsetZ=%.2f\n\n"
        "[ButtonMap]\n"
        "BtnInteractF=%d\n"
        "BtnAttack=%d\n"
        "BtnAim=%d\n"
        "BtnJump=%d\n"
        "BtnCrouch=%d\n"
        "BtnKick=%d\n"
        "BtnSprint=%d\n"
        "BtnWeaponWheel=%d\n"
        "BtnFlashlight=%d\n"
        "BtnNextWeapon=%d\n"
        "BtnHeal=%d\n"
        "BtnFury=%d\n"
        "BtnReload=%d\n"
        "BtnDropItem=%d\n"
        "BtnInventory=%d\n"
        "BtnMap=%d\n",
        (int)g_Config.enableVR,
        g_Config.renderScale,
        g_Config.worldScale,
        g_Config.eyeHeightOffsetM,
        (int)g_Config.showSpectatorMirror,
        (int)g_Config.showGameHud,
        (int)g_Config.hideCrosshair2D,
        (int)g_Config.showLaserSight,
        (int)g_Config.hideHeadArmsClipping,
        (int)g_Config.useXboxGamepad,
        (int)g_Config.motionControlsEnabled,
        g_Config.handsMode,
        (int)g_Config.leftHanded,
        (int)g_Config.snapTurn,
        g_Config.snapTurnAngleDeg,
        g_Config.smoothTurnSpeedDegSec,
        g_Config.thumbstickDeadzone,
        g_Config.crouchHeightDeltaM,
        (int)g_Config.manualReloadEnabled,
        (int)g_Config.requireSlideRack,
        (int)g_Config.physicalMeleeEnabled,
        g_Config.meleeSwingThresholdMps,
        g_Config.weaponPitchOffsetDeg,
        g_Config.weaponOffsetX,
        g_Config.weaponOffsetY,
        g_Config.weaponOffsetZ,
        g_Config.btnInteractF,
        g_Config.btnAttack,
        g_Config.btnAim,
        g_Config.btnJump,
        g_Config.btnCrouch,
        g_Config.btnKick,
        g_Config.btnSprint,
        g_Config.btnWeaponWheel,
        g_Config.btnFlashlight,
        g_Config.btnNextWeapon,
        g_Config.btnHeal,
        g_Config.btnFury,
        g_Config.btnReload,
        g_Config.btnDropItem,
        g_Config.btnInventory,
        g_Config.btnMap);
    fclose(f);
}

void ResetDefaultVRButtons() {
    g_Config.btnInteractF   = VRBtn_LeftX;
    g_Config.btnAttack      = VRBtn_RightTrig;
    g_Config.btnAim         = VRBtn_LeftTrig;
    g_Config.btnJump        = VRBtn_RightA;
    g_Config.btnCrouch      = VRBtn_RightB;
    g_Config.btnKick        = VRBtn_LeftGrip;
    g_Config.btnSprint      = VRBtn_RightGrip;
    g_Config.btnWeaponWheel = VRBtn_LeftY;
    g_Config.btnFlashlight  = VRBtn_RightStick;
    g_Config.btnNextWeapon  = VRBtn_None;
    g_Config.btnHeal        = VRBtn_None;
    g_Config.btnFury        = VRBtn_None;
    g_Config.btnReload      = VRBtn_None;
    g_Config.btnDropItem    = VRBtn_None;
    g_Config.btnInventory   = VRBtn_None;
    g_Config.btnMap         = VRBtn_None;
    SaveVRConfig();
}
