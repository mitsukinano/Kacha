#include "quick_panel.h"
#include "lucide_d2d.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace kacha {
namespace {

constexpr wchar_t kQuickPanelClass[] = L"Kacha_QuickPanel_Wnd";

// Layout constants in DIP (DESIGN.md section 5.1)
constexpr float kPanelW = 320.0f;
constexpr float kPanelH = 314.0f;
constexpr float kPadX = 16.0f;
constexpr float kInnerW = kPanelW - kPadX * 2.0f; // 288.0f

// Header
constexpr float kBrandX = kPadX;
constexpr float kBrandY = 17.0f;
constexpr float kBrandSize = 22.0f;

constexpr D2D1_RECT_F kSettingsRect = { kPanelW - kPadX - 26.0f, 15.0f, kPanelW - kPadX, 41.0f };
constexpr float kDividerY = 52.0f;

// Capture Mode row (3 equal cards, 90x72, 9 DIP gap)
constexpr float kModeY = 64.0f;
constexpr float kModeH = 72.0f;
constexpr float kModeW = 90.0f;
constexpr float kModeGap = 9.0f;

inline D2D1_RECT_F mode_card_rect(int idx) {
    const float x = kPadX + static_cast<float>(idx) * (kModeW + kModeGap);
    return D2D1::RectF(x, kModeY, x + kModeW, kModeY + kModeH);
}

// Recent Captures strip
constexpr float kEyebrowY = 150.0f;
constexpr float kThumbY = 172.0f;
constexpr float kThumbH = 34.0f;
constexpr float kThumbW = 52.8f;
constexpr float kThumbGap = 6.0f;

inline D2D1_RECT_F thumb_slot_rect(size_t idx) {
    const float x = kPadX + static_cast<float>(idx) * (kThumbW + kThumbGap);
    return D2D1::RectF(x, kThumbY, x + kThumbW, kThumbY + kThumbH);
}

// Last file bar
constexpr D2D1_RECT_F kLastFileRect = { kPadX, 218.0f, kPadX + kInnerW, 248.0f };

// Primary CTA
constexpr D2D1_RECT_F kCtaRect = { kPadX, 262.0f, kPadX + kInnerW, 298.0f };

inline bool pt_in_rect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline D2D1_COLOR_F with_alpha(const D2D1_COLOR_F& c, float a) {
    return D2D1_COLOR_F{ c.r, c.g, c.b, a };
}

IDWriteTextFormat* create_text_format(
    IDWriteFactory* dw,
    const wchar_t* family,
    float sizeDip,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
    bool ellipsis = false) {
    if (!dw) return nullptr;

    IDWriteTextFormat* tf = nullptr;
    HRESULT hr = dw->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        sizeDip,
        L"en-us",
        &tf);
    if (FAILED(hr) || !tf) {
        hr = dw->CreateTextFormat(
            L"Segoe UI",
            nullptr,
            weight,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            sizeDip,
            L"en-us",
            &tf);
        if (FAILED(hr) || !tf) return nullptr;
    }

    tf->SetTextAlignment(hAlign);
    tf->SetParagraphAlignment(vAlign);
    tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    if (ellipsis) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        IDWriteInlineObject* sign = nullptr;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(tf, &sign)) && sign) {
            tf->SetTrimming(&trimming, sign);
            ui::safe_release(sign);
        } else {
            tf->SetTrimming(&trimming, nullptr);
        }
    }
    return tf;
}

void draw_bitmap_cover(ID2D1HwndRenderTarget* rt, ID2D1Bitmap* bmp, const D2D1_RECT_F& dst, float srcW, float srcH) {
    if (!rt || !bmp || srcW <= 0.0f || srcH <= 0.0f) return;

    const float dstW = dst.right - dst.left;
    const float dstH = dst.bottom - dst.top;
    if (dstW <= 0.0f || dstH <= 0.0f) return;

    const float srcAspect = srcW / srcH;
    const float dstAspect = dstW / dstH;

    D2D1_RECT_F srcRect{ 0.0f, 0.0f, srcW, srcH };
    if (srcAspect > dstAspect) {
        const float cropW = srcH * dstAspect;
        const float dx = (srcW - cropW) * 0.5f;
        srcRect = D2D1::RectF(dx, 0.0f, dx + cropW, srcH);
    } else if (srcAspect < dstAspect) {
        const float cropH = srcW / dstAspect;
        const float dy = (srcH - cropH) * 0.5f;
        srcRect = D2D1::RectF(0.0f, dy, srcW, dy + cropH);
    }

    rt->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRect);
}

} // namespace

