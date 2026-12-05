#include "platform.h"
bool fullscreen(HMONITOR mon) {
  QUERY_USER_NOTIFICATION_STATE state{};
  HWND foreground = GetForegroundWindow();
  if (foreground && SUCCEEDED(SHQueryUserNotificationState(&state)) &&
      state == QUNS_RUNNING_D3D_FULL_SCREEN &&
      MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) == mon)
    return true;
  struct Check {
    HMONITOR mon;
    RECT bounds;
    bool full = false;
  } c{mon};
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(mon, &mi);
  c.bounds = mi.rcMonitor;
  EnumWindows(
      [](HWND h, LPARAM arg) -> BOOL {
        auto &c = *reinterpret_cast<Check *>(arg);
        if (!IsWindowVisible(h) || IsIconic(h) || h == ui.hwnd ||
            MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != c.mon)
          return TRUE;
        wchar_t cls[128];
        GetClassNameW(h, cls, 128);
        if (!wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") || wcsstr(cls, L"TrayWnd") ||
            GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
          return TRUE;
        DWORD hidden = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &hidden, sizeof(hidden));
        if (hidden)
          return TRUE;
        RECT r{};
        GetWindowRect(h, &r);
        auto b = c.bounds;
        c.full = r.left <= b.left && r.top <= b.top && r.right >= b.right && r.bottom >= b.bottom &&
                 !(IsZoomed(h) && (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
        return FALSE;
      },
      reinterpret_cast<LPARAM>(&c));
  return c.full;
}
