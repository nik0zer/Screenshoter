#pragma once
#include "supervisor_theme.hpp"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>

namespace noteEditor {
using Gdiplus::RectF;
inline Gdiplus::Color color(unsigned rgb, int alpha = 255) {
    return Gdiplus::Color(BYTE(alpha), BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb));
}
inline RectF inset(RectF r, float d) {
    r.Inflate(-d, -d);
    return r;
}
inline std::wstring hex(unsigned rgb) {
    wchar_t result[8]{};
    swprintf(result, 8, L"#%06X", rgb);
    return result;
}
// All drawing and hit testing use DIPs, as in the actual projection note.
class Art {
  public:
    Gdiplus::Graphics g;
    float w, h;
    Art(HDC dc, RECT bounds, HWND window) : g(dc) {
        float scale = GetDpiForWindow(window) / 96.f;
        g.SetPageUnit(Gdiplus::UnitPixel);
        g.TranslateTransform(float(bounds.left), float(bounds.top));
        g.ScaleTransform(scale, scale);
        w = (bounds.right - bounds.left) / scale;
        h = (bounds.bottom - bounds.top) / scale;
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    }
    Art(Gdiplus::Image *image, float width, float height) : g(image), w(width), h(height) {
        g.SetPageUnit(Gdiplus::UnitPixel);
        g.ScaleTransform(image->GetWidth() / width, image->GetHeight() / height);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    }
    void box(RectF r, unsigned rgb, float radius = 0, int alpha = 255) {
        if (r.Width <= 0 || r.Height <= 0)
            return;
        Gdiplus::SolidBrush b(color(rgb, alpha));
        if (radius <= 0) {
            g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
            g.FillRectangle(&b, r);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            return;
        }
        Gdiplus::GraphicsPath path;
        rounded(path, r, radius);
        g.FillPath(&b, &path);
    }
    void border(RectF r, unsigned rgb, float radius = 0, float thickness = 1) {
        if (r.Width <= 0 || r.Height <= 0)
            return;
        Gdiplus::Pen p(color(rgb), thickness);
        Gdiplus::GraphicsPath path;
        rounded(path, r, radius);
        g.DrawPath(&p, &path);
    }
    void line(float x, float y, float endX, float endY, unsigned rgb, float thickness = 1, int alpha = 255) {
        Gdiplus::Pen p(color(rgb, alpha), thickness);
        g.DrawLine(&p, x, y, endX, endY);
    }
    void text(const std::wstring &s, RectF r, unsigned rgb, float size = 13, bool bold = false,
              Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear, int alpha = 255) {
        Gdiplus::Font f(L"Segoe UI", size, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                        Gdiplus::UnitPixel);
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(align);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        Gdiplus::SolidBrush b(color(rgb, alpha));
        g.DrawString(s.c_str(), int(s.size()), &f, r, &fmt, &b);
    }

  private:
    static void rounded(Gdiplus::GraphicsPath &p, RectF r, float radius) {
        float d = std::min({2 * radius, r.Width, r.Height});
        if (d <= 0) {
            p.AddRectangle(r);
            return;
        }
        float x = r.X, y = r.Y, right = r.GetRight(), bottom = r.GetBottom();
        p.AddArc(x, y, d, d, 180, 90);
        p.AddArc(right - d, y, d, d, 270, 90);
        p.AddArc(right - d, bottom - d, d, d, 0, 90);
        p.AddArc(x, bottom - d, d, d, 90, 90);
        p.CloseFigure();
    }
};
inline void button(Art &a, const SupervisorColors &c, const DRAWITEMSTRUCT &i, unsigned bg, unsigned fill,
                   unsigned ink, bool outline = false) {
    a.box({0, 0, a.w, a.h}, bg);
    auto r = RectF(1, 1, a.w - 2, a.h - 2);
    a.box(r, (i.itemState & ODS_SELECTED) ? c.down : fill, 6);
    if (outline || (i.itemState & ODS_FOCUS))
        a.border(r, i.itemState & ODS_FOCUS ? c.accent : c.line, 6);
    wchar_t label[64]{};
    GetWindowTextW(i.hwndItem, label, 64);
    a.text(label, r, ink, 13, false, Gdiplus::StringAlignmentCenter);
}
inline INT_PTR controlBrush(WPARAM dc, unsigned bg, unsigned ink) {
    HDC hdc = reinterpret_cast<HDC>(dc);
    SetBkColor(hdc, gdiColor(bg));
    SetTextColor(hdc, gdiColor(ink));
    SetDCBrushColor(hdc, gdiColor(bg));
    return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
}
} // namespace noteEditor
