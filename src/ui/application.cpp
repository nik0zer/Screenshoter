#include "application.hpp"
#include "supervisor_view.hpp"
#include <windowsx.h>
#include "capture_module.hpp"
#include "../capture/capture_api.h"
#include "control.h"
#include "projection.hpp"
#include "stop_button.hpp"
#include "projection_notes.hpp"
#include "note_mirror.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <shellapi.h>
#include <string>

namespace {
constexpr UINT TrayMessage = WM_APP + 1;
std::string word(std::string &text) {
    const auto at = text.find(' ');
    std::string part = text.substr(0, at);
    text = at == std::string::npos ? "" : text.substr(at + 1);
    return part;
}

struct Application {
    HINSTANCE instance{};
    SupervisorView view;
    ProjectionNotes notes;
    noteMirror::Client mirrors;
    bool notePeer = false, styledNotes = false;
    ULONGLONG nextNoteSync = 0;
    int candidate = 0;
    HWND window{}, address{}, connect{}, disconnect{}, start{}, video{}, stop{};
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
    bool client() const {
        return snapshot != nullptr;
    }
    HWND widget(const wchar_t *cls, const wchar_t *label, int id, DWORD style, int x, int y, int width,
                int height) {
        auto h = CreateWindowW(cls, label, WS_CHILD | style, x, y, width, height, window,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessage(h, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return h;
    }
    void label(const std::wstring &message) {
        if (!client()) {
            view.showNotice(message);
            return;
        }
        SetWindowTextW(window, message.c_str());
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
    void syncViewer() {
        view.linked = linked;
        view.connecting = connecting;
        view.peerIP = peerIP;
        view.playing = run && !busy && !stopping;
        view.refresh();
        EnableWindow(start, !busy && !stopping);
    }
    void dashboard() {
        notes.setVisible(false);
        view.inVideo = false;
        ShowWindow(video, SW_HIDE);
        ShowWindow(stop, SW_HIDE);
        syncViewer();
    }
    void idle() {
        if (!client()) {
            dashboard();
            view.showNotice(L"");
            return;
        }
        label(linked ? L"Подключено  ·  " + peerIP : L"Ожидание подключения");
    }
    bool send(std::string message) {
        return linked && ControlSend(session, message.data()) != 0;
    }
    void resetMedia() {
        notes.clear();
        mirrors.clear();
        notePeer = false;
        styledNotes = false;
        nextNoteSync = 0;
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
        notice(L"Projection: " + FromUtf8(reason));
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
        view.inVideo = true;
        notes.setVisible(true);
        syncViewer();
        ShowWindow(video, SW_SHOWNA);
        ShowWindow(stop, SW_SHOWNA);
        KeepStopOnScreen(window, stop);
        SetWindowPos(view.devicesPage, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    void announceNoteScreen() {
        RECT r = noteMirror::monitorRect();
        int width = synthetic ? 320 : r.right - r.left, height = synthetic ? 180 : r.bottom - r.top;
        if (width > 0 && height > 0) {
            send("state " + std::to_string(run) + " note-styles-v1");
            send("state " + std::to_string(run) + " notes-v1 " + std::to_string(width) + " " +
                 std::to_string(height));
        }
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
            notice(L"Projection: " + FromUtf8(text));
            return;
        }
        if (type == "state" && text == "playing" && client()) {
            startedAt = 0;
            notePeer = true;
            announceNoteScreen();
            return;
        }
        if (type == "state" && run && !stopping) {
            if (!client() && text == "note-styles-v1") {
                styledNotes = true;
                return;
            }
            if (!client() && text.rfind("notes-v1 ", 0) == 0) {
                text.erase(0, 9);
                auto w = word(text);
                int width = 0, height = 0;
                auto a = std::from_chars(w.data(), w.data() + w.size(), width);
                auto b = std::from_chars(text.data(), text.data() + text.size(), height);
                if (a.ec == std::errc{} && a.ptr == w.data() + w.size() && b.ec == std::errc{} &&
                    b.ptr == text.data() + text.size() && width > 0 && width <= 16384 && height > 0 &&
                    height <= 16384) {
                    notePeer = true;
                    notes.setScreenSize({width, height});
                }
                return;
            }
            if (client() && notePeer && text.rfind("note-", 0) == 0) {
                if (!mirrors.receive(text)) {
                    mirrors.clear();
                    notePeer = false;
                    send("state " + std::to_string(run) + " notes-unavailable");
                }
                return;
            }
            if (!client() && text == "notes-unavailable") {
                notePeer = false;
                SetWindowTextW(
                    window,
                    L"Screenshoter Supervisor — клиент не может показать заметки отдельно от захвата");
                return;
            }
        }
        if (type == "state" && !client() && text.compare(0, 5, "warn ") == 0) {
            warning = text.substr(5);
            SetWindowTextW(window, (L"Screenshoter Supervisor — " + FromUtf8(warning)).c_str());
            return;
        }
        if (type == "state" && !client() && text == "audio-restored") {
            warning.clear();
            SetWindowTextW(window, L"Screenshoter Supervisor");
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
            pendingPeer = FromUtf8(info);
            label(L"Сопряжение · " + pendingPeer);
            return;
        }
        auto detail = FromUtf8(info);
        auto split = detail.find(L'\n');
        auto first = detail.substr(0, split);
        if (first.size() < 6) {
            ControlApprove(id, 0);
            return;
        }
        view.targetIP = first.substr(0, first.find(L' '));
        view.pairValue = first.substr(first.size() - 6);
        view.pairNote = split == std::wstring::npos ? L"" : detail.substr(split + 1);
        view.pairId = id;
        dashboard();
    }
    void startConnection(bool saved) {
        if (candidate)
            return;
        auto device = view.selected();
        if (saved && device.key.empty())
            return;
        if (saved && linked && device.key == view.activeKey) {
            view.showNotice(L"Это устройство уже подключено.");
            return;
        }
        auto ip = view.typedAddress();
        auto target = ToUtf8(saved ? device.key : ip);
        if (!saved && linked && ip == peerIP) {
            view.showNotice(L"По этому адресу уже есть соединение.");
            return;
        }
        candidate = saved ? ControlSelectDevice(target.data()) : ControlConnect(target.data());
        if (!candidate) {
            view.showNotice(saved ? L"Устройство недоступно." : L"Введите IPv4-адрес клиента.");
            return;
        }
        connecting = true;
        view.targetIP = saved ? device.ip : ip;
        dashboard();
        view.showNotice(saved ? L"Ищем устройство и проверяем ключ…"
                              : L"Проверяем устройство по указанному адресу…");
    }
    std::wstring connectionError(const std::string &reason) {
        if (reason == "peer did not confirm pairing" || reason == "pairing timed out" ||
            reason == "pairing declined")
            return L"Сопряжение не завершено. На ноутбуке выберите «Сопряжение нового супервайзера», затем "
                   L"снова откройте меню и подтвердите код.";
        if (reason == "saved key mismatch")
            return L"По этому адресу отвечает другое устройство. Сохранённый ключ не совпал.";
        if (reason == "device not found")
            return L"Устройство не найдено. Проверьте, запущен ли клиент, или введите его текущий IP.";
        if (reason == "unknown peer key")
            return L"Клиент доверяет другому ключу супервайзера.";
        return L"Не удалось подключиться. " + FromUtf8(reason);
    }
    void poll() {
        // Some Win32 controls enter a nested message loop.
        if (!guiReady)
            return;
        guiReady = false;
        std::array<char, 66000> buffer{};
        int id = 0;
        while (ControlPoll(&id, buffer.data(), int(buffer.size()))) {
            std::string data = buffer.data();
            auto kind = word(data);
            if (client()) {
                if (id < session)
                    continue;
                if (id > session)
                    session = id;
            } else if (id != session && id != candidate)
                continue;
            if (kind == "pair") {
                if (client() || id == candidate)
                    pair(id, data);
            } else if (kind == "connected") {
                std::wstring addressChange;
                if (!client()) {
                    if (id != candidate)
                        continue;
                    resetMedia();
                    session = id;
                    candidate = 0;
                    view.pairId = 0;
                    peerIP = FromUtf8(word(data));
                    auto split = data.find('\n');
                    view.activeKey = FromUtf8(data.substr(0, split));
                    if (split != std::string::npos)
                        addressChange = FromUtf8(data.substr(split + 1));
                    view.reload(true);
                } else {
                    peerIP = FromUtf8(data);
                }
                linked = true;
                connecting = false;
                pairingSession = 0;
                pendingPeer.clear();
                sequence = 0;
                idle();
                if (!addressChange.empty())
                    view.showNotice(addressChange);
            } else if (kind == "closed") {
                if (!client() && id == candidate) {
                    candidate = 0;
                    connecting = false;
                    view.pairId = 0;
                    syncViewer();
                    view.showNotice(connectionError(data));
                    continue;
                }
                if (!client() && id != session)
                    continue;
                pairingSession = 0;
                pendingPeer.clear();
                linked = false;
                session = client() ? id : 0;
                if (!client())
                    view.activeKey.clear();
                resetMedia();
                if (!client() && !data.empty() && !connecting)
                    view.showNotice(L"Соединение закрыто. " + FromUtf8(data));
            } else if (kind == "message" && linked && id == session)
                message(data);
        }
        if (run) {
            media.poll([this](const std::string &type, const std::string &value) {
                if (type == "error") {
                    fail(value);
                    return;
                }
                if (type == "warning") {
                    notice(FromUtf8(value));
                    send("state " + std::to_string(run) + " warn " + value);
                    return;
                }
                if (type == "audio-restored") {
                    notice(L"Аудиоустройства подключены");
                    send("state " + std::to_string(run) + " audio-restored");
                    return;
                }
                if (!send(type + " " + std::to_string(run) + " " + value))
                    ControlClose(session);
            });
            if (!client() && busy && run && media.videoFrames() > 0) {
                busy = false;
                startedAt = 0;
                if (!candidate)
                    displayVideo();
                else
                    syncViewer();
                send("state " + std::to_string(run) + " playing");
            }
            if (!client() && notePeer && !stopping && GetTickCount64() >= nextNoteSync) {
                nextNoteSync = GetTickCount64() + 30;
                notes.synchronize(
                    [this](std::string value) { send("state " + std::to_string(run) + " " + value); },
                    styledNotes);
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
        case BorderEnabled:
            notice(L"Показ без рамки разрешён для следующих демонстраций");
            break;
        case BorderRequired:
            notice(L"Для следующих демонстраций включена рамка Windows");
            break;
        case BorderPending:
            notice(L"Ожидание ответа в системном диалоге Windows");
            break;
        case BorderDenied:
            notice(L"Windows не дала разрешение. Рамка остаётся включённой");
            break;
        default:
            notice(L"Не удалось изменить настройку рамки Windows");
            break;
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
        auto mode = borderRequest    ? BorderPending
                    : borderSettings ? borderSettings(BorderQuery, &borderRequest)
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
        case Connect:
            if (!client())
                startConnection(false);
            break;
        case SelectSaved:
            if (!client())
                startConnection(true);
            break;
        case DevicesPage:
            if (!client())
                dashboard();
            break;
        case NoteAppearance:
            if (!client())
                notes.showSettings(window);
            break;
        case ThemeSystem:
        case ThemeLight:
        case ThemeDark:
            if (!client()) {
                view.chooseTheme(action);
                notes.setDarkTheme(view.darkTheme());
            }
            break;
        case SavedMenu:
            if (!client())
                view.showMenu({-1, -1});
            break;
        case RenameDevice:
            if (!client())
                view.beginRename();
            break;
        case SaveName:
            if (!client() && !view.storeName())
                view.showNotice(L"Введите имя от 1 до 64 символов.");
            break;
        case CancelRename:
            if (!client())
                view.endRename();
            break;
        case ForgetDevice:
            if (!client()) {
                auto d = view.selected();
                if (d.key.empty())
                    break;
                auto prompt = L"Забыть «" + d.name + L"»? Для нового подключения понадобится сверить код.";
                if (MessageBoxW(window, prompt.c_str(), L"Забыть устройство", MB_YESNO | MB_DEFBUTTON2) ==
                    IDYES) {
                    auto key = ToUtf8(d.key);
                    char empty[] = "";
                    if (ControlEditDevice(key.data(), empty, 1)) {
                        view.endRename();
                        view.reload();
                    } else
                        view.showNotice(L"Не удалось сохранить список устройств.");
                }
            }
            break;
        case AcceptCode:
        case CancelCode:
            if (!client() && candidate && view.pairId == candidate) {
                ControlApprove(candidate, action == AcceptCode);
                view.pairId = 0;
                syncViewer();
                view.showNotice(action == AcceptCode ? L"Ожидаем подтверждение на ноутбуке…"
                                                     : L"Сопряжение отменено.");
            }
            break;
        case Disconnect:
            ControlClose(0);
            linked = false;
            connecting = false;
            if (!client()) {
                session = 0;
                candidate = 0;
                view.activeKey.clear();
                view.pairId = 0;
            }
            resetMedia();
            break;
        case Start:
            if (!client() && run && !busy && !stopping)
                displayVideo();
            else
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
                borderSettings =
                    reinterpret_cast<ProjectionBorder>(GetProcAddress(module, "ConfigureCaptureBorder"));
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
            if (!view.create(window))
                return false;
            address = view.address;
            start = view.start;
            connect = view.connect;
            disconnect = view.disconnect;
            video =
                widget(L"STATIC", L"", 0, WS_CLIPCHILDREN | WS_CLIPSIBLINGS | SS_BLACKRECT, 0, 0, 860, 460);
            // The video renderer owns child windows. Route pointer input on the picture to the supervisor.
            EnableWindow(video, FALSE);
            stop = view.stop;
        }
        if (!ControlInit(client() ? (synthetic ? 2 : 1) : 0))
            return false;
        if (!client()) {
            notes.loadPresets();
            view.reload();
            notes.setDarkTheme(view.darkTheme());
            RECT area{};
            GetClientRect(window, &area);
            MoveWindow(video, 0, 0, area.right, area.bottom, FALSE);
        }
        guiReady = true;
        idle();
        return SetTimer(window, 1, 15, nullptr) != 0;
    }
    LRESULT handle(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case WM_PAINT:
            if (!client() && view.parent) {
                PAINTSTRUCT ps;
                HDC dc = BeginPaint(window, &ps);
                view.paint(dc);
                EndPaint(window, &ps);
                return 0;
            }
            break;
        case WM_PRINTCLIENT:
            if (!client() && view.parent) {
                view.paint((HDC)w);
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            if (!client())
                return 1;
            break;
        case WM_DRAWITEM:
            if (!client()) {
                view.drawItem(*(DRAWITEMSTRUCT *)l);
                return TRUE;
            }
            break;
        case WM_MEASUREITEM:
            if (!client() && ((MEASUREITEMSTRUCT *)l)->CtlID == DeviceList) {
                ((MEASUREITEMSTRUCT *)l)->itemHeight = MulDiv(58, GetDpiForWindow(window), 96);
                return TRUE;
            }
            break;
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
            if (!client())
                return (LRESULT)view.controlColors((HDC)w, (HWND)l);
            break;
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE:
            if (!client() && guiReady) {
                view.applyTheme();
                notes.setDarkTheme(view.darkTheme());
            }
            break;
        case EditNotePreset:
            if (!client())
                notes.showSettings(window, int(w));
            return 0;
        case PresetSaved:
            if (!client())
                notes.refreshPresets(int(w));
            return 0;
        case SettingsClosed:
            if (!client())
                notes.settingsClosed(reinterpret_cast<HWND>(l));
            return 0;
        case WM_CONTEXTMENU:
            if (!client() && (HWND)w == view.list) {
                view.showMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                return 0;
            }
            break;
        case WM_LBUTTONDBLCLK:
            if (!client() && view.inVideo && !notes.open(window, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}))
                MessageBoxW(window, L"Не удалось открыть заметки.", L"Screenshoter", MB_ICONERROR);
            return 0;
        case WM_MOVE:
            notes.followOwner();
            break;
        case WM_DISPLAYCHANGE:
            if (client() && run && notePeer) {
                mirrors.reposition();
                announceNoteScreen();
            }
            break;
        case WM_GETMINMAXINFO:
            if (!client()) {
                auto *limits = (MINMAXINFO *)l;
                UINT dpi = GetDpiForWindow(window);
                limits->ptMinTrackSize = {MulDiv(700, dpi, 96), MulDiv(510, dpi, 96)};
                return 0;
            }
            break;
        case WM_DPICHANGED:
            if (!client() && view.parent) {
                const RECT &r = *(RECT *)l;
                SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                view.dpiChanged();
                return 0;
            }
            break;
        case WM_COMMAND:
            if (!client() && LOWORD(w) == AddressEdit) {
                if (HIWORD(w) == EN_CHANGE)
                    view.updateTip();
                if (HIWORD(w) == EN_SETFOCUS || HIWORD(w) == EN_KILLFOCUS)
                    InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            if (!client() && LOWORD(w) == DeviceList) {
                if (HIWORD(w) == LBN_SELCHANGE)
                    view.selectRow();
                if (HIWORD(w) == LBN_DBLCLK)
                    startConnection(true);
                return 0;
            }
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
            if (!client() && view.parent)
                view.layout();
            if (video) {
                MoveWindow(video, 0, 0, LOWORD(l), HIWORD(l), TRUE);
                KeepStopOnScreen(window, stop);
                notes.followOwner();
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
            notes.clear();
            mirrors.clear();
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
    SetProcessDpiAwarenessContext(snapshot ? DPI_AWARENESS_CONTEXT_SYSTEM_AWARE
                                           : DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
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
    app.synthetic = snapshot && std::wstring(GetCommandLineW()).find(L" --test-source") != std::wstring::npos;
    GError *error = nullptr;
    if (!gst_init_check(nullptr, nullptr, &error)) {
        if (!snapshot)
            MessageBoxW(nullptr, FromUtf8(error ? error->message : "GStreamer initialization failed").c_str(),
                        L"Screenshoter", MB_ICONERROR);
        if (error)
            g_error_free(error);
        CloseHandle(singleton);
        return 1;
    }
    WNDCLASSW wc{};
    wc.style = snapshot ? 0 : CS_DBLCLKS;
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
        snapshot ? 0 : MulDiv(962, GetDpiForSystem(), 96), snapshot ? 0 : MulDiv(624, GetDpiForSystem(), 96),
        snapshot ? HWND_MESSAGE : nullptr, nullptr, instance, &app);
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
        if (app.notes.dialogMessage(msg))
            continue;
        if (!snapshot && IsDialogMessageW(h, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CloseHandle(singleton);
    return static_cast<int>(msg.wParam);
}
