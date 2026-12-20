#include "osd.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace kacha {
namespace {

constexpr wchar_t kOsdClassName[] = L"KachaOsdPopupWindow";

constexpr float kEnterDurationMs = 180.0f;
constexpr float kExitDurationMs  = 160.0f;
constexpr float kExpandDurationMs = 120.0f;
constexpr float kSlideDistanceDip = 18.0f;
constexpr float kScreenMarginDip  = 16.0f;

float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

float ease_out_cubic(float t) {
    t = clamp01(t);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

float ease_in_cubic(float t) {
    t = clamp01(t);
    return t * t * t;
}

std::wstring format_resolution(UINT w, UINT h) {
    if (w == 0 || h == 0) return L"";
    wchar_t buf[64]{};
    swprintf(buf, 64, L"%ux%u", w, h);
    return std::wstring(buf);
}

std::wstring format_extension_upper(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= path.size()) {
        return L"PNG";
    }
    std::wstring ext = path.substr(dot + 1);
    if (ext.size() > 5) return L"PNG";
    for (wchar_t& ch : ext) {
        if (ch >= L'a' && ch <= L'z') {
            ch = static_cast<wchar_t>(ch - L'a' + L'A');
        }
    }
    return ext;
}

bool create_text_format(IDWriteFactory* factory,
                        const wchar_t* family,
                        DWRITE_FONT_WEIGHT weight,
                        float sizeDip,
                        DWRITE_TEXT_ALIGNMENT align,
                        DWRITE_PARAGRAPH_ALIGNMENT palign,
                        IDWriteTextFormat** out) {
    if (!factory || !out) return false;
    *out = nullptr;
    HRESULT hr = factory->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        sizeDip,
        L"en-US",
        out);
    if (FAILED(hr) || !*out) return false;
    (*out)->SetTextAlignment(align);
    (*out)->SetParagraphAlignment(palign);
    (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    IDWriteInlineObject* ellipsis = nullptr;
    if (SUCCEEDED(factory->CreateEllipsisTrimmingSign(*out, &ellipsis)) && ellipsis) {
        (*out)->SetTrimming(&trimming, ellipsis);
        ui::safe_release(ellipsis);
    }
    return true;
}

HMONITOR monitor_for_osd(HWND ownerHwnd) {
    HWND fg = GetForegroundWindow();
    if (fg && IsWindow(fg)) {
        HMONITOR m = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        if (m) return m;
    }
    if (ownerHwnd && IsWindow(ownerHwnd)) {
        HMONITOR m = MonitorFromWindow(ownerHwnd, MONITOR_DEFAULTTONEAREST);
        if (m) return m;
    }
    POINT pt{ 0, 0 };
    return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
}

UINT get_monitor_dpi_scale_dpi(HMONITOR monitor) {
    // Fallback using system DPI if monitor-specific query isn't directly available
    // via dynamic shcore lookup.
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    HMODULE shcore = GetModuleHandleW(L"shcore.dll");
    if (!shcore) {
        shcore = LoadLibraryW(L"shcore.dll");
    }
    if (shcore && monitor) {
        auto fn = reinterpret_cast<GetDpiForMonitorFn>(
            reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
        if (fn) {
            UINT dpiX = 96;
            UINT dpiY = 96;
            if (SUCCEEDED(fn(monitor, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY)) && dpiX > 0) {
                return dpiX;
            }
        }
    }
    UINT sysDpi = GetDpiForSystem();
    return sysDpi > 0 ? sysDpi : 96u;
}

} // namespace

OsdPopup::~OsdPopup() {
    destroy();
}

bool OsdPopup::create(HINSTANCE hInstance, HWND ownerMsgHwnd) {
    if (hwnd_ && IsWindow(hwnd_)) return true;

    hInstance_ = hInstance ? hInstance : GetModuleHandleW(nullptr);
    ownerMsgHwnd_ = ownerMsgHwnd;

    if (!classRegistered_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = 0;
        wc.lpfnWndProc = &OsdPopup::wnd_proc_static;
        wc.hInstance = hInstance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kOsdClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
        classRegistered_ = true;
    }

    const DWORD exStyle = WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED |
                          WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT;
    const DWORD style = WS_POPUP;

    HWND created = CreateWindowExW(
        exStyle,
        kOsdClassName,
        L"",
        style,
        0, 0, 1, 1,
        nullptr,
        nullptr,
        hInstance_,
        this);
    if (!created) {
        return false;
    }

    hwnd_ = created;
    clickThroughActive_ = true;

    if (!ensure_d2d_factories() || !ensure_dwrite_formats()) {
        destroy();
        return false;
    }

    return true;
}

void OsdPopup::destroy() {
    if (hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, kTimerTickId);
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    visible_ = false;
    phase_ = Phase::Hidden;

    release_thumbnail_bitmap();
    release_render_surface();

    ui::safe_release(fmtButton_);
    ui::safe_release(fmtPill_);
    ui::safe_release(fmtMeta_);
    ui::safe_release(fmtBody_);
    ui::safe_release(fmtTitle_);
    ui::safe_release(dwriteFactory_);
    ui::safe_release(d2dFactory_);

    thumbPixels_.clear();
    thumbW_ = 0;
    thumbH_ = 0;
    buttonCount_ = 0;

    if (classRegistered_ && hInstance_) {
        UnregisterClassW(kOsdClassName, hInstance_);
        classRegistered_ = false;
    }
}

void OsdPopup::set_action_callback(OsdActionCallback cb, void* ctx) {
    actionCb_ = cb;
    actionCtx_ = ctx;
}

bool OsdPopup::is_visible() const {
    return visible_ && phase_ != Phase::Hidden;
}

void OsdPopup::show_capture(const ui::RecentCapture& cap, const Config& cfg) {
    if (!hwnd_ || !IsWindow(hwnd_)) return;

    const bool wasActive = (phase_ == Phase::Entering || phase_ == Phase::Visible);
    const bool burstMerge = wasActive && cfg.osdBurstStack;

    cfg_ = cfg;
    currentCap_ = cap;
    totalDurationMs_ = static_cast<float>((std::max)(1000, (std::min)(10000, cfg_.osdDurationMs)));
    remainingMs_ = totalDurationMs_;

    if (burstMerge) {
        burstCount_ = (std::min)(999, burstCount_ + 1);
    } else {
        burstCount_ = 1;
        hovered_ = false;
        hoveredButtonIdx_ = -1;
        pressedButtonIdx_ = -1;
        expandT_ = 0.0f;
        targetMonitor_ = monitor_for_osd(ownerMsgHwnd_);
        dpiScale_ = static_cast<float>(get_monitor_dpi_scale_dpi(targetMonitor_)) / 96.0f;
        if (dpiScale_ < 1.0f) dpiScale_ = 1.0f;
    }

    // Load thumbnail pixels via WIC (small size scaled to 2x max display width).
    const UINT maxThumbW = static_cast<UINT>(ui::dip_to_px(128.0f * size_scale(), dpiScale_));
    const UINT maxThumbH = static_cast<UINT>(ui::dip_to_px(72.0f * size_scale(), dpiScale_));
    ui::load_wic_bgra_thumbnail(
        cap.filePath,
        (std::max)(96u, maxThumbW),
        (std::max)(54u, maxThumbH),
        thumbPixels_,
        thumbW_,
        thumbH_);
    release_thumbnail_bitmap();

    // Reset click-through according to settings.
    if (!hovered_) {
        update_click_through(cfg_.osdClickThroughIdle);
    }

    lastTickMs_ = GetTickCount();
    phaseElapsedMs_ = 0.0f;

    if (!burstMerge) {
        if (cfg_.osdAnimate) {
            phase_ = Phase::Entering;
            alpha_ = 0.0f;
            slideT_ = 1.0f;
        } else {
            phase_ = Phase::Visible;
            alpha_ = 1.0f;
            slideT_ = 0.0f;
        }
    } else {
        // Keep visible and fully opaque when collapsing into burst stack.
        phase_ = Phase::Visible;
        alpha_ = 1.0f;
        slideT_ = 0.0f;
    }

    visible_ = true;
    render_frame();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetTimer(hwnd_, kTimerTickId, kTimerIntervalMs, nullptr);
}

void OsdPopup::hide() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    if (phase_ == Phase::Hidden) return;
    finish_hide();
}