QuickPanel::~QuickPanel() {
    destroy();
}

bool QuickPanel::create(HINSTANCE hInstance) {
    if (hwnd_) return true;
    hInstance_ = hInstance;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = QuickPanel::wnd_proc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kQuickPanelClass;

    if (!RegisterClassExW(&wc)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
    }

    if (!ensure_factories()) {
        return false;
    }

    HWND created = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kQuickPanelClass,
        L"Kacha Quick Panel",
        WS_POPUP,
        0, 0,
        static_cast<int>(kPanelW),
        static_cast<int>(kPanelH),
        nullptr,
        nullptr,
        hInstance,
        this);

    if (!created) {
        return false;
    }

    dpiScale_ = ui::get_dpi_scale(hwnd_);
    ui::apply_dark_rounded_window(hwnd_, true, true);
    return true;
}

void QuickPanel::destroy() {
    hide();
    if (hwnd_) {
        HWND toDestroy = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(toDestroy);
    }
    release_factories();
}

void QuickPanel::toggle_near_tray(POINT anchorPt, const Config& cfg, const std::vector<ui::RecentCapture>& recents) {
    if (visible_) {
        hide();
    } else {
        show_near_tray(anchorPt, cfg, recents);
    }
}

void QuickPanel::show_near_tray(POINT anchorPt, const Config& cfg, const std::vector<ui::RecentCapture>& recents) {
    if (!hwnd_) return;

    cfg_ = cfg;
    recents_ = recents;
    if (recents_.size() > kMaxRecents) {
        recents_.resize(kMaxRecents);
    }

    hoverTarget_ = HitTarget::None;
    pressedTarget_ = HitTarget::None;

    position_near_point(anchorPt);
    ui::apply_dark_rounded_window(hwnd_, true, true);

    if (ensure_render_target()) {
        update_thumbnails();
    }

    visible_ = true;
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void QuickPanel::hide() {
    if (!hwnd_) {
        release_render_resources();
        visible_ = false;
        return;
    }

    const bool wasVisible = visible_;
    visible_ = false;
    trackingLeave_ = false;
    hoverTarget_ = HitTarget::None;
    pressedTarget_ = HitTarget::None;

    if (wasVisible || IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
    }

    // Release D2D render target and decoded thumbnail bitmaps to keep idle RAM low.
    release_render_resources();
}

void QuickPanel::refresh(const Config& cfg, const std::vector<ui::RecentCapture>& recents) {
    cfg_ = cfg;
    recents_ = recents;
    if (recents_.size() > kMaxRecents) {
        recents_.resize(kMaxRecents);
    }

    if (visible_ && hwnd_) {
        if (ensure_render_target()) {
            update_thumbnails();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void QuickPanel::set_action_callback(QuickPanelActionCallback cb, void* ctx) {
    actionCb_ = cb;
    actionCtx_ = ctx;
}

bool QuickPanel::is_visible() const {
    return visible_;
}

LRESULT CALLBACK QuickPanel::wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    QuickPanel* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<QuickPanel*>(cs->lpCreateParams);
        if (self) {
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    self = reinterpret_cast<QuickPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return self->handle_message(msg, wParam, lParam);
}

LRESULT QuickPanel::handle_message(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            if (visible_) {
                render();
            }
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!trackingLeave_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
                trackingLeave_ = true;
            }

            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / dpiScale_;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / dpiScale_;
            const HitTarget hit = hit_test(dipX, dipY);
            if (hit != hoverTarget_) {
                hoverTarget_ = hit;
                SetCursor(LoadCursorW(nullptr, hit == HitTarget::None ? IDC_ARROW : IDC_HAND));
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            trackingLeave_ = false;
            if (hoverTarget_ != HitTarget::None || pressedTarget_ != HitTarget::None) {
                hoverTarget_ = HitTarget::None;
                pressedTarget_ = HitTarget::None;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / dpiScale_;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / dpiScale_;
            pressedTarget_ = hit_test(dipX, dipY);
            if (pressedTarget_ != HitTarget::None) {
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd_) {
                ReleaseCapture();
            }
            const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / dpiScale_;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / dpiScale_;
            const HitTarget hit = hit_test(dipX, dipY);
            const HitTarget pressed = pressedTarget_;
            pressedTarget_ = HitTarget::None;

            if (pressed != HitTarget::None && hit == pressed) {
                trigger_action(hit);
            } else {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                hide();
                return 0;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && visible_) {
                hide();
                return 0;
            }
            break;

        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wParam);
            dpiScale_ = newDpi > 0 ? static_cast<float>(newDpi) / 96.0f : ui::get_dpi_scale(hwnd_);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(
                    hwnd_,
                    HWND_TOPMOST,
                    suggested->left,
                    suggested->top,
                    ui::dip_to_px(kPanelW, dpiScale_),
                    ui::dip_to_px(kPanelH, dpiScale_),
                    SWP_NOACTIVATE | SWP_NOZORDER);
            }
            release_render_resources();
            if (visible_ && ensure_render_target()) {
                update_thumbnails();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            return DefWindowProcW(hwnd_, msg, wParam, lParam);

        default:
            break;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

bool QuickPanel::ensure_factories() {
    if (!d2dFactory_) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            nullptr,
            reinterpret_cast<void**>(&d2dFactory_));
        if (FAILED(hr) || !d2dFactory_) return false;
    }

    if (!roundStroke_) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        d2dFactory_->CreateStrokeStyle(props, nullptr, 0, &roundStroke_);
    }

    if (!dwFactory_) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwFactory_));
        if (FAILED(hr) || !dwFactory_) return false;
    }

    const wchar_t* fontName = L"Segoe UI Variable Text";
    if (!tfTitle_)     tfTitle_     = create_text_format(dwFactory_, fontName, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (!tfBrand_)     tfBrand_     = create_text_format(dwFactory_, fontName, 12.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!tfPill_)      tfPill_      = create_text_format(dwFactory_, fontName, 8.5f,  DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!tfCardLabel_) tfCardLabel_ = create_text_format(dwFactory_, fontName, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!tfCardKey_)   tfCardKey_   = create_text_format(dwFactory_, fontName, 9.5f,  DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!tfEyebrow_)   tfEyebrow_   = create_text_format(dwFactory_, fontName, 8.5f,  DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (!tfCounter_)   tfCounter_   = create_text_format(dwFactory_, fontName, 9.5f,  DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING);
    if (!tfFile_)      tfFile_      = create_text_format(dwFactory_, fontName, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (!tfCta_)       tfCta_       = create_text_format(dwFactory_, fontName, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

    return true;
}

bool QuickPanel::ensure_render_target() {
    if (!hwnd_ || !ensure_factories()) return false;

    RECT rc{};
    if (!GetClientRect(hwnd_, &rc)) return false;
    const UINT w = static_cast<UINT>((std::max)(1L, rc.right - rc.left));
    const UINT h = static_cast<UINT>((std::max)(1L, rc.bottom - rc.top));

    if (rt_) {
        const D2D1_SIZE_U cur = rt_->GetPixelSize();
        if (cur.width != w || cur.height != h) {
            rt_->Resize(D2D1::SizeU(w, h));
        }
        return true;
    }

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f,
        96.0f);

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        hwnd_,
        D2D1::SizeU(w, h),
        D2D1_PRESENT_OPTIONS_NONE);

    HRESULT hr = d2dFactory_->CreateHwndRenderTarget(rtProps, hwndProps, &rt_);
    if (FAILED(hr) || !rt_) return false;

    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    hr = rt_->CreateSolidColorBrush(ui::kTextPrimary, &brush_);
    if (FAILED(hr) || !brush_) {
        ui::safe_release(rt_);
        return false;
    }

    return true;
}

void QuickPanel::release_thumbnails() {
    for (auto& entry : thumbs_) {
        ui::safe_release(entry.bitmap);
        entry.path.clear();
        entry.width = 0;
        entry.height = 0;
        entry.loadFailed = false;
    }
}

void QuickPanel::release_render_resources() {
    release_thumbnails();
    ui::safe_release(brush_);
    ui::safe_release(rt_);
}

void QuickPanel::release_factories() {
    release_render_resources();
    ui::safe_release(tfBrand_);
    ui::safe_release(tfCta_);
    ui::safe_release(tfFile_);
    ui::safe_release(tfCounter_);
    ui::safe_release(tfEyebrow_);
    ui::safe_release(tfCardKey_);
    ui::safe_release(tfCardLabel_);
    ui::safe_release(tfPill_);
    ui::safe_release(tfTitle_);
    ui::safe_release(roundStroke_);
    ui::safe_release(dwFactory_);
    ui::safe_release(d2dFactory_);
}

void QuickPanel::update_thumbnails() {
    if (!rt_) return;

    const UINT decodeW = static_cast<UINT>((std::max)(1, ui::dip_to_px(kThumbW * 2.0f, dpiScale_)));
    const UINT decodeH = static_cast<UINT>((std::max)(1, ui::dip_to_px(kThumbH * 2.0f, dpiScale_)));

    for (size_t i = 0; i < kMaxRecents; ++i) {
        ThumbEntry& entry = thumbs_[i];
        if (i >= recents_.size() || recents_[i].filePath.empty()) {
            ui::safe_release(entry.bitmap);
            entry.path.clear();
            entry.width = 0;
            entry.height = 0;
            entry.loadFailed = false;
            continue;
        }

        const std::wstring& path = recents_[i].filePath;
        if (entry.path == path && (entry.bitmap || entry.loadFailed)) {
            continue;
        }

        ui::safe_release(entry.bitmap);
        entry.path = path;
        entry.width = 0;
        entry.height = 0;
        entry.loadFailed = false;

        std::vector<uint8_t> bgra;
        UINT outW = 0;
        UINT outH = 0;
        if (!ui::load_wic_bgra_thumbnail(path, decodeW, decodeH, bgra, outW, outH) ||
            outW == 0 || outH == 0 || bgra.empty()) {
            entry.loadFailed = true;
            continue;
        }

        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);

        ID2D1Bitmap* bmp = nullptr;
        HRESULT hr = rt_->CreateBitmap(
            D2D1::SizeU(outW, outH),
            bgra.data(),
            outW * 4u,
            props,
            &bmp);
        if (SUCCEEDED(hr) && bmp) {
            entry.bitmap = bmp;
            entry.width = outW;
            entry.height = outH;
        } else {
            entry.loadFailed = true;
        }
    }
}

