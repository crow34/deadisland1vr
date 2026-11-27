# Dead Island Definitive Edition VR Mod (`dide-vr`)

True stereoscopic 6DOF OpenXR VR mod for **Dead Island Definitive Edition** (Steam AppID `383150`, Chrome Engine 6 x64), built as a drop-in `xinput1_3.dll` proxy hooking `engine_x64_rwdi.dll`, `rd3d11_x64_rwdi.dll`, and `gamedll_x64_rwdi.dll`.

Tested on **Meta Quest 3** with:
- **Virtual Desktop** (`VDXR` OpenXR)
- **Meta Quest Link** (Oculus OpenXR)
- **Steam Link / SteamVR** (SteamVR OpenXR)

---

## Features

1. **True Stereoscopic Left/Right Eye Rendering**
   - Hooks Chrome Engine 6's native `COculusHelper` dual-eye rendering pipeline (`_RIFT_L` and `_RIFT_R`) directly in `rd3d11_x64_rwdi.dll`, bypassing legacy LibOVR 0.4 distortion and submitting full OpenXR D3D11 stereo frames with asymmetric `XrFovf` projection tangents.
   - Fixes 2D HUD viewport scaling across stereo render targets so health bars, prompts, and menus align accurately in VR.
   - Optional desktop spectator mirror (`ShowSpectatorMirror=1`).
2. **Full 6DOF Head Tracking & VR Scenery Interactions**
   - Decoupled 6DOF HMD rotation and position tracking with configurable eye height (`EyeHeightOffsetM`), smooth/snap turning, and physical crouch detection (`CrouchHeightDeltaM`).
   - Multi-ray VR trigger/scenery interaction detection combining HMD gaze, Quest 3 controller laser aiming, and floor-hatch downward comfort assist so doors, hatches, ladders, and pickups work naturally in VR.
3. **6DOF Motion Controls, Stabilized 2-Bone Arm IK & Forearms Mode**
   - Tracks both Quest 3 Touch Plus controllers into world space with three selectable hand modes in the VR menu (`HandsMode`):
     - **`IK ARMS`**: Full stabilized 2-bone arm IK with torso-space effector smoothing, wrist-to-elbow pole coupling, adaptive pole smoothing with hemisphere lock, axial roll locking, and 3-bone forearm pronation/supination twist distribution.
     - **`FOREARMS`**: Scales clavicle and upper-arm bones to `0.001` in-place while driving forearms, twist bones, palms, fingers, and weapons 1:1 with zero shoulder clipping.
     - **`OFF`**: Standard gamepad/flatscreen arm animations.
   - Hides `Bip01 Head` and `Bip01 HeadNub` via in-place `0.001` scaling without disturbing `Bip01 Neck`, preventing collar/shoulder mesh stretching.
   - Redirects firearm bullets and tracers (`WeaponFireController::Fire` + `BulletSpawn`) along your live 6DOF aim vector with optional two-handed forend stabilization and a 3D laser sight.
4. **Physical Melee & Manual Reloading**
   - Swing your controller physically to attack with turn-rate suppression, `0.50 s` cooldown, haptic feedback, and heavy-swing trigger/grip hold.
   - Optional 4-step manual firearm reloading:
     1. **Eject Magazine**: Press Right `B` (secondary button).
     2. **Grab Fresh Magazine**: Reach your off-hand to your chest/hip pouch and squeeze **Left Grip**.
     3. **Insert Magazine**: Bring the magazine to the weapon magwell (`< 20 cm`) to commit native ammo transfer.
     4. **Rack Slide / Bolt / Pump** *(when `RequireSlideRack=1`)*: Grip near the receiver and pull back along the barrel axis.
5. **In-Headset VR Configuration Menu**
   - Press **Left Thumbstick Click** at any time to open the 3D VR configuration overlay:
     - Switch **Control Input** (`Quest 3 Controllers` / `Xbox Gamepad`)
     - Switch **Motion Hands** (`IK ARMS` / `FOREARMS` / `OFF`)
     - Toggle **Laser Sight**, **Game HUD** (`Show` / `Hide`), **Turn Mode** (`Smooth` / `Snap`), **Physical Melee**, and adjust **Turn Speed / Snap Angle** and **Eye Height**
     - **Configure Quest 3 Buttons** (2 pages, 16 actions) with interactive **Press-to-Bind** capture and automatic duplicate-binding swap
     - **Recenter HMD View**

---

## Default Controls (Right-Handed, Meta Quest 3 Touch Plus)

All action bindings can be customized in-headset via the VR Configuration Menu (**Left Thumbstick Click**) or in `dide_vr.ini`.

| Input | Default Action |
|---|---|
| **Left Thumbstick** | Move / Strafe |
| **Left Thumbstick Click** | **Open / Close VR Configuration Menu** |
| **Left `X`** | Interact (`F`) |
| **Left `Y`** | Weapon Wheel |
| **Left Trigger** | Aim / Block / Throw Aim |
| **Left Grip** | Kick (`E`) / Two-Hand Forend / Grab Magazine |
| **Left Menu (tap)** | Pause Menu (`Esc`) |
| **Left Menu (hold ≥ 0.65 s)** or **`F8`** | **Recenter HMD & Standing Height** |
| **Right Thumbstick X** | Smooth Turn / Snap Turn |
| **Right Thumbstick Click** | Flashlight (`T`) |
| **Right Trigger** | Attack / Fire Firearm |
| **Right Grip** | Sprint (`Shift`) / Heavy Swing Modifier |
| **Right `A`** | Jump (`Space`) / Menu Confirm |
| **Right `B`** | Crouch (`Ctrl`) / Eject Magazine (firearms) / Menu Back |

---

## Installation (Prebuilt Release)

1. Download `dide-vr-win64.zip` from the **Releases** page and extract it.
2. Run `install_to_dide.bat` (or pass your custom Steam library path):
   ```bat
   install_to_dide.bat "D:\SteamLibrary\steamapps\common\DIDE"
   ```
   Or manually copy `xinput1_3.dll` and `dide_vr.ini` into your `DIDE` game folder (next to `DeadIslandGame.exe`).
3. Ensure your OpenXR runtime (Virtual Desktop `VDXR`, Meta Quest Link, or SteamVR) is active, then launch **Dead Island Definitive Edition**.
4. To uninstall, run `uninstall_from_dide.bat` (or delete `xinput1_3.dll` from the game folder).

Runtime diagnostics are written to `dide_vr.log` in the game folder.

---

## Building from Source

### Prerequisites
- Windows 10/11 x64
- Visual Studio 2022 or 2026 C++ Build Tools (MSVC x64)
- CMake 3.20+ and Ninja

### Clone & Build
```bat
git clone --recursive https://github.com/<your-username>/dide-vr.git
cd dide-vr
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_DEFAULT_CMP0141=NEW -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded
cmake --build build --parallel
```
*(If using Visual Studio 2022, point `vcvars64.bat` to your VS 2022 installation path.)*

The compiled binary is output to `build\xinput1_3.dll` with static CRT (`/MT`) and statically linked `minhook` and Khronos `openxr_loader` (no external runtime DLLs required).

---

## Credits & License

- **Mod Author**: Martin Wood
- **Third-Party Libraries**:
  - [MinHook](https://github.com/TsudaKageyu/minhook) (BSD 2-Clause)
  - [Khronos OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) (Apache-2.0)
- **License**: Released under the [MIT License](LICENSE).
