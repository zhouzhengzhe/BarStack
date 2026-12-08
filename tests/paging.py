"""Verify the 12-item page boundary and desktop drop cancellation with either Shift state."""

import ctypes as c
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from desktop import u, w, window, wait, WM_CLOSE


def exercise(exe, home):
    items = []
    for i in range(13):
        folder = home / f"folder-{i:02}"
        folder.mkdir()
        items.append({"type": "folder", "name": folder.name, "target": str(folder)})
    config = home / "config.json"
    group = {
        "id": "paging",
        "name": "分页",
        "icon": {"mode": "container_glyph"},
        "tabs": [{"id": "tools", "name": "工具", "items": items}],
    }
    config.write_text(
        json.dumps(
            {
                "version": 1,
                "settings": {
                    "grid_rows": 4,
                    "show_item_labels": False,
                    "drag_out_require_shift": True,
                    "hover_close_delay_ms": 5000,
                },
                "groups": [group],
            }
        ),
        encoding="utf-8",
    )
    env = dict(os.environ, BARSTACK_HOME=str(home))
    proc = subprocess.Popen([exe, "--toggle", "paging"], env=env)
    h = None
    try:
        h = wait(lambda: window(proc.pid, "BarStack.Flyout"), "host")
        wait(lambda: u.IsWindowVisible(h), "open")
        rect = w.RECT()
        u.GetWindowRect(h, c.byref(rect))
        scale = u.GetDpiForWindow(h) / 96

        def point(x, y):
            return (x & 65535) | ((y & 65535) << 16)

        def mouse(msg, x, y, keys=0):
            u.SendMessageW(h, msg, keys, point(round(x * scale), round(y * scale)))

        def drag_out(keys):
            mouse(0x201, 60, 88, 1)
            mouse(0x200, 330, 88, 1 | keys)
            mouse(0x202, 330, 88, keys)

        assert rect.bottom - rect.top == round(324 * scale)
        u.SendMessageW(
            h,
            0x20A,
            (-120 & 65535) << 16,
            point(rect.left + round(60 * scale), rect.top + round(88 * scale)),
        )
        names = lambda: [
            i["name"]
            for i in json.loads(config.read_text(encoding="utf-8"))["groups"][0][
                "tabs"
            ][0]["items"]
        ]
        drag_out(0)
        assert len(names()) == 13
        drag_out(4)
        assert names() == [item["name"] for item in items]
        assert (home / "folder-12").is_dir()
        print(
            "PASS  3x4 capacity, page two, desktop drop cancelled with and without Shift"
        )
    finally:
        if h:
            u.PostMessageW(h, WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="BarStack-grid-") as tmp:
        exercise(str(Path(sys.argv[1]).resolve()), Path(tmp))
