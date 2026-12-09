#include "supervisor_view.hpp"
#include "stop_button.hpp"
#include "control.h"
#include <algorithm>
#include <sstream>
#include <cstdlib>
#include <dwmapi.h>
#include <windowsx.h>

namespace {
constexpr const wchar_t *themeLabels[] = {L"Как на устройстве", L"Светлая", L"Тёмная"};
constexpr const wchar_t *themeValues[] = {L"system", L"light", L"dark"};
bool windowsAppsAreDark() {
    DWORD light = 1, bytes = sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes) == ERROR_SUCCESS &&
           !light;
}
D2D1_COLOR_F color(unsigned rgb) {
    return D2D1::ColorF(rgb);
}
template <class T> void release(T *&p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}
std::wstring windowText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}
LRESULT CALLBACK themeRadio(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    if (m == WM_PAINT || m == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        DRAWITEMSTRUCT item{};
        item.hDC = m == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(w);
        item.hwndItem = h;
        item.CtlID = GetDlgCtrlID(h);
        GetClientRect(h, &item.rcItem);
        if (GetFocus() == h && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))
            item.itemState |= ODS_FOCUS;
        reinterpret_cast<SupervisorView *>(data)->drawItem(item);
        if (m == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND)
        return 1;
    return DefSubclassProc(h, m, w, l);
}
LRESULT CALLBACK mouseButton(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_MOUSEMOVE && !GetPropW(h, L"ScreenshoterHover")) {
        TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, h, 0};
        TrackMouseEvent(&event);
        SetPropW(h, L"ScreenshoterHover", reinterpret_cast<HANDLE>(1));
        InvalidateRect(h, nullptr, FALSE);
    } else if (m == WM_MOUSELEAVE) {
        RemovePropW(h, L"ScreenshoterHover");
        InvalidateRect(h, nullptr, FALSE);
    }
    return DefSubclassProc(h, m, w, l);
}
LRESULT CALLBACK listKeys(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_KEYDOWN) {
        int action = w == VK_RETURN   ? SelectSaved
                     : w == VK_F2     ? RenameDevice
                     : w == VK_DELETE ? ForgetDevice
                                      : 0;
        if (action) {
            PostMessage(GetParent(h), WM_COMMAND, action, 0);
            return 0;
        }
    }
    if (m == WM_GETDLGCODE && w == VK_RETURN)
        return DLGC_WANTMESSAGE;
    if (m == WM_RBUTTONDOWN) {
        auto hit = SendMessage(h, LB_ITEMFROMPOINT, 0, l);
        if (!HIWORD(hit)) {
            SendMessage(h, LB_SETCURSEL, LOWORD(hit), 0);
            SendMessage(GetParent(h), WM_COMMAND, MAKEWPARAM(DeviceList, LBN_SELCHANGE), (LPARAM)h);
        }
    }
    return DefSubclassProc(h, m, w, l);
}
LRESULT CALLBACK editKeys(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_GETDLGCODE && (w == VK_RETURN || w == VK_ESCAPE))
        return DLGC_WANTMESSAGE;
    if (m == WM_KEYDOWN && (w == VK_RETURN || (w == VK_ESCAPE && GetDlgCtrlID(h) == AliasEdit))) {
        int action = w == VK_ESCAPE ? CancelRename : GetDlgCtrlID(h) == AliasEdit ? SaveName : Connect;
        PostMessage(GetParent(h), WM_COMMAND, action, 0);
        return 0;
    }
    return DefSubclassProc(h, m, w, l);
}
} // namespace
std::wstring FromUtf8(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(n, 0);
    if (n)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}
