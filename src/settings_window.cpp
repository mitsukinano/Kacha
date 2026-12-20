#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "settings_window.h"

#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "audio.h"
#include "resource_ids.h"
#include "ui_common.h"

namespace kacha {
namespace {

constexpr wchar_t kSettingsWindowClass[] = L"Kacha_NativeSettings_Wnd";
constexpr float kWinW = 760.0f;
constexpr float kWinH = 540.0f;
constexpr float kTitlebarH = 30.0f;
constexpr float kSidebarW = 196.0f;
constexpr float kHeaderH = 48.0f;
constexpr float kPadX = 20.0f;

constexpr float kCapBtnW = 38.0f;

constexpr int kEditExeId = 201;
constexpr int kEditFriendlyId = 202;

const wchar_t* const kNavLabels[7] = {
    L"General",
    L"Hotkeys",
    L"Storage",
    L"OSD Toast",
    L"Audio",
    L"Process Aliases",
    L"About",
};

const wchar_t* const kStyleLabels[3] = { L"Compact", L"Island", L"Edge Strip" };
const wchar_t* const kSizeLabels[3] = { L"Compact", L"Normal", L"Large" };
const wchar_t* const kCornerLabels[5] = { L"TL", L"TR", L"BL", L"BR", L"Top" };
const wchar_t* const kTemplateChips[4] = { L"{game}", L"{yyyy}{MM}{dd}", L"{HH}{mm}{ss}", L"{yyyy}-{MM}-{dd}" };

bool pt_in_rect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring trim_ws(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring browse_for_folder(HWND owner) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Select Kacha screenshot output folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return {};
    wchar_t path[MAX_PATH]{};
    std::wstring result;
    if (SHGetPathFromIDListW(pidl, path)) {
        result = path;
    }
    CoTaskMemFree(pidl);
    return result;
}

std::wstring browse_for_wav(HWND owner) {
    wchar_t buf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"WAV Audio (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return std::wstring(buf);
    }
    return {};
}

std::wstring make_template_preview(const Config& cfg) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wstring p = format_output_path(cfg, L"GenshinImpact", st, L"png");
    size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? p : p.substr(slash + 1);
}

std::wstring truncate_middle(const std::wstring& s, size_t maxLen) {
    if (s.size() <= maxLen || maxLen < 12) return s;
    const size_t keep = (maxLen - 3) / 2;
    return s.substr(0, keep) + L"..." + s.substr(s.size() - keep);
}

} // namespace

SettingsWindow::SettingsWindow() = default;

SettingsWindow::~SettingsWindow() {
    destroy();
    ui::safe_release(tfHero_);
    ui::safe_release(tfMono_);
    ui::safe_release(tfSmallCenter_);
    ui::safe_release(tfSmall_);
    ui::safe_release(tfBtnCenter_);
    ui::safe_release(tfBtn_);
    ui::safe_release(tfDesc_);
    ui::safe_release(tfLabel_);
    ui::safe_release(tfCardTitle_);
    ui::safe_release(tfHeading_);
    ui::safe_release(tfTitle_);
    ui::safe_release(dwriteFactory_);
    ui::safe_release(d2dFactory_);
}

void SettingsWindow::set_callbacks(const SettingsCallbacks& cbs) {
    cbs_ = cbs;
}

bool SettingsWindow::is_open() const {
    return hwnd_ != nullptr && IsWindow(hwnd_);
}

void SettingsWindow::update_config(const Config& cfg) {
    cfg_ = cfg;
    if (is_open()) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::destroy() {
    discard_device_resources();
    if (editFont_) {
        DeleteObject(editFont_);
        editFont_ = nullptr;
    }
    if (editBgBrush_) {
        DeleteObject(editBgBrush_);
        editBgBrush_ = nullptr;
    }
    editExe_ = nullptr;
    editFriendly_ = nullptr;
    if (hwnd_ && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    recordingHotkey_ = -1;
    draggingSlider_ = HitId::None;
}

bool SettingsWindow::open(HINSTANCE hInstance, HWND ownerHwnd, const Config& cfg, SettingsPage page) {
    hInstance_ = hInstance;
    ownerHwnd_ = ownerHwnd;
    cfg_ = cfg;
    page_ = page;
    recordingHotkey_ = -1;
    draggingSlider_ = HitId::None;

    if (is_open()) {
        if (IsIconic(hwnd_)) {
            ShowWindow(hwnd_, SW_RESTORE);
        }
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        sync_alias_inputs_visibility();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(ui::kBgWindowRef);
    wc.lpszClassName = kSettingsWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (wc.hbrBackground) DeleteObject(wc.hbrBackground);
        return false;
    }

    HMONITOR mon = MonitorFromWindow(ownerHwnd_ ? ownerHwnd_ : GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    RECT work = ui::get_safe_work_area(mon);
    scale_ = ui::get_dpi_scale(ownerHwnd_);
    const int pxW = ui::dip_to_px(kWinW, scale_);
    const int pxH = ui::dip_to_px(kWinH, scale_);
    const int pxX = work.left + ((work.right - work.left) - pxW) / 2;
    const int pxY = work.top + ((work.bottom - work.top) - pxH) / 2;

    // Frameless fixed-size window: NO WS_MAXIMIZEBOX, NO WS_THICKFRAME.
    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsWindowClass,
        L"Kacha · Settings",
        WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
        pxX, pxY, pxW, pxH,
        nullptr,
        nullptr,
        hInstance_,
        this);
    if (!hwnd) {
        return false;
    }

    ui::apply_dark_rounded_window(hwnd, true, true);
    ensure_alias_inputs();
    sync_alias_inputs_visibility();
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

void SettingsWindow::ensure_alias_inputs() {
    if (!hwnd_ || (editExe_ && editFriendly_)) return;

    if (!editBgBrush_) {
        editBgBrush_ = CreateSolidBrush(ui::hex_to_colorref(0x0B0B0C));
    }
    if (!editFont_) {
        editFont_ = CreateFontW(
            -ui::dip_to_px(12.0f, scale_), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    }

    const float px = kSidebarW + kPadX;
    const float py = kTitlebarH + kHeaderH + 16.0f;
    const float inputY = py + 34.0f;

    editExe_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        ui::dip_to_px(px + 20.0f, scale_),
        ui::dip_to_px(inputY + 6.0f, scale_),
        ui::dip_to_px(178.0f, scale_),
        ui::dip_to_px(18.0f, scale_),
        hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditExeId)),
        hInstance_, nullptr);

    editFriendly_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        ui::dip_to_px(px + 216.0f, scale_),
        ui::dip_to_px(inputY + 6.0f, scale_),
        ui::dip_to_px(196.0f, scale_),
        ui::dip_to_px(18.0f, scale_),
        hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditFriendlyId)),
        hInstance_, nullptr);

    if (editExe_ && editFont_) {
        SendMessageW(editExe_, WM_SETFONT, reinterpret_cast<WPARAM>(editFont_), TRUE);
        SendMessageW(editExe_, 0x1501 /*EM_SETCUEBANNER*/, TRUE, reinterpret_cast<LPARAM>(L"game.exe"));
    }
    if (editFriendly_ && editFont_) {
        SendMessageW(editFriendly_, WM_SETFONT, reinterpret_cast<WPARAM>(editFont_), TRUE);
        SendMessageW(editFriendly_, 0x1501 /*EM_SETCUEBANNER*/, TRUE, reinterpret_cast<LPARAM>(L"Display Name"));
    }
}

void SettingsWindow::sync_alias_inputs_visibility() {
    if (!editExe_ || !editFriendly_) return;
    const int cmd = (page_ == SettingsPage::Aliases) ? SW_SHOW : SW_HIDE;
    ShowWindow(editExe_, cmd);
    ShowWindow(editFriendly_, cmd);
}

