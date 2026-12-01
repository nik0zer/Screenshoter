#include "stop_button.hpp"
#include <algorithm>
#include <cstdlib>
#include <windowsx.h>

namespace {
struct Gesture {
    POINT down{}, origin{}, previous{};
    ULONGLONG downTime = 0, previousDown = 0;
    bool pressed = false, dragging = false, second = false, hovered = false;
};
constexpr int ButtonWidth = 116, ButtonHeight = 40, CornerRadius = 11;
constexpr UINT_PTR ClickTimer = 1;

void drawButton(HWND button, HDC dc, const Gesture &gesture) {
    DRAWITEMSTRUCT item{};
    item.CtlType = ODT_BUTTON;
    item.CtlID = GetDlgCtrlID(button);
    item.itemAction = ODA_DRAWENTIRE;
    item.itemState = (gesture.hovered ? ODS_HOTLIGHT : 0) | (gesture.pressed ? ODS_SELECTED : 0) |
                     (gesture.previousDown ? ODS_CHECKED : 0);
    item.hwndItem = button;
    item.hDC = dc;
    GetClientRect(button, &item.rcItem);
    SendMessage(GetParent(button), WM_DRAWITEM, item.CtlID, reinterpret_cast<LPARAM>(&item));
}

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
    case WM_SIZE: {
        const int diameter = MulDiv(2 * CornerRadius, GetDpiForWindow(h), 96);
        HRGN clip = CreateRoundRectRgn(0, 0, LOWORD(l) + 1, HIWORD(l) + 1, diameter, diameter);
        if (clip && !SetWindowRgn(h, clip, TRUE))
            DeleteObject(clip);
        return 0;
    }
    case WM_DPICHANGED_AFTERPARENT: {
        const UINT dpi = GetDpiForWindow(h);
        SetWindowPos(h, nullptr, 0, 0, MulDiv(ButtonWidth, dpi, 96), MulDiv(ButtonHeight, dpi, 96),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        KeepStopOnScreen(GetParent(h), h);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        KillTimer(h, ClickTimer);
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
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!g->hovered) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
            g->hovered = TrackMouseEvent(&track) != FALSE;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (g->pressed) {
            const auto p = eventPosition(h, l);
            int dx = p.x - g->down.x, dy = p.y - g->down.y;
            if (std::abs(dx) >= GetSystemMetrics(SM_CXDRAG) || std::abs(dy) >= GetSystemMetrics(SM_CYDRAG))
                g->dragging = true;
            if (g->dragging) {
                SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
                g->previousDown = 0;
                moveWithin(GetParent(h), h, g->origin.x + dx, g->origin.y + dy);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        g->hovered = false;
        InvalidateRect(h, nullptr, FALSE);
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
        const auto elapsed = GetTickCount64() - g->downTime;
        const UINT interval = GetDoubleClickTime();
        if (g->previousDown && elapsed < interval)
            SetTimer(h, ClickTimer, interval - static_cast<UINT>(elapsed), nullptr);
        else
            g->previousDown = 0;
        InvalidateRect(h, nullptr, FALSE);
        if (stop)
            PostMessage(GetParent(h), WM_COMMAND, GetDlgCtrlID(h), reinterpret_cast<LPARAM>(h));
        return 0;
    }
    case WM_TIMER:
        if (w == ClickTimer) {
            KillTimer(h, ClickTimer);
            if (!g->pressed) {
                g->previousDown = 0;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (g->pressed) {
            g->pressed = false;
            g->previousDown = 0;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_SHOWWINDOW:
        if (g && !w) {
            KillTimer(h, ClickTimer);
            *g = Gesture{};
            if (GetCapture() == h)
                ReleaseCapture();
        }
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        drawButton(h, dc, *g);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        drawButton(h, reinterpret_cast<HDC>(w), *g);
        return 0;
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
    const UINT dpi = GetDpiForWindow(parent);
    const int inset = MulDiv(16, dpi, 96);
    return CreateWindowW(wc.lpszClassName, L"Stop", WS_CHILD | WS_CLIPSIBLINGS, inset, inset,
                         MulDiv(ButtonWidth, dpi, 96), MulDiv(ButtonHeight, dpi, 96), parent,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(command)), wc.hInstance, nullptr);
}
void KeepStopOnScreen(HWND parent, HWND button) {
    RECT r{};
    GetWindowRect(button, &r);
    POINT p{r.left, r.top};
    ScreenToClient(parent, &p);
    moveWithin(parent, button, p.x, p.y);
}