void QuickPanel::position_near_point(POINT anchorPt) {
    HMONITOR mon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
    const RECT work = ui::get_safe_work_area(mon);

    // Measure DPI on target monitor by briefly moving/querying or using current window DPI.
    SetWindowPos(hwnd_, HWND_TOPMOST, anchorPt.x, anchorPt.y, 1, 1, SWP_NOACTIVATE | SWP_NOSIZE);
    dpiScale_ = ui::get_dpi_scale(hwnd_);

    const int wPx = ui::dip_to_px(kPanelW, dpiScale_);
    const int hPx = ui::dip_to_px(kPanelH, dpiScale_);
    const int margin = ui::dip_to_px(10.0f, dpiScale_);

    // Anchor horizontally centered near tray click, clamped inside safe work area.
    int x = anchorPt.x - wPx / 2;
    if (x + wPx > work.right - margin) x = work.right - margin - wPx;
    if (x < work.left + margin) x = work.left + margin;

    // Anchor above bottom taskbar (or below top taskbar).
    const int workMidY = work.top + (work.bottom - work.top) / 2;
    int y = (anchorPt.y >= workMidY)
                ? (work.bottom - margin - hPx)
                : (work.top + margin);

    if (y + hPx > work.bottom - margin) y = work.bottom - margin - hPx;
    if (y < work.top + margin) y = work.top + margin;

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, wPx, hPx, SWP_NOACTIVATE);
}

