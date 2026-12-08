#include "platform.h"
#include <cmath>
#include <commctrl.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#include <uxtheme.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <atomic>
#include <filesystem>
#pragma comment(lib, "shcore.lib")
State ui;
static std::atomic<int> openDelay{200};
static bool menuOpen = false, openedByClick = false;
static bool releaseGraphicsPending = false;
static bool exporting = false;
static Str exportError;
static POINT exportRelease{};
static bool hasExportRelease = false;
bool export_release_point(POINT &point) {
  if (hasExportRelease)
    point = exportRelease;
  return hasExportRelease;
}
static LRESULT CALLBACK taskbar_release(int code, WPARAM message, LPARAM data) {
  if (code == HC_ACTION && message == WM_LBUTTONUP && exporting) {
    exportRelease = reinterpret_cast<const MSLLHOOKSTRUCT *>(data)->pt;
    hasExportRelease = true;
  }
  return CallNextHookEx(nullptr, code, message, data);
}
static void end_taskbar_drop() {
  ui.taskbarDrop = false;
  ui.over = ui.dragTab = -1;
}
static Str pendingDropError;
static NOTIFYICONDATAW tray{};
static UINT taskbarCreated;
static HWINEVENTHOOK focusHook, objectHook;
static HWND dragTip{};
static ULONGLONG nextTipCheck = 0;
static TOOLINFOW tipInfo{sizeof(TOOLINFOW)};
static bool tipVisible = false;
static void tip(bool on, POINT p = {}) {
  if (!dragTip)
    return;
  if (on)
    SendMessageW(dragTip, TTM_TRACKPOSITION, 0, MAKELPARAM(p.x + 14, p.y + 20));
  if (on != tipVisible) {
    SendMessageW(dragTip, TTM_TRACKACTIVATE, on, (LPARAM)&tipInfo);
    tipVisible = on;
  }
}
static constexpr UINT TRAY = WM_APP + 1;
static constexpr UINT_PTR TICK = 1, SAVE_ICON = 2, WINDOW_SCAN = 3, RELEASE_GRAPHICS = 4;
int hover_delay(bool drag) { return drag ? 250 : openDelay.load(); }
static void error(const Str &s) { MessageBoxW(ui.hwnd, s.c_str(), L"BarStack", MB_ICONWARNING); }
bool edit(const wchar_t *op, int a, int b, const Str &v) {
  Str e = bs_edit(op, a, b, v.c_str());
  if (!e.empty())
    error(e);
  return e.empty();
}
static int group_index(const Str &id) {
  for (int i = 0; i < num(L"groups"); i++)
    if (get(L"group-id", i) == id)
      return i;
  return -1;
}
// A nonactivating flyout gets a solid inactive fill from the standard system backdrop.
// Use the optional compositor accent for hover and click alike, with the system backdrop as fallback.
static bool apply_acrylic(bool enabled) {
  struct AccentPolicy { int state, flags; DWORD tint; int animation; };
  struct AttributeData { int attribute; void *data; SIZE_T size; };
  using SetAttribute = BOOL(WINAPI *)(HWND, AttributeData *);
  static auto set = reinterpret_cast<SetAttribute>(
      GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
  if (!set)
    return false;
  constexpr int accentPolicy = 19, acrylicBlurBehind = 4;
  // The compositor takes an ABGR tint. Direct2D adds the subtle surface highlight.
  AccentPolicy policy{enabled ? acrylicBlurBehind : 0, 0, ui.dark ? 0xb4332724u : 0x86f4f8f6u, 0};
  AttributeData data{accentPolicy, &policy, sizeof(policy)};
  return set(ui.hwnd, &data) && enabled;
}
static void apply_theme() {
  DWORD light = 1, n = sizeof(light);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
               L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
  ui.dark = !light;
  BOOL animate = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
  ui.animations = animate != FALSE;
  BOOL dark = ui.dark;
  DwmSetWindowAttribute(ui.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  auto round = DWMWCP_ROUND;
  DwmSetWindowAttribute(ui.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof(round));
  MARGINS m{-1, -1, -1, -1};
  DwmExtendFrameIntoClientArea(ui.hwnd, &m);
  DWORD transparent = 1;
  n = sizeof(transparent);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
               L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &transparent, &n);
  HIGHCONTRASTW contrast{sizeof(contrast)};
  SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
  auto backdrop = DWMSBT_NONE;
  DwmSetWindowAttribute(ui.hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  if (!apply_acrylic(transparent && !(contrast.dwFlags & HCF_HIGHCONTRASTON))) {
    backdrop = DWMSBT_TRANSIENTWINDOW;
    DwmSetWindowAttribute(ui.hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  }
}
static void dismiss_group_tip(HWND popup) {
  if (!IsWindowVisible(ui.hwnd) || !IsWindowVisible(popup) || menuOpen || ui.dragging || ui.taskbarDrop)
    return;
  wchar_t cls[64]{};
  GetClassNameW(popup, cls, ARRAYSIZE(cls));
  if (wcscmp(cls, L"Xaml_WindowedPopupClass") && wcscmp(cls, TOOLTIPS_CLASSW))
    return;
  HWND owner = GetWindow(popup, GW_OWNER);
  wchar_t ownerClass[64]{};
  GetClassNameW(owner, ownerClass, ARRAYSIZE(ownerClass));
  if (wcscmp(ownerClass, L"Shell_TrayWnd") && wcscmp(ownerClass, L"Shell_SecondaryTrayWnd"))
    return;
  POINT cursor{};
  RECT box{}, panel{}, overlap{};
  GetCursorPos(&cursor);
  if (!PtInRect(&ui.anchor, cursor) || GetAncestor(WindowFromPoint(cursor), GA_ROOT) != owner ||
      !GetWindowRect(popup, &box) || !GetWindowRect(ui.hwnd, &panel) ||
      !IntersectRect(&overlap, &box, &panel) || box.bottom - box.top > 54 * ui.scale ||
      (box.left + box.right) / 2 < ui.anchor.left || (box.left + box.right) / 2 >= ui.anchor.right)
    return;
  RECT button{};
  if (group_button_bounds(cursor, get(L"group-id", num(L"group")), button))
    ShowWindowAsync(popup, SW_HIDE);
}
static void check_group_tip(POINT cursor, ULONGLONG now) {
  if (!PtInRect(&ui.anchor, cursor) || now < nextTipCheck)
    return;
  // Explorer can reuse an already visible XAML host and position it after EVENT_OBJECT_SHOW.
  nextTipCheck = now + 120;
  for (const auto *cls : {L"Xaml_WindowedPopupClass", TOOLTIPS_CLASSW}) {
    HWND popup = nullptr;
    while ((popup = FindWindowExW(nullptr, popup, cls, nullptr)))
      dismiss_group_tip(popup);
  }
}
static void CALLBACK window_event(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG, DWORD, DWORD) {
  if (ev == EVENT_OBJECT_SHOW && obj == OBJID_WINDOW && h)
    dismiss_group_tip(h);
  if (h && h != ui.hwnd && (ev == EVENT_SYSTEM_FOREGROUND || obj == OBJID_WINDOW))
    PostMessageW(ui.hwnd, WM_WINDOWS, 0, 0);
}
void refresh() {
  HWND foreground = GetForegroundWindow();
  if (foreground && foreground != ui.hwnd)
    ui.previous = foreground;
  ui.windows = scan_windows();
  layout();
  InvalidateRect(ui.hwnd, nullptr, FALSE);
}
void hide() {
  if (!IsWindowVisible(ui.hwnd))
    return;
  openedByClick = false;
  suppress_button_hover(ui.anchor);
  end_taskbar_drop();
  if (focusHook)
    UnhookWinEvent(focusHook);
  if (objectHook)
    UnhookWinEvent(objectHook);
  focusHook = objectHook = nullptr;
  KillTimer(ui.hwnd, TICK);
  KillTimer(ui.hwnd, WINDOW_SCAN);
  ui.press = ui.over = ui.dragTab = -1;
  reset_hover();
  ui.dragging = ui.outside = ui.merge = false;
  ui.leaveSince = ui.closingAt = 0;
  tip(false);
  if (GetCapture() == ui.hwnd)
    ReleaseCapture();
  ShowWindow(ui.hwnd, SW_HIDE);
  SetTimer(ui.hwnd, RELEASE_GRAPHICS, 3000, nullptr);
}
static RECT click_anchor(POINT p, const Str &group = {}) {
  RECT r{p.x - 20, p.y - 18, p.x + 20, p.y + 18};
  wchar_t cls[64]{};
  GetClassNameW(GetAncestor(WindowFromPoint(p), GA_ROOT), cls, 64);
  if (!wcsstr(cls, L"TrayWnd")) {
    MONITORINFO m{sizeof(m)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &m);
    r.top = m.rcWork.bottom;
    r.bottom = m.rcMonitor.bottom;
    return r;
  }
  if (!group.empty())
    group_button_bounds(p, group, r);
  return r;
}
static int pendingGroup = -1;
static void flush_icons();
static void show(int g, RECT anchor, bool clicked) {
  if (g < 0)
    return;
  KillTimer(ui.hwnd, RELEASE_GRAPHICS);
  RECT before{};
  bool switching = IsWindowVisible(ui.hwnd);
  if (switching)
    GetWindowRect(ui.hwnd, &before);
  if (IsWindowVisible(ui.hwnd) && num(L"group") == g &&
      MonitorFromRect(&ui.anchor, MONITOR_DEFAULTTONEAREST) ==
          MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST)) {
    if (clicked)
      hide();
    return;
  }
  if (pendingGroup >= 0 && g != pendingGroup)
    flush_icons();
  if (!IsWindowVisible(ui.hwnd))
    ui.previous = GetForegroundWindow();
  edit(L"group", g);
  ui.page = ui.tabStart = 0;
  ui.press = ui.over = -1;
  reset_hover();
  ui.dragging = false;
  ui.anchor = anchor;
  ui.leaveSince = 0;
  openedByClick = clicked;
  HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{sizeof(info)};
  GetMonitorInfoW(mon, &info);
  ui.work = info.rcWork;
  UINT dpi = 96, dy = 96;
  GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dy);
  ui.scale = dpi / 96.f;
  layout();
  int w = lround(ui.width * ui.scale), h = lround(ui.height * ui.scale);
  RECT dest = bs_place(anchor, ui.work, w, h, num(L"gap"));
  int x = dest.left, y = dest.top;
  w = dest.right - x;
  h = dest.bottom - y;
  ui.slideStart = switching && MonitorFromRect(&before, MONITOR_DEFAULTTONEAREST) == mon
                      ? POINT{before.left, before.top}
                      : POINT{x, y};
  ui.slideEnd = {x, y};
  if (!switching && ui.animations)
    ui.slideStart.y += std::clamp<LONG>(anchor.top - dest.bottom, 0, lround(8 * ui.scale));
  ui.motionScale = switching || !ui.animations ? 1.f : .94f;
  // Scale content towards the initiating button, including when the panel is clamped at an edge.
  ui.motionX = (1 - ui.motionScale) * ((anchor.left + anchor.right - 2 * x) / (2 * ui.scale) - ui.width / 2);
  ui.motionY = (1 - ui.motionScale) * ((anchor.top - y) / ui.scale - ui.height / 2);
  ui.closingAt = 0;
  ui.shownAt = GetTickCount64();
  ui.openingAt = switching || !ui.animations ? 0 : ui.shownAt;
  ui.windows.clear();
  SetWindowPos(ui.hwnd, HWND_TOPMOST, ui.slideStart.x, ui.slideStart.y, w, h, SWP_NOACTIVATE);
  render();
  ShowWindow(ui.hwnd, clicked ? SW_SHOW : SW_SHOWNOACTIVATE);
  if (clicked)
    SetForegroundWindow(ui.hwnd);
  if (!focusHook)
    focusHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, window_event,
                                0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  if (!objectHook)
    objectHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE, nullptr, window_event, 0, 0,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  nextTipCheck = 0;
  SetTimer(ui.hwnd, WINDOW_SCAN, 1, nullptr);
  SetTimer(ui.hwnd, TICK, 16, nullptr);
  InvalidateRect(ui.hwnd, nullptr, FALSE);
}
static int hit(const std::vector<Cell> &cells, POINT p) {
  for (auto c : cells)
    if (c.box.hit(p.x / ui.scale, p.y / ui.scale))
      return c.index;
  return -1;
}
static bool on_back(POINT p) {
  return !get(L"parent").empty() && ui.back.hit(p.x / ui.scale, p.y / ui.scale);
}
static void changed() {
  pendingGroup = num(L"group");
  SetTimer(ui.hwnd, SAVE_ICON, 500, nullptr);
  if (IsWindowVisible(ui.hwnd))
    refresh();
}
bool add_files(const std::vector<Str> &files, POINT p) {
  ScreenToClient(ui.hwnd, &p);
  int i = hit(ui.cells, p);
  if (i < 0)
    i = num(L"count");
  const int start = i;
  for (auto &f : files) {
    Str result = bs_edit(L"add", i, 0, f.c_str());
    if (result.empty())
      ++i;
    else if (pendingDropError.empty())
      pendingDropError = std::move(result);
  }
  if (!pendingDropError.empty())
    PostMessageW(ui.hwnd, WM_NULL, 0, 0);
  if (i == start)
    return false;
  changed();
  return true;
}
static int destTab = -1;
static bool tabTransferred = false;
void drag_position(POINT screen, bool external) {
  POINT p = screen;
  ScreenToClient(ui.hwnd, &p);
  RECT r;
  GetClientRect(ui.hwnd, &r);
  ui.outside = !PtInRect(&r, p);
  int tab = get(L"parent").empty() ? hit(ui.tabs, p) : -1;
  auto now = GetTickCount64();
  if (tab != ui.dragTab) {
    ui.dragTab = tab;
    ui.tabSince = now;
  }
  if (tab >= 0 && tab != num(L"tab") && now - ui.tabSince >= 300) {
    if (external) {
      edit(L"tab", tab);
    } else {
      destTab = tab;
      edit(L"tab", tab);
      tabTransferred = true;
    }
    ui.page = 0;
    refresh();
  }
  int i = hit(ui.cells, p);
  bool center = false;
  for (auto c : ui.cells)
    if (c.index == i) {
      Box core{c.box.x + c.box.w * .25f, c.box.y + c.box.h * .22f, c.box.w * .5f, c.box.h * .56f};
      center = core.hit(p.x / ui.scale, p.y / ui.scale);
      break;
    }
  if (i != ui.over || !center) {
    ui.over = i;
    ui.overSince = now;
    ui.merge = false;
  }
  ui.merge = !external && !tabTransferred && center && i != ui.press && now - ui.overSince >= 400 &&
             get(L"kind", i) != L"subgroup" && get(L"kind", ui.press) != L"subgroup";
  if (!external && !exporting)
    tip(ui.outside, screen);
  if (!external && !exporting)
    SetCursor(LoadCursorW(nullptr, ui.outside ? IDC_NO : IDC_SIZEALL));
  InvalidateRect(ui.hwnd, nullptr, FALSE);
}
static void finish_panel_drag(POINT screen) {
  drag_position(screen, false);
  POINT local = screen;
  ScreenToClient(ui.hwnd, &local);
  int dest = hit(ui.cells, local);
  if (tabTransferred) {
    edit(L"tab", ui.dragOriginTab);
    if (!ui.outside && destTab != ui.dragOriginTab)
      edit(L"transfer", ui.press, destTab, dest < 0 ? L"" : std::to_wstring(dest));
    else if (!ui.outside && dest >= 0)
      edit(L"move", ui.press, dest);
  } else if (!ui.outside && dest >= 0 && dest != ui.press)
    edit(ui.merge ? L"merge" : L"move", ui.press, dest);
  changed();
}
static void select_item(int i, int mode = 0, HWND h = nullptr) {
  if (i < 0)
    return;
  if (get(L"kind", i) == L"subgroup") {
    ui.motionX = ui.motionY = 0;
    ui.motionScale = .91f;
    ui.shownAt = GetTickCount64();
    edit(L"enter", i);
    ui.page = 0;
    refresh();
  } else if (!activate(i, mode, h) && GetLastError() != ERROR_CANCELLED)
    error(L"Windows 未能打开或激活此项目。");
}
static void sync_group_icon(int group) {
  refresh_group_icon(group);
  if (group != 0 || !tray.hWnd)
    return;
  HICON icon = (HICON)LoadImageW(nullptr, group_icon(group).c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE);
  if (!icon)
    return;
  HICON old = tray.hIcon;
  tray.hIcon = icon;
  Shell_NotifyIconW(NIM_MODIFY, &tray);
  if (old)
    DestroyIcon(old);
}
static void flush_icons() {
  KillTimer(ui.hwnd, SAVE_ICON);
  pendingGroup = -1;
  int g = num(L"group");
  if (!make_link(g))
    error(L"分组图标或快捷方式写入失败，请检查图像和配置目录。");
  else
    sync_group_icon(g);
}

static void pin_guide(int group) {
  Str message = L"按 Windows 键，搜索“" + get(L"group-name", group) +
                L"”。\n在对应的应用上点右键，选择“固定到任务栏”。";
  MessageBoxW(ui.hwnd, message.c_str(), L"固定分组到任务栏", MB_OK | MB_ICONINFORMATION);
}
static void menu(POINT p, bool manager, int item = -1) {
  if (pendingGroup >= 0)
    flush_icons();
  menuOpen = true;
  std::vector<WindowInfo> windowMenu;
  if (!manager && item >= 0) {
    if (ui.windows.empty())
      ui.windows = scan_windows();
    if (item < static_cast<int>(ui.windows.size()))
      windowMenu = ui.windows[item];
  }
  HMENU m = CreatePopupMenu();
  auto add = [&](UINT id, const Str &label) { AppendMenuW(m, MF_STRING, id, label.c_str()); };
  auto sep = [&] { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); };
  const int groupCount = manager ? num(L"groups") : 0;
  if (manager) {
    HMENU pin = CreatePopupMenu();
    for (int i = 0; i < groupCount; ++i) {
      Str name = get(L"group-name", i);
      for (size_t pos = 0; (pos = name.find(L'&', pos)) != Str::npos; pos += 2)
        name.insert(pos, 1, L'&');
      add(1000 + i, name);
      AppendMenuW(pin, MF_STRING, 1000 + groupCount + i, name.c_str());
    }
    sep();
    AppendMenuW(m, MF_POPUP, (UINT_PTR)pin, L"固定分组到任务栏");
    add(1, L"新建分组…");
    add(2, L"打开分组快捷方式目录");
    add(3, L"重新载入配置");
    add(4, L"打开配置目录");
    add(6, L"登录时启动");
    HKEY k{};
    DWORD size = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                      KEY_QUERY_VALUE, &k) == 0) {
      if (RegQueryValueExW(k, L"BarStack", nullptr, nullptr, nullptr, &size) == 0)
        CheckMenuItem(m, 6, MF_BYCOMMAND | MF_CHECKED);
      RegCloseKey(k);
    }
    sep();
    add(5, L"退出 BarStack");
  } else {
    if (item >= 0) {
      for (size_t j = 0; j < windowMenu.size(); j++)
        add(1000 + static_cast<UINT>(j), windowMenu[j].title);
      add(10, L"以管理员身份运行");
      add(11, L"打开文件所在位置");
      add(12, L"从分组移除");
      sep();
    }
    add(13, L"添加应用…");
    add(14, L"新建标签…");
    add(15, L"固定此分组到任务栏…");
    HMENU sub = CreatePopupMenu();
    AppendMenuW(sub, MF_STRING, 20, L"应用拼图");
    for (int i = 0; i < num(L"presets"); i++)
      AppendMenuW(sub, MF_STRING, 30 + i, (L"主题底板 · " + get(L"preset-label", i)).c_str());
    AppendMenuW(sub, MF_STRING, 22, L"主题底板 · 自选符号…");
    AppendMenuW(sub, MF_STRING, 23, L"自定义图标…");
    AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sub, MF_STRING, 24, L"选择底板颜色…");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"分组外观");
  }
  SetForegroundWindow(ui.hwnd);
  int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, ui.hwnd, nullptr);
  bool startup = (GetMenuState(m, 6, MF_BYCOMMAND) & MF_CHECKED) != 0;
  DestroyMenu(m);
  if (id >= 30 && id < 30 + num(L"presets")) {
    if (edit(L"appearance", 1, 0, get(L"preset-path", id - 30)))
      flush_icons();
  } else if (id >= 1000) {
    if (manager && id >= 1000 + groupCount)
      pin_guide(id - 1000 - groupCount);
    else if (manager)
      show(id - 1000, click_anchor(p), true);
    else if (item >= 0 && id - 1000 < static_cast<int>(windowMenu.size()) &&
             IsWindow(windowMenu[id - 1000].hwnd))
      select_item(item, 0, windowMenu[id - 1000].hwnd);
  } else
    switch (id) {
    case 1: {
      auto name = ask_name(ui.hwnd, L"新建分组");
      if (!name.empty()) {
        if (edit(L"new-group", 0, 0, name)) {
          flush_icons();
          watch(ui.hwnd);
          reveal(shortcut(num(L"group")));
        }
      }
      break;
    }
    case 2:
      ShellExecuteW(nullptr, L"open", shortcut_directory().c_str(), nullptr, nullptr, SW_SHOW);
      break;
    case 3: {
      Str e = bs_load();
      if (!e.empty())
        error(e);
      else {
        openDelay = num(L"open");
        hide();
        for (int i = 0; i < num(L"groups"); ++i) {
          edit(L"group", i);
          if (!make_link(i, true))
            error(L"无法刷新此分组的快捷方式：" + get(L"group-name", i));
          else
            sync_group_icon(i);
        }
        watch(ui.hwnd);
      }
      break;
    }
    case 4:
      ShellExecuteW(nullptr, L"open", get(L"dir").c_str(), nullptr, nullptr, SW_SHOW);
      break;
    case 5:
      DestroyWindow(ui.hwnd);
      break;
    case 6: {
      HKEY k;
      if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                          nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) == 0) {
        auto cmd = L"\"" + executable() + L"\" --daemon";
        if (startup)
          RegDeleteValueW(k, L"BarStack");
        else
          RegSetValueExW(k, L"BarStack", 0, REG_SZ, (BYTE *)cmd.c_str(), (DWORD)(2 * cmd.size() + 2));
        RegCloseKey(k);
      }
      break;
    }
    case 10:
      select_item(item, 2);
      break;
    case 11:
      reveal(get(L"target", item));
      break;
    case 12:
      if (edit(L"remove", item))
        changed();
      break;
    case 13: {
      auto f = pick_file(false);
      if (!f.empty() && edit(L"add", num(L"count"), 0, f))
        changed();
      break;
    }
    case 14: {
      auto name = ask_name(ui.hwnd, L"新建标签");
      if (!name.empty() && edit(L"new-tab", 0, 0, name))
        refresh();
      break;
    }
    case 15:
      pin_guide(num(L"group"));
      break;
    case 24: {
      Str color = pick_tint(ui.hwnd, get(L"tint"));
      if (!color.empty() && edit(L"tint", 0, 0, color))
        flush_icons();
      break;
    }
    case 20:
    case 22:
    case 23: {
      Str path;
      if (id >= 22) {
        path = pick_file(true);
        if (path.empty())
          break;
        if (!valid_icon_file(path)) {
          error(L"无法读取此图像。请选择有效的图标文件。");
          break;
        }
      }
      if (edit(L"appearance", id == 20 ? 0 : id == 23 ? 2 : 1, 0, path))
        flush_icons();
      break;
    }
    }
  menuOpen = false;
}
static RECT bridge() {
  RECT r{};
  GetWindowRect(ui.hwnd, &r);
  return {std::max(r.left, ui.anchor.left), r.bottom, std::min(r.right, ui.anchor.right),
          ui.anchor.top + 1};
}
static bool hot(POINT p) {
  RECT r{};
  GetWindowRect(ui.hwnd, &r);
  auto b = bridge();
  return PtInRect(&r, p) || PtInRect(&ui.anchor, p) || PtInRect(&b, p);
}
static void cli(const Str &cmd) {
  POINT p;
  GetCursorPos(&p);
  if (cmd == L":manage")
    menu(p, true);
  else if (!cmd.empty())
    show(group_index(cmd), click_anchor(p, cmd), true);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  // OLE pumps the window queue while Explorer owns the drag.
  if (exporting && (m == WM_HIT || m == WM_PREPARE || m == WM_TASKBAR_DROP)) {
    delete reinterpret_cast<Hit *>(l);
    return 0;
  }
  if (taskbarCreated && m == taskbarCreated) {
    refresh_taskbars();
    Shell_NotifyIconW(NIM_ADD, &tray);
    return 0;
  }
  POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
  switch (m) {
  case WM_COMMANDLINE: {
    std::unique_ptr<Str> cmd((Str *)l);
    cli(*cmd);
    return 0;
  }
  case TRAY:
    if (l == WM_RBUTTONUP || l == WM_LBUTTONUP) {
      GetCursorPos(&p);
      menu(p, true);
    }
    return 0;
  case WM_PREPARE: {
    std::unique_ptr<Hit> hit((Hit *)l);
    POINT cursor{};
    GetCursorPos(&cursor);
    if (menuOpen || IsWindowVisible(h) || pendingGroup >= 0 || !PtInRect(&hit->rect, cursor) ||
        button_hover_suppressed(cursor))
      return 0;
    int g = group_index(hit->id);
    if (g < 0)
      return 0;
    KillTimer(h, RELEASE_GRAPHICS);
    edit(L"group", g);
    ui.page = ui.tabStart = 0;
    ui.windows.clear();
    layout();
    UINT dpi = 96, yDpi = 96;
    GetDpiForMonitor(MonitorFromRect(&hit->rect, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi,
                     &yDpi);
    ui.scale = dpi / 96.f;
    SetWindowPos(h, nullptr, hit->rect.left, hit->rect.top, lround(ui.width * ui.scale),
                 lround(ui.height * ui.scale), SWP_NOACTIVATE | SWP_NOZORDER);
    render();
    releaseGraphicsPending = false;
    SetTimer(h, RELEASE_GRAPHICS, 2000, nullptr);
    return 0;
  }
  case WM_HIT: {
    std::unique_ptr<Hit> hit((Hit *)l);
    GetCursorPos(&p);
    if (!PtInRect(&hit->rect, p) || menuOpen)
      return 0;
    if (!hit->appId.empty() && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000))
      return 0;
    if (hit->appId.empty()) {
      const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
      if (button_hover_suppressed(p) || down != (w != 0) || (!down && openedByClick))
        return 0;
    }
    if (!num(L"guard") || !fullscreen(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST))) {
      show(group_index(hit->id), hit->rect, false);
      if (!hit->appId.empty() && IsWindowVisible(h) && get(L"group-id", num(L"group")) == hit->id) {
        if (!get(L"parent").empty()) {
          edit(L"tab", num(L"tab"));
          ui.page = 0;
          refresh();
        }
        ui.taskbarDrop = true;
        InvalidateRect(h, nullptr, FALSE);
      }
    }
    return 0;
  }
  case WM_TASKBAR_DROP: {
    std::unique_ptr<Hit> drop((Hit *)l);
    const bool direct = w != 0;
    const int group = group_index(drop->id);
    if (menuOpen || group < 0)
      return 0;
    POINT local = drop->point;
    ScreenToClient(h, &local);
    Box grid{13, gridTop, ui.width - 26, ui.height - gridTop - 11};
    if (direct) {
      if (num(L"guard") && fullscreen(MonitorFromPoint(drop->point, MONITOR_DEFAULTTONEAREST)))
        return 0;
      if (!IsWindowVisible(h) || num(L"group") != group) {
        hide();
        if (pendingGroup >= 0 && pendingGroup != group)
          flush_icons();
        edit(L"group", group);
      } else if (!get(L"parent").empty()) {
        edit(L"tab", num(L"tab"));
        ui.page = 0;
      }
      suppress_button_hover(drop->rect);
    } else if (!IsWindowVisible(h) || num(L"group") != group || !get(L"parent").empty() ||
               !grid.hit(local.x / ui.scale, local.y / ui.scale)) {
      return 0;
    }
    end_taskbar_drop();
    const Str tabId = get(L"tab-id", num(L"tab"));
    Str pin;
    Str launcher = taskbar_source(drop->appId, pin);
    if (get(L"group-id", num(L"group")) != drop->id || get(L"tab-id", num(L"tab")) != tabId ||
        !get(L"parent").empty())
      return 0;
    const int count = num(L"count");
    int slot = direct ? count : hit(ui.cells, local);
    if (slot < 0)
      slot = count;
    if (launcher.empty()) {
      error(L"未能保存这个应用的启动入口。");
    } else {
      const int existing = existing_taskbar_item(launcher, drop->appId);
      if (existing >= 0)
        slot = existing;
      else if (!edit(L"add-taskbar", slot, 0, launcher))
        return 0;
      const bool inserted = num(L"count") == count + 1;
      const Str receipt = get(L"item-receipt", slot);
      // Present the saved entry before Explorer starts its unpin operation.
      if (IsWindowVisible(h)) {
        layout();
        InvalidateRect(h, nullptr, FALSE);
        UpdateWindow(h);
      }
      bool stillPinned = false;
      if (!pin.empty() && !unpin_app(pin, drop->appId, stillPinned)) {
        if (stillPinned && inserted && edit(L"remove-exported", slot, 0, receipt))
          error(L"Windows 保留了原来的固定入口。本次移入已取消。");
        else
          error(L"Windows 未确认取消固定。请检查任务栏和分组中的入口。");
      } else if (direct && get(L"group-id", num(L"group")) == drop->id &&
                 get(L"tab-id", num(L"tab")) == tabId) {
        const int tab = num(L"tab");
        show(group, drop->rect, false);
        if (num(L"tab") != tab)
          edit(L"tab", tab);
        ui.page = slot / (3 * num(L"rows"));
        set_hovered_item(slot);
      }
      changed();
    }
    return 0;
  }
  case WM_TASKBAR_CANCEL:
    end_taskbar_drop();
    InvalidateRect(h, nullptr, FALSE);
    return 0;
  case WM_SIZE:
    resize_renderer();
    return 0;
  case WM_SETTINGCHANGE:
    refresh_taskbars();
    if (ui.hwnd) {
      apply_theme();
      InvalidateRect(h, nullptr, FALSE);
    }
    return 0;
  case WM_DPICHANGED:
    ui.scale = HIWORD(w) / 96.f;
    {
      auto r = (RECT *)l;
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
    }
    return 0;
  case WM_DISPLAYCHANGE:
    refresh_taskbars();
    if (IsWindowVisible(h))
      hide();
    return 0;
  case WM_WINDOWS:
    if (menuOpen)
      return 0;
    if (IsWindowVisible(h))
      SetTimer(h, WINDOW_SCAN, 40, nullptr);
    return 0;
  case WM_TIMER:
    if (w == RELEASE_GRAPHICS) {
      KillTimer(h, w);
      releaseGraphicsPending = true;
      return 0;
    }
    if (w == SAVE_ICON) {
      flush_icons();
      return 0;
    }
    if (w == WINDOW_SCAN) {
      KillTimer(h, w);
      refresh();
      return 0;
    }
    if (w == TICK && !menuOpen) {
      GetCursorPos(&p);
      auto now = GetTickCount64();
      check_group_tip(p, now);
      refresh_due_icons(now);
      if (ui.hoverChanged) {
        if (now - ui.hoverChanged >= 140)
          ui.hoverChanged = 0;
        InvalidateRect(h, nullptr, FALSE);
      }
      if (ui.taskbarDrop && (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
        drag_position(p, true);
      else if (ui.dragging) {
        if (exporting)
          ui.last = p;
        drag_position(ui.last, false);
      }
      else if (hot(p)) {
        if (ui.closingAt) {
          ui.closingAt = 0;
          InvalidateRect(h, nullptr, FALSE);
        }
        ui.leaveSince = 0;
      } else if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
        hide();
      } else if (!openedByClick && (ui.leaveSince ? now - ui.leaveSince : 0) >= (UINT)num(L"close")) {
        if (!ui.closingAt)
          ui.closingAt = now;
        if (now - ui.closingAt >= 90)
          hide();
        else
          InvalidateRect(h, nullptr, FALSE);
      } else if (!openedByClick && !ui.leaveSince)
        ui.leaveSince = now;
      if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0)
        hide();
      if (now - ui.shownAt < 160)
        InvalidateRect(h, nullptr, FALSE);
    }
    return 0;
  case WM_ACTIVATE:
    if (LOWORD(w) == WA_INACTIVE && !menuOpen && !ui.dragging && !ui.taskbarDrop && IsWindowVisible(h)) {
      POINT mouse{};
      GetCursorPos(&mouse);
      // Explorer can take focus on mouse-down before the group shortcut delivers its click.
      HWND next = l ? reinterpret_cast<HWND>(l) : GetForegroundWindow();
      wchar_t cls[64]{};
      GetClassNameW(GetAncestor(next, GA_ROOT), cls, ARRAYSIZE(cls));
      if (PtInRect(&ui.anchor, mouse) &&
          (wcsstr(cls, L"TrayWnd") || (GetAsyncKeyState(VK_LBUTTON) & 0x8000)))
        return 0;
      hide();
    }
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    BeginPaint(h, &ps);
    const auto now = GetTickCount64();
    if (ui.slideStart.x != ui.slideEnd.x || ui.slideStart.y != ui.slideEnd.y) {
      float remain = 1 - std::min(1.f, (now - ui.shownAt) / 140.f);
      remain = remain * remain * remain;
      int x = ui.slideEnd.x + lround((ui.slideStart.x - ui.slideEnd.x) * remain);
      int y = ui.slideEnd.y + lround((ui.slideStart.y - ui.slideEnd.y) * remain);
      SetWindowPos(h, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
      if (remain == 0)
        ui.slideStart = ui.slideEnd;
    }

    if (IsWindowVisible(h))
      render();
    EndPaint(h, &ps);
    if (IsWindowVisible(h) && ((ui.closingAt && now - ui.closingAt < 90) || now - ui.shownAt < 140))
      InvalidateRect(h, nullptr, FALSE);
    return 0;
  }
  case WM_MOUSEMOVE: {
    if (exporting)
      return 0;
    if (ui.dragging && !(w & MK_LBUTTON))
      return 0;
    int i = hit(ui.cells, p);
    if (ui.press >= 0 && (w & MK_LBUTTON) && !ui.dragging &&
        (abs(p.x - ui.down.x) > GetSystemMetrics(SM_CXDRAG) ||
         abs(p.y - ui.down.y) > GetSystemMetrics(SM_CYDRAG))) {
      ui.dragging = true;
      reset_hover();
      ui.dragOriginTab = num(L"tab");
      ui.dragName = get(L"name", ui.press);
      ui.dragTarget = get(L"target", ui.press);
      ui.dragChildren.clear();
      if (get(L"kind", ui.press) == L"subgroup")
        for (int k = 0; k < 4; k++)
          ui.dragChildren.push_back(get(L"target", ui.press, k));
      destTab = -1;
      tabTransferred = false;
      if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
        const int source = ui.press;
        const Str receipt = get(L"item-receipt", source);
        const Str path = taskbar_export(source);
        if (!path.empty()) {
          POINT release{};
          Str warning;
          GetCursorPos(&ui.last);
          exporting = true;
          hasExportRelease = false;
          HHOOK exportHook = SetWindowsHookExW(WH_MOUSE_LL, taskbar_release, GetModuleHandleW(nullptr), 0);
          DragEnd end = drag_to_taskbar(path, release, warning);
          if (exportHook)
            UnhookWindowsHookEx(exportHook);
          exporting = false;
          if (end != DragEnd::Unavailable) {
            if (end == DragEnd::Panel && ui.dragging)
              finish_panel_drag(release);
            else {
              if (tabTransferred)
                edit(L"tab", ui.dragOriginTab);
              if (end == DragEnd::Pinned && edit(L"remove-exported", source, 0, receipt))
                changed();
              hide();
            }
            ui.dragging = false;
            ui.press = ui.over = ui.dragTab = -1;
            tip(false);
            if (GetCapture() == h)
              ReleaseCapture();
            if (!warning.empty())
              error(warning);
            return 0;
          }
          exportError = warning;
        }
      }
    }
    if (ui.dragging) {
      ClientToScreen(h, &p);
      ui.last = p;
      drag_position(p, false);
    } else if (ui.hover != i) {
      if (i >= 0 && ui.hover < 0) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h};
        TrackMouseEvent(&track);
      }
      set_hovered_item(i);
    }
    return 0;
  }
  case WM_MOUSELEAVE:
    set_hovered_item(-1);
    return 0;
  case WM_LBUTTONDOWN:
    exportError.clear();
    ui.down = p;
    ui.press = hit(ui.cells, p);
    if (ui.press >= 0)
      SetCapture(h);
    return 0;
  case WM_LBUTTONUP: {
    if (exporting)
      return 0;
    if (!ui.dragging && ui.press < 0 && ui.more.hit(p.x / ui.scale, p.y / ui.scale)) {
      ClientToScreen(h, &p);
      menu(p, false);
      return 0;
    }
    int i = hit(ui.cells, p);
    if (ui.dragging) {
      POINT release = p;
      ClientToScreen(h, &release);
      finish_panel_drag(release);
      ui.dragging = false;
      tip(false);
      if (ui.outside && taskbar_at(release) && !ui.dragTarget.empty() &&
          (!num(L"shift") || (w & MK_SHIFT))) {
        if (GetCapture() == h)
          ReleaseCapture();
        error(exportError.empty() ? L"这次拖动未能交给 Windows 任务栏，应用仍在分组中。" : exportError);
      }
    } else if (i >= 0 && ui.press == i)
      select_item(i, (w & MK_CONTROL) ? 1 : 0);
    else if (on_back(p) || (!get(L"parent").empty() && i < 0)) {
      edit(L"back");
      ui.page = 0;
      refresh();
    } else if (int tab = hit(ui.tabs, p); tab >= 0) {
      edit(L"tab", tab);
      ui.page = 0;
      refresh();
    }
    ui.press = ui.over = ui.dragTab = -1;
    if (GetCapture() == h)
      ReleaseCapture();
    return 0;
  }
  case WM_CANCELMODE:
  case WM_CAPTURECHANGED:
    if (ui.dragging && !exporting) {
      tip(false);
      ui.dragging = false;
      ui.press = ui.over = -1;
      InvalidateRect(h, nullptr, FALSE);
    }
    return 0;
  case WM_MBUTTONUP:
    select_item(hit(ui.cells, p), 1);
    return 0;
  case WM_RBUTTONUP: {
    int i = hit(ui.cells, p);
    ClientToScreen(h, &p);
    menu(p, false, i);
    return 0;
  }
  case WM_MOUSEWHEEL: {
    ScreenToClient(h, &p);
    int d = GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
    bool inHeader = p.y < gridTop * ui.scale;
    if (inHeader && get(L"parent").empty()) {
      edit(L"tab", std::clamp(num(L"tab") + d, 0, num(L"tabs") - 1));
      ui.page = 0;
    } else
      ui.page += d;
    ui.motionX = inHeader ? d * 24.f : 0;
    ui.motionY = inHeader ? 0 : d * 32.f;
    ui.motionScale = 1;
    ui.shownAt = GetTickCount64();
    refresh();
    return 0;
  }
  case WM_KEYDOWN:
    if (w == VK_ESCAPE)
      hide();
    else if (w == VK_BACK) {
      edit(L"back");
      ui.page = 0;
      refresh();
    }
    return 0;
  case WM_DESTROY:
    end_taskbar_drop();
    if (pendingGroup >= 0)
      flush_icons();
    Shell_NotifyIconW(NIM_DELETE, &tray);
    RevokeDragDrop(h);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}
