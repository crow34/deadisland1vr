@echo off
setlocal
set "DIDE_DIR=%~1"
if "%DIDE_DIR%"=="" set "DIDE_DIR=C:\Program Files (x86)\Steam\steamapps\common\DIDE"

if exist "%DIDE_DIR%\xinput1_3.dll.vanilla_bak" (
    echo Restoring backup xinput1_3.dll...
    move /Y "%DIDE_DIR%\xinput1_3.dll.vanilla_bak" "%DIDE_DIR%\xinput1_3.dll" >nul
) else if exist "%DIDE_DIR%\xinput1_3.dll" (
    del /F /Q "%DIDE_DIR%\xinput1_3.dll"
)

echo [OK] Dead Island Definitive Edition VR mod removed from "%DIDE_DIR%".
endlocal
