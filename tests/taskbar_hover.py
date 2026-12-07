"""On an interactive desktop, pass the daemon PID and the physical center X Y of a pinned group."""

import ctypes as c
import sys
import time

from desktop import WM_KEYDOWN, u, w, wait, window


def check_taskbar_tip(panel, x, y):
    u.WindowFromPoint.argtypes = [w.POINT]
    bar = u.GetAncestor(u.WindowFromPoint(w.POINT(x, y)), 2)
    bounds = w.RECT()
    u.GetWindowRect(panel, c.byref(bounds))
    start = time.monotonic()
    visible_since = None
    last_step = -1
    while time.monotonic() - start < 4.8:
        now = time.monotonic()
        step = int((now - start) * 2)
        if step != last_step:
            u.SetCursorPos(x + (step % 3) - 1, y)
            last_step = step
        assert u.IsWindowVisible(panel), "preview closed while hovering over its button"
        found = False
        for cls in ("Xaml_WindowedPopupClass", "tooltips_class32"):
            popup = 0
            while popup := u.FindWindowExW(0, popup, cls, None):
                rect = w.RECT()
                if (u.IsWindowVisible(popup) and u.GetWindow(popup, 4) == bar
                        and u.GetWindowRect(popup, c.byref(rect))
                        and rect.left <= x < rect.right and rect.top < bounds.bottom
                        and rect.bottom > bounds.top):
                    found = True
                    break
        visible_since = (visible_since or now) if found else None
        assert visible_since is None or now - visible_since < .18, "group tooltip covers the preview"
        time.sleep(.016)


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
            if not moving:
                check_taskbar_tip(panel, x, y)
                print("PASS group tooltip does not stay over the visible preview")
            u.SetCursorPos(x, bounds.top - 20)
            wait(lambda: not u.IsWindowVisible(panel), "preview closes on leave")
    finally:
        if u.IsWindowVisible(panel):
            u.SendMessageW(panel, WM_KEYDOWN, 27, 0)
        u.SetCursorPos(original.x, original.y)


if __name__ == "__main__":
    check_hover(*map(int, sys.argv[1:]))