LRESULT CALLBACK OsdPopup::wnd_proc_static(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OsdPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<OsdPopup*>(cs->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    self = reinterpret_cast<OsdPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return self->wnd_proc(hwnd, msg, wParam, lParam);
}

LRESULT OsdPopup::wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_TIMER:
            if (wParam == kTimerTickId) {
                on_timer();
                return 0;
            }
            break;

        case WM_MOUSEMOVE: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            on_mouse_move_client(pt);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            pressedButtonIdx_ = hit_test_button(pt);
            render_frame();
            return 0;
        }

        case WM_LBUTTONUP: {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            on_lbutton_up_client(pt);
            return 0;
        }

        case WM_DPICHANGED: {
            UINT newDpi = HIWORD(wParam);
            if (newDpi > 0) {
                dpiScale_ = static_cast<float>(newDpi) / 96.0f;
                release_render_surface();
                if (visible_) render_frame();
            }
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd, kTimerTickId);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool OsdPopup::ensure_d2d_factories() {
    if (!d2dFactory_) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            &d2dFactory_);
        if (FAILED(hr) || !d2dFactory_) return false;
    }
    if (!dwriteFactory_) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwriteFactory_));
        if (FAILED(hr) || !dwriteFactory_) return false;
    }
    return true;
}

bool OsdPopup::ensure_dwrite_formats() {
    if (!dwriteFactory_) return false;
    if (!fmtTitle_) {
        if (!create_text_format(dwriteFactory_, L"Segoe UI",
                                DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.0f,
                                DWRITE_TEXT_ALIGNMENT_LEADING,
                                DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                &fmtTitle_)) {
            return false;
        }
    }
    if (!fmtBody_) {
        if (!create_text_format(dwriteFactory_, L"Segoe UI",
                                DWRITE_FONT_WEIGHT_NORMAL, 10.5f,
                                DWRITE_TEXT_ALIGNMENT_LEADING,
                                DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                &fmtBody_)) {
            return false;
        }
    }
    if (!fmtMeta_) {
        if (!create_text_format(dwriteFactory_, L"Segoe UI",
                                DWRITE_FONT_WEIGHT_NORMAL, 9.5f,
                                DWRITE_TEXT_ALIGNMENT_LEADING,
                                DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                &fmtMeta_)) {
            return false;
        }
    }
    if (!fmtPill_) {
        if (!create_text_format(dwriteFactory_, L"Segoe UI",
                                DWRITE_FONT_WEIGHT_SEMI_BOLD, 9.0f,
                                DWRITE_TEXT_ALIGNMENT_CENTER,
                                DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                &fmtPill_)) {
            return false;
        }
    }
    if (!fmtButton_) {
        if (!create_text_format(dwriteFactory_, L"Segoe UI",
                                DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f,
                                DWRITE_TEXT_ALIGNMENT_CENTER,
                                DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                                &fmtButton_)) {
            return false;
        }
    }
    return true;
}