QuickPanel::HitTarget QuickPanel::hit_test(float dipX, float dipY) const {
    if (pt_in_rect(kSettingsRect, dipX, dipY)) return HitTarget::Settings;

    if (pt_in_rect(mode_card_rect(0), dipX, dipY)) return HitTarget::ModeWindow;
    if (pt_in_rect(mode_card_rect(1), dipX, dipY)) return HitTarget::ModeMonitor;
    if (pt_in_rect(mode_card_rect(2), dipX, dipY)) return HitTarget::ModeRegion;

    for (size_t i = 0; i < kMaxRecents; ++i) {
        if (i < recents_.size() && pt_in_rect(thumb_slot_rect(i), dipX, dipY)) {
            return static_cast<HitTarget>(static_cast<int>(HitTarget::Thumb0) + static_cast<int>(i));
        }
    }

    if (!recents_.empty() && pt_in_rect(kLastFileRect, dipX, dipY)) return HitTarget::LastFile;
    if (pt_in_rect(kCtaRect, dipX, dipY)) return HitTarget::OpenGallery;

    return HitTarget::None;
}

void QuickPanel::trigger_action(HitTarget target) {
    QuickPanelAction action = QuickPanelAction::OpenGallery;
    std::wstring path;

    switch (target) {
        case HitTarget::Settings:
            action = QuickPanelAction::OpenSettings;
            break;
        case HitTarget::ModeWindow:
            action = QuickPanelAction::CaptureWindow;
            break;
        case HitTarget::ModeMonitor:
            action = QuickPanelAction::CaptureMonitor;
            break;
        case HitTarget::ModeRegion:
            action = QuickPanelAction::CaptureRegion;
            break;
        case HitTarget::Thumb0:
        case HitTarget::Thumb1:
        case HitTarget::Thumb2:
        case HitTarget::Thumb3:
        case HitTarget::Thumb4: {
            const size_t idx = static_cast<size_t>(static_cast<int>(target) - static_cast<int>(HitTarget::Thumb0));
            if (idx >= recents_.size()) return;
            action = QuickPanelAction::OpenRecent;
            path = recents_[idx].filePath;
            break;
        }
        case HitTarget::LastFile:
            if (recents_.empty()) return;
            action = QuickPanelAction::OpenRecent;
            path = recents_[0].filePath;
            break;
        case HitTarget::OpenGallery:
            action = QuickPanelAction::OpenGallery;
            break;
        case HitTarget::None:
        default:
            return;
    }

    // Always dismiss before invoking capture/navigation callbacks so the flyout
    // never blocks focus or shows up in the captured screenshot.
    hide();

    if (actionCb_) {
        actionCb_(actionCtx_, action, path);
    }
}

