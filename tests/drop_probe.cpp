// Interactive OLE drag source for tests/desktop.py. Build with the Windows SDK.
#include <cstdlib>
#include <shlobj.h>
#include <thread>
#include <windows.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
class Source final : public IDropSource {
  ULONGLONG start = GetTickCount64();
  HWND target;
  POINT destination;

public:
  Source(HWND window, POINT point) : target(window), destination(point) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = (id == IID_IDropSource || id == IID_IUnknown) ? this : nullptr;
    return *out ? S_OK : E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
    return DRAGDROP_S_USEDEFAULTCURSORS;
  }
  HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL cancel, DWORD) override {
    if (cancel)
      return DRAGDROP_S_CANCEL;
    if (GetTickCount64() - start < 350)
      return S_OK;
    POINT p{};
    GetCursorPos(&p);
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) != target ||
        abs(p.x - destination.x) > 2 || abs(p.y - destination.y) > 2)
      return DRAGDROP_S_CANCEL;
    return DRAGDROP_S_DROP;
  }
};
int wmain(int argc, wchar_t **argv) {
  bool reject = argc == 6 && !wcscmp(argv[5], L"--expect-none");
  if ((argc != 5 && !reject) || FAILED(OleInitialize(nullptr)))
    return 1;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  ComPtr<IShellItem> item;
  ComPtr<IDataObject> data;
  POINT dest{_wtoi(argv[2]), _wtoi(argv[3])};
  Source source(reinterpret_cast<HWND>(_wcstoui64(argv[4], nullptr, 10)), dest);
  if (FAILED(
          SHCreateItemFromParsingName(argv[1], nullptr, IID_PPV_ARGS(&item))) ||
      FAILED(
          item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))))
    return 2;
  SetCursorPos(dest.x, dest.y);
  // Drive only OLE's source capture window until the stationary drop is
  // accepted.
  DWORD owner = GetCurrentThreadId();
  std::thread release([owner, dest] {
    for (int i = 0; i < 18; i++) {
      Sleep(40);
      GUITHREADINFO info{sizeof(info)};
      if (!GetGUIThreadInfo(owner, &info) || !info.hwndCapture)
        continue;
      SetCursorPos(dest.x + (i % 2), dest.y);
      POINT client = dest;
      ScreenToClient(info.hwndCapture, &client);
      PostMessageW(info.hwndCapture, WM_MOUSEMOVE, MK_LBUTTON,
                   MAKELPARAM(client.x, client.y));
      if (i >= 10) {
        PostMessageW(info.hwndCapture, WM_LBUTTONUP, 0,
                     MAKELPARAM(client.x, client.y));
        break;
      }
    }
  });
  DWORD effect = 0;
  HRESULT hr = DoDragDrop(data.Get(), &source, DROPEFFECT_COPY, &effect);
  release.join();
  return hr == DRAGDROP_S_DROP && effect == (reject ? DROPEFFECT_NONE : DROPEFFECT_COPY) ? 0 : 3;
}
