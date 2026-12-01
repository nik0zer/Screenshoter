#include "note_presets.hpp"
#include "note_settings_ids.h"
#include "supervisor_theme.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>

namespace {
struct Dialog {
    NotePresets *library{};
    int index{};
    bool dark{};
    NotePreset draft;
    bool editingClient = false;
    COLORREF custom[16]{};
    HWND h{};
    void fitToWorkArea() {
        RECT window{}, client{};
        GetWindowRect(h, &window);
        GetClientRect(h, &client);
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(GetParent(h), MONITOR_DEFAULTTONEAREST), &info))
            return;
        auto work = info.rcWork;
        int available = work.bottom - work.top;
        int width = window.right - window.left, height = window.bottom - window.top;
        if (height <= available)
            return;
        int bar = GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(h));
        SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) | WS_VSCROLL);
        SetWindowPos(h, nullptr,
                     std::clamp<LONG>(window.left, work.left, std::max(work.left, work.right - width - bar)),
                     work.top, width + bar, available, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        RECT page{};
        GetClientRect(h, &page);
        SCROLLINFO si{sizeof(si), SIF_RANGE | SIF_PAGE, 0, client.bottom - 1, UINT(page.bottom)};
        SetScrollInfo(h, SB_VERT, &si, TRUE);
    }
    void scroll(int code) {
        SCROLLINFO si{sizeof(si), SIF_ALL};
        if (!GetScrollInfo(h, SB_VERT, &si))
            return;
        int pos = si.nPos, step = MulDiv(28, GetDpiForWindow(h), 96);
        switch (code) {
        case SB_LINEUP:
            pos -= step;
            break;
        case SB_LINEDOWN:
            pos += step;
            break;
        case SB_PAGEUP:
            pos -= int(si.nPage);
            break;
        case SB_PAGEDOWN:
            pos += int(si.nPage);
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            pos = si.nTrackPos;
            break;
        case SB_TOP:
            pos = si.nMin;
            break;
        case SB_BOTTOM:
            pos = si.nMax;
            break;
        default:
            return;
        }
        int old = si.nPos;
        si.nPos = pos;
        si.fMask = SIF_POS;
        pos = SetScrollInfo(h, SB_VERT, &si, TRUE);
        ScrollWindowEx(h, 0, old - pos, nullptr, nullptr, nullptr, nullptr,
                       SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    }
    const SupervisorColors &colors() const { return dark ? darkColors : lightColors; }
    void update() {
        const auto slider = [&](int id) { return int(SendDlgItemMessageW(h, id, TBM_GETPOS, 0, 0)); };
        draft.viewerOpacity = slider(ID_VIEW_ALPHA);
        draft.clientOpacity = slider(ID_CLIENT_ALPHA);
        draft.radius = slider(ID_RADIUS);
        int header = slider(ID_HEADER), input = slider(ID_INPUT);
        draft.headerPercent = header ? header + 7 : 0;
        draft.inputPercent = input ? input + 11 : 0;
        draft.frame = int(SendDlgItemMessageW(h, ID_FRAME, CB_GETCURSEL, 0, 0));
        std::wstring labels[] = {std::to_wstring(draft.viewerOpacity) + L" %",
                                 std::to_wstring(draft.clientOpacity) + L" %",
                                 std::to_wstring(draft.radius) + L" DIP",
                                 header ? std::to_wstring(draft.headerPercent) + L" %" : L"Авто",
                                 input ? std::to_wstring(draft.inputPercent) + L" %" : L"Авто"};
        for (int i = 0; i < 5; ++i)
            SetDlgItemTextW(h, ID_VALUE_FIRST + i, labels[i].c_str());
        InvalidateRect(GetDlgItem(h, ID_PREVIEW), nullptr, FALSE);
    }
    void select(int next) {
        index = next;
        draft = library->all().at(index);
        SendDlgItemMessageW(h, ID_PRESETS, CB_SETCURSEL, index, 0);
        editingClient = false;
        SendDlgItemMessageW(h, ID_COLOR_TARGET, CB_SETCURSEL, draft.clientColors ? 1 : 0, 0);
        SetDlgItemTextW(h, ID_PRESET_NAME, draft.name.c_str());
        SendDlgItemMessageW(h, ID_FRAME, CB_SETCURSEL, draft.frame, 0);
        const int pos[] = {draft.viewerOpacity, draft.clientOpacity, draft.radius,
                           draft.headerPercent ? draft.headerPercent - 7 : 0,
                           draft.inputPercent ? draft.inputPercent - 11 : 0};
        for (int i = 0; i < 5; ++i)
            SendDlgItemMessageW(h, ID_VIEW_ALPHA + i, TBM_SETPOS, TRUE, pos[i]);
        CheckDlgButton(h, ID_DEFAULT_NOTE, index == library->preferred() ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(h, ID_RESULT_NOTE, L"");
        update();
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    void populate() {
        SendDlgItemMessageW(h, ID_PRESETS, CB_RESETCONTENT, 0, 0);
        for (const auto &p : library->all())
            SendDlgItemMessageW(h, ID_PRESETS, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
    }
    void selectColors(int target) {
        editingClient = target == 2;
        if (!target)
            draft.clientColors.reset();
        else if (!draft.clientColors)
            draft.clientColors = draft.colors;
        for (int id = ID_BG_COLOR; id <= ID_TEXT_COLOR; ++id)
            InvalidateRect(GetDlgItem(h, id), nullptr, FALSE);
        update();
    }
    const NoteColors &swatches() const { return editingClient ? draft.publishedColors() : draft.colors; }
    void choose(int id) {
        CHOOSECOLORW choice{sizeof(choice)};
        choice.hwndOwner = h;
        auto &colors = editingClient ? *draft.clientColors : draft.colors;
        auto &swatch = id == ID_BG_COLOR     ? colors.background
                       : id == ID_TEXT_COLOR ? colors.text
                                             : colors.bubble;
        choice.rgbResult = gdiColor(swatch);
        choice.lpCustColors = custom;
        choice.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&choice)) {
            swatch = gdiColor(choice.rgbResult);
            InvalidateRect(GetDlgItem(h, id), nullptr, FALSE);
            update();
        }
    }
    void save(bool copy) {
        wchar_t name[25]{};
        GetDlgItemTextW(h, ID_PRESET_NAME, name, 25);
        draft.name = name;
        std::wstring status;
        if (library->save(index, draft, copy, IsDlgButtonChecked(h, ID_DEFAULT_NOTE) == BST_CHECKED,
                          status)) {
            populate();
            select(index);
            SendMessageW(GetParent(h), PresetSaved, index, 0);
            status = L"Сохранено · " + library->all()[index].name;
        }
        SetDlgItemTextW(h, ID_RESULT_NOTE, status.c_str());
    }
};
void fill(HDC dc, RECT r, unsigned rgb, int rad = 0) {
    auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, gdiColor(rgb));
    if (rad)
        RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    else
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}
void caption(HDC dc, const wchar_t *s, RECT r, unsigned rgb, UINT align = DT_LEFT) {
    SetTextColor(dc, gdiColor(rgb));
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | align);
}
unsigned blend(unsigned color, unsigned base, int pct) {
    unsigned out = 0;
    for (int shift : {0, 8, 16})
        out |= unsigned(MulDiv((color >> shift & 255) * pct + (base >> shift & 255) * (100 - pct), 1, 100))
               << shift;
    return out;
}
void preview(const Dialog &d, HDC dc, RECT r) {
    const auto &p = d.draft;
    const auto &frame = (p.frame == 2 || (!p.frame && d.dark)) ? darkColors : lightColors;
    int width = r.right - r.left, height = r.bottom - r.top, pad = width / 24;
    fill(dc, r, d.colors().sidebar, pad);
    int line = height / 10, x = r.left + pad, w = width - 2 * pad, y = r.top + pad;
    caption(dc, L"У супервайзера", {x, y, x + w, y + line}, d.colors().ink);
    y += line;
    int ph = height * 42 / 100;
    int top = std::max(3, int(ph * p.headerHeight(374) / 374)), input = int(ph * p.inputHeight(374) / 374);
    int area = ph - top - input - 2 * pad / 3;
    int rad = MulDiv(p.radius, w, 426);
    // Give each sample both a bright and dark backdrop so opacity is visible in either app theme.
    auto sample = [&](bool viewer, int ny, unsigned backdrop) {
        const auto &colors = viewer ? p.colors : p.publishedColors();
        int alpha = viewer ? p.viewerOpacity : p.clientOpacity;
        int nh = viewer ? ph : area;
        fill(dc, {x, ny, x + w, ny + nh}, backdrop);
        int edge = std::max(2, pad / 3);
        if (viewer) {
            fill(dc, {x + edge, ny + edge, x + w - edge, ny + ph - edge}, blend(frame.field, backdrop, alpha),
                 rad);
            fill(dc, {x + pad, ny + top / 2, x + w / 3, ny + top / 2 + 2},
                 blend(frame.muted, backdrop, alpha));
            fill(dc, {x + pad, ny + ph - input, x + w - pad, ny + ph - pad / 2},
                 blend(frame.selection, backdrop, alpha), pad / 2);
            ny += top;
        }
        nh = area;

        fill(dc, {x + edge, ny + edge, x + w - edge, ny + nh - edge},
             blend(colors.background, backdrop, alpha), rad);
        RECT bubble{x + 2 * pad, ny + pad / 2, x + w - pad, ny + nh - pad / 2};
        fill(dc, bubble, blend(colors.bubble, backdrop, alpha), pad / 2);
        caption(dc, L"Пример подсказки", bubble, blend(colors.text, backdrop, alpha), DT_CENTER);
    };
    auto bothBackdrops = [&](bool viewer, int ny) {
        for (int side = 0; side < 2; ++side) {
            int state = SaveDC(dc);
            IntersectClipRect(dc, x + w * side / 2, ny, x + w * (side + 1) / 2, ny + (viewer ? ph : area));
            sample(viewer, ny, side ? 0x344354 : 0xCFD7DF);
            RestoreDC(dc, state);
        }
    };
    bothBackdrops(true, y);
    y += ph + pad;
    caption(dc, L"У клиента", {x, y, x + w, y + line}, d.colors().ink);
    bothBackdrops(false, y + line);
}
void paintControl(const Dialog &d, const DRAWITEMSTRUCT &i) {
    auto dc = i.hDC;
    auto r = i.rcItem;
    int saved = SaveDC(dc);
    SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(d.h, WM_GETFONT, 0, 0)));
    if (i.CtlID == ID_PREVIEW)
        preview(d, dc, r);
    else if (i.CtlID == ID_SAVE_NOTE || i.CtlID == ID_COPY_NOTE || i.CtlID == IDCANCEL) {
        const auto &c = d.colors();
        bool primary = i.CtlID == ID_SAVE_NOTE;
        bool down = i.itemState & ODS_SELECTED;
        int radius = (r.bottom - r.top) / 6;
        fill(dc, r, c.paper);
        fill(dc, r, primary ? c.accent : c.line, radius);
        InflateRect(&r, -1, -1);
        fill(dc, r, primary ? (down ? c.accentDown : c.accent) : (down ? c.down : c.field), radius);
        wchar_t label[32]{};
        GetWindowTextW(i.hwndItem, label, 32);
        caption(dc, label, r, primary ? c.onAccent : c.ink, DT_CENTER);
        if (i.itemState & ODS_FOCUS) {
            InflateRect(&r, -3, -3);
            DrawFocusRect(dc, &r);
        }
    } else {
        const auto &c = d.colors();
        int inset = (r.bottom - r.top) / 5;
        fill(dc, r, c.paper);
        fill(dc, r, (i.itemState & ODS_SELECTED) ? c.down : c.field, inset);
        RECT sw{inset, inset, r.bottom - inset, r.bottom - inset};
        fill(dc, sw, c.fieldBorder, inset / 2);
        InflateRect(&sw, -1, -1);
        unsigned rgb = i.CtlID == ID_BG_COLOR     ? d.swatches().background
                       : i.CtlID == ID_TEXT_COLOR ? d.swatches().text
                                                  : d.swatches().bubble;
        fill(dc, sw, rgb, inset / 2);
        wchar_t label[16]{};
        GetWindowTextW(i.hwndItem, label, 16);
        r.left = sw.right + inset;
        caption(dc, label, r, c.ink);
        if (i.itemState & ODS_FOCUS)
            DrawFocusRect(dc, &i.rcItem);
    }
    RestoreDC(dc, saved);
}
INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto d = reinterpret_cast<Dialog *>(GetWindowLongPtrW(h, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        d = new Dialog(*reinterpret_cast<Dialog *>(l));
        d->h = h;
        SetWindowLongPtrW(h, DWLP_USER, reinterpret_cast<LONG_PTR>(d));
        SendDlgItemMessageW(h, ID_PRESET_NAME, EM_SETLIMITTEXT, 24, 0);
        for (auto label : {L"Оба экрана", L"Только супервайзер", L"Только клиент"})
            SendDlgItemMessageW(h, ID_COLOR_TARGET, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        for (auto s : {L"Как в супервайзере", L"Светлое", L"Тёмное"})
            SendDlgItemMessageW(h, ID_FRAME, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        std::array<int, 5> lo{20, 20, 0, 0, 0}, hi{100, 100, 56, 21, 34};
        for (int i = 0; i < 5; ++i)
            SendDlgItemMessageW(h, ID_VIEW_ALPHA + i, TBM_SETRANGE, FALSE, MAKELPARAM(lo[i], hi[i]));
        d->fitToWorkArea();
        d->populate();
        d->select(d->index);
        SetNoteSettingsTheme(h, d->dark);
        return TRUE;
    }
    if (!d)
        return FALSE;
    switch (msg) {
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
    case WM_NOTIFY: {
        const auto *cd = reinterpret_cast<NMCUSTOMDRAW *>(l);
        if (cd->hdr.code != NM_CUSTOMDRAW || cd->hdr.idFrom < ID_VIEW_ALPHA || cd->hdr.idFrom > ID_INPUT)
            break;
        if (cd->dwDrawStage == CDDS_PREPAINT) {
            SetWindowLongPtrW(h, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
            return TRUE;
        }
        if (cd->dwDrawStage != CDDS_ITEMPREPAINT)
            break;
        RECT rc = cd->rc;
        const auto &c = d->colors();
        if (cd->dwItemSpec == TBCD_CHANNEL) {
            RECT thumb{};
            SendMessageW(cd->hdr.hwndFrom, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
            int y = (thumb.top + thumb.bottom) / 2, end = (thumb.left + thumb.right) / 2;
            int edge = std::max(1, int((thumb.bottom - thumb.top) / 12));
            fill(cd->hdc, {rc.left, y - edge, rc.right, y + edge}, c.line, edge);
            fill(cd->hdc, {rc.left, y - edge, end, y + edge}, c.accent, edge);
        } else if (cd->dwItemSpec == TBCD_THUMB) {
            int rad = (rc.right - rc.left) / 2;
            fill(cd->hdc, rc, c.accent, rad);
        } else
            break;
        SetWindowLongPtrW(h, DWLP_MSGRESULT, CDRF_SKIPDEFAULT);
        return TRUE;
    }
    case WM_HSCROLL:
        d->update();
        return TRUE;
    case WM_DRAWITEM:
        paintControl(*d, *reinterpret_cast<DRAWITEMSTRUCT *>(l));
        return TRUE;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        const auto &c = d->colors();
        HDC dc = reinterpret_cast<HDC>(w);
        auto bg = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX ? c.field : c.paper;
        SetBkColor(dc, gdiColor(bg));
        SetTextColor(dc, gdiColor(c.ink));
        SetDCBrushColor(dc, gdiColor(bg));
        return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id == IDCANCEL)
            DestroyWindow(h);
        else if (id == ID_PRESETS && HIWORD(w) == CBN_SELCHANGE) {
            int n = int(SendDlgItemMessageW(h, id, CB_GETCURSEL, 0, 0));
            if (n >= 0)
                d->select(n);
        } else if (id == ID_COLOR_TARGET && HIWORD(w) == CBN_SELCHANGE)
            d->selectColors(int(SendDlgItemMessageW(h, id, CB_GETCURSEL, 0, 0)));
        else if (id == ID_FRAME && HIWORD(w) == CBN_SELCHANGE)
            d->update();
        else if (id >= ID_BG_COLOR && id <= ID_TEXT_COLOR)
            d->choose(id);
        else if (id == ID_SAVE_NOTE || id == ID_COPY_NOTE || id == IDOK)
            d->save(id == ID_COPY_NOTE);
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
