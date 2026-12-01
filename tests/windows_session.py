"""Run both Windows apps on loopback with fresh identities and generated media."""
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ui = c.WinDLL("user32", use_last_error=True)
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
ui.EnumWindows.argtypes = [callback, w.LPARAM]
ui.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
ui.FindWindowExW.restype = w.HWND
ui.EnumChildWindows.argtypes = [w.HWND, callback, w.LPARAM]
ui.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
ui.GetDlgItem.argtypes = [w.HWND, c.c_int]
ui.GetDlgItem.restype = w.HWND
ui.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
ui.GetWindowRect.argtypes = [w.HWND, c.POINTER(w.RECT)]
ui.IsWindowVisible.argtypes = [w.HWND]
ui.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.POINTER(c.c_size_t)]
ui.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]


def message(h, msg, a=0, b=0):
    result = c.c_size_t()
    if not ui.SendMessageTimeoutW(h, msg, a, b, 2, 3000, c.byref(result)):
        raise RuntimeError(f"window did not process {msg}")
    return result.value


def text(h):
    buf = c.create_unicode_buffer(2048)
    message(h, 13, len(buf), c.addressof(buf))
    return buf.value


def windows(pid, class_name, parent=None):
    found = []
    @callback
    def visit(h, _):
        owner = w.DWORD()
        ui.GetWindowThreadProcessId(h, c.byref(owner))
        buf = c.create_unicode_buffer(128)
        ui.GetClassNameW(h, buf, len(buf))
        if owner.value == pid and (class_name is None or buf.value.lower() == class_name.lower()):
            found.append(h)
        return True
    if parent:
        ui.EnumChildWindows(parent, visit, 0)
    else:
        ui.EnumWindows(visit, 0)
    return found


def wait(check, what, seconds=16):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        time.sleep(.035)
    raise RuntimeError("timed out: " + what)


def click(h):
    message(h, 0x201, 1, 0x00090009)
    message(h, 0x202, 0, 0x00090009)


