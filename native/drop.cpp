#include "platform.h"
extern "C" bool bs_supported_item(const wchar_t *path);
static std::vector<Str> supported_files(IDataObject *data) {
  std::vector<Str> files;
  FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM medium{};
  if (FAILED(data->GetData(&format, &medium)))
    return files;
  auto drop = (HDROP)medium.hGlobal;
  const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
  for (UINT i = 0; i < count; ++i) {
    UINT n = DragQueryFileW(drop, i, nullptr, 0);
    std::vector<wchar_t> path(n + 1);
    if (DragQueryFileW(drop, i, path.data(), n + 1) && bs_supported_item(path.data()))
      files.emplace_back(path.data());
  }
  ReleaseStgMedium(&medium);
  return files;
}
class DropTarget : public IDropTarget {
  LONG refs = 1;
  bool accepted = false;

public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **p) override {
    if (id == IID_IUnknown || id == IID_IDropTarget) {
      *p = this;
      AddRef();
      return S_OK;
    }
    *p = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = InterlockedDecrement(&refs);
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE DragEnter(IDataObject *d, DWORD keys, POINTL p, DWORD *effect) override {
    accepted = !supported_files(d).empty();
    return DragOver(keys, p, effect);
  }
  HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL p, DWORD *e) override {
    *e = accepted ? (*e & DROPEFFECT_COPY) : 0;
    if (*e)
      drag_position({p.x, p.y}, true);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DragLeave() override {
    accepted = false;
    // An internal OLE drag finishes its pending merge after DragLeave returns.
    if (!ui.dragging)
      ui.over = -1;
    InvalidateRect(ui.hwnd, nullptr, FALSE);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Drop(IDataObject *d, DWORD, POINTL p, DWORD *e) override {
    bool canCopy = (*e & DROPEFFECT_COPY) != 0;
    *e = DROPEFFECT_NONE;
    if (accepted && canCopy && add_files(supported_files(d), {p.x, p.y}))
      *e = DROPEFFECT_COPY;
    return DragLeave();
  }
};
HRESULT register_drop(HWND h) {
  auto *d = new DropTarget;
  auto hr = RegisterDragDrop(h, d);
  d->Release();
  return hr;
}