std::string ToUtf8(const std::wstring &s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    if (n)
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
int SupervisorView::px(int dip) const {
    return MulDiv(dip, dpi, 96);
}
HWND SupervisorView::child(const wchar_t *cls, const wchar_t *title, int id, DWORD style) {
    return CreateWindowW(cls, title, WS_CHILD | style, 0, 0, 1, 1, parent, (HMENU)(INT_PTR)id,
                         GetModuleHandle(nullptr), nullptr);
}
HWND SupervisorView::button(const wchar_t *title, int id) {
    HWND h = child(L"BUTTON", title, id, BS_OWNERDRAW | WS_TABSTOP);
    SetWindowSubclass(h, mouseButton, 1, 0);
    return h;
}
bool SupervisorView::create(HWND p) {
    parent = p;
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&init);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory)) ||
        FAILED(
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&writer)))
        return false;
    const float sizes[] = {12, 14, 18, 29, 25};
    for (size_t i = 0; i < formats.size(); ++i) {
        if (FAILED(writer->CreateTextFormat(
                L"Segoe UI", nullptr, i >= 2 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sizes[i], L"ru-RU", &formats[i])))
            return false;
        formats[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        formats[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (const auto *dir = _wgetenv(L"LOCALAPPDATA")) {
        settingsPath = std::wstring(dir) + L"\\Screenshoter\\supervisor\\appearance.ini";
        wchar_t value[32]{};
        GetPrivateProfileStringW(L"Appearance", L"Theme", L"system", value, 32, settingsPath.c_str());
        if (wcscmp(value, themeValues[1]) == 0)
            theme = SupervisorTheme::Light;
        else if (wcscmp(value, themeValues[2]) == 0)
            theme = SupervisorTheme::Dark;
    }
    address = child(L"EDIT", L"", AddressEdit, ES_AUTOHSCROLL | WS_TABSTOP);
    SetWindowSubclass(address, editKeys, 1, 0);
    SendMessageW(address, EM_SETCUEBANNER, TRUE, (LPARAM)L"Например, 192.168.1.20");
    SendMessage(address, EM_SETLIMITTEXT, 45, 0);
    connect = button(L"Подключиться", Connect);
    disconnect = button(L"Отключиться", Disconnect);
    start = button(L"Projection", Start);
    list = child(L"LISTBOX", L"Мои устройства", DeviceList,
                 LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL |
                     WS_TABSTOP);
    SetWindowSubclass(list, listKeys, 1, 0);
    quick = button(L"Подключить", SelectSaved);
    more = button(L"···", SavedMenu);
    alias = child(L"EDIT", L"", AliasEdit, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL);
    SendMessage(alias, EM_SETLIMITTEXT, 64, 0);
    SetWindowSubclass(alias, editKeys, 1, 0);
    save = button(L"Сохранить", SaveName);
    cancel = button(L"Отмена", CancelRename);
    accept = button(L"Код совпадает", AcceptCode);
    decline = button(L"Отмена", CancelCode);
    code = child(L"STATIC", L"", PairCode, SS_OWNERDRAW);
    feedback = child(L"STATIC", L"", 0, SS_LEFT | SS_NOPREFIX);
    stop = CreateStopButton(p, Stop);
    appearance = button(L"Оформление заметок", NoteAppearance);
    devicesPage = button(L"Устройства", DevicesPage);
    tooltip =
        CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0,
                        0, 0, 0, p, nullptr, GetModuleHandle(nullptr), nullptr);
    TOOLINFOW ti{sizeof(ti)};
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = p;
    ti.uId = (UINT_PTR)connect;
    ti.lpszText = (LPWSTR)L"";
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    ti.uId = reinterpret_cast<UINT_PTR>(stop);
    ti.lpszText = const_cast<LPWSTR>(
        L"Двойной щелчок — остановить показ. Удерживайте и тяните, чтобы переместить кнопку.");
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    SendMessage(tooltip, TTM_SETMAXTIPWIDTH, 0, 360);
    for (int i = 0; i < 3; ++i) {
        auto h = child(L"BUTTON", themeLabels[i], ThemeSystem + i,
                       BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP | WS_TABSTOP : 0));
        if (!h || !SetWindowSubclass(h, themeRadio, 1, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        SetWindowSubclass(h, mouseButton, 1, 0);
        themeButtons[i] = h;
    }
    CheckRadioButton(parent, ThemeSystem, ThemeDark, ThemeSystem + static_cast<int>(theme));
    applyTheme();
    dpiChanged();
    return address && list && accept && tooltip && stop;
}
SupervisorView::~SupervisorView() {
    release(brush);
    release(surface);
    for (auto &f : formats)
        release(f);
    release(writer);
    release(factory);
    if (nativeFont)
        DeleteObject(nativeFont);
}
void SupervisorView::dpiChanged() {
    dpi = GetDpiForWindow(parent);
    if (!dpi)
        dpi = 96;
    HFONT old = nativeFont;
    nativeFont =
        CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    for (HWND h : {address, alias, list, feedback})
        SendMessage(h, WM_SETFONT, (WPARAM)nativeFont, TRUE);
    if (old)
        DeleteObject(old);
    SendMessage(list, LB_SETITEMHEIGHT, 0, px(58));
    layout();
}
void SupervisorView::place(HWND h, int x, int y, int w, int height) {
    SetWindowPos(h, nullptr, px(x), px(y), px(std::max(1, w)), px(std::max(1, height)),
                 SWP_NOZORDER | SWP_NOACTIVATE);
}
void SupervisorView::layout() {
    if (!parent || !devicesPage)
        return;
    RECT r{};
    GetClientRect(parent, &r);
    width = MulDiv(r.right, 96, dpi);
    height = MulDiv(r.bottom, 96, dpi);
    rail = std::clamp(width / 4, 205, 272);
    int pad = width < 820 ? 24 : 36;
    left = rail + pad;
    content = width - left - pad;
    form = std::clamp(height / 2 - 36, 202, 248);
    place(list, 10, 106, rail - 20, height - 302);
    place(quick, 18, height - 98, rail - 86, 35);
    place(more, rail - 60, height - 98, 42, 35);
    place(alias, 18, height - 146, rail - 36, 32);
    place(save, 18, height - 98, rail - 116, 35);
    place(cancel, rail - 90, height - 98, 72, 35);
    place(appearance, 18, height - 50, rail - 36, 34);
    place(start, left, form - 63, 138, 38);
    place(disconnect, left + 150, form - 63, 128, 38);
    int connectWidth = width < 820 ? 132 : 152;
    place(address, left + 10, form + 89, content - connectWidth - 30, 24);
    place(connect, left + content - connectWidth, form + 80, connectWidth, 42);
    place(code, left, form + 50, content, 42);
    place(accept, left, form + 157, 146, 38);
    place(decline, left + 156, form + 157, 96, 38);
    place(feedback, left, form + 137, content, std::max(25, height - form - 203));
    place(devicesPage, width - 130, 12, 116, 34);
    const int options = left + content - 290;
    place(themeButtons[0], options, height - 48, 130, 32);
    place(themeButtons[1], options + 133, height - 48, 77, 32);
    place(themeButtons[2], options + 213, height - 48, 77, 32);
    InvalidateRect(parent, nullptr, FALSE);
}
void SupervisorView::refresh() {
    bool home = !inVideo, pairing = pairId != 0, editing = !editingKey.empty();
    auto show = [](HWND h, bool visible) { ShowWindow(h, visible ? SW_SHOWNA : SW_HIDE); };
    for (HWND h : {address, connect})
        show(h, home && !pairing);
    for (HWND h : {code, accept, decline})
        show(h, home && pairing);
    show(feedback, home && !pairing && !notice.empty());
    show(start, home && linked);
    show(disconnect, home && linked);
    show(list, home && !devices.empty());
    show(quick, home && !devices.empty() && !editing);
    show(more, home && !devices.empty() && !editing);
    for (HWND h : {alias, save, cancel})
        show(h, home && editing);
    show(appearance, home);
    show(devicesPage, inVideo);
    for (HWND h : themeButtons)
        show(h, home);
    SetWindowTextW(connect, connecting ? L"Подключение…" : linked ? L"Переподключиться" : L"Подключиться");
    SetWindowTextW(start, playing ? L"Вернуться к показу" : L"Projection");
    SetWindowTextW(code, pairValue.c_str());
    EnableWindow(connect, !connecting);
    EnableWindow(quick, !connecting);
    InvalidateRect(parent, nullptr, FALSE);
    InvalidateRect(list, nullptr, FALSE);
}
void SupervisorView::showNotice(const std::wstring &s) {
    notice = s;
    SetWindowTextW(feedback, s.c_str());
    ShowWindow(feedback, !inVideo && !pairId && !s.empty() ? SW_SHOWNA : SW_HIDE);
}
SavedDevice SupervisorView::selected() const {
    int i = (int)SendMessage(list, LB_GETCURSEL, 0, 0);
    return i >= 0 && i < (int)devices.size() ? devices[i] : SavedDevice{};
}
std::wstring SupervisorView::nameFor(const std::wstring &key) const {
    for (auto &d : devices)
        if (d.key == key)
            return d.name;
    return {};
}
void SupervisorView::reload(bool selectActive) {
    auto keep = selectActive ? activeKey : selected().key;
    char *raw = ControlDeviceList();
    std::istringstream input(raw ? raw : "");
    ControlReleaseText(raw);
    devices.clear();
    SendMessage(list, WM_SETREDRAW, FALSE, 0);
    SendMessage(list, LB_RESETCONTENT, 0, 0);
    std::string row;
    int index = 0;
    while (std::getline(input, row)) {
        std::istringstream fields(row);
        std::array<std::wstring, 4> v{};
        for (auto &f : v) {
            std::string part;
            std::getline(fields, part, '\t');
            f = FromUtf8(part);
        }
        if (v[0].empty())
            continue;
        devices.push_back({v[0], v[1], v[2], v[3]});
        auto &d = devices.back();
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)d.name.c_str());
        if (d.key == (keep.empty() ? activeKey : keep))
            index = (int)devices.size() - 1;
    }
    SendMessage(list, LB_SETCURSEL, index, 0);
    SendMessage(list, WM_SETREDRAW, TRUE, 0);
    updateTip();
    refresh();
}
void SupervisorView::selectRow() {
    editingKey.clear();
    refresh();
}
std::wstring SupervisorView::typedAddress() const {
    return windowText(address);
}
void SupervisorView::updateTip() {
    if (!tooltip)
        return;
    auto ip = typedAddress();
    tip = ip.empty() ? L"Введите IPv4-адрес клиента."
                     : L"Адрес пока неизвестен. Для нового устройства нужно сверить код.";
    for (auto &d : devices)
        if (d.ip == ip && !ip.empty()) {
            tip = L"Последнее подключение по этому адресу: " + d.name + L". Ключ будет проверен.";
            break;
        }
    TOOLINFOW ti{sizeof(ti)};
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = parent;
    ti.uId = (UINT_PTR)connect;
    ti.lpszText = tip.data();
    SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}