bool OsdPopup::ensure_render_surface(int pxW, int pxH) {
    if (pxW <= 0 || pxH <= 0) return false;

    if (!renderTarget_) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        HRESULT hr = d2dFactory_->CreateDCRenderTarget(&props, &renderTarget_);
        if (FAILED(hr) || !renderTarget_) return false;
        renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        renderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }

    if (surfaceW_ == pxW && surfaceH_ == pxH && memDc_ && dibBitmap_) {
        return true;
    }

    // Recreate DIB section at new size.
    if (memDc_ && oldBitmap_) {
        SelectObject(memDc_, oldBitmap_);
        oldBitmap_ = nullptr;
    }
    if (dibBitmap_) {
        DeleteObject(dibBitmap_);
        dibBitmap_ = nullptr;
    }
    if (!memDc_) {
        HDC screenDc = GetDC(nullptr);
        memDc_ = CreateCompatibleDC(screenDc);
        ReleaseDC(nullptr, screenDc);
        if (!memDc_) return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pxW;
    bmi.bmiHeader.biHeight = -pxH; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dibBitmap_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dibBitmap_ || !bits) {
        return false;
    }
    oldBitmap_ = static_cast<HBITMAP>(SelectObject(memDc_, dibBitmap_));
    surfaceW_ = pxW;
    surfaceH_ = pxH;
    return true;
}

