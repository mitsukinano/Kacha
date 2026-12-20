#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "region_crop.h"

#include "ui_common.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#ifndef DWMWA_EXTENDED_FRAME_BOUNDS
#define DWMWA_EXTENDED_FRAME_BOUNDS 9
#endif

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

namespace kacha {

namespace {

constexpr wchar_t kRegionCropClassName[] = L"KachaRegionCropOverlayClass";

constexpr D2D1_COLOR_F kScrimColor     = ui::hex_to_d2d(0x000000, 0.56f);
constexpr D2D1_COLOR_F kCrosshairColor = ui::hex_to_d2d(0xFFFFFF, 0.72f);
constexpr D2D1_COLOR_F kThirdsColor    = ui::hex_to_d2d(0xFFFFFF, 0.25f);
constexpr D2D1_COLOR_F kSnapBorder     = ui::hex_to_d2d(0x7DD3FC, 0.95f);
constexpr D2D1_COLOR_F kSelectBorder   = ui::hex_to_d2d(0xFFFFFF, 1.0f);
constexpr D2D1_COLOR_F kInfoBg         = ui::hex_to_d2d(0x121214, 0.92f);
constexpr D2D1_COLOR_F kInfoBorder     = ui::hex_to_d2d(0x303036, 1.0f);

constexpr int kMinSelectionPx = 2;
constexpr int kDragThresholdPx = 4;
constexpr int kLoupeGrid = 15; // odd so center pixel is exact

inline D2D1_RECT_F to_d2d_rect(const RECT& r) {
    return D2D1::RectF(
        static_cast<float>(r.left),
        static_cast<float>(r.top),
        static_cast<float>(r.right),
        static_cast<float>(r.bottom));
}

inline float get_monitor_scale_at_point(POINT pt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    if (!mon) return 1.0f;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        HDC dc = CreateICW(mi.szDevice, nullptr, nullptr, nullptr);
        if (dc) {
            int dpiX = GetDeviceCaps(dc, LOGPIXELSX);
            DeleteDC(dc);
            if (dpiX > 0) return static_cast<float>(dpiX) / 96.0f;
        }
    }
    UINT sysDpi = GetDpiForSystem();
    return sysDpi > 0 ? static_cast<float>(sysDpi) / 96.0f : 1.0f;
}

struct EnumWinCtx {
    int virtualX = 0;
    int virtualY = 0;
    int virtualW = 0;
    int virtualH = 0;
    DWORD selfPid = 0;
    std::vector<RECT>* out = nullptr;
};

BOOL CALLBACK enum_windows_for_snap(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumWinCtx*>(lParam);
    if (!ctx || !ctx->out) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->selfPid) return TRUE;

    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        return TRUE;
    }

    const LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_TRANSPARENT) return TRUE;

    RECT r{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        if (!GetWindowRect(hwnd, &r)) return TRUE;
    }

    const int w = r.right - r.left;
    const int h = r.bottom - r.top;
    if (w < 8 || h < 8) return TRUE;

    RECT client{};
    client.left   = std::clamp<LONG>(r.left - ctx->virtualX, 0, ctx->virtualW);
    client.top    = std::clamp<LONG>(r.top - ctx->virtualY, 0, ctx->virtualH);
    client.right  = std::clamp<LONG>(r.right - ctx->virtualX, 0, ctx->virtualW);
    client.bottom = std::clamp<LONG>(r.bottom - ctx->virtualY, 0, ctx->virtualH);
    if (client.right - client.left < 8 || client.bottom - client.top < 8) return TRUE;

    ctx->out->push_back(client);
    return TRUE;
}

} // namespace

RegionCropOverlay::~RegionCropOverlay() {
    destroy();
}

