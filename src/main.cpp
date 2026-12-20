#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "audio.h"
#include "capture.h"
#include "config.h"
#include "osd.h"
#include "quick_panel.h"
#include "region_crop.h"
#include "resource_ids.h"
#include "ui_common.h"
#include "settings_window.h"

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 (reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4))
#endif

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

namespace {

constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\Kacha_SingleInstance_Mutex";
constexpr wchar_t kHostWindowClass[] = L"Kacha_TrayHost_Wnd";

constexpr UINT kMsgTrayIcon = WM_APP + 1;
constexpr UINT kMsgCaptureDone = WM_APP + 10;

constexpr UINT kTrayIconId = 1;
constexpr int kHotkeyIdWindow = 1;
constexpr int kHotkeyIdMonitor = 2;
constexpr int kHotkeyIdRegion = 3;
constexpr size_t kMaxRecents = 5;

// Enable dark Win32 popup menus on Windows 10 1903+ / Windows 11 via uxtheme ordinals.
void enable_dark_menus() {
    HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxtheme) return;

    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();

    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(
        reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135))));
    auto flushThemes = reinterpret_cast<FlushMenuThemesFn>(
        reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136))));

    // 2 == ForceDark
    if (setMode) setMode(2);
    if (flushThemes) flushThemes();
}

// Build a crisp monochrome camera-frame + center-dot HICON using a 32-bit DIB section.
HICON create_tray_icon(bool lightTaskbar) {
    const int size = (std::max)(16, GetSystemMetrics(SM_CXSMICON));

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask  = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi),
                                        DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!colorBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        return nullptr;
    }

    auto* px = static_cast<uint32_t*>(bits);
    const size_t total = static_cast<size_t>(size) * static_cast<size_t>(size);
    for (size_t i = 0; i < total; ++i) {
        px[i] = 0u;
    }

    const COLORREF col = lightTaskbar ? kacha::ui::kLightTrayIconRef : kacha::ui::kDarkTrayIconRef;
    const uint8_t cr = GetRValue(col);
    const uint8_t cg = GetGValue(col);
    const uint8_t cb = GetBValue(col);

    auto blend_pixel = [&](int x, int y, float alpha) {
        if (x < 0 || y < 0 || x >= size || y >= size || alpha <= 0.0f) return;
        const float a = (std::min)(1.0f, alpha);
        const uint8_t ia = static_cast<uint8_t>(std::lround(a * 255.0f));
        const uint8_t pr = static_cast<uint8_t>(std::lround(static_cast<float>(cr) * a));
        const uint8_t pg = static_cast<uint8_t>(std::lround(static_cast<float>(cg) * a));
        const uint8_t pb = static_cast<uint8_t>(std::lround(static_cast<float>(cb) * a));

        uint32_t& dst = px[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)];
        const uint8_t da = static_cast<uint8_t>((dst >> 24) & 0xFFu);
        if (ia >= da) {
            dst = (static_cast<uint32_t>(ia) << 24) |
                  (static_cast<uint32_t>(pr) << 16) |
                  (static_cast<uint32_t>(pg) << 8) |
                  static_cast<uint32_t>(pb);
        }
    };

    const float s = static_cast<float>(size);
    auto draw_rect_aa = [&](float x0, float y0, float x1, float y1) {
        const int ix0 = (std::max)(0, static_cast<int>(std::floor(x0 - 1.0f)));
        const int iy0 = (std::max)(0, static_cast<int>(std::floor(y0 - 1.0f)));
        const int ix1 = (std::min)(size - 1, static_cast<int>(std::ceil(x1 + 1.0f)));
        const int iy1 = (std::min)(size - 1, static_cast<int>(std::ceil(y1 + 1.0f)));
        for (int y = iy0; y <= iy1; ++y) {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = ix0; x <= ix1; ++x) {
                const float pxf = static_cast<float>(x) + 0.5f;
                const float ox = (std::min)(pxf + 0.5f, x1) - (std::max)(pxf - 0.5f, x0);
                const float oy = (std::min)(py + 0.5f, y1) - (std::max)(py - 0.5f, y0);
                if (ox > 0.0f && oy > 0.0f) {
                    blend_pixel(x, y, ox * oy);
                }
            }
        }
    };

    auto draw_capsule_aa = [&](float x0, float y0, float x1, float y1, float halfW) {
        const float dx = x1 - x0;
        const float dy = y1 - y0;
        const float lenSq = dx * dx + dy * dy;
        for (int y = 0; y < size; ++y) {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = 0; x < size; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                float t = 0.0f;
                if (lenSq > 0.0001f) {
                    t = std::clamp(((px - x0) * dx + (py - y0) * dy) / lenSq, 0.0f, 1.0f);
                }
                const float cx = x0 + t * dx;
                const float cy = y0 + t * dy;
                const float dist = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
                const float cov = (halfW + 0.6f) - dist;
                if (cov > 0.0f) {
                    blend_pixel(x, y, (std::min)(1.0f, cov));
                }
            }
        }
    };

    // Crisp monochrome K monogram (white on dark taskbar, dark on light taskbar).
    const float stemX0 = s * 0.20f;
    const float stemX1 = s * 0.36f;
    const float stemY0 = s * 0.14f;
    const float stemY1 = s * 0.86f;
    draw_rect_aa(stemX0, stemY0, stemX1, stemY1);

    const float midX = s * 0.44f;
    const float midY = s * 0.50f;
    const float armHalf = (std::max)(1.0f, s * 0.082f);
    draw_capsule_aa(midX, midY, s * 0.78f, s * 0.19f, armHalf);
    draw_capsule_aa(midX, midY, s * 0.78f, s * 0.81f, armHalf);

    HBITMAP maskBmp = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON icon = CreateIconIndirect(&ii);

    if (maskBmp) DeleteObject(maskBmp);
    DeleteObject(colorBmp);
    return icon;
}

