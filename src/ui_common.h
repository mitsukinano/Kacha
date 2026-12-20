#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif

#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif

#ifndef DWMWCP_DEFAULT
#define DWMWCP_DEFAULT 0
#endif

#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#endif

#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

#ifndef DWMWCP_ROUNDSMALL
#define DWMWCP_ROUNDSMALL 3
#endif

namespace kacha::ui {

// -----------------------------------------------------------------------------
// Color tokens (DESIGN.md & BRAND.md - Dark Monochrome + Restrained March 7th)
// -----------------------------------------------------------------------------

constexpr D2D1_COLOR_F hex_to_d2d(UINT32 rgb, float alpha = 1.0f) {
    return D2D1_COLOR_F{
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        alpha
    };
}

constexpr COLORREF hex_to_colorref(UINT32 rgb) {
    return RGB(
        static_cast<BYTE>((rgb >> 16) & 0xFFu),
        static_cast<BYTE>((rgb >> 8) & 0xFFu),
        static_cast<BYTE>(rgb & 0xFFu)
    );
}

inline constexpr D2D1_COLOR_F kBgCanvas      = hex_to_d2d(0x0B0B0C);
inline constexpr D2D1_COLOR_F kBgWindow      = hex_to_d2d(0x121214);
inline constexpr D2D1_COLOR_F kBgPanel       = hex_to_d2d(0x161618);
inline constexpr D2D1_COLOR_F kBgSurface     = hex_to_d2d(0x1F1F22);
inline constexpr D2D1_COLOR_F kBgSurface2    = hex_to_d2d(0x2A2A2E);
inline constexpr D2D1_COLOR_F kBorderDefault = hex_to_d2d(0x303036);
inline constexpr D2D1_COLOR_F kTextPrimary   = hex_to_d2d(0xF4F4F5);
inline constexpr D2D1_COLOR_F kTextSecondary = hex_to_d2d(0xB4B4BC);
inline constexpr D2D1_COLOR_F kTextMuted     = hex_to_d2d(0x787882);
inline constexpr D2D1_COLOR_F kAccentWhite   = hex_to_d2d(0xF4F4F5);
inline constexpr D2D1_COLOR_F kAccentInk     = hex_to_d2d(0x111113);
inline constexpr D2D1_COLOR_F kAccentPink    = hex_to_d2d(0xF4A7C1);
inline constexpr D2D1_COLOR_F kAccentBlue    = hex_to_d2d(0x7DD3FC);
inline constexpr D2D1_COLOR_F kDangerBg      = hex_to_d2d(0x3A1C1E);
inline constexpr D2D1_COLOR_F kDangerBorder  = hex_to_d2d(0x6E2E33);
inline constexpr D2D1_COLOR_F kDangerText    = hex_to_d2d(0xFCA5A5);

inline constexpr COLORREF kBorderDefaultRef = hex_to_colorref(0x303036);
inline constexpr COLORREF kBgWindowRef      = hex_to_colorref(0x121214);
inline constexpr COLORREF kBgPanelRef       = hex_to_colorref(0x161618);
inline constexpr COLORREF kDarkTrayIconRef  = hex_to_colorref(0xF4F4F5);
inline constexpr COLORREF kLightTrayIconRef = hex_to_colorref(0x18181B);

// -----------------------------------------------------------------------------
// Shared capture metadata struct for Quick Panel / OSD / Gallery
// -----------------------------------------------------------------------------

struct RecentCapture {
    std::wstring filePath;
    std::wstring fileName;
    std::wstring gameName;
    UINT width = 0;
    UINT height = 0;
    bool wgcClean = true;
    SYSTEMTIME capturedAt{};
};

// -----------------------------------------------------------------------------
// COM helper
// -----------------------------------------------------------------------------

template <typename T>
inline void safe_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

// -----------------------------------------------------------------------------
// Per-Monitor DPI helpers
// -----------------------------------------------------------------------------

inline UINT get_window_dpi(HWND hwnd) {
    if (hwnd && IsWindow(hwnd)) {
        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi > 0) return dpi;
    }
    UINT sysDpi = GetDpiForSystem();
    return sysDpi > 0 ? sysDpi : 96u;
}

