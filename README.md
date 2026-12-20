<div align="center">

<img src="https://cdn.jsdelivr.net/gh/devicons/devicon/icons/windows11/windows11-original.svg" width="56" alt="Windows" />
&nbsp;&nbsp;&nbsp;
<img src="https://cdn.jsdelivr.net/gh/devicons/devicon/icons/cplusplus/cplusplus-original.svg" width="56" alt="C++" />
&nbsp;&nbsp;&nbsp;
<img src="https://raw.githubusercontent.com/ziglang/logo/master/zig-mark.svg" width="56" alt="Zig" />

# Kacha (カシャ)

**Native C++20 system-tray screenshot utility for clean per-window game captures, ShareX-style region cropping, and non-activating Direct2D OSD notifications**

[![Platform](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011%20(x64)-0078D6?style=for-the-badge&logo=windows11&logoColor=white)](#requirements)
[![Language](https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](#build-from-source)
[![Compiler](https://img.shields.io/badge/Built%20with-Zig%200.17-F7A41D?style=for-the-badge&logo=zig&logoColor=white)](https://ziglang.org/)
[![Repo](https://img.shields.io/badge/GitHub-mitsukinano%2FKacha-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/mitsukinano/Kacha)

<br/>

<img src="assets/preview.png" width="380" alt="Kacha Quick Panel" />

</div>

---

> [!NOTE]
> Personal utility built with [Google Antigravity](https://antigravity.google/).
> Single standalone executable (~550 KB) with zero DLL injection, zero `.NET` dependency, and zero WebView2 runtime overhead.

> [!IMPORTANT]
> **Anti-cheat safe capture.** Kacha relies exclusively on `Windows.Graphics.Capture` (WGC) and standard Win32/D3D11/WIC APIs. It never hooks `IDXGISwapChain::Present` or injects into game processes.

---

## Architecture

A single native Windows process runs in the system tray, dispatching global hotkeys to an async capture worker, a ShareX-style region crop overlay, a Direct2D Quick Panel, a non-activating OSD toast, and a native Direct2D Settings window.

```mermaid
flowchart LR
    Tray["System Tray Icon"] -->|Left Click| QP["Quick Panel (Direct2D)"]
    Tray -->|Right Click| Menu["Tray Context Menu"]
    Hotkeys["Global Hotkeys"] --> App["KachaApp Controller"]
    QP --> App
    Menu --> Settings["Settings & About (Direct2D)"]
    App -->|Alt+F1| WGC["WGC Capture (Per-HWND)"]
    App -->|Shift+F1| Mon["Monitor Capture"]
    App -->|Alt+F2| Reg["Region Crop Overlay (ShareX-style)"]
    WGC --> Save["WIC PNG Encoder + Clipboard"]
    Mon --> Save
    Reg --> Save
    Save --> Audio["Shutter Sound (Embedded WAV)"]
    Save --> OSD["Non-Activating OSD Toast"]
```

---

## Features

- **Clean Per-Window Capture (`Alt+F1`):**
  - Uses `Windows.Graphics.Capture` (WGC) via `src/wgc_abi.h` to capture the active window while excluding out-of-process overlays (such as Discord Overlay).
  - Supports **Process Aliases** to map executable names (e.g. `GenshinImpact.exe`) to friendly folder names.
- **Full Monitor Capture (`Shift+F1`):**
  - Captures the monitor containing the cursor.
  - Always saved separately into `<outputRoot>\Desktop\`.
- **ShareX-Style Region Crop (`Alt+F2`):**
  - **Hover-window snap + free drag:** automatically highlights the topmost window under the cursor (`DWMWA_EXTENDED_FRAME_BOUNDS`).
  - Quick click captures the highlighted window immediately; drag captures a custom rectangle immediately on mouse release.
  - Full-screen dashed crosshair, dimmed scrim, rule-of-thirds guides, and a `15x15` **Pixel Magnifier Loupe** showing live `X, Y`, `W x H`, and `#RRGGBB` color under the cursor.
  - Always saved separately into `<outputRoot>\Region\`.
  - Press `Esc` or right-click to cancel.
- **Non-Activating OSD Toast:**
  - `WS_EX_NOACTIVATE | WS_EX_TOPMOST` so it never steals focus from fullscreen or borderless games.
  - Idle click-through (`WS_EX_TRANSPARENT`) with interactive actions on hover.
  - 3 selectable styles: **Compact Card**, **Dynamic Island**, and **Edge Accent Strip**, plus **Burst Stack (`xN`)**.
- **Quick Panel (Left-Click Tray Icon):**
  - One-click capture buttons (`Active Window`, `Full Monitor`, `Region Crop`), persistent **5 Recent Captures** loaded from disk across restarts, `Open Folder`, and Settings gear button.
- **Native Direct2D Settings (7 Tabs):**
  - `General`, `Hotkeys` (live key recorder + conflict check), `Storage` (folder picker + template chips + preview), `OSD Toast` (live preview + Test button), `Audio` (embedded shutter `.wav` + custom `.wav` + volume slider), `Process Aliases`, and `About` (`@mitsukinano` + repo link).
- **System Integration:**
  - Runs as `asInvoker` (no Administrator prompt required).
  - Optional Windows startup via Task Scheduler (`ITaskService`).
  - Portable `Kacha.ini` configuration stored next to `Kacha.exe`.
  - Per-Monitor DPI aware (`PerMonitorV2`) with taskbar-safe positioning (`Shell_TrayWnd`).

---

## Default Hotkeys

| Shortcut | Action | Output Folder |
| :--- | :--- | :--- |
| `Alt+F1` | Capture Active Window (WGC) | `<outputRoot>\<GameName>\` |
| `Shift+F1` | Capture Full Monitor | `<outputRoot>\Desktop\` |
| `Alt+F2` | Region Crop (ShareX-style) | `<outputRoot>\Region\` |

All hotkeys can be customized from the **Hotkeys** tab in Settings.

---

## Requirements

- Windows 10 / 11 (x64)
- No external runtimes required (no `.NET`, no Visual C++ Redistributable, no WebView2 needed)

---

## Configuration (`Kacha.ini`)

Created automatically next to `Kacha.exe` on first run:

```ini
[General]
OutputRoot=C:\Users\<You>\Pictures\Kacha
PerGameSubfolder=1
FilenameTemplate={game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}
AutoCopyClipboard=0
RunAtStartup=0

[OSD]
Enabled=1
Style=0
Size=1
Corner=3
DurationMs=3500
BurstStack=1
Animate=1
ClickThroughIdle=1

[Audio]
Enabled=1
Volume=80
WavPath=

[Hotkeys]
Window=Alt+F1
Monitor=Shift+F1
Region=Alt+F2

[GameAliases]
```

- `Style`: `0` = Compact Card, `1` = Dynamic Island, `2` = Edge Accent Strip.
- `Size`: `0` = Compact, `1` = Normal, `2` = Large.
- `Corner`: `0` = Top Left, `1` = Top Right, `2` = Bottom Left, `3` = Bottom Right, `4` = Top Center.

---

## Build from Source

Requires [Zig](https://ziglang.org/) (`zig c++`):

```bat
winget install -e --id zig.zig
build.bat
```

Outputs a single standalone executable `Kacha.exe` in the repository root with embedded manifest, GitHub avatar, and default shutter sound.

---

## Credits & Acknowledgements

<table>
  <tr>
    <td align="center" width="110">
      <a href="https://lucide.dev/">
        <img src="https://lucide.dev/logo.light.svg" width="48" alt="Lucide Icons" />
      </a>
    </td>
    <td>
      <strong><a href="https://lucide.dev/">Lucide Icons</a></strong><br/>
      Visual reference for the Direct2D vector icons used across the Quick Panel and Settings sidebar.
    </td>
  </tr>
  <tr>
    <td align="center" width="110">
      <a href="https://getsharex.com/">
        <img src="https://getsharex.com/img/ShareX_Logo.png" width="48" alt="ShareX" />
      </a>
    </td>
    <td>
      <strong><a href="https://getsharex.com/">ShareX</a></strong><br/>
      Inspiration for the region capture overlay workflow (window snap, dashed crosshair, and pixel magnifier loupe).
    </td>
  </tr>
  <tr>
    <td align="center" width="110">
      <a href="https://antigravity.google/">
        <img src="https://antigravity.google/assets/image/antigravity-logo.png" width="52" alt="Google Antigravity" />
      </a>
    </td>
    <td>
      <strong><a href="https://antigravity.google/">Google Antigravity</a></strong><br/>
      AI coding agent used to build and refine this native C++20 implementation.
    </td>
  </tr>
  <tr>
    <td align="center" width="110">
      <a href="https://ziglang.org/">
        <img src="https://raw.githubusercontent.com/ziglang/logo/master/zig-mark.svg" width="52" alt="Zig" />
      </a>
    </td>
    <td>
      <strong><a href="https://ziglang.org/">Zig Toolchain</a></strong><br/>
      Used (<code>zig c++</code> / <code>zig rc</code>) to compile the standalone Windows executable without Visual Studio.
    </td>
  </tr>
</table>

---

## Author

Made by **[@mitsukinano](https://github.com/mitsukinano)** · [github.com/mitsukinano/Kacha](https://github.com/mitsukinano/Kacha)