void QuickPanel::render() {
    if (!ensure_render_target()) return;

    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Scale(dpiScale_, dpiScale_));
    rt_->Clear(ui::kBgPanel);

    draw_header(brush_);
    draw_capture_modes(brush_);
    draw_recents_strip(brush_);
    draw_last_file_bar(brush_);
    draw_primary_cta(brush_);

    // Subtle inside hairline border for crisp definition on dark wallpapers.
    brush_->SetColor(ui::kBorderDefault);
    rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kPanelW - 0.5f, kPanelH - 0.5f), brush_, 1.0f);

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        release_render_resources();
    }
}

void QuickPanel::draw_header(ID2D1SolidColorBrush* brush) {
    // Colored K monogram brand tile (March 7th gradient #F4A7C1 -> #7DD3FC)
    const D2D1_ROUNDED_RECT brandTile = D2D1::RoundedRect(
        D2D1::RectF(kBrandX, kBrandY, kBrandX + kBrandSize, kBrandY + kBrandSize), 6.0f, 6.0f);
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(brandTile, brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(brandTile, brush, 1.0f);

    {
        const float pad = kBrandSize * 0.24f;
        const float lx = kBrandX + pad;
        const float ly = kBrandY + pad;
        const float ls = kBrandSize - pad * 2.0f;
        const float stemW = ls * 0.22f;
        brush->SetColor(ui::kTextPrimary);
        rt_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(lx, ly, lx + stemW, ly + ls), 0.9f, 0.9f), brush);

        const float midX = lx + stemW + ls * 0.14f;
        const float midY = ly + ls * 0.5f;
        const float armStroke = ls * 0.19f;
        D2D1_GRADIENT_STOP stops[2]{
            { 0.0f, ui::kAccentPink },
            { 1.0f, ui::kAccentBlue },
        };
        ID2D1GradientStopCollection* stopCol = nullptr;
        ID2D1LinearGradientBrush* gradBrush = nullptr;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &stopCol)) && stopCol) {
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(midX, ly),
                    D2D1::Point2F(lx + ls, ly + ls)),
                stopCol, &gradBrush);
        }
        if (gradBrush) {
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(lx + ls * 0.88f, ly + ls * 0.08f), gradBrush, armStroke, roundStroke_);
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(lx + ls * 0.88f, ly + ls * 0.92f), gradBrush, armStroke, roundStroke_);
            ui::safe_release(gradBrush);
            ui::safe_release(stopCol);
        } else {
            ui::safe_release(stopCol);
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(lx + ls * 0.88f, ly + ls * 0.08f), brush, armStroke, roundStroke_);
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(lx + ls * 0.88f, ly + ls * 0.92f), brush, armStroke, roundStroke_);
        }
    }

    // Title
    if (tfTitle_) {
        brush->SetColor(ui::kTextPrimary);
        const D2D1_RECT_F titleRect = D2D1::RectF(46.0f, 14.0f, 98.0f, 42.0f);
        rt_->DrawTextW(L"Kacha", 5, tfTitle_, titleRect, brush);
    }

    // WGC ON status pill
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(96.0f, 19.0f, 152.0f, 37.0f), 9.0f, 9.0f);
    brush->SetColor(ui::kBgSurface);
    rt_->FillRoundedRectangle(pill, brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(pill, brush, 1.0f);

    // Status dot inside pill
    brush->SetColor(ui::kAccentBlue);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(104.5f, 28.0f), 2.5f, 2.5f), brush);

    if (tfPill_) {
        brush->SetColor(ui::kTextSecondary);
        const D2D1_RECT_F pillTextRect = D2D1::RectF(109.0f, 19.0f, 149.0f, 37.0f);
        rt_->DrawTextW(L"WGC ON", 6, tfPill_, pillTextRect, brush);
    }

    // Settings icon button (26 x 26)
    const bool hover = (hoverTarget_ == HitTarget::Settings);
    const bool press = (pressedTarget_ == HitTarget::Settings);
    const D2D1_ROUNDED_RECT setRR = D2D1::RoundedRect(kSettingsRect, 7.0f, 7.0f);
    brush->SetColor(press ? ui::kBgSurface2 : (hover ? ui::kBgSurface : with_alpha(ui::kBgSurface, 0.0f)));
    rt_->FillRoundedRectangle(setRR, brush);
    if (hover || press) {
        brush->SetColor(ui::kBorderDefault);
        rt_->DrawRoundedRectangle(setRR, brush, 1.0f);
    }

    brush->SetColor(hover ? ui::kTextPrimary : ui::kTextSecondary);
    draw_icon_gear(brush,
        (kSettingsRect.left + kSettingsRect.right) * 0.5f,
        (kSettingsRect.top + kSettingsRect.bottom) * 0.5f,
        5.5f);

    // Divider below header
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(kPadX, kDividerY), D2D1::Point2F(kPanelW - kPadX, kDividerY), brush, 1.0f);
}

