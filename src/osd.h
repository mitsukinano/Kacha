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

#include <cstdint>
#include <string>
#include <vector>

#include "config.h"
#include "ui_common.h"

namespace kacha {

enum OsdAction : int {
    kOsdActionOpen        = 1,
    kOsdActionCopy        = 2,
    kOsdActionFolder      = 3,
    kOsdActionOpenGallery = 4,
};

using OsdActionCallback = void (*)(void* ctx, int action, const std::wstring& filePath);

class OsdPopup {
public:
    OsdPopup() = default;
    ~OsdPopup();

    OsdPopup(const OsdPopup&) = delete;
    OsdPopup& operator=(const OsdPopup&) = delete;

    bool create(HINSTANCE hInstance, HWND ownerMsgHwnd = nullptr);
    void destroy();

    void show_capture(const ui::RecentCapture& cap, const Config& cfg);
    void hide();

    void set_action_callback(OsdActionCallback cb, void* ctx);
    bool is_visible() const;

private:
    enum class Phase : int {
        Hidden = 0,
        Entering,
        Visible,
        Exiting,
    };

    struct ActionButton {
        D2D1_RECT_F rect{};
        int action = 0;
        const wchar_t* label = nullptr;
    };

    static LRESULT CALLBACK wnd_proc_static(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool ensure_d2d_factories();
    bool ensure_dwrite_formats();
    bool ensure_render_surface(int pxW, int pxH);
    void release_render_surface();
    void release_thumbnail_bitmap();
    void rebuild_thumbnail_bitmap();

    void update_click_through(bool clickThrough);
    void compute_card_metrics(float& outIdleW, float& outIdleH,
                              float& outExpW, float& outExpH,
                              float& outStackPadX, float& outStackPadY) const;
    OsdCorner effective_corner() const;
    float size_scale() const;
    void compute_window_rect_px(int pxW, int pxH, float slideOffsetPx, POINT& outPt) const;

    void on_timer();
    void on_mouse_move_client(POINT pt);
    void on_lbutton_up_client(POINT pt);
    void start_exit();
    void finish_hide();

    void render_frame();
    void draw_compact_card(float w, float h, float padX, float padY,
                           float progress, bool showStack);
    void draw_dynamic_island(float w, float h, float padX, float padY,
                             float progress, bool showStack);
    void draw_edge_accent_strip(float w, float h, float padX, float padY,
                                float progress, bool showStack);
    void draw_thumbnail(const D2D1_RECT_F& rect, float radius);
    void draw_action_buttons(const D2D1_RECT_F& rowRect, bool compactLabels);
    void draw_stack_pill(float rightX, float topY, int count);

    int hit_test_button(POINT clientPt) const;
    RECT get_visible_card_screen_rect() const;

    static constexpr UINT_PTR kTimerTickId = 1;
    static constexpr UINT kTimerIntervalMs = 16;

    HINSTANCE hInstance_ = nullptr;
    HWND ownerMsgHwnd_ = nullptr;
    HWND hwnd_ = nullptr;
    bool classRegistered_ = false;
    bool visible_ = false;

    OsdActionCallback actionCb_ = nullptr;
    void* actionCtx_ = nullptr;

    // Current display state
    Config cfg_{};
    ui::RecentCapture currentCap_{};
    HMONITOR targetMonitor_ = nullptr;
    float dpiScale_ = 1.0f;
    int burstCount_ = 0;

    Phase phase_ = Phase::Hidden;
    DWORD lastTickMs_ = 0;
    float phaseElapsedMs_ = 0.0f;
    float remainingMs_ = 0.0f;
    float totalDurationMs_ = 3500.0f;
    float expandT_ = 0.0f; // 0 = idle, 1 = expanded
    float alpha_ = 0.0f;
    float slideT_ = 0.0f;  // 1 = off-edge offset, 0 = resting position

    bool hovered_ = false;
    bool clickThroughActive_ = true;
    int hoveredButtonIdx_ = -1;
    int pressedButtonIdx_ = -1;

    // Cached current geometry in window DIPs (including stack padding)
    float curCanvasW_ = 0.0f;
    float curCanvasH_ = 0.0f;
    float curCardX_ = 0.0f;
    float curCardY_ = 0.0f;
    float curCardW_ = 0.0f;
    float curCardH_ = 0.0f;
    int curPxW_ = 0;
    int curPxH_ = 0;

    ActionButton buttons_[3]{};
    int buttonCount_ = 0;

    // Thumbnail pixels (premultiplied 32bpp BGRA)
    std::vector<uint8_t> thumbPixels_;
    UINT thumbW_ = 0;
    UINT thumbH_ = 0;

    // Direct2D / DirectWrite / GDI resources
    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    ID2D1DCRenderTarget* renderTarget_ = nullptr;
    ID2D1Bitmap* thumbBitmap_ = nullptr;

    IDWriteTextFormat* fmtTitle_ = nullptr;
    IDWriteTextFormat* fmtBody_ = nullptr;
    IDWriteTextFormat* fmtMeta_ = nullptr;
    IDWriteTextFormat* fmtPill_ = nullptr;
    IDWriteTextFormat* fmtButton_ = nullptr;

    HDC memDc_ = nullptr;
    HBITMAP dibBitmap_ = nullptr;
    HBITMAP oldBitmap_ = nullptr;
    int surfaceW_ = 0;
    int surfaceH_ = 0;
};

} // namespace kacha
