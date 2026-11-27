#pragma once
#include <cstdint>

// All offsets verified statically via objdump & rea from:
//   - Dead Island Definitive Edition (Steam x64)
//   - engine_x64_rwdi.dll (default image base 0x180000000)
//   - gamedll_x64_rwdi.dll (default image base 0x180000000)
//   - rd3d11_x64_rwdi.dll (default image base 0x180000000)
namespace DideOffsets {

namespace Engine {
    // Globals (RVAs)
    constexpr uintptr_t g_pOculusHelper           = 0x00A52118; // COculusHelper**
    constexpr uintptr_t g_pRenderer               = 0x00A520D8; // IRenderer**
    constexpr uintptr_t g_pCVarMgr                = 0x00A52110; // CVarMgr*
    constexpr uintptr_t g_pTexMgr                 = 0x00A51CB0; // CRenderTargetsMgr*
    constexpr uintptr_t g_pLevelOrRendererRes     = 0x00A51CC8; // used in CmdPPFX_OculusDistortionMesh
    constexpr uintptr_t g_pViewportMgr            = 0x00A51CA0;

    // COculusHelper methods (RVAs)
    constexpr uintptr_t COculusHelper_Ctor              = 0x00223EC2;
    constexpr uintptr_t COculusHelper_Shutdown          = 0x002DA250;
    constexpr uintptr_t COculusHelper_Init              = 0x002DB0F0;
    constexpr uintptr_t IAT_OperatorNew                 = 0x007C5838;
    constexpr uintptr_t COculusHelper_CreateEyeDesc     = 0x002DBDD0;
    constexpr uintptr_t COculusHelper_CreateDistMeshes  = 0x002DB210;
    constexpr uintptr_t COculusHelper_UpdateEyePoses    = 0x002DA490;
    constexpr uintptr_t COculusHelper_PrepareEyeCameras = 0x002DA560;
    constexpr uintptr_t COculusHelper_SelectEye         = 0x002DA770;
    constexpr uintptr_t COculusHelper_ExecOculusPPFX    = 0x002DA850;
    constexpr uintptr_t COculusHelper_RenderDistEye     = 0x002DA8C0;
    constexpr uintptr_t COculusHelper_BeginFrameTiming  = 0x002DA950;
    constexpr uintptr_t COculusHelper_EndFrameTiming    = 0x002DA970;
    constexpr uintptr_t COculusHelper_InitCVars         = 0x002DAB40;
    constexpr uintptr_t COculusHelper_GetQuat           = 0x002DAEB0;
    constexpr uintptr_t COculusHelper_GetHeadMtx        = 0x002DB020;
    constexpr uintptr_t COculusHelper_GetEyeResolution  = 0x002DC420;
    constexpr uintptr_t COculusHelper_IsStereoEnabled   = 0x002DC460;
    constexpr uintptr_t COculusHelper_SetEyeFovProj     = 0x002DBD70;
    constexpr uintptr_t COculusHelper_OvrSet            = 0x002DAD20;
    constexpr uintptr_t COculusHelper_OvrGet2f          = 0x002DAD40;
    constexpr uintptr_t ovrHmd_AttachToWindowWrapper    = 0x007819B0;

    // CBaseCamera & IBaseCamera helpers (RVAs)
    constexpr uintptr_t CBaseCamera_Ctor              = 0x001210F0;
    constexpr uintptr_t CBaseCamera_Copy              = 0x00121330;
    constexpr uintptr_t CBaseCamera_UpdateProjection  = 0x0071D860;
    constexpr uintptr_t CBaseCamera_UpdatePlanes1     = 0x0071DBD0;
    constexpr uintptr_t CBaseCamera_UpdatePlanes2     = 0x0071DD20;
    constexpr uintptr_t CBaseCamera_UpdatePlanes3     = 0x0071DFC0;
    constexpr uintptr_t Mtx34_Inverse                 = 0x00654AD0; // void(mtx34* out, const mtx34* in)
    constexpr uintptr_t Mtx44_MulProjectionView       = 0x00658470; // void(mtx44* out, const mtx44* proj, const mtx34* view)
    constexpr uintptr_t Mtx34_FromForwardUp           = 0x00654220;
    constexpr uintptr_t IBaseCamera_FromForwardUpPos  = 0x00121F70;
    constexpr uintptr_t IBaseCamera_SetFOV            = 0x00122310;
    constexpr uintptr_t IBaseCamera_GetViewMatrix     = 0x001227B0;
    constexpr uintptr_t IBaseCamera_GetProjMatrix     = 0x00122790;