void QuickPanel::draw_capture_modes(ID2D1SolidColorBrush* brush) {
    struct ModeItem {
        const wchar_t* label;
        std::wstring hotkey;
        HitTarget target;
    };

    const ModeItem items[3] = {
        { L"Active Window", format_hotkey(cfg_.hotkeyWindow), HitTarget::ModeWindow },
        { L"Full Monitor",  format_hotkey(cfg_.hotkeyMonitor), HitTarget::ModeMonitor },
        { L"Region Crop",   format_hotkey(cfg_.hotkeyRegion), HitTarget::ModeRegion },
    };

    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F r = mode_card_rect(i);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 8.0f, 8.0f);
        const bool hover = (hoverTarget_ == items[i].target);
        const bool press = (pressedTarget_ == items[i].target);

        brush->SetColor(press ? with_alpha(ui::kAccentWhite, 0.14f) : (hover ? ui::kBgSurface2 : ui::kBgSurface));
        rt_->FillRoundedRectangle(rr, brush);

        brush->SetColor(hover ? with_alpha(ui::kTextSecondary, 0.7f) : ui::kBorderDefault);
        rt_->DrawRoundedRectangle(rr, brush, 1.0f);

        const float cx = (r.left + r.right) * 0.5f;
        const float iconCy = r.top + 22.0f;

        brush->SetColor(hover ? ui::kTextPrimary : ui::kTextSecondary);
        if (i == 0) draw_icon_window(brush, cx, iconCy, 16.0f);
        else if (i == 1) draw_icon_monitor(brush, cx, iconCy, 16.0f);
        else draw_icon_crop(brush, cx, iconCy, 15.0f);

        if (tfCardLabel_) {
            brush->SetColor(ui::kTextPrimary);
            const D2D1_RECT_F lblRect = D2D1::RectF(r.left + 4.0f, r.top + 35.0f, r.right - 4.0f, r.top + 52.0f);
            rt_->DrawTextW(items[i].label, static_cast<UINT32>(wcslen(items[i].label)), tfCardLabel_, lblRect, brush);
        }

        if (tfCardKey_) {
            brush->SetColor(ui::kTextMuted);
            const std::wstring& hk = items[i].hotkey;
            const D2D1_RECT_F hkRect = D2D1::RectF(r.left + 4.0f, r.top + 51.0f, r.right - 4.0f, r.top + 66.0f);
            rt_->DrawTextW(hk.c_str(), static_cast<UINT32>(hk.size()), tfCardKey_, hkRect, brush);
        }
    }
}

