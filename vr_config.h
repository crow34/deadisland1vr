#pragma once
#include <string>

enum VRButtonId : int {
    VRBtn_RightA = 0,
    VRBtn_RightB = 1,
    VRBtn_LeftX = 2,
    VRBtn_LeftY = 3,
    VRBtn_RightTrig = 4,
    VRBtn_LeftTrig = 5,
    VRBtn_RightGrip = 6,
    VRBtn_LeftGrip = 7,
    VRBtn_RightStick = 8,
    VRBtn_None = 9,
    VRBtn_Count = 10,
};

const char* GetVRButtonName(int btnId);

struct VRConfig {
    bool  enableVR               = true;
    float renderScale            = 1.0f;   // 1.0 = Quest 3 OpenXR recommended resolution
    float worldScale             = 1.0f;   // meters per game unit
    float eyeHeightOffsetM       = 0.08f;  // vertical eye offset in meters (+taller)
    bool  snapTurn               = false;
    float snapTurnAngleDeg       = 30.0f;
    float smoothTurnSpeedDegSec  = 110.0f;
    float thumbstickDeadzone     = 0.16f;
    bool  hideCrosshair2D        = true;
    bool  showLaserSight         = true;
    bool  showSpectatorMirror    = true;
    bool  showGameHud            = true;
    bool  manualReloadEnabled    = true;
    bool  requireSlideRack       = true;
    bool  physicalMeleeEnabled   = true;
    float meleeSwingThresholdMps = 2.15f;
    bool  hideHeadArmsClipping   = true;
    bool  leftHanded             = false;
    float weaponPitchOffsetDeg   = -12.0f; // Quest 3 Touch Plus ergonomic grip pitch
    float weaponOffsetX          = 0.0f;
    float weaponOffsetY          = -0.02f;
    float weaponOffsetZ          = -0.04f;
    float crouchHeightDeltaM     = 0.35f;  // physical HMD dip below standing baseline triggers crouch
    bool  useXboxGamepad         = false;  // false = Quest 3 Controllers, true = Xbox Gamepad
    bool  motionControlsEnabled  = true;   // true = 6DOF tracked arm IK + aimed melee/firearms
    int   handsMode              = 1;      // 0 = OFF, 1 = IK ARMS (stabilized 2-bone IK), 2 = FOREARMS (hidden upper arms)

    // Configurable Quest 3 controller button bindings
    int   btnInteractF           = VRBtn_LeftX;
    int   btnAttack              = VRBtn_RightTrig;
    int   btnAim                 = VRBtn_LeftTrig;
    int   btnJump                = VRBtn_RightA;
    int   btnCrouch              = VRBtn_RightB;
    int   btnKick                = VRBtn_LeftGrip;
    int   btnSprint              = VRBtn_RightGrip;
    int   btnWeaponWheel         = VRBtn_LeftY;
    int   btnFlashlight          = VRBtn_RightStick;
    int   btnNextWeapon          = VRBtn_None;
    int   btnHeal                = VRBtn_None;
    int   btnFury                = VRBtn_None;
    int   btnReload              = VRBtn_None;
    int   btnDropItem            = VRBtn_None;
    int   btnInventory           = VRBtn_None;
    int   btnMap                 = VRBtn_None;
};

extern VRConfig g_Config;

void LoadVRConfig(const char* iniPath);
void SaveVRConfig();
void ResetDefaultVRButtons();
void LogVR(const char* fmt, ...);
void CloseVRLog();