    // Texture / Render Target / CVar helpers (RVAs)
    constexpr uintptr_t FindRenderTargetIdxByName     = 0x0073AA00;
    constexpr uintptr_t TexMgr_FindBufferIdxByName    = 0x0073A950;
    constexpr uintptr_t CmdPPFX_SetRenderTarget_Exec  = 0x00714380;
    constexpr uintptr_t POS_2D_Alt                    = 0x0075C0B0;
    constexpr uintptr_t POS_2D_Gen                    = 0x0075C190;
    constexpr uintptr_t CVarMgr_SetBoolOrValue        = 0x00723D60;
    constexpr uintptr_t CVarMgr_FindCVar              = 0x007232B0;
    constexpr uintptr_t CmdPPFX_OculusDistortionMesh  = 0x00715880;
    constexpr uintptr_t RenderLoop_StereoBlock        = 0x00227770;
    constexpr uintptr_t ApplyVideoInit                = 0x00235BE0;

    // IModelObject / IControlObject exported RVAs
    constexpr uintptr_t IModelObject_GetElementID           = 0x00136140;
    constexpr uintptr_t IModelObject_GetElementWorldMatrix  = 0x00136990;
    constexpr uintptr_t IModelObject_SetElementWorldMatrix  = 0x00136A20;
    constexpr uintptr_t IModelObject_GetElementLocalMatrix  = 0x001365A0;
    constexpr uintptr_t IModelObject_SetElementLocalMatrix  = 0x00136630;
    constexpr uintptr_t IModelObject_HideElement            = 0x001386D0;
    constexpr uintptr_t IControlObject_GetWorldPosition     = 0x00130740;

    // COculusHelper struct offsets
    namespace OH {
        constexpr size_t pLeftCam             = 0x008; // CBaseCamera* (0x250 bytes)
        constexpr size_t pRightCam            = 0x010; // CBaseCamera* (0x250 bytes)
        constexpr size_t eyeViewportRect      = 0x018; // int[4], eyeW*2 at 0x28, eyeH at 0x2C
        constexpr size_t cvar_OculusEnable    = 0x038; // CVar* i_pp_OculusEnable
        constexpr size_t cvar_OculusRightEye  = 0x040; // CVar* i_pp_OculusRightEye
        constexpr size_t cvar_OculusOnTV      = 0x048; // CVar* i_pp_OculusOnTV
        constexpr size_t bCmdOculus           = 0x060; // bool
        constexpr size_t bOvrInit             = 0x061; // bool
        constexpr size_t bHmdPresent          = 0x062; // bool
        constexpr size_t bStereoEnabled       = 0x063; // bool
        constexpr size_t b3DTV                = 0x064; // bool
        constexpr size_t pHmd                 = 0x070; // void* (ovrHmd)
        constexpr size_t fIPD                 = 0x078; // float
        constexpr size_t fStereoFovRad        = 0x07C; // float: vertical FOV in radians read by CBaseCamera::SetPerspective (0x18011FC6D -> 0x18053B370)
        constexpr size_t leftFovPort          = 0x084; // float[4]: UpTan, DownTan, LeftTan, RightTan
        constexpr size_t rightFovPort         = 0x0BC; // float[4]: UpTan, DownTan, LeftTan, RightTan
        constexpr size_t eyeTexWidth          = 0x110; // int
        constexpr size_t eyeTexHeight         = 0x114; // int
        constexpr size_t renderViewportL      = 0x150; // int[4]: x, y, w, h
        constexpr size_t renderViewportR      = 0x160; // int[4]: x, y, w, h
        constexpr size_t eyeResWidth          = 0x170; // int
        constexpr size_t eyeResHeight         = 0x174; // int
        constexpr size_t bExecutingOculusPPFX = 0x178; // bool
        constexpr size_t bRightEyeSelected    = 0x179; // bool
        constexpr size_t fHudShiftOffset      = 0x17C; // float added to +0.15f in vtbl+0xD8 (0x1802DAE40)
        constexpr size_t bOculusCmdLine       = 0x19C; // bool
        constexpr size_t bDisableOculus       = 0x19D; // bool
    }

