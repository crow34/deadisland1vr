#pragma once
#include <Windows.h>
#include <Xinput.h>

// Internal non-exported XInput entrypoints so engine_x64_rwdi.dll IAT can be bound
// directly without Steam Overlay / external XInput hooks intercepting OpenXR synthesis.
DWORD WINAPI VR_Direct_XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState);
DWORD WINAPI VR_Direct_XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration);
DWORD WINAPI VR_Direct_XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities);
