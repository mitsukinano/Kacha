#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <string>
#include <vector>

#include "config.h"

namespace kacha {

enum class SettingsPage : int {
    General = 0,
    Hotkeys = 1,
    Storage = 2,
    Osd     = 3,
    Audio   = 4,
    Aliases = 5,
    About   = 6,
};

struct SettingsCallbacks {
    void* ctx = nullptr;
    void (*on_config_changed)(void* ctx, const Config& newCfg) = nullptr;
    void (*on_test_osd)(void* ctx, const Config& cfg) = nullptr;
    void (*on_reset_config)(void* ctx) = nullptr;
};

class SettingsWindow {
public:
    SettingsWindow();
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    void set_callbacks(const SettingsCallbacks& cbs);
    bool open(HINSTANCE hInstance, HWND ownerHwnd, const Config& cfg, SettingsPage page = SettingsPage::General);
    void update_config(const Config& cfg);
    void destroy();
    bool is_open() const;

private:
    enum class HitId : int {
        None = 0,
        BtnMinimize,
        BtnClose,
        NavTab,
        // General
        TogStartup,
        TogAutoCopy,
        BtnOpenIniFolder,
        BtnResetDefaults,
        // Hotkeys
        HkWindow,
        HkMonitor,
        HkRegion,
        // Storage
        BtnBrowseFolder,
        BtnOpenOutputFolder,
        TogPerGameSub,
        ChipTemplate,
        // OSD
        BtnTestOsd,
        TogOsdEnabled,
        TogClickThrough,
        TogBurstStack,
        TogAnimate,
        SegStyle,
        SegSize,
        SegCorner,
        DurSlider,
        // Audio
        BtnTestSound,
        TogShutterEnabled,
        VolSlider,
        BtnBrowseWav,
        BtnClearWav,
        // Process Aliases
        BtnAddAlias,
        BtnRemoveAlias,
        // About
        BtnOpenGithub,
        BtnOpenRepo,
    };

    struct HitZone {
        D2D1_RECT_F rect{};
        HitId id = HitId::None;
        int index = -1;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool ensure_resources();
    void discard_device_resources();
    void ensure_pfp_bitmap();
    void ensure_alias_inputs();
    void sync_alias_inputs_visibility();
    void render();

    void draw_titlebar(ID2D1SolidColorBrush* brush);
    void draw_sidebar(ID2D1SolidColorBrush* brush);
    void draw_nav_icon(ID2D1SolidColorBrush* brush, int tabIndex, float cx, float cy, bool active);
    void draw_k_monogram(ID2D1SolidColorBrush* brush, float x, float y, float size, bool colored);
    void draw_content(ID2D1SolidColorBrush* brush);
    void draw_page_general(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_hotkeys(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_storage(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_osd(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_audio(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_aliases(ID2D1SolidColorBrush* brush, float x, float y, float w);
    void draw_page_about(ID2D1SolidColorBrush* brush, float x, float y, float w);

    void draw_card(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, const wchar_t* title);
    void draw_toggle_row(ID2D1SolidColorBrush* brush, float x, float y, float w,
                         const wchar_t* label, const wchar_t* desc, bool checked, HitId id);
    void draw_button(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, const wchar_t* label,
                     HitId id, bool primary = false, bool danger = false, int index = -1);
    void draw_segmented(ID2D1SolidColorBrush* brush, float x, float y, float h,
                        const wchar_t* const* labels, int count, int activeIdx, HitId id);
    void draw_slider(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, float frac, HitId id);
    void draw_osd_preview(ID2D1SolidColorBrush* brush, D2D1_RECT_F box);

    void add_hit(D2D1_RECT_F rc, HitId id, int index = -1);
    HitZone hit_test(float dipX, float dipY) const;
    void handle_click(const HitZone& hit);
    void handle_slider_drag(float dipX);
    void emit_config_changed();
    void handle_hotkey_keydown(WPARAM vk);

    HINSTANCE hInstance_ = nullptr;
    HWND ownerHwnd_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND editExe_ = nullptr;
    HWND editFriendly_ = nullptr;
    HFONT editFont_ = nullptr;
    HBRUSH editBgBrush_ = nullptr;
    float scale_ = 1.0f;

    Config cfg_;
    SettingsCallbacks cbs_;
    SettingsPage page_ = SettingsPage::General;

    int hoverIdx_ = -1;
    HitId pressedId_ = HitId::None;
    int pressedIndex_ = -1;
    int recordingHotkey_ = -1; // 0=window, 1=monitor, 2=region
    HitId draggingSlider_ = HitId::None;
    D2D1_RECT_F durSliderRect_{};
    D2D1_RECT_F volSliderRect_{};

    std::vector<HitZone> hits_;

    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    ID2D1Bitmap* pfpBitmap_ = nullptr;

    IDWriteTextFormat* tfTitle_ = nullptr;
    IDWriteTextFormat* tfHeading_ = nullptr;
    IDWriteTextFormat* tfCardTitle_ = nullptr;
    IDWriteTextFormat* tfLabel_ = nullptr;
    IDWriteTextFormat* tfDesc_ = nullptr;
    IDWriteTextFormat* tfBtn_ = nullptr;
    IDWriteTextFormat* tfBtnCenter_ = nullptr;
    IDWriteTextFormat* tfSmall_ = nullptr;
    IDWriteTextFormat* tfSmallCenter_ = nullptr;
    IDWriteTextFormat* tfMono_ = nullptr;
    IDWriteTextFormat* tfHero_ = nullptr;
};

} // namespace kacha