def scenario(path, env, capture_png=True):
    client = subprocess.Popen([path / "ScreenshoterClient.exe", "--test-source"], env=env)
    viewer = subprocess.Popen([path / "ScreenshoterSupervisor.exe"], env=env)
    try:
        def receiver():
            h = ui.FindWindowExW(w.HWND(-3), None, "ScreenshoterClient", None)
            owner = w.DWORD()
            if h:
                ui.GetWindowThreadProcessId(h, c.byref(owner))
            return h if owner.value == client.pid else None

        def client_has_no_windows():
            assert not any(ui.IsWindowVisible(h) for h in windows(client.pid, None)), "client opened a window"
            assert not ui.IsWindowVisible(cw)

        cw = wait(receiver, "client message receiver")
        client_has_no_windows()
        vw = wait(lambda: windows(viewer.pid, "ScreenshoterSupervisor"), "viewer startup")[0]
        theme_ids = (124, 125, 126)  # System, Light, Dark
        def checked_theme():
            return [item for item in theme_ids if message(ui.GetDlgItem(vw, item), 0xF0)]
        wait(lambda: ui.IsWindowVisible(ui.GetDlgItem(vw, theme_ids[0])), "theme options")
        assert checked_theme() == [124], "new profiles should follow Windows"
        for item in (126, 124, 125):
            message(ui.GetDlgItem(vw, item), 0xF5)  # BM_CLICK on an actual radio button
            assert checked_theme() == [item]

        def snapshot():
            if not capture_png:
                return  # Win32 screen DCs are unavailable on an inactive desktop.
            folder = Path(env["LOCALAPPDATA"]) / "test-png"
            before = set(folder.glob("*.png"))
            message(cw, 0x312, 1)
            created = wait(lambda: set(folder.glob("*.png")) - before, "manual PNG")
            for image in created:
                assert re.search(r"_(LEFT|RIGHT)_(UP|DOWN)\.png$", image.name)
                with image.open("rb") as handle:
                    assert handle.read(8) == bytes.fromhex("89504e470d0a1a0a")
        snapshot()
        edit = wait(lambda: ui.GetDlgItem(vw, 121), "address input")
        wait(lambda: ui.IsWindowVisible(edit), "visible address input")
        host = c.create_unicode_buffer("127.0.0.1")
        message(edit, 12, 0, c.addressof(host))
        message(cw, 0x111, 105)  # enable first pairing for 90 seconds
        ui.PostMessageW(vw, 0x111, 101, 0)
        code_control = ui.GetDlgItem(vw, 123)
        wait(lambda: ui.IsWindowVisible(code_control), "pairing panel")
        code = text(code_control)
        assert re.fullmatch(r"\d{6}", code), code
        wait(lambda: code in text(cw), "matching code in client tray status")
        client_has_no_windows()
        message(cw, 0x111, 108)
        message(vw, 0x111, 116)
        start = ui.GetDlgItem(vw, 103)
        stop = ui.GetDlgItem(vw, 104)
        wait(lambda: ui.IsWindowVisible(start), "connected")
        assert ui.IsWindowVisible(edit), "address must stay available while connected"
        message(vw, 0x111, 113)
        alias = ui.GetDlgItem(vw, 122)
        renamed = c.create_unicode_buffer("Рабочий ноутбук")
        message(alias, 12, 0, c.addressof(renamed))
        message(vw, 0x111, 114)
        book = Path(env["LOCALAPPDATA"]) / "Screenshoter/supervisor/devices.json"
        assert json.loads(book.read_text(encoding="utf-8"))[0]["name"] == renamed.value
        other = c.create_unicode_buffer("127.0.0.2")
        message(edit, 12, 0, c.addressof(other))
        message(vw, 0x111, 101)
        wait(lambda: text(ui.GetDlgItem(vw, 101)) == "Переподключиться", "failed switch")
        assert ui.IsWindowVisible(start)
        message(vw, 0x111, 103)
        wait(lambda: ui.IsWindowVisible(stop), "first decoded video frame")
        # Resolve the click target over the live video, including any renderer-owned child windows.
        ui.ChildWindowFromPointEx.argtypes = [w.HWND, w.POINT, w.UINT]
        ui.ChildWindowFromPointEx.restype = w.HWND
        point = w.POINT(260, 145)
        target = ui.ChildWindowFromPointEx(vw, point, 7)
        assert target == vw, "renderer intercepted the double click"
        location = point.y << 16 | point.x
        message(target, 0x203, 1, location)
        note = wait(lambda: windows(viewer.pid, "ScreenshoterProjectionNotes"), "notes opened")[0]
        draft = ui.GetDlgItem(note, 401)
        value = c.create_unicode_buffer("Проверить подпись на графике")
        message(draft, 12, 0, c.addressof(value))
        def mirrors():
            return [h for h in windows(client.pid, "ScreenshoterNoteMirror") if ui.IsWindowVisible(h)]
        assert not mirrors(), "draft became visible on the client"
        ui.PostMessageW(draft, 0x100, 13, 1)
        ui.PostMessageW(draft, 0x101, 13, 0xC0000001)
        wait(lambda: text(draft) == "", "Enter appended the note")
        mirror = wait(mirrors, "first published history on client")[0]
        assert not windows(client.pid, None, mirror), "client mirror has editor controls"
        def bounds(h):
            r = w.RECT()
            ui.GetWindowRect(h, c.byref(r))
            return r.left, r.top, r.right, r.bottom
        initial = bounds(mirror)
        message(note, 0x201, 1, (88 << 16) | 40)
        message(note, 0x200, 1, (70 << 16) | 15)
        message(note, 0x202, 0, (70 << 16) | 15)
        wait(lambda: bounds(mirror) != initial, "client history followed the supervisor drag")
        message(draft, 12, 0, c.addressof(value))
        message(vw, 0x203, 1, (310 << 16) | 50)
        notes = windows(viewer.pid, "ScreenshoterProjectionNotes")
        assert len(notes) == 2 and all(ui.IsWindowVisible(h) for h in notes)
        other_note = next(h for h in notes if h != note)
        other_draft = ui.GetDlgItem(other_note, 401)
        assert text(other_draft) == "" and text(draft) == value.value
        other_value = c.create_unicode_buffer("Вторая независимая заметка")
        message(other_draft, 12, 0, c.addressof(other_value))
        assert text(draft) == value.value
        assert mirrors() == [mirror]
        message(ui.GetDlgItem(other_note, 402), 0xF5)
        wait(lambda: len(mirrors()) == 2, "independent second client history")
        # Edit a copy of the light preset while the stream and both note windows are live.
        def select_option(parent, control_id, index):
            control = ui.GetDlgItem(parent, control_id)
            message(control, 0x14E, index)
            message(parent, 0x111, control_id | (1 << 16), control)
        def opacity(h):
            alpha = c.c_ubyte()
            assert ui.GetLayeredWindowAttributes(w.HWND(h), None, c.byref(alpha), None)
            return alpha.value
        choice = ui.GetDlgItem(note, 404)
        select_option(note, 404, 3)  # Оформление…
        settings = wait(lambda: windows(viewer.pid, "#32770"), "preset editor")[0]
        def select_preset(index):
            control = ui.GetDlgItem(settings, 721)
            message(control, 0x186, index)  # LB_SETCURSEL
            message(settings, 0x111, 721 | (1 << 16), control)
        def open_color():
            ui.PostMessageW(ui.GetDlgItem(settings, 723), 0xF5, 0, 0)
            return wait(lambda: next((h for h in windows(viewer.pid, "#32770")
                                      if h != settings and ui.IsWindowVisible(h) and ui.GetDlgItem(h, 773)), None), "color editor")
        def set_text(h, value):
            data = c.create_unicode_buffer(value)
            message(h, 12, 0, c.addressof(data))

        select_preset(1)
        color = open_color()
        set_text(ui.GetDlgItem(color, 773), "#FF0000")
        message(ui.GetDlgItem(color, 2), 0xF5)
        wait(lambda: not ui.IsWindow(color), "picker closed after cancel")
        color = open_color()
        assert text(ui.GetDlgItem(color, 773)) == "#F4F3EF", ("cancel must restore the original color", text(ui.GetDlgItem(color,773)))
        set_text(ui.GetDlgItem(color, 773), "#xx")
        assert not ui.IsWindowEnabled(ui.GetDlgItem(color, 1))
        set_text(ui.GetDlgItem(color, 773), "#1E445A")
        message(ui.GetDlgItem(color, 1), 0xF5)
        wait(lambda: not ui.IsWindow(color), "picker closed after apply")
        custom = c.create_unicode_buffer("Лунный свет")
        message(ui.GetDlgItem(settings, 722), 12, 0, c.addressof(custom))
        ui.SetThreadDpiAwarenessContext(w.HANDLE(-4))
        header = ui.GetDlgItem(settings, 733)
        composer = ui.GetDlgItem(settings, 734)
        canvas = ui.GetDlgItem(settings, 750)
        def drag_divider(grip, dy):
            left, top, right, bottom = bounds(grip)
            x, y = (right-left)//2, (bottom-top)//2
            message(grip, 0x201, 1, (y << 16) | x)
            cx, cy, _, _ = bounds(canvas)
            dest = ((top+y+dy-cy) << 16) | (left+x-cx)
            message(canvas, 0x200, 1, dest)
            message(canvas, 0x202, 0, dest)
        original = (bounds(header), bounds(composer))
        drag_divider(header, 22)
        drag_divider(composer, -24)
        assert bounds(header)[1] > original[0][1] and bounds(composer)[1] < original[1][1]
        message(ui.GetDlgItem(settings, 757), 0xF5)  # Automatic sizing
        assert (bounds(header), bounds(composer)) == original
        drag_divider(composer, -28)
        message(header, 0x100, 40, 0)  # Down adjusts the focused divider.
        message(ui.GetDlgItem(settings, 756), 0xF5)
        assert not ui.IsWindowVisible(header) and not ui.IsWindowVisible(composer)
        message(ui.GetDlgItem(settings, 755), 0xF5)
        assert ui.IsWindowVisible(header) and ui.IsWindowVisible(composer)
        for control_id, pos in ((730, 80), (731, 90), (732, 39)):
            track = ui.GetDlgItem(settings, control_id)
            message(track, 0x405, 1, pos)  # TBM_SETPOS
            message(settings, 0x114, 0, track)
        message(ui.GetDlgItem(settings, 751), 0xF5)
        message(ui.GetDlgItem(settings, 753), 0xF5)
        assert message(choice, 0x146) == 5, "new preset was not added to open notes"
        preset_file = book.with_name("note-presets.ini")
        packed = next(line for line in preset_file.read_text(encoding="utf-8").splitlines() if line.startswith("Values="))
        fields = [int(value) for value in packed.removeprefix("Values=").strip(";").split(";")]
        assert len(fields) == 9 and fields[0] == 0x1E445A, "one palette for both screens"
        assert fields[6] > 0 and fields[7] > 0, "dragged geometry persisted"
        select_preset(2)
        second_name = c.create_unicode_buffer("Вечер")
        message(ui.GetDlgItem(settings, 722), 12, 0, c.addressof(second_name))
        message(ui.GetDlgItem(settings, 753), 0xF5)
        assert message(choice, 0x146) == 6, "saving a second preset replaced the first"
        message(settings, 0x10)
        before = bounds(mirror)
        select_option(note, 404, 3)
        wait(lambda: opacity(mirror) == 230 and bounds(mirror) != before, "live client appearance")
        assert opacity(note) == 204 and opacity(other_note) != 204
        assert text(draft) == value.value and ui.IsWindowVisible(stop)
        assert message(ui.GetDlgItem(other_note, 404), 0x147) == 0
        message(vw, 0x111, 118)  # devices dashboard while streaming
        assert not any(ui.IsWindowVisible(h) for h in notes)
        wait(lambda: not mirrors(), "client mirrors hidden on devices page")
        wait(lambda: ui.IsWindowVisible(start) and text(start) == "Вернуться к показу", "devices during projection")
        message(ui.GetDlgItem(vw, 126), 0xF5)
        assert checked_theme() == [126]
        assert text(draft) == value.value, "theme change discarded an open draft"
        message(vw, 0x111, 103)
        wait(lambda: ui.IsWindowVisible(stop), "return to running projection")
        assert all(ui.IsWindowVisible(h) for h in notes)
        wait(lambda: len(mirrors()) == 2, "both histories restored")
        message(other_note, 0x10)
        assert windows(viewer.pid, "ScreenshoterProjectionNotes") == [note] and text(draft) == value.value
        wait(lambda: len(mirrors()) == 1, "closing one note removed only its mirror")
        snapshot()
        click(stop)
        time.sleep(ui.GetDoubleClickTime()/1000 + .1)
        click(stop)
        assert ui.IsWindowVisible(stop)
        rect0, rect1 = w.RECT(), w.RECT()
        ui.GetWindowRect(stop, c.byref(rect0))
        message(stop, 0x201, 1, 0x00090009)
        message(stop, 0x200, 1, 0x00300040)
        message(stop, 0x202, 0, 0x00090009)
        ui.GetWindowRect(stop, c.byref(rect1))
        assert (rect0.left,rect0.top) != (rect1.left,rect1.top)
        assert ui.IsWindowVisible(stop)
        click(stop); click(stop)
        wait(lambda: ui.IsWindowVisible(start) and not ui.IsWindowVisible(cw), "stop and return to connected")
        wait(lambda: not windows(viewer.pid, "ScreenshoterProjectionNotes"), "notes cleared after stop acknowledgement")
        snapshot()
        client_has_no_windows()
        message(cw, 0x312, 2)  # normal Ctrl+Shift+Z command
        wait(lambda: ui.IsWindowVisible(stop), "client hotkey restart")
        message(cw, 0x312, 2)
        wait(lambda: ui.IsWindowVisible(start) and not ui.IsWindowVisible(cw), "hotkey stop")
        message(vw, 0x111, 102)
        wait(lambda: not ui.IsWindowVisible(start) and ui.IsWindowVisible(edit), "disconnect")
        message(vw, 0x111, 111)
        wait(lambda: ui.IsWindowVisible(start), "pinned reconnect from device list")
        client_has_no_windows()
        ui.PostMessageW(vw, 0x111, 115, 0)  # forget the selected device
        dialog = wait(lambda: windows(viewer.pid, "#32770"), "forget confirmation")[0]
        message(dialog, 0x111, 6)  # IDYES
        wait(lambda: not ui.IsWindowVisible(start), "forgotten client disconnected")
        assert json.loads(book.read_text(encoding="utf-8")) == []
        assert message(ui.GetDlgItem(vw, 120), 0x18B) == 0  # LB_GETCOUNT
        message(vw, 0x10)  # WM_CLOSE, restart the supervisor with the same profile.
        viewer.wait(timeout=10)
        # Reopen a preset created by the earlier release with a different client palette.
        original_settings = preset_file.read_text(encoding="utf-8")
        preset_file.write_text(original_settings.replace(packed, packed + "1;16777215;0;255;", 1), encoding="utf-8")
        viewer = subprocess.Popen([path / "ScreenshoterSupervisor.exe"], env=env)
        vw = wait(lambda: windows(viewer.pid, "ScreenshoterSupervisor"), "viewer restart")[0]
        wait(lambda: ui.IsWindowVisible(ui.GetDlgItem(vw, 126)), "theme options after restart")
        assert checked_theme() == [126], "explicit theme was lost after restart"
        message(ui.GetDlgItem(vw, 127), 0xF5)
        settings = wait(lambda: windows(viewer.pid, "#32770"), "restored preset editor")[0]
        assert text(ui.GetDlgItem(settings, 722)) == custom.value
        assert message(ui.GetDlgItem(settings, 721), 0x18B) == 5  # LB_GETCOUNT
        color = open_color()
        assert text(ui.GetDlgItem(color, 773)) == "#1E445A", "legacy presets must keep the supervisor palette"
        message(ui.GetDlgItem(color, 2), 0xF5)
        message(ui.GetDlgItem(settings, 752), 0xF5)
        assert "1;16777215;0;255;" not in preset_file.read_text(encoding="utf-8")
        assert message(ui.GetDlgItem(settings, 731), 0x400) == 90  # TBM_GETPOS
        message(settings, 0x10)
        print("PASS: saved custom default, restored settings, switched one live note on both screens")
        print("PASS: theme controls, live change during projection and persisted preference")
        print("PASS: paired, renamed, preserved session on failed switch, projected, dragged and double-clicked Stop, restarted by hotkey, reconnected by saved key and forgot the device")
    except Exception:
        for p in (client,viewer):
            for name in ("ScreenshoterClient","ScreenshoterSupervisor","#32770"):
                for h in windows(p.pid,name):
                    print(name, [text(x) for x in windows(p.pid,"Static",h)], file=sys.stderr)
        raise
    finally:
        for p in (client, viewer):
            if p.poll() is None: p.terminate()
            p.wait(timeout=10)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="screenshoter-test-") as temp:
        env = dict(os.environ, LOCALAPPDATA=temp)
        scenario(Path(sys.argv[1]).resolve(), env, "--inactive-desktop" not in sys.argv[2:])
