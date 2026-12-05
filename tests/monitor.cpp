// Link with native/monitor.cpp. Run on an interactive Windows desktop.
#include "../native/platform.h"
#include <cstdio>

State ui;
int main() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  std::vector<HMONITOR> monitors;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR mon, HDC, LPRECT, LPARAM data) -> BOOL {
        reinterpret_cast<std::vector<HMONITOR> *>(data)->push_back(mon);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&monitors));
  for (HMONITOR monitor : monitors) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    RECT r = info.rcMonitor;
    HWND probe = CreateWindowExW(
        WS_EX_TOPMOST, L"STATIC", L"BarStack fullscreen test", WS_POPUP, r.left,
        r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!probe)
      return 1;
    ShowWindow(probe, SW_SHOWNOACTIVATE);
    DwmFlush();
    bool covered = fullscreen(monitor);
    for (auto other : monitors)
      if (other != monitor && fullscreen(other)) {
        DestroyWindow(probe);
        return 2;
      }
    SetWindowPos(probe, HWND_TOPMOST, r.left + 100, r.top + 100, 160, 100,
                 SWP_NOACTIVATE);
    DwmFlush();
    bool restored = !fullscreen(monitor);
    DestroyWindow(probe);
    if (!covered || !restored)
      return 3;
  }
  std::printf(
      "PASS  fullscreen and ordinary windows on %zu active monitor(s)\n",
      monitors.size());
  return monitors.empty() ? 4 : 0;
}