bool RegionCropOverlay::register_window_class(HINSTANCE hInstance) {
    if (classRegistered_) return true;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &RegionCropOverlay::wnd_proc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kRegionCropClassName;

    ATOM atom = RegisterClassExW(&wc);
    if (atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    classRegistered_ = true;
    return true;
}

bool RegionCropOverlay::capture_virtual_desktop() {
    release_snapshot();

    virtualX_ = GetSystemMetrics(SM_XVIRTUALSCREEN);
    virtualY_ = GetSystemMetrics(SM_YVIRTUALSCREEN);
    virtualW_ = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    virtualH_ = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (virtualW_ <= 0 || virtualH_ <= 0) {
        return false;
    }

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;

    snapshotDc_ = CreateCompatibleDC(screenDc);
    if (!snapshotDc_) {
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = virtualW_;
    bi.bmiHeader.biHeight = -virtualH_; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    snapshotBmp_ = CreateDIBSection(screenDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!snapshotBmp_ || !bits) {
        if (snapshotBmp_) {
            DeleteObject(snapshotBmp_);
            snapshotBmp_ = nullptr;
        }
        DeleteDC(snapshotDc_);
        snapshotDc_ = nullptr;
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    snapshotBits_ = static_cast<uint8_t*>(bits);
    snapshotStride_ = static_cast<UINT>(virtualW_) * 4u;
    snapshotOldBmp_ = SelectObject(snapshotDc_, snapshotBmp_);

    const BOOL ok = BitBlt(
        snapshotDc_, 0, 0, virtualW_, virtualH_,
        screenDc, virtualX_, virtualY_, SRCCOPY | CAPTUREBLT);
    ReleaseDC(nullptr, screenDc);

    if (!ok) {
        release_snapshot();
        return false;
    }

    // Force opaque alpha for Direct2D bitmap upload.
    const size_t pxCount = static_cast<size_t>(virtualW_) * static_cast<size_t>(virtualH_);
    auto* px = reinterpret_cast<uint32_t*>(snapshotBits_);
    for (size_t i = 0; i < pxCount; ++i) {
        px[i] |= 0xFF000000u;
    }
    return true;
}

void RegionCropOverlay::collect_window_rects() {
    windowRects_.clear();
    EnumWinCtx ctx{};
    ctx.virtualX = virtualX_;
    ctx.virtualY = virtualY_;
    ctx.virtualW = virtualW_;
    ctx.virtualH = virtualH_;
    ctx.selfPid = GetCurrentProcessId();
    ctx.out = &windowRects_;
    EnumWindows(&enum_windows_for_snap, reinterpret_cast<LPARAM>(&ctx));
}

void RegionCropOverlay::release_snapshot() {
    ui::safe_release(snapshotD2dBmp_);
    if (snapshotDc_) {
        if (snapshotOldBmp_) {
            SelectObject(snapshotDc_, snapshotOldBmp_);
            snapshotOldBmp_ = nullptr;
        }
        DeleteDC(snapshotDc_);
        snapshotDc_ = nullptr;
    }
    if (snapshotBmp_) {
        DeleteObject(snapshotBmp_);
        snapshotBmp_ = nullptr;
    }
    snapshotBits_ = nullptr;
    snapshotStride_ = 0;
}

bool RegionCropOverlay::ensure_d2d_resources() {
    if (!d2dFactory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2dFactory_))) {
            return false;
        }
    }
    if (!dwriteFactory_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(&dwriteFactory_)))) {
            return false;
        }
    }
    if (!dashedStroke_) {
        const float dashes[2] = { 4.0f, 3.0f };
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
            D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
        d2dFactory_->CreateStrokeStyle(props, dashes, 2, &dashedStroke_);
    }
    if (!infoFormat_) {
        dwriteFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            11.5f * uiScale_, L"", &infoFormat_);
        if (infoFormat_) {
            infoFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            infoFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    if (!monoFormat_) {
        dwriteFactory_->CreateTextFormat(
            L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            11.0f * uiScale_, L"", &monoFormat_);
        if (monoFormat_) {
            monoFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            monoFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }

    if (!rt_ && hwnd_) {
        D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
        rtp.dpiX = 96.0f;
        rtp.dpiY = 96.0f; // Exact 1:1 physical pixel coords
        D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = D2D1::HwndRenderTargetProperties(
            hwnd_,
            D2D1::SizeU(static_cast<UINT32>(virtualW_), static_cast<UINT32>(virtualH_)));
        if (FAILED(d2dFactory_->CreateHwndRenderTarget(rtp, hrtp, &rt_))) {
            return false;
        }
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    }

    if (rt_ && !brush_) {
        rt_->CreateSolidColorBrush(ui::kTextPrimary, &brush_);
    }

    if (rt_ && !snapshotD2dBmp_ && snapshotBits_) {
        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        rt_->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(virtualW_), static_cast<UINT32>(virtualH_)),
            snapshotBits_, snapshotStride_, bp, &snapshotD2dBmp_);
    }

    return rt_ != nullptr && brush_ != nullptr && snapshotD2dBmp_ != nullptr;
}