bool SettingsWindow::ensure_resources() {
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

    auto make_tf = [&](IDWriteTextFormat*& out,
                       const wchar_t* font,
                       DWRITE_FONT_WEIGHT weight,
                       float size,
                       DWRITE_TEXT_ALIGNMENT halign = DWRITE_TEXT_ALIGNMENT_LEADING,
                       DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                       bool wrap = false) {
        if (out) return;
        dwriteFactory_->CreateTextFormat(
            font, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size, L"", &out);
        if (out) {
            out->SetTextAlignment(halign);
            out->SetParagraphAlignment(valign);
            out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };

    make_tf(tfTitle_, L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 11.5f);
    make_tf(tfHeading_, L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 15.0f);
    make_tf(tfCardTitle_, L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f);
    make_tf(tfLabel_, L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 12.5f);
    make_tf(tfDesc_, L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 10.8f,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    make_tf(tfBtn_, L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 11.5f);
    make_tf(tfBtnCenter_, L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 11.5f,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    make_tf(tfSmall_, L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 10.5f);
    make_tf(tfSmallCenter_, L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM, 10.5f,
            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    make_tf(tfMono_, L"Consolas", DWRITE_FONT_WEIGHT_NORMAL, 11.0f);
    make_tf(tfHero_, L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 20.0f);

    if (!rt_ && hwnd_) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
        rtp.dpiX = 96.0f * scale_;
        rtp.dpiY = 96.0f * scale_;
        D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp = D2D1::HwndRenderTargetProperties(
            hwnd_,
            D2D1::SizeU(
                static_cast<UINT32>((std::max)(1L, rc.right - rc.left)),
                static_cast<UINT32>((std::max)(1L, rc.bottom - rc.top))));
        if (FAILED(d2dFactory_->CreateHwndRenderTarget(rtp, hrtp, &rt_))) {
            return false;
        }
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    }
    return rt_ != nullptr;
}

void SettingsWindow::ensure_pfp_bitmap() {
    if (pfpBitmap_ || !rt_) return;

    HRSRC res = FindResourceW(hInstance_, MAKEINTRESOURCEW(IDR_GITHUB_PFP), RT_RCDATA);
    if (!res) return;
    HGLOBAL loaded = LoadResource(hInstance_, res);
    if (!loaded) return;
    const DWORD size = SizeofResource(hInstance_, res);
    const void* data = LockResource(loaded);
    if (!data || size == 0) return;

    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return;
    }

    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;

    if (SUCCEEDED(wic->CreateStream(&stream)) && stream &&
        SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(data)), size)) &&
        SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && frame &&
        SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        rt_->CreateBitmapFromWicBitmap(conv, nullptr, &pfpBitmap_);
    }

    ui::safe_release(conv);
    ui::safe_release(frame);
    ui::safe_release(decoder);
    ui::safe_release(stream);
    ui::safe_release(wic);
}

void SettingsWindow::discard_device_resources() {
    ui::safe_release(pfpBitmap_);
    ui::safe_release(rt_);
}

void SettingsWindow::add_hit(D2D1_RECT_F rc, HitId id, int index) {
    hits_.push_back(HitZone{ rc, id, index });
}

SettingsWindow::HitZone SettingsWindow::hit_test(float dipX, float dipY) const {
    for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i) {
        if (pt_in_rect(hits_[static_cast<size_t>(i)].rect, dipX, dipY)) {
            return hits_[static_cast<size_t>(i)];
        }
    }
    return HitZone{};
}

void SettingsWindow::emit_config_changed() {
    if (cbs_.on_config_changed) {
        cbs_.on_config_changed(cbs_.ctx, cfg_);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::render() {
    if (!ensure_resources()) return;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    rt_->Resize(D2D1::SizeU(
        static_cast<UINT32>((std::max)(1L, rc.right - rc.left)),
        static_cast<UINT32>((std::max)(1L, rc.bottom - rc.top))));

    hits_.clear();
    rt_->BeginDraw();
    rt_->Clear(ui::kBgWindow);

    ID2D1SolidColorBrush* brush = nullptr;
    rt_->CreateSolidColorBrush(ui::kTextPrimary, &brush);
    if (brush) {
        draw_titlebar(brush);
        draw_sidebar(brush);
        draw_content(brush);

        // Subtle outer border
        brush->SetColor(ui::kBorderDefault);
        rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kWinW - 0.5f, kWinH - 0.5f), brush, 1.0f);
        ui::safe_release(brush);
    }

    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

void SettingsWindow::draw_k_monogram(ID2D1SolidColorBrush* brush, float x, float y, float size, bool colored) {
    // Vertical stem (pure white)
    brush->SetColor(ui::kTextPrimary);
    const float stemW = size * 0.22f;
    rt_->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x, y, x + stemW, y + size), 1.0f, 1.0f), brush);

    const float midX = x + stemW + size * 0.14f;
    const float midY = y + size * 0.5f;
    const float armStroke = size * 0.18f;

    if (colored) {
        // March 7th gradient: pink (#F4A7C1) -> glacier blue (#7DD3FC)
        D2D1_GRADIENT_STOP stops[2]{
            { 0.0f, ui::kAccentPink },
            { 1.0f, ui::kAccentBlue },
        };
        ID2D1GradientStopCollection* stopCol = nullptr;
        ID2D1LinearGradientBrush* gradBrush = nullptr;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &stopCol)) && stopCol) {
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(midX, y),
                    D2D1::Point2F(x + size, y + size)),
                stopCol, &gradBrush);
        }
        if (gradBrush) {
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(x + size * 0.88f, y + size * 0.08f), gradBrush, armStroke);
            rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(x + size * 0.88f, y + size * 0.92f), gradBrush, armStroke);
            ui::safe_release(gradBrush);
            ui::safe_release(stopCol);
            return;
        }
        ui::safe_release(stopCol);
    }

    rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(x + size * 0.88f, y + size * 0.08f), brush, armStroke);
    rt_->DrawLine(D2D1::Point2F(midX, midY), D2D1::Point2F(x + size * 0.88f, y + size * 0.92f), brush, armStroke);
}

void SettingsWindow::draw_nav_icon(ID2D1SolidColorBrush* brush, int tabIndex, float cx, float cy, bool active) {
    brush->SetColor(active ? ui::kTextPrimary : ui::kTextMuted);
    constexpr float s = 1.35f;

    switch (tabIndex) {
    case 0: { // General (sliders)
        rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy - 3.5f), D2D1::Point2F(cx + 5.5f, cy - 3.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy + 0.5f), D2D1::Point2F(cx + 5.5f, cy + 0.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy + 4.5f), D2D1::Point2F(cx + 5.5f, cy + 4.5f), brush, s);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.0f, cy - 3.5f), 1.6f, 1.6f), brush);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.5f, cy + 0.5f), 1.6f, 1.6f), brush);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 1.0f, cy + 4.5f), 1.6f, 1.6f), brush);
        break;
    }
    case 1: { // Hotkeys (keyboard)
        rt_->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 6.0f, cy - 4.0f, cx + 6.0f, cy + 4.0f), 1.5f, 1.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 3.5f, cy - 1.5f), D2D1::Point2F(cx - 2.0f, cy - 1.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 0.5f, cy - 1.5f), D2D1::Point2F(cx + 1.0f, cy - 1.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx + 2.5f, cy - 1.5f), D2D1::Point2F(cx + 4.0f, cy - 1.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 3.0f, cy + 1.8f), D2D1::Point2F(cx + 3.0f, cy + 1.8f), brush, s);
        break;
    }
    case 2: { // Storage (hard-drive)
        rt_->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 5.5f, cy - 4.5f, cx + 5.5f, cy + 4.5f), 1.5f, 1.5f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy + 0.5f), D2D1::Point2F(cx + 5.5f, cy + 0.5f), brush, s);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.8f, cy + 2.5f), 0.9f, 0.9f), brush);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 0.0f, cy + 2.5f), 0.9f, 0.9f), brush);
        break;
    }
    case 3: { // OSD Toast (Lucide-style notification bell)
        ID2D1PathGeometry* geo = nullptr;
        if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreatePathGeometry(&geo)) && geo) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geo->Open(&sink)) && sink) {
                sink->BeginFigure(D2D1::Point2F(cx - 5.2f, cy + 2.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(cx - 3.8f, cy + 1.4f),
                    D2D1::Point2F(cx - 3.8f, cy - 0.6f),
                    D2D1::Point2F(cx - 3.6f, cy - 2.0f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(cx - 3.4f, cy - 4.5f),
                    D2D1::Point2F(cx - 1.9f, cy - 5.5f),
                    D2D1::Point2F(cx, cy - 5.5f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(cx + 1.9f, cy - 5.5f),
                    D2D1::Point2F(cx + 3.4f, cy - 4.5f),
                    D2D1::Point2F(cx + 3.6f, cy - 2.0f)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(cx + 3.8f, cy - 0.6f),
                    D2D1::Point2F(cx + 3.8f, cy + 1.4f),
                    D2D1::Point2F(cx + 5.2f, cy + 2.6f)));
                sink->AddLine(D2D1::Point2F(cx - 5.2f, cy + 2.6f));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                ui::safe_release(sink);
            }
            rt_->DrawGeometry(geo, brush, s);
            ui::safe_release(geo);
        }
        // Clapper dot below bell rim
        rt_->DrawLine(D2D1::Point2F(cx - 1.4f, cy + 4.8f), D2D1::Point2F(cx + 1.4f, cy + 4.8f), brush, s);
        break;
    }
    case 4: { // Audio (volume)
        rt_->DrawRectangle(D2D1::RectF(cx - 5.5f, cy - 2.0f, cx - 2.5f, cy + 2.0f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 2.5f, cy - 2.0f), D2D1::Point2F(cx + 1.0f, cy - 5.0f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 2.5f, cy + 2.0f), D2D1::Point2F(cx + 1.0f, cy + 5.0f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx + 1.0f, cy - 5.0f), D2D1::Point2F(cx + 1.0f, cy + 5.0f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx + 3.5f, cy - 2.2f), D2D1::Point2F(cx + 3.5f, cy + 2.2f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx + 5.6f, cy - 3.8f), D2D1::Point2F(cx + 5.6f, cy + 3.8f), brush, s);
        break;
    }
    case 5: { // Process Aliases (gamepad-like tag)
        rt_->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - 6.0f, cy - 3.6f, cx + 6.0f, cy + 3.6f), 3.0f, 3.0f), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 3.6f, cy), D2D1::Point2F(cx - 1.2f, cy), brush, s);
        rt_->DrawLine(D2D1::Point2F(cx - 2.4f, cy - 1.2f), D2D1::Point2F(cx - 2.4f, cy + 1.2f), brush, s);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.2f, cy - 0.9f), 0.85f, 0.85f), brush);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 3.6f, cy + 0.9f), 0.85f, 0.85f), brush);
        break;
    }
    case 6: { // About (info circle)
        rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 5.6f, 5.6f), brush, s);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.6f), 0.9f, 0.9f), brush);
        rt_->DrawLine(D2D1::Point2F(cx, cy - 0.6f), D2D1::Point2F(cx, cy + 3.1f), brush, s);
        break;
    }
    default:
        break;
    }
}