void QuickPanel::draw_recents_strip(ID2D1SolidColorBrush* brush) {
    if (tfEyebrow_) {
        brush->SetColor(ui::kTextMuted);
        const D2D1_RECT_F ebRect = D2D1::RectF(kPadX, kEyebrowY, kPadX + 180.0f, kEyebrowY + 16.0f);
        rt_->DrawTextW(L"RECENT CAPTURES", 15, tfEyebrow_, ebRect, brush);
    }

    if (tfCounter_) {
        wchar_t buf[32]{};
        const size_t n = (std::min)(recents_.size(), kMaxRecents);
        swprintf(buf, 32, L"%u / 5", static_cast<unsigned>(n));
        brush->SetColor(ui::kTextSecondary);
        const D2D1_RECT_F cntRect = D2D1::RectF(kPanelW - kPadX - 60.0f, kEyebrowY, kPanelW - kPadX, kEyebrowY + 16.0f);
        rt_->DrawTextW(buf, static_cast<UINT32>(wcslen(buf)), tfCounter_, cntRect, brush);
    }

    for (size_t i = 0; i < kMaxRecents; ++i) {
        const D2D1_RECT_F r = thumb_slot_rect(i);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, 6.0f, 6.0f);
        const bool hasCap = (i < recents_.size());
        const auto hitId = static_cast<HitTarget>(static_cast<int>(HitTarget::Thumb0) + static_cast<int>(i));
        const bool hover = hasCap && (hoverTarget_ == hitId);

        brush->SetColor(ui::kBgSurface);
        rt_->FillRoundedRectangle(rr, brush);

        if (hasCap && thumbs_[i].bitmap) {
            ID2D1RoundedRectangleGeometry* clipGeom = nullptr;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(rr, &clipGeom)) && clipGeom) {
                D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters();
                params.geometricMask = clipGeom;
                params.contentBounds = r;
                rt_->PushLayer(params, nullptr);
                draw_bitmap_cover(rt_, thumbs_[i].bitmap, r,
                    static_cast<float>(thumbs_[i].width),
                    static_cast<float>(thumbs_[i].height));
                rt_->PopLayer();
                ui::safe_release(clipGeom);
            } else {
                draw_bitmap_cover(rt_, thumbs_[i].bitmap, r,
                    static_cast<float>(thumbs_[i].width),
                    static_cast<float>(thumbs_[i].height));
            }
        }

        brush->SetColor(hover ? ui::kAccentWhite : ui::kBorderDefault);
        rt_->DrawRoundedRectangle(rr, brush, hover ? 1.5f : 1.0f);
    }
}

void QuickPanel::draw_last_file_bar(ID2D1SolidColorBrush* brush) {
    const bool hasCap = !recents_.empty();
    const bool hover = hasCap && (hoverTarget_ == HitTarget::LastFile);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(kLastFileRect, 7.0f, 7.0f);

    brush->SetColor(hover ? ui::kBgSurface2 : ui::kBgSurface);
    rt_->FillRoundedRectangle(rr, brush);
    brush->SetColor(hover ? with_alpha(ui::kTextSecondary, 0.7f) : ui::kBorderDefault);
    rt_->DrawRoundedRectangle(rr, brush, 1.0f);

    const float cy = (kLastFileRect.top + kLastFileRect.bottom) * 0.5f;
    brush->SetColor(hasCap ? ui::kAccentBlue : ui::kTextMuted);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kLastFileRect.left + 12.0f, cy), 2.5f, 2.5f), brush);

    std::wstring label = L"No captures yet";
    if (hasCap) {
        label = recents_[0].fileName.empty() ? recents_[0].filePath : recents_[0].fileName;
    }

    if (tfFile_) {
        brush->SetColor(hasCap ? ui::kTextPrimary : ui::kTextMuted);
        const D2D1_RECT_F textRect = D2D1::RectF(
            kLastFileRect.left + 22.0f, kLastFileRect.top,
            kLastFileRect.right - 46.0f, kLastFileRect.bottom);
        rt_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), tfFile_, textRect, brush);
    }

    // Format badge (PNG)
    const D2D1_ROUNDED_RECT badge = D2D1::RoundedRect(
        D2D1::RectF(kLastFileRect.right - 40.0f, cy - 8.5f, kLastFileRect.right - 8.0f, cy + 8.5f),
        4.0f, 4.0f);
    brush->SetColor(ui::kBgSurface2);
    rt_->FillRoundedRectangle(badge, brush);
    if (tfPill_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(L"PNG", 3, tfPill_, badge.rect, brush);
    }
}

