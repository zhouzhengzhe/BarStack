"""On an interactive desktop, pass the daemon PID and the physical center X Y of a pinned group."""

import ctypes as c
import sys
import time

from desktop import WM_KEYDOWN, u, w, wait, window


def check_hover(pid, x, y):
    panel = window(pid, "BarStack.Flyout")
    assert panel and not u.IsWindowVisible(panel), "start with the group closed"
    original = w.POINT()
    u.GetCursorPos(c.byref(original))
    try:
        for moving in (True, False):
            u.SetCursorPos(x, y - 100)
            time.sleep(0.35)
            start = time.monotonic()
            step = 0
            while not u.IsWindowVisible(panel):
                assert time.monotonic() - start < 2, "group did not open on hover"
                offset = (-5, 0, 5, 0)[step % 4] if moving else 0
                u.SetCursorPos(x + offset, y)
                time.sleep(0.045)
                step += 1
            bounds = w.RECT()
            u.GetWindowRect(panel, c.byref(bounds))
            assert bounds.left <= x < bounds.right and bounds.bottom <= y
            print(f"PASS {'moving' if moving else 'stationary'} hover: "
                  f"{(time.monotonic() - start) * 1000:.0f} ms")
            u.SetCursorPos(x, bounds.top - 20)
            wait(lambda: not u.IsWindowVisible(panel), "preview closes on leave")
    finally:
        if u.IsWindowVisible(panel):
            u.SendMessageW(panel, WM_KEYDOWN, 27, 0)
        u.SetCursorPos(original.x, original.y)


if __name__ == "__main__":
    check_hover(*map(int, sys.argv[1:]))
