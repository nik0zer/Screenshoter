#include "stop_button.hpp"
#include <algorithm>
#include <cstdlib>
#include <windowsx.h>

namespace {
struct Gesture {
    POINT down{}, origin{}, previous{};
    ULONGLONG downTime = 0, previousDown = 0;
    bool pressed = false, dragging = false, second = false;
};
POINT eventPosition(HWND button, LPARAM parameter) {
    POINT p{GET_X_LPARAM(parameter), GET_Y_LPARAM(parameter)};
    MapWindowPoints(button, GetParent(button), &p, 1);
    return p;
}
void moveWithin(HWND parent, HWND button, int x, int y) {
    RECT area{}, bounds{};
    GetClientRect(parent, &area);
    GetWindowRect(button, &bounds);
    SetWindowPos(button, HWND_TOP,
                 std::clamp(x, 0, std::max(0, int(area.right - bounds.right + bounds.left))),
                 std::clamp(y, 0, std::max(0, int(area.bottom - bounds.bottom + bounds.top))), 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
}
LRESULT CALLBACK procedure(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *g = reinterpret_cast<Gesture *>(GetWindowLongPtr(h, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE:
        SetWindowLongPtr(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new Gesture));
        return 0;
    case WM_LBUTTONDOWN: {
        g->pressed = true;
        g->dragging = false;
        g->down = eventPosition(h, l);
        g->downTime = GetTickCount64();
        RECT rc{};
        GetWindowRect(h, &rc);
        g->origin = {rc.left, rc.top};
        ScreenToClient(GetParent(h), &g->origin);
        g->second = g->previousDown && g->downTime - g->previousDown < GetDoubleClickTime() &&
                    std::abs(g->down.x - g->previous.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
                    std::abs(g->down.y - g->previous.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
        SetCapture(h);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g->pressed) {
            const auto p = eventPosition(h, l);
            int dx = p.x - g->down.x, dy = p.y - g->down.y;
            if (std::abs(dx) >= GetSystemMetrics(SM_CXDRAG) || std::abs(dy) >= GetSystemMetrics(SM_CYDRAG))
                g->dragging = true;
            if (g->dragging) {
                g->previousDown = 0;
                moveWithin(GetParent(h), h, g->origin.x + dx, g->origin.y + dy);
            }
        }
        return 0;
    case WM_LBUTTONUP: {
        if (!g->pressed)
            return 0;
        RECT rc{};
        GetClientRect(h, &rc);
        bool click = !g->dragging && PtInRect(&rc, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        bool stop = click && g->second;
        g->previousDown = click && !stop ? g->downTime : 0;
        g->previous = g->down;
        g->pressed = false;
        ReleaseCapture();
        if (stop)
            PostMessage(GetParent(h), WM_COMMAND, GetDlgCtrlID(h), reinterpret_cast<LPARAM>(h));
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g->pressed) {
            g->pressed = false;
            g->previousDown = 0;
        }
        return 0;
    case WM_SHOWWINDOW:
        if (g && !w)
            *g = Gesture{};
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc{};
        GetClientRect(h, &rc);
        HBRUSH brush = CreateSolidBrush(RGB(139, 40, 42));
        FillRect(dc, &rc, brush);
        DeleteObject(brush);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        DrawTextW(dc, L"Stop", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        delete g;
        SetWindowLongPtr(h, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProc(h, msg, w, l);
}
} // namespace
HWND CreateStopButton(HWND parent, int command) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = procedure;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_HAND);
    wc.lpszClassName = L"ScreenshoterProjectionStop";
    RegisterClassW(&wc);
    return CreateWindowW(wc.lpszClassName, L"Stop", WS_CHILD | WS_CLIPSIBLINGS, 16, 16, 82, 38, parent,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(command)), wc.hInstance, nullptr);
}
void KeepStopOnScreen(HWND parent, HWND button) {
    RECT r{};
    GetWindowRect(button, &r);
    POINT p{r.left, r.top};
    ScreenToClient(parent, &p);
    moveWithin(parent, button, p.x, p.y);
}
