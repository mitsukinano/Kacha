#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <d2d1.h>

#include <cmath>
#include <cstdlib>
#include <cwchar>

#include "ui_common.h"

namespace kacha::lucide {

namespace detail {

inline void skip_sep(const char*& p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') {
        ++p;
    }
}

inline bool read_num(const char*& p, float& out) {
    skip_sep(p);
    if (!*p) return false;
    char* end = nullptr;
    const double val = std::strtod(p, &end);
    if (end == p) return false;
    out = static_cast<float>(val);
    p = end;
    return true;
}

inline bool read_flag(const char*& p, bool& out) {
    skip_sep(p);
    if (*p == '0') {
        out = false;
        ++p;
        return true;
    }
    if (*p == '1') {
        out = true;
        ++p;
        return true;
    }
    return false;
}

// Minimal SVG path parser for official Lucide 24x24 stroke icons.
inline void add_svg_path(ID2D1GeometrySink* sink, const char* d) {
    if (!sink || !d) return;

    const char* p = d;
    char cmd = 0;
    float cx = 0.0f, cy = 0.0f;
    float sx = 0.0f, sy = 0.0f;
    bool inFigure = false;

    auto close_open = [&]() {
        if (inFigure) {
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            inFigure = false;
        }
    };

    while (*p) {
        skip_sep(p);
        if (!*p) break;

        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
            cmd = *p++;
        }

        switch (cmd) {
        case 'M':
        case 'm': {
            float x = 0.0f, y = 0.0f;
            if (!read_num(p, x) || !read_num(p, y)) return;
            if (cmd == 'm') { x += cx; y += cy; }
            close_open();
            sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_HOLLOW);
            inFigure = true;
            cx = sx = x;
            cy = sy = y;
            cmd = (cmd == 'M') ? 'L' : 'l';
            break;
        }
        case 'L':
        case 'l': {
            float x = 0.0f, y = 0.0f;
            if (!read_num(p, x) || !read_num(p, y)) return;
            if (cmd == 'l') { x += cx; y += cy; }
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddLine(D2D1::Point2F(x, y));
            cx = x;
            cy = y;
            break;
        }
        case 'H':
        case 'h': {
            float x = 0.0f;
            if (!read_num(p, x)) return;
            if (cmd == 'h') x += cx;
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddLine(D2D1::Point2F(x, cy));
            cx = x;
            break;
        }
        case 'V':
        case 'v': {
            float y = 0.0f;
            if (!read_num(p, y)) return;
            if (cmd == 'v') y += cy;
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddLine(D2D1::Point2F(cx, y));
            cy = y;
            break;
        }
        case 'C':
        case 'c': {
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
            if (!read_num(p, x1) || !read_num(p, y1) ||
                !read_num(p, x2) || !read_num(p, y2) ||
                !read_num(p, x) || !read_num(p, y)) return;
            if (cmd == 'c') {
                x1 += cx; y1 += cy;
                x2 += cx; y2 += cy;
                x += cx; y += cy;
            }
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x2, y2),
                D2D1::Point2F(x, y)));
            cx = x;
            cy = y;
            break;
        }
        case 'Q':
        case 'q': {
            float x1 = 0, y1 = 0, x = 0, y = 0;
            if (!read_num(p, x1) || !read_num(p, y1) ||
                !read_num(p, x) || !read_num(p, y)) return;
            if (cmd == 'q') {
                x1 += cx; y1 += cy;
                x += cx; y += cy;
            }
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                D2D1::Point2F(x1, y1),
                D2D1::Point2F(x, y)));
            cx = x;
            cy = y;
            break;
        }
        case 'A':
        case 'a': {
            float rx = 0, ry = 0, rot = 0, x = 0, y = 0;
            bool largeArc = false, sweep = false;
            if (!read_num(p, rx) || !read_num(p, ry) ||
                !read_num(p, rot) || !read_flag(p, largeArc) ||
                !read_flag(p, sweep) || !read_num(p, x) || !read_num(p, y)) return;
            if (cmd == 'a') { x += cx; y += cy; }
            if (!inFigure) {
                sink->BeginFigure(D2D1::Point2F(cx, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                inFigure = true;
            }
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(x, y),
                D2D1::SizeF(std::fabs(rx), std::fabs(ry)),
                rot,
                sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                largeArc ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            cx = x;
            cy = y;
            break;
        }
        case 'Z':
        case 'z': {
            if (inFigure) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                inFigure = false;
            }
            cx = sx;
            cy = sy;
            cmd = 0;
            break;
        }
        default:
            return;
        }
    }

    close_open();
}

} // namespace detail