void SupervisorView::showMenu(POINT pt) {
    if (selected().key.empty())
        return;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, RenameDevice, L"Переименовать");
    AppendMenuW(m, MF_STRING, ForgetDevice, L"Забыть устройство");
    if (pt.x == -1) {
        RECT r{};
        GetWindowRect(more, &r);
        pt = {r.left, r.bottom};
    }
    int action = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, parent, nullptr);
    DestroyMenu(m);
    if (action)
        PostMessage(parent, WM_COMMAND, action, 0);
}
void SupervisorView::beginRename() {
    auto d = selected();
    if (d.key.empty())
        return;
    editingKey = d.key;
    SetWindowTextW(alias, d.name.c_str());
    refresh();
    SetFocus(alias);
    SendMessage(alias, EM_SETSEL, 0, -1);
}
void SupervisorView::endRename() {
    editingKey.clear();
    refresh();
    SetFocus(list);
}
bool SupervisorView::storeName() {
    auto k = ToUtf8(editingKey), n = ToUtf8(windowText(alias));
    if (!ControlEditDevice(k.data(), n.data(), 0))
        return false;
    endRename();
    reload();
    return true;
}
void SupervisorView::chooseTheme(int action) {
    theme = static_cast<SupervisorTheme>(action - ThemeSystem);
    CheckRadioButton(parent, ThemeSystem, ThemeDark, action);
    applyTheme();
    if (settingsPath.empty() ||
        !WritePrivateProfileStringW(L"Appearance", L"Theme", themeValues[action - ThemeSystem],
                                    settingsPath.c_str()))
        showNotice(L"Не удалось сохранить тему для следующего запуска.");
}
void SupervisorView::applyTheme() {
    const BOOL dark =
        theme == SupervisorTheme::Dark || (theme == SupervisorTheme::System && windowsAppsAreDark());
    colors = dark ? &darkColors : &lightColors;
    constexpr DWORD darkFrame = 20, captionColor = 35, captionTextColor = 36;
    DwmSetWindowAttribute(parent, darkFrame, &dark, sizeof(dark));
    const COLORREF caption = gdiColor(colors->sidebar), captionText = gdiColor(colors->ink);
    DwmSetWindowAttribute(parent, captionColor, &caption, sizeof(caption));
    DwmSetWindowAttribute(parent, captionTextColor, &captionText, sizeof(captionText));
    SendMessageW(tooltip, TTM_SETTIPBKCOLOR, gdiColor(colors->field), 0);
    SendMessageW(tooltip, TTM_SETTIPTEXTCOLOR, gdiColor(colors->ink), 0);
    RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}