void OsdPopup::release_render_surface() {
    release_thumbnail_bitmap();
    ui::safe_release(renderTarget_);
    if (memDc_ && oldBitmap_) {
        SelectObject(memDc_, oldBitmap_);
        oldBitmap_ = nullptr;
    }
    if (dibBitmap_) {
        DeleteObject(dibBitmap_);
        dibBitmap_ = nullptr;
    }
    if (memDc_) {
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    surfaceW_ = 0;
    surfaceH_ = 0;
}

void OsdPopup::release_thumbnail_bitmap() {
    ui::safe_release(thumbBitmap_);
}

void OsdPopup::rebuild_thumbnail_bitmap() {
    if (thumbBitmap_ || !renderTarget_ || thumbPixels_.empty() || thumbW_ == 0 || thumbH_ == 0) {
        return;
    }
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    const UINT pitch = thumbW_ * 4u;
    ID2D1Bitmap* bmp = nullptr;
    if (SUCCEEDED(renderTarget_->CreateBitmap(
            D2D1::SizeU(thumbW_, thumbH_),
            thumbPixels_.data(),
            pitch,
            props,
            &bmp))) {
        thumbBitmap_ = bmp;
    }
}

void OsdPopup::update_click_through(bool clickThrough) {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    if (clickThroughActive_ == clickThrough) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (clickThrough) {
        ex |= WS_EX_TRANSPARENT;
    } else {
        ex &= ~WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
    clickThroughActive_ = clickThrough;
}

float OsdPopup::size_scale() const {
    switch (cfg_.osdSize) {
        case OsdSize::Compact: return 0.825f;
        case OsdSize::Large:   return 1.2f;
        case OsdSize::Normal:
        default:               return 1.0f;
    }
}

OsdCorner OsdPopup::effective_corner() const {
    if (cfg_.osdStyle == OsdStyle::DynamicIsland) {
        return OsdCorner::TopCenter;
    }
    return cfg_.osdCorner;
}

void OsdPopup::compute_card_metrics(float& outIdleW, float& outIdleH,
                                    float& outExpW, float& outExpH,
                                    float& outStackPadX, float& outStackPadY) const {
    outStackPadX = (burstCount_ > 1) ? 8.0f : 2.0f;
    outStackPadY = (burstCount_ > 1) ? 8.0f : 2.0f;

    switch (cfg_.osdStyle) {
        case OsdStyle::DynamicIsland:
            outIdleW = 218.0f;
            outIdleH = 34.0f;
            outExpW  = 368.0f;
            outExpH  = 62.0f;
            outStackPadX = 2.0f;
            outStackPadY = 2.0f;
            break;
        case OsdStyle::EdgeAccentStrip:
            outIdleW = 288.0f;
            outIdleH = 64.0f;
            outExpW  = 288.0f;
            outExpH  = 102.0f;
            break;
        case OsdStyle::CompactCard:
        default:
            outIdleW = 320.0f;
            outIdleH = 76.0f;
            outExpW  = 320.0f;
            outExpH  = 114.0f;
            break;
    }
}

void OsdPopup::compute_window_rect_px(int pxW, int pxH, float slideOffsetPx, POINT& outPt) const {
    RECT work = ui::get_safe_work_area(targetMonitor_);
    const int margin = ui::dip_to_px(kScreenMarginDip, dpiScale_);
    const OsdCorner corner = effective_corner();

    int x = work.right - pxW - margin;
    int y = work.bottom - pxH - margin;
    int slide = static_cast<int>(std::lround(slideOffsetPx));

    switch (corner) {
        case OsdCorner::TopLeft:
            x = work.left + margin;
            y = work.top + margin - slide;
            break;
        case OsdCorner::TopRight:
            x = work.right - pxW - margin;
            y = work.top + margin - slide;
            break;
        case OsdCorner::TopCenter:
            x = work.left + ((work.right - work.left) - pxW) / 2;
            y = work.top + margin - slide;
            break;
        case OsdCorner::BottomLeft:
            x = work.left + margin;
            y = work.bottom - pxH - margin + slide;
            break;
        case OsdCorner::BottomRight:
        default:
            x = work.right - pxW - margin;
            y = work.bottom - pxH - margin + slide;
            break;
    }

    outPt.x = x;
    outPt.y = y;
}

RECT OsdPopup::get_visible_card_screen_rect() const {
    RECT wndRect{};
    if (!hwnd_ || !GetWindowRect(hwnd_, &wndRect)) {
        return RECT{};
    }
    const float effScale = dpiScale_ * size_scale();
    RECT card{};
    card.left   = wndRect.left + ui::dip_to_px(curCardX_, effScale);
    card.top    = wndRect.top + ui::dip_to_px(curCardY_, effScale);
    card.right  = wndRect.left + ui::dip_to_px(curCardX_ + curCardW_, effScale);
    card.bottom = wndRect.top + ui::dip_to_px(curCardY_ + curCardH_, effScale);
    return card;
}

void OsdPopup::on_timer() {
    if (!visible_ || phase_ == Phase::Hidden) {
        KillTimer(hwnd_, kTimerTickId);
        return;
    }

    const DWORD now = GetTickCount();
    float dt = static_cast<float>(now - lastTickMs_);
    lastTickMs_ = now;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 100.0f) dt = 100.0f;

    // Poll cursor position for hover state (needed because WS_EX_TRANSPARENT suppresses WM_MOUSEMOVE).
    POINT cursor{};
    bool cursorOver = false;
    if (GetCursorPos(&cursor) && (phase_ == Phase::Entering || phase_ == Phase::Visible)) {
        const RECT cardScreen = get_visible_card_screen_rect();
        cursorOver = (PtInRect(&cardScreen, cursor) != FALSE);
    }

    bool needsRender = false;

    if (cursorOver != hovered_) {
        hovered_ = cursorOver;
        if (hovered_) {
            update_click_through(false);
        } else {
            hoveredButtonIdx_ = -1;
            pressedButtonIdx_ = -1;
            update_click_through(cfg_.osdClickThroughIdle);
        }
        needsRender = true;
    }

    // Update hover expand/collapse transition.
    const float targetExpand = hovered_ ? 1.0f : 0.0f;
    if (expandT_ != targetExpand) {
        if (cfg_.osdAnimate) {
            const float step = dt / kExpandDurationMs;
            if (hovered_) {
                expandT_ = (std::min)(1.0f, expandT_ + step);
            } else {
                expandT_ = (std::max)(0.0f, expandT_ - step);
            }
        } else {
            expandT_ = targetExpand;
        }
        needsRender = true;
    }

    // Update phase & countdown timer.
    switch (phase_) {
        case Phase::Entering:
            phaseElapsedMs_ += dt;
            if (phaseElapsedMs_ >= kEnterDurationMs) {
                phase_ = Phase::Visible;
                alpha_ = 1.0f;
                slideT_ = 0.0f;
            } else {
                const float e = ease_out_cubic(phaseElapsedMs_ / kEnterDurationMs);
                alpha_ = e;
                slideT_ = 1.0f - e;
            }
            needsRender = true;
            break;

        case Phase::Visible:
            if (!hovered_) {
                remainingMs_ -= dt;
                if (remainingMs_ <= 0.0f) {
                    remainingMs_ = 0.0f;
                    start_exit();
                }
                needsRender = true;
            }
            break;

        case Phase::Exiting:
            phaseElapsedMs_ += dt;
            if (phaseElapsedMs_ >= kExitDurationMs) {
                finish_hide();
                return;
            } else {
                const float e = ease_in_cubic(phaseElapsedMs_ / kExitDurationMs);
                alpha_ = 1.0f - e;
                slideT_ = e;
            }
            needsRender = true;
            break;

        case Phase::Hidden:
            return;
    }

    if (needsRender) {
        render_frame();
    }
}

void OsdPopup::on_mouse_move_client(POINT pt) {
    const int idx = hit_test_button(pt);
    if (idx != hoveredButtonIdx_) {
        hoveredButtonIdx_ = idx;
        render_frame();
    }
}

void OsdPopup::on_lbutton_up_client(POINT pt) {
    const int idx = hit_test_button(pt);
    const int pressed = pressedButtonIdx_;
    pressedButtonIdx_ = -1;

    if (idx >= 0 && idx == pressed && idx < buttonCount_) {
        const int action = buttons_[idx].action;
        const std::wstring path = currentCap_.filePath;
        if (actionCb_) {
            actionCb_(actionCtx_, action, path);
        }
        return;
    }

    // Clicking outside action buttons opens Gallery (burst) or the file.
    if (actionCb_) {
        const int defaultAction = (burstCount_ > 1) ? kOsdActionOpenGallery : kOsdActionOpen;
        actionCb_(actionCtx_, defaultAction, currentCap_.filePath);
    }
}

void OsdPopup::start_exit() {
    if (!cfg_.osdAnimate) {
        finish_hide();
        return;
    }
    phase_ = Phase::Exiting;
    phaseElapsedMs_ = 0.0f;
}

void OsdPopup::finish_hide() {
    if (hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, kTimerTickId);
        ShowWindow(hwnd_, SW_HIDE);
    }
    visible_ = false;
    phase_ = Phase::Hidden;
    hovered_ = false;
    hoveredButtonIdx_ = -1;
    pressedButtonIdx_ = -1;
    burstCount_ = 0;
    expandT_ = 0.0f;
    alpha_ = 0.0f;
    slideT_ = 0.0f;
    update_click_through(true);
}

int OsdPopup::hit_test_button(POINT clientPt) const {
    const float effScale = dpiScale_ * size_scale();
    if (effScale <= 0.0f) return -1;
    const float x = static_cast<float>(clientPt.x) / effScale;
    const float y = static_cast<float>(clientPt.y) / effScale;
    for (int i = 0; i < buttonCount_; ++i) {
        const D2D1_RECT_F& r = buttons_[i].rect;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
            return i;
        }
    }
    return -1;
}

