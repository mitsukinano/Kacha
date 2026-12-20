#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace kacha {

enum class OsdStyle : int {
    CompactCard     = 0,
    DynamicIsland   = 1,
    EdgeAccentStrip = 2,
};

enum class OsdSize : int {
    Compact = 0,
    Normal  = 1,
    Large   = 2,
};

enum class OsdCorner : int {
    TopLeft     = 0,
    TopRight    = 1,
    BottomLeft  = 2,
    BottomRight = 3,
    TopCenter   = 4,
};

struct HotkeySpec {
    UINT modifiers = 0; // Win32 MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_WIN
    UINT vk = 0;        // Win32 virtual-key code

    bool operator==(const HotkeySpec& rhs) const {
        return modifiers == rhs.modifiers && vk == rhs.vk;
    }
    bool operator!=(const HotkeySpec& rhs) const {
        return !(*this == rhs);
    }
};

struct GameAlias {
    std::wstring exeName;
    std::wstring friendlyName;
};

struct Config {
    // [General]
    std::wstring outputRoot;
    bool perGameSubfolder = true;
    std::wstring filenameTemplate = L"{game}_{yyyy}{MM}{dd}_{HH}{mm}{ss}";
    bool autoCopyClipboard = false;
    bool runAtStartup = false;

    // [OSD]
    bool osdEnabled = true;
    OsdStyle osdStyle = OsdStyle::CompactCard;
    OsdSize osdSize = OsdSize::Normal;
    OsdCorner osdCorner = OsdCorner::BottomRight;
    int osdDurationMs = 3500;
    bool osdBurstStack = true;
    bool osdAnimate = true;
    bool osdClickThroughIdle = true;

    // [Audio]
    bool shutterEnabled = true;
    int shutterVolume = 80; // 0..100
    std::wstring shutterWavPath;

    // [Hotkeys]
    HotkeySpec hotkeyWindow{MOD_ALT, VK_F1};
    HotkeySpec hotkeyMonitor{MOD_SHIFT, VK_F1};
    HotkeySpec hotkeyRegion{MOD_ALT, VK_F2};

    // [GameAliases]
    std::vector<GameAlias> gameAliases;
};

std::wstring get_default_ini_path();
std::wstring get_default_output_root();

bool load_config(Config& cfg, const std::wstring& iniPath);
bool save_config(const Config& cfg, const std::wstring& iniPath);

std::wstring resolve_game_name(const Config& cfg, const std::wstring& exeName);
std::wstring format_output_path(
    const Config& cfg,
    const std::wstring& gameName,
    const SYSTEMTIME& st,
    const std::wstring& ext = L"png");

bool parse_hotkey(const std::wstring& text, HotkeySpec& out);
std::wstring format_hotkey(const HotkeySpec& spec);

bool set_startup_task_enabled(bool enabled);
bool is_startup_task_enabled();

} // namespace kacha