void SettingsWindow::draw_titlebar(ID2D1SolidColorBrush* brush) {
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRectangle(D2D1::RectF(0.0f, 0.0f, kWinW, kTitlebarH), brush);

    draw_k_monogram(brush, 12.0f, 8.0f, 14.0f, true);

    if (tfTitle_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(L"Kacha · Settings", 16, tfTitle_,
                       D2D1::RectF(32.0f, 0.0f, 260.0f, kTitlebarH), brush);
    }

    // Minimize button
    const D2D1_RECT_F minRc = D2D1::RectF(kWinW - kCapBtnW * 2.0f, 0.0f, kWinW - kCapBtnW, kTitlebarH);
    const int minIdx = static_cast<int>(hits_.size());
    add_hit(minRc, HitId::BtnMinimize);
    if (hoverIdx_ == minIdx) {
        brush->SetColor(ui::kBgSurface2);
        rt_->FillRectangle(minRc, brush);
    }
    brush->SetColor(hoverIdx_ == minIdx ? ui::kTextPrimary : ui::kTextSecondary);
    const float minCx = (minRc.left + minRc.right) * 0.5f;
    const float minCy = (minRc.top + minRc.bottom) * 0.5f;
    rt_->DrawLine(D2D1::Point2F(minCx - 5.0f, minCy), D2D1::Point2F(minCx + 5.0f, minCy), brush, 1.25f);

    // Close button (NO Maximize button)
    const D2D1_RECT_F closeRc = D2D1::RectF(kWinW - kCapBtnW, 0.0f, kWinW, kTitlebarH);
    const int closeIdx = static_cast<int>(hits_.size());
    add_hit(closeRc, HitId::BtnClose);
    if (hoverIdx_ == closeIdx) {
        brush->SetColor(ui::hex_to_d2d(0xB91C1C));
        rt_->FillRectangle(closeRc, brush);
    }
    brush->SetColor(hoverIdx_ == closeIdx ? ui::kTextPrimary : ui::kTextSecondary);
    const float clCx = (closeRc.left + closeRc.right) * 0.5f;
    const float clCy = (closeRc.top + closeRc.bottom) * 0.5f;
    rt_->DrawLine(D2D1::Point2F(clCx - 4.5f, clCy - 4.5f), D2D1::Point2F(clCx + 4.5f, clCy + 4.5f), brush, 1.25f);
    rt_->DrawLine(D2D1::Point2F(clCx + 4.5f, clCy - 4.5f), D2D1::Point2F(clCx - 4.5f, clCy + 4.5f), brush, 1.25f);

    // Bottom divider
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(0.0f, kTitlebarH - 0.5f), D2D1::Point2F(kWinW, kTitlebarH - 0.5f), brush, 1.0f);
}

void SettingsWindow::draw_sidebar(ID2D1SolidColorBrush* brush) {
    brush->SetColor(ui::kBgPanel);
    rt_->FillRectangle(D2D1::RectF(0.0f, kTitlebarH, kSidebarW, kWinH), brush);

    // Header (clean "Settings" only)
    if (tfHeading_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(L"Settings", 8, tfHeading_,
                       D2D1::RectF(14.0f, kTitlebarH, kSidebarW - 14.0f, kTitlebarH + kHeaderH), brush);
    }

    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(0.0f, kTitlebarH + kHeaderH - 0.5f), D2D1::Point2F(kSidebarW, kTitlebarH + kHeaderH - 0.5f), brush, 1.0f);

    // Nav tabs with Lucide-style icons
    float y = kTitlebarH + kHeaderH + 10.0f;
    for (int i = 0; i < 7; ++i) {
        const D2D1_RECT_F rc = D2D1::RectF(10.0f, y, kSidebarW - 10.0f, y + 32.0f);
        const int idx = static_cast<int>(hits_.size());
        add_hit(rc, HitId::NavTab, i);
        const bool active = (static_cast<int>(page_) == i);
        const bool hover = (hoverIdx_ == idx);

        if (active) {
            brush->SetColor(ui::kBgSurface);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush);
            brush->SetColor(ui::hex_to_d2d(0x3F3F46));
            rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush, 1.0f);
        } else if (hover) {
            brush->SetColor(ui::hex_to_d2d(0x1A1A1D));
            rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush);
        }

        draw_nav_icon(brush, i, rc.left + 18.0f, (rc.top + rc.bottom) * 0.5f, active || hover);

        if (tfBtn_) {
            brush->SetColor(active ? ui::kTextPrimary : (hover ? ui::kTextPrimary : ui::kTextSecondary));
            rt_->DrawTextW(kNavLabels[i], static_cast<UINT32>(wcslen(kNavLabels[i])), tfBtn_,
                           D2D1::RectF(rc.left + 34.0f, rc.top, rc.right - 8.0f, rc.bottom), brush);
        }
        y += 36.0f;
    }

    // Footer
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(0.0f, kWinH - 34.0f), D2D1::Point2F(kSidebarW, kWinH - 34.0f), brush, 1.0f);
    if (tfSmall_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(L"Saves to Kacha.ini", 18, tfSmall_,
                       D2D1::RectF(14.0f, kWinH - 34.0f, kSidebarW - 14.0f, kWinH), brush);
    }

    // Right divider
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(kSidebarW - 0.5f, kTitlebarH), D2D1::Point2F(kSidebarW - 0.5f, kWinH), brush, 1.0f);
}

void SettingsWindow::draw_content(ID2D1SolidColorBrush* brush) {
    const float cx = kSidebarW;
    const float cw = kWinW - kSidebarW;
    const float top = kTitlebarH;

    // Content header
    if (tfHeading_) {
        const wchar_t* heading = kNavLabels[static_cast<int>(page_)];
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(heading, static_cast<UINT32>(wcslen(heading)), tfHeading_,
                       D2D1::RectF(cx + kPadX, top, cx + cw - 160.0f, top + kHeaderH), brush);
    }

    if (page_ == SettingsPage::Osd) {
        draw_button(brush,
                    D2D1::RectF(cx + cw - kPadX - 122.0f, top + 10.0f, cx + cw - kPadX, top + 38.0f),
                    L"Test Notification", HitId::BtnTestOsd, true);
    } else if (page_ == SettingsPage::Audio) {
        draw_button(brush,
                    D2D1::RectF(cx + cw - kPadX - 96.0f, top + 10.0f, cx + cw - kPadX, top + 38.0f),
                    L"Test Sound", HitId::BtnTestSound, true);
    }

    brush->SetColor(ui::kBorderDefault);
    rt_->DrawLine(D2D1::Point2F(cx, top + kHeaderH - 0.5f), D2D1::Point2F(kWinW, top + kHeaderH - 0.5f), brush, 1.0f);

    const float px = cx + kPadX;
    const float py = top + kHeaderH + 16.0f;
    const float pw = cw - kPadX * 2.0f;

    switch (page_) {
    case SettingsPage::General: draw_page_general(brush, px, py, pw); break;
    case SettingsPage::Hotkeys: draw_page_hotkeys(brush, px, py, pw); break;
    case SettingsPage::Storage: draw_page_storage(brush, px, py, pw); break;
    case SettingsPage::Osd:     draw_page_osd(brush, px, py, pw); break;
    case SettingsPage::Audio:   draw_page_audio(brush, px, py, pw); break;
    case SettingsPage::Aliases: draw_page_aliases(brush, px, py, pw); break;
    case SettingsPage::About:   draw_page_about(brush, px, py, pw); break;
    }
}

