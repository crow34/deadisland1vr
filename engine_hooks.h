#pragma once
#include <d3d11.h>
#include <dxgi.h>
#include "vr_math.h"

namespace EngineHooks {
    bool InstallEngineAndDX11Hooks();
    void Uninstall();

    // Shared state readable by GameplayVR & XInput bridge
    bool IsEngineReady();
    bool IsStereoActive();
    void HookSwapChainPresentIfReady();
    void TryLateInitD3D11();

    // Base camera orientation/anchor captured before HMD offset
    void SetGameplayBodyYawOverride(bool active, float yawRad, const VRMath::Vec3& basePos = {});
    float GetCurrentBodyYawRad();
    VRMath::Vec3 GetLastHeadWorldPos();
    VRMath::Quat GetLastHeadWorldQuat();
    ULONGLONG GetLastHeadWorldUpdateMs();
}