    // CBaseCamera struct offsets (size 0x250)
    namespace Cam {
        constexpr size_t mtxView34            = 0x010; // mtx34 (0x30 bytes)
        constexpr size_t mtxWorld34           = 0x040; // mtx34 (Right|Up|-Fwd|Pos)
        constexpr size_t mtxProj44            = 0x070; // mtx44 (0x40 bytes)
        constexpr size_t mtxCombined44        = 0x0B0; // mtx44 (proj * view)
        constexpr size_t frustumPlanes        = 0x150; // left(150), right(154), bottom(158), top(15C), near(160), far(164), fovRad(174), aspect(178)
        constexpr size_t bFlagRH              = 0x228; // byte
        constexpr size_t bFlagOrtho           = 0x229; // byte
    }

    // CRenderTargetsMgr struct offsets
    namespace TexMgr {
        constexpr size_t entriesPtr           = 0x15E0; // array of 0x58-byte entries
        constexpr size_t entriesCount         = 0x15E8; // uint32_t
        constexpr size_t entryStride          = 0x58;
        constexpr size_t entryRT              = 0x48;   // void* CRenderTarget*
    }
}

namespace Rd3d11 {
    constexpr uintptr_t CreateRenderer        = 0x00008090;
    constexpr uintptr_t PresentWrapper        = 0x00008640;
    constexpr uintptr_t PresentCallSite       = 0x000088E8;
    constexpr uintptr_t g_pRenderer           = 0x000749D8;
    constexpr uintptr_t g_pSwapChain          = 0x00074A40; // IDXGISwapChain* (0x74A00=IDXGIAdapter, 0x74A08=IDXGIFactory)
    constexpr uintptr_t g_pDevice             = 0x00074A20; // ID3D11Device*
    constexpr uintptr_t g_pDeviceContext      = 0x00074A28; // ID3D11DeviceContext*
}

namespace GameDll {
    // Camera, Locomotion, Interactive Triggers & Native InputsManagerDI (RVAs)
    constexpr uintptr_t g_pGame                     = 0x012822A8; // *(g_pGame + 0x4C8) = InputsManagerDI*
    constexpr uintptr_t g_pGameDI                   = 0x012822F8; // *(g_pGameDI + 0x628) = local PlayerDI*
    constexpr uintptr_t CameraFPPDI_Update          = 0x0008F640;
    constexpr uintptr_t MoveController_GetMoveInput = 0x0075C820;
    constexpr uintptr_t LookController_GetLookInput = 0x00722E20;
    constexpr uintptr_t PlayerDI_GetLookDir           = 0x00664820; // vtable+0x460
    constexpr uintptr_t PlayerDI_GetEyePos            = 0x0066A360; // vtable+0x458
    constexpr uintptr_t PlayerDI_UpdateActiveTriggers = 0x00683580;
    constexpr uintptr_t PlayerDI_ScoreTriggerVis      = 0x006844B0;
    constexpr uintptr_t PlayerDI_PostTriggerUpdate    = 0x00684660;
    constexpr uintptr_t HudTriggerElem_UpdatePos      = 0x001ADD10;
    constexpr uintptr_t HudTriggers_SortCapVisible    = 0x001B2F80;
    constexpr uintptr_t HudGroup_ShowHud              = 0x001A75E0;
    constexpr uintptr_t HudGroup_HideHud              = 0x001A7850;
    constexpr uintptr_t HudScreen_ShowHud             = 0x001A9C30;
    constexpr uintptr_t HudScreen_HideHud             = 0x001A9E90;
    constexpr uintptr_t TriggerController_Update      = 0x00780570;
    constexpr uintptr_t TriggerController_Start       = 0x00780A70;
    constexpr uintptr_t InputsMgr_OnKeyboardKey     = 0x00187280;
    constexpr uintptr_t InputsMgr_OnMouseButton     = 0x001876D0;
    constexpr uintptr_t InputsMgr_OnGamepadAxis     = 0x00187880;
    constexpr uintptr_t InputsMgr_Update            = 0x00187F90;
    constexpr uintptr_t InputsMgr_GetActionValue    = 0x00189510;
    constexpr uintptr_t InputsMgr_OnGamepadButton   = 0x001898D0;

    namespace InputsMgr {
        constexpr size_t pGameToInputsMgr   = 0x4C8; // Game -> InputsManagerDI*
        constexpr size_t pActionsArray      = 0x060; // CInputAction**
        constexpr size_t nActionsCount      = 0x068; // int
        constexpr size_t groupDisableCounts = 0x0F4; // int[3], index 1 = EInputTarget_PLAYER
    }