std::wstring extract_file_name(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    return path.substr(pos + 1);
}

enum class CaptureMode {
    Window,
    Monitor,
};

struct CaptureJob {
    HWND notifyHwnd = nullptr;
    CaptureMode mode = CaptureMode::Window;
    HWND targetHwnd = nullptr;
    HMONITOR targetMonitor = nullptr;
    DWORD delayMs = 0;
    kacha::Config cfgCopy;
    std::atomic<LONG>* activeCounter = nullptr;
};

struct CaptureDonePayload {
    kacha::CaptureResult result;
    std::wstring gameName;
    SYSTEMTIME capturedAt{};
};

DWORD WINAPI capture_worker_proc(LPVOID param) {
    CaptureJob* job = static_cast<CaptureJob*>(param);
    if (!job) return 0;

    if (job->delayMs > 0) {
        Sleep(job->delayMs);
    }

    auto* payload = new CaptureDonePayload();
    GetLocalTime(&payload->capturedAt);

    if (job->mode == CaptureMode::Window) {
        HWND target = job->targetHwnd;
        if (!target || !IsWindow(target)) {
            target = GetForegroundWindow();
        }
        std::wstring exeName = kacha::get_process_exe_name(target);
        payload->gameName = kacha::resolve_game_name(job->cfgCopy, exeName);
        if (payload->gameName.empty()) payload->gameName = L"Capture";

        std::wstring outPath = kacha::format_output_path(job->cfgCopy, payload->gameName, payload->capturedAt, L"png");
        payload->result = kacha::capture_window_to_png(target, outPath);
    } else {
        HMONITOR mon = job->targetMonitor;
        if (!mon) {
            POINT pt{};
            GetCursorPos(&pt);
            mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        }
        payload->gameName = L"Desktop";

        kacha::Config monCfg = job->cfgCopy;
        monCfg.perGameSubfolder = true; // Always separate Full Monitor captures from Active Window.
        std::wstring outPath = kacha::format_output_path(monCfg, payload->gameName, payload->capturedAt, L"png");
        payload->result = kacha::capture_monitor_to_png(mon, outPath);
    }

    if (job->notifyHwnd && IsWindow(job->notifyHwnd)) {
        if (!PostMessageW(job->notifyHwnd, kMsgCaptureDone, 0, reinterpret_cast<LPARAM>(payload))) {
            delete payload;
        }
    } else {
        delete payload;
    }

    if (job->activeCounter) {
        job->activeCounter->fetch_sub(1);
    }
    delete job;
    return 0;
}

