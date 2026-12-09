#include "../src/ui/note_mirror.hpp"
#include "../src/media/capture_module.hpp"
#include "../src/capture/capture_api.h"
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <thread>

namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
COLORREF backdrop = RGB(20, 220, 40);
LRESULT CALLBACK backdropProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT p{};
        HDC dc = BeginPaint(h, &p);
        SetDCBrushColor(dc, backdrop);
        FillRect(dc, &p.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        RECT area{};
        GetClientRect(h,&area);
        SetDCBrushColor(dc, backdrop==RGB(20,220,40)?RGB(60,175,65):RGB(62,55,180));
        for (int x=0;x<area.right;x+=27) {
            RECT stripe{x,0,x+9,area.bottom};
            FillRect(dc,&stripe,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        EndPaint(h, &p);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
struct Sample {
    std::atomic<bool> run{true}, found{false};
    int channel;
    RECT region;
    std::vector<uint32_t> pixels;
};
std::vector<uint32_t> checkFrame(ProjectionCapture capture, int channel, RECT region) {
    Sample check{};
    check.channel = channel;
    check.region = region;
    auto active = [](void *p) -> int { return static_cast<Sample *>(p)->run.load(); };
    auto frame = [](void *p, const uint8_t *src, int w, int h, unsigned stride) {
        auto &s = *static_cast<Sample *>(p);
        if (s.found || s.region.left<0 || s.region.top<0 || s.region.right>w || s.region.bottom>h) return;
        auto color = src + size_t(h / 4) * stride + size_t(w / 4) * 4;
        if (color[s.channel] > 135 && color[s.channel] > color[(s.channel + 1) % 3] + 45 &&
            color[s.channel] > color[(s.channel + 2) % 3] + 45) {
            for(int y=s.region.top;y<s.region.bottom;++y) {
                auto *row=reinterpret_cast<const uint32_t *>(src+size_t(y)*stride);
                for(int x=s.region.left;x<s.region.right;++x) s.pixels.push_back(row[x]&0xffffff);
            }
            s.found = true;
        }
    };
    std::atomic<bool> done{false};
    auto deadline = GetTickCount64() + 4000;
    std::thread worker([&] {
        capture(&check, active, frame);
        done = true;
    });
    while (!done && !check.found && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
    check.run = false;
    worker.join();
    require(check.found, "WGC did not return the expected test pixel");
    return std::move(check.pixels);
}
void run() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto dll = captureModule();
    auto capture = dll ? reinterpret_cast<ProjectionCapture>(GetProcAddress(dll, "CapturePrimary")) : nullptr;
    require(capture, "production Windows Graphics Capture bridge");
    auto screen = noteMirror::monitorRect();
    int w = screen.right - screen.left, h = screen.bottom - screen.top;
    RECT region{w/5-16,h/5-16,MulDiv(w,36,100)+16,MulDiv(h,35,100)+16};
    WNDCLASSW c{};
    c.lpfnWndProc = backdropProc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"ScreenshoterTestPatch";
    require(RegisterClassW(&c), "register test window");
    HWND bg = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"",
                              WS_POPUP, screen.left+region.left,screen.top+region.top,
                              region.right-region.left,region.bottom-region.top,nullptr,
                              nullptr, c.hInstance, nullptr);
    ShowWindow(bg, SW_SHOWNA);
    UpdateWindow(bg);
    auto baseline=checkFrame(capture,1,region);
    noteMirror::Client client;
    std::vector<uint32_t> red(400, 0x00ff0000);
    auto encoded = noteMirror::encode(red.data(), 20, 20);
    require(client.receive("note-pos 1 200000 200000 300000 300000"), "position accepted");
    require(client.receive("note-img 1 20 20 " + std::to_string(encoded.size()) + " 0 " + encoded),
            "mirror accepted");
    HWND mirror = FindWindowW(L"ScreenshoterNoteMirror", nullptr);
    require(mirror && IsWindowVisible(mirror), "visible mirror");
    DWORD affinity = 0;
    require(GetWindowDisplayAffinity(mirror, &affinity) && affinity == 0x11, "capture exclusion");
    require(!GetWindow(mirror, GW_CHILD), "read-only window");
    // Positive control with a synthetic red square, never user notes.
    require(SetWindowDisplayAffinity(mirror, WDA_NONE), "positive control");
    UpdateWindow(mirror);
    require(checkFrame(capture,2,region)!=baseline,"control image must differ");
    require(SetWindowDisplayAffinity(mirror, affinity), "restore exclusion");
    require(checkFrame(capture,1,region)==baseline,"every RGB pixel under and around the note must match");
    require(client.receive("note-pos 1 230000 220000 360000 350000"),"move and resize");
    require(checkFrame(capture,1,region)==baseline,"moving and resizing must leave every RGB pixel unchanged");
    require(client.receive("note-pos 1 230000 220000 360000 350000 224 220000"), "apply client style");
    HRGN shape = CreateRectRgn(0, 0, 0, 0);
    RECT clientArea{};
    GetClientRect(mirror, &clientArea);
    BYTE alpha{};
    require(GetWindowRgn(mirror, shape) != ERROR && !PtInRegion(shape, 0, 0) &&
                PtInRegion(shape, clientArea.right / 2, clientArea.bottom / 2),
            "rounded mirror contains center only at corners");
    DeleteObject(shape);
    require(GetLayeredWindowAttributes(mirror, nullptr, &alpha, nullptr) && alpha == 224, "client opacity");
    require(checkFrame(capture, 1, region) == baseline, "rounded styled window remains excluded");
    require(!client.receive("note-pos 1 1 2 3 4 256 0"), "reject out of range alpha");
    backdrop = RGB(20, 40, 230);
    InvalidateRect(bg, nullptr, FALSE);
    UpdateWindow(bg);
    auto movingBackground=checkFrame(capture,0,region);
    require(client.receive("note-close 1") && !IsWindow(mirror), "close");
    require(checkFrame(capture,0,region)==movingBackground,"closing must leave the background unchanged");
    printf("Compared %zu RGB pixels including the outline and surrounding background: zero differences.\n",
           baseline.size());
    DestroyWindow(bg);
}
} // namespace
int main() {
    try {
        run();
        puts("PASS: WGC sees the colored mirror in the control and the changing underlying window with "
             "exclusion");
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
