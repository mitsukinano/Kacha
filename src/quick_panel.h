#pragma once

#include "config.h"
#include "ui_common.h"

#include <d2d1.h>
#include <dwrite.h>

#include <array>
#include <string>
#include <vector>

namespace kacha {

enum class QuickPanelAction {
    CaptureWindow,
    CaptureMonitor,
    CaptureRegion,
    OpenGallery,
    OpenSettings,
    OpenRecent,
};

using QuickPanelActionCallback = void (*)(void* ctx, QuickPanelAction action, const std::wstring& filePath);

class QuickPanel {
public:
    static constexpr size_t kMaxRecents = 5;

    QuickPanel() = default;
    ~QuickPanel();

    QuickPanel(const QuickPanel&) = delete;
    QuickPanel& operator=(const QuickPanel&) = delete;

    bool create(HINSTANCE hInstance);
    void destroy();

    void toggle_near_tray(POINT anchorPt, const Config& cfg, const std::vector<ui::RecentCapture>& recents);
    void show_near_tray(POINT anchorPt, const Config& cfg, const std::vector<ui::RecentCapture>& recents);
    void hide();
    void refresh(const Config& cfg, const std::vector<ui::RecentCapture>& recents);

    void set_action_callback(QuickPanelActionCallback cb, void* ctx);
    bool is_visible() const;

private:
    enum class HitTarget : int {
        None = -1,
        Settings = 0,
        ModeWindow,
        ModeMonitor,
        ModeRegion,
        Thumb0,
        Thumb1,
        Thumb2,
        Thumb3,
        Thumb4,
        LastFile,
        OpenGallery,
    };

    struct ThumbEntry {
        std::wstring path;
        ID2D1Bitmap* bitmap = nullptr;
        UINT width = 0;
        UINT height = 0;
        bool loadFailed = false;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(UINT msg, WPARAM wParam, LPARAM lParam);

    bool ensure_factories();
    bool ensure_render_target();
    void release_render_resources();
    void release_factories();
    void release_thumbnails();
    void update_thumbnails();

    void position_near_point(POINT anchorPt);
    HitTarget hit_test(float dipX, float dipY) const;
    void trigger_action(HitTarget target);
    void render();

    // Drawing helpers
    void draw_header(ID2D1SolidColorBrush* brush);
    void draw_capture_modes(ID2D1SolidColorBrush* brush);
    void draw_recents_strip(ID2D1SolidColorBrush* brush);
    void draw_last_file_bar(ID2D1SolidColorBrush* brush);
    void draw_primary_cta(ID2D1SolidColorBrush* brush);

    void draw_icon_gear(ID2D1SolidColorBrush* brush, float cx, float cy, float r);
    void draw_icon_window(ID2D1SolidColorBrush* brush, float cx, float cy, float s);
    void draw_icon_monitor(ID2D1SolidColorBrush* brush, float cx, float cy, float s);
    void draw_icon_crop(ID2D1SolidColorBrush* brush, float cx, float cy, float s);

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    bool visible_ = false;
    bool trackingLeave_ = false;
    float dpiScale_ = 1.0f;

    Config cfg_{};
    std::vector<ui::RecentCapture> recents_;
    HitTarget hoverTarget_ = HitTarget::None;
    HitTarget pressedTarget_ = HitTarget::None;

    QuickPanelActionCallback actionCb_ = nullptr;
    void* actionCtx_ = nullptr;

    ID2D1Factory* d2dFactory_ = nullptr;
    IDWriteFactory* dwFactory_ = nullptr;
    IDWriteTextFormat* tfTitle_ = nullptr;
    IDWriteTextFormat* tfPill_ = nullptr;
    IDWriteTextFormat* tfCardLabel_ = nullptr;
    IDWriteTextFormat* tfCardKey_ = nullptr;
    IDWriteTextFormat* tfEyebrow_ = nullptr;
    IDWriteTextFormat* tfCounter_ = nullptr;
    IDWriteTextFormat* tfFile_ = nullptr;
    IDWriteTextFormat* tfCta_ = nullptr;
    IDWriteTextFormat* tfBrand_ = nullptr;

    ID2D1HwndRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    ID2D1StrokeStyle* roundStroke_ = nullptr;

    std::array<ThumbEntry, kMaxRecents> thumbs_{};
};

} // namespace kacha