class KachaApp {
public:
    bool init(HINSTANCE hInstance) {
        hInstance_ = hInstance;
        enable_dark_menus();

        iniPath_ = kacha::get_default_ini_path();
        if (!kacha::load_config(cfg_, iniPath_)) {
            if (cfg_.outputRoot.empty()) {
                cfg_.outputRoot = kacha::get_default_output_root();
            }
            kacha::save_config(cfg_, iniPath_);
        }
        if (cfg_.outputRoot.empty()) {
            cfg_.outputRoot = kacha::get_default_output_root();
        }
        cfg_.runAtStartup = kacha::is_startup_task_enabled();

        taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = wnd_proc;
        wc.hInstance = hInstance_;
        wc.lpszClassName = kHostWindowClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        HWND hwnd = CreateWindowExW(
            0,
            kHostWindowClass,
            L"Kacha",
            WS_OVERLAPPEDWINDOW,
            0, 0, 0, 0,
            nullptr,
            nullptr,
            hInstance_,
            this);
        if (!hwnd) {
            return false;
        }

        osd_.create(hInstance_, hwnd_);
        osd_.set_action_callback(&KachaApp::on_osd_action, this);

        quickPanel_.create(hInstance_);
        quickPanel_.set_action_callback(&KachaApp::on_quick_panel_action, this);

        kacha::SettingsCallbacks setCbs{};
        setCbs.ctx = this;
        setCbs.on_config_changed = &KachaApp::on_webview_config_changed;
        setCbs.on_test_osd = &KachaApp::on_webview_test_osd;
        setCbs.on_reset_config = &KachaApp::on_settings_reset_config;
        settingsWindow_.set_callbacks(setCbs);

        add_tray_icon();
        register_hotkeys();
        load_recent_captures_from_disk();
        return true;
    }

    int run() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