inline void draw_paths(
    ID2D1Factory* factory,
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    float cx,
    float cy,
    float size,
    float strokeWidth,
    const char* const* paths,
    int pathCount) {
    if (!factory || !rt || !brush || !paths || pathCount <= 0) return;

    ID2D1PathGeometry* geo = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || !geo) return;

    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        for (int i = 0; i < pathCount; ++i) {
            detail::add_svg_path(sink, paths[i]);
        }
        sink->Close();
        ui::safe_release(sink);
    }

    ID2D1StrokeStyle* style = nullptr;
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    factory->CreateStrokeStyle(props, nullptr, 0, &style);

    D2D1_MATRIX_3X2_F oldXf{};
    rt->GetTransform(&oldXf);

    const float scale = size / 24.0f;
    const float tx = cx - size * 0.5f;
    const float ty = cy - size * 0.5f;
    rt->SetTransform(
        D2D1::Matrix3x2F::Scale(scale, scale) *
        D2D1::Matrix3x2F::Translation(tx, ty) *
        oldXf);

    // Lucide default stroke width is 2.0 in 24x24 viewBox space.
    rt->DrawGeometry(geo, brush, strokeWidth, style);
    rt->SetTransform(oldXf);

    ui::safe_release(style);
    ui::safe_release(geo);
}

// Official lucide-static v1.94.0 path data (viewBox 0 0 24 24)
inline constexpr const char* kSlidersHorizontal[] = {
    "M10 5H3", "M12 19H3", "M14 3v4", "M16 17v4",
    "M21 12h-9", "M21 19h-5", "M21 5h-7", "M8 10v4", "M8 12H3"
};
inline constexpr const char* kKeyboard[] = {
    "M4 4h16a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2Z",
    "M10 8h.01", "M12 12h.01", "M14 8h.01", "M16 12h.01",
    "M18 8h.01", "M6 8h.01", "M7 16h10", "M8 12h.01"
};
inline constexpr const char* kHardDrive[] = {
    "M10 16h.01",
    "M2.212 11.577a2 2 0 0 0-.212.896V18a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-5.527a2 2 0 0 0-.212-.896L18.55 5.11A2 2 0 0 0 16.76 4H7.24a2 2 0 0 0-1.79 1.11z",
    "M21.946 12.013H2.054",
    "M6 16h.01"
};
inline constexpr const char* kBell[] = {
    "M10.268 21a2 2 0 0 0 3.464 0",
    "M3.262 15.326A1 1 0 0 0 4 17h16a1 1 0 0 0 .74-1.673C19.41 13.956 18 12.499 18 8A6 6 0 0 0 6 8c0 4.499-1.411 5.956-2.738 7.326"
};
inline constexpr const char* kVolume2[] = {
    "M11 4.702a.705.705 0 0 0-1.203-.498L6.413 7.587A1.4 1.4 0 0 1 5.416 8H3a1 1 0 0 0-1 1v6a1 1 0 0 0 1 1h2.416a1.4 1.4 0 0 1 .997.413l3.383 3.384A.705.705 0 0 0 11 19.298z",
    "M16 9a5 5 0 0 1 0 6",
    "M19.364 18.364a9 9 0 0 0 0-12.728"
};
inline constexpr const char* kGamepad2[] = {
    "M6 11h4", "M8 9v4", "M15 12h.01", "M18 10h.01",
    "M17.32 5H6.68a4 4 0 0 0-3.978 3.59l-.017.152C2.604 9.416 2 14.456 2 16a3 3 0 0 0 3 3c1 0 1.5-.5 2-1l1.414-1.414A2 2 0 0 1 9.828 16h4.344a2 2 0 0 1 1.414.586L17 18c.5.5 1 1 2 1a3 3 0 0 0 3-3c0-1.545-.604-6.584-.685-7.258q-.01-.075-.017-.151A4 4 0 0 0 17.32 5"
};
inline constexpr const char* kInfo[] = {
    "M12 2a10 10 0 1 0 0 20a10 10 0 1 0 0-20Z",
    "M12 16v-4", "M12 8h.01"
};
inline constexpr const char* kSettings[] = {
    "M9.671 4.136a2.34 2.34 0 0 1 4.659 0 2.34 2.34 0 0 0 3.319 1.915 2.34 2.34 0 0 1 2.33 4.033 2.34 2.34 0 0 0 0 3.831 2.34 2.34 0 0 1-2.33 4.033 2.34 2.34 0 0 0-3.319 1.915 2.34 2.34 0 0 1-4.659 0 2.34 2.34 0 0 0-3.32-1.915 2.34 2.34 0 0 1-2.33-4.033 2.34 2.34 0 0 0 0-3.831A2.34 2.34 0 0 1 6.35 6.051a2.34 2.34 0 0 0 3.319-1.915Z",
    "M12 9a3 3 0 1 0 0 6a3 3 0 1 0 0-6Z"
};

} // namespace kacha::lucide
