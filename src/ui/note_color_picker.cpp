#include "note_color_picker.hpp"
#include "note_editor_art.hpp"
#include "note_settings_ids.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cwctype>

namespace {
using namespace noteEditor;
struct HSV {
    float hue{}, sat{}, value{};
    void read(unsigned rgb) {
        float r = ((rgb >> 16) & 255) / 255.f, g = ((rgb >> 8) & 255) / 255.f, b = (rgb & 255) / 255.f;
        value = std::max({r, g, b});
        float d = value - std::min({r, g, b});
        sat = value > 0 ? d / value : 0;
        if (!d)
            return;
        float sector = value == r ? (g - b) / d : value == g ? 2 + (b - r) / d : 4 + (r - g) / d;
        hue = std::fmod(sector / 6 + 1, 1.f);
    }
    unsigned rgb() const {
        auto channel = [&](float n) {
            float k = std::fmod(n + 6 * hue, 6.f);
            return unsigned(std::lround(255 * value * (1 - sat * std::clamp(std::min(k, 4 - k), 0.f, 1.f))));
        };
        return channel(5) << 16 | channel(3) << 8 | channel(1);
    }
};
struct Picker {
    const std::function<void(unsigned)> &preview;
    const SupervisorColors &c;
    const wchar_t *title;
    HSV hsv;
    HWND h{};
    bool internal = false, valid = true;
    void change(bool writeHex) {
        unsigned rgb = hsv.rgb();
        valid = true;
        if (writeHex) {
            internal = true;
            SetDlgItemTextW(h, ID_COLOR_HEX, hex(rgb).c_str());
            internal = false;
        }
        EnableWindow(GetDlgItem(h, IDOK), TRUE);
        SetDlgItemTextW(h, ID_COLOR_ERROR, L"");
        for (int id : {ID_COLOR_SV, ID_COLOR_HUE, ID_COLOR_SAMPLE})
            InvalidateRect(GetDlgItem(h, id), nullptr, FALSE);
        preview(rgb);
    }
    void readHex() {
        if (internal)
            return;
        wchar_t buf[12]{};
        GetDlgItemTextW(h, ID_COLOR_HEX, buf, 12);
        const wchar_t *s = buf + (*buf == L'#');
        size_t n = wcslen(s);
        valid = n == 6 && std::all_of(s, s + n, [](wchar_t ch) { return iswxdigit(ch) != 0; });
        EnableWindow(GetDlgItem(h, IDOK), valid);
        if (valid) {
            hsv.read(wcstoul(s, nullptr, 16));
            change(false);
        } else
            SetDlgItemTextW(h, ID_COLOR_ERROR, L"Введите 6 знаков, например #215B9B.");
    }
    void draw(const DRAWITEMSTRUCT &i) {
        Art a(i.hDC, i.rcItem, h);
        RectF bounds{0, 0, a.w, a.h};
        a.box(bounds, c.paper);
        auto r = inset(bounds, 3);
        if (i.CtlID == ID_COLOR_SV) {
            float x = r.X + r.Width * hsv.sat, y = r.Y + r.Height * (1 - hsv.value);
            Gdiplus::LinearGradientBrush sv(r, color(0xffffff), color(HSV{hsv.hue, 1, 1}.rgb()), 0.f);
            a.g.FillRectangle(&sv, r);
            Gdiplus::LinearGradientBrush v(r, color(0, 0), color(0), 90.f);
            a.g.FillRectangle(&v, r);
            a.border({x - 6, y - 6, 12, 12}, 0x19232c, 6, 3);
            a.border({x - 6, y - 6, 12, 12}, 0xffffff, 6, 1.5f);
        } else if (i.CtlID == ID_COLOR_HUE) {
            for (int j = 0; j < 6; ++j) {
                RectF band{r.X + r.Width * j / 6, r.Y, r.Width / 6 + 0.5f, r.Height};
                Gdiplus::LinearGradientBrush hue(band, color(HSV{j / 6.f, 1, 1}.rgb()),
                                                 color(HSV{(j + 1) / 6.f, 1, 1}.rgb()), 0.f);
                a.g.FillRectangle(&hue, band);
            }
            float x = r.X + r.Width * hsv.hue;
            a.border({x - 3, 1, 6, a.h - 2}, 0x172c3c, 2, 3);
            a.border({x - 3, 1, 6, a.h - 2}, 0xffffff, 2, 1.5f);
        } else if (i.CtlID == ID_COLOR_SAMPLE) {
            a.box(r, hsv.rgb(), 5);
            a.border(r, c.fieldBorder, 5);
        } else {
            bool ok = i.CtlID == IDOK;
            button(a, c, i, c.paper, ok ? (valid ? c.accent : c.disabled) : c.field,
                   ok && valid ? c.onAccent : c.ink, !ok);
            return;
        }
        if (GetFocus() == i.hwndItem)
            a.border(inset(bounds, 0.8f), c.accent, 2);
    }
};
LRESULT CALLBACK surfaceProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto &p = *reinterpret_cast<Picker *>(data);
    bool hue = GetDlgCtrlID(h) == ID_COLOR_HUE;
    if (msg == WM_GETDLGCODE)
        return DefSubclassProc(h, msg, w, l) | DLGC_WANTARROWS;
    if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return TRUE;
    }
    if (msg == WM_LBUTTONDOWN || ((msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) && GetCapture() == h)) {
        if (msg == WM_LBUTTONDOWN) {
            SetFocus(h);
            SetCapture(h);
        }
        RECT r{};
        GetClientRect(h, &r);
        int pad = MulDiv(3, GetDpiForWindow(h), 96);
        auto fraction = [&](int pixel, int extent) {
            return std::clamp(float(pixel - pad) / std::max(1, extent - 2 * pad), 0.f, 1.f);
        };
        float x = fraction(GET_X_LPARAM(l), r.right);
        if (hue)
            p.hsv.hue = x;
        else {
            p.hsv.sat = x;
            p.hsv.value = 1 - fraction(GET_Y_LPARAM(l), r.bottom);
        }
        p.change(true);
        if (msg == WM_LBUTTONUP)
            ReleaseCapture();
        return 0;
    }
    if (msg == WM_KEYDOWN && w >= VK_LEFT && w <= VK_DOWN) {
        float step = GetKeyState(VK_SHIFT) < 0 ? .1f : .01f;
        if (hue)
            p.hsv.hue = std::clamp(p.hsv.hue + ((w == VK_LEFT || w == VK_DOWN) ? -step : step), 0.f, 1.f);
        else if (w == VK_LEFT || w == VK_RIGHT)
            p.hsv.sat = std::clamp(p.hsv.sat + (w == VK_LEFT ? -step : step), 0.f, 1.f);
        else
            p.hsv.value = std::clamp(p.hsv.value + (w == VK_UP ? step : -step), 0.f, 1.f);
        p.change(true);
        return 0;
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
        InvalidateRect(h, nullptr, FALSE);
    return DefSubclassProc(h, msg, w, l);
}
INT_PTR CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto *p = reinterpret_cast<Picker *>(GetWindowLongPtrW(h, DWLP_USER));
    if (m == WM_INITDIALOG) {
        p = reinterpret_cast<Picker *>(l);
        p->h = h;
        SetWindowLongPtrW(h, DWLP_USER, l);
        SetWindowTextW(h, p->title);
        BOOL dark = &p->c == &darkColors;
        DwmSetWindowAttribute(h, 20, &dark, sizeof(dark));
        SendDlgItemMessageW(h, ID_COLOR_HEX, EM_SETLIMITTEXT, 7, 0);
        for (int id : {ID_COLOR_SV, ID_COLOR_HUE})
            SetWindowSubclass(GetDlgItem(h, id), surfaceProc, 1, reinterpret_cast<DWORD_PTR>(p));
        p->change(true);
        return TRUE;
    }
    if (!p)
        return FALSE;
    switch (m) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG:
    case WM_CTLCOLOREDIT:
        return controlBrush(w, m == WM_CTLCOLOREDIT ? p->c.field : p->c.paper, p->c.ink);
    case WM_DRAWITEM:
        p->draw(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(w) == ID_COLOR_HEX && HIWORD(w) == EN_CHANGE)
            p->readHex();
        else if (LOWORD(w) == IDOK && p->valid)
            EndDialog(h, IDOK);
        else if (LOWORD(w) == IDCANCEL)
            EndDialog(h, IDCANCEL);
        else
            return FALSE;
        return TRUE;
    case WM_CLOSE:
        EndDialog(h, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
} // namespace
void PickNoteColor(HWND owner, const wchar_t *title, unsigned original, bool dark,
                   const std::function<void(unsigned)> &preview) {
    Picker p{preview, dark ? darkColors : lightColors, title};
    p.hsv.read(original);
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_NOTE_COLOR), owner, proc,
                        reinterpret_cast<LPARAM>(&p)) != IDOK)
        preview(original);
}