    void shutdown() {
        unregister_hotkeys();
        remove_tray_icon();

        regionCrop_.destroy();
        settingsWindow_.destroy();
        quickPanel_.destroy();
        osd_.destroy();

        if (trayIcon_) {
            DestroyIcon(trayIcon_);
            trayIcon_ = nullptr;
        }

        // Wait briefly for any in-flight capture thread to finish posting.
        DWORD waited = 0;
        while (activeJobs_.load() > 0 && waited < 2000) {
            Sleep(25);
            waited += 25;
        }
    }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        KachaApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = reinterpret_cast<KachaApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = hwnd;
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        self = reinterpret_cast<KachaApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        return self->handle_message(hwnd, msg, wParam, lParam);
    }

    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (taskbarCreatedMsg_ != 0 && msg == taskbarCreatedMsg_) {
            add_tray_icon();
            return 0;
        }

        switch (msg) {
        case WM_SETTINGCHANGE:
            refresh_tray_icon();
            return 0;

        case WM_HOTKEY:
            handle_hotkey(static_cast<int>(wParam));
            return 0;

        case kMsgTrayIcon:
            handle_tray_message(lParam);
            return 0;

        case kMsgCaptureDone: {
            auto* payload = reinterpret_cast<CaptureDonePayload*>(lParam);
            if (payload) {
                handle_capture_done(*payload);
                delete payload;
            }
            return 0;
        }

        case WM_COMMAND:
            handle_command(LOWORD(wParam));
            return 0;

        case WM_DESTROY:
            shutdown();
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    void load_recent_captures_from_disk() {
        struct FoundFile {
            std::wstring fullPath;
            std::wstring fileName;
            std::wstring gameName;
            FILETIME writeTime{};
        };

        std::vector<FoundFile> found;
        const std::wstring root = cfg_.outputRoot.empty()
                                      ? kacha::get_default_output_root()
                                      : cfg_.outputRoot;

        auto has_png_ext = [](const wchar_t* name) -> bool {
            size_t len = wcslen(name);
            return len >= 4 && _wcsicmp(name + len - 4, L".png") == 0;
        };

        auto scan_dir = [&](const std::wstring& dir, const std::wstring& gameName, bool recurseSubdirs) {
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return;
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                const std::wstring full = dir + L"\\" + fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    if (recurseSubdirs) {
                        // Scan 1-level per-game subfolders
                        WIN32_FIND_DATAW sfd{};
                        HANDLE sh = FindFirstFileW((full + L"\\*").c_str(), &sfd);
                        if (sh != INVALID_HANDLE_VALUE) {
                            do {
                                if (wcscmp(sfd.cFileName, L".") == 0 || wcscmp(sfd.cFileName, L"..") == 0) continue;
                                if ((sfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && has_png_ext(sfd.cFileName)) {
                                    found.push_back(FoundFile{
                                        full + L"\\" + sfd.cFileName,
                                        sfd.cFileName,
                                        fd.cFileName,
                                        sfd.ftLastWriteTime,
                                    });
                                }
                            } while (FindNextFileW(sh, &sfd));
                            FindClose(sh);
                        }
                    }
                } else if (has_png_ext(fd.cFileName)) {
                    found.push_back(FoundFile{
                        full,
                        fd.cFileName,
                        gameName,
                        fd.ftLastWriteTime,
                    });
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        };

        scan_dir(root, L"Desktop", true);

        std::sort(found.begin(), found.end(), [](const FoundFile& a, const FoundFile& b) {
            return CompareFileTime(&a.writeTime, &b.writeTime) > 0;
        });

        recents_.clear();
        const size_t limit = (std::min)(kMaxRecents, found.size());
        if (limit == 0) return;

        IWICImagingFactory* wic = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

        for (size_t i = 0; i < limit; ++i) {
            const auto& f = found[i];
            kacha::ui::RecentCapture rc{};
            rc.filePath = f.fullPath;
            rc.fileName = f.fileName;
            rc.gameName = f.gameName;
            rc.wgcClean = (_wcsicmp(f.gameName.c_str(), L"Desktop") != 0 &&
                           _wcsicmp(f.gameName.c_str(), L"Region") != 0);

            SYSTEMTIME utc{};
            if (FileTimeToSystemTime(&f.writeTime, &utc)) {
                SystemTimeToTzSpecificLocalTime(nullptr, &utc, &rc.capturedAt);
            }

            if (wic) {
                IWICBitmapDecoder* decoder = nullptr;
                if (SUCCEEDED(wic->CreateDecoderFromFilename(
                        f.fullPath.c_str(), nullptr, GENERIC_READ,
                        WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
                    IWICBitmapFrameDecode* frame = nullptr;
                    if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                        frame->GetSize(&rc.width, &rc.height);
                        kacha::ui::safe_release(frame);
                    }
                    kacha::ui::safe_release(decoder);
                }
            }

            recents_.push_back(std::move(rc));
        }

        kacha::ui::safe_release(wic);
    }

    void add_tray_icon() {
        const bool light = kacha::ui::is_system_light_theme();
        lastLightTheme_ = light;
        if (trayIcon_) {
            DestroyIcon(trayIcon_);
            trayIcon_ = nullptr;
        }
        trayIcon_ = create_tray_icon(light);

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = kMsgTrayIcon;
        nid.hIcon = trayIcon_;
        lstrcpynW(nid.szTip, L"Kacha - Clean Game Capture", ARRAYSIZE(nid.szTip));
        Shell_NotifyIconW(NIM_ADD, &nid);
    }

    void refresh_tray_icon() {
        const bool light = kacha::ui::is_system_light_theme();
        if (light == lastLightTheme_ && trayIcon_) return;
        lastLightTheme_ = light;

        HICON newIcon = create_tray_icon(light);
        if (!newIcon) return;

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_ICON;
        nid.hIcon = newIcon;
        Shell_NotifyIconW(NIM_MODIFY, &nid);

        if (trayIcon_) DestroyIcon(trayIcon_);
        trayIcon_ = newIcon;
    }

    void remove_tray_icon() {
        if (!hwnd_) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }

    void register_hotkeys() {
        unregister_hotkeys();
        if (cfg_.hotkeyWindow.vk != 0) {
            RegisterHotKey(hwnd_, kHotkeyIdWindow, cfg_.hotkeyWindow.modifiers | MOD_NOREPEAT, cfg_.hotkeyWindow.vk);
        }
        if (cfg_.hotkeyMonitor.vk != 0) {
            RegisterHotKey(hwnd_, kHotkeyIdMonitor, cfg_.hotkeyMonitor.modifiers | MOD_NOREPEAT, cfg_.hotkeyMonitor.vk);
        }
        if (cfg_.hotkeyRegion.vk != 0) {
            RegisterHotKey(hwnd_, kHotkeyIdRegion, cfg_.hotkeyRegion.modifiers | MOD_NOREPEAT, cfg_.hotkeyRegion.vk);
        }
    }

    void unregister_hotkeys() {
        if (!hwnd_) return;
        UnregisterHotKey(hwnd_, kHotkeyIdWindow);
        UnregisterHotKey(hwnd_, kHotkeyIdMonitor);
        UnregisterHotKey(hwnd_, kHotkeyIdRegion);
    }

    void handle_hotkey(int id) {
        if (id == kHotkeyIdWindow) {
            start_capture(CaptureMode::Window, 0);
        } else if (id == kHotkeyIdMonitor) {
            start_capture(CaptureMode::Monitor, 0);
        } else if (id == kHotkeyIdRegion) {
            start_region_crop();
        }
    }

    void handle_tray_message(LPARAM lParam) {
        const UINT ev = static_cast<UINT>(lParam);
        if (ev == WM_LBUTTONUP) {
            POINT pt{};
            GetCursorPos(&pt);
            quickPanel_.toggle_near_tray(pt, cfg_, recents_);
        } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            show_context_menu();
        }
    }

    void show_context_menu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        std::wstring capWinLabel = L"Capture Active Window\t" + kacha::format_hotkey(cfg_.hotkeyWindow);
        std::wstring capMonLabel = L"Capture Full Monitor\t" + kacha::format_hotkey(cfg_.hotkeyMonitor);
        std::wstring capRegLabel = L"Region Crop\t" + kacha::format_hotkey(cfg_.hotkeyRegion);

        AppendMenuW(menu, MF_STRING, IDM_OPEN_QUICK_PANEL, L"Open Quick Panel");
        AppendMenuW(menu, MF_STRING, IDM_OPEN_GALLERY, L"Settings");
        SetMenuDefaultItem(menu, IDM_OPEN_QUICK_PANEL, FALSE);

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_CAPTURE_WINDOW, capWinLabel.c_str());
        AppendMenuW(menu, MF_STRING, IDM_CAPTURE_MONITOR, capMonLabel.c_str());
        AppendMenuW(menu, MF_STRING, IDM_CAPTURE_REGION, capRegLabel.c_str());

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (cfg_.osdEnabled ? MF_CHECKED : MF_UNCHECKED),
                    IDM_TOGGLE_OSD, L"OSD Notifications");
        AppendMenuW(menu, MF_STRING | (cfg_.shutterEnabled ? MF_CHECKED : MF_UNCHECKED),
                    IDM_TOGGLE_SHUTTER, L"Shutter Sound");
        AppendMenuW(menu, MF_STRING | (cfg_.autoCopyClipboard ? MF_CHECKED : MF_UNCHECKED),
                    IDM_TOGGLE_AUTOCOPY, L"Auto-Copy to Clipboard");

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (cfg_.runAtStartup ? MF_CHECKED : MF_UNCHECKED),
                    IDM_TOGGLE_STARTUP, L"Run at Windows Startup");
        AppendMenuW(menu, MF_STRING, IDM_OPEN_FOLDER, L"Open Output Folder");
        AppendMenuW(menu, MF_STRING, IDM_OPEN_INI, L"Open Kacha.ini");
        AppendMenuW(menu, MF_STRING, IDM_ABOUT, L"About Kacha");

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd_);
        TrackPopupMenuEx(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, pt.x, pt.y, hwnd_, nullptr);
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void handle_command(UINT id) {
        switch (id) {
        case IDM_OPEN_QUICK_PANEL: {
            POINT pt{};
            GetCursorPos(&pt);
            quickPanel_.show_near_tray(pt, cfg_, recents_);
            break;
        }
        case IDM_OPEN_GALLERY:
            settingsWindow_.open(hInstance_, hwnd_, cfg_, kacha::SettingsPage::General);
            break;
        case IDM_CAPTURE_WINDOW:
            start_capture(CaptureMode::Window, 120);
            break;
        case IDM_CAPTURE_MONITOR:
            start_capture(CaptureMode::Monitor, 120);
            break;
        case IDM_CAPTURE_REGION:
            start_region_crop();
            break;
        case IDM_TOGGLE_OSD:
            cfg_.osdEnabled = !cfg_.osdEnabled;
            kacha::save_config(cfg_, iniPath_);
            if (settingsWindow_.is_open()) settingsWindow_.update_config(cfg_);
            break;
        case IDM_TOGGLE_SHUTTER:
            cfg_.shutterEnabled = !cfg_.shutterEnabled;
            kacha::save_config(cfg_, iniPath_);
            if (settingsWindow_.is_open()) settingsWindow_.update_config(cfg_);
            break;
        case IDM_TOGGLE_AUTOCOPY:
            cfg_.autoCopyClipboard = !cfg_.autoCopyClipboard;
            kacha::save_config(cfg_, iniPath_);
            if (settingsWindow_.is_open()) settingsWindow_.update_config(cfg_);
            break;
        case IDM_TOGGLE_STARTUP: {
            const bool next = !cfg_.runAtStartup;
            if (kacha::set_startup_task_enabled(next)) {
                cfg_.runAtStartup = next;
                kacha::save_config(cfg_, iniPath_);
                if (settingsWindow_.is_open()) settingsWindow_.update_config(cfg_);
            } else {
                MessageBoxW(hwnd_,
                            L"Failed to update the Windows startup task.",
                            L"Kacha",
                            MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case IDM_OPEN_FOLDER: {
            std::wstring root = cfg_.outputRoot.empty() ? kacha::get_default_output_root() : cfg_.outputRoot;
            CreateDirectoryW(root.c_str(), nullptr);
            kacha::ui::open_file_shell(root);
            break;
        }
        case IDM_OPEN_INI:
            if (GetFileAttributesW(iniPath_.c_str()) == INVALID_FILE_ATTRIBUTES) {
                kacha::save_config(cfg_, iniPath_);
            }
            kacha::ui::open_file_shell(iniPath_);
            break;
        case IDM_ABOUT:
            settingsWindow_.open(hInstance_, hwnd_, cfg_, kacha::SettingsPage::About);
            break;
        case IDM_EXIT:
            DestroyWindow(hwnd_);
            break;
        default:
            break;
        }
    }

    void start_capture(CaptureMode mode, DWORD delayMs) {
        HWND targetHwnd = nullptr;
        HMONITOR targetMonitor = nullptr;
        if (mode == CaptureMode::Window) {
            targetHwnd = GetForegroundWindow();
            if (targetHwnd == hwnd_) {
                targetHwnd = nullptr;
            }
        } else {
            POINT pt{};
            GetCursorPos(&pt);
            targetMonitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        }

        auto* job = new CaptureJob();
        job->notifyHwnd = hwnd_;
        job->mode = mode;
        job->targetHwnd = targetHwnd;
        job->targetMonitor = targetMonitor;
        job->delayMs = delayMs;
        job->cfgCopy = cfg_;
        job->activeCounter = &activeJobs_;

        activeJobs_.fetch_add(1);
        HANDLE th = CreateThread(nullptr, 0, capture_worker_proc, job, 0, nullptr);
        if (th) {
            CloseHandle(th);
        } else {
            activeJobs_.fetch_sub(1);
            delete job;
        }
    }

    void handle_capture_done(const CaptureDonePayload& payload) {
        if (payload.result.status != kacha::CaptureStatus::Ok) {
            return;
        }

        kacha::play_shutter_sound(cfg_.shutterWavPath, cfg_.shutterVolume, cfg_.shutterEnabled);

        if (cfg_.autoCopyClipboard && !payload.result.savedPath.empty()) {
            kacha::copy_png_file_to_clipboard(hwnd_, payload.result.savedPath);
        }

        kacha::ui::RecentCapture rc{};
        rc.filePath = payload.result.savedPath;
        rc.fileName = extract_file_name(payload.result.savedPath);
        rc.gameName = payload.gameName;
        rc.width = payload.result.width;
        rc.height = payload.result.height;
        rc.wgcClean = true;
        rc.capturedAt = payload.capturedAt;

        recents_.insert(recents_.begin(), rc);
        if (recents_.size() > kMaxRecents) {
            recents_.resize(kMaxRecents);
        }

        if (quickPanel_.is_visible()) {
            quickPanel_.refresh(cfg_, recents_);
        }

        if (cfg_.osdEnabled) {
            osd_.show_capture(rc, cfg_);
        }
    }

    void start_region_crop() {
        if (regionCrop_.is_active()) {
            return;
        }
        regionCrop_.start(hInstance_, &KachaApp::on_region_crop_done, this);
    }

    static bool hotkey_equal(const kacha::HotkeySpec& a, const kacha::HotkeySpec& b) {
        return a.modifiers == b.modifiers && a.vk == b.vk;
    }

    static void on_region_crop_done(void* ctx, const kacha::RegionCropResult& result) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;
        if (result.action == kacha::RegionCropAction::Cancel) return;
        if (result.bgra.empty() || result.width == 0 || result.height == 0) return;

        SYSTEMTIME st{};
        GetLocalTime(&st);

        if (result.action == kacha::RegionCropAction::Save) {
            kacha::Config regCfg = self->cfg_;
            regCfg.perGameSubfolder = true; // Always separate Region Crop captures from Active Window.
            std::wstring outPath = kacha::format_output_path(regCfg, L"Region", st, L"png");
            HRESULT hr = kacha::save_bgra_to_png(
                outPath, result.bgra.data(), result.width, result.height, result.rowPitch);
            if (FAILED(hr)) {
                return;
            }

            kacha::play_shutter_sound(self->cfg_.shutterWavPath, self->cfg_.shutterVolume, self->cfg_.shutterEnabled);

            if (self->cfg_.autoCopyClipboard) {
                kacha::copy_bgra_to_clipboard(
                    self->hwnd_, result.bgra.data(), result.width, result.height, result.rowPitch);
            }

            kacha::ui::RecentCapture rc{};
            rc.filePath = outPath;
            rc.fileName = extract_file_name(outPath);
            rc.gameName = L"Region";
            rc.width = result.width;
            rc.height = result.height;
            rc.wgcClean = false;
            rc.capturedAt = st;

            self->recents_.insert(self->recents_.begin(), rc);
            if (self->recents_.size() > kMaxRecents) {
                self->recents_.resize(kMaxRecents);
            }

            if (self->quickPanel_.is_visible()) {
                self->quickPanel_.refresh(self->cfg_, self->recents_);
            }
            if (self->cfg_.osdEnabled) {
                self->osd_.show_capture(rc, self->cfg_);
            }
        } else if (result.action == kacha::RegionCropAction::Copy) {
            if (!kacha::copy_bgra_to_clipboard(
                    self->hwnd_, result.bgra.data(), result.width, result.height, result.rowPitch)) {
                return;
            }

            kacha::play_shutter_sound(self->cfg_.shutterWavPath, self->cfg_.shutterVolume, self->cfg_.shutterEnabled);

            if (self->cfg_.osdEnabled) {
                kacha::ui::RecentCapture rc{};
                rc.fileName = L"Copied to clipboard";
                rc.gameName = L"Region";
                rc.width = result.width;
                rc.height = result.height;
                rc.wgcClean = false;
                rc.capturedAt = st;
                self->osd_.show_capture(rc, self->cfg_);
            }
        }
    }

    static void on_webview_capture_window(void* ctx) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;
        self->start_capture(CaptureMode::Window, 120);
    }

    static void on_webview_config_changed(void* ctx, const kacha::Config& newCfg) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;

        const bool hotkeysChanged =
            !hotkey_equal(self->cfg_.hotkeyWindow, newCfg.hotkeyWindow) ||
            !hotkey_equal(self->cfg_.hotkeyMonitor, newCfg.hotkeyMonitor) ||
            !hotkey_equal(self->cfg_.hotkeyRegion, newCfg.hotkeyRegion);
        const bool startupChanged = (self->cfg_.runAtStartup != newCfg.runAtStartup);
        const bool prevStartup = self->cfg_.runAtStartup;
        const bool outputChanged = (self->cfg_.outputRoot != newCfg.outputRoot);

        self->cfg_ = newCfg;

        if (startupChanged) {
            if (!kacha::set_startup_task_enabled(newCfg.runAtStartup)) {
                self->cfg_.runAtStartup = prevStartup;
                if (self->settingsWindow_.is_open()) {
                    self->settingsWindow_.update_config(self->cfg_);
                }
            }
        }

        if (hotkeysChanged) {
            self->register_hotkeys();
        }
        if (outputChanged) {
            self->load_recent_captures_from_disk();
        }

        kacha::save_config(self->cfg_, self->iniPath_);

        if (self->quickPanel_.is_visible()) {
            self->quickPanel_.refresh(self->cfg_, self->recents_);
        }
    }

    static void on_webview_test_osd(void* ctx, const kacha::Config& testCfg) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;

        kacha::play_shutter_sound(testCfg.shutterWavPath, testCfg.shutterVolume, testCfg.shutterEnabled);

        kacha::ui::RecentCapture rc{};
        if (!self->recents_.empty()) {
            rc = self->recents_.front();
        } else {
            rc.fileName = L"Kacha_Sample_Preview.png";
            rc.gameName = L"Preview";
            rc.width = 1920;
            rc.height = 1080;
            rc.wgcClean = true;
            GetLocalTime(&rc.capturedAt);
        }
        self->osd_.show_capture(rc, testCfg);
    }

    static void on_settings_reset_config(void* ctx) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;
        kacha::Config defaults{};
        defaults.outputRoot = kacha::get_default_output_root();
        self->cfg_ = defaults;
        self->register_hotkeys();
        kacha::save_config(self->cfg_, self->iniPath_);
        if (self->settingsWindow_.is_open()) {
            self->settingsWindow_.update_config(self->cfg_);
        }
        if (self->quickPanel_.is_visible()) {
            self->quickPanel_.refresh(self->cfg_, self->recents_);
        }
    }

    static void on_osd_action(void* ctx, int action, const std::wstring& filePath) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;
        switch (action) {
        case kacha::kOsdActionOpen:
            if (!filePath.empty()) {
                kacha::ui::open_file_shell(filePath);
            }
            break;
        case kacha::kOsdActionCopy:
            if (!filePath.empty()) {
                kacha::copy_png_file_to_clipboard(self->hwnd_, filePath);
            }
            break;
        case kacha::kOsdActionFolder:
            if (!filePath.empty()) {
                kacha::ui::reveal_in_explorer(filePath);
            }
            break;
        case kacha::kOsdActionOpenGallery:
            if (!filePath.empty()) {
                kacha::ui::reveal_in_explorer(filePath);
            } else {
                const std::wstring root = self->cfg_.outputRoot.empty()
                                              ? kacha::get_default_output_root()
                                              : self->cfg_.outputRoot;
                CreateDirectoryW(root.c_str(), nullptr);
                kacha::ui::open_file_shell(root);
            }
            break;
        default:
            break;
        }
    }

    static void on_quick_panel_action(void* ctx, kacha::QuickPanelAction action, const std::wstring& filePath) {
        auto* self = static_cast<KachaApp*>(ctx);
        if (!self) return;
        self->quickPanel_.hide();
        switch (action) {
        case kacha::QuickPanelAction::CaptureWindow:
            self->start_capture(CaptureMode::Window, 120);
            break;
        case kacha::QuickPanelAction::CaptureMonitor:
            self->start_capture(CaptureMode::Monitor, 120);
            break;
        case kacha::QuickPanelAction::CaptureRegion:
            self->start_region_crop();
            break;
        case kacha::QuickPanelAction::OpenGallery: {
            const std::wstring root = self->cfg_.outputRoot.empty()
                                          ? kacha::get_default_output_root()
                                          : self->cfg_.outputRoot;
            CreateDirectoryW(root.c_str(), nullptr);
            kacha::ui::open_file_shell(root);
            break;
        }
        case kacha::QuickPanelAction::OpenSettings:
            self->settingsWindow_.open(self->hInstance_, self->hwnd_, self->cfg_, kacha::SettingsPage::General);
            break;
        case kacha::QuickPanelAction::OpenRecent:
            if (!filePath.empty()) {
                kacha::ui::open_file_shell(filePath);
            }
            break;
        default:
            break;
        }
    }

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON trayIcon_ = nullptr;
    bool lastLightTheme_ = false;
    UINT taskbarCreatedMsg_ = 0;

    std::wstring iniPath_;
    kacha::Config cfg_;
    std::vector<kacha::ui::RecentCapture> recents_;
    std::atomic<LONG> activeJobs_{0};

    kacha::OsdPopup osd_;
    kacha::QuickPanel quickPanel_;
    kacha::RegionCropOverlay regionCrop_;
    kacha::SettingsWindow settingsWindow_;
};

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutexName);
    if (!mutex) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInitCom = SUCCEEDED(comHr);

    int exitCode = 0;
    {
        KachaApp app;
        if (app.init(hInstance)) {
            exitCode = app.run();
        } else {
            exitCode = 1;
        }
    }

    if (didInitCom) {
        CoUninitialize();
    }
    CloseHandle(mutex);
    return exitCode;
}