void OsdPopup::render_frame() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;

    float idleW = 0.0f, idleH = 0.0f, expW = 0.0f, expH = 0.0f;
    float stackPadX = 0.0f, stackPadY = 0.0f;
    compute_card_metrics(idleW, idleH, expW, expH, stackPadX, stackPadY);

    const float easeExp = ease_out_cubic(expandT_);
    const float cardW = idleW + (expW - idleW) * easeExp;
    const float cardH = idleH + (expH - idleH) * easeExp;

    // Reserve canvas space for stacked silhouette when in burst mode.
    const float canvasW = cardW + stackPadX * 2.0f;
    const float canvasH = cardH + stackPadY * 2.0f;

    const float effScale = dpiScale_ * size_scale();
    const int pxW = (std::max)(1, ui::dip_to_px(canvasW, effScale));
    const int pxH = (std::max)(1, ui::dip_to_px(canvasH, effScale));

    if (!ensure_render_surface(pxW, pxH)) return;

    curCanvasW_ = canvasW;
    curCanvasH_ = canvasH;
    curCardX_ = stackPadX;
    curCardY_ = stackPadY;
    curCardW_ = cardW;
    curCardH_ = cardH;
    curPxW_ = pxW;
    curPxH_ = pxH;
    buttonCount_ = 0;

    RECT bindRect{ 0, 0, pxW, pxH };
    if (FAILED(renderTarget_->BindDC(memDc_, &bindRect))) {
        return;
    }
    renderTarget_->SetDpi(96.0f * effScale, 96.0f * effScale);

    rebuild_thumbnail_bitmap();

    renderTarget_->BeginDraw();
    renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const float progress = (totalDurationMs_ > 0.0f)
        ? clamp01(remainingMs_ / totalDurationMs_)
        : 0.0f;
    const bool showStack = (burstCount_ > 1) && cfg_.osdBurstStack;

    switch (cfg_.osdStyle) {
        case OsdStyle::DynamicIsland:
            draw_dynamic_island(cardW, cardH, stackPadX, stackPadY, progress, showStack);
            break;
        case OsdStyle::EdgeAccentStrip:
            draw_edge_accent_strip(cardW, cardH, stackPadX, stackPadY, progress, showStack);
            break;
        case OsdStyle::CompactCard:
        default:
            draw_compact_card(cardW, cardH, stackPadX, stackPadY, progress, showStack);
            break;
    }

    HRESULT endHr = renderTarget_->EndDraw();
    if (endHr == D2DERR_RECREATE_TARGET) {
        release_render_surface();
        return;
    }

    const float slidePx = slideT_ * kSlideDistanceDip * dpiScale_;
    POINT dstPt{};
    compute_window_rect_px(pxW, pxH, slidePx, dstPt);

    POINT srcPt{ 0, 0 };
    SIZE wndSz{ pxW, pxH };
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = static_cast<BYTE>(std::lround(clamp01(alpha_) * 255.0f));
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, nullptr, &dstPt, &wndSz, memDc_, &srcPt, 0, &bf, ULW_ALPHA);
}

void OsdPopup::draw_thumbnail(const D2D1_RECT_F& rect, float radius) {
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rect, radius, radius);
    ID2D1SolidColorBrush* bgBrush = nullptr;
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBgSurface, &bgBrush)) && bgBrush) {
        renderTarget_->FillRoundedRectangle(rr, bgBrush);
        ui::safe_release(bgBrush);
    }

    if (thumbBitmap_) {
        ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
        if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(rr, &clipGeo)) && clipGeo) {
            renderTarget_->PushLayer(
                D2D1::LayerParameters(rect, clipGeo),
                nullptr);

            // Center-crop ("cover") thumbnail into rect.
            const D2D1_SIZE_F bmpSz = thumbBitmap_->GetSize();
            const float boxW = rect.right - rect.left;
            const float boxH = rect.bottom - rect.top;
            if (bmpSz.width > 0.0f && bmpSz.height > 0.0f && boxW > 0.0f && boxH > 0.0f) {
                const float scale = (std::max)(boxW / bmpSz.width, boxH / bmpSz.height);
                const float drawW = bmpSz.width * scale;
                const float drawH = bmpSz.height * scale;
                const float left = rect.left + (boxW - drawW) * 0.5f;
                const float top  = rect.top  + (boxH - drawH) * 0.5f;
                D2D1_RECT_F dst = D2D1::RectF(left, top, left + drawW, top + drawH);
                renderTarget_->DrawBitmap(thumbBitmap_, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }

            renderTarget_->PopLayer();
            ui::safe_release(clipGeo);
        }
    }

    ID2D1SolidColorBrush* borderBrush = nullptr;
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &borderBrush)) && borderBrush) {
        renderTarget_->DrawRoundedRectangle(rr, borderBrush, 1.0f);
        ui::safe_release(borderBrush);
    }
}

void OsdPopup::draw_action_buttons(const D2D1_RECT_F& rowRect, bool compactLabels) {
    const float gap = 6.0f;
    const float totalW = rowRect.right - rowRect.left;
    const float btnW = (totalW - gap * 2.0f) / 3.0f;
    const float radius = compactLabels ? (rowRect.bottom - rowRect.top) * 0.5f : 7.0f;

    const wchar_t* labels[3] = {
        L"Open",
        L"Copy",
        compactLabels ? L"Dir" : L"Folder",
    };
    const int actions[3] = {
        kOsdActionOpen,
        kOsdActionCopy,
        kOsdActionFolder,
    };

    buttonCount_ = 3;
    for (int i = 0; i < 3; ++i) {
        const float left = rowRect.left + static_cast<float>(i) * (btnW + gap);
        D2D1_RECT_F br = D2D1::RectF(left, rowRect.top, left + btnW, rowRect.bottom);
        buttons_[i].rect = br;
        buttons_[i].action = actions[i];
        buttons_[i].label = labels[i];

        const bool isPrimary = (i == 0);
        const bool isHover = (hoveredButtonIdx_ == i);
        const bool isPress = (pressedButtonIdx_ == i);

        D2D1_COLOR_F fill = isPrimary ? ui::kAccentWhite : ui::kBgSurface2;
        D2D1_COLOR_F textColor = isPrimary ? ui::kAccentInk : ui::kTextPrimary;
        if (isPress) {
            fill = isPrimary ? ui::hex_to_d2d(0xD4D4D8) : ui::hex_to_d2d(0x3A3A42);
        } else if (isHover) {
            fill = isPrimary ? ui::hex_to_d2d(0xFFFFFF) : ui::hex_to_d2d(0x34343B);
        }

        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(br, radius, radius);
        ID2D1SolidColorBrush* brush = nullptr;
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(fill, &brush)) && brush) {
            renderTarget_->FillRoundedRectangle(rr, brush);
            ui::safe_release(brush);
        }
        if (!isPrimary) {
            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
                renderTarget_->DrawRoundedRectangle(rr, brush, 1.0f);
                ui::safe_release(brush);
            }
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(textColor, &brush)) && brush) {
            renderTarget_->DrawTextW(
                labels[i],
                static_cast<UINT32>(wcslen(labels[i])),
                fmtButton_,
                br,
                brush,
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }
    }
}

