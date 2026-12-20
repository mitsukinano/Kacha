#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace kacha {

enum class CaptureStatus {
    Ok,
    NoTarget,
    WgcInitFailed,
    CaptureFailed,
    Timeout,
    SaveFailed,
};

struct CaptureOptions {
    bool includeCursor = false;
    DWORD timeoutMs = 3000;
    RECT cropRect{};
    bool hasCrop = false;
};

struct CaptureResult {
    CaptureStatus status = CaptureStatus::NoTarget;
    HRESULT hr = S_OK;
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    std::wstring processExe;
    std::wstring windowTitle;
    std::wstring savedPath;
    UINT width = 0;
    UINT height = 0;
    double frameMs = 0.0;
    double readbackMs = 0.0;
    double encodeMs = 0.0;
    bool cursorHidden = false;
    bool borderHidden = false;
};

std::wstring get_process_exe_name(HWND hwnd);
std::wstring get_window_title(HWND hwnd);

CaptureResult capture_window_to_png(
    HWND hwnd,
    const std::wstring& outPath,
    const CaptureOptions& opt = {});

CaptureResult capture_monitor_to_png(
    HMONITOR monitor,
    const std::wstring& outPath,
    const CaptureOptions& opt = {});

CaptureResult capture_foreground_window_to_png(
    const std::wstring& outPath,
    const CaptureOptions& opt = {});

CaptureResult capture_monitor_from_point_to_png(
    POINT pt,
    const std::wstring& outPath,
    const CaptureOptions& opt = {});

bool ensure_parent_directory(const std::wstring& filePath);

HRESULT save_bgra_to_png(
    const std::wstring& path,
    const uint8_t* pixels,
    UINT width,
    UINT height,
    UINT rowPitch);

}  // namespace kacha
