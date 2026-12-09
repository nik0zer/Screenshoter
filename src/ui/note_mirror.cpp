#include "note_mirror.hpp"
#include <glib.h>
#include <zlib.h>
#include <algorithm>
#include <charconv>
#include <string_view>

namespace noteMirror {
namespace {
constexpr size_t maxBytes = 64 * 1024 * 1024, budget = 192 * 1024 * 1024;
constexpr size_t maxEncoded = 16 * 1024 * 1024;
constexpr wchar_t className[] = L"ScreenshoterNoteMirror";
#ifndef WDA_EXCLUDEFROMCAPTURE
constexpr DWORD WDA_EXCLUDEFROMCAPTURE = 0x11;
#endif

RECT fit(RECT r, int width, int height) {
    const LONG w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0 || width <= 0 || height <= 0)
        return r;
    if (int64_t(w) * height > int64_t(h) * width) {
        int fitted = MulDiv(h, width, height);
        r.left += (w - fitted) / 2;
        r.right = r.left + fitted;
    } else {
        int fitted = MulDiv(w, height, width);
        r.top += (h - fitted) / 2;
        r.bottom = r.top + fitted;
    }
    return r;
}
std::string_view take(std::string_view &s) {
    auto n = s.find(' ');
    auto t = s.substr(0, n);
    s.remove_prefix(n == s.npos ? s.size() : n + 1);
    return t;
}
bool number(std::string_view &s, unsigned &out) {
    auto t = take(s);
    if (t.empty())
        return false;
    auto p = std::from_chars(t.data(), t.data() + t.size(), out);
    return p.ec == std::errc{} && p.ptr == t.data() + t.size();
}
bool supportsExclusion() {
    static const bool supported = [] {
        using Version = LONG(WINAPI *)(OSVERSIONINFOW *);
        auto version =
            reinterpret_cast<Version>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
        OSVERSIONINFOW os{sizeof(os)};
        return version && version(&os) == 0 && os.dwBuildNumber >= 19041;
    }();
    return supported;
}
} // namespace
RECT monitorRect() {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &info);
    return info.rcMonitor;
}
RECT pictureRect(RECT video, SIZE screen) {
    if (screen.cx <= 0 || screen.cy <= 0)
        return video;
    return fit(fit(video, 1920, 1080), screen.cx, screen.cy);
}
RECT relativeRect(RECT b, RECT v) {
    int w = v.right - v.left, h = v.bottom - v.top;
    if (w <= 0 || h <= 0)
        return {};
    return {MulDiv(b.left - v.left, unit, w), MulDiv(b.top - v.top, unit, h),
            MulDiv(b.right - v.left, unit, w), MulDiv(b.bottom - v.top, unit, h)};
}
bool validImage(int w, int h) {
    return w > 0 && h > 0 && w <= 16384 && h <= 16384 && uint64_t(w) * h * 4 <= maxBytes;
}
std::string encode(const void *bits, int w, int h) {
    if (!bits || !validImage(w, h))
        return {};
    uLong bytes = static_cast<uLong>(w) * h * 4;
    uLongf n = compressBound(bytes);
    std::vector<uint8_t> compressed(n);
    if (compress2(compressed.data(), &n, static_cast<const Bytef *>(bits), bytes, Z_BEST_SPEED) != Z_OK ||
        (n + 2) / 3 * 4 > maxEncoded)
        return {};
    gchar *text = g_base64_encode(compressed.data(), n);
    std::string result(text);
    g_free(text);
    return result;
}