    namespace InputAction {
        constexpr size_t iActionId      = 0x00; // int
        constexpr size_t iDeviceType    = 0x04; // int (-1=KBM, -2=Mouse, 0/1=Gamepad)
        constexpr size_t iGroup         = 0x08; // int (0=HUD, 1=PLAYER, 2=MODULE)
        constexpr size_t iKeyCode       = 0x0C; // int (DIK scan code, 0xF000+ mouse, 0xF00+ pad)
        constexpr size_t fHoldThreshold = 0x14; // float
    }

    // WeaponFireController & Bullet Spawn (RVAs)
    constexpr uintptr_t WeaponFire_ReloadAmmoXfer   = 0x007896B0;
    constexpr uintptr_t WeaponFire_UpdateReloadTmr  = 0x0078A230;
    constexpr uintptr_t WeaponFire_Fire             = 0x0078AA00;
    constexpr uintptr_t WeaponFire_TryFire          = 0x00791050;
    constexpr uintptr_t WeaponFire_StartReload      = 0x00791140;
    constexpr uintptr_t WeaponFire_CanReload        = 0x007911E0;
    constexpr uintptr_t WeaponFire_IsFirearmCheck   = 0x00791440;
    constexpr uintptr_t BulletSpawn                 = 0x005FA450;

    // Melee & Player FPP Vis (RVAs)
    constexpr uintptr_t NewWeaponMelee_Reset        = 0x00764730;
    constexpr uintptr_t NewWeaponMelee_Update       = 0x00764860;
    constexpr uintptr_t PlayerFppVis_InitHands      = 0x006AB680;

    // WeaponFireController member offsets
    namespace WFC {
        constexpr size_t bEnabled             = 0x028; // bool
        constexpr size_t bActive              = 0x050; // bool
        constexpr size_t pOwnerPlayer         = 0x058; // PlayerDI*
        constexpr size_t eReloadState         = 0x068; // int (0=idle, 2=cooldown, 3=pre, 4=shell, 5=reloading, 6=post)
        constexpr size_t fStateStartTime      = 0x06C; // float
        constexpr size_t iCurrentStep         = 0x070; // int
        constexpr size_t fReloadDuration      = 0x074; // float
        constexpr size_t fReloadDurationAlt   = 0x078; // float
        constexpr size_t iAmmoTypeOrId        = 0x080; // int
        constexpr size_t iAnimCounterCur      = 0x088; // int
        constexpr size_t iAnimCounterTarget   = 0x08C; // int
        constexpr size_t fShotCooldown        = 0x094; // float
        constexpr size_t bHasAmmo             = 0x09C; // bool
        constexpr size_t bAutoReloadEmpty     = 0x09D; // bool
        constexpr size_t bSemiAutoLock        = 0x0AC; // bool
        constexpr size_t iBurstRemaining      = 0x0A8; // int
        constexpr size_t iTriggerMode         = 0x0B0; // int
        constexpr size_t fAmmoPerHand         = 0x18C; // float
        constexpr size_t iHandIndex           = 0x1B4; // int (0=right, 1=left)
    }

    // PlayerDI offsets
    namespace Player {
        // *(g_pGame + 0x628) returns local PlayerDI*
        constexpr size_t pGameToLocalPlayer   = 0x628;
        // Player + 0x260 = IControlObject subobject whose vtable+0x08 returns IModelObject*
        constexpr size_t ControlObjOffset     = 0x260;
        // Player vtable+0x4B0 (uintptr_t player, int hand) returns CItem*
        constexpr size_t vtbl_GetHeldItem     = 0x4B0;
        // Player vtable+0x3A8 returns muzzle/hand helper
        constexpr size_t vtbl_GetHandHelper   = 0x3A8;
        // Player vtable+0x458(vec3* out) returns eye/camera pos
        constexpr size_t vtbl_GetEyePos       = 0x458;
        // Player + 0x988[hand] = held item/vis ptr
        constexpr size_t arrHeldVis           = 0x988;
    }

    // CItem firearm desc subobject: *(item + 0x60) -> vtable slots
    namespace FirearmDesc {
        constexpr size_t ItemDescOffset       = 0x060;
        constexpr size_t ItemClipStateInt     = 0x050; // int remaining?
        constexpr size_t vtbl_GetItemType     = 0x090; // returns 0xE..0x1F for firearms
        constexpr size_t vtbl_GetMagCapacity  = 0x110; // int max clip size (wait: also check 0x118 current clip!)
        constexpr size_t vtbl_GetAmmoInClip   = 0x118; // int ammo in clip (-1 = n/a)
        constexpr size_t vtbl_GetAmmoMax      = 0x148;
    }
}

} // namespace DideOffsets