void OsdPopup::draw_stack_pill(float rightX, float topY, int count) {
    wchar_t buf[16]{};
    swprintf(buf, 16, L"x%d", count);
    const float pillW = (count >= 100) ? 34.0f : (count >= 10 ? 28.0f : 24.0f);
    const float pillH = 16.0f;
    D2D1_RECT_F pr = D2D1::RectF(rightX - pillW, topY, rightX, topY + pillH);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pr, pillH * 0.5f, pillH * 0.5f);

    ID2D1SolidColorBrush* brush = nullptr;
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kAccentWhite, &brush)) && brush) {
        renderTarget_->FillRoundedRectangle(rr, brush);
        ui::safe_release(brush);
    }
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kAccentInk, &brush)) && brush) {
        renderTarget_->DrawTextW(
            buf,
            static_cast<UINT32>(wcslen(buf)),
            fmtPill_,
            pr,
            brush,
            D2D1_DRAW_TEXT_OPTIONS_NONE);
        ui::safe_release(brush);
    }
}

void OsdPopup::draw_compact_card(float w, float h, float padX, float padY,
                                 float progress, bool showStack) {
    const float radius = 12.0f;
    ID2D1SolidColorBrush* brush = nullptr;

    // Layered stack silhouettes behind the front card.
    if (showStack) {
        D2D1_ROUNDED_RECT back2 = D2D1::RoundedRect(
            D2D1::RectF(padX + 6.0f, padY - 6.0f, padX + w + 6.0f, padY + h - 6.0f),
            radius, radius);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x111113, 0.85f), &brush)) && brush) {
            renderTarget_->FillRoundedRectangle(back2, brush);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x28282E, 0.9f), &brush)) && brush) {
            renderTarget_->DrawRoundedRectangle(back2, brush, 1.0f);
            ui::safe_release(brush);
        }

        D2D1_ROUNDED_RECT back1 = D2D1::RoundedRect(
            D2D1::RectF(padX + 3.0f, padY - 3.0f, padX + w + 3.0f, padY + h - 3.0f),
            radius, radius);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x141416, 0.95f), &brush)) && brush) {
            renderTarget_->FillRoundedRectangle(back1, brush);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
            renderTarget_->DrawRoundedRectangle(back1, brush, 1.0f);
            ui::safe_release(brush);
        }
    }

    D2D1_RECT_F cardRect = D2D1::RectF(padX, padY, padX + w, padY + h);
    D2D1_ROUNDED_RECT cardRR = D2D1::RoundedRect(cardRect, radius, radius);

    // Card background
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBgPanel, &brush)) && brush) {
        renderTarget_->FillRoundedRectangle(cardRR, brush);
        ui::safe_release(brush);
    }

    // Clip inner contents (progress bar sits cleanly inside rounded corners).
    ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(cardRR, &clipGeo)) && clipGeo) {
        renderTarget_->PushLayer(D2D1::LayerParameters(cardRect, clipGeo), nullptr);

        // 16:9 thumbnail
        D2D1_RECT_F thumbRect = D2D1::RectF(padX + 10.0f, padY + 10.0f, padX + 106.0f, padY + 64.0f);
        draw_thumbnail(thumbRect, 7.0f);

        // Text column
        const float textLeft = padX + 118.0f;
        const float textRight = padX + w - 12.0f - (showStack ? 30.0f : 0.0f);

        std::wstring title = showStack
            ? (std::to_wstring(burstCount_) + L" captures saved")
            : L"Screenshot Saved";
        std::wstring res = format_resolution(currentCap_.width, currentCap_.height);
        std::wstring game = currentCap_.gameName.empty() ? L"Desktop" : currentCap_.gameName;
        std::wstring subtitle = res.empty() ? game : (game + L" \x00B7 " + res);
        std::wstring ext = format_extension_upper(currentCap_.filePath);
        std::wstring meta = showStack
            ? (L"Burst stack \x00B7 " + ext)
            : (ext + (currentCap_.wgcClean ? L" \x00B7 WGC Clean" : L""));

        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextPrimary, &brush)) && brush) {
            renderTarget_->DrawTextW(
                title.c_str(), static_cast<UINT32>(title.size()),
                fmtTitle_, D2D1::RectF(textLeft, padY + 12.0f, textRight, padY + 29.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextSecondary, &brush)) && brush) {
            renderTarget_->DrawTextW(
                subtitle.c_str(), static_cast<UINT32>(subtitle.size()),
                fmtBody_, D2D1::RectF(textLeft, padY + 30.0f, textRight, padY + 46.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextMuted, &brush)) && brush) {
            renderTarget_->DrawTextW(
                meta.c_str(), static_cast<UINT32>(meta.size()),
                fmtMeta_, D2D1::RectF(textLeft, padY + 47.0f, padX + w - 12.0f, padY + 62.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }

        if (showStack) {
            draw_stack_pill(padX + w - 10.0f, padY + 12.0f, burstCount_);
        }

        // Expanded action buttons row
        if (expandT_ > 0.35f) {
            const float rowTop = padY + 74.0f;
            const float rowBottom = rowTop + 28.0f;
            if (rowBottom <= padY + h - 4.0f) {
                draw_action_buttons(D2D1::RectF(padX + 10.0f, rowTop, padX + w - 10.0f, rowBottom), false);
            }
        }

        // 3 DIP bottom countdown progress bar
        const float barH = 3.0f;
        D2D1_RECT_F track = D2D1::RectF(padX, padY + h - barH, padX + w, padY + h);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x27272B), &brush)) && brush) {
            renderTarget_->FillRectangle(track, brush);
            ui::safe_release(brush);
        }
        D2D1_RECT_F fill = D2D1::RectF(padX, padY + h - barH, padX + w * progress, padY + h);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kAccentWhite, &brush)) && brush) {
            renderTarget_->FillRectangle(fill, brush);
            ui::safe_release(brush);
        }

        renderTarget_->PopLayer();
        ui::safe_release(clipGeo);
    }

    // Crisp 1px inside border
    D2D1_ROUNDED_RECT borderRR = D2D1::RoundedRect(
        D2D1::RectF(cardRect.left + 0.5f, cardRect.top + 0.5f, cardRect.right - 0.5f, cardRect.bottom - 0.5f),
        radius, radius);
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
        renderTarget_->DrawRoundedRectangle(borderRR, brush, 1.0f);
        ui::safe_release(brush);
    }
}