void RegionCropOverlay::release_d2d_resources() {
    ui::safe_release(snapshotD2dBmp_);
    ui::safe_release(brush_);
    ui::safe_release(rt_);
    ui::safe_release(dashedStroke_);
    ui::safe_release(monoFormat_);
    ui::safe_release(infoFormat_);
    ui::safe_release(dwriteFactory_);
    ui::safe_release(d2dFactory_);
}

bool RegionCropOverlay::start(HINSTANCE hInstance, Callback cb, void* ctx) {
    if (active_) return false;
    hInstance_ = hInstance;
    callback_ = cb;
    callbackCtx_ = ctx;

    if (!register_window_class(hInstance_)) return false;
    if (!capture_virtual_desktop()) return false;
    collect_window_rects();

    POINT cur{};
    GetCursorPos(&cur);
    uiScale_ = get_monitor_scale_at_point(cur);
    cursorPt_.x = cur.x - virtualX_;
    cursorPt_.y = cur.y - virtualY_;
    hasCursor_ = true;
    hasHoverWindow_ = find_hovered_window(cursorPt_, hoverRect_);
    pointerDown_ = false;
    dragging_ = false;
    sel_ = {};

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kRegionCropClassName,
        L"Kacha Region Capture",
        WS_POPUP,
        virtualX_, virtualY_, virtualW_, virtualH_,
        nullptr, nullptr, hInstance_, this);
    if (!hwnd) {
        release_snapshot();
        return false;
    }

    active_ = true;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    SetCapture(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

void RegionCropOverlay::cancel() {
    if (!active_) return;
    finish(RegionCropAction::Cancel);
}

bool RegionCropOverlay::is_active() const {
    return active_;
}

void RegionCropOverlay::destroy() {
    if (hwnd_ && IsWindow(hwnd_)) {
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    active_ = false;
    pointerDown_ = false;
    dragging_ = false;
    windowRects_.clear();
    release_d2d_resources();
    release_snapshot();
}

void RegionCropOverlay::clamp_rect_to_virtual(RECT& rc) const {
    rc.left   = std::clamp<LONG>(rc.left, 0, virtualW_);
    rc.top    = std::clamp<LONG>(rc.top, 0, virtualH_);
    rc.right  = std::clamp<LONG>(rc.right, 0, virtualW_);
    rc.bottom = std::clamp<LONG>(rc.bottom, 0, virtualH_);
}

RECT RegionCropOverlay::normalized_selection() const {
    RECT r{};
    r.left   = (std::min)(sel_.left, sel_.right);
    r.top    = (std::min)(sel_.top, sel_.bottom);
    r.right  = (std::max)(sel_.left, sel_.right);
    r.bottom = (std::max)(sel_.top, sel_.bottom);
    clamp_rect_to_virtual(r);
    return r;
}

bool RegionCropOverlay::has_valid_selection() const {
    const RECT r = normalized_selection();
    return (r.right - r.left) >= kMinSelectionPx && (r.bottom - r.top) >= kMinSelectionPx;
}

bool RegionCropOverlay::find_hovered_window(POINT clientPt, RECT& outRect) const {
    for (const auto& r : windowRects_) {
        if (clientPt.x >= r.left && clientPt.x < r.right &&
            clientPt.y >= r.top && clientPt.y < r.bottom) {
            outRect = r;
            return true;
        }
    }
    return false;
}

bool RegionCropOverlay::sample_pixel_rgb(int clientX, int clientY, uint8_t& r, uint8_t& g, uint8_t& b) const {
    if (!snapshotBits_ || clientX < 0 || clientY < 0 || clientX >= virtualW_ || clientY >= virtualH_) {
        r = g = b = 0;
        return false;
    }
    const uint8_t* p = snapshotBits_ + static_cast<size_t>(clientY) * snapshotStride_ + static_cast<size_t>(clientX) * 4u;
    b = p[0];
    g = p[1];
    r = p[2];
    return true;
}

void RegionCropOverlay::draw_loupe(const RECT& activeRect, bool hasActive) {
    if (!hasCursor_ || !brush_ || !monoFormat_) return;

    const float cellPx = std::round(8.0f * uiScale_);
    const float loupeSize = cellPx * static_cast<float>(kLoupeGrid);
    const float infoH = std::round(42.0f * uiScale_);
    const float pad = std::round(18.0f * uiScale_);

    // Flip loupe left/up if near right/bottom edge of virtual screen
    float lx = static_cast<float>(cursorPt_.x) + pad;
    float ly = static_cast<float>(cursorPt_.y) + pad;
    if (lx + loupeSize + 8.0f > static_cast<float>(virtualW_)) {
        lx = static_cast<float>(cursorPt_.x) - pad - loupeSize;
    }
    if (ly + loupeSize + infoH + 8.0f > static_cast<float>(virtualH_)) {
        ly = static_cast<float>(cursorPt_.y) - pad - loupeSize - infoH;
    }
    lx = (std::max)(4.0f, lx);
    ly = (std::max)(4.0f, ly);

    const D2D1_RECT_F loupeRc = D2D1::RectF(lx, ly, lx + loupeSize, ly + loupeSize);
    const D2D1_RECT_F infoRc = D2D1::RectF(lx, ly + loupeSize, lx + loupeSize, ly + loupeSize + infoH);

    // Draw zoomed pixel grid
    const int half = kLoupeGrid / 2;
    for (int dy = -half; dy <= half; ++dy) {
        for (int dx = -half; dx <= half; ++dx) {
            uint8_t r = 0, g = 0, b = 0;
            sample_pixel_rgb(cursorPt_.x + dx, cursorPt_.y + dy, r, g, b);
            brush_->SetColor(D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f));
            const float px = lx + static_cast<float>(dx + half) * cellPx;
            const float py = ly + static_cast<float>(dy + half) * cellPx;
            rt_->FillRectangle(D2D1::RectF(px, py, px + cellPx, py + cellPx), brush_);
        }
    }

    // Center pixel crosshair highlight
    const float cx = lx + static_cast<float>(half) * cellPx;
    const float cy = ly + static_cast<float>(half) * cellPx;
    brush_->SetColor(ui::hex_to_d2d(0x7DD3FC, 0.95f));
    rt_->DrawRectangle(D2D1::RectF(cx, cy, cx + cellPx, cy + cellPx), brush_, 1.5f);

    // Subtle loupe frame
    brush_->SetColor(kInfoBorder);
    rt_->DrawRectangle(loupeRc, brush_, 1.5f);

    // Info panel directly under loupe: X,Y / WxH / #HEX swatch
    brush_->SetColor(kInfoBg);
    rt_->FillRectangle(infoRc, brush_);
    brush_->SetColor(kInfoBorder);
    rt_->DrawRectangle(infoRc, brush_, 1.0f);

    uint8_t cr = 0, cg = 0, cb = 0;
    sample_pixel_rgb(cursorPt_.x, cursorPt_.y, cr, cg, cb);

    const int dispX = cursorPt_.x + virtualX_;
    const int dispY = cursorPt_.y + virtualY_;
    const int aw = hasActive ? (activeRect.right - activeRect.left) : 0;
    const int ah = hasActive ? (activeRect.bottom - activeRect.top) : 0;

    wchar_t line1[64]{};
    wchar_t line2[64]{};
    if (hasActive && aw > 0 && ah > 0) {
        swprintf(line1, 64, L"%d×%d  (%d,%d)", aw, ah, dispX, dispY);
    } else {
        swprintf(line1, 64, L"X:%d  Y:%d", dispX, dispY);
    }
    swprintf(line2, 64, L"#%02X%02X%02X", cr, cg, cb);

    const float padIn = std::round(6.0f * uiScale_);
    brush_->SetColor(ui::kTextPrimary);
    rt_->DrawTextW(line1, static_cast<UINT32>(wcslen(line1)), monoFormat_,
                   D2D1::RectF(infoRc.left + padIn, infoRc.top + 2.0f, infoRc.right - padIn, infoRc.top + infoH * 0.52f), brush_);

    // Tiny live color swatch next to #HEX
    const float sw = std::round(10.0f * uiScale_);
    const float sy = infoRc.top + infoH * 0.75f - sw * 0.5f;
    brush_->SetColor(D2D1::ColorF(cr / 255.0f, cg / 255.0f, cb / 255.0f, 1.0f));
    rt_->FillRectangle(D2D1::RectF(infoRc.left + padIn, sy, infoRc.left + padIn + sw, sy + sw), brush_);
    brush_->SetColor(ui::kBorderDefault);
    rt_->DrawRectangle(D2D1::RectF(infoRc.left + padIn, sy, infoRc.left + padIn + sw, sy + sw), brush_, 1.0f);

    brush_->SetColor(ui::kTextSecondary);
    rt_->DrawTextW(line2, static_cast<UINT32>(wcslen(line2)), monoFormat_,
                   D2D1::RectF(infoRc.left + padIn + sw + 6.0f, infoRc.top + infoH * 0.48f, infoRc.right - padIn, infoRc.bottom - 2.0f), brush_);
}

void RegionCropOverlay::render() {
    if (!ensure_d2d_resources()) return;

    rt_->BeginDraw();

    // 1. Frozen desktop snapshot
    const D2D1_RECT_F fullRc = D2D1::RectF(0.0f, 0.0f, static_cast<float>(virtualW_), static_cast<float>(virtualH_));
    rt_->DrawBitmap(snapshotD2dBmp_, fullRc);

    // 2. Determine active rect (free-drag selection or hovered window snap)
    const bool hasDragSel = dragging_ && has_valid_selection();
    const bool hasActive = hasDragSel || (!dragging_ && hasHoverWindow_);
    const RECT activeRect = hasDragSel ? normalized_selection() : hoverRect_;

    // 3. Dimmed scrim outside active rect (4 strips so inside stays razor sharp)
    brush_->SetColor(kScrimColor);
    if (hasActive) {
        const float l = static_cast<float>(activeRect.left);
        const float t = static_cast<float>(activeRect.top);
        const float r = static_cast<float>(activeRect.right);
        const float b = static_cast<float>(activeRect.bottom);
        const float vw = static_cast<float>(virtualW_);
        const float vh = static_cast<float>(virtualH_);

        if (t > 0.0f)  rt_->FillRectangle(D2D1::RectF(0.0f, 0.0f, vw, t), brush_);
        if (b < vh)    rt_->FillRectangle(D2D1::RectF(0.0f, b, vw, vh), brush_);
        if (l > 0.0f)  rt_->FillRectangle(D2D1::RectF(0.0f, t, l, b), brush_);
        if (r < vw)    rt_->FillRectangle(D2D1::RectF(r, t, vw, b), brush_);

        // 4. Rule-of-thirds guides inside free-drag selection
        if (hasDragSel) {
            const float w = r - l;
            const float h = b - t;
            if (w > 60.0f && h > 60.0f) {
                brush_->SetColor(kThirdsColor);
                rt_->DrawLine(D2D1::Point2F(l + w / 3.0f, t), D2D1::Point2F(l + w / 3.0f, b), brush_, 1.0f);
                rt_->DrawLine(D2D1::Point2F(l + 2.0f * w / 3.0f, t), D2D1::Point2F(l + 2.0f * w / 3.0f, b), brush_, 1.0f);
                rt_->DrawLine(D2D1::Point2F(l, t + h / 3.0f), D2D1::Point2F(r, t + h / 3.0f), brush_, 1.0f);
                rt_->DrawLine(D2D1::Point2F(l, t + 2.0f * h / 3.0f), D2D1::Point2F(r, t + 2.0f * h / 3.0f), brush_, 1.0f);
            }
        }

        // 5. Crisp ShareX border (cyan dashed/solid for window snap, crisp white for free drag)
        brush_->SetColor(hasDragSel ? kSelectBorder : kSnapBorder);
        rt_->DrawRectangle(to_d2d_rect(activeRect), brush_, hasDragSel ? 1.5f : 2.0f);
    } else {
        rt_->FillRectangle(fullRc, brush_);
    }

    // 6. Full-screen ShareX crosshair lines through cursor
    if (hasCursor_) {
        const float cx = static_cast<float>(cursorPt_.x) + 0.5f;
        const float cy = static_cast<float>(cursorPt_.y) + 0.5f;
        brush_->SetColor(kCrosshairColor);
        rt_->DrawLine(D2D1::Point2F(0.0f, cy), D2D1::Point2F(static_cast<float>(virtualW_), cy), brush_, 1.0f, dashedStroke_);
        rt_->DrawLine(D2D1::Point2F(cx, 0.0f), D2D1::Point2F(cx, static_cast<float>(virtualH_)), brush_, 1.0f, dashedStroke_);
    }

    // 7. Pixel magnifier loupe + coordinates + hex color readout
    draw_loupe(activeRect, hasActive);

    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        release_d2d_resources();
    }
}