inline float get_dpi_scale(HWND hwnd) {
    return static_cast<float>(get_window_dpi(hwnd)) / 96.0f;
}

inline int dip_to_px(float dip, float scale) {
    return static_cast<int>(std::lround(dip * scale));
}

// -----------------------------------------------------------------------------
// Taskbar-safe monitor work area helper
// Accounts for Shell_TrayWnd and Shell_SecondaryTrayWnd bounds even when
// auto-hide or translucent taskbars report rcWork == rcMonitor.
// -----------------------------------------------------------------------------

namespace detail {

inline void subtract_taskbar_rect(RECT& work, const RECT& mon, const RECT& tb) {
    RECT inter{};
    if (!IntersectRect(&inter, &mon, &tb)) return;

    const LONG tbW = inter.right - inter.left;
    const LONG tbH = inter.bottom - inter.top;
    const LONG monW = mon.right - mon.left;
    const LONG monH = mon.bottom - mon.top;
    if (tbW <= 0 || tbH <= 0 || monW <= 0 || monH <= 0) return;

    // Determine which edge the taskbar is docked against.
    if (tbW >= tbH) {
        // Horizontal taskbar (top or bottom edge)
        const LONG monMidY = mon.top + monH / 2;
        const LONG tbMidY = inter.top + tbH / 2;
        if (tbMidY >= monMidY) {
            if (inter.top < work.bottom) work.bottom = inter.top;
        } else {
            if (inter.bottom > work.top) work.top = inter.bottom;
        }
    } else {
        // Vertical taskbar (left or right edge)
        const LONG monMidX = mon.left + monW / 2;
        const LONG tbMidX = inter.left + tbW / 2;
        if (tbMidX >= monMidX) {
            if (inter.left < work.right) work.right = inter.left;
        } else {
            if (inter.right > work.left) work.left = inter.right;
        }
    }
}

struct TaskbarEnumCtx {
    HMONITOR targetMonitor;
    RECT monRect;
    RECT* workRect;
};

inline BOOL CALLBACK enum_secondary_taskbar(HWND hwnd, LPARAM lParam) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return TRUE;
    if (wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;

    auto* ctx = reinterpret_cast<TaskbarEnumCtx*>(lParam);
    if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != ctx->targetMonitor) {
        return TRUE;
    }

    RECT tb{};
    if (GetWindowRect(hwnd, &tb)) {
        subtract_taskbar_rect(*ctx->workRect, ctx->monRect, tb);
    }
    return TRUE;
}

} // namespace detail

inline RECT get_safe_work_area(HMONITOR monitor) {
    if (!monitor) {
        POINT pt{ 0, 0 };
        monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) {
        RECT fallback{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        return fallback;
    }

    RECT work = mi.rcWork;

    // Check primary taskbar bounds.
    HWND primaryTb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (primaryTb && IsWindowVisible(primaryTb)) {
        if (MonitorFromWindow(primaryTb, MONITOR_DEFAULTTONEAREST) == monitor) {
            RECT tb{};
            if (GetWindowRect(primaryTb, &tb)) {
                detail::subtract_taskbar_rect(work, mi.rcMonitor, tb);
            }
        }
    }

    // Check secondary taskbars on multi-monitor setups.
    detail::TaskbarEnumCtx ctx{ monitor, mi.rcMonitor, &work };
    EnumWindows(detail::enum_secondary_taskbar, reinterpret_cast<LPARAM>(&ctx));

    // Guard against degenerate work rects.
    if (work.right <= work.left || work.bottom <= work.top) {
        return mi.rcWork;
    }
    return work;
}

// -----------------------------------------------------------------------------
// DWM window chrome helper
// -----------------------------------------------------------------------------

inline void apply_dark_rounded_window(HWND hwnd, bool cornerRound = true, bool border = true) {
    if (!hwnd || !IsWindow(hwnd)) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    DWORD cornerPref = cornerRound ? DWMWCP_ROUND : DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    COLORREF borderColor = border ? kBorderDefaultRef : 0xFFFFFFFEu /* DWMWA_COLOR_NONE */;
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    COLORREF captionColor = kBgPanelRef;
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &captionColor, sizeof(captionColor));
}