void QuickPanel::draw_primary_cta(ID2D1SolidColorBrush* brush) {
    const bool hover = (hoverTarget_ == HitTarget::OpenGallery);
    const bool press = (pressedTarget_ == HitTarget::OpenGallery);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(kCtaRect, 8.0f, 8.0f);

    if (press) {
        brush->SetColor(ui::hex_to_d2d(0xD4D4D8));
    } else if (hover) {
        brush->SetColor(ui::hex_to_d2d(0xFFFFFF));
    } else {
        brush->SetColor(ui::kAccentWhite);
    }
    rt_->FillRoundedRectangle(rr, brush);

    if (tfCta_) {
        brush->SetColor(ui::kAccentInk);
        rt_->DrawTextW(L"Open Folder", 11, tfCta_, kCtaRect, brush);
    }
}

void QuickPanel::draw_icon_gear(ID2D1SolidColorBrush* brush, float cx, float cy, float r) {
    lucide::draw_paths(d2dFactory_, rt_, brush, cx, cy, r * 2.55f, 2.0f,
                       lucide::kSettings, static_cast<int>(sizeof(lucide::kSettings) / sizeof(lucide::kSettings[0])));
}

void QuickPanel::draw_icon_window(ID2D1SolidColorBrush* brush, float cx, float cy, float s) {
    const float hw = s * 0.5f;
    const float hh = s * 0.4f;
    const D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
        D2D1::RectF(cx - hw, cy - hh, cx + hw, cy + hh), 2.0f, 2.0f);
    rt_->DrawRoundedRectangle(frame, brush, 1.4f, roundStroke_);
    rt_->DrawLine(D2D1::Point2F(cx - hw, cy - hh + 4.0f), D2D1::Point2F(cx + hw, cy - hh + 4.0f), brush, 1.2f);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - hw + 3.0f, cy - hh + 2.0f), 0.7f, 0.7f), brush);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - hw + 5.5f, cy - hh + 2.0f), 0.7f, 0.7f), brush);
}

void QuickPanel::draw_icon_monitor(ID2D1SolidColorBrush* brush, float cx, float cy, float s) {
    const float hw = s * 0.52f;
    const float hh = s * 0.35f;
    const D2D1_ROUNDED_RECT screen = D2D1::RoundedRect(
        D2D1::RectF(cx - hw, cy - hh - 1.5f, cx + hw, cy + hh - 1.5f), 2.0f, 2.0f);
    rt_->DrawRoundedRectangle(screen, brush, 1.4f, roundStroke_);
    rt_->DrawLine(D2D1::Point2F(cx, cy + hh - 1.5f), D2D1::Point2F(cx, cy + hh + 2.5f), brush, 1.4f, roundStroke_);
    rt_->DrawLine(D2D1::Point2F(cx - 4.0f, cy + hh + 2.5f), D2D1::Point2F(cx + 4.0f, cy + hh + 2.5f), brush, 1.4f, roundStroke_);
}

void QuickPanel::draw_icon_crop(ID2D1SolidColorBrush* brush, float cx, float cy, float s) {
    const float h = s * 0.42f;
    const float t = s * 0.16f;
    // Top-left to bottom-right L shape
    rt_->DrawLine(D2D1::Point2F(cx - h, cy - h - t), D2D1::Point2F(cx - h, cy + h), brush, 1.4f, roundStroke_);
    rt_->DrawLine(D2D1::Point2F(cx - h, cy + h), D2D1::Point2F(cx + h + t, cy + h), brush, 1.4f, roundStroke_);
    // Bottom-right to top-left inverted L shape
    rt_->DrawLine(D2D1::Point2F(cx - h - t, cy - h), D2D1::Point2F(cx + h, cy - h), brush, 1.4f, roundStroke_);
    rt_->DrawLine(D2D1::Point2F(cx + h, cy - h), D2D1::Point2F(cx + h, cy + h + t), brush, 1.4f, roundStroke_);
}

} // namespace kacha