int run_desktop(const Str &cmd, const Str &pipe) {
  if (FAILED(OleInitialize(nullptr)))
    return 1;
  Str err = bs_load();
  if (!err.empty()) {
    error(err);
    return 1;
  }
  WNDCLASSW wc{};
  wc.lpfnWndProc = proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"BarStack.Flyout";
  RegisterClassW(&wc);
  ui.hwnd =
      CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName,
                      L"BarStack", WS_POPUP, 0, 0, 316, 318, nullptr, nullptr, wc.hInstance, nullptr);
  if (!ui.hwnd)
    return 1;
  // The grid contains no edit control. Keep input methods available in text dialogs.
  ImmAssociateContextEx(ui.hwnd, nullptr, 0);
  ShowWindow(ui.hwnd, SW_HIDE);
  openDelay = num(L"open");
  apply_theme();
  for (int i = 0; i < num(L"groups"); i++) {
    edit(L"group", i);
    if (!make_link(i)) {
      error(L"无法生成分组快捷方式。");
      return 1;
    }
  }
  edit(L"group", 0);
  release_idle_graphics();
  taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
  tray.cbSize = sizeof(tray);
  tray.hWnd = ui.hwnd;
  tray.uID = 1;
  tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  tray.uCallbackMessage = TRAY;
  auto icon = group_icon(0);
  tray.hIcon = (HICON)LoadImageW(nullptr, icon.c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE);
  wcscpy_s(tray.szTip, L"BarStack · 任务栏分组");
  Shell_NotifyIconW(NIM_ADD, &tray);
  INITCOMMONCONTROLSEX ic{sizeof(ic), ICC_WIN95_CLASSES};
  InitCommonControlsEx(&ic);
  dragTip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                            TTS_ALWAYSTIP | TTS_NOPREFIX | WS_POPUP, 0, 0, 0, 0, ui.hwnd, nullptr,
                            wc.hInstance, nullptr);
  tipInfo.uFlags = TTF_TRACK | TTF_ABSOLUTE;
  tipInfo.hwnd = ui.hwnd;
  tipInfo.uId = 1;
  tipInfo.lpszText = const_cast<wchar_t *>(L"拖到任务栏图标之间，或松开取消");
  SendMessageW(dragTip, TTM_ADDTOOLW, 0, (LPARAM)&tipInfo);
  if (FAILED(register_drop(ui.hwnd))) {
    error(L"无法注册文件拖放。");
    return 1;
  }
  listen_pipe(pipe, ui.hwnd);
  if (!start_taskbar_input())
    error(L"未能监听任务栏拖动，请重新启动 BarStack。");
  watch(ui.hwnd);
  if (!cmd.empty())
    PostMessageW(ui.hwnd, WM_COMMANDLINE, 0, (LPARAM) new Str(cmd));
  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
    // OLE must return the effect and release mouse capture before an error dialog opens.
    if (!pendingDropError.empty()) {
      Str message;
      message.swap(pendingDropError);
      error(message);
    }
    // A Shell extension may pump messages inside a paint. Unload only after that call returns.
    if (releaseGraphicsPending) {
      releaseGraphicsPending = false;
      if (!IsWindowVisible(ui.hwnd)) {
        release_idle_graphics();
        CoFreeUnusedLibrariesEx(0, 0);
      }
    }
  }
  stop_taskbar_input();
  reset_renderer();
  if (tray.hIcon)
    DestroyIcon(tray.hIcon);
  return 0;
}
