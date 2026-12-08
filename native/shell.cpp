#include "platform.h"
#include <commdlg.h>
#include <appmodel.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <filesystem>
#include <map>
namespace fs = std::filesystem;

Str executable() {
  wchar_t p[32768]{};
  GetModuleFileNameW(nullptr, p, 32768);
  return p;
}
static Str identity_hash(const Str &value) {
  uint64_t hash = 14695981039346656037ull;
  for (wchar_t ch : value) {
    hash ^= towlower(ch);
    hash *= 1099511628211ull;
  }
  return std::to_wstring(hash);
}
Str group_appid(const Str &id) {
  static const Str prefix = GetEnvironmentVariableW(L"BARSTACK_HOME", nullptr, 0)
                                ? L"BarStack.Profile." + identity_hash(get(L"dir")) + L"."
                                : Str(L"BarStack.Group.");
  return prefix + id;
}
Str shortcut_directory() {
  if (GetEnvironmentVariableW(L"BARSTACK_HOME", nullptr, 0))
    return get(L"dir") + L"\\Programs\\BarStack";
  PWSTR programs = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, KF_FLAG_CREATE, nullptr, &programs)))
    return {};
  Str result = Str(programs) + L"\\BarStack";
  CoTaskMemFree(programs);
  return result;
}
Str shortcut(int group) { return shortcut_directory() + L"\\" + get(L"group-name", group) + L".lnk"; }
static fs::path icon_directory(int group) {
  return fs::path(get(L"dir")) / L"Groups" / get(L"group-id", group);
}
Str group_icon(int group) {
  return (icon_directory(group) / (L"icon-" + get(L"version") + L".ico")).wstring();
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
static constexpr wchar_t appsPrefix[] = L"shell:AppsFolder\\";
Str pin_identity(const Str &path) {
  if (path.rfind(appsPrefix, 0) == 0)
    return path.substr(wcslen(appsPrefix));
  ComPtr<IShellItem2> item;
  PWSTR value = nullptr;
  Str id;
  if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
      SUCCEEDED(item->GetString(PKEY_AppUserModel_ID, &value)) && value)
    id = value;
  CoTaskMemFree(value);
  return id;
}
struct LaunchCommand {
  Str exe, args, cwd;
  bool admin = false;
};
static LaunchCommand launch_command(const fs::path &path) {
  if (!_wcsicmp(path.extension().c_str(), L".exe"))
    return {path.wstring(), {}};
  ComPtr<IShellLinkW> link;
  ComPtr<IPersistFile> file;
  wchar_t exe[32768]{}, args[32768]{}, cwd[32768]{};
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
      FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
      FAILED(link->GetPath(exe, ARRAYSIZE(exe), nullptr, SLGP_RAWPATH)) ||
      FAILED(link->GetArguments(args, ARRAYSIZE(args))))
    return {};
  if (FAILED(link->GetWorkingDirectory(cwd, ARRAYSIZE(cwd))))
    return {};
  ComPtr<IShellLinkDataList> data;
  DWORD flags = 0;
  if (FAILED(link.As(&data)) || FAILED(data->GetFlags(&flags)))
    return {};
  return {exe, args, cwd, (flags & SLDF_RUNAS_USER) != 0};
}
static fs::path find_pin(const Str &id, bool &ambiguous) {
  PWSTR folder = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_UserPinned, 0, nullptr, &folder)))
    return {};
  fs::path pins = fs::path(folder) / L"TaskBar";
  CoTaskMemFree(folder);
  std::error_code ec;
  fs::path match;
  for (fs::directory_iterator it(pins, ec), end; !ec && it != end; it.increment(ec)) {
    auto path = it->path();
    if (_wcsicmp(path.extension().c_str(), L".lnk"))
      continue;
    Str stored = pin_identity(path.wstring());
    bool matches = !_wcsicmp(stored.c_str(), id.c_str()) || pinned_match(path, id);
    if (!matches && stored.empty() && fs::path(id).is_absolute()) {
      auto command = launch_command(path);
      matches = command.args.empty() && !_wcsicmp(command.exe.c_str(), id.c_str());
    }
    if (matches) {
      if (!match.empty()) {
        ambiguous = true;
        return {};
      }
      match = path;
    }
  }
  return match;
}
// Look up the canonical verb on this precise Shell item. Never invoke a default menu action.
static bool unpin_verb(const Str &path, bool invoke) {
  ComPtr<IShellItem> item;
  ComPtr<IContextMenu> context;
  if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
      FAILED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&context))))
    return false;
  HMENU menu = CreatePopupMenu();
  if (!menu)
    return false;
  HRESULT entries = context->QueryContextMenu(menu, 0, 1, 0x7fff, CMF_NORMAL);
  bool ok = false;
  // A handler can reserve IDs for both pin and unpin while displaying neither.
  // Only a command actually offered in the user's menu describes its current state.
  for (int pos = 0; SUCCEEDED(entries) && pos < GetMenuItemCount(menu); ++pos) {
    MENUITEMINFOW info{sizeof(info)};
    info.fMask = MIIM_ID | MIIM_STATE | MIIM_FTYPE;
    if (!GetMenuItemInfoW(menu, pos, TRUE, &info) || info.wID < 1 || info.wID > HRESULT_CODE(entries) ||
        (info.fType & MFT_SEPARATOR) || (info.fState & (MFS_DISABLED | MFS_GRAYED)))
      continue;
    UINT offset = info.wID - 1;
    wchar_t verb[128]{};
    if (FAILED(context->GetCommandString(offset, GCS_VERBW, nullptr, reinterpret_cast<char *>(verb),
                                         ARRAYSIZE(verb))) || _wcsicmp(verb, L"taskbarunpin"))
      continue;
    CMINVOKECOMMANDINFO cmd{sizeof(cmd)};
    cmd.hwnd = ui.hwnd;
    cmd.lpVerb = MAKEINTRESOURCEA(offset);
    cmd.nShow = SW_SHOWNORMAL;
    ok = !invoke || SUCCEEDED(context->InvokeCommand(&cmd));
    break;
  }
  DestroyMenu(menu);
  return ok;
}
bool unpin_app(const Str &pin, const Str &id, bool &stillPinned) {
  const bool file = fs::path(pin).is_absolute();
  if (file) {
    bool ambiguous = false;
    if (find_pin(id, ambiguous) != fs::path(pin))
      return false;
  }
  if (!unpin_verb(pin, true)) {
    stillPinned = unpin_verb(pin, false);
    return false;
  }
  for (int i = 0; i < 8; ++i) {
    if (file ? (GetFileAttributesW(pin.c_str()) == INVALID_FILE_ATTRIBUTES &&
                GetLastError() == ERROR_FILE_NOT_FOUND) : !unpin_verb(pin, false))
      return true;
    Sleep(40);
  }
  stillPinned = unpin_verb(pin, false);
  return false;
}
bool pinned_launcher(const Str &id, const Str &path) {
  if (id.empty())
    return false;
  bool ambiguous = false;
  auto pin = find_pin(id, ambiguous);
  if (ambiguous)
    return false;
  auto targetId = pin_identity(path);
  if (!targetId.empty() && _wcsicmp(id.c_str(), targetId.c_str()))
    return false;
  if (path.rfind(appsPrefix, 0) == 0)
    return !pin.empty() || unpin_verb(path, false);
  if (pin.empty())
    return false;
  auto actual = launch_command(pin), expected = launch_command(path);
  return !expected.exe.empty() && !_wcsicmp(actual.exe.c_str(), expected.exe.c_str()) &&
         actual.args == expected.args && actual.admin == expected.admin &&
         (expected.cwd.empty() || !_wcsicmp(actual.cwd.c_str(), expected.cwd.c_str()));
}
Str taskbar_source(const Str &id, Str &pin) {
  bool ambiguous = false;
  auto path = find_pin(id, ambiguous);
  if (ambiguous)
    return {};
  if (path.empty()) {
    Str app = Str(appsPrefix) + id;
    if (unpin_verb(app, false))
      pin = app;
    if (fs::path(id).is_absolute())
      return id;
    ComPtr<IShellItem> entry;
    if (FAILED(SHCreateItemFromParsingName(app.c_str(), nullptr, IID_PPV_ARGS(&entry)))) {
      // An unpackaged app can have a Start-menu shortcut before AppsFolder indexes its ID.
      for (auto folder : {FOLDERID_Programs, FOLDERID_CommonPrograms}) {
        PWSTR programs = nullptr;
        if (FAILED(SHGetKnownFolderPath(folder, 0, nullptr, &programs)))
          continue;
        fs::path root(programs);
        CoTaskMemFree(programs);
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
          auto candidate = it->path();
          if (!_wcsicmp(candidate.extension().c_str(), L".lnk") && pinned_match(candidate, id))
            return candidate.wstring();
        }
      }
    }
    return id;
  }
  auto dir = fs::path(get(L"dir")) / L"TaskbarLinks" / identity_hash(id);
  std::error_code ec;
  fs::create_directories(dir, ec);
  auto saved = dir / path.filename();
  auto staged = saved.wstring() + L".tmp";
  if (ec || !CopyFileW(path.c_str(), staged.c_str(), FALSE))
    return {};
  if (!MoveFileExW(staged.c_str(), saved.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(staged.c_str());
    return {};
  }
  pin = path.wstring();
  return saved.wstring();
}
int existing_taskbar_item(const Str &launcher, const Str &id) {
  const auto isAppId = [&](const Str &path) {
    return !_wcsicmp(path.c_str(), id.c_str()) ||
           !_wcsicmp(path.c_str(), (Str(appsPrefix) + id).c_str());
  };
  for (int i = 0, count = num(L"count"); i < count; ++i) {
    if (get(L"kind", i) == L"subgroup" || !get(L"args", i).empty() ||
        !get(L"cwd", i).empty() || get(L"admin", i) == L"1")
      continue;
    const Str target = get(L"target", i);
    if (!_wcsicmp(target.c_str(), launcher.c_str()) || (isAppId(target) && isAppId(launcher)))
      return i;
    // Explorer can expose the same default launcher as an AppsFolder ID or a pinned link.
    if (isAppId(target) == isAppId(launcher))
      continue;
    const Str &link = isAppId(target) ? launcher : target;
    if (_wcsicmp(pin_identity(link).c_str(), id.c_str()))
      continue;
    const auto command = launch_command(link);
    if (!command.exe.empty() && command.args.empty() && !command.admin &&
        (command.cwd.empty() || !_wcsicmp(command.cwd.c_str(), fs::path(command.exe).parent_path().c_str())))
      return i;
  }
  return -1;
}
bool make_link(int group, bool force) {
  Str file = shortcut(group), app = executable(), id = group_appid(get(L"group-id", group));
  fs::path dir = icon_directory(group);
  std::error_code ec;
  auto links = shortcut_directory();
  if (links.empty())
    return false;
  fs::create_directories(links, ec);
  if (ec)
    return false;
  fs::create_directories(dir, ec);
  if (ec)
    return false;
  Str icon = group_icon(group);
  if (!force && fs::exists(icon, ec) && fs::exists(file, ec)) {
    ComPtr<IShellLinkW> existing;
    ComPtr<IPersistFile> saved;
    wchar_t target[32768]{}, linkedIcon[32768]{};
    int frame = 0;
    if (SUCCEEDED(
            CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&existing))) &&
        SUCCEEDED(existing.As(&saved)) && SUCCEEDED(saved->Load(file.c_str(), STGM_READ)) &&
        SUCCEEDED(existing->GetPath(target, 32768, nullptr, SLGP_RAWPATH)) &&
        _wcsicmp(target, app.c_str()) == 0 &&
        SUCCEEDED(existing->GetIconLocation(linkedIcon, 32768, &frame)) &&
        _wcsicmp(linkedIcon, icon.c_str()) == 0)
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
  if (FAILED(hr) || FAILED(s->Commit()))
    return false;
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
  const bool replacing = fs::exists(file, ec);
  Str staged = file + L".tmp.lnk";
  if (FAILED(f->Save(staged.c_str(), FALSE)) ||
      !MoveFileExW(staged.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return false;
  SHChangeNotify(replacing ? SHCNE_UPDATEITEM : SHCNE_CREATE, SHCNF_PATHW, file.c_str(), nullptr);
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
extern "C" const wchar_t *bs_app_name(const wchar_t *id) {
  static thread_local Str name;
  name.clear();
  ComPtr<IShellItem> item;
  PWSTR display = nullptr;
  Str path = Str(L"shell:AppsFolder\\") + id;
  if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
      SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display)) && display)
    name = display;
  CoTaskMemFree(display);
  return name.c_str();
}
struct AppEntry {
  std::unique_ptr<ITEMIDLIST, decltype(&CoTaskMemFree)> pidl{nullptr, CoTaskMemFree};
  Str executablePath;
  ULONGLONG loaded = 0;
};
static std::map<Str, AppEntry> appEntries;
static const AppEntry *app_entry(const Str &target, IShellItem2 *known = nullptr) {
  if (target.compare(0, 17, L"shell:AppsFolder\\") != 0)
    return nullptr;
  auto it = appEntries.find(target);
  auto now = GetTickCount64();
  if (it != appEntries.end() && now - it->second.loaded < 60000)
    return &it->second;
  ComPtr<IShellItem2> item = known;
  if (!item && FAILED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&item))))
    return nullptr;
  AppEntry entry;
  PIDLIST_ABSOLUTE id = nullptr;
  if (FAILED(SHGetIDListFromObject(item.Get(), &id)))
    return nullptr;
  entry.pidl.reset(id);
  entry.loaded = now;
  PWSTR path = nullptr;
  if (SUCCEEDED(item->GetString(PKEY_Link_TargetParsingPath, &path)) && path &&
      !_wcsicmp(PathFindExtensionW(path), L".exe")) {
    // A shortcut with arguments may identify a specific browser app or profile.
    PWSTR args = nullptr;
    item->GetString(PKEY_Link_Arguments, &args);
    if (!args || !*args)
      entry.executablePath = path;
    CoTaskMemFree(args);
  }
  CoTaskMemFree(path);
  if (appEntries.size() >= 64)
    appEntries.clear();
  return &appEntries.insert_or_assign(target, std::move(entry)).first->second;
}
HBITMAP shell_image(const Str &target, int size) {
  ComPtr<IShellItem2> item;
  ComPtr<IShellItemImageFactory> f;
  HBITMAP bmp = nullptr;
  Str normalized = target;
  std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
  if (!target.empty() &&
      SUCCEEDED(SHCreateItemFromParsingName(normalized.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
      SUCCEEDED(item.As(&f))) {
    app_entry(normalized, item.Get());
    f->GetImage({size, size}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp);
  }
  return bmp;
}
Str icon_backup_path(const Str &target) {
  return (fs::path(get(L"dir")) / L"IconCache" / (identity_hash(target) + L".png")).wstring();
}
static HICON extract_resource(const Str &file, int index, int size) {
  if (file.empty())
    return nullptr;
  DWORD length = ExpandEnvironmentStringsW(file.c_str(), nullptr, 0);
  if (!length || length > 32768)
    return nullptr;
  Str path(length, L'\0');
  if (!ExpandEnvironmentStringsW(file.c_str(), path.data(), length))
    return nullptr;
  HICON icon = nullptr;
  if (SHDefExtractIconW(path.c_str(), index, 0, &icon, nullptr, MAKELONG(size, 0)) != S_OK) {
    if (icon)
      DestroyIcon(icon);
    return nullptr;
  }
  return icon;
}
HICON resource_icon(const Str &target, int size, bool &desktop) {
  auto ext = PathFindExtensionW(target.c_str());
  desktop = !_wcsicmp(ext, L".exe") || !_wcsicmp(ext, L".lnk");
  if (!_wcsicmp(ext, L".lnk")) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(target.c_str(), STGM_READ)))
      return nullptr;
    wchar_t path[32768]{};
    int index = 0;
    if (SUCCEEDED(link->GetIconLocation(path, ARRAYSIZE(path), &index)) && *path)
      return extract_resource(path, index, size);
    if (SUCCEEDED(link->GetPath(path, ARRAYSIZE(path), nullptr, SLGP_RAWPATH)) && *path &&
        !_wcsicmp(PathFindExtensionW(path), L".exe"))
      return extract_resource(path, 0, size);
    desktop = false; // Namespace and folder shortcuts use their Shell icon provider.
  } else if (desktop) {
    return extract_resource(target, 0, size);
  } else if (auto app = app_entry(target); app && !app->executablePath.empty()) {
    desktop = true;
    return extract_resource(app->executablePath, 0, size);
  }
  return nullptr;
}
static Str resolved(const Str &target) {
  if (_wcsicmp(PathFindExtensionW(target.c_str()), L".lnk") != 0)
    return target;
  ComPtr<IShellLinkW> l;
  ComPtr<IPersistFile> f;
  wchar_t p[32768]{};
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) ||
      FAILED(l.As(&f)) || FAILED(f->Load(target.c_str(), STGM_READ)))
    return target;
  if (SUCCEEDED(l->GetPath(p, 32768, nullptr, SLGP_RAWPATH)) && *p)
    return p;
  ComPtr<IPropertyStore> store;
  PROPVARIANT value{};
  Str key = target;
  if (SUCCEEDED(l.As(&store)) && SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) &&
      value.vt == VT_LPWSTR && value.pwszVal)
    key = Str(L"shell:AppsFolder\\") + value.pwszVal;
  PropVariantClear(&value);
  return key;
}
struct Scan {
  std::vector<Str> keys;
  std::vector<Str> desktopPaths;
  std::vector<std::vector<WindowInfo>> rows;
  std::map<DWORD, Str> paths;
  ComPtr<IVirtualDesktopManager> desktops;
};
// QueryFullProcessImageName returns the real executable even when a shortcut goes through a junction.
static Str window_key(Str path) {
  if (_wcsicmp(PathFindExtensionW(path.c_str()), L".exe") || PathIsRelativeW(path.c_str()))
    return path;
  static std::map<Str, std::pair<ULONGLONG, Str>> paths;
  const auto now = GetTickCount64();
  const auto found = paths.find(path);
  if (found != paths.end() && now - found->second.first < 60000)
    return found->second.second;
  std::error_code error;
  Str actual = fs::canonical(path, error).wstring();
  if (error)
    actual = path;
  else if (actual.rfind(L"\\\\?\\UNC\\", 0) == 0)
    actual = L"\\\\" + actual.substr(8);
  else if (actual.rfind(L"\\\\?\\", 0) == 0)
    actual.erase(0, 4);
  if (paths.size() >= 128)
    paths.clear();
  paths.insert_or_assign(path, std::make_pair(now, actual));
  return actual;
}
std::vector<std::vector<WindowInfo>> scan_windows() {
  Scan s;
  int n = num(L"count");
  s.rows.resize(n);
  for (int i = 0; i < n; i++) {
    auto key = resolved(get(L"target", i));
    auto app = app_entry(key);
    s.desktopPaths.push_back(app ? window_key(app->executablePath) : Str{});
    s.keys.push_back(window_key(std::move(key)));
  }
  EnumWindows(
      [](HWND h, LPARAM param) -> BOOL {
        auto &s = *reinterpret_cast<Scan *>(param);
        if (!IsWindowVisible(h) || h == ui.hwnd || GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
          return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) {
          if (!IsIconic(h))
            return TRUE;
          if (!s.desktops)
            CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(&s.desktops));
          BOOL current = FALSE;
          if (!s.desktops || FAILED(s.desktops->IsWindowOnCurrentVirtualDesktop(h, &current)) ||
              !current)
            return TRUE;
        }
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
                                     !_wcsicmp(s.keys[i].c_str(), aumid.c_str()) ||
                                     (aumid.empty() && !s.desktopPaths[i].empty() &&
                                      !_wcsicmp(s.desktopPaths[i].c_str(), s.paths[pid].c_str()))))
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
    if (!SetForegroundWindow(selected) && GetForegroundWindow() != selected) {
      SwitchToThisWindow(selected, TRUE);
      if (GetForegroundWindow() != selected) {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
      }
    }
    hide();
    return true;
  }
  auto args = get(L"args", index), cwd = get(L"cwd", index);
  const bool elevate = mode == 2 || get(L"admin", index) == L"1";
  // Commit the click on screen before Windows resolves the verb and starts the target.
  hide();
  SHELLEXECUTEINFOW exec{sizeof(exec)};
  exec.hwnd = ui.hwnd;
  exec.lpVerb = elevate ? L"runas" : L"open";
  exec.lpFile = target.c_str();
  exec.lpParameters = args.c_str();
  exec.lpDirectory = cwd.empty() ? nullptr : cwd.c_str();
  exec.nShow = SW_SHOWNORMAL;
  exec.fMask = SEE_MASK_FLAG_NO_UI;
  if (auto app = app_entry(target)) {
    exec.fMask |= SEE_MASK_IDLIST | SEE_MASK_ASYNCOK;
    exec.lpIDList = app->pidl.get();
    exec.lpFile = nullptr;
  }
  return ShellExecuteExW(&exec) != FALSE;
}
Str taskbar_export(int index) {
  Str kind = get(L"kind", index), path = get(L"target", index);
  if ((kind != L"win32" && kind != L"uwp") || path.empty())
    return {};
  Str args = get(L"args", index), cwd = get(L"cwd", index);
  bool admin = get(L"admin", index) == L"1";
  if (args.empty() && cwd.empty() && !admin)
    return path;
  ComPtr<IShellLinkW> link;
  ComPtr<IPersistFile> file;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
      FAILED(link.As(&file)))
    return {};
  if (!_wcsicmp(PathFindExtensionW(path.c_str()), L".lnk")) {
    if (FAILED(file->Load(path.c_str(), STGM_READ)))
      return {};
  } else if (auto app = app_entry(path)) {
    if (FAILED(link->SetIDList(app->pidl.get())))
      return {};
  } else if (FAILED(link->SetPath(path.c_str())))
    return {};
  if ((!args.empty() && FAILED(link->SetArguments(args.c_str()))) ||
      (!cwd.empty() && FAILED(link->SetWorkingDirectory(cwd.c_str()))))
    return {};
  if (admin) {
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    if (FAILED(link.As(&data)) || FAILED(data->GetFlags(&flags)) ||
        FAILED(data->SetFlags(flags | SLDF_RUNAS_USER)))
      return {};
  }
  auto dir = fs::path(get(L"dir")) / L"TaskbarLinks" / identity_hash(get(L"item-receipt", index));
  std::error_code ec;
  fs::create_directories(dir, ec);
  auto saved = dir / (fs::path(path).stem().wstring() + L".lnk");
  auto staged = saved.wstring() + L".tmp";
  if (ec || FAILED(file->Save(staged.c_str(), FALSE)) ||
      !MoveFileExW(staged.c_str(), saved.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return {};
  return saved.wstring();
}
