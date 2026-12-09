#include "../src/ui/projection_notes.hpp"
#include "../src/ui/note_mirror.hpp"
#include <glib.h>
#include <zlib.h>
#include <sstream>
#include <windowsx.h>
#include <richedit.h>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>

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

struct Bitmap {
    int width, height;
    std::vector<std::uint32_t> pixels;
    bool textAtRow(int y, int left, int right) const {
        for (int x = left; x < right; ++x) {
            auto rgb = pixels[y * width + x];
            if (((rgb >> 16) & 255) > 160 && ((rgb >> 8) & 255) > 160 && (rgb & 255) > 160)
                return true;
        }
        return false;
    }
};
Bitmap capture(HWND panel) {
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
    Bitmap result{int(r.right), int(r.bottom), {pixels, pixels + r.right * r.bottom}};
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return result;
}
std::uint64_t historyPixels(HWND panel) {
    auto picture = capture(panel);
    std::uint64_t hash = 14695981039346656037ull;
    for (int y = MulDiv(50, GetDpiForWindow(panel), 96); y < picture.height * 2 / 3; ++y)
        for (int x = 10; x < picture.width - 12; ++x)
            hash = (hash ^ (picture.pixels[y * picture.width + x] & 0xffffff)) * 1099511628211ull;
    return hash;
}
void enter(ProjectionNotes &notes, HWND edit, int modifier) {
    BYTE keys[256]{}, saved[256]{};
    GetKeyboardState(saved);
    if (modifier)
        keys[modifier] = 0x80;
    SetKeyboardState(keys);
    const LPARAM key = 1 | (static_cast<LPARAM>(MapVirtualKeyW(VK_RETURN, MAPVK_VK_TO_VSC)) << 16);
    PostMessageW(edit, WM_KEYDOWN, VK_RETURN, key);
    PostMessageW(edit, WM_KEYUP, VK_RETURN, key | 0xc0000000u);
    MSG msg{};
    while (PeekMessageW(&msg, edit, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {
        if (!notes.dialogMessage(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    SetKeyboardState(saved);
}
void run() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND owner = CreateWindowW(L"STATIC", L"Projection test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100,
                               1100, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    require(owner != nullptr, "owner");
    ProjectionNotes notes;
    HWND p = notes.open(owner, {30, 30});
    require(p != nullptr, "open");
    HWND e = GetDlgItem(p, 401), send = GetDlgItem(p, 402);
    require(e && send, "controls");
    BYTE alpha = 0;
    require(GetLayeredWindowAttributes(p, nullptr, &alpha, nullptr) && alpha >= 128 && alpha <= 175,
            "opacity");
    SetWindowTextW(e, L" \t");
    require(!IsWindowEnabled(send), "blank draft");
    SetWindowTextW(e, L"Один");
    SendMessageW(e, EM_SETSEL, GetWindowTextLengthW(e), GetWindowTextLengthW(e));
    enter(notes, e, VK_SHIFT);
    SendMessageW(e, WM_CHAR, L'2', 1);
    require(SendMessageW(e, EM_GETLINECOUNT, 0, 0) == 2 && SendMessageW(e, EM_EXLINEFROMCHAR, 0, -1) == 1,
            "text after Shift+Enter is on the next line");
    enter(notes, e, VK_CONTROL);
    SendMessageW(e, WM_CHAR, L'3', 1);
    require(SendMessageW(e, EM_GETLINECOUNT, 0, 0) == 3 && SendMessageW(e, EM_EXLINEFROMCHAR, 0, -1) == 2,
            "text after Ctrl+Enter is on the next line");
    wchar_t text[64]{};
    GetWindowTextW(e, text, 64);
    require(std::wstring(text) == L"Один\r\n2\r\n3", "both newline shortcuts");
    auto empty = historyPixels(p);
    enter(notes, e, 0);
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
    // Put the middle of a capital H at the top edge of the editor and inspect the actual painted pixels.
    std::wstring blocks;
    for (int i = 0; i < 30; ++i)
        blocks += L"HHHHHHHH\r\n";
    SetWindowTextW(e, blocks.c_str());
    SetFocus(send);
    POINT pos{};
    SendMessageW(e, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
    RECT format{};
    SendMessageW(e, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&format));
    auto full = capture(e);
    int left = std::max<int>(4, format.left + 3), right = std::min<int>(full.width, 90);
    int first = format.top;
    while (first < full.height && !full.textAtRow(first, left, right))
        ++first;
    int last = first;
    while (last < full.height && full.textAtRow(last, left, right))
        ++last;
    require(last - first > 4, "draft reference glyph");
    int half = (first + last) / 2 - format.top;
    wheel(e, -5);
    POINT fine{};
    SendMessageW(e, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&fine));
    require(fine.y > 0 && fine.y < last - first, "high-resolution wheel scrolls draft by less than one line");
    pos.y = half;
    SendMessageW(e, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
    auto clipped = capture(e);
    require(clipped.textAtRow(format.top, left, right) && clipped.textAtRow(format.top + 1, left, right),
            "top half-line remains painted in draft");
    bool bottomInk = false;
    for (int offset = 0; offset < last + 8 && !bottomInk; ++offset) {
        pos.y = offset;
        SendMessageW(e, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&pos));
        auto image = capture(e);
        int edge = std::min<int>(format.bottom, image.height) - 1;
        bottomInk = image.textAtRow(edge, left, right) && image.textAtRow(edge - 1, left, right);
    }
    require(bottomInk, "bottom half-line remains painted in draft");

    SetWindowTextW(e, L"Первое окно");
    auto firstHistory = historyPixels(p);
    HWND other = notes.open(owner, {360, 80});
    require(other && other != p && IsWindowVisible(p), "two independent panels");
    HWND otherEdit = GetDlgItem(other, 401);
    require(!GetWindowTextLengthW(otherEdit) && historyPixels(other) == empty, "new note starts empty");
    SetWindowTextW(otherEdit, L"Второе окно");
    enter(notes, otherEdit, 0);
    GetWindowTextW(e, text, 64);
    require(std::wstring(text) == L"Первое окно" && historyPixels(p) == firstHistory,
            "isolated drafts and history");
    SetWindowTextW(otherEdit, blocks.c_str());
    enter(notes, otherEdit, 0);
    POINT inside{30, 85};
    ClientToScreen(other, &inside);
    auto historyWheel = [&](int delta) {
        SendMessageW(other, WM_MOUSEWHEEL, MAKEWPARAM(0, delta), MAKELPARAM(inside.x, inside.y));
    };
    historyWheel(WHEEL_DELTA * 120);
    bool topInk = false, bottomHistoryInk = false;
    for (int i = 0; i < 100 && !(topInk && bottomHistoryInk); ++i) {
        auto image = capture(other);
        float scale = GetDpiForWindow(other) / 96.f;
        int firstRow = static_cast<int>(std::ceil(48 * scale));
        int bottomRow = static_cast<int>((image.height / scale - 26 -
                                          std::clamp((image.height / scale - 78) / 6, 56.f, 100.f)) *
                                         scale) -
                        1;
        topInk |= image.textAtRow(firstRow, 20, image.width - 32) &&
                  image.textAtRow(firstRow + 1, 20, image.width - 32);
        bottomHistoryInk |= image.textAtRow(bottomRow, 20, image.width - 32) &&
                            image.textAtRow(bottomRow - 1, 20, image.width - 32);
        historyWheel(-4);
    }
    require(topInk && bottomHistoryInk, "history paints clipped glyphs at both edges");
    SendMessageW(other, WM_CLOSE, 0, 0);
    require(!IsWindow(other) && IsWindowVisible(p), "close only the selected note");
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
    // Both sides use the same video-relative position, including inner and outer letterboxing.
    RECT picture=noteMirror::pictureRect({0,0,1200,900},{1600,1200});
    require(picture.left==150 && picture.right==1050 && picture.top==112 && picture.bottom==787,
            "4:3 desktop inside 16:9 video on a 4:3 viewer");
    std::string packed;
    int rasterWidth=0,rasterHeight=0;
    size_t total=0;
    auto sync=[&](std::string value) {
        std::istringstream input(value);
        std::string cmd,part;
        unsigned id;
        input>>cmd>>id;
        if (cmd=="note-img") {
            size_t offset;
            input>>rasterWidth>>rasterHeight>>total>>offset>>part;
            require(bool(input) && offset==packed.size(),"ordered history chunks");
            packed+=part;
        }
    };
    for (unsigned i=0;i<32 && (packed.empty() || packed.size()<total);++i) notes.synchronize(sync);
    auto panel=capture(p);
    int origin=MulDiv(48,GetDpiForWindow(p),96);
    require(total && packed.size()==total && rasterWidth==panel.width && origin+rasterHeight<panel.height,
            "body only, at native width");
    gsize compressedBytes=0;
    auto compressed=g_base64_decode(packed.c_str(),&compressedBytes);
    std::vector<uint32_t> restored(size_t(rasterWidth)*rasterHeight);
    uLongf bytes=static_cast<uLongf>(restored.size()*4);
    require(uncompress(reinterpret_cast<Bytef*>(restored.data()),&bytes,compressed,
                       static_cast<uLong>(compressedBytes))==Z_OK,"lossless body");
    g_free(compressed);
    size_t changed=0,ink=0;
    for (int y=0;y<rasterHeight;++y)
        for(int x=2;x<rasterWidth-2;++x) {
            auto pixel=restored[size_t(y)*rasterWidth+x]&0xffffff;
            changed+=pixel!=(panel.pixels[size_t(y+origin)*panel.width+x]&0xffffff);
            ink+=(pixel&255)>150;
        }
    require(ink>20 && changed==0,"client bitmap exactly matches visible history pixels");
    unsigned editsSent=0;
    SetWindowTextW(e,L"private draft");
    notes.synchronize([&](std::string){++editsSent;});
    require(editsSent==0,"draft editing does not transmit a frame");
    notes.setDarkTheme(false);
    auto lightPanel = capture(p);
    require(lightPanel.pixels[lightPanel.width * 6 + 70] != panel.pixels[panel.width * 6 + 70],
            "note header picks up the supervisor palette");
    for (int y = origin; y < origin + rasterHeight; ++y)
        for (int x = 0; x < panel.width; ++x)
            require(lightPanel.pixels[size_t(y) * panel.width + x] ==
                        panel.pixels[size_t(y) * panel.width + x],
                    "switching the editor theme must preserve the published strip");
    notes.synchronize([&](std::string) { ++editsSent; });
    require(editsSent == 0, "supervisor theme changes stay local");
    auto picker = GetDlgItem(p, 404);
    SendMessageW(picker, CB_SETCURSEL, 1, 0);
    SendMessageW(p, WM_COMMAND, MAKEWPARAM(404, CBN_SELCHANGE), reinterpret_cast<LPARAM>(picker));
    auto chalk = capture(p);
    auto sample = size_t(origin + 4) * chalk.width + 8;
    require((chalk.pixels[sample] & 0xffffff) == 0xf4f3ef &&
                chalk.pixels[sample] != lightPanel.pixels[sample],
            "light preset repaints the published background");
    GetWindowTextW(e, text, 64);
    require(std::wstring(text) == L"private draft", "preset keeps draft");
    notes.clear();
    DestroyWindow(owner);
}
} // namespace
int main() {
    try {
        run();
        puts("PASS: independent translucent notes, partial glyphs at all four text edges, editing, scroll "
             "and resize");
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
