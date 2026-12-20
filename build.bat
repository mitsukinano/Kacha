@echo off
setlocal enabledelayedexpansion

pushd "%~dp0"

echo [Kacha] Compiling resources...
zig rc /fo src\resource.res src\resource.rc
if errorlevel 1 (
    echo [Kacha] ERROR: zig rc failed.
    popd
    exit /b 1
)

echo [Kacha] Building native Kacha.exe...
zig c++ -target x86_64-windows-gnu -std=c++20 -Wall -Wextra -Wpedantic -O2 -s -Wl,--subsystem,windows -fno-exceptions -fno-rtti -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -Isrc src\main.cpp src\config.cpp src\capture.cpp src\audio.cpp src\osd.cpp src\quick_panel.cpp src\region_crop.cpp src\settings_window.cpp src\resource.res -luser32 -lgdi32 -lshell32 -ld2d1 -ldwrite -ldwmapi -lole32 -loleaut32 -ld3d11 -ldxgi -lwindowscodecs -luuid -lkernel32 -lpsapi -lwinmm -ladvapi32 -lcomdlg32 -lshlwapi -o Kacha.exe
if errorlevel 1 (
    echo [Kacha] ERROR: build failed.
    popd
    exit /b 1
)

echo [Kacha] Compiling installer resources...
zig rc /fo installer\setup.res installer\setup.rc
if errorlevel 1 (
    echo [Kacha] ERROR: installer zig rc failed.
    popd
    exit /b 1
)

echo [Kacha] Building Kacha-Setup.exe...
zig c++ -target x86_64-windows-gnu -std=c++20 -Wall -Wextra -Wpedantic -O2 -s -Wl,--subsystem,windows -fno-exceptions -fno-rtti -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX installer\setup.cpp installer\setup.res -luser32 -lshell32 -lole32 -luuid -lkernel32 -o Kacha-Setup.exe
if errorlevel 1 (
    echo [Kacha] ERROR: installer build failed.
    popd
    exit /b 1
)

for %%F in (Kacha.exe) do set "BIN_SIZE=%%~zF"
for %%F in (Kacha-Setup.exe) do set "SETUP_SIZE=%%~zF"
echo [Kacha] Built Kacha.exe (!BIN_SIZE! bytes) + Kacha-Setup.exe (!SETUP_SIZE! bytes)
popd
exit /b 0