void OsdPopup::draw_dynamic_island(float w, float h, float padX, float padY,
                                   float progress, bool showStack) {
    const float radius = (h <= 42.0f) ? (h * 0.5f) : 18.0f;
    D2D1_RECT_F cardRect = D2D1::RectF(padX, padY, padX + w, padY + h);
    D2D1_ROUNDED_RECT cardRR = D2D1::RoundedRect(cardRect, radius, radius);
    ID2D1SolidColorBrush* brush = nullptr;

    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBgPanel, &brush)) && brush) {
        renderTarget_->FillRoundedRectangle(cardRR, brush);
        ui::safe_release(brush);
    }

    ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(cardRR, &clipGeo)) && clipGeo) {
        renderTarget_->PushLayer(D2D1::LayerParameters(cardRect, clipGeo), nullptr);

        std::wstring game = currentCap_.gameName.empty() ? L"Desktop" : currentCap_.gameName;
        std::wstring ext = format_extension_upper(currentCap_.filePath);

        if (expandT_ < 0.35f) {
            // Compact idle capsule
            D2D1_RECT_F thumbRect = D2D1::RectF(padX + 7.0f, padY + (h - 20.0f) * 0.5f,
                                                padX + 37.0f, padY + (h + 20.0f) * 0.5f);
            draw_thumbnail(thumbRect, 5.0f);

            std::wstring label = showStack
                ? (L"x" + std::to_wstring(burstCount_) + L" Saved \x00B7 " + game)
                : (L"Saved \x00B7 " + game);

            const float pillW = 32.0f;
            const float pillH = 18.0f;
            D2D1_RECT_F pillRect = D2D1::RectF(padX + w - 8.0f - pillW, padY + (h - pillH) * 0.5f,
                                               padX + w - 8.0f, padY + (h + pillH) * 0.5f);

            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextPrimary, &brush)) && brush) {
                renderTarget_->DrawTextW(
                    label.c_str(), static_cast<UINT32>(label.size()),
                    fmtBody_, D2D1::RectF(padX + 44.0f, padY, pillRect.left - 6.0f, padY + h),
                    brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                ui::safe_release(brush);
            }

            D2D1_ROUNDED_RECT pillRR = D2D1::RoundedRect(pillRect, pillH * 0.5f, pillH * 0.5f);
            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBgSurface2, &brush)) && brush) {
                renderTarget_->FillRoundedRectangle(pillRR, brush);
                ui::safe_release(brush);
            }
            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextSecondary, &brush)) && brush) {
                renderTarget_->DrawTextW(
                    ext.c_str(), static_cast<UINT32>(ext.size()),
                    fmtPill_, pillRect, brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
                ui::safe_release(brush);
            }
        } else {
            // Expanded interactive pill
            const float thumbH = 38.0f;
            D2D1_RECT_F thumbRect = D2D1::RectF(padX + 12.0f, padY + (h - thumbH) * 0.5f,
                                                padX + 12.0f + 64.0f, padY + (h + thumbH) * 0.5f);
            draw_thumbnail(thumbRect, 7.0f);

            std::wstring title = showStack
                ? (std::to_wstring(burstCount_) + L" saved")
                : L"Saved";
            const float textLeft = padX + 86.0f;
            const float btnRowW = 152.0f;
            const float textRight = padX + w - 12.0f - btnRowW - 8.0f;

            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextPrimary, &brush)) && brush) {
                renderTarget_->DrawTextW(
                    title.c_str(), static_cast<UINT32>(title.size()),
                    fmtTitle_, D2D1::RectF(textLeft, padY + 11.0f, textRight, padY + 29.0f),
                    brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                ui::safe_release(brush);
            }
            if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextSecondary, &brush)) && brush) {
                renderTarget_->DrawTextW(
                    game.c_str(), static_cast<UINT32>(game.size()),
                    fmtMeta_, D2D1::RectF(textLeft, padY + 30.0f, textRight, padY + 46.0f),
                    brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                ui::safe_release(brush);
            }

            const float btnH = 28.0f;
            draw_action_buttons(
                D2D1::RectF(padX + w - 12.0f - btnRowW, padY + (h - btnH) * 0.5f,
                            padX + w - 12.0f, padY + (h + btnH) * 0.5f),
                true);
        }

        // Subtle bottom progress hairline
        const float barH = 2.0f;
        D2D1_RECT_F fill = D2D1::RectF(padX, padY + h - barH, padX + w * progress, padY + h);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kAccentWhite, &brush)) && brush) {
            renderTarget_->FillRectangle(fill, brush);
            ui::safe_release(brush);
        }

        renderTarget_->PopLayer();
        ui::safe_release(clipGeo);
    }

    D2D1_ROUNDED_RECT borderRR = D2D1::RoundedRect(
        D2D1::RectF(cardRect.left + 0.5f, cardRect.top + 0.5f, cardRect.right - 0.5f, cardRect.bottom - 0.5f),
        radius, radius);
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
        renderTarget_->DrawRoundedRectangle(borderRR, brush, 1.0f);
        ui::safe_release(brush);
    }
}

