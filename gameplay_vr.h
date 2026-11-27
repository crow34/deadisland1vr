#pragma once
#include <cstdint>

struct VRFrameTracking;

namespace GameplayVR {

enum class ManualReloadStage : int {
    Idle = 0,
    MagEjected = 1,
    MagHeld = 2,
    MagInserted = 3,
};

struct GameplayVRStatus {
    bool hooksInstalled = false;
    bool firearmEquipped = false;
    bool inActiveReload = false;
    bool twoHandStabilized = false;
    int ammoInClip = -1;
    int magCapacity = -1;
    ManualReloadStage manualStage = ManualReloadStage::Idle;
    float weaponYawRad = 0.0f;
    float weaponPitchRad = 0.0f;
    float rightSwingSpeedMps = 0.0f;
    float leftSwingSpeedMps = 0.0f;
    bool suppressGameReloadButton = false;
    bool menuOpen = false;
    bool menuAboutOpen = false;
    int  menuSelectedIndex = 0;
};

bool InstallHooks();
void Uninstall();
bool IsMenuOpen();
int  GetMenuPage();
int  GetMenuSelectedIndex();
bool IsMenuAboutOpen();
bool IsMenuBindCaptureActive();
bool IsDirectInputsMgrActive();
bool IsInFppGameplay();
bool IsInLiveFppHudHideAllowed();
bool IsFirearmEquipped();
bool IsVRButtonPressed(const VRFrameTracking& tr, int btnId);
float GetVRButtonAnalog(const VRFrameTracking& tr, int btnId);
void SetPhysicalCrouchActive(bool active);
void RequestMenuEscapePulse();

// Called each XInput/OpenXR frame to update physical gestures (smooth/snap turn,
// physical melee swing impulse, manual reloading state machine, two-handing).
void UpdatePerFrame(float dtSec);
void TickAuto();

// State accessors for xinput_proxy and diagnostics
GameplayVRStatus GetStatus();
bool ShouldSuppressGameReloadButton();
bool ShouldInjectAttackTrigger();
bool ShouldInjectAltAction();
void OnXInputMenuCombo();

} // namespace GameplayVR
