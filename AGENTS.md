# AGENTS.md - Kacha Project Guide

Guidelines, architecture plan, technical invariants, and conventions for AI coding agents working in `d:\Programs\Kacha`.

---

## 1. Project Identity & Scope
- **Purpose:** Hybrid C++20 + WebView2 Windows 10/11 (x64) system-tray screenshot utility for clean per-window game capture (excluding out-of-process overlays like Discord Overlay), with a native non-activating OSD toast, Quick Panel, and an on-demand WebView2 Gallery/Lightbox/Settings UI.
- **Tech Stack:**
  - **Core / Background:** Pure Win32, Direct2D (OSD/Region Crop), WIC, D3D11, `Windows.Graphics.Capture` (WGC via `src/wgc_abi.h`), and COM (`ITaskService` for optional startup). Compiled with Zig (`zig c++`, `x86_64-windows-gnu`, `-std=c++20`, `-fno-exceptions -fno-rtti`, `-Wl,--subsystem,windows`). Zero `.NET` or external runtime dependencies.
  - **Rich UI (On-Demand):** Built-in Microsoft Edge **WebView2** Runtime hosting a lightweight local frontend (`ui/`: HTML/CSS/JS via Vite + Tailwind + Lucide icons). Created only when Gallery/Settings/About is opened and destroyed on close to keep background RAM low.
- **Compiler:** Zig (`zig c++`, `x86_64-windows-gnu`, `-std=c++20`, `-fno-exceptions -fno-rtti`, `-Wl,--subsystem,windows`). Never introduce C++ exceptions, RTTI, or MSVC-only dependencies in the C++ core.
- **Design Reference:** Follows the TrayLLT Win32/DWM patterns for the native host and `design/kacha-full-mockup.figcraft` (from `_backup_2026-12-20/design/` when restored) for the dark monochrome UI.

---

## 2. Build & Verification (Target Setup)
Once source files exist:
- Use `build.bat` to compile `src/resource.res` via `zig rc` and link `Kacha.exe`.
- Verify changes with `-Wall -Wextra -Wpedantic -O2 -s -fno-exceptions -fno-rtti` targeting **0 errors and 0 warnings**.
- Keep manifest privilege as `asInvoker` unless explicitly changed by the user; do not add `requireAdministrator` by default.

---

## 3. Planned File Map

| Path | Responsibility |
| :--- | :--- |
| `PLAN.md` | Agreed product decisions, phased roadmap, and open UI items. |
| `src/main.cpp` | Single-instance mutex, tray icon, context menu, hotkey dispatch, lifecycle coordination. |
| `src/config.h/.cpp` | Portable `Kacha.ini` persistence, output templates, friendly game-name mapping, startup task helper. |
| `src/capture.h/.cpp` | WGC per-`HWND` capture, D3D11 staging readback, WIC PNG encoding, Full Monitor and Region Crop fallbacks. |
| `src/audio.h/.cpp` | Custom `.wav` shutter playback (mute + volume) and clipboard helpers. |
| `src/osd.h/.cpp` | Non-activating layered native Direct2D notification toast (click-through idle, interactive on hover). |
| `src/region_crop.h/.cpp` | Native virtual-desktop Region Crop overlay selector (`Alt+F2`). |
| `src/webview_host.h/.cpp` | On-demand WebView2 Win32 host window, JSON IPC bridge (`PostWebMessageAsJson` / `WebMessageReceived`), virtual host mapping for local assets and thumbnails, destroy/trim on close. |
| `ui/` | Lightweight static frontend (Vite + Tailwind + Lucide icons) for Gallery, Lightbox, Settings, About, and optional Quick Panel. |
| `src/ui_common.h` | Shared DWM helpers, DPI utilities, taskbar-safe work area calculation, COM release helpers. |

---

## 4. Technical Invariants
1. **No DLL Injection:** Never hook game render pipelines (`IDXGISwapChain::Present` or similar). Rely exclusively on `Windows.Graphics.Capture` and standard Windows capture APIs so the tool stays anti-cheat safe.
2. **Non-Activating OSD:** The screenshot toast must use `WS_EX_NOACTIVATE | WS_EX_TOPMOST` so it never steals focus from fullscreen/borderless games. Default idle state must be click-through (`WS_EX_TRANSPARENT`), toggling interactivity only while hovered.
3. **`WM_NCCREATE` Window Binding:** Assign `self->hwnd_ = hwnd` inside `WM_NCCREATE` and pass the incoming `HWND hwnd` to `DefWindowProcW`. Never pass an uninitialized `hwnd_` before `CreateWindowExW` returns.
4. **Taskbar-Safe Positioning:** Position `QuickPanel` and `OsdPopup` using actual `Shell_TrayWnd` bounds (safe work-area helper), because auto-hide or translucent taskbars can report `rcWork == rcMonitor`.
5. **Lazy Memory Footprint:** The WebView2 host window must be created on demand when Gallery/Settings/About is opened and destroyed cleanly on close so idle background RAM stays minimal. Keep thumbnails loaded lazily.
6. **Per-Monitor DPI Awareness:** Handle `PerMonitorV2` DPI scaling across all native Win32/Direct2D windows (OSD, Region Crop overlay, Quick Panel) and the WebView2 host frame.
7. **Error Safety Without Exceptions:** Use explicit return codes / `HRESULT` checks (`-fno-exceptions -fno-rtti`). Always release COM and D3D11 objects deterministically.
8. **Safe IPC Boundary:** Validate all JSON messages coming from WebView2 in C++ before touching the filesystem, deleting files (Recycle Bin only), or changing `Kacha.ini`.

---

## 5. Style & Documentation Rules
- Keep prose direct and factual.
- Avoid em-dashes and en-dashes in documentation.
- Use short conventional commits (`feat:`, `fix:`, `docs:`).
- Exclude build artifacts (`*.exe`, `*.ini`, `*.res`, `.zig-cache/`, `zig-out/`) from version control.