void SettingsWindow::draw_card(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, const wchar_t* title) {
    brush->SetColor(ui::kBgPanel);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.0f, 8.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 8.0f, 8.0f), brush, 1.0f);

    if (title && tfCardTitle_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(title, static_cast<UINT32>(wcslen(title)), tfCardTitle_,
                       D2D1::RectF(rc.left + 14.0f, rc.top + 8.0f, rc.right - 14.0f, rc.top + 24.0f), brush);
    }
}

void SettingsWindow::draw_toggle_row(ID2D1SolidColorBrush* brush, float x, float y, float w,
                                     const wchar_t* label, const wchar_t* desc, bool checked, HitId id) {
    const float rowH = desc ? 42.0f : 30.0f;
    if (tfLabel_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), tfLabel_,
                       D2D1::RectF(x, y, x + w - 54.0f, y + (desc ? 21.0f : rowH)), brush);
    }
    if (desc && tfDesc_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(desc, static_cast<UINT32>(wcslen(desc)), tfDesc_,
                       D2D1::RectF(x, y + 19.0f, x + w - 54.0f, y + rowH), brush);
    }

    const float swW = 36.0f;
    const float swH = 20.0f;
    const float swX = x + w - swW;
    const float swY = y + (rowH - swH) * 0.5f;
    const D2D1_RECT_F swRc = D2D1::RectF(swX, swY, swX + swW, swY + swH);
    add_hit(swRc, id);

    brush->SetColor(checked ? ui::kAccentWhite : ui::kBgSurface2);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(swRc, 10.0f, 10.0f), brush);
    if (!checked) {
        brush->SetColor(ui::kBorderDefault);
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(swRc, 10.0f, 10.0f), brush, 1.0f);
    }

    const float thumbR = 7.0f;
    const float thumbCx = checked ? (swRc.right - 3.0f - thumbR) : (swRc.left + 3.0f + thumbR);
    const float thumbCy = (swRc.top + swRc.bottom) * 0.5f;
    brush->SetColor(checked ? ui::kAccentInk : ui::kTextMuted);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, thumbCy), thumbR, thumbR), brush);
}

void SettingsWindow::draw_button(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, const wchar_t* label,
                                 HitId id, bool primary, bool danger, int index) {
    const int idx = static_cast<int>(hits_.size());
    add_hit(rc, id, index);
    const bool hover = (hoverIdx_ == idx);
    const bool press = (pressedId_ == id && pressedIndex_ == index);

    if (primary) {
        brush->SetColor(press ? ui::hex_to_d2d(0xD4D4D8) : (hover ? ui::hex_to_d2d(0xFFFFFF) : ui::kAccentWhite));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush);
        if (tfBtnCenter_) {
            brush->SetColor(ui::kAccentInk);
            rt_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), tfBtnCenter_, rc, brush);
        }
        return;
    }

    if (danger) {
        brush->SetColor(press ? ui::hex_to_d2d(0x5B272A) : (hover ? ui::hex_to_d2d(0x4A2225) : ui::kDangerBg));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush);
        brush->SetColor(ui::kDangerBorder);
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush, 1.0f);
        if (tfBtnCenter_) {
            brush->SetColor(ui::kDangerText);
            rt_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), tfBtnCenter_, rc, brush);
        }
        return;
    }

    brush->SetColor(press ? ui::hex_to_d2d(0x323238) : (hover ? ui::kBgSurface2 : ui::kBgSurface));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush);
    brush->SetColor(hover ? ui::hex_to_d2d(0x46464F) : ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(rc, 6.0f, 6.0f), brush, 1.0f);
    if (tfBtnCenter_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), tfBtnCenter_, rc, brush);
    }
}

void SettingsWindow::draw_segmented(ID2D1SolidColorBrush* brush, float x, float y, float h,
                                    const wchar_t* const* labels, int count, int activeIdx, HitId id) {
    const float itemW = (count == 5) ? 40.0f : 68.0f;
    const float pad = 2.0f;
    const float totalW = itemW * static_cast<float>(count) + pad * 2.0f;
    const D2D1_RECT_F outer = D2D1::RectF(x, y, x + totalW, y + h);

    brush->SetColor(ui::kBgSurface);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(outer, 6.0f, 6.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(outer, 6.0f, 6.0f), brush, 1.0f);

    for (int i = 0; i < count; ++i) {
        const float ix = x + pad + static_cast<float>(i) * itemW;
        const D2D1_RECT_F irc = D2D1::RectF(ix, y + pad, ix + itemW, y + h - pad);
        const int hIdx = static_cast<int>(hits_.size());
        add_hit(irc, id, i);
        const bool active = (i == activeIdx);
        if (active) {
            brush->SetColor(ui::kAccentWhite);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(irc, 5.0f, 5.0f), brush);
        } else if (hoverIdx_ == hIdx) {
            brush->SetColor(ui::kBgSurface2);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(irc, 5.0f, 5.0f), brush);
        }
        if (tfSmallCenter_) {
            brush->SetColor(active ? ui::kAccentInk : ui::kTextSecondary);
            rt_->DrawTextW(labels[i], static_cast<UINT32>(wcslen(labels[i])), tfSmallCenter_, irc, brush);
        }
    }
}

void SettingsWindow::draw_slider(ID2D1SolidColorBrush* brush, D2D1_RECT_F rc, float frac, HitId id) {
    frac = std::clamp(frac, 0.0f, 1.0f);
    add_hit(D2D1::RectF(rc.left - 6.0f, rc.top - 6.0f, rc.right + 6.0f, rc.bottom + 6.0f), id);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float trackH = 4.0f;
    const D2D1_RECT_F track = D2D1::RectF(rc.left, cy - trackH * 0.5f, rc.right, cy + trackH * 0.5f);
    brush->SetColor(ui::kBgSurface2);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(track, 2.0f, 2.0f), brush);

    const float thumbX = rc.left + (rc.right - rc.left) * frac;
    const D2D1_RECT_F fill = D2D1::RectF(rc.left, cy - trackH * 0.5f, thumbX, cy + trackH * 0.5f);
    brush->SetColor(ui::kAccentWhite);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(fill, 2.0f, 2.0f), brush);

    brush->SetColor(ui::kAccentWhite);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), 6.0f, 6.0f), brush);
    brush->SetColor(ui::kAccentInk);
    rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), 6.0f, 6.0f), brush, 1.0f);
}

void SettingsWindow::draw_page_general(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 132.0f), L"STARTUP & BEHAVIOUR");
    draw_toggle_row(brush, x + 14.0f, y + 28.0f, w - 28.0f,
                    L"Run Kacha at Windows startup",
                    L"Uses Task Scheduler with zero UAC prompt.",
                    cfg_.runAtStartup, HitId::TogStartup);
    brush->SetColor(ui::hex_to_d2d(0x232328));
    rt_->DrawLine(D2D1::Point2F(x + 14.0f, y + 76.0f), D2D1::Point2F(x + w - 14.0f, y + 76.0f), brush, 1.0f);
    draw_toggle_row(brush, x + 14.0f, y + 82.0f, w - 28.0f,
                    L"Auto-copy screenshot to clipboard",
                    L"Immediately copy every capture as an image.",
                    cfg_.autoCopyClipboard, HitId::TogAutoCopy);

    const float c2y = y + 148.0f;
    draw_card(brush, D2D1::RectF(x, c2y, x + w, c2y + 78.0f), L"PORTABLE CONFIG (KACHA.INI)");
    draw_button(brush, D2D1::RectF(x + 14.0f, c2y + 34.0f, x + 158.0f, c2y + 64.0f),
                L"Open Config Folder", HitId::BtnOpenIniFolder);
    draw_button(brush, D2D1::RectF(x + 168.0f, c2y + 34.0f, x + 292.0f, c2y + 64.0f),
                L"Reset Defaults", HitId::BtnResetDefaults, false, true);
}

