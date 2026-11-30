#include "application.hpp"
#include "capture_module.hpp"
#include "../capture/capture_api.h"
#include "control.h"
#include "projection.hpp"
#include "stop_button.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <shellapi.h>
#include <string>

namespace {
enum { Connect = 101, Disconnect, Start, Stop, Pair, Forget, Quit, AllowPair, RejectPair, ChangeBorder };
constexpr UINT TrayMessage = WM_APP + 1;
std::wstring wide(const std::string &text) {
    if (text.empty())
        return {};
    int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring result(length, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), result.data(), length);
    return result;
}
std::string word(std::string &text) {
    const auto at = text.find(' ');
    std::string part = text.substr(0, at);
    text = at == std::string::npos ? "" : text.substr(at + 1);
    return part;
}

struct Application {
    HINSTANCE instance{};
    HWND window{}, status{}, address{}, connect{}, disconnect{}, start{}, video{}, stop{}, forget{};
    bool (*snapshot)(bool) = nullptr;
    Projection media;
    NOTIFYICONDATAW tray{};
    bool stopping = false;
    bool connecting = false, linked = false, busy = false, synthetic = false, guiReady = false;
    int session = 0, run = 0, sequence = 0;
    ULONGLONG pairingUntil = 0, startedAt = 0;
    std::wstring peerIP, pendingPeer;
    int pairingSession = 0;
    ProjectionBorder borderSettings = nullptr;
    void *borderRequest = nullptr;
    std::string warning;
    bool client() const { return snapshot != nullptr; }
    HWND widget(const wchar_t *cls, const wchar_t *label, int id, DWORD style, int x, int y, int width,
                int height) {
        auto h = CreateWindowW(cls, label, WS_CHILD | style, x, y, width, height, window,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessage(h, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return h;
    }
    void label(const std::wstring &message) {
        SetWindowTextW(client() ? window : status, message.c_str());
        if (client() && tray.cbSize) {
            tray.hIcon = LoadIcon(nullptr, run ? IDI_WARNING : IDI_APPLICATION);
            auto tip = L"Screenshoter · " + message;
            wcsncpy_s(tray.szTip, tip.c_str(), _TRUNCATE);
            Shell_NotifyIconW(NIM_MODIFY, &tray);
        }
    }
    void notice(const std::wstring &message) {
        if (client() && run)
            label(L"Идёт показ экрана и звука · " + peerIP + L" · " + message);
        else
            label(message);
    }
    void idle() {
        if (!client()) {
            ShowWindow(video, SW_HIDE);
            ShowWindow(stop, SW_HIDE);
            ShowWindow(status, SW_SHOW);
            ShowWindow(address, linked ? SW_HIDE : SW_SHOW);
            ShowWindow(connect, linked ? SW_HIDE : SW_SHOW);
            EnableWindow(connect, !connecting);
            ShowWindow(start, linked ? SW_SHOW : SW_HIDE);
            EnableWindow(start, !busy);
            ShowWindow(disconnect, (linked || connecting) ? SW_SHOW : SW_HIDE);
            ShowWindow(forget, !linked && !connecting ? SW_SHOW : SW_HIDE);
        }
        label(linked       ? L"Подключено  ·  " + peerIP
              : connecting ? L"Подключение…"
                           : L"Ожидание подключения");
    }
    bool send(std::string message) { return linked && ControlSend(session, message.data()) != 0; }
    void resetMedia() {
        run = 0;
        busy = false;
        startedAt = 0;
        stopping = false;
        warning.clear();
        if (!client())
            SetWindowTextW(window, L"Screenshoter Supervisor");
        media.close();
        idle();
    }
    void stopProjection() {
        if (!run || stopping)
            return;
        const auto command = "stop " + std::to_string(run);
        if (client()) {
            resetMedia();
            send(command);
        } else if (send(command)) {
            stopping = true;
            busy = true;
            startedAt = GetTickCount64();
            media.close();
            idle();
            label(L"Остановка демонстрации…");
        } else {
            ControlClose(session);
            resetMedia();
        }
    }
    void fail(const std::string &reason) {
        if (run)
            send("error " + std::to_string(run) + " " + reason.substr(0, 300));
        resetMedia();
        notice(L"Projection: " + wide(reason));
    }
    void startProjection() {
        if (!linked) {
            notice(L"Сначала подключите супервайзер.");
            return;
        }
        if (run || busy)
            return;
        if (!client()) {
            busy = true;
            startedAt = GetTickCount64();
            EnableWindow(start, FALSE);
            label(L"Запуск демонстрации…");
            if (!send("start " + std::to_string(sequence)))
                ControlClose(session);
            return;
        }
        run = ++sequence;
        startedAt = GetTickCount64();
        label(L"Идёт показ экрана, микрофона и звука ПК · " + peerIP);
        if (!send("state " + std::to_string(run) + " starting")) {
            resetMedia();
            return;
        }
        std::string error;
        if (!media.open(true, synthetic, 0, error))
            fail(error);
    }
    void displayVideo() {
        ShowWindow(status, SW_HIDE);
        ShowWindow(disconnect, SW_HIDE);
        ShowWindow(start, SW_HIDE);
        ShowWindow(video, SW_SHOW);
        ShowWindow(stop, SW_SHOW);
        KeepStopOnScreen(window, stop);
    }
    void message(std::string text) {
        std::string type = word(text);
        if (type == "start") {
            if (client() && text == std::to_string(sequence))
                startProjection();
            return;
        }
        std::string number = word(text);
        int id = 0;
        auto parsed = std::from_chars(number.data(), number.data() + number.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() || id < 1)
            return;
        if (type == "state" && !client() && text == "starting" && !run && id > sequence) {
            sequence = run = id;
            busy = true;
            startedAt = GetTickCount64();
            label(L"Запуск демонстрации…");
            EnableWindow(start, FALSE);
            std::string error;
            if (!media.open(false, false, reinterpret_cast<uintptr_t>(video), error))
                fail(error);
            return;
        }
        if (id != run)
            return;
        if (type == "stop" || (type == "state" && text == "stopped" && !client())) {
            resetMedia();
            if (client())
                send("state " + std::to_string(id) + " stopped");
            return;
        }
        if (type == "error") {
            resetMedia();
            notice(L"Projection: " + wide(text));
            return;
        }
        if (type == "state" && text == "playing" && client()) {
            startedAt = 0;
            return;
        }
        if (type == "state" && !client() && text.compare(0, 5, "warn ") == 0) {
            warning = text.substr(5);
            SetWindowTextW(window, (L"Screenshoter Supervisor — " + wide(warning)).c_str());
            return;
        }
        if (stopping)
            return;
        if (type == "ice" || (type == "answer" && client()) || (type == "offer" && !client())) {
            std::string error;
            if (!media.receive(type, text, error))
                fail(error);
        }
    }
    void pair(int id, const std::string &info) {
        if (client()) {
            if (!pairingUntil || GetTickCount64() > pairingUntil) {
                ControlApprove(id, 0);
                return;
            }
            pairingUntil = 0;
            pairingSession = id;
            pendingPeer = wide(info);
            label(L"Сопряжение · " + pendingPeer);
            return;
        }
        std::wstring prompt = L"Сверьте код с меню клиента в трее. Адрес клиента и код:\n\n" + wide(info) +
                              L"\n\nЗапомнить этот клиент для последующих подключений?";
        bool yes = MessageBoxW(window, prompt.c_str(), L"Screenshoter · Сопряжение",
                               MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES;
        ControlApprove(id, yes);
    }
    void poll() {
        // A pairing dialog runs a nested Win32 message loop.
        if (!guiReady)
            return;
        guiReady = false;
        std::array<char, 66000> buffer{};
        int id = 0;
        while (ControlPoll(&id, buffer.data(), int(buffer.size()))) {
            if (id < session)
                continue;
            if (id > session) {
                session = id;
            }
            std::string data = buffer.data();
            auto kind = word(data);
            if (kind == "pair") {
                pair(id, data);
            } else if (kind == "connected") {
                linked = true;
                connecting = false;
                pairingSession = 0;
                pendingPeer.clear();
                sequence = 0;
                peerIP = wide(data);
                idle();
            } else if (kind == "closed") {
                pairingSession = 0;
                pendingPeer.clear();
                bool showError = (linked || connecting) && !client() && !data.empty();
                linked = false;
                connecting = false;
                resetMedia();
                if (showError)
                    label(L"Соединение закрыто: " + wide(data));
            } else if (kind == "message" && linked)
                message(data);
        }
        if (run) {
            media.poll([this](const std::string &type, const std::string &value) {
                if (type == "error") {
                    fail(value);
                    return;
                }
                if (type == "warning") {
                    notice(wide(value));
                    send("state " + std::to_string(run) + " warn " + value);
                    return;
                }
                if (!send(type + " " + std::to_string(run) + " " + value))
                    ControlClose(session);
            });
            if (!client() && busy && run && media.videoFrames() > 0) {
                busy = false;
                startedAt = 0;
                displayVideo();
                send("state " + std::to_string(run) + " playing");
            }
        }
        if (startedAt && GetTickCount64() - startedAt > 20000) {
            if (stopping || !run)
                ControlClose(session);
            fail("Projection timed out");
        }
        guiReady = true;
    }
    void reportBorder(BorderResult result) {
        switch (result) {
        case BorderEnabled: notice(L"Показ без рамки разрешён для следующих демонстраций"); break;
        case BorderRequired: notice(L"Для следующих демонстраций включена рамка Windows"); break;
        case BorderPending: notice(L"Ожидание ответа в системном диалоге Windows"); break;
        case BorderDenied: notice(L"Windows не дала разрешение. Рамка остаётся включённой"); break;
        default: notice(L"Не удалось изменить настройку рамки Windows"); break;
        }
    }
    void trayMenu() {
        HMENU menu = CreatePopupMenu();
        int displayedSession = pairingSession;
        if (displayedSession) {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, (L"Сверьте код · " + pendingPeer).c_str());
            AppendMenuW(menu, MF_STRING, AllowPair,
                        L"Разрешить этому супервайзеру показ экрана, микрофона и звука");
            AppendMenuW(menu, MF_STRING, RejectPair, L"Отклонить сопряжение");
        } else {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, tray.szTip);
            AppendMenuW(menu, MF_STRING, Pair, L"Сопряжение нового супервайзера…");
        }
        auto mode = borderRequest ? BorderPending : borderSettings ? borderSettings(BorderQuery, &borderRequest)
                                                                  : BorderUnavailable;
        const bool configurable = mode == BorderRequired || mode == BorderEnabled;
        const wchar_t *borderLabel = mode == BorderPending ? L"Ожидание разрешения Windows…"
            : !configurable ? L"Показ без рамки недоступен для этой установки"
            : mode == BorderEnabled ? L"Вернуть рамку для следующего показа"
                                    : L"Разрешить показ без рамки…";
        AppendMenuW(menu, configurable ? MF_STRING : MF_GRAYED, ChangeBorder, borderLabel);
        AppendMenuW(menu, MF_STRING, Forget, L"Отозвать доступ супервайзера");
        if (run)
            AppendMenuW(menu, MF_STRING, Stop, L"Остановить демонстрацию");
        AppendMenuW(menu, MF_STRING, Quit, L"Выход");
        POINT p{};
        GetCursorPos(&p);
        SetForegroundWindow(window);
        int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, window, nullptr);
        DestroyMenu(menu);
        if ((action == AllowPair || action == RejectPair) && displayedSession != pairingSession)
            return;
        if (action == ChangeBorder && configurable && !borderRequest) {
            reportBorder(borderSettings(mode == BorderEnabled ? BorderRestore : BorderAsk, &borderRequest));
        } else if (action)
            command(action);
    }
    void command(int action) {
        switch (action) {
        case Connect: {
            char ip[64]{};
            GetWindowTextA(address, ip, sizeof(ip));
            if (!ControlConnect(ip)) {
                label(L"Введите IPv4-адрес клиента.");
                break;
            }
            connecting = true;
            idle();
            break;
        }
        case Disconnect:
            ControlClose(0);
            linked = false;
            connecting = false;
            resetMedia();
            break;
        case Start:
            startProjection();
            break;
        case Stop:
            stopProjection();
            break;
        case AllowPair:
        case RejectPair:
            if (client() && pairingSession) {
                ControlApprove(pairingSession, action == AllowPair);
                pairingSession = 0;
                pendingPeer.clear();
                label(L"Ожидание подключения");
            }
            break;
        case Pair:
            pairingUntil = GetTickCount64() + 90000;
            notice(L"В течение 90 секунд подключитесь с супервайзера и сверьте код.");
            break;
        case Forget:
            if (client() || MessageBoxW(window, L"Завершить соединение и удалить сохранённое сопряжение?",
                                        L"Screenshoter", MB_YESNO | MB_DEFBUTTON2) == IDYES) {
                stopProjection();
                bool ok = ControlForget();
                linked = false;
                connecting = false;
                idle();
                notice(ok ? L"Сопряжение удалено" : L"Ошибка удаления сопряжения");
            }
            break;
        case Quit:
            DestroyWindow(window);
            break;
        }
    }
    bool setup() {
        if (client()) {
            if (auto module = captureModule())
                borderSettings = reinterpret_cast<ProjectionBorder>(GetProcAddress(module, "ConfigureCaptureBorder"));
            tray.cbSize = sizeof(tray);
            tray.hWnd = window;
            tray.uID = 1;
            tray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
            tray.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
            tray.uCallbackMessage = TrayMessage;
            wcscpy_s(tray.szTip, L"Screenshoter Client");
            if (!Shell_NotifyIconW(NIM_ADD, &tray)) {
                if (!synthetic)
                    return false;
                tray.cbSize = 0; // A private test desktop has no Explorer notification area.
            }
            UINT mods = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
            if (!RegisterHotKey(window, 1, mods, VK_OEM_7) || !RegisterHotKey(window, 2, mods, 'Z') ||
                !RegisterHotKey(window, 3, mods, VK_OEM_COMMA))
                return false;
        } else {
            status = widget(L"STATIC", L"", 0, WS_VISIBLE, 18, 16, 560, 26);
            address = widget(L"EDIT", L"", 0, WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 18, 54, 190, 32);
            SendMessageW(address, 0x1501, TRUE, reinterpret_cast<LPARAM>(L"IP клиента"));
            connect = widget(L"BUTTON", L"Подключиться", Connect, WS_TABSTOP, 220, 54, 145, 32);
            start = widget(L"BUTTON", L"Projection", Start, WS_TABSTOP, 18, 96, 135, 34);
            disconnect = widget(L"BUTTON", L"Отключиться", Disconnect, WS_TABSTOP, 164, 96, 145, 34);
            forget = widget(L"BUTTON", L"Забыть сопряжение", Forget, WS_TABSTOP, 18, 100, 175, 28);
            video =
                widget(L"STATIC", L"", 0, WS_CLIPCHILDREN | WS_CLIPSIBLINGS | SS_BLACKRECT, 0, 0, 860, 460);
            stop = CreateStopButton(window, Stop);
        }
        if (!ControlInit(client() ? (synthetic ? 2 : 1) : 0))
            return false;
        guiReady = true;
        idle();
        return SetTimer(window, 1, 15, nullptr) != 0;
    }
    LRESULT handle(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case WM_COMMAND:
            command(LOWORD(w));
            return 0;
        case WM_TIMER:
            if (borderRequest) {
                auto result = borderSettings(BorderPoll, &borderRequest);
                if (result != BorderPending)
                    reportBorder(result);
            }
            poll();
            return 0;
        case WM_HOTKEY:
            if (w == 1 && snapshot) {
                if (!snapshot(synthetic))
                    notice(L"Не удалось сохранить PNG.");
            } else if (w == 2) {
                if (run)
                    stopProjection();
                else
                    startProjection();
            } else if (w == 3)
                DestroyWindow(window);
            return 0;
        case TrayMessage:
            if (l == WM_RBUTTONUP || l == WM_LBUTTONUP)
                trayMenu();
            return 0;
        case WM_SIZE:
            if (video) {
                MoveWindow(video, 0, 0, LOWORD(l), HIWORD(l), TRUE);
                KeepStopOnScreen(window, stop);
            }
            return 0;
        case WM_CLOSE:
            if (client() && run) {
                stopProjection();
                return 0;
            }
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            if (borderRequest)
                borderSettings(BorderCancel, &borderRequest);
            if (tray.cbSize)
                Shell_NotifyIconW(NIM_DELETE, &tray);
            KillTimer(window, 1);
            if (controlInitialized)
                ControlClose(0);
            media.close();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, msg, w, l);
    }
    bool controlInitialized = false;
};
LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        auto *app = static_cast<Application *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        app->window = h;
        SetWindowLongPtr(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto *app = reinterpret_cast<Application *>(GetWindowLongPtr(h, GWLP_USERDATA));
    return app ? app->handle(msg, w, l) : DefWindowProcW(h, msg, w, l);
}
} // namespace
int RunApplication(HINSTANCE instance, int show, bool (*snapshot)(bool)) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    Application app;
    app.instance = instance;
    app.snapshot = snapshot;
    HANDLE singleton = CreateMutexW(
        nullptr, FALSE, snapshot ? L"Local\\Screenshoter.Client" : L"Local\\Screenshoter.Supervisor");
    if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleton)
            CloseHandle(singleton);
        return 1;
    }
    app.synthetic =
        snapshot && std::wstring(GetCommandLineW()).find(L" --test-source") != std::wstring::npos;
    GError *error = nullptr;
    if (!gst_init_check(nullptr, nullptr, &error)) {
        if (!snapshot)
            MessageBoxW(nullptr, wide(error ? error->message : "GStreamer initialization failed").c_str(),
                        L"Screenshoter", MB_ICONERROR);
        if (error)
            g_error_free(error);
        CloseHandle(singleton);
        return 1;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = snapshot ? L"ScreenshoterClient" : L"ScreenshoterSupervisor";
    RegisterClassW(&wc);
    // The client owns only a Win32 message receiver for hotkeys and the notification area.
    auto h = CreateWindowExW(
        0, wc.lpszClassName, snapshot ? L"Screenshoter Client" : L"Screenshoter Supervisor",
        snapshot ? 0 : WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        snapshot ? 0 : 880, snapshot ? 0 : 540, snapshot ? HWND_MESSAGE : nullptr, nullptr, instance, &app);
    if (!h || !app.setup()) {
        const wchar_t *detail =
            L"Не удалось запустить Screenshoter. Проверьте горячие клавиши, доступ к профилю и порт 49372.";
        if (snapshot)
            OutputDebugStringW(detail);
        else
            MessageBoxW(h, detail, L"Screenshoter", MB_ICONERROR);
        if (h)
            DestroyWindow(h);
        CloseHandle(singleton);
        return 1;
    }
    app.controlInitialized = true;
    if (!snapshot)
        ShowWindow(h, show);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!snapshot && IsDialogMessageW(h, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(singleton);
    return static_cast<int>(msg.wParam);
}
