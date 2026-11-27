@echo off
setlocal
set "DIDE_DIR=%~1"
if "%DIDE_DIR%"=="" set "DIDE_DIR=C:\Program Files (x86)\Steam\steamapps\common\DIDE"

set "BUILD_DLL=%~dp0xinput1_3.dll"
if not exist "%BUILD_DLL%" set "BUILD_DLL=%~dp0build\xinput1_3.dll"
set "CFG_INI=%~dp0dide_vr.ini"

if not exist "%BUILD_DLL%" (
    echo [ERROR] Built DLL not found at "%~dp0xinput1_3.dll" or "%~dp0build\xinput1_3.dll".
    echo         Build Release first, or download a prebuilt release ZIP from GitHub Releases.
    exit /b 1
)
if not exist "%DIDE_DIR%\DeadIslandGame.exe" (
    echo [ERROR] DeadIslandGame.exe not found in "%DIDE_DIR%".
    echo         Usage: install_to_dide.bat "D:\SteamLibrary\steamapps\common\DIDE"
    exit /b 1
)

if exist "%DIDE_DIR%\xinput1_3.dll" (
    if not exist "%DIDE_DIR%\xinput1_3.dll.vanilla_bak" (
        echo Backing up existing xinput1_3.dll to xinput1_3.dll.vanilla_bak...
        copy /Y "%DIDE_DIR%\xinput1_3.dll" "%DIDE_DIR%\xinput1_3.dll.vanilla_bak" >nul
    )
)

copy /Y "%BUILD_DLL%" "%DIDE_DIR%\xinput1_3.dll"
if errorlevel 1 (
    echo [ERROR] Failed to copy xinput1_3.dll to "%DIDE_DIR%". Try running as Administrator.
    exit /b 1
)

if not exist "%DIDE_DIR%\dide_vr.ini" (
    if exist "%CFG_INI%" copy /Y "%CFG_INI%" "%DIDE_DIR%\dide_vr.ini" >nul
)

echo [OK] Dead Island Definitive Edition VR mod installed to "%DIDE_DIR%".
echo Launch via Virtual Desktop (VDXR), Meta Quest Link (Oculus OpenXR), or Steam Link (SteamVR OpenXR).
endlocal