void SettingsWindow::draw_page_hotkeys(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 186.0f), L"GLOBAL CAPTURE HOTKEYS");

    const wchar_t* names[3] = { L"Active Window (WGC)", L"Full Monitor", L"Region Crop" };
    const wchar_t* descs[3] = {
        L"Clean per-window capture excluding overlays.",
        L"Capture the monitor containing the cursor.",
        L"Drag to select a custom region on screen.",
    };
    const HotkeySpec specs[3] = { cfg_.hotkeyWindow, cfg_.hotkeyMonitor, cfg_.hotkeyRegion };
    const HitId ids[3] = { HitId::HkWindow, HitId::HkMonitor, HitId::HkRegion };

    float ry = y + 30.0f;
    for (int i = 0; i < 3; ++i) {
        if (tfLabel_) {
            brush->SetColor(ui::kTextPrimary);
            rt_->DrawTextW(names[i], static_cast<UINT32>(wcslen(names[i])), tfLabel_,
                           D2D1::RectF(x + 14.0f, ry, x + w - 160.0f, ry + 20.0f), brush);
        }
        if (tfDesc_) {
            brush->SetColor(ui::kTextMuted);
            rt_->DrawTextW(descs[i], static_cast<UINT32>(wcslen(descs[i])), tfDesc_,
                           D2D1::RectF(x + 14.0f, ry + 18.0f, x + w - 160.0f, ry + 38.0f), brush);
        }

        const bool rec = (recordingHotkey_ == i);
        const std::wstring text = rec ? L"Press keys..." : format_hotkey(specs[i]);
        const D2D1_RECT_F brc = D2D1::RectF(x + w - 134.0f, ry + 4.0f, x + w - 14.0f, ry + 34.0f);
        draw_button(brush, brc, text.c_str(), ids[i], rec);

        if (i < 2) {
            brush->SetColor(ui::hex_to_d2d(0x232328));
            rt_->DrawLine(D2D1::Point2F(x + 14.0f, ry + 46.0f), D2D1::Point2F(x + w - 14.0f, ry + 46.0f), brush, 1.0f);
        }
        ry += 52.0f;
    }

    auto same = [](const HotkeySpec& a, const HotkeySpec& b) {
        return a.vk != 0 && a.modifiers == b.modifiers && a.vk == b.vk;
    };
    const bool conflict = same(cfg_.hotkeyWindow, cfg_.hotkeyMonitor) ||
                          same(cfg_.hotkeyWindow, cfg_.hotkeyRegion) ||
                          same(cfg_.hotkeyMonitor, cfg_.hotkeyRegion);
    if (conflict && tfDesc_) {
        brush->SetColor(ui::kDangerText);
        rt_->DrawTextW(L"Warning: Two or more hotkeys share the same shortcut.", 53, tfDesc_,
                       D2D1::RectF(x + 4.0f, y + 196.0f, x + w, y + 220.0f), brush);
    } else if (tfDesc_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(L"Click a shortcut button and press your new key combo. Press Esc to cancel.", 75, tfDesc_,
                       D2D1::RectF(x + 4.0f, y + 196.0f, x + w, y + 220.0f), brush);
    }
}

void SettingsWindow::draw_page_storage(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 150.0f), L"OUTPUT FOLDER");
    const std::wstring root = cfg_.outputRoot.empty() ? get_default_output_root() : cfg_.outputRoot;
    const std::wstring disp = truncate_middle(root, 48);

    const D2D1_RECT_F pathBox = D2D1::RectF(x + 14.0f, y + 32.0f, x + w - 14.0f, y + 60.0f);
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(pathBox, 6.0f, 6.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(pathBox, 6.0f, 6.0f), brush, 1.0f);
    if (tfMono_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(disp.c_str(), static_cast<UINT32>(disp.size()), tfMono_,
                       D2D1::RectF(pathBox.left + 10.0f, pathBox.top, pathBox.right - 10.0f, pathBox.bottom), brush);
    }

    draw_button(brush, D2D1::RectF(x + 14.0f, y + 68.0f, x + 114.0f, y + 96.0f),
                L"Browse...", HitId::BtnBrowseFolder);
    draw_button(brush, D2D1::RectF(x + 122.0f, y + 68.0f, x + 232.0f, y + 96.0f),
                L"Open Folder", HitId::BtnOpenOutputFolder);

    draw_toggle_row(brush, x + 14.0f, y + 106.0f, w - 28.0f,
                    L"Create per-game subfolders",
                    nullptr, cfg_.perGameSubfolder, HitId::TogPerGameSub);

    const float c2y = y + 166.0f;
    draw_card(brush, D2D1::RectF(x, c2y, x + w, c2y + 130.0f), L"FILENAME TEMPLATE");
    const D2D1_RECT_F tplBox = D2D1::RectF(x + 14.0f, c2y + 32.0f, x + w - 14.0f, c2y + 60.0f);
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(tplBox, 6.0f, 6.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(tplBox, 6.0f, 6.0f), brush, 1.0f);
    if (tfMono_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(cfg_.filenameTemplate.c_str(), static_cast<UINT32>(cfg_.filenameTemplate.size()), tfMono_,
                       D2D1::RectF(tplBox.left + 10.0f, tplBox.top, tplBox.right - 10.0f, tplBox.bottom), brush);
    }

    float chipX = x + 14.0f;
    for (int i = 0; i < 4; ++i) {
        const float cw = (i == 0) ? 62.0f : ((i == 3) ? 116.0f : 96.0f);
        draw_button(brush, D2D1::RectF(chipX, c2y + 68.0f, chipX + cw, c2y + 94.0f),
                    kTemplateChips[i], HitId::ChipTemplate, false, false, i);
        chipX += cw + 8.0f;
    }

    const std::wstring preview = L"Preview: " + make_template_preview(cfg_);
    if (tfSmall_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(preview.c_str(), static_cast<UINT32>(preview.size()), tfSmall_,
                       D2D1::RectF(x + 14.0f, c2y + 100.0f, x + w - 14.0f, c2y + 122.0f), brush);
    }
}

void SettingsWindow::draw_osd_preview(ID2D1SolidColorBrush* brush, D2D1_RECT_F box) {
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(box, 8.0f, 8.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(box, 8.0f, 8.0f), brush, 1.0f);

    const float pw = (cfg_.osdStyle == OsdStyle::DynamicIsland) ? 168.0f : 196.0f;
    const float ph = (cfg_.osdStyle == OsdStyle::DynamicIsland) ? 28.0f : 48.0f;
    const float margin = 12.0f;
    float ox = box.right - pw - margin;
    float oy = box.bottom - ph - margin;

    switch (cfg_.osdCorner) {
    case OsdCorner::TopLeft:     ox = box.left + margin; oy = box.top + margin; break;
    case OsdCorner::TopRight:    ox = box.right - pw - margin; oy = box.top + margin; break;
    case OsdCorner::BottomLeft:  ox = box.left + margin; oy = box.bottom - ph - margin; break;
    case OsdCorner::BottomRight: ox = box.right - pw - margin; oy = box.bottom - ph - margin; break;
    case OsdCorner::TopCenter:   ox = (box.left + box.right - pw) * 0.5f; oy = box.top + margin; break;
    }

    const D2D1_RECT_F orc = D2D1::RectF(ox, oy, ox + pw, oy + ph);
    const float rad = (cfg_.osdStyle == OsdStyle::DynamicIsland) ? 14.0f : 8.0f;
    brush->SetColor(ui::kBgPanel);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(orc, rad, rad), brush);
    brush->SetColor(ui::hex_to_d2d(0x3F3F46));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(orc, rad, rad), brush, 1.0f);

    if (cfg_.osdStyle == OsdStyle::EdgeAccentStrip) {
        D2D1_GRADIENT_STOP stops[2]{ { 0.0f, ui::kAccentPink }, { 1.0f, ui::kAccentBlue } };
        ID2D1GradientStopCollection* stopCol = nullptr;
        ID2D1LinearGradientBrush* grad = nullptr;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &stopCol)) && stopCol) {
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(orc.left, orc.top),
                    D2D1::Point2F(orc.left, orc.bottom)),
                stopCol, &grad);
        }
        if (grad) {
            rt_->FillRectangle(D2D1::RectF(orc.left + 1.0f, orc.top + 6.0f, orc.left + 4.0f, orc.bottom - 6.0f), grad);
            ui::safe_release(grad);
        } else {
            brush->SetColor(ui::kAccentWhite);
            rt_->FillRectangle(D2D1::RectF(orc.left + 1.0f, orc.top + 6.0f, orc.left + 4.0f, orc.bottom - 6.0f), brush);
        }
        ui::safe_release(stopCol);
    }

    if (cfg_.osdStyle == OsdStyle::DynamicIsland) {
        if (tfSmall_) {
            brush->SetColor(ui::kTextPrimary);
            rt_->DrawTextW(L"Screenshot Saved", 16, tfSmall_,
                           D2D1::RectF(orc.left + 14.0f, orc.top, orc.right - 36.0f, orc.bottom), brush);
            if (cfg_.osdBurstStack) {
                brush->SetColor(ui::kTextMuted);
                rt_->DrawTextW(L"x3", 2, tfSmall_,
                               D2D1::RectF(orc.right - 26.0f, orc.top, orc.right - 8.0f, orc.bottom), brush);
            }
        }
    } else {
        const D2D1_RECT_F thumb = D2D1::RectF(orc.left + 10.0f, orc.top + 10.0f, orc.left + 54.0f, orc.bottom - 10.0f);
        brush->SetColor(ui::kBgSurface2);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(thumb, 4.0f, 4.0f), brush);
        if (tfSmall_) {
            brush->SetColor(ui::kTextPrimary);
            rt_->DrawTextW(L"Screenshot Saved", 16, tfSmall_,
                           D2D1::RectF(orc.left + 62.0f, orc.top + 8.0f, orc.right - 10.0f, orc.top + 26.0f), brush);
            brush->SetColor(ui::kTextMuted);
            rt_->DrawTextW(L"WGC Clean · PNG", 15, tfSmall_,
                           D2D1::RectF(orc.left + 62.0f, orc.top + 24.0f, orc.right - 10.0f, orc.bottom - 8.0f), brush);
        }
    }
}

