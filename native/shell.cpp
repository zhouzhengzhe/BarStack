#include "platform.h"
#include <UIAutomation.h>
#include <commdlg.h>
#include <appmodel.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <filesystem>
#include <mutex>
#include <thread>
#include <map>
namespace fs = std::filesystem;

Str executable() {
  wchar_t p[32768]{};
  GetModuleFileNameW(nullptr, p, 32768);
  return p;
}
static Str group_appid(const Str &id) {
  static const Str prefix = [] {
    if (!GetEnvironmentVariableW(L"BARSTACK_HOME", nullptr, 0))
      return Str(L"BarStack.Group.");
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t ch : get(L"dir")) {
      hash ^= towlower(ch);
      hash *= 1099511628211ull;
    }
    return L"BarStack.Profile." + std::to_wstring(hash) + L".";
  }();
  return prefix + id;
}
static Str directory() { return get(L"dir") + L"\\Groups"; }
Str shortcut(int group) {
  return directory() + L"\\" + get(L"group-id", group) + L"\\" + get(L"group-name", group) + L".lnk";
}
static bool pinned_match(const fs::path &p, const Str &id) {
  ComPtr<IShellLinkW> l;
  ComPtr<IPersistFile> f;
  ComPtr<IPropertyStore> s;
  PROPVARIANT v{};
  bool match =
      SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) &&
      SUCCEEDED(l.As(&f)) && SUCCEEDED(f->Load(p.c_str(), STGM_READ)) && SUCCEEDED(l.As(&s)) &&
      SUCCEEDED(s->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR && v.pwszVal == id;
  PropVariantClear(&v);
  return match;
}
bool make_link(int group, bool force) {
  Str file = shortcut(group), app = executable(), id = group_appid(get(L"group-id", group));
  fs::path dir = fs::path(file).parent_path();
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec)
    return false;
  Str icon = (dir / (L"icon-" + get(L"version") + L".ico")).wstring();
  if (!force && fs::exists(icon, ec) && fs::exists(file, ec)) {
    ComPtr<IShellLinkW> existing;
    ComPtr<IPersistFile> saved;
    wchar_t target[32768]{};
    if (SUCCEEDED(
            CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&existing))) &&
        SUCCEEDED(existing.As(&saved)) && SUCCEEDED(saved->Load(file.c_str(), STGM_READ)) &&
        SUCCEEDED(existing->GetPath(target, 32768, nullptr, SLGP_RAWPATH)) &&
        _wcsicmp(target, app.c_str()) == 0)
      return true;
  }
  if (!write_icon(icon))
    return false;
  ComPtr<IShellLinkW> l;
  ComPtr<IPropertyStore> s;
  ComPtr<IPersistFile> f;
  PROPVARIANT v{};
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) ||
      FAILED(l.As(&s)) || FAILED(l.As(&f)))
    return false;
  if (FAILED(l->SetPath(app.c_str())) ||
      FAILED(l->SetArguments((L"--toggle " + get(L"group-id", group)).c_str())) ||
      FAILED(l->SetIconLocation(icon.c_str(), 0)))
    return false;
  HRESULT hr = InitPropVariantFromString(id.c_str(), &v);
  if (SUCCEEDED(hr))
    hr = s->SetValue(PKEY_AppUserModel_ID, v);
  PropVariantClear(&v);
  if (FAILED(hr) || FAILED(s->Commit()) || FAILED(f->Save(file.c_str(), TRUE)))
    return false;
  SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, file.c_str(), nullptr);
  PWSTR roaming = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
    auto pinned = fs::path(roaming) / L"Microsoft/Internet Explorer/Quick Launch/User Pinned/TaskBar";
    CoTaskMemFree(roaming);
    for (auto &entry : fs::directory_iterator(pinned, ec))
      if (entry.path().extension() == L".lnk" && pinned_match(entry.path(), id)) {
        if (FAILED(f->Save(entry.path().c_str(), FALSE)))
          return false;
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, entry.path().c_str(), nullptr);
      }
  }
  for (auto &e : fs::directory_iterator(dir, ec)) {
    Str stem = e.path().stem().wstring();
    if (stem.size() > 5 && stem.rfind(L"icon-", 0) == 0 &&
        stem.find_first_not_of(L"0123456789", 5) == Str::npos && e.path().extension() == L".ico" &&
        e.path() != icon && e.path() != get(L"glyph"))
      fs::remove(e.path(), ec);
  }
  return true;
}
void reveal(const Str &path) {
  auto p = ILCreateFromPathW(path.c_str());
  if (p) {
    SHOpenFolderAndSelectItems(p, 0, nullptr, 0);
    ILFree(p);
  }
}
Str pick_file(bool icon) {
  wchar_t p[32768]{};
  OPENFILENAMEW o{sizeof(o)};
  o.hwndOwner = ui.hwnd;
  o.lpstrFilter = icon ? L"图标 (*.png;*.ico;*.svg)\0*.png;*.ico;*.svg\0" : L"应用程序\0*.exe;*.lnk\0";
  o.lpstrFile = p;
  o.nMaxFile = 32768;
  o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_NODEREFERENCELINKS;
  return GetOpenFileNameW(&o) ? p : L"";
}
extern "C" bool bs_shell_exists(const wchar_t *path) {
  ComPtr<IShellItem> item;
  return SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item)));
}
HBITMAP shell_image(const Str &target, int size) {
  ComPtr<IShellItemImageFactory> f;
  HBITMAP bmp = nullptr;
  Str normalized = target;
  std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
  if (!target.empty() &&
      SUCCEEDED(SHCreateItemFromParsingName(normalized.c_str(), nullptr, IID_PPV_ARGS(&f))))
    f->GetImage({size, size}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp);
  return bmp;
}
static Str resolved(const Str &target) {
  if (_wcsicmp(PathFindExtensionW(target.c_str()), L".lnk") != 0)
    return target;
  ComPtr<IShellLinkW> l;
  ComPtr<IPersistFile> f;
  wchar_t p[32768]{};
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) &&
      SUCCEEDED(l.As(&f)) && SUCCEEDED(f->Load(target.c_str(), STGM_READ)) &&
      SUCCEEDED(l->GetPath(p, 32768, nullptr, SLGP_RAWPATH)) && *p)
    return p;
  return target;
}
struct Scan {
  std::vector<Str> keys;
  std::vector<std::vector<WindowInfo>> rows;
  std::map<DWORD, Str> paths;
};
std::vector<std::vector<WindowInfo>> scan_windows() {
  Scan s;
  int n = num(L"count");
  s.rows.resize(n);
  for (int i = 0; i < n; i++)
    s.keys.push_back(resolved(get(L"target", i)));
  EnumWindows(
      [](HWND h, LPARAM param) -> BOOL {
        auto &s = *reinterpret_cast<Scan *>(param);
        if (!IsWindowVisible(h) || h == ui.hwnd || GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
          return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked)
          return TRUE;
        wchar_t title[1024]{};
        if (!GetWindowTextW(h, title, 1024))
          return TRUE;
        DWORD pid;
        GetWindowThreadProcessId(h, &pid);
        if (!s.paths.count(pid)) {
          wchar_t p[32768]{};
          DWORD length = 32768;
          HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
          if (process) {
            QueryFullProcessImageNameW(process, 0, p, &length);
            CloseHandle(process);
          }
          s.paths[pid] = p;
        }
        Str aumid;
        ComPtr<IPropertyStore> store;
        PROPVARIANT v{};
        if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&store))) &&
            SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v)) && v.vt == VT_LPWSTR)
          aumid = Str(L"shell:AppsFolder\\") + v.pwszVal;
        PropVariantClear(&v);
        if (aumid.empty()) {
          HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
          if (process) {
            wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1]{};
            UINT32 len = ARRAYSIZE(id);
            if (GetApplicationUserModelId(process, &len, id) == ERROR_SUCCESS)
              aumid = Str(L"shell:AppsFolder\\") + id;
            CloseHandle(process);
          }
        }
        for (size_t i = 0; i < s.keys.size(); ++i)
          if (!s.keys[i].empty() && (!_wcsicmp(s.keys[i].c_str(), s.paths[pid].c_str()) ||
                                     !_wcsicmp(s.keys[i].c_str(), aumid.c_str())))
            s.rows[i].push_back({h, title});
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&s));
  return s.rows;
}
bool activate(int index, int mode, HWND selected) {
  auto target = get(L"target", index);
  if (target.empty())
    return false;
  if (!selected && mode == 0 && ui.windows.empty())
    ui.windows = scan_windows();
  if (!selected && mode == 0 && index < (int)ui.windows.size() && !ui.windows[index].empty()) {
    auto &v = ui.windows[index];
    static Str last;
    static std::vector<HWND> cycle;
    static size_t pos = 0;
    bool same =
        last == target && cycle.size() == v.size() && std::all_of(v.begin(), v.end(), [&](auto &w) {
          return std::find(cycle.begin(), cycle.end(), w.hwnd) != cycle.end();
        });
    if (!same || cycle.empty()) {
      cycle.clear();
      for (auto &w : v)
        cycle.push_back(w.hwnd);
      pos = 0;
      last = target;
    } else
      pos = (pos + 1) % cycle.size();
    selected = cycle[pos];
  }
  if (selected) {
    if (IsIconic(selected))
      ShowWindowAsync(selected, SW_RESTORE);
    if (SetForegroundWindow(selected) || GetForegroundWindow() == selected)
      return true;
    SwitchToThisWindow(selected, TRUE);
    return GetForegroundWindow() == selected;
  }
  auto args = get(L"args", index), cwd = get(L"cwd", index);
  return reinterpret_cast<INT_PTR>(ShellExecuteW(
             ui.hwnd, mode == 2 || get(L"admin", index) == L"1" ? L"runas" : L"open", target.c_str(),
             args.c_str(), cwd.empty() ? nullptr : cwd.c_str(), SW_SHOWNORMAL)) > 32;
}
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
static std::mutex watchLock;
static std::vector<RECT> bars;
void refresh_taskbars() {
  std::vector<RECT> found;
  for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
    HWND bar = nullptr;
    while ((bar = FindWindowExW(nullptr, bar, cls, nullptr))) {
      RECT r{};
      if (GetWindowRect(bar, &r))
        found.push_back(r);
    }
  }
  std::lock_guard<std::mutex> guard(watchLock);
  bars = std::move(found);
}
static std::vector<std::pair<Str, Str>> identities;
void watch(HWND h) {
  refresh_taskbars();
  std::vector<std::pair<Str, Str>> groups;
  for (int i = 0; i < num(L"groups"); i++)
    groups.push_back({get(L"group-id", i), get(L"group-name", i)});
  {
    std::lock_guard<std::mutex> guard(watchLock);
    identities = groups;
  }
  static bool started = false;
  if (started)
    return;
  started = true;
  std::thread([h] {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IUIAutomation> uia;
    POINT last{LONG_MIN, 0};
    ULONGLONG since = 0;
    bool sent = false;
    while (IsWindow(h)) {
      Sleep(60);
      POINT p{};
      GetCursorPos(&p);
      bool inside = false;
      {
        std::lock_guard<std::mutex> guard(watchLock);
        inside = std::any_of(bars.begin(), bars.end(), [p](const RECT &r) { return PtInRect(&r, p); });
      }
      if (!inside) {
        sent = false;
        last.x = LONG_MIN;
        continue;
      }
      if (last.x != p.x || last.y != p.y) {
        last = p;
        since = GetTickCount64();
        sent = false;
      }
      extern int hover_delay(bool);
      if (sent ||
          GetTickCount64() - since < (UINT)hover_delay((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0))
        continue;
      sent = true;
      HWND root = GetAncestor(WindowFromPoint(p), GA_ROOT);
      wchar_t cls[80]{};
      GetClassNameW(root, cls, 80);
      if (wcscmp(cls, L"Shell_TrayWnd") && wcscmp(cls, L"Shell_SecondaryTrayWnd"))
        continue;
      if (!uia && FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&uia))))
        continue;
      ComPtr<IUIAutomationElement> e;
      ComPtr<IUIAutomationTreeWalker> walker;
      uia->get_ControlViewWalker(&walker);
      if (FAILED(uia->ElementFromPoint(p, &e)))
        continue;
      for (int k = 0; e && k < 5; k++) {
        BSTR name = nullptr, id = nullptr;
        e->get_CurrentName(&name);
        e->get_CurrentAutomationId(&id);
        Str n = name ? name : L"", a = id ? id : L"";
        SysFreeString(name);
        SysFreeString(id);
        Str match;
        {
          std::lock_guard<std::mutex> guard(watchLock);
          for (auto &g : identities)
            if (a == group_appid(g.first) || a == L"Appid: " + group_appid(g.first) || n == g.second) {
              match = g.first;
              break;
            }
        }
        if (!match.empty()) {
          auto hit = std::make_unique<Hit>();
          hit->id = match;
          hit->point = p;
          if (SUCCEEDED(e->get_CurrentBoundingRectangle(&hit->rect)) &&
              PostMessageW(h, WM_HIT, 0, (LPARAM)hit.get()))
            hit.release();
          break;
        }
        ComPtr<IUIAutomationElement> parent;
        if (!walker || FAILED(walker->GetParentElement(e.Get(), &parent)))
          break;
        e = parent;
      }
    }
    uia.Reset();
    CoUninitialize();
  }).detach();
}
