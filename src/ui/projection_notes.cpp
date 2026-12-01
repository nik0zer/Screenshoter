#include "projection_notes.hpp"
#include "note_mirror.hpp"
#include "supervisor_theme.hpp"
#include <commctrl.h>
#include <richedit.h>
#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t ClassName[] = L"ScreenshoterProjectionNotes";
enum { Draft = 401, Add, Close, PresetChoice };
struct Entry {
    std::wstring text;
    ComPtr<IDWriteTextLayout> layout;
    float y{}, width{}, height{};
};
RECT videoBounds(HWND owner, SIZE screen) {
    RECT r{};
    GetClientRect(owner, &r);
    MapWindowPoints(owner, nullptr, reinterpret_cast<POINT *>(&r), 2);
    return noteMirror::pictureRect(r, screen);
}
int scale(int value, UINT dpi) {
    return MulDiv(value, dpi, 96);
}
LRESULT CALLBACK editProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
LRESULT CALLBACK presetCombo(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
struct Panel {
    const SupervisorColors *chrome = &darkColors;
    HWND h{}, owner{}, edit{}, send{}, close{}, choice{};
    NotePresets *library{};
    NotePreset preset;
    int presetIndex{}, sentAlpha = -1, sentRadius = -1;
    float top = 48;
    bool supervisorDark = true;
    std::vector<HWND> *siblings{};
    SIZE screen{};
    unsigned id{};
    bool dirty = true, raised = false;
    RECT sent{};
    std::string image;
    size_t offset{};
    ULONGLONG retryAt{};
    int imageWidth{}, imageHeight{};
    HFONT font{};
    UINT dpi = 96;
    // Left, top, width and height in owner-relative DIPs.
    int x = 0, y = 0, cx = 426, cy = 374;
    float width = 426, height = 374, composerY = 304, scroll = 0, total = 0;
    float grab = 0, draftRemainder = 0;
    int gestureY = 0, motion = HTNOWHERE;
    POINT press{};
    RECT initial{};
    bool canSend = false;
    std::vector<Entry> entries;
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> writer;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteTextFormat> body, title;
    ~Panel() {
        if (font)
            DeleteObject(font);
    }
    int px(float n) const {
        return int(std::lround(n * dpi / 96.f));
    }
    float dip(int n) const {
        return n * 96.f / dpi;
    }
    float viewport() const {
        return std::max(1.f, composerY - 12 - top);
    }
    float limit() const {
        return std::max(0.f, total - viewport());
    }
    float thumbHeight() const {
        return std::min(viewport(), std::max(22.f, viewport() * viewport() / std::max(total, 1.f)));
    }
    float thumbY() const {
        return top + (viewport() - thumbHeight()) * scroll / std::max(limit(), 1.f);
    }
    void redraw() {
        InvalidateRect(h, nullptr, FALSE);
    }
    void scrollTo(float value) {
        float next = std::clamp(value, 0.f, limit());
        dirty |= scroll != next;
        scroll = next;
        redraw();
    }
    HWND child(const wchar_t *cls, const wchar_t *label, int id, DWORD style) {
        return CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1, h,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr),
                               nullptr);
    }
    bool init() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown **>(writer.GetAddressOf()))))
            return false;
        auto format = [&](float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat **out) {
            return writer->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"ru-RU", out);
        };
        if (FAILED(format(15, DWRITE_FONT_WEIGHT_NORMAL, body.GetAddressOf())) ||
            FAILED(format(16, DWRITE_FONT_WEIGHT_SEMI_BOLD, title.GetAddressOf())))
            return false;
        static const HMODULE richEdit =
            LoadLibraryExW(L"msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!richEdit)
            return false;
        edit = child(MSFTEDIT_CLASS, L"", Draft, ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL);
        send = child(L"BUTTON", L"Отправить", Add, BS_OWNERDRAW);
        choice = child(L"COMBOBOX", L"Пресет заметки", PresetChoice,
                       CBS_DROPDOWNLIST | CBS_HASSTRINGS | CBS_OWNERDRAWFIXED | WS_VSCROLL);
        close = child(L"BUTTON", L"Закрыть", Close, BS_OWNERDRAW);
        if (!edit || !send || !close || !choice ||
            !SetWindowSubclass(edit, editProc, 1, reinterpret_cast<DWORD_PTR>(this)) ||
            !SetWindowSubclass(choice, presetCombo, 1, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        SendMessageW(edit, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO, 0);
        SendMessageW(edit, EM_EXLIMITTEXT, 0, 0x7ffffffe);
        SendMessageW(edit, EM_SETEVENTMASK, 0, SendMessageW(edit, EM_GETEVENTMASK, 0, 0) | ENM_CHANGE);
        EnableWindow(send, FALSE);
        GESTURECONFIG pan{GID_PAN, GC_PAN | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY | GC_PAN_WITH_INERTIA, 0};
        SetGestureConfig(h, 0, 1, &pan, sizeof(pan));
        SetGestureConfig(edit, 0, 1, &pan, sizeof(pan));
        setFont();
        return SetLayeredWindowAttributes(h, 0, BYTE(MulDiv(preset.viewerOpacity, 255, 100)), LWA_ALPHA) !=
               FALSE;
    }
    void setFont() {
        dpi = GetDpiForWindow(h);
        if (!dpi)
            dpi = 96;
        HFONT next =
            CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
        if (font)
            DeleteObject(font);
        font = next;
        SendMessageW(choice, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        SendMessageW(choice, CB_SETITEMHEIGHT, 0, px(23));
        SendMessageW(choice, CB_SETITEMHEIGHT, WPARAM(-1), px(21));
        updateEditorColors();
    }
    void updateEditorColors() {
        SendMessageW(edit, EM_SETBKGNDCOLOR, 0, gdiColor(chrome->field));
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_COLOR;
        format.crTextColor = gdiColor(chrome->ink);
        SendMessageW(edit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
    }
    void setDarkTheme(bool dark) {
        supervisorDark = dark;
        const auto *next = (preset.frame == 2 || (!preset.frame && dark)) ? &darkColors : &lightColors;
        if (next != chrome) {
            chrome = next;
            updateEditorColors();
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    }
    void populateChoices() {
        SendMessageW(choice, CB_RESETCONTENT, 0, 0);
        for (const auto &p : library->all())
            SendMessageW(choice, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
        SendMessageW(choice, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Оформление…"));
        SendMessageW(choice, CB_SETCURSEL, presetIndex, 0);
    }
    void usePreset(int index) {
        presetIndex = index;
        preset = library->all().at(index);
        SendMessageW(choice, CB_SETCURSEL, index, 0);
        setDarkTheme(supervisorDark);
        SetLayeredWindowAttributes(h, 0, BYTE(MulDiv(preset.viewerOpacity, 255, 100)), LWA_ALPHA);
        image.clear();
        offset = 0;
        dirty = true;
        retryAt = 0;
        layout();
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    void measure(Entry &e) {
        float maxWidth = std::max(8.f, width - 86.f);
        e.layout.Reset();
        if (FAILED(writer->CreateTextLayout(e.text.data(), static_cast<UINT32>(e.text.size()), body.Get(),
                                            maxWidth, 1.0e7f, e.layout.GetAddressOf())))
            return;
        DWRITE_TEXT_METRICS m{};
        e.layout->GetMetrics(&m);
        e.y = total + 5;
        e.width = std::min(maxWidth, std::ceil(m.widthIncludingTrailingWhitespace)) + 24;
        e.height = std::ceil(m.height) + 16;
        total = e.y + e.height + 6;
    }
    void layout() {
        if (!edit)
            return;
        RECT r{};
        GetClientRect(h, &r);
        bool atEnd = scroll >= limit() - .5f;
        const float oldWidth = width, oldHeight = height;
        width = dip(r.right);
        height = dip(r.bottom);
        dirty |= oldWidth != width || oldHeight != height;
        top = preset.headerHeight(height);
        const float inputHeight = preset.inputHeight(height);
        composerY = height - 14 - inputHeight;
        auto place = [&](HWND c, float l, float t, float w, float ht) {
            SetWindowPos(c, nullptr, px(l), px(t), std::max(1, px(w)), std::max(1, px(ht)),
                         SWP_NOACTIVATE | SWP_NOZORDER);
        };
        const float headerY = (top - 32) / 2;
        float choiceWidth = std::clamp(width - 150.f, 85.f, 152.f);
        place(choice, width - 52 - choiceWidth, headerY + 1, choiceWidth, 236);
        place(close, width - 44, headerY, 30, 30);
        place(edit, 27, composerY + 8, width - 99, inputHeight - 16);
        place(send, width - 54, composerY + (inputHeight - 32) / 2, 32, 32);
        if (width != oldWidth) {
            total = 0;
            for (auto &entry : entries)
                measure(entry);
        }
        scroll = atEnd ? limit() : std::min(scroll, limit());
        const int round = 2 * px(preset.radius);
        HRGN region = round ? CreateRoundRectRgn(0, 0, r.right + 1, r.bottom + 1, round, round)
                            : CreateRectRgn(0, 0, r.right, r.bottom);
        if (region && !SetWindowRgn(h, region, TRUE))
            DeleteObject(region);
        redraw();
    }
    void changed() {
        const int n = GetWindowTextLengthW(edit);
        std::wstring s(n + 1, 0);
        GetWindowTextW(edit, s.data(), n + 1);
        canSend = std::any_of(s.begin(), s.begin() + n, [](wchar_t ch) { return !std::iswspace(ch); });
        EnableWindow(send, canSend);
        InvalidateRect(send, nullptr, FALSE);
        InvalidateRect(edit, nullptr, FALSE);
    }
    void append() {
        if (!canSend)
            return;
        const int n = GetWindowTextLengthW(edit);
        std::wstring s(n + 1, 0);
        s.resize(GetWindowTextW(edit, s.data(), n + 1));
        entries.push_back({std::move(s)});
        dirty = true;
        measure(entries.back());
        SetWindowTextW(edit, L"");
        SetFocus(edit);
        scrollTo(limit());
    }
    void follow() {
        if (IsIconic(owner))
            return;
        RECT b = videoBounds(owner, screen);
        int w = std::min<int>(b.right - b.left, scale(cx, GetDpiForWindow(owner)));
        int ht = std::min<int>(b.bottom - b.top, scale(cy, GetDpiForWindow(owner)));
        if (w <= 0 || ht <= 0)
            return;
        const auto d = GetDpiForWindow(owner);
        int l = std::clamp<int>(b.left + scale(x, d), b.left, b.right - w);
        int t = std::clamp<int>(b.top + scale(y, d), b.top, b.bottom - ht);
        SetWindowPos(h, nullptr, l, t, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    bool begin(HDC dc, const RECT &r) {
        if (!target) {
            auto prop = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (FAILED(factory->CreateDCRenderTarget(&prop, target.GetAddressOf())))
                return false;
            if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0u), brush.GetAddressOf()))) {
                target.Reset();
                return false;
            }
        }
        if (FAILED(target->BindDC(dc, &r)))
            return false;
        target->SetDpi(float(dpi), float(dpi));
        target->BeginDraw();
        return true;
    }
    void end() {
        if (FAILED(target->EndDraw())) {
            brush.Reset();
            target.Reset();
            redraw();
        }
    }
    void color(unsigned c) {
        brush->SetColor(D2D1::ColorF(c));
    }
    void round(float l, float t, float r, float b, float rad, unsigned c, bool outline = false) {
        auto shape = D2D1::RoundedRect(D2D1::RectF(l, t, r, b), rad, rad);
        color(c);
        if (outline)
            target->DrawRoundedRectangle(shape, brush.Get());
        else
            target->FillRoundedRectangle(shape, brush.Get());
    }
    void line(float x1, float y1, float x2, float y2, float stroke, unsigned c) {
        color(c);
        target->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush.Get(), stroke);
    }
    void label(const wchar_t *s, IDWriteTextFormat *fmt, D2D1_RECT_F bounds, unsigned c) {
        color(c);
        target->DrawText(s, static_cast<UINT32>(wcslen(s)), fmt, bounds, brush.Get(),
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void paint(HDC dc) {
        RECT r{};
        GetClientRect(h, &r);
        if (!begin(dc, r))
            return;
        target->Clear(D2D1::ColorF(chrome->paper));
        round(.5f, .5f, width - .5f, height - .5f, preset.radius, chrome->fieldBorder, true);
        const float dy = (top - 48) / 2;
        round(18, 16 + dy, 32, 31 + dy, 2, chrome->muted, true);
        line(21, 21 + dy, 29, 21 + dy, 1, chrome->muted);
        line(21, 25 + dy, 27, 25 + dy, 1, chrome->muted);
        label(L"Заметки", title.Get(),
              D2D1::RectF(42, 12 + dy, width - 56 - std::clamp(width - 150.f, 85.f, 152.f), 38 + dy),
              chrome->ink);
        line(15, top - 4, width - 15, top - 4, 1, chrome->line);
        // Snap the history strip to the same pixel bounds used for the client raster.
        const auto strip = D2D1::RectF(0, dip(px(top)), width, dip(px(top + viewport())));
        target->PushAxisAlignedClip(strip, D2D1_ANTIALIAS_MODE_ALIASED);
        color(preset.colors.background);
        target->FillRectangle(strip, brush.Get());
        round(.5f, .5f, width - .5f, height - .5f, preset.radius, preset.colors.bubble, true);
        drawHistory(preset.colors);
        target->PopAxisAlignedClip();
        round(13, composerY, width - 13, height - 13, 13, chrome->field);
        round(13.5f, composerY + .5f, width - 13.5f, height - 13.5f, 13,
              GetFocus() == edit ? chrome->accent : chrome->fieldBorder, true);
        end();
    }
    void drawHistory(const NoteColors &colors) {
        target->PushAxisAlignedClip(D2D1::RectF(13, top, width - 7, top + viewport()),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
        if (entries.empty()) {
            body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            label(L"Здесь появятся ваши заметки", body.Get(),
                  D2D1::RectF(17, top + viewport() / 2 - 11, width - 17, top + viewport()), colors.text);
            body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        auto first = std::lower_bound(entries.begin(), entries.end(), scroll,
                                      [](const Entry &e, float p) { return e.y + e.height < p; });
        for (auto it = first; it != entries.end() && it->y < scroll + viewport(); ++it) {
            if (!it->layout)
                continue;
            const float right = width - 24, l = right - it->width, t = top + it->y - scroll;
            round(l, t, right, t + it->height, 10, colors.bubble);
            color(colors.text);
            target->DrawTextLayout(D2D1::Point2F(l + 12, t + 8), it->layout.Get(), brush.Get());
        }
        if (limit() > 0)
            round(width - 14, thumbY(), width - 10, thumbY() + thumbHeight(), 2, colors.text);
        target->PopAxisAlignedClip();
    }
    RECT historyRect() const {
        RECT r{};
        GetClientRect(h, &r);
        r.top = std::min<LONG>(r.bottom, px(top));
        r.bottom = std::min<LONG>(r.bottom, px(top + viewport()));
        MapWindowPoints(h, nullptr, reinterpret_cast<POINT *>(&r), 2);
        return r;
    }
    bool renderHistory(int w, int ht) {
        float rasterScale = 1.f;
        while (!noteMirror::validImage(w, ht) && w > 1 && ht > 1) {
            w = (w + 1) / 2;
            ht = (ht + 1) / 2;
            rasterScale *= .5f;
        }
        if (!noteMirror::validImage(w, ht))
            return false;
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc)
            return false;
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -ht, 1, 32, BI_RGB};
        void *bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap) {
            auto old = SelectObject(dc, bitmap);
            if (begin(dc, {0, 0, w, ht})) {
                const auto &colors = preset.colors;
                target->Clear(D2D1::ColorF(colors.background));
                target->SetTransform(D2D1::Matrix3x2F::Translation(0, -dip(px(top))) *
                                     D2D1::Matrix3x2F::Scale(rasterScale, rasterScale));
                round(.5f, .5f, width - .5f, height - .5f, preset.radius, colors.bubble, true);
                drawHistory(colors);
                target->SetTransform(D2D1::Matrix3x2F::Identity());
                if (SUCCEEDED(target->EndDraw())) {
                    GdiFlush();
                    image = noteMirror::encode(bits, w, ht);
                } else {
                    brush.Reset();
                    target.Reset();
                }
            }
            SelectObject(dc, old);
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
        imageWidth = w;
        imageHeight = ht;
        offset = 0;
        return !image.empty();
    }
    void drawAction(const DRAWITEMSTRUCT &i) {
        if (!begin(i.hDC, i.rcItem))
            return;
        const float w = dip(i.rcItem.right - i.rcItem.left), ht = dip(i.rcItem.bottom - i.rcItem.top),
                    mx = w / 2, my = ht / 2;
        if (i.CtlID == PresetChoice) {
            const bool sel = i.itemState & ODS_SELECTED;
            bool closed = i.itemState & ODS_COMBOBOXEDIT;
            target->Clear(D2D1::ColorF(closed ? chrome->paper : (sel ? chrome->selection : chrome->field)));
            if (closed) {
                round(1, 1, w - 1, ht - 1, 6, chrome->field);
                round(1, 1, w - 1, ht - 1, 6, GetFocus() == choice ? chrome->accent : chrome->line, true);
                line(w - 15, my - 2, w - 11, my + 2, 1.3f, chrome->muted);
                line(w - 11, my + 2, w - 7, my - 2, 1.3f, chrome->muted);
            }
            if (library && i.itemID < library->all().size()) {
                const auto &p = library->all()[i.itemID];
                round(7, my - 4, 15, my + 4, 4, p.colors.background);
                round(7, my - 4, 15, my + 4, 4, chrome->fieldBorder, true);
                label(p.name.c_str(), body.Get(),
                      D2D1::RectF(21, std::max(0.f, my - 10), w - (closed ? 20 : 2), ht), chrome->ink);
            } else if (library)
                label(L"Оформление…", body.Get(), D2D1::RectF(6, std::max(0.f, my - 10), w, ht), chrome->ink);
            end();
            return;
        }
        const bool add = i.CtlID == Add, pushed = i.itemState & ODS_SELECTED,
                   focused = i.itemState & ODS_FOCUS;
        target->Clear(D2D1::ColorF(add ? chrome->field : chrome->paper));
        if (add) {
            round(1, 1, w - 1, ht - 1, mx,
                  canSend ? (pushed ? chrome->accentDown : chrome->accent) : chrome->disabled);
            unsigned fg = canSend ? chrome->onAccent : chrome->muted;
            line(mx, my + 6, mx, my - 6, 1.8f, fg);
            line(mx, my - 6, mx - 5, my - 1, 1.8f, fg);
            line(mx, my - 6, mx + 5, my - 1, 1.8f, fg);
        } else {
            if (pushed)
                round(1, 1, w - 1, ht - 1, 8, chrome->down);
            line(mx - 4, my - 4, mx + 4, my + 4, 1.5f, chrome->ink);
            line(mx + 4, my - 4, mx - 4, my + 4, 1.5f, chrome->ink);
        }
        if (focused)
            round(.5f, .5f, w - .5f, ht - .5f, add ? mx : 8, chrome->accent, true);
        end();
    }
    int hit(POINT p) const {
        const float l = dip(p.x), t = dip(p.y);
        const float edge = 7, corner = 17;
        const bool left = l<edge, right = l> width - edge, up = t<edge, down = t> height - edge;
        if (l < corner && t < corner)
            return HTTOPLEFT;
        if (l > width - corner && t < corner)
            return HTTOPRIGHT;
        if (l < corner && t > height - corner)
            return HTBOTTOMLEFT;
        if (l > width - corner && t > height - corner)
            return HTBOTTOMRIGHT;
        if (left)
            return HTLEFT;
        if (right)
            return HTRIGHT;
        if (up)
            return HTTOP;
        if (down)
            return HTBOTTOM;
        if (limit() > 0 && l >= width - 21 && t >= top && t < top + viewport())
            return HTVSCROLL;
        if (l >= 13 && l <= width - 13 && t >= composerY && t <= height - 13)
            return HTCLIENT;
        return HTCAPTION;
    }
    void startDrag(POINT p) {
        motion = hit(p);
        if (motion == HTCLIENT) {
            SetFocus(edit);
            motion = HTNOWHERE;
            return;
        }
        if (motion == HTVSCROLL) {
            const float t = dip(p.y);
            grab = t >= thumbY() && t <= thumbY() + thumbHeight() ? t - thumbY() : thumbHeight() / 2;
        }
        press = p;
        ClientToScreen(h, &press);
        GetWindowRect(h, &initial);
        SetCapture(h);
        if (motion == HTVSCROLL)
            drag(p);
    }
    void drag(POINT p) {
        if (motion == HTNOWHERE)
            return;
        if (motion == HTVSCROLL) {
            scrollTo((dip(p.y) - top - grab) * limit() / std::max(1.f, viewport() - thumbHeight()));
            return;
        }
        ClientToScreen(h, &p);
        int dx = p.x - press.x, dy = p.y - press.y;
        RECT b = videoBounds(owner, screen), r = initial;
        int minW = std::min<int>(px(250), b.right - b.left), minH = std::min<int>(px(208), b.bottom - b.top);
        if (minW <= 0 || minH <= 0)
            return;
        if (motion == HTCAPTION) {
            int w = r.right - r.left, ht = r.bottom - r.top;
            r.left = std::clamp<LONG>(r.left + dx, b.left, std::max(b.left, b.right - w));
            r.top = std::clamp<LONG>(r.top + dy, b.top, std::max(b.top, b.bottom - ht));
            r.right = r.left + w;
            r.bottom = r.top + ht;
        } else {
            if (motion == HTLEFT || motion == HTTOPLEFT || motion == HTBOTTOMLEFT)
                r.left = std::clamp<LONG>(r.left + dx, b.left, std::max(b.left, r.right - minW));
            if (motion == HTRIGHT || motion == HTTOPRIGHT || motion == HTBOTTOMRIGHT)
                r.right = std::clamp<LONG>(r.right + dx, std::min(r.left + minW, b.right), b.right);
            if (motion == HTTOP || motion == HTTOPLEFT || motion == HTTOPRIGHT)
                r.top = std::clamp<LONG>(r.top + dy, b.top, std::max(b.top, r.bottom - minH));
            if (motion == HTBOTTOM || motion == HTBOTTOMLEFT || motion == HTBOTTOMRIGHT)
                r.bottom = std::clamp<LONG>(r.bottom + dy, std::min(r.top + minH, b.bottom), b.bottom);
        }
        const UINT d = GetDpiForWindow(owner);
        x = MulDiv(r.left - b.left, 96, d);
        y = MulDiv(r.top - b.top, 96, d);
        cx = MulDiv(r.right - r.left, 96, d);
        cy = MulDiv(r.bottom - r.top, 96, d);
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    void draftScroll(float delta) {
        draftRemainder += delta * dpi / 96.f;
        const int pixels = static_cast<int>(draftRemainder);
        if (!pixels)
            return;
        draftRemainder -= pixels;
        POINT pos{};
        SendMessageW(edit, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
        pos.y = std::max<LONG>(0, pos.y + pixels);
        SendMessageW(edit, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
    }
    bool pan(LPARAM l, bool draft) {
        auto handle = reinterpret_cast<HGESTUREINFO>(l);
        GESTUREINFO info{sizeof(info)};
        if (!GetGestureInfo(handle, &info) || info.dwID != GID_PAN)
            return false;
        if (!(info.dwFlags & GF_BEGIN)) {
            float delta = dip(gestureY - info.ptsLocation.y);
            if (draft)
                draftScroll(delta);
            else
                scrollTo(scroll + delta);
        }
        gestureY = info.ptsLocation.y;
        CloseGestureInfoHandle(handle);
        return true;
    }
};
float wheelDistance(WPARAM w, float page) {
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    return -GET_WHEEL_DELTA_WPARAM(w) / float(WHEEL_DELTA) *
           (lines == WHEEL_PAGESCROLL ? page : 20.f * lines);
}
void routeWheel(Panel &p, WPARAM w, LPARAM l) {
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    ScreenToClient(p.h, &pt);
    if (p.dip(pt.y) >= p.composerY) {
        RECT r{};
        GetClientRect(p.edit, &r);
        p.draftScroll(wheelDistance(w, p.dip(r.bottom)));
    } else {
        p.scrollTo(p.scroll + wheelDistance(w, p.viewport()));
    }
}
LRESULT CALLBACK presetCombo(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    if (msg == WM_ERASEBKGND)
        return TRUE;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        DRAWITEMSTRUCT item{};
        item.hDC = msg == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(w);
        GetClientRect(h, &item.rcItem);
        item.CtlID = PresetChoice;
        item.itemID = UINT(SendMessageW(h, CB_GETCURSEL, 0, 0));
        item.itemState = ODS_COMBOBOXEDIT;
        reinterpret_cast<Panel *>(data)->drawAction(item);
        if (msg == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    auto result = DefSubclassProc(h, msg, w, l);
    if (msg == CB_SETCURSEL || msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_LBUTTONUP)
        InvalidateRect(h, nullptr, FALSE);
    return result;
}
LRESULT CALLBACK editProc(HWND edit, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto &p = *reinterpret_cast<Panel *>(data);
    if (m == WM_SETTEXT) {
        const auto result = DefSubclassProc(edit, m, w, l);
        p.changed();
        return result;
    }
    if (m == WM_GETDLGCODE && (w == VK_RETURN || w == VK_ESCAPE))
        return DLGC_WANTMESSAGE;
    if (m == WM_KEYDOWN && w == VK_ESCAPE) {
        SendMessageW(p.h, WM_CLOSE, 0, 0);
        return 0;
    }
    // The translated WM_CHAR below owns Enter. Rich Edit can also insert a break on WM_KEYDOWN.
    if (m == WM_KEYDOWN && w == VK_RETURN)
        return 0;
    if (m == WM_CHAR && (w == '\r' || w == '\n')) {
        if (w == '\n' || GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0)
            SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"\r\n"));
        else
            p.append();
        return 0;
    }
    if (m == WM_MOUSEWHEEL) {
        routeWheel(p, w, l);
        return 0;
    }
    if (m == WM_GESTURE && p.pan(l, true))
        return 0;
    if (m == WM_PAINT || m == WM_PRINTCLIENT) {
        auto result = DefSubclassProc(edit, m, w, l);
        if (!GetWindowTextLengthW(edit)) {
            HDC dc = m == WM_PRINTCLIENT ? reinterpret_cast<HDC>(w) : GetDC(edit);
            if (dc) {
                int saved = SaveDC(dc);
                RECT r{};
                SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&r));
                SelectObject(dc, p.font);
                SetTextColor(dc, gdiColor(p.chrome->muted));
                SetBkMode(dc, TRANSPARENT);
                DrawTextW(dc, L"Напишите заметку…", -1, &r,
                          DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS);
                RestoreDC(dc, saved);
                if (m == WM_PAINT)
                    ReleaseDC(edit, dc);
            }
        }
        return result;
    }
    if (m == WM_SETFOCUS || m == WM_KILLFOCUS)
        p.redraw();
    return DefSubclassProc(edit, m, w, l);
}
LRESULT CALLBACK panelProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto p = reinterpret_cast<Panel *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        p = new (std::nothrow) Panel;
        if (!p)
            return FALSE;
        p->h = h;
        auto *create = reinterpret_cast<CREATESTRUCTW *>(l);
        p->owner = create->hwndParent;
        p->siblings = static_cast<std::vector<HWND> *>(create->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
    }
    if (!p)
        return DefWindowProcW(h, m, w, l);
    switch (m) {
    case WM_CREATE:
        return p->init() ? 0 : -1;
    case WM_SIZE:
        p->layout();
        return 0;
    case WM_DPICHANGED:
        p->dirty = true;
        p->setFont();
        p->layout();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        p->paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        p->paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MEASUREITEM: {
        auto item = reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (item->CtlID != PresetChoice)
            break;
        item->itemHeight = p->px(23);
        return TRUE;
    }
    case WM_DRAWITEM:
        p->drawAction(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
        return TRUE;
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, gdiColor(p->chrome->ink));
        SetBkColor(dc, gdiColor(p->chrome->field));
        SetDCBrushColor(dc, gdiColor(p->chrome->field));
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND:
        if (LOWORD(w) == PresetChoice && HIWORD(w) == CBN_SELCHANGE && p->library) {
            int n = int(SendMessageW(p->choice, CB_GETCURSEL, 0, 0));
            if (n >= 0 && size_t(n) < p->library->all().size()) {
                p->usePreset(n);
            } else {
                SendMessageW(p->choice, CB_SETCURSEL, p->presetIndex, 0);
                PostMessageW(p->owner, EditNotePreset, p->presetIndex, 0);
            }
            return 0;
        }
        if (LOWORD(w) == Draft && HIWORD(w) == EN_CHANGE)
            p->changed();
        if (LOWORD(w) == Add && HIWORD(w) == BN_CLICKED)
            p->append();
        if (LOWORD(w) == Close || LOWORD(w) == IDCANCEL)
            SendMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_MOUSEWHEEL:
        routeWheel(*p, w, l);
        return 0;
    case WM_GESTURE:
        if (p->pan(l, false))
            return 0;
        break;
    case WM_LBUTTONDOWN:
        p->raised = true;
        p->startDrag({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) != WA_INACTIVE)
            p->raised = true;
        break;
    case WM_MOUSEMOVE:
        p->drag({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        return 0;
    case WM_LBUTTONUP:
    case WM_CANCELMODE:
        if (GetCapture() == h)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        p->motion = HTNOWHERE;
        return 0;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(w) == h) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            int hit = p->motion == HTNOWHERE ? p->hit(pt) : p->motion;
            LPCWSTR cursor = IDC_ARROW;
            if (hit == HTLEFT || hit == HTRIGHT)
                cursor = IDC_SIZEWE;
            if (hit == HTTOP || hit == HTBOTTOM)
                cursor = IDC_SIZENS;
            if (hit == HTTOPLEFT || hit == HTBOTTOMRIGHT)
                cursor = IDC_SIZENWSE;
            if (hit == HTTOPRIGHT || hit == HTBOTTOMLEFT)
                cursor = IDC_SIZENESW;
            if (hit == HTCAPTION)
                cursor = IDC_SIZEALL;
            SetCursor(LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_NCDESTROY:
        p->siblings->erase(std::remove(p->siblings->begin(), p->siblings->end(), h), p->siblings->end());
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        delete p;
        break;
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace
HWND ProjectionNotes::open(HWND owner, POINT at) {
    WNDCLASSW c{};
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpfnWndProc = panelProc;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = ClassName;
    if (!RegisterClassW(&c) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return nullptr;
    RECT b = videoBounds(owner, screen);
    HWND window =
        CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, ClassName, L"Заметки", WS_POPUP | WS_CLIPCHILDREN,
                        b.left, b.top, 1, 1, owner, nullptr, c.hInstance, &windows);
    if (!window)
        return nullptr;
    windows.push_back(window);
    auto &p = *reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    p.library = &presets;
    p.supervisorDark = darkTheme;
    p.presetIndex = presets.preferred();
    p.populateChoices();
    p.usePreset(p.presetIndex);
    p.id = ++nextId;
    p.screen = screen;
    const auto d = GetDpiForWindow(owner);
    ClientToScreen(owner, &at);
    p.x = MulDiv(at.x - b.left, 96, d);
    p.y = MulDiv(at.y - b.top, 96, d);
    p.follow();
    ShowWindow(window, SW_SHOW);
    SetActiveWindow(window);
    SetFocus(p.edit);
    return window;
}
void ProjectionNotes::showSettings(HWND owner, int index) {
    if (!settings)
        settings = OpenNoteSettings(owner, presets, darkTheme,
                                    index >= 0 && size_t(index) < presets.all().size() ? index
                                                                                       : presets.preferred());
    if (settings) {
        ShowWindow(settings, SW_SHOWNORMAL);
        SetForegroundWindow(settings);
    }
}
void ProjectionNotes::refreshPresets(int changed) {
    for (auto window : windows) {
        auto *p = reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        p->populateChoices();
        if (p->presetIndex == changed)
            p->usePreset(changed);
    }
}
void ProjectionNotes::setDarkTheme(bool dark) {
    SetNoteSettingsTheme(settings, dark);
    darkTheme = dark;
    for (HWND window : windows)
        reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA))->setDarkTheme(dark);
}
void ProjectionNotes::followOwner() {
    for (HWND window : windows)
        if (IsWindowVisible(window))
            reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA))->follow();
}
void ProjectionNotes::setScreenSize(SIZE size) {
    if (screen.cx == size.cx && screen.cy == size.cy)
        return;
    screen = size;
    for (HWND window : windows)
        reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA))->screen = size;
    followOwner();
}
void ProjectionNotes::synchronize(const std::function<void(std::string)> &send, bool styledPeer) {
    std::vector<Panel *> active;
    std::vector<unsigned> ids;
    for (HWND window : windows) {
        auto *p = reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (active.size() < noteMirror::maxNotes && IsWindowVisible(window) && !IsIconic(p->owner) &&
            !p->entries.empty()) {
            active.push_back(p);
            ids.push_back(p->id);
        }
    }
    unsigned remaining = 8; // Leave room on the shared control channel for Stop and signalling.
    for (auto it = published.begin(); it != published.end();) {
        if (std::find(ids.begin(), ids.end(), *it) != ids.end()) {
            ++it;
            continue;
        }
        send("note-close " + std::to_string(*it));
        it = published.erase(it);
        if (!--remaining)
            return;
    }
    unsigned chunks = 0;
    for (auto *p : active) {
        if (!remaining)
            break;
        const bool fresh = std::find(published.begin(), published.end(), p->id) == published.end();
        if (fresh) {
            p->image.clear();
            p->dirty = true;
            p->offset = 0;
        }
        auto body = p->historyRect();
        auto pos = noteMirror::relativeRect(body, videoBounds(p->owner, p->screen));
        pos.left = std::clamp<LONG>(pos.left, 0, noteMirror::unit);
        pos.top = std::clamp<LONG>(pos.top, 0, noteMirror::unit);
        pos.right = std::clamp<LONG>(pos.right, 0, noteMirror::unit);
        pos.bottom = std::clamp<LONG>(pos.bottom, 0, noteMirror::unit);
        if (IsRectEmpty(&pos))
            continue;
        auto id = std::to_string(p->id);
        int alpha = MulDiv(p->preset.clientOpacity, 255, 100);
        int radius = std::clamp(MulDiv(p->px(p->preset.radius), noteMirror::unit, body.right - body.left), 0,
                                noteMirror::unit);
        if (fresh || !EqualRect(&p->sent, &pos) ||
            (styledPeer && (p->sentAlpha != alpha || p->sentRadius != radius))) {
            std::string style = styledPeer ? " " + std::to_string(alpha) + " " + std::to_string(radius) : "";
            p->sentAlpha = alpha;
            p->sentRadius = radius;
            send("note-pos " + id + " " + std::to_string(pos.left) + " " + std::to_string(pos.top) + " " +
                 std::to_string(pos.right) + " " + std::to_string(pos.bottom) + style);
            p->sent = pos;
            if (fresh)
                published.push_back(p->id);
            --remaining;
        }
        if (remaining && p->raised) {
            send("note-front " + id);
            p->raised = false;
            --remaining;
        }
        if (!remaining || chunks >= 4)
            continue;
        if (p->image.empty() && p->dirty && GetTickCount64() >= p->retryAt) {
            p->dirty = !p->renderHistory(body.right - body.left, body.bottom - body.top);
            p->retryAt = p->dirty ? GetTickCount64() + 1000 : 0;
        }
        if (!p->image.empty()) {
            size_t count = std::min(noteMirror::chunk, p->image.size() - p->offset);
            send("note-img " + id + " " + std::to_string(p->imageWidth) + " " +
                 std::to_string(p->imageHeight) + " " + std::to_string(p->image.size()) + " " +
                 std::to_string(p->offset) + " " + p->image.substr(p->offset, count));
            p->offset += count;
            ++chunks;
            --remaining;
            if (p->offset == p->image.size())
                p->image.clear();
        }
    }
}
void ProjectionNotes::setVisible(bool visible) {
    for (HWND window : windows) {
        if (visible)
            reinterpret_cast<Panel *>(GetWindowLongPtrW(window, GWLP_USERDATA))->follow();
        ShowWindow(window, visible ? SW_SHOWNA : SW_HIDE);
    }
}
bool ProjectionNotes::dialogMessage(MSG &msg) const {
    if (settings && (msg.hwnd == settings || IsChild(settings, msg.hwnd)))
        return IsDialogMessageW(settings, &msg);
    if (windows.empty() || !msg.hwnd)
        return false;
    HWND panel = GetAncestor(msg.hwnd, GA_ROOT);
    return std::find(windows.begin(), windows.end(), panel) != windows.end() && IsDialogMessageW(panel, &msg);
}
void ProjectionNotes::clear() {
    published.clear();
    nextId = 0;
    screen = {};
    std::vector<HWND> closing;
    closing.swap(windows);
    for (HWND window : closing)
        DestroyWindow(window);
}