void OsdPopup::draw_edge_accent_strip(float w, float h, float padX, float padY,
                                      float progress, bool showStack) {
    const float radius = 8.0f;
    ID2D1SolidColorBrush* brush = nullptr;

    if (showStack) {
        D2D1_ROUNDED_RECT back1 = D2D1::RoundedRect(
            D2D1::RectF(padX + 4.0f, padY - 4.0f, padX + w + 4.0f, padY + h - 4.0f),
            radius, radius);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x131315, 0.92f), &brush)) && brush) {
            renderTarget_->FillRoundedRectangle(back1, brush);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
            renderTarget_->DrawRoundedRectangle(back1, brush, 1.0f);
            ui::safe_release(brush);
        }
    }

    D2D1_RECT_F cardRect = D2D1::RectF(padX, padY, padX + w, padY + h);
    D2D1_ROUNDED_RECT cardRR = D2D1::RoundedRect(cardRect, radius, radius);

    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBgPanel, &brush)) && brush) {
        renderTarget_->FillRoundedRectangle(cardRR, brush);
        ui::safe_release(brush);
    }

    ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
    if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(cardRR, &clipGeo)) && clipGeo) {
        renderTarget_->PushLayer(D2D1::LayerParameters(cardRect, clipGeo), nullptr);

        // 3px vertical left accent bar doubling as countdown indicator.
        const float barW = 3.0f;
        D2D1_RECT_F track = D2D1::RectF(padX, padY, padX + barW, padY + h);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::hex_to_d2d(0x27272B), &brush)) && brush) {
            renderTarget_->FillRectangle(track, brush);
            ui::safe_release(brush);
        }
        const float fillH = h * progress;
        D2D1_RECT_F fill = D2D1::RectF(padX, padY + (h - fillH), padX + barW, padY + h);
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kAccentWhite, &brush)) && brush) {
            renderTarget_->FillRectangle(fill, brush);
            ui::safe_release(brush);
        }

        // Right-aligned thumbnail (78 x 44).
        D2D1_RECT_F thumbRect = D2D1::RectF(padX + w - 10.0f - 78.0f, padY + 10.0f,
                                            padX + w - 10.0f, padY + 54.0f);
        draw_thumbnail(thumbRect, 6.0f);

        if (showStack) {
            draw_stack_pill(thumbRect.right - 4.0f, thumbRect.top + 4.0f, burstCount_);
        }

        // Left text column
        const float textLeft = padX + 13.0f;
        const float textRight = thumbRect.left - 10.0f;
        std::wstring title = showStack
            ? (std::to_wstring(burstCount_) + L" captures saved")
            : L"Screenshot Saved";
        std::wstring res = format_resolution(currentCap_.width, currentCap_.height);
        std::wstring game = currentCap_.gameName.empty() ? L"Desktop" : currentCap_.gameName;
        std::wstring subtitle = res.empty() ? game : (game + L" \x00B7 " + res);
        std::wstring ext = format_extension_upper(currentCap_.filePath);
        std::wstring meta = showStack
            ? (L"Burst stack \x00B7 " + ext)
            : (ext + (currentCap_.wgcClean ? L" \x00B7 WGC Clean" : L""));

        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextPrimary, &brush)) && brush) {
            renderTarget_->DrawTextW(
                title.c_str(), static_cast<UINT32>(title.size()),
                fmtTitle_, D2D1::RectF(textLeft, padY + 9.0f, textRight, padY + 25.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextSecondary, &brush)) && brush) {
            renderTarget_->DrawTextW(
                subtitle.c_str(), static_cast<UINT32>(subtitle.size()),
                fmtBody_, D2D1::RectF(textLeft, padY + 25.0f, textRight, padY + 41.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }
        if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kTextMuted, &brush)) && brush) {
            renderTarget_->DrawTextW(
                meta.c_str(), static_cast<UINT32>(meta.size()),
                fmtMeta_, D2D1::RectF(textLeft, padY + 41.0f, textRight, padY + 55.0f),
                brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            ui::safe_release(brush);
        }

        if (expandT_ > 0.35f) {
            const float rowTop = padY + 64.0f;
            const float rowBottom = rowTop + 28.0f;
            if (rowBottom <= padY + h - 4.0f) {
                draw_action_buttons(D2D1::RectF(padX + 12.0f, rowTop, padX + w - 10.0f, rowBottom), false);
            }
        }

        renderTarget_->PopLayer();
        ui::safe_release(clipGeo);
    }

    D2D1_ROUNDED_RECT borderRR = D2D1::RoundedRect(
        D2D1::RectF(cardRect.left + 0.5f, cardRect.top + 0.5f, cardRect.right - 0.5f, cardRect.bottom - 0.5f),
        radius, radius);
    if (SUCCEEDED(renderTarget_->CreateSolidColorBrush(ui::kBorderDefault, &brush)) && brush) {
        renderTarget_->DrawRoundedRectangle(borderRR, brush, 1.0f);
        ui::safe_release(brush);
    }
}

} // namespace kacha