void RegionCropOverlay::extract_cropped_bgra(const RECT& clientRect, RegionCropResult& out) const {
    out.virtualRect = RECT{
        clientRect.left + virtualX_,
        clientRect.top + virtualY_,
        clientRect.right + virtualX_,
        clientRect.bottom + virtualY_,
    };
    const int w = clientRect.right - clientRect.left;
    const int h = clientRect.bottom - clientRect.top;
    if (!snapshotBits_ || w <= 0 || h <= 0) {
        out.width = 0;
        out.height = 0;
        out.rowPitch = 0;
        out.bgra.clear();
        return;
    }

    out.width = static_cast<UINT>(w);
    out.height = static_cast<UINT>(h);
    out.rowPitch = out.width * 4u;
    out.bgra.resize(static_cast<size_t>(out.rowPitch) * static_cast<size_t>(out.height));

    for (int y = 0; y < h; ++y) {
        const uint8_t* srcRow = snapshotBits_ +
                                static_cast<size_t>(clientRect.top + y) * snapshotStride_ +
                                static_cast<size_t>(clientRect.left) * 4u;
        uint8_t* dstRow = out.bgra.data() + static_cast<size_t>(y) * out.rowPitch;
        std::memcpy(dstRow, srcRow, out.rowPitch);
    }
}

