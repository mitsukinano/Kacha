#pragma once

#include <windows.h>

#include <cstdint>
#include <vector>

struct ID2D1Factory;
struct ID2D1HwndRenderTarget;
struct ID2D1Bitmap;
struct ID2D1SolidColorBrush;
struct ID2D1StrokeStyle;
struct IDWriteFactory;
struct IDWriteTextFormat;

namespace kacha {

enum class RegionCropAction {
    Save,
    Copy,
    Cancel,
};

struct RegionCropResult {
    RegionCropAction action = RegionCropAction::Cancel;
    RECT virtualRect{};
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> bgra;
    UINT rowPitch = 0;
};

class RegionCropOverlay {
public:
    using Callback = void (*)(void* ctx, const RegionCropResult& result);

    RegionCropOverlay() = default;
    ~RegionCropOverlay();

    RegionCropOverlay(const RegionCropOverlay&) = delete;
    RegionCropOverlay& operator=(const RegionCropOverlay&) = delete;

    bool start(HINSTANCE hInstance, Callback cb, void* ctx);
    void cancel();
    bool is_active() const;
    void destroy();

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool register_window_class(HINSTANCE hInstance);
    bool capture_virtual_desktop();
    void collect_window_rects();
    void release_snapshot();

    bool ensure_d2d_resources();
    void release_d2d_resources();

    void render();
    void draw_loupe(const RECT& activeRect, bool hasActive);
    void clamp_rect_to_virtual(RECT& rc) const;
    RECT normalized_selection() const;
    bool has_valid_selection() const;
    bool find_hovered_window(POINT clientPt, RECT& outRect) const;
    bool sample_pixel_rgb(int clientX, int clientY, uint8_t& r, uint8_t& g, uint8_t& b) const;

    void finish(RegionCropAction action);
    void extract_cropped_bgra(const RECT& clientRect, RegionCropResult& out) const;

    HWND hwnd_ = nullptr;
    HINSTANCE hInstance_ = nullptr;
    bool classRegistered_ = false;
    bool active_ = false;

    Callback callback_ = nullptr;
    void* callbackCtx_ = nullptr;

    // Virtual desktop bounds in screen coordinates
    int virtualX_ = 0;
    int virtualY_ = 0;
    int virtualW_ = 0;
    int virtualH_ = 0;
    float uiScale_ = 1.0f;

    // Frozen 32bpp top-down DIB snapshot of the virtual desktop
    HDC snapshotDc_ = nullptr;
    HBITMAP snapshotBmp_ = nullptr;
    HGDIOBJ snapshotOldBmp_ = nullptr;
    uint8_t* snapshotBits_ = nullptr;
    UINT snapshotStride_ = 0;

    // Cached top-level window rects (in overlay client coords) in Z-order
    std::vector<RECT> windowRects_;

    // Direct2D / DirectWrite resources
    ID2D1Factory* d2dFactory_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    ID2D1Bitmap* snapshotD2dBmp_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    ID2D1StrokeStyle* dashedStroke_ = nullptr;
    IDWriteFactory* dwriteFactory_ = nullptr;
    IDWriteTextFormat* infoFormat_ = nullptr;
    IDWriteTextFormat* monoFormat_ = nullptr;

    // Interaction state (client coords)
    POINT cursorPt_{};
    bool hasCursor_ = false;
    bool hasHoverWindow_ = false;
    RECT hoverRect_{};

    bool pointerDown_ = false;
    bool dragging_ = false;
    POINT pressAnchor_{};
    RECT sel_{};
};

} // namespace kacha