void SettingsWindow::draw_page_osd(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 162.0f), L"BEHAVIOUR");
    draw_toggle_row(brush, x + 14.0f, y + 26.0f, w - 28.0f,
                    L"Enable OSD notification", nullptr, cfg_.osdEnabled, HitId::TogOsdEnabled);
    draw_toggle_row(brush, x + 14.0f, y + 58.0f, w - 28.0f,
                    L"Click-through when idle", nullptr, cfg_.osdClickThroughIdle, HitId::TogClickThrough);
    draw_toggle_row(brush, x + 14.0f, y + 90.0f, w - 28.0f,
                    L"Burst stack mode (xN)", nullptr, cfg_.osdBurstStack, HitId::TogBurstStack);
    draw_toggle_row(brush, x + 14.0f, y + 122.0f, w - 28.0f,
                    L"Slide animation", nullptr, cfg_.osdAnimate, HitId::TogAnimate);

    const float c2y = y + 174.0f;
    draw_card(brush, D2D1::RectF(x, c2y, x + w, c2y + 256.0f), L"STYLE & POSITION");

    if (tfLabel_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(L"Style", 5, tfLabel_, D2D1::RectF(x + 14.0f, c2y + 28.0f, x + 120.0f, c2y + 54.0f), brush);
        rt_->DrawTextW(L"Size", 4, tfLabel_, D2D1::RectF(x + 14.0f, c2y + 62.0f, x + 120.0f, c2y + 88.0f), brush);
        rt_->DrawTextW(L"Corner", 6, tfLabel_, D2D1::RectF(x + 14.0f, c2y + 96.0f, x + 120.0f, c2y + 122.0f), brush);
        rt_->DrawTextW(L"Duration", 8, tfLabel_, D2D1::RectF(x + 14.0f, c2y + 132.0f, x + 120.0f, c2y + 158.0f), brush);
    }

    draw_segmented(brush, x + w - 14.0f - 208.0f, c2y + 28.0f, 26.0f,
                   kStyleLabels, 3, static_cast<int>(cfg_.osdStyle), HitId::SegStyle);
    draw_segmented(brush, x + w - 14.0f - 208.0f, c2y + 62.0f, 26.0f,
                   kSizeLabels, 3, static_cast<int>(cfg_.osdSize), HitId::SegSize);
    draw_segmented(brush, x + w - 14.0f - 204.0f, c2y + 96.0f, 26.0f,
                   kCornerLabels, 5, static_cast<int>(cfg_.osdCorner), HitId::SegCorner);

    durSliderRect_ = D2D1::RectF(x + w - 14.0f - 204.0f, c2y + 136.0f, x + w - 62.0f, c2y + 154.0f);
    const float durFrac = static_cast<float>(cfg_.osdDurationMs - 1500) / 6500.0f;
    draw_slider(brush, durSliderRect_, durFrac, HitId::DurSlider);
    wchar_t durBuf[32]{};
    swprintf(durBuf, 32, L"%.1fs", static_cast<double>(cfg_.osdDurationMs) / 1000.0);
    if (tfMono_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(durBuf, static_cast<UINT32>(wcslen(durBuf)), tfMono_,
                       D2D1::RectF(x + w - 54.0f, c2y + 132.0f, x + w - 12.0f, c2y + 158.0f), brush);
    }

    // Properly sized preview box so every OSD style fits cleanly inside!
    draw_osd_preview(brush, D2D1::RectF(x + 14.0f, c2y + 168.0f, x + w - 14.0f, c2y + 242.0f));
}

void SettingsWindow::draw_page_audio(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 190.0f), L"SHUTTER SOUND");
    draw_toggle_row(brush, x + 14.0f, y + 28.0f, w - 28.0f,
                    L"Enable shutter sound",
                    L"Plays a subtle audio cue on capture.",
                    cfg_.shutterEnabled, HitId::TogShutterEnabled);

    brush->SetColor(ui::hex_to_d2d(0x232328));
    rt_->DrawLine(D2D1::Point2F(x + 14.0f, y + 78.0f), D2D1::Point2F(x + w - 14.0f, y + 78.0f), brush, 1.0f);

    if (tfLabel_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(L"Volume", 6, tfLabel_, D2D1::RectF(x + 14.0f, y + 86.0f, x + 120.0f, y + 114.0f), brush);
    }
    volSliderRect_ = D2D1::RectF(x + w - 220.0f, y + 91.0f, x + w - 62.0f, y + 109.0f);
    draw_slider(brush, volSliderRect_, static_cast<float>(cfg_.shutterVolume) / 100.0f, HitId::VolSlider);
    wchar_t volBuf[16]{};
    swprintf(volBuf, 16, L"%d%%", cfg_.shutterVolume);
    if (tfMono_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(volBuf, static_cast<UINT32>(wcslen(volBuf)), tfMono_,
                       D2D1::RectF(x + w - 54.0f, y + 86.0f, x + w - 12.0f, y + 114.0f), brush);
    }

    const std::wstring wavLabel = cfg_.shutterWavPath.empty()
                                      ? L"Built-in shutter sound"
                                      : truncate_middle(cfg_.shutterWavPath, 42);
    if (tfSmall_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(wavLabel.c_str(), static_cast<UINT32>(wavLabel.size()), tfSmall_,
                       D2D1::RectF(x + 14.0f, y + 120.0f, x + w - 14.0f, y + 140.0f), brush);
    }

    draw_button(brush, D2D1::RectF(x + 14.0f, y + 146.0f, x + 146.0f, y + 174.0f),
                L"Choose .wav...", HitId::BtnBrowseWav);
    draw_button(brush, D2D1::RectF(x + 154.0f, y + 146.0f, x + 280.0f, y + 174.0f),
                L"Use Built-in", HitId::BtnClearWav);
}

