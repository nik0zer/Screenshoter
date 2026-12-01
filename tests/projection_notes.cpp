#include "../src/ui/projection_notes.hpp"
#include <windowsx.h>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
RECT rect(HWND h) {
    RECT r{};
    GetWindowRect(h, &r);
    return r;
}

std::uint64_t historyPixels(HWND panel) {
    RECT r{};
    GetClientRect(panel, &r);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB};
    HDC dc = CreateCompatibleDC(nullptr);
    std::uint32_t *pixels = nullptr;
    auto bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
    require(bmp != nullptr, "test bitmap");
    auto old = SelectObject(dc, bmp);
    SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    std::uint64_t hash = 14695981039346656037ull;
    for (int y = MulDiv(50, GetDpiForWindow(panel), 96); y < r.bottom * 2 / 3; ++y)
        for (int x = 10; x < r.right - 12; ++x)
            hash = (hash ^ (pixels[y * r.right + x] & 0xffffff)) * 1099511628211ull;
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return hash;
}
void enter(HWND edit, int modifier) {
    BYTE keys[256]{}, saved[256]{};
    GetKeyboardState(saved);
    if (modifier)
        keys[modifier] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(edit, WM_CHAR, L'\r', 1);
    SetKeyboardState(saved);
}
void run() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND owner = CreateWindowW(L"STATIC", L"Projection test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100,
                               1100, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    require(owner != nullptr, "owner");
    ProjectionNotes notes;
    require(notes.open(owner, {30, 30}), "open");
    HWND p = notes.window, e = GetDlgItem(p, 401), send = GetDlgItem(p, 402);
    require(e && send, "controls");
    BYTE alpha = 0;
    require(GetLayeredWindowAttributes(p, nullptr, &alpha, nullptr) && alpha > 0 && alpha < 255, "opacity");
    SetWindowTextW(e, L" \t");
    require(!IsWindowEnabled(send), "blank draft");
    SetWindowTextW(e, L"Один");
    SendMessageW(e, EM_SETSEL, GetWindowTextLengthW(e), GetWindowTextLengthW(e));
    enter(e, VK_SHIFT);
    SendMessageW(e, WM_CHAR, L'2', 1);
    enter(e, VK_CONTROL);
    SendMessageW(e, WM_CHAR, L'3', 1);
    wchar_t text[64]{};
    GetWindowTextW(e, text, 64);
    require(std::wstring(text) == L"Один\r\n2\r\n3", "both newline shortcuts");
    auto empty = historyPixels(p);
    enter(e, 0);
    require(!GetWindowTextLengthW(e) && !IsWindowEnabled(send) && historyPixels(p) != empty, "Enter appends");
    POINT at{20, 95};
    ClientToScreen(p, &at);
    auto wheel = [&](HWND to, int amount) {
        SendMessageW(to, WM_MOUSEWHEEL, MAKEWPARAM(0, amount), MAKELPARAM(at.x, at.y));
    };
    for (int i = 0; i < 30; i++) {
        std::wstring note = L"Локальная заметка " + std::to_wstring(i);
        SetWindowTextW(e, note.c_str());
        SendMessageW(send, BM_CLICK, 0, 0);
    }
    auto bottom = historyPixels(p);
    wheel(e, WHEEL_DELTA * 8);
    require(historyPixels(p) != bottom, "scroll history with editor focused");
    wheel(p, -WHEEL_DELTA * 80);
    require(historyPixels(p) == bottom, "return to newest note");
    RECT area{};
    GetClientRect(p, &area);
    int dpi = GetDpiForWindow(p);
    int trackX = area.right - MulDiv(12, dpi, 96);
    SendMessageW(p, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(trackX, MulDiv(60, dpi, 96)));
    auto atTop = historyPixels(p);
    require(atTop != bottom, "jump to the top of the history track");
    SendMessageW(p, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(trackX, area.bottom - 2));
    SendMessageW(p, WM_LBUTTONUP, 0, 0);
    require(historyPixels(p) == bottom, "drag the narrow thumb to the bottom");
    std::wstring longDraft;
    for (int i = 0; i < 40; ++i)
        longDraft += L"Черновик\r\n";
    SetWindowTextW(e, longDraft.c_str());
    SendMessageW(e, EM_SETSEL, 0, 0);
    SendMessageW(e, EM_SCROLLCARET, 0, 0);
    at = {4, 4};
    ClientToScreen(e, &at);
    wheel(e, -WHEEL_DELTA * 2);
    require(SendMessageW(e, EM_GETFIRSTVISIBLELINE, 0, 0) > 0, "draft scroll");
    auto before = rect(p);
    SendMessageW(p, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(35, 90));
    SendMessageW(p, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(65, 105));
    SendMessageW(p, WM_LBUTTONUP, 0, 0);
    auto after = rect(p);
    require(after.left == before.left + 30 && after.top == before.top + 15, "drag over history");
    int w = after.right - after.left, h = after.bottom - after.top;
    SendMessageW(p, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(w - 6, h - 6));
    SendMessageW(p, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(w + 34, h + 14));
    SendMessageW(p, WM_LBUTTONUP, 0, 0);
    auto resized = rect(p);
    require(resized.right == after.right + 40 && resized.bottom == after.bottom + 20, "corner resize");
    notes.clear();
    DestroyWindow(owner);
}
} // namespace
int main() {
    try {
        run();
        puts("PASS: notes gestures, both newlines, Enter, send, alpha, history and draft scroll, move and "
             "resize");
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