struct Client::Mirror {
    HWND window{};
    RECT pos{};
    int width{}, height{};
    int radiusFraction = -1, appliedRadius = -1, appliedAlpha = -1;
    SIZE regionSize{};
    unsigned alpha = opacity;
    unsigned nextWidth{}, nextHeight{}, expected{};
    std::vector<uint8_t> pixels;
    std::string incoming;
    ~Mirror() {
        if (window)
            DestroyWindow(window);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) {
            auto create = reinterpret_cast<CREATESTRUCTW *>(l);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto *self = reinterpret_cast<Mirror *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_NCHITTEST)
            return HTTRANSPARENT;
        if (m == WM_MOUSEACTIVATE)
            return MA_NOACTIVATE;
        if (m == WM_ERASEBKGND)
            return 1;
        if (m == WM_PAINT && self) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(h, &ps);
            RECT r{};
            GetClientRect(h, &r);
            if (!self->pixels.empty()) {
                BITMAPINFO bi{};
                bi.bmiHeader = {sizeof(BITMAPINFOHEADER), self->width, -self->height, 1, 32, BI_RGB};
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                StretchDIBits(dc, 0, 0, r.right, r.bottom, 0, 0, self->width, self->height,
                              self->pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
            }
            EndPaint(h, &ps);
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    bool place(bool raise = false) {
        if (pixels.empty() || IsRectEmpty(&pos))
            return true;
        if (!window) {
            if (!supportsExclusion())
                return false;
            WNDCLASSW c{};
            c.lpfnWndProc = proc;
            c.lpszClassName = className;
            c.hInstance = GetModuleHandleW(nullptr);
            if (!RegisterClassW(&c) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return false;
            window = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
                className, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, c.hInstance, this);
            DWORD affinity = 0;
            if (!window || !SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE) ||
                !GetWindowDisplayAffinity(window, &affinity) || affinity != WDA_EXCLUDEFROMCAPTURE) {
                if (window)
                    DestroyWindow(window);
                window = nullptr;
                return false;
            }
            raise = true;
        }
        RECT r = monitorRect();
        int w = r.right - r.left, h = r.bottom - r.top;
        if (w <= 0 || h <= 0)
            return false;
        int x = MulDiv(pos.left, w, unit), y = MulDiv(pos.top, h, unit);
        int width = std::max(1, MulDiv(pos.right, w, unit) - x);
        int height = std::max(1, MulDiv(pos.bottom, h, unit) - y);
        int radius = radiusFraction < 0 ? MulDiv(24, GetDpiForWindow(window), 96)
                                        : MulDiv(radiusFraction, width, unit);
        radius = std::clamp(radius, 0, std::min(width, height) / 2);
        if (appliedAlpha != int(alpha)) {
            if (!SetLayeredWindowAttributes(window, 0, BYTE(alpha), LWA_ALPHA))
                return false;
            appliedAlpha = int(alpha);
        }
        if (regionSize.cx != width || regionSize.cy != height || appliedRadius != radius) {
            HRGN region = radius ? CreateRoundRectRgn(0, 0, width + 1, height + 1, 2 * radius, 2 * radius)
                                 : CreateRectRgn(0, 0, width, height);
            if (!region)
                return false;
            if (!SetWindowRgn(window, region, TRUE)) {
                DeleteObject(region);
                return false;
            }
            regionSize = {width, height};
            appliedRadius = radius;
        }
        return SetWindowPos(window, raise ? HWND_TOPMOST : nullptr, r.left + x, r.top + y, width, height,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW | (raise ? 0 : SWP_NOZORDER)) != FALSE;
    }
    bool finish() {
        gsize n = 0;
        guchar *data = g_base64_decode(incoming.c_str(), &n);
        uLongf size = static_cast<uLongf>(nextWidth) * nextHeight * 4;
        std::vector<uint8_t> next(size);
        int result = uncompress(next.data(), &size, data, static_cast<uLong>(n));
        g_free(data);
        std::string{}.swap(incoming);
        expected = 0;
        if (result != Z_OK || size != next.size())
            return false;
        width = nextWidth;
        height = nextHeight;
        pixels.swap(next);
        if (!place())
            return false;
        if (window)
            InvalidateRect(window, nullptr, FALSE);
        return true;
    }
};
Client::Client() = default;
Client::~Client() = default;
void Client::clear() { mirrors.clear(); }
void Client::reposition() {
    for (auto &item : mirrors)
        item.second->place();
}
bool Client::receive(const std::string &message) {
    std::string_view rest(message);
    auto cmd = take(rest);
    unsigned id = 0;
    if (!number(rest, id) || !id)
        return false;
    if (cmd == "note-close") {
        mirrors.erase(id);
        return true;
    }
    auto it = mirrors.find(id);
    if (cmd == "note-pos") {
        unsigned l, t, r, b;
        if (!number(rest, l) || !number(rest, t) || !number(rest, r) || !number(rest, b) || l >= r ||
            t >= b || r > unit || b > unit)
            return false;
        unsigned alpha = opacity, radius = 0;
        bool styled = !rest.empty();
        if (styled && (!number(rest, alpha) || alpha < 51 || alpha > 255 || !number(rest, radius) ||
                       radius > unit || !rest.empty()))
            return false;
        if (it == mirrors.end()) {
            if (mirrors.size() >= maxNotes)
                return false;
            it = mirrors.emplace(id, std::make_unique<Mirror>()).first;
        }
        it->second->alpha = alpha;
        it->second->radiusFraction = styled ? int(radius) : -1;
        it->second->pos = {LONG(l), LONG(t), LONG(r), LONG(b)};
        return it->second->place();
    }
    if (it == mirrors.end())
        return false;
    auto &m = *it->second;
    if (cmd == "note-front")
        return m.place(true);
    if (cmd != "note-img")
        return false;
    unsigned w, h, total, offset;
    if (!number(rest, w) || !number(rest, h) || !number(rest, total) || !number(rest, offset) || w > 16384 ||
        h > 16384 || !validImage(w, h) || !total || total > maxEncoded || total % 4 || rest.empty() ||
        rest.size() > chunk || offset > total || rest.size() > total - offset)
        return false;
    if (!offset) {
        size_t used = 0;
        for (auto &item : mirrors) {
            auto &other = *item.second;
            used += other.pixels.size();
            if (&other != &m && other.expected)
                used += other.expected + size_t(other.nextWidth) * other.nextHeight * 4;
        }
        if (used + total + size_t(w) * h * 4 > budget)
            return false;
        m.nextWidth = w;
        m.nextHeight = h;
        m.expected = total;
        m.incoming.clear();
        m.incoming.reserve(total);
    }
    if (offset != m.incoming.size() || w != m.nextWidth || h != m.nextHeight || total != m.expected)
        return false;
    m.incoming.append(rest);
    return m.incoming.size() != total || m.finish();
}
} // namespace noteMirror
