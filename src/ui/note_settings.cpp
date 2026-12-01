#include "note_presets.hpp"
#include "note_settings_ids.h"
#include "note_editor_art.hpp"
#include "note_color_picker.hpp"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <memory>

namespace {
using namespace noteEditor;
constexpr float noteWidth = 426, noteHeight = 374;
struct Model {
    RectF note;
    float scale{}, header{}, input{}, bottom{};
    float headLine() const { return note.Y + scale * header; }
    float inputLine() const { return note.Y + scale * (noteHeight - 14 - input); }
};
struct Dialog {
    NotePresets *library{};
    int index{};
    bool dark{};
    HWND h{};
    NotePreset draft;
    bool client = false, preferred = false;
    int dragging{};
    float grab{};
    ULONG_PTR graphics{};
    HFONT heading{};
    ~Dialog() {
        if (heading)
            DeleteObject(heading);
        if (graphics)
            Gdiplus::GdiplusShutdown(graphics);
    }
    const SupervisorColors &colors() const { return dark ? darkColors : lightColors; }
    int px(float x) const { return int(std::lround(x * GetDpiForWindow(h) / 96.f)); }
    float dip(int x) const { return x * 96.f / GetDpiForWindow(h); }
    HWND child(int id) const { return GetDlgItem(h, id); }
    void invalidate(int id) const { InvalidateRect(child(id), nullptr, FALSE); }
    RECT childRect(HWND c) const {
        RECT r{};
        GetWindowRect(c, &r);
        MapWindowPoints(nullptr, h, reinterpret_cast<POINT *>(&r), 2);
        return r;
    }
    int railEnd() const { return childRect(child(ID_PRESETS)).right + px(8); }
    Model model() const {
        RECT r{};
        GetClientRect(child(ID_PREVIEW), &r);
        float w = dip(r.right), hgt = dip(r.bottom);
        float scale = std::max(.01f, std::min((w - 32) / noteWidth, (hgt - 30) / noteHeight));
        float header = draft.headerHeight(noteHeight), input = draft.inputHeight(noteHeight);
        float bottom = noteHeight - 26 - input;
        float actual = (client ? bottom - header : noteHeight) * scale;
        return {{(w - noteWidth * scale) / 2, (hgt - actual) / 2, noteWidth * scale, actual},
                scale,
                header,
                input,
                bottom};
    }
    void positionGrips() {
        auto m = model();
        auto canvas = childRect(child(ID_PREVIEW));
        const int w = px(34), ht = px(10);
        for (int id : {ID_HEADER, ID_INPUT}) {
            HWND grip = child(id);
            if (client) {
                ShowWindow(grip, SW_HIDE);
                continue;
            }
            int y = px(id == ID_HEADER ? m.headLine() : m.inputLine());
            SetWindowPos(grip, HWND_TOP, canvas.left + px(m.note.X + m.note.Width / 2) - w / 2,
                         canvas.top + y - ht / 2, w, ht, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            HRGN clip = CreateRoundRectRgn(0, 0, w + 1, ht + 1, ht, ht);
            if (clip && !SetWindowRgn(grip, clip, TRUE))
                DeleteObject(clip);
        }
    }
    void layoutHint() {
        std::wstring hint;
        if (client)
            hint = L"Так клиент видит отправленное сообщение.";
        else if (dragging) {
            auto m = model();
            hint = L"Заголовок " + std::to_wstring(int(std::lround(m.header * 100 / noteHeight))) +
                   L" %   ·   Ввод " + std::to_wstring(int(std::lround(m.input * 100 / noteHeight))) + L" %";
        } else
            hint = L"Потяните синюю ручку, чтобы изменить высоту.";
        SetDlgItemTextW(h, ID_HELP_LAYOUT, hint.c_str());
    }
    void updateModel() {
        positionGrips();
        layoutHint();
        invalidate(ID_PREVIEW);
    }
    void tab(bool showClient) {
        client = showClient;
        if (GetCapture() == child(ID_PREVIEW))
            ReleaseCapture();
        ShowWindow(child(ID_AUTO_LAYOUT), client ? SW_HIDE : SW_SHOWNA);
        invalidate(ID_VIEWER_TAB);
        invalidate(ID_CLIENT_TAB);
        updateModel();
    }
    void readSliders() {
        draft.viewerOpacity = int(SendDlgItemMessageW(h, ID_VIEW_ALPHA, TBM_GETPOS, 0, 0));
        draft.clientOpacity = int(SendDlgItemMessageW(h, ID_CLIENT_ALPHA, TBM_GETPOS, 0, 0));
        draft.radius = int(SendDlgItemMessageW(h, ID_RADIUS, TBM_GETPOS, 0, 0));
        for (auto id : {ID_VIEW_ALPHA, ID_CLIENT_ALPHA, ID_RADIUS}) {
            int pos = int(SendDlgItemMessageW(h, id, TBM_GETPOS, 0, 0));
            SetDlgItemTextW(h, ID_VALUE_FIRST + id - ID_VIEW_ALPHA,
                            (std::to_wstring(pos) + (id == ID_RADIUS ? L" DIP" : L" %")).c_str());
            invalidate(id);
        }
        invalidate(ID_PREVIEW);
    }
    void select(int next) {
        if (next < 0 || size_t(next) >= library->all().size())
            return;
        index = next;
        draft = library->all()[next];
        preferred = index == library->preferred();
        SendDlgItemMessageW(h, ID_PRESETS, LB_SETCURSEL, index, 0);
        SetDlgItemTextW(h, ID_PRESET_NAME, draft.name.c_str());
        SetDlgItemTextW(h, ID_RESULT_NOTE, L"");
        SendDlgItemMessageW(h, ID_VIEW_ALPHA, TBM_SETPOS, TRUE, draft.viewerOpacity);
        SendDlgItemMessageW(h, ID_CLIENT_ALPHA, TBM_SETPOS, TRUE, draft.clientOpacity);
        SendDlgItemMessageW(h, ID_RADIUS, TBM_SETPOS, TRUE, draft.radius);
        readSliders();
        updateModel();
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    void populate() {
        HWND list = child(ID_PRESETS);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (auto &p : library->all())
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
    }
    void save(bool copy) {
        wchar_t name[25]{};
        GetDlgItemTextW(h, ID_PRESET_NAME, name, 25);
        draft.name = name;
        std::wstring status;
        if (library->save(index, draft, copy, preferred, status)) {
            populate();
            select(index);
            SendMessageW(GetParent(h), PresetSaved, index, 0);
            status = L"Сохранено · " + draft.name;
        }
        SetDlgItemTextW(h, ID_RESULT_NOTE, status.c_str());
    }
    unsigned &swatch(int id) {
        return id == ID_BG_COLOR     ? draft.colors.background
               : id == ID_TEXT_COLOR ? draft.colors.text
                                     : draft.colors.bubble;
    }
    void choose(int id) {
        const wchar_t *title = id == ID_BG_COLOR     ? L"Цвет фона"
                               : id == ID_TEXT_COLOR ? L"Цвет текста"
                                                     : L"Цвет сообщения";
        PickNoteColor(h, title, swatch(id), dark, [&](unsigned rgb) {
            swatch(id) = rgb;
            invalidate(id);
            invalidate(ID_PREVIEW);
        });
    }
    void changeBoundary(int id, int percent) {
        if (id == ID_HEADER)
            draft.headerPercent = percent ? std::clamp(percent, 8, 28) : 0;
        else
            draft.inputPercent = percent ? std::clamp(percent, 12, 45) : 0;
        updateModel();
    }
    void dragTo(float y) {
        auto m = model();
        float source = (y - grab - m.note.Y) / m.scale;
        float amount = dragging == ID_HEADER ? source : noteHeight - 14 - source;
        changeBoundary(dragging, int(std::lround(100 * amount / noteHeight)));
    }
    void background(HDC dc) const {
        RECT r{};
        GetClientRect(h, &r);
        auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        auto fill = [&](RECT box, unsigned rgb) {
            SetDCBrushColor(dc, gdiColor(rgb));
            FillRect(dc, &box, brush);
        };
        auto c = colors();
        fill(r, c.paper);
        int rail = railEnd();
        fill({0, 0, rail, r.bottom}, c.sidebar);
        fill({rail, 0, rail + 1, r.bottom}, c.line);
        const auto footer = childRect(child(ID_SAVE_NOTE));
        int y = footer.top - px(9);
        fill({rail + px(14), y, r.right - px(14), y + 1}, c.line);
        auto name = childRect(child(ID_PRESET_NAME));
        InflateRect(&name, px(3), px(3));
        fill(name, c.field);
        SetDCBrushColor(dc, gdiColor(GetFocus() == child(ID_PRESET_NAME) ? c.accent : c.line));
        FrameRect(dc, &name, brush);
    }
    void drawModel(Art &a) const {
        const auto &c = colors();
        a.box({0, 0, a.w, a.h}, c.paper);
        auto bounds = RectF(1, 1, a.w - 2, a.h - 2);
        a.box(bounds, dark ? 0x354858 : 0xB0BEC8, 10);
        // Visible through the translucent note, the dots give the handles a spatial reference.
        for (float y = 12; y < a.h - 8; y += 16)
            for (float x = 12; x < a.w - 8; x += 16)
                a.box({x, y, 1.8f, 1.8f}, dark ? 0x9BAAB5 : 0x687D90, 0.9f, 145);
        auto m = model();
        const auto &n = draft.colors;
        const auto &f = (draft.frame == 2 || (!draft.frame && dark)) ? darkColors : lightColors;
        float hh = client ? m.bottom - m.header : noteHeight;
        int rw = std::max(1, px(m.note.Width)), rh = std::max(1, px(m.note.Height));
        Gdiplus::Bitmap layer(rw, rh, PixelFormat32bppPARGB);
        {
            Art note(&layer, noteWidth, hh);
            note.box({0, 0, noteWidth, hh}, client ? n.background : f.paper, float(draft.radius));
            float y = client ? 0 : m.header;
            if (!client) {
                note.text(L"Заметки", {20, 0, 120, m.header}, f.ink, 17, true);
                note.text(draft.name, {147, 0, 220, m.header}, f.muted, 14, false,
                          Gdiplus::StringAlignmentFar);
                float mid = m.header / 2;
                note.line(396, mid - 4, 404, mid + 4, f.muted, 1.8f);
                note.line(404, mid - 4, 396, mid + 4, f.muted, 1.8f);
                note.box({0, y, noteWidth, m.bottom - m.header}, n.background);
            }
            float bh = std::min(40.f, m.bottom - m.header - 12);
            auto bubble = RectF(noteWidth - 244, y + 9, 224, bh);
            note.box(bubble, n.bubble, 10);
            note.text(L"Покажите следующий слайд", inset(bubble, 3), n.text, 15, false,
                      Gdiplus::StringAlignmentCenter);
            if (!client) {
                auto input = RectF(13, noteHeight - 14 - m.input, noteWidth - 26, m.input);
                note.box(input, f.field, 13);
                note.border(input, f.fieldBorder, 13);
                note.text(L"Напишите заметку…", {input.X + 13, input.Y + 5, 267, 28}, f.muted, 15);
                float cx = input.GetRight() - 25, cy = input.Y + input.Height / 2;
                note.box({cx - 12, cy - 12, 24, 24}, f.accent, 12);
                note.line(cx, cy + 5, cx, cy - 5, f.onAccent, 1.6f);
                note.line(cx, cy - 5, cx - 4, cy - 1, f.onAccent, 1.6f);
                note.line(cx, cy - 5, cx + 4, cy - 1, f.onAccent, 1.6f);
            }
        }
        Gdiplus::ColorMatrix matrix{};
        for (int i = 0; i < 5; ++i)
            matrix.m[i][i] = 1;
        matrix.m[3][3] = (client ? draft.clientOpacity : draft.viewerOpacity) / 100.f;
        Gdiplus::ImageAttributes attr;
        attr.SetColorMatrix(&matrix);
        a.g.DrawImage(&layer, m.note, 0, 0, float(rw), float(rh), Gdiplus::UnitPixel, &attr);
        if (!client) {
            for (float y : {m.headLine(), m.inputLine()}) {
                a.line(m.note.X + 7, y, m.note.GetRight() - 7, y, c.accent, 1.3f, 205);
                float mid = m.note.X + m.note.Width / 2;
                a.box({mid - 17, y - 5, 34, 10}, c.accent, 5);
                for (float dx : {-4.f, 0.f, 4.f})
                    a.line(mid + dx, y - 2, mid + dx, y + 2, c.onAccent, 1.2f);
            }
        }
        a.border(bounds, c.line, 10);
    }
    void item(const DRAWITEMSTRUCT &i) {
        if (i.CtlID == ID_PRESETS && i.itemID == UINT(-1))
            return;
        Art a(i.hDC, i.rcItem, h);
        const auto &c = colors();
        auto r = RectF(0, 0, a.w, a.h);
        int id = i.CtlID;
        if (id == ID_PREVIEW) {
            drawModel(a);
            return;
        }
        if (id == ID_HEADER || id == ID_INPUT) {
            a.box(r, (dragging == id || GetFocus() == i.hwndItem) ? c.onAccent : c.accent, 5);
            for (float dx : {-4.f, 0.f, 4.f})
                a.line(a.w / 2 + dx, 3, a.w / 2 + dx, a.h - 3,
                       (dragging == id || GetFocus() == i.hwndItem) ? c.accent : c.onAccent, 1.3f);
            return;
        }
        if (id == ID_PRESETS && i.itemID < library->all().size()) {
            const auto &p = library->all()[i.itemID];
            bool sel = i.itemState & ODS_SELECTED;
            a.box(r, c.sidebar);
            if (sel)
                a.box(inset(r, 1), c.selection, 6);
            a.box({8, a.h / 2 - 6, 12, 12}, p.colors.background, 4);
            a.border({8, a.h / 2 - 6, 12, 12}, c.fieldBorder, 4);
            a.text(p.name, {26, 0, a.w - 30, a.h}, sel ? c.ink : c.muted, 14, sel);
            if (i.itemState & ODS_FOCUS)
                a.border(inset(r, 2), c.accent, 5);
            return;
        }
        if (id >= ID_BG_COLOR && id <= ID_TEXT_COLOR) {
            bool focus = i.itemState & ODS_FOCUS;
            a.box(r, c.paper);
            a.box(inset(r, 1), c.field, 6);
            a.border(inset(r, 1), focus ? c.accent : c.line, 6);
            auto rgb = swatch(id);
            a.box({9, a.h / 2 - 7, 14, 14}, rgb, 4);
            a.border({9, a.h / 2 - 7, 14, 14}, c.fieldBorder, 4);
            wchar_t label[32]{};
            GetWindowTextW(i.hwndItem, label, 32);
            a.text(label, {30, 0, a.w - 102, a.h}, c.ink);
            a.text(hex(rgb), {a.w - 78, 0, 69, a.h}, c.muted, 12, false, Gdiplus::StringAlignmentFar);
            return;
        }
        if (id == ID_DEFAULT_NOTE) {
            a.box(r, c.sidebar);
            auto check = RectF(3, a.h / 2 - 7, 14, 14);
            a.box(check, preferred ? c.accent : c.field, 4);
            a.border(check, preferred ? c.accent : c.fieldBorder, 4);
            if (preferred) {
                a.line(6, a.h / 2, 9, a.h / 2 + 3, c.onAccent, 1.6f);
                a.line(9, a.h / 2 + 3, 14, a.h / 2 - 3, c.onAccent, 1.6f);
            }
            a.text(L"Для новых заметок", {21, 0, a.w - 21, a.h}, c.ink, 12);
            if (i.itemState & ODS_FOCUS)
                a.border(inset(r, 1), c.accent, 4);
            return;
        }
        bool active = (id == ID_VIEWER_TAB && !client) || (id == ID_CLIENT_TAB && client) ||
                      (id >= ID_FRAME_AUTO && id <= ID_FRAME_DARK && draft.frame == id - ID_FRAME_AUTO);
        bool save = id == ID_SAVE_NOTE, copy = id == ID_COPY_NOTE;
        button(a, c, i, c.paper,
               save     ? c.accent
               : active ? c.selection
               : copy   ? c.field
                        : c.paper,
               save     ? c.onAccent
               : active ? c.accent
                        : c.muted,
               copy);
    }
    void fitToWorkArea() {
        RECT window{}, page{};
        GetWindowRect(h, &window);
        GetClientRect(h, &page);
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(GetParent(h), MONITOR_DEFAULTTONEAREST), &info))
            return;
        int available = info.rcWork.bottom - info.rcWork.top;
        int width = window.right - window.left, height = window.bottom - window.top;
        if (height <= available)
            return;
        int bar = GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(h));
        SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) | WS_VSCROLL);
        SetWindowPos(h, nullptr,
                     std::clamp<LONG>(window.left, info.rcWork.left,
                                      std::max(info.rcWork.left, info.rcWork.right - width - bar)),
                     info.rcWork.top, width + bar, available,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        RECT visible{};
        GetClientRect(h, &visible);
        SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE, 0, page.bottom - 1, UINT(visible.bottom)};
        SetScrollInfo(h, SB_VERT, &si, TRUE);
    }
    void scroll(int code) {
        SCROLLINFO si{sizeof(si), SIF_ALL};
        if (!GetScrollInfo(h, SB_VERT, &si))
            return;
        int old = si.nPos;
        switch (code) {
        case SB_LINEUP:
            si.nPos -= px(26);
            break;
        case SB_LINEDOWN:
            si.nPos += px(26);
            break;
        case SB_PAGEUP:
            si.nPos -= si.nPage;
            break;
        case SB_PAGEDOWN:
            si.nPos += si.nPage;
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            si.nPos = si.nTrackPos;
            break;
        case SB_TOP:
            si.nPos = si.nMin;
            break;
        case SB_BOTTOM:
            si.nPos = si.nMax;
            break;
        default:
            return;
        }
        si.fMask = SIF_POS;
        int now = SetScrollInfo(h, SB_VERT, &si, TRUE);
        ScrollWindowEx(h, 0, old - now, nullptr, nullptr, nullptr, nullptr,
                       SW_SCROLLCHILDREN | SW_ERASE | SW_INVALIDATE);
    }
};
LRESULT CALLBACK modelInput(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto &d = *reinterpret_cast<Dialog *>(data);
    int id = GetDlgCtrlID(h);
    HWND canvas = d.child(ID_PREVIEW);
    auto point = [&] {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        MapWindowPoints(h, canvas, &p, 1);
        return p;
    };
    auto hit = [&](POINT p) {
        if (d.client)
            return 0;
        auto m = d.model();
        float x = d.dip(p.x), y = d.dip(p.y);
        if (x < m.note.X || x > m.note.GetRight())
            return 0;
        if (std::abs(y - m.headLine()) <= 7)
            return ID_HEADER;
        return std::abs(y - m.inputLine()) <= 7 ? ID_INPUT : 0;
    };
    switch (msg) {
    case WM_SETCURSOR: {
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(canvas, &p);
        if (id != ID_PREVIEW || hit(p) || d.dragging) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        auto p = point();
        int handle = id == ID_PREVIEW ? hit(p) : id;
        if (!handle)
            return 0;
        auto m = d.model();
        d.dragging = handle;
        d.grab = d.dip(p.y) - (handle == ID_HEADER ? m.headLine() : m.inputLine());
        SetFocus(d.child(handle));
        SetCapture(canvas);
        d.layoutHint();
        d.invalidate(handle);
        return 0;
    }
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (d.dragging && GetCapture() == canvas) {
            d.dragTo(d.dip(point().y));
            if (msg == WM_LBUTTONUP)
                ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (h == canvas) {
            d.dragging = 0;
            d.layoutHint();
            d.invalidate(ID_HEADER);
            d.invalidate(ID_INPUT);
        }
        break;
    case WM_GETDLGCODE:
        if (id != ID_PREVIEW)
            return DefSubclassProc(h, msg, w, l) | DLGC_WANTARROWS;
        break;
    case WM_KEYDOWN:
        if (id != ID_PREVIEW && (w == VK_UP || w == VK_DOWN || w == VK_HOME)) {
            auto m = d.model();
            int percent = int(std::lround((id == ID_HEADER ? m.header : m.input) * 100 / noteHeight));
            int step = (GetKeyState(VK_SHIFT) < 0 ? 5 : 1) * (id == ID_HEADER ? 1 : -1);
            d.changeBoundary(id, w == VK_HOME ? 0 : percent + (w == VK_UP ? -step : step));
            return 0;
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        d.layoutHint();
        InvalidateRect(h, nullptr, FALSE);
        break;
    }
    return DefSubclassProc(h, msg, w, l);
}
LRESULT CALLBACK sliderInput(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto &d = *reinterpret_cast<Dialog *>(data);
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(w);
        RECT r{}, thumb{};
        GetClientRect(h, &r);
        SendMessageW(h, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        {
            Art a(dc, r, h);
            const auto &c = d.colors();
            a.box({0, 0, a.w, a.h}, c.paper);
            float x = d.dip(thumb.left + thumb.right) / 2, y = a.h / 2, rad = std::min(5.f, y - 1);
            a.box({4, y - 1.6f, a.w - 8, 3.2f}, c.line, 1.6f);
            a.box({4, y - 1.6f, std::max(0.f, x - 4), 3.2f}, c.accent, 1.6f);
            a.box({x - rad, y - rad, 2 * rad, 2 * rad}, c.accent, rad);
            if (GetFocus() == h) {
                float outer = rad + 2;
                a.border({x - outer, y - outer, 2 * outer, 2 * outer}, c.accent, outer);
            }
        }
        if (msg == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    LRESULT result = DefSubclassProc(h, msg, w, l);
    if ((msg == WM_MOUSEMOVE && (w & MK_LBUTTON)) || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_KEYDOWN || msg == TBM_SETPOS || msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
        InvalidateRect(h, nullptr, FALSE);
    return result;
}
INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *d = reinterpret_cast<Dialog *>(GetWindowLongPtrW(h, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        d = new Dialog(*reinterpret_cast<Dialog *>(l));
        d->h = h;
        SetWindowLongPtrW(h, DWLP_USER, reinterpret_cast<LONG_PTR>(d));
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&d->graphics, &input, nullptr) != Gdiplus::Ok) {
            DestroyWindow(h);
            return FALSE;
        }
        LOGFONTW lf{};
        GetObjectW(reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)), sizeof(lf), &lf);
        lf.lfHeight = -d->px(17);
        lf.lfWeight = FW_SEMIBOLD;
        d->heading = CreateFontIndirectW(&lf);
        for (int id : {ID_MODEL_TITLE, ID_LIBRARY_TITLE, ID_COLORS_TITLE})
            SendDlgItemMessageW(h, id, WM_SETFONT, reinterpret_cast<WPARAM>(d->heading), FALSE);
        SendDlgItemMessageW(h, ID_PRESET_NAME, EM_SETLIMITTEXT, 24, 0);
        SendDlgItemMessageW(h, ID_PRESETS, LB_SETITEMHEIGHT, 0, d->px(34));
        for (int id : {ID_VIEW_ALPHA, ID_CLIENT_ALPHA, ID_RADIUS}) {
            SendDlgItemMessageW(h, id, TBM_SETRANGE, FALSE,
                                id == ID_RADIUS ? MAKELPARAM(0, 56) : MAKELPARAM(20, 100));
            SetWindowSubclass(d->child(id), sliderInput, 1, reinterpret_cast<DWORD_PTR>(d));
        }
        for (int id : {ID_HEADER, ID_INPUT, ID_PREVIEW})
            SetWindowSubclass(d->child(id), modelInput, 1, reinterpret_cast<DWORD_PTR>(d));
        d->fitToWorkArea();
        d->populate();
        d->select(d->index);
        SetNoteSettingsTheme(h, d->dark);
        return TRUE;
    }
    if (!d)
        return FALSE;
    switch (msg) {
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT:
        d->background(reinterpret_cast<HDC>(w));
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(h, &ps);
        d->background(dc);
        EndPaint(h, &ps);
        return TRUE;
    }
    case WM_VSCROLL:
        if (!l) {
            d->scroll(LOWORD(w));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        if (GetWindowLongPtrW(h, GWL_STYLE) & WS_VSCROLL) {
            d->scroll(GET_WHEEL_DELTA_WPARAM(w) > 0 ? SB_LINEUP : SB_LINEDOWN);
            return TRUE;
        }
        break;
    case WM_HSCROLL:
        d->readSliders();
        return TRUE;
    case WM_MEASUREITEM:
        if (reinterpret_cast<MEASUREITEMSTRUCT *>(l)->CtlID == ID_PRESETS) {
            reinterpret_cast<MEASUREITEMSTRUCT *>(l)->itemHeight = d->px(34);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        d->item(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
        return TRUE;
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG:
    case WM_CTLCOLOREDIT: {
        const auto &c = d->colors();
        bool rail = l && reinterpret_cast<HWND>(l) != h &&
                    d->childRect(reinterpret_cast<HWND>(l)).left < d->railEnd();
        return controlBrush(w, msg == WM_CTLCOLOREDIT ? c.field : rail ? c.sidebar : c.paper, c.ink);
    }
    case WM_COMMAND: {
        int id = LOWORD(w), code = HIWORD(w);
        if (id == IDCANCEL) {
            DestroyWindow(h);
            return TRUE;
        }
        if (id == ID_PRESETS && code == LBN_SELCHANGE)
            d->select(int(SendDlgItemMessageW(h, id, LB_GETCURSEL, 0, 0)));
        else if (id == ID_VIEWER_TAB || id == ID_CLIENT_TAB)
            d->tab(id == ID_CLIENT_TAB);
        else if (id >= ID_FRAME_AUTO && id <= ID_FRAME_DARK) {
            d->draft.frame = id - ID_FRAME_AUTO;
            for (int i = ID_FRAME_AUTO; i <= ID_FRAME_DARK; ++i)
                d->invalidate(i);
            d->invalidate(ID_PREVIEW);
        } else if (id == ID_AUTO_LAYOUT) {
            d->draft.headerPercent = 0;
            d->draft.inputPercent = 0;
            d->updateModel();
        } else if (id == ID_DEFAULT_NOTE) {
            d->preferred = !d->preferred;
            d->invalidate(id);
        } else if (id >= ID_BG_COLOR && id <= ID_TEXT_COLOR)
            d->choose(id);
        else if (id == ID_SAVE_NOTE || id == ID_COPY_NOTE || id == IDOK)
            d->save(id == ID_COPY_NOTE);
        else if (id == ID_PRESET_NAME && (code == EN_KILLFOCUS || code == EN_SETFOCUS))
            InvalidateRect(h, nullptr, FALSE);
        else
            return FALSE;
        return TRUE;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return TRUE;
    case WM_NCDESTROY:
        SendMessageW(GetParent(h), SettingsClosed, 0, reinterpret_cast<LPARAM>(h));
        SetWindowLongPtrW(h, DWLP_USER, 0);
        delete d;
        break;
    }
    return FALSE;
}
} // namespace
HWND OpenNoteSettings(HWND parent, NotePresets &library, bool dark, int selected) {
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_BAR_CLASSES};
    InitCommonControlsEx(&init);
    Dialog d{&library, selected, dark};
    return CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_NOTE_SETTINGS), parent, proc,
                              reinterpret_cast<LPARAM>(&d));
}
void SetNoteSettingsTheme(HWND h, bool dark) {
    if (!h)
        return;
    auto d = reinterpret_cast<Dialog *>(GetWindowLongPtrW(h, DWLP_USER));
    if (!d)
        return;
    d->dark = dark;
    BOOL value = dark;
    DwmSetWindowAttribute(h, 20, &value, sizeof(value));
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}