void SettingsWindow::draw_page_aliases(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 80.0f), L"ADD PROCESS ALIAS");

    // Dark rounded frames around the two native EDIT child boxes
    const D2D1_RECT_F exeFrame = D2D1::RectF(x + 14.0f, y + 34.0f, x + 204.0f, y + 64.0f);
    const D2D1_RECT_F nameFrame = D2D1::RectF(x + 210.0f, y + 34.0f, x + 418.0f, y + 64.0f);
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(exeFrame, 6.0f, 6.0f), brush);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(nameFrame, 6.0f, 6.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(exeFrame, 6.0f, 6.0f), brush, 1.0f);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(nameFrame, 6.0f, 6.0f), brush, 1.0f);

    draw_button(brush, D2D1::RectF(x + 426.0f, y + 34.0f, x + w - 14.0f, y + 64.0f),
                L"Add Alias", HitId::BtnAddAlias, true);

    const float listY = y + 96.0f;
    const float listH = 312.0f;
    draw_card(brush, D2D1::RectF(x, listY, x + w, listY + listH), L"SAVED ALIASES");

    if (cfg_.gameAliases.empty()) {
        if (tfDesc_) {
            brush->SetColor(ui::kTextMuted);
            rt_->DrawTextW(L"No process aliases yet. Map an executable like GenshinImpact.exe to a friendly folder name.",
                           89, tfDesc_,
                           D2D1::RectF(x + 14.0f, listY + 40.0f, x + w - 14.0f, listY + 90.0f), brush);
        }
        return;
    }

    float ry = listY + 32.0f;
    const int maxRows = 7;
    const int count = (std::min)(static_cast<int>(cfg_.gameAliases.size()), maxRows);
    for (int i = 0; i < count; ++i) {
        const auto& a = cfg_.gameAliases[static_cast<size_t>(i)];
        if (tfMono_) {
            brush->SetColor(ui::kTextSecondary);
            rt_->DrawTextW(a.exeName.c_str(), static_cast<UINT32>(a.exeName.size()), tfMono_,
                           D2D1::RectF(x + 14.0f, ry, x + 210.0f, ry + 32.0f), brush);
        }
        if (tfLabel_) {
            brush->SetColor(ui::kTextPrimary);
            rt_->DrawTextW(a.friendlyName.c_str(), static_cast<UINT32>(a.friendlyName.size()), tfLabel_,
                           D2D1::RectF(x + 218.0f, ry, x + w - 92.0f, ry + 32.0f), brush);
        }
        draw_button(brush, D2D1::RectF(x + w - 82.0f, ry + 4.0f, x + w - 14.0f, ry + 28.0f),
                    L"Remove", HitId::BtnRemoveAlias, false, true, i);

        if (i + 1 < count) {
            brush->SetColor(ui::hex_to_d2d(0x232328));
            rt_->DrawLine(D2D1::Point2F(x + 14.0f, ry + 34.0f), D2D1::Point2F(x + w - 14.0f, ry + 34.0f), brush, 1.0f);
        }
        ry += 38.0f;
    }
}

void SettingsWindow::draw_page_about(ID2D1SolidColorBrush* brush, float x, float y, float w) {
    ensure_pfp_bitmap();
    draw_card(brush, D2D1::RectF(x, y, x + w, y + 206.0f), nullptr);

    // Colored K tile (March 7th gradient #F4A7C1 -> #7DD3FC)
    const D2D1_RECT_F tile = D2D1::RectF(x + 20.0f, y + 20.0f, x + 76.0f, y + 76.0f);
    brush->SetColor(ui::kBgCanvas);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(tile, 14.0f, 14.0f), brush);
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(tile, 14.0f, 14.0f), brush, 1.0f);
    draw_k_monogram(brush, x + 32.0f, y + 32.0f, 32.0f, true);

    if (tfHero_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(L"Kacha  カシャ", 11, tfHero_,
                       D2D1::RectF(x + 92.0f, y + 22.0f, x + w - 20.0f, y + 50.0f), brush);
    }
    if (tfDesc_) {
        brush->SetColor(ui::kTextSecondary);
        rt_->DrawTextW(L"v0.1.0 · C++20 / Direct2D / WGC", 31, tfDesc_,
                       D2D1::RectF(x + 92.0f, y + 50.0f, x + w - 20.0f, y + 70.0f), brush);
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(L"Clean per-window game screenshot utility. Zero DLL injection.",
                       59, tfDesc_,
                       D2D1::RectF(x + 20.0f, y + 92.0f, x + w - 20.0f, y + 124.0f), brush);
    }

    brush->SetColor(ui::hex_to_d2d(0x232328));
    rt_->DrawLine(D2D1::Point2F(x + 20.0f, y + 136.0f), D2D1::Point2F(x + w - 20.0f, y + 136.0f), brush, 1.0f);

    // Circular GitHub avatar
    const float avSize = 38.0f;
    const float avX = x + 20.0f;
    const float avY = y + 150.0f;
    const D2D1_ELLIPSE avEllipse = D2D1::Ellipse(
        D2D1::Point2F(avX + avSize * 0.5f, avY + avSize * 0.5f),
        avSize * 0.5f, avSize * 0.5f);

    if (pfpBitmap_) {
        ID2D1BitmapBrush* bmBrush = nullptr;
        if (SUCCEEDED(rt_->CreateBitmapBrush(pfpBitmap_, &bmBrush)) && bmBrush) {
            const D2D1_SIZE_F bs = pfpBitmap_->GetSize();
            if (bs.width > 0.0f && bs.height > 0.0f) {
                const float sx = avSize / bs.width;
                const float sy = avSize / bs.height;
                bmBrush->SetTransform(
                    D2D1::Matrix3x2F::Scale(sx, sy) *
                    D2D1::Matrix3x2F::Translation(avX, avY));
            }
            bmBrush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            rt_->FillEllipse(avEllipse, bmBrush);
            ui::safe_release(bmBrush);
        }
    } else {
        brush->SetColor(ui::kBgSurface2);
        rt_->FillEllipse(avEllipse, brush);
    }
    brush->SetColor(ui::kBorderDefault);
    rt_->DrawEllipse(avEllipse, brush, 1.0f);

    if (tfLabel_) {
        brush->SetColor(ui::kTextPrimary);
        rt_->DrawTextW(L"@mitsukinano", 12, tfLabel_,
                       D2D1::RectF(avX + avSize + 12.0f, avY + 1.0f, x + w - 210.0f, avY + 21.0f), brush);
    }
    if (tfSmall_) {
        brush->SetColor(ui::kTextMuted);
        rt_->DrawTextW(L"github.com/mitsukinano/kacha", 28, tfSmall_,
                       D2D1::RectF(avX + avSize + 12.0f, avY + 20.0f, x + w - 210.0f, avY + 38.0f), brush);
    }

    draw_button(brush, D2D1::RectF(x + w - 208.0f, avY + 5.0f, x + w - 114.0f, avY + 33.0f),
                L"Open Repo", HitId::BtnOpenRepo, true);
    draw_button(brush, D2D1::RectF(x + w - 106.0f, avY + 5.0f, x + w - 20.0f, avY + 33.0f),
                L"GitHub", HitId::BtnOpenGithub);
}