void RegionCropOverlay::finish(RegionCropAction action) {
    RegionCropResult result{};
    result.action = action;

    if (action == RegionCropAction::Save || action == RegionCropAction::Copy) {
        RECT r = normalized_selection();
        if ((r.right - r.left) >= kMinSelectionPx && (r.bottom - r.top) >= kMinSelectionPx) {
            extract_cropped_bgra(r, result);
        } else {
            result.action = RegionCropAction::Cancel;
        }
    }

    Callback cb = callback_;
    void* ctx = callbackCtx_;
    destroy();

    if (cb) {
        cb(ctx, result);
    }
}

LRESULT CALLBACK RegionCropOverlay::wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    RegionCropOverlay* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<RegionCropOverlay*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    self = reinterpret_cast<RegionCropOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return self->handle_message(hwnd, msg, wParam, lParam);
}

LRESULT RegionCropOverlay::handle_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        render();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return TRUE;

    case WM_MOUSEMOVE: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        cursorPt_ = pt;
        hasCursor_ = true;

        if (pointerDown_) {
            const int dx = std::abs(pt.x - pressAnchor_.x);
            const int dy = std::abs(pt.y - pressAnchor_.y);
            if (!dragging_ && (dx >= kDragThresholdPx || dy >= kDragThresholdPx)) {
                dragging_ = true;
            }
            if (dragging_) {
                sel_.left = pressAnchor_.x;
                sel_.top = pressAnchor_.y;
                sel_.right = pt.x;
                sel_.bottom = pt.y;
            }
        } else {
            hasHoverWindow_ = find_hovered_window(pt, hoverRect_);
        }

        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        cursorPt_ = pt;
        hasCursor_ = true;
        pointerDown_ = true;
        dragging_ = false;
        pressAnchor_ = pt;
        sel_ = RECT{ pt.x, pt.y, pt.x, pt.y };
        SetCapture(hwnd);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        const bool wasDown = pointerDown_;
        const bool wasDragging = dragging_;
        pointerDown_ = false;
        dragging_ = false;

        if (!wasDown) return 0;

        if (wasDragging && has_valid_selection()) {
            // Instant capture of dragged region on mouse release.
            finish(RegionCropAction::Save);
            return 0;
        }

        if (hasHoverWindow_) {
            // Quick click captures the snapped window immediately.
            sel_ = hoverRect_;
            finish(RegionCropAction::Save);
            return 0;
        }

        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_RBUTTONUP:
        finish(RegionCropAction::Cancel);
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            finish(RegionCropAction::Cancel);
            return 0;
        }
        return 0;

    case WM_NCDESTROY:
        hwnd_ = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace kacha