HBRUSH SupervisorView::controlColors(HDC dc, HWND control) const {
    unsigned bg = control == list                          ? colors->sidebar
                  : control == address || control == alias ? colors->field
                                                           : colors->paper;
    SetTextColor(dc, gdiColor(control == feedback ? colors->muted : colors->ink));
    SetBkColor(dc, gdiColor(bg));
    SetDCBrushColor(dc, gdiColor(bg));
    return reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH));
}

bool SupervisorView::beginDraw(HDC dc, const RECT &rc) {
    if (rc.right <= rc.left || rc.bottom <= rc.top || !factory)
        return false;
    if (!surface) {
        const auto properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (FAILED(factory->CreateDCRenderTarget(&properties, &surface)))
            return false;
        if (FAILED(surface->CreateSolidColorBrush(color(colors->ink), &brush))) {
            release(surface);
            return false;
        }
    }
    if (FAILED(surface->BindDC(dc, &rc)))
        return false;
    surface->SetDpi((float)dpi, (float)dpi);
    surface->BeginDraw();
    return true;
}
void SupervisorView::endDraw() {
    if (FAILED(surface->EndDraw())) {
        release(brush);
        release(surface);
        InvalidateRect(parent, nullptr, FALSE);
    }
}
void SupervisorView::box(float x, float y, float w, float h, unsigned rgb, float r) {
    if (w <= 0 || h <= 0)
        return;
    brush->SetColor(color(rgb));
    auto rect = D2D1::RectF(x, y, x + w, y + h);
    if (r)
        surface->FillRoundedRectangle(D2D1::RoundedRect(rect, r, r), brush);
    else
        surface->FillRectangle(rect, brush);
}
void SupervisorView::border(float x, float y, float w, float h, unsigned rgb, float r) {
    brush->SetColor(color(rgb));
    surface->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x + .5f, y + .5f, x + w - .5f, y + h - .5f), r, r), brush);
}
void SupervisorView::text(const std::wstring &s, float x, float y, float w, float h, int font, unsigned rgb,
                          bool center) {
    if (s.empty() || w <= 0 || h <= 0)
        return;
    brush->SetColor(color(rgb));
    auto *f = formats[font];
    f->SetTextAlignment(center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    surface->DrawText(s.data(), (UINT32)s.size(), f, D2D1::RectF(x, y, x + w, y + h), brush,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
void SupervisorView::monitor(float x, float y, float s, unsigned c) {
    border(x, y, s, s * .66f, c, s * .07f);
    box(x + s * .46f, y + s * .66f, s * .08f, s * .16f, c);
    box(x + s * .25f, y + s * .8f, s * .5f, std::max(1.3f, s * .052f), c, 1);
}
void SupervisorView::paint(HDC dc) {
    if (inVideo)
        return;
    RECT rc{};
    GetClientRect(parent, &rc);
    if (!beginDraw(dc, rc))
        return;
    surface->Clear(color(colors->paper));
    box(0, 0, (float)rail, (float)height, colors->sidebar);
    box(rail - 1, 0, 1, height, colors->line);
    box(20, 23, 33, 33, colors->accent, 8);
    monitor(27, 32, 19, colors->onAccent);
    text(L"Screenshoter", 63, 18, rail - 69, 43, 2, colors->ink);
    text(L"Мои устройства", 19, 75, rail - 75, 28, 1, colors->muted);
    text(std::to_wstring(devices.size()), rail - 52, 75, 32, 28, 1, colors->muted, true);
    if (devices.empty()) {
        monitor(23, 130, 25, colors->muted);
        text(L"Пока нет устройств", 21, 166, rail - 38, 25, 1, colors->ink);
        text(L"Здесь появятся ноутбуки", 21, 194, rail - 34, 20, 0, colors->muted);
        text(L"после первого сопряжения.", 21, 213, rail - 34, 20, 0, colors->muted);
    } else {
        int bottom = height - 188;
        box(18, bottom, rail - 36, 1, colors->line);
        auto d = selected();
        if (editingKey.empty()) {
            text(L"Отпечаток ключа", 19, bottom + 9, rail - 36, 18, 0, colors->muted);
            auto key = d.key.substr(0, 20);
            if (!key.empty())
                key = key.substr(0, 10) + L" " + key.substr(10) + L"…";
            text(key, 19, bottom + 29, rail - 36, 24, 1, colors->ink);
            text(d.mac.empty() ? L"MAC недоступен" : L"MAC  " + d.mac, 19, bottom + 54, rail - 33, 22, 0,
                 colors->muted);
        } else
            text(L"Имя устройства", 19, bottom + 12, rail - 38, 24, 1, colors->ink);
    }
    text(L"Соединение", left, 18, content - 158, 35, 2, colors->ink);
    box(left, height - 61, content, 1, colors->line);
    text(L"Тема", left, height - 48, content - 298, 32, 1, colors->muted);
    auto state = linked ? L"Подключено" : connecting ? L"Подключение…" : L"Нет подключения";
    float sx = left + content - 145;
    box(sx, 33, 8, 8, linked ? colors->connected : colors->offline, 4);
    text(state, sx + 15, 20, 132, 34, 1, colors->muted);
    int hero = form - 151;
    box(left, hero, 66, 59, linked ? colors->connectedBg : colors->idleBg, 9);
    monitor(left + 14, hero + 15, 38, linked ? colors->connected : colors->accent);
    std::wstring title = linked ? nameFor(activeKey) : L"Подключение к клиенту";
    if (linked && title.empty())
        title = peerIP;
    text(title, left + 82, hero - 3, content - 82, 40, 3, colors->ink);
    text(linked ? peerIP : L"Введите адрес или выберите устройство слева.", left + 83, hero + 36,
         content - 83, 24, 1, colors->muted);
    box(left, form, content, 1, colors->line);
    if (pairId) {
        text(L"Сопряжение с " + targetIP, left, form + 13, content, 34, 2, colors->ink);
        text(L"Сверьте код в меню клиента возле часов.", left, form + 97, content, 23, 1, colors->ink);
        text(pairNote.empty() ? L"На ноутбуке выберите «Разрешить этому супервайзеру…»." : pairNote, left,
             form + 120, content, 28, 0, colors->muted);
    } else {
        text(linked ? L"Подключиться к другому устройству" : L"Подключиться по IP", left, form + 15, content,
             38, 2, colors->ink);
        text(L"IPv4-адрес клиента", left, form + 53, content, 22, 0, colors->muted);
        int buttonWidth = width < 820 ? 132 : 152;
        box(left, form + 80, content - buttonWidth - 12, 42, colors->field, 5);
        border(left, form + 80, content - buttonWidth - 12, 42,
               GetFocus() == address ? colors->accent : colors->fieldBorder, 5);
    }
    endDraw();
}
void SupervisorView::drawListRow(const DRAWITEMSTRUCT &i) {
    const auto n = i.itemID;
    if (n >= devices.size())
        return;
    bool sel = i.itemState & ODS_SELECTED;
    auto &d = devices[n];
    float w = (i.rcItem.right - i.rcItem.left) * 96.f / dpi;
    surface->Clear(color(colors->sidebar));
    if (sel)
        box(0, 1, w, 55, colors->selection, 6);
    monitor(11, 21, 21, d.key == activeKey && linked ? colors->connected : colors->muted);
    text(d.name, 43, 6, w - 53, 25, 1, colors->ink);
    text(d.ip.empty() ? L"Адрес пока неизвестен" : d.ip, 43, 31, w - 51, 18, 0, colors->muted);
    if (i.itemState & ODS_FOCUS)
        border(1, 2, w - 2, 53, colors->accent, 5);
}
void SupervisorView::drawItem(const DRAWITEMSTRUCT &i) {
    if (!beginDraw(i.hDC, i.rcItem))
        return;
    float w = (i.rcItem.right - i.rcItem.left) * 96.f / dpi,
          h = (i.rcItem.bottom - i.rcItem.top) * 96.f / dpi;
    if (i.CtlID == Stop) {
        const bool pressed = (i.itemState & ODS_SELECTED) != 0;
        const bool hovered = (i.itemState & ODS_HOTLIGHT) != 0;
        const bool awaitingSecondClick = (i.itemState & ODS_CHECKED) != 0;
        surface->Clear(color(pressed ? colors->down : hovered ? colors->hover : colors->field));
        border(0, 0, w, h, awaitingSecondClick ? colors->stop : colors->fieldBorder, 11);
        box(14, (h - 13) / 2, 13, 13, colors->stop, 3);
        text(L"Stop", 35, 0, 46, h, 2, colors->ink);
        box(w - 31, 10, 1, h - 20, colors->line);
        for (int row = -1; row <= 1; ++row) {
            const float y = h / 2 + row * 5 - 1.25f;
            box(w - 21, y, 2.5f, 2.5f, colors->muted, 1.25f);
            box(w - 16, y, 2.5f, 2.5f, colors->muted, 1.25f);
        }
        endDraw();
        return;
    }
    if (i.CtlID >= ThemeSystem && i.CtlID <= ThemeDark) {
        const bool checked = SendMessageW(i.hwndItem, BM_GETCHECK, 0, 0) == BST_CHECKED;
        const bool hover = GetPropW(i.hwndItem, L"ScreenshoterHover") != nullptr;
        surface->Clear(color(colors->paper));
        box(0, 0, w, h, checked ? colors->selection : hover ? colors->hover : colors->paper, 6);
        if (checked)
            box((w - 16) / 2, h - 5, 16, 2, colors->accent, 1);
        text(themeLabels[i.CtlID - ThemeSystem], 3, 0, w - 6, h - 2, 1, checked ? colors->accent : colors->muted,
             true);
        if (i.itemState & ODS_FOCUS)
            border(2, 2, w - 4, h - 4, colors->accent, 4);
        endDraw();
        return;
    }
    if (i.CtlID == DeviceList) {
        drawListRow(i);
        endDraw();
        return;
    }
    if (i.CtlID == PairCode) {
        surface->Clear(color(colors->idleBg));
        text(pairValue, 13, 0, w - 26, h, 4, colors->accent);
        endDraw();
        return;
    }
    bool primary = i.CtlID == Start || i.CtlID == AcceptCode || (i.CtlID == Connect && !linked);
    bool side = i.CtlID == NoteAppearance || i.CtlID == SelectSaved || i.CtlID == SavedMenu ||
                i.CtlID == CancelRename || i.CtlID == SaveName;
    bool down = i.itemState & ODS_SELECTED, disabled = i.itemState & ODS_DISABLED,
         hover = GetPropW(i.hwndItem, L"ScreenshoterHover") != nullptr;
    surface->Clear(color(side ? colors->sidebar : colors->paper));
    auto fill = disabled  ? colors->disabled
                : primary ? (down    ? colors->accentDown
                             : hover ? colors->accentHover
                                     : colors->accent)
                          : (down    ? colors->down
                             : hover ? colors->hover
                                     : colors->field);
    box(0, 0, w, h, fill, 5);
    if (!primary)
        border(0, 0, w, h, colors->line, 5);
    text(windowText(i.hwndItem), 3, 0, w - 6, h, 1,
         disabled  ? colors->muted
         : primary ? colors->onAccent
                   : colors->ink,
         true);
    if (i.itemState & ODS_FOCUS)
        border(3, 3, w - 6, h - 6, primary ? colors->onAccent : colors->accent, 3);
    endDraw();
}