void SettingsWindow::handle_click(const HitZone& hit) {
    switch (hit.id) {
    case HitId::BtnMinimize:
        ShowWindow(hwnd_, SW_MINIMIZE);
        return;
    case HitId::BtnClose:
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return;
    case HitId::NavTab:
        if (hit.index >= 0 && hit.index <= 6) {
            page_ = static_cast<SettingsPage>(hit.index);
            recordingHotkey_ = -1;
            sync_alias_inputs_visibility();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return;

    // General
    case HitId::TogStartup:
        cfg_.runAtStartup = !cfg_.runAtStartup;
        set_startup_task_enabled(cfg_.runAtStartup);
        emit_config_changed();
        return;
    case HitId::TogAutoCopy:
        cfg_.autoCopyClipboard = !cfg_.autoCopyClipboard;
        emit_config_changed();
        return;
    case HitId::BtnOpenIniFolder:
        ui::reveal_in_explorer(get_default_ini_path());
        return;
    case HitId::BtnResetDefaults:
        if (cbs_.on_reset_config) {
            cbs_.on_reset_config(cbs_.ctx);
        }
        return;

    // Hotkeys
    case HitId::HkWindow:  recordingHotkey_ = 0; InvalidateRect(hwnd_, nullptr, FALSE); return;
    case HitId::HkMonitor: recordingHotkey_ = 1; InvalidateRect(hwnd_, nullptr, FALSE); return;
    case HitId::HkRegion:  recordingHotkey_ = 2; InvalidateRect(hwnd_, nullptr, FALSE); return;

    // Storage
    case HitId::BtnBrowseFolder: {
        std::wstring chosen = browse_for_folder(hwnd_);
        if (!chosen.empty()) {
            cfg_.outputRoot = chosen;
            emit_config_changed();
        }
        return;
    }
    case HitId::BtnOpenOutputFolder: {
        const std::wstring root = cfg_.outputRoot.empty() ? get_default_output_root() : cfg_.outputRoot;
        CreateDirectoryW(root.c_str(), nullptr);
        ui::open_file_shell(root);
        return;
    }
    case HitId::TogPerGameSub:
        cfg_.perGameSubfolder = !cfg_.perGameSubfolder;
        emit_config_changed();
        return;
    case HitId::ChipTemplate:
        if (hit.index >= 0 && hit.index < 4) {
            if (!cfg_.filenameTemplate.empty() && cfg_.filenameTemplate.back() != L'_') {
                cfg_.filenameTemplate += L"_";
            }
            cfg_.filenameTemplate += kTemplateChips[hit.index];
            emit_config_changed();
        }
        return;

    // OSD
    case HitId::BtnTestOsd:
        if (cbs_.on_test_osd) cbs_.on_test_osd(cbs_.ctx, cfg_);
        return;
    case HitId::TogOsdEnabled:
        cfg_.osdEnabled = !cfg_.osdEnabled;
        emit_config_changed();
        return;
    case HitId::TogClickThrough:
        cfg_.osdClickThroughIdle = !cfg_.osdClickThroughIdle;
        emit_config_changed();
        return;
    case HitId::TogBurstStack:
        cfg_.osdBurstStack = !cfg_.osdBurstStack;
        emit_config_changed();
        return;
    case HitId::TogAnimate:
        cfg_.osdAnimate = !cfg_.osdAnimate;
        emit_config_changed();
        return;
    case HitId::SegStyle:
        cfg_.osdStyle = static_cast<OsdStyle>(std::clamp(hit.index, 0, 2));
        emit_config_changed();
        return;
    case HitId::SegSize:
        cfg_.osdSize = static_cast<OsdSize>(std::clamp(hit.index, 0, 2));
        emit_config_changed();
        return;
    case HitId::SegCorner:
        cfg_.osdCorner = static_cast<OsdCorner>(std::clamp(hit.index, 0, 4));
        emit_config_changed();
        return;

    // Audio
    case HitId::BtnTestSound:
        play_shutter_sound(cfg_.shutterWavPath, cfg_.shutterVolume, true);
        return;
    case HitId::TogShutterEnabled:
        cfg_.shutterEnabled = !cfg_.shutterEnabled;
        emit_config_changed();
        return;
    case HitId::BtnBrowseWav: {
        std::wstring chosen = browse_for_wav(hwnd_);
        if (!chosen.empty()) {
            cfg_.shutterWavPath = chosen;
            emit_config_changed();
        }
        return;
    }
    case HitId::BtnClearWav:
        cfg_.shutterWavPath.clear();
        emit_config_changed();
        return;

    // Process Aliases
    case HitId::BtnAddAlias: {
        if (!editExe_ || !editFriendly_) return;
        wchar_t exeBuf[128]{};
        wchar_t nameBuf[128]{};
        GetWindowTextW(editExe_, exeBuf, 128);
        GetWindowTextW(editFriendly_, nameBuf, 128);
        std::wstring exe = trim_ws(exeBuf);
        std::wstring friendly = trim_ws(nameBuf);
        if (exe.empty() || friendly.empty()) return;

        bool updated = false;
        for (auto& a : cfg_.gameAliases) {
            if (_wcsicmp(a.exeName.c_str(), exe.c_str()) == 0) {
                a.friendlyName = friendly;
                updated = true;
                break;
            }
        }
        if (!updated) {
            cfg_.gameAliases.push_back(GameAlias{ exe, friendly });
        }
        SetWindowTextW(editExe_, L"");
        SetWindowTextW(editFriendly_, L"");
        emit_config_changed();
        return;
    }
    case HitId::BtnRemoveAlias:
        if (hit.index >= 0 && static_cast<size_t>(hit.index) < cfg_.gameAliases.size()) {
            cfg_.gameAliases.erase(cfg_.gameAliases.begin() + hit.index);
            emit_config_changed();
        }
        return;

    // About
    case HitId::BtnOpenGithub:
        ShellExecuteW(hwnd_, L"open", L"https://github.com/mitsukinano", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    case HitId::BtnOpenRepo:
        ShellExecuteW(hwnd_, L"open", L"https://github.com/mitsukinano/kacha", nullptr, nullptr, SW_SHOWNORMAL);
        return;

    default:
        return;
    }
}

void SettingsWindow::handle_slider_drag(float dipX) {
    if (draggingSlider_ == HitId::DurSlider) {
        const float frac = std::clamp((dipX - durSliderRect_.left) / (std::max)(1.0f, durSliderRect_.right - durSliderRect_.left), 0.0f, 1.0f);
        const int ms = 1500 + static_cast<int>(std::lround(frac * 65.0f)) * 100;
        if (ms != cfg_.osdDurationMs) {
            cfg_.osdDurationMs = ms;
            emit_config_changed();
        }
    } else if (draggingSlider_ == HitId::VolSlider) {
        const float frac = std::clamp((dipX - volSliderRect_.left) / (std::max)(1.0f, volSliderRect_.right - volSliderRect_.left), 0.0f, 1.0f);
        const int vol = static_cast<int>(std::lround(frac * 100.0f));
        if (vol != cfg_.shutterVolume) {
            cfg_.shutterVolume = vol;
            emit_config_changed();
        }
    }
}

void SettingsWindow::handle_hotkey_keydown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        recordingHotkey_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU ||
        vk == VK_LWIN || vk == VK_RWIN || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LMENU || vk == VK_RMENU) {
        return;
    }

    UINT mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;

    HotkeySpec spec{ mods, static_cast<UINT>(vk) };
    if (recordingHotkey_ == 0) cfg_.hotkeyWindow = spec;
    else if (recordingHotkey_ == 1) cfg_.hotkeyMonitor = spec;
    else if (recordingHotkey_ == 2) cfg_.hotkeyRegion = spec;

    recordingHotkey_ = -1;
    emit_config_changed();
}

LRESULT CALLBACK SettingsWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return self->handle_message(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::handle_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, ui::hex_to_colorref(0xF4F4F5));
        SetBkColor(hdc, ui::hex_to_colorref(0x0B0B0C));
        return reinterpret_cast<LRESULT>(editBgBrush_ ? editBgBrush_ : GetStockObject(BLACK_BRUSH));
    }

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        render();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        const float dipX = static_cast<float>(pt.x) / scale_;
        const float dipY = static_cast<float>(pt.y) / scale_;
        if (dipY >= 0.0f && dipY < kTitlebarH && dipX < kWinW - kCapBtnW * 2.0f) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_MOUSEMOVE: {
        const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / scale_;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / scale_;
        if (draggingSlider_ != HitId::None) {
            handle_slider_drag(dipX);
            return 0;
        }
        int newHover = -1;
        for (int i = static_cast<int>(hits_.size()) - 1; i >= 0; --i) {
            if (pt_in_rect(hits_[static_cast<size_t>(i)].rect, dipX, dipY)) {
                newHover = i;
                break;
            }
        }
        if (newHover != hoverIdx_) {
            hoverIdx_ = newHover;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / scale_;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / scale_;
        const HitZone hit = hit_test(dipX, dipY);
        if (hit.id == HitId::DurSlider || hit.id == HitId::VolSlider) {
            draggingSlider_ = hit.id;
            SetCapture(hwnd);
            handle_slider_drag(dipX);
            return 0;
        }
        pressedId_ = hit.id;
        pressedIndex_ = hit.index;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (draggingSlider_ != HitId::None) {
            draggingSlider_ = HitId::None;
            ReleaseCapture();
            return 0;
        }
        const float dipX = static_cast<float>(GET_X_LPARAM(lParam)) / scale_;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lParam)) / scale_;
        const HitZone hit = hit_test(dipX, dipY);
        const bool match = (hit.id != HitId::None && hit.id == pressedId_ && hit.index == pressedIndex_);
        pressedId_ = HitId::None;
        pressedIndex_ = -1;
        if (match) {
            handle_click(hit);
        } else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (recordingHotkey_ >= 0) {
            handle_hotkey_keydown(wParam);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wParam);
        if (newDpi > 0) scale_ = static_cast<float>(newDpi) / 96.0f;
        auto* rc = reinterpret_cast<const RECT*>(lParam);
        if (rc) {
            SetWindowPos(hwnd, nullptr, rc->left, rc->top,
                         ui::dip_to_px(kWinW, scale_),
                         ui::dip_to_px(kWinH, scale_),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        discard_device_resources();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_CLOSE:
        discard_device_resources();
        DestroyWindow(hwnd);
        return 0;

    case WM_NCDESTROY:
        discard_device_resources();
        hwnd_ = nullptr;
        editExe_ = nullptr;
        editFriendly_ = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace kacha
