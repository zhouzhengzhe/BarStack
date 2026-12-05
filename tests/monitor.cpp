// Link with native/monitor.cpp. Run on an interactive Windows desktop.
#include "../native/platform.h"
#include <cstdio>
#include <d3d11.h>

State ui;
// Use the current desktop mode. A window covering the screen alone does not prove DXGI fullscreen.
static bool check_exclusive(HWND window, HMONITOR monitor, const std::vector<HMONITOR> &monitors) {
  DXGI_SWAP_CHAIN_DESC desc{};
  desc.OutputWindow = window;
  desc.Windowed = TRUE;
  desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 2;
  desc.SampleDesc.Count = 1;
  ComPtr<IDXGISwapChain> chain;
  ComPtr<ID3D11Device> device;
  HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                            nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device,
                                            nullptr, nullptr);
  if (SUCCEEDED(hr))
    hr = chain->SetFullscreenState(TRUE, nullptr);
  if (FAILED(hr)) {
    std::fprintf(stderr, "DXGI fullscreen unavailable (HRESULT 0x%08lx, foreground=%d, remote=%d)\n",
                 hr, GetForegroundWindow() == window, GetSystemMetrics(SM_REMOTESESSION));
    return false;
  }
  ComPtr<IDXGIOutput> output;
  BOOL exclusive = FALSE;
  DXGI_OUTPUT_DESC outputDesc{};
  bool ok = SUCCEEDED(chain->Present(1, 0)) &&
            SUCCEEDED(chain->GetFullscreenState(&exclusive, &output)) && exclusive && output &&
            SUCCEEDED(output->GetDesc(&outputDesc)) && outputDesc.Monitor == monitor &&
            fullscreen(monitor);
  for (auto other : monitors)
    if (other != monitor && fullscreen(other))
      ok = false;
  return SUCCEEDED(chain->SetFullscreenState(FALSE, nullptr)) && ok;
}

int main(int argc, char **argv) {
  bool exclusive = argc == 2 && !strcmp(argv[1], "--exclusive");
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSW wc{};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"BarStack.DisplayTest";
  if (!RegisterClassW(&wc))
    return 1;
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
        WS_EX_TOPMOST, wc.lpszClassName, L"BarStack fullscreen test", WS_POPUP, r.left,
        r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!probe)
      return 1;
    ShowWindow(probe, exclusive ? SW_SHOW : SW_SHOWNOACTIVATE);
    DwmFlush();
    bool covered = fullscreen(monitor);
    if (exclusive && (info.dwFlags & MONITORINFOF_PRIMARY)) {
      SetForegroundWindow(probe);
      // DXGI requires keyboard focus. Allow a click when launched by a background test runner.
      auto deadline = GetTickCount64() + 4000;
      while (GetForegroundWindow() != probe && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
          DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
      }
      covered = check_exclusive(probe, monitor, monitors) && covered;
      if (covered)
        std::puts("PASS  primary DXGI fullscreen state, output identity and BarStack guard");
    }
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