// -----------------------------------------------------------------------------
// Windows theme detection (taskbar icon polarity)
// -----------------------------------------------------------------------------

inline bool is_system_light_theme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (st != ERROR_SUCCESS) return false;
    return value != 0;
}

// -----------------------------------------------------------------------------
// WIC thumbnail loader (decodes & scales cleanly to premultiplied 32bpp BGRA)
// -----------------------------------------------------------------------------

inline bool load_wic_bgra_thumbnail(const std::wstring& path,
                                    UINT maxW,
                                    UINT maxH,
                                    std::vector<uint8_t>& outBgra,
                                    UINT& outW,
                                    UINT& outH) {
    outBgra.clear();
    outW = 0;
    outH = 0;
    if (path.empty() || maxW == 0 || maxH == 0) return false;

    HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInit = SUCCEEDED(initHr);
    if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE) {
        return false;
    }

    bool ok = false;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;

    do {
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory));
        if (FAILED(hr) || !factory) break;

        hr = factory->CreateDecoderFromFilename(
            path.c_str(),
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnLoad,
            &decoder);
        if (FAILED(hr) || !decoder) break;

        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr) || !frame) break;

        UINT srcW = 0;
        UINT srcH = 0;
        hr = frame->GetSize(&srcW, &srcH);
        if (FAILED(hr) || srcW == 0 || srcH == 0) break;

        const double scaleX = static_cast<double>(maxW) / static_cast<double>(srcW);
        const double scaleY = static_cast<double>(maxH) / static_cast<double>(srcH);
        const double fitScale = (std::min)(1.0, (std::min)(scaleX, scaleY));

        const UINT dstW = (std::max)(1u, static_cast<UINT>(std::lround(static_cast<double>(srcW) * fitScale)));
        const UINT dstH = (std::max)(1u, static_cast<UINT>(std::lround(static_cast<double>(srcH) * fitScale)));

        IWICBitmapSource* source = frame;
        if (dstW != srcW || dstH != srcH) {
            hr = factory->CreateBitmapScaler(&scaler);
            if (FAILED(hr) || !scaler) break;

            hr = scaler->Initialize(frame, dstW, dstH, WICBitmapInterpolationModeFant);
            if (FAILED(hr)) break;
            source = scaler;
        }

        hr = factory->CreateFormatConverter(&converter);
        if (FAILED(hr) || !converter) break;

        hr = converter->Initialize(
            source,
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
        if (FAILED(hr)) break;

        const uint64_t stride64 = static_cast<uint64_t>(dstW) * 4u;
        const uint64_t totalBytes64 = stride64 * static_cast<uint64_t>(dstH);
        if (stride64 == 0 || totalBytes64 == 0 || totalBytes64 > 64ull * 1024ull * 1024ull) {
            break;
        }

        const UINT stride = static_cast<UINT>(stride64);
        outBgra.resize(static_cast<size_t>(totalBytes64));

        hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(totalBytes64), outBgra.data());
        if (FAILED(hr)) {
            outBgra.clear();
            break;
        }

        outW = dstW;
        outH = dstH;
        ok = true;
    } while (false);

    safe_release(converter);
    safe_release(scaler);
    safe_release(frame);
    safe_release(decoder);
    safe_release(factory);

    if (didInit) {
        CoUninitialize();
    }
    return ok;
}

// -----------------------------------------------------------------------------
// Shell helpers
// -----------------------------------------------------------------------------

inline void open_file_shell(const std::wstring& path) {
    if (path.empty()) return;
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

inline void reveal_in_explorer(const std::wstring& path) {
    if (path.empty()) return;
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

} // namespace kacha::ui
