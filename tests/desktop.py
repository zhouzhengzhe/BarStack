"""Run on an interactive Windows 11 desktop: python tests/desktop.py target/release/BarStack.exe."""

import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

u = c.windll.user32
u.SetProcessDpiAwarenessContext(c.c_void_p(-4))
WM_CLOSE, WM_KEYDOWN = 0x10, 0x100


def wait(check, label, timeout=8):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.02)
    raise AssertionError(label)


def window(pid, class_name):
    found = []

    @c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def visit(h, unused):
        ident = w.DWORD()
        u.GetWindowThreadProcessId(h, c.byref(ident))
        buf = c.create_unicode_buffer(128)
        u.GetClassNameW(h, buf, len(buf))
        if ident.value == pid and buf.value == class_name:
            found.append(h)
        return True

    u.EnumWindows(visit, 0)
    return found[0] if found else None


def scenario(exe, home):
    env = dict(os.environ, BARSTACK_HOME=str(home))
    process = subprocess.Popen([exe, "--daemon"], env=env)
    cursor = w.POINT()
    u.GetCursorPos(c.byref(cursor))
    h = None
    try:
        h = wait(lambda: window(process.pid, "BarStack.Flyout"), "daemon window")
        links = home / "Programs" / "BarStack"
        wait(lambda: (links / "研发.lnk").is_file(), "group shortcuts")
        config = home / "config.json"
        read = lambda: json.loads(config.read_text(encoding="utf-8"))
        assert [g["id"] for g in read()["groups"]] == ["daily", "dev"]
        for ico in (home / "Groups").glob("*/*.ico"):
            data = ico.read_bytes()
            assert struct.unpack_from("<HHH", data) == (0, 1, 6)
            for i, size in enumerate([256, 64, 48, 32, 24, 16]):
                width, height, _, _, _, depth, length, offset = struct.unpack_from(
                    "<BBBBHHII", data, 6 + i * 16
                )
                assert (width or 256, height or 256, depth) == (size, size, 32)
                assert data[
                    offset : offset + 8
                ] == b"\x89PNG\r\n\x1a\n" and offset + length <= len(data)
        bar = u.FindWindowW("Shell_TrayWnd", None)
        bounds = w.RECT()
        u.GetWindowRect(bar, c.byref(bounds))
        anchor = (bounds.left + 100, (bounds.top + bounds.bottom) // 2)

        def toggle(group):
            u.SetCursorPos(*anchor)
            subprocess.run([exe, "--toggle", group], env=env, check=True, timeout=4)
            wait(lambda: u.IsWindowVisible(h), "toggle visible")
            r = w.RECT()
            u.GetWindowRect(h, c.byref(r))
            assert r.right > r.left and r.bottom <= bounds.bottom
            u.SetCursorPos(r.left + 24, r.top + 24)
            return r

        def layout_point(x, y):
            scale = u.GetDpiForWindow(h) / 96
            return round(x * scale) | (round(y * scale) & 0xFFFF) << 16

        def mouse(msg, x, y, keys=0):
            u.SendMessageW(h, msg, keys, layout_point(x, y))

        def drag(start, hover, end):
            mouse(0x201, *start, 1)
            mouse(0x200, *hover, 1)
            time.sleep(0.72)
            mouse(0x200, *hover, 1)
            mouse(0x202, *end)

        panel = toggle("daily")
        u.SetCursorPos(panel.right - 8, panel.top - 12)
        time.sleep(read()["settings"]["hover_close_delay_ms"] / 1000 + 0.3)
        assert u.IsWindowVisible(h), "a clicked group must stay open when the pointer leaves"
        u.SetCursorPos(*anchor)
        subprocess.run([exe, "--toggle", "daily"], env=env, check=True, timeout=4)
        wait(lambda: not u.IsWindowVisible(h), "second click closes the group")
        toggle("daily")
        # The menu lives in the header; opening it must not activate the last grid item.
        more = layout_point(275, 22)
        u.PostMessageW(h, 0x201, 1, more)
        u.PostMessageW(h, 0x202, 0, more)
        popup = wait(lambda: window(process.pid, "#32768"), "header menu opens")
        u.PostMessageW(popup, WM_KEYDOWN, 27, 0)
        wait(lambda: not u.IsWindowVisible(popup), "header menu closes")
        first = lambda: read()["groups"][0]["tabs"][0]["items"]
        original = [i["name"] for i in first()]
        assert len(original) >= 2
        drag((60, 88), (158, 88), (158, 88))
        wait(lambda: first()[0]["type"] == "subgroup", "merge two items")
        assert [i["name"] for i in first()[0]["items"]] == [original[1], original[0]]
        mouse(0x201, 60, 88, 1)
        mouse(0x202, 60, 88)
        u.SendMessageW(h, WM_KEYDOWN, 8, 0)
        u.SendMessageW(h, WM_KEYDOWN, 27, 0)
        assert not u.IsWindowVisible(h)
        # Reopen and draw after the hidden panel releases its graphics objects and DLLs.
        time.sleep(3.5)
        dev_rect = toggle("dev")
        if len(sys.argv) > 2:
            folder = home / "drop sample"
            folder.mkdir()
            scale = u.GetDpiForWindow(h) / 96
            x, y = dev_rect.left + round(160 * scale), dev_rect.top + round(88 * scale)
            subprocess.run(
                [sys.argv[2], str(folder), str(x), str(y), str(h)],
                check=True,
                timeout=5,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
            wait(
                lambda: any(
                    i.get("type") == "folder" and Path(i["target"]).samefile(folder)
                    for i in read()["groups"][1]["tabs"][0]["items"]
                ),
                "OLE folder drop",
            )
            dev_tabs = lambda: read()["groups"][1]["tabs"]
            moved = dev_tabs()[0]["items"][0]["name"]
            # Start a fresh interaction after the external OLE source relinquishes focus.
            u.SendMessageW(h, WM_KEYDOWN, 27, 0)
            toggle("dev")
            drag((60, 88), (101, 25), (60, 88))
            wait(
                lambda: (
                    dev_tabs()[1]["items"]
                    and dev_tabs()[1]["items"][0]["name"] == moved
                ),
                "drag across tabs",
            )
            mouse(0x201, 60, 88, 1)
            mouse(0x200, 330, 88, 1)
            mouse(0x202, 330, 88)
            assert dev_tabs()[1]["items"][0]["name"] == moved, "desktop drop must cancel"
            assert folder.is_dir()
            invalid = home / "unsupported.txt"
            invalid.write_text("test")
            before = read()
            subprocess.run(
                [sys.argv[2], str(invalid), str(x), str(y), str(h), "--expect-none"],
                creationflags=subprocess.CREATE_NO_WINDOW,
                check=True,
                timeout=5,
            )
            assert not window(process.pid, "#32770"), "unsupported file interrupted the drag"
            assert before == read() and invalid.exists()
            print(
                "PASS  OLE folder drop, rejected file, hover transfer across tabs, desktop drop cancellation"
            )
        u.SendMessageW(h, WM_KEYDOWN, 27, 0)
        for group in ("dev", "daily"):
            link = links / ({"daily": "日常", "dev": "研发"}[group] + ".lnk")
            command = "$s=New-Object -ComObject Shell.Application;$i=$s.NameSpace($env:BS_LINK_DIR).ParseName($env:BS_LINK_NAME);$i.ExtendedProperty('System.AppUserModel.ID')"
            out = subprocess.check_output(
                ["powershell", "-NoProfile", "-Command", command],
                env=dict(env, BS_LINK_DIR=str(link.parent), BS_LINK_NAME=link.name),
            )
            identity = out.strip().decode("ascii")
            assert identity.startswith("BarStack.Profile.") and identity.endswith(
                "." + group
            )
        print(
            "PASS  daemon, IPC toggles, independent shell IDs, six ICO frames, merge persistence, navigation, Escape"
        )
    finally:
        u.SetCursorPos(cursor.x, cursor.y)
        if h:
            u.PostMessageW(h, WM_CLOSE, 0, 0)
        try:
            process.wait(timeout=4)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="BarStack-test-") as tmp:
        scenario(str(Path(sys.argv[1]).resolve()), Path(tmp))
