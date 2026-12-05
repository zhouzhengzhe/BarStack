#include "platform.h"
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
    FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    accepted = SUCCEEDED(d->QueryGetData(&f));
    return DragOver(keys, p, effect);
  }
  HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL p, DWORD *e) override {
    *e = accepted ? (*e & DROPEFFECT_COPY) : 0;
    if (accepted)
      drag_position({p.x, p.y}, true);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DragLeave() override {
    accepted = false;
    ui.over = -1;
    InvalidateRect(ui.hwnd, nullptr, FALSE);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Drop(IDataObject *d, DWORD, POINTL p, DWORD *e) override {
    FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m{};
    bool canCopy = (*e & DROPEFFECT_COPY) != 0;
    *e = DROPEFFECT_NONE;
    if (accepted && canCopy && SUCCEEDED(d->GetData(&f, &m))) {
      auto drop = (HDROP)m.hGlobal;
      std::vector<Str> files;
      for (UINT i = 0; i < DragQueryFileW(drop, 0xffffffff, nullptr, 0); ++i) {
        UINT n = DragQueryFileW(drop, i, nullptr, 0);
        std::vector<wchar_t> path(n + 1);
        DragQueryFileW(drop, i, path.data(), n + 1);
        files.emplace_back(path.data());
      }
      ReleaseStgMedium(&m);
      if (add_files(files, {p.x, p.y}))
        *e = DROPEFFECT_COPY;
    }
    return DragLeave();
  }
};
HRESULT register_drop(HWND h) {
  auto *d = new DropTarget;
  auto hr = RegisterDragDrop(h, d);
  d->Release();
  return hr;
}
