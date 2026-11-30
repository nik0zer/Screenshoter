"""Run both Windows apps on loopback with fresh identities and generated media."""
import ctypes as c
from ctypes import wintypes as w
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
        if owner.value == pid and buf.value.lower() == class_name.lower():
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


def scenario(path, env):
    client = subprocess.Popen([path / "ScreenshoterClient.exe", "--test-source"], env=env)
    viewer = subprocess.Popen([path / "ScreenshoterSupervisor.exe"], env=env)
    try:
        cw = wait(lambda: windows(client.pid, "ScreenshoterClient"), "client startup")[0]
        vw = wait(lambda: windows(viewer.pid, "ScreenshoterSupervisor"), "viewer startup")[0]
        def snapshot():
            folder = Path(env["LOCALAPPDATA"]) / "test-png"
            before = set(folder.glob("*.png"))
            message(cw, 0x312, 1)
            created = wait(lambda: set(folder.glob("*.png")) - before, "manual PNG")
            for image in created:
                assert re.search(r"_(LEFT|RIGHT)_(UP|DOWN)\.png$", image.name)
                with image.open("rb") as handle:
                    assert handle.read(8) == bytes.fromhex("89504e470d0a1a0a")
        snapshot()
        edit = wait(lambda: windows(viewer.pid, "Edit", vw), "address input")[0]
        host = c.create_unicode_buffer("127.0.0.1")
        message(edit, 12, 0, c.addressof(host))
        message(cw, 0x111, 105)  # open a local pairing window
        ui.PostMessageW(vw, 0x111, 101, 0)
        dialogs = [wait(lambda p=p: windows(p.pid, "#32770"), "pairing dialog")[0] for p in (client, viewer)]
        codes = []
        for p, dialog in zip((client, viewer), dialogs):
            prompt = " ".join(text(h) for h in windows(p.pid, "Static", dialog))
            match = re.search(r"\b\d{6}\b", prompt)
            if not match: raise AssertionError(prompt)
            codes.append(match.group())
        assert codes[0] == codes[1]
        for dialog in dialogs: ui.PostMessageW(dialog, 0x111, 6, 0)
        start = ui.GetDlgItem(vw, 103)
        stop = ui.GetDlgItem(vw, 104)
        wait(lambda: ui.IsWindowVisible(start), "connected")
        message(vw, 0x111, 103)
        wait(lambda: ui.IsWindowVisible(stop), "first decoded video frame")
        assert ui.IsWindowVisible(cw), "sharing indicator missing"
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
        snapshot()
        message(cw, 0x312, 2)  # normal Ctrl+Shift+Z command
        wait(lambda: ui.IsWindowVisible(stop), "client hotkey restart")
        message(cw, 0x312, 2)
        wait(lambda: ui.IsWindowVisible(start) and not ui.IsWindowVisible(cw), "hotkey stop")
        message(vw, 0x111, 102)
        wait(lambda: ui.IsWindowVisible(edit), "disconnect")
        message(vw, 0x111, 101)
        wait(lambda: ui.IsWindowVisible(start), "pinned reconnect")
        print("PASS: paired, projected, dragged Stop, double-click stop, hotkey restart/stop, reconnected")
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
        scenario(Path(sys.argv[1]).resolve(), env)
