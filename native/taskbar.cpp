#include "platform.h"
#include "taskbar_gap.h"
#include <UIAutomation.h>
#include <mutex>
#include <thread>
#include <map>
static std::mutex watchLock;
static std::vector<HWND> bars;
static unsigned generation = 0;
static bool guardEnabled = true;
static RECT suppressedButton{};
void suppress_button_hover(RECT button) {
  std::lock_guard<std::mutex> lock(watchLock);
  POINT p{};
  GetCursorPos(&p);
  suppressedButton = PtInRect(&button, p) ? button : RECT{};
}
bool button_hover_suppressed(POINT p) {
  std::lock_guard<std::mutex> lock(watchLock);
  return PtInRect(&suppressedButton, p);
}
void refresh_taskbars() {
  std::vector<HWND> found;
  for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
    HWND bar = nullptr;
    while ((bar = FindWindowExW(nullptr, bar, cls, nullptr))) {
      found.push_back(bar);
    }
  }
  std::lock_guard<std::mutex> guard(watchLock);
  bars = std::move(found);
  ++generation;
}
static std::vector<std::pair<Str, Str>> identities;
static Str match_group(const Str &automation, const Str &name) {
  std::lock_guard<std::mutex> guard(watchLock);
  for (const auto &group : identities) {
    auto id = group_appid(group.first);
    if (automation == id || automation == L"Appid: " + id ||
        (automation.empty() && name == group.second))
      return group.first;
  }
  return {};
}
static std::vector<Hit> button_snapshot(IUIAutomation *uia, HWND bar, bool apps = false) {
  std::vector<Hit> result;
  ComPtr<IUIAutomationElement> root;
  ComPtr<IUIAutomationCondition> condition;
  ComPtr<IUIAutomationCacheRequest> cache;
  ComPtr<IUIAutomationElementArray> elements;
  VARIANT type{};
  type.vt = VT_I4;
  type.lVal = UIA_ButtonControlTypeId;
  if (FAILED(uia->ElementFromHandle(bar, &root)) ||
      FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &condition)) ||
      FAILED(uia->CreateCacheRequest(&cache)))
    return result;
  for (PROPERTYID id : {UIA_AutomationIdPropertyId, UIA_NamePropertyId, UIA_BoundingRectanglePropertyId})
    cache->AddProperty(id);
  if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, condition.Get(), cache.Get(), &elements)))
    return result;
  int size = 0;
  elements->get_Length(&size);
  for (int i = 0; i < size; i++) {
    ComPtr<IUIAutomationElement> element;
    if (FAILED(elements->GetElement(i, &element)))
      continue;
    BSTR id = nullptr, name = nullptr;
    element->get_CachedAutomationId(&id);
    element->get_CachedName(&name);
    Hit hit{};
    hit.id = match_group(id ? id : L"", name ? name : L"");
    if (apps && id && wcsncmp(id, L"Appid: ", 7) == 0)
      hit.appId = id + 7;
    SysFreeString(id);
    SysFreeString(name);
    if ((!hit.id.empty() || !hit.appId.empty()) && SUCCEEDED(element->get_CachedBoundingRectangle(&hit.rect)) &&
        hit.rect.right > hit.rect.left)
      result.push_back(hit);
  }
  return result;
}
static std::unique_ptr<Hit> button_at(IUIAutomation *uia, POINT p, bool includeApps = false) {
  ComPtr<IUIAutomationElement> element;
  ComPtr<IUIAutomationCacheRequest> cache;
  if (FAILED(uia->CreateCacheRequest(&cache)))
    return {};
  for (PROPERTYID id : {UIA_AutomationIdPropertyId, UIA_NamePropertyId, UIA_ControlTypePropertyId,
                        UIA_BoundingRectanglePropertyId})
    cache->AddProperty(id);
  if (FAILED(uia->ElementFromPointBuildCache(p, cache.Get(), &element)))
    return {};
  ComPtr<IUIAutomationTreeWalker> walker;
  uia->get_ControlViewWalker(&walker);
  for (int depth = 0; element && depth < 6; depth++) {
    BSTR name = nullptr, automation = nullptr;
    CONTROLTYPEID type = 0;
    element->get_CachedAutomationId(&automation);
    element->get_CachedName(&name);
    element->get_CachedControlType(&type);
    Str a = automation ? automation : L"", n = name ? name : L"";
    SysFreeString(automation);
    SysFreeString(name);
    Str matched = match_group(a, type == UIA_ButtonControlTypeId ? n : L"");
    const bool application = includeApps && a.compare(0, 7, L"Appid: ") == 0;
    if (!matched.empty() || application) {
      auto hit = std::make_unique<Hit>();
      hit->id = matched;
      if (application)
        hit->appId = a.substr(7);
      hit->point = p;
      if (SUCCEEDED(element->get_CachedBoundingRectangle(&hit->rect)) && PtInRect(&hit->rect, p))
        return hit;
    }
    ComPtr<IUIAutomationElement> parent;
    if (!walker || FAILED(walker->GetParentElementBuildCache(element.Get(), cache.Get(), &parent)))
      break;
    element = parent;
  }
  return {};
}
HWND taskbar_at(POINT p) {
  HWND root = GetAncestor(WindowFromPoint(p), GA_ROOT);
  wchar_t cls[64]{};
  GetClassNameW(root, cls, ARRAYSIZE(cls));
  return !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd") ? root : nullptr;
}
static std::vector<Hit> ordered_apps(IUIAutomation *uia, HWND bar) {
  auto apps = button_snapshot(uia, bar, true);
  apps.erase(std::remove_if(apps.begin(), apps.end(), [](const Hit &h) { return h.appId.empty(); }),
             apps.end());
  std::sort(apps.begin(), apps.end(), [](const Hit &a, const Hit &b) { return a.rect.left < b.rect.left; });
  return apps;
}
class TaskbarDrag final : public IDropSource {
  LONG refs = 1;
  ComPtr<IUIAutomation> uia;
  std::map<HWND, std::vector<Hit>> before;

public:
  HWND bar{};
  bool panel = false, requireShift = num(L"shift") != 0;
  POINT release{};
  size_t slot{};
  bool at_slot(const std::vector<Hit> &apps, size_t i) const {
    return at_requested_gap(before.at(bar), slot, apps, i);
  }
  int destination(const std::vector<Hit> &apps, const Str &id) const {
    return expected_index(before.at(bar), slot, apps, id);
  }
  explicit TaskbarDrag(IUIAutomation *automation) : uia(automation) {
    // Get the layout before Explorer opens an insertion slot under the pointer.
    auto monitor = MonitorFromWindow(ui.hwnd, MONITOR_DEFAULTTONEAREST);
    for (const auto *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
      HWND handle = nullptr;
      while ((handle = FindWindowExW(nullptr, handle, cls, nullptr)))
        if (IsWindowVisible(handle) && MonitorFromWindow(handle, MONITOR_DEFAULTTONULL) == monitor)
          before.emplace(handle, ordered_apps(uia.Get(), handle));
    }
  }
  void remember() {
    POINT p{};
    GetCursorPos(&p);
    HWND current = taskbar_at(p);
    if (current && !before.count(current))
      before.emplace(current, ordered_apps(uia.Get(), current));
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = (id == IID_IDropSource || id == IID_IUnknown) ? static_cast<IDropSource *>(this) : nullptr;
    if (!*out)
      return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG remaining = InterlockedDecrement(&refs);
    if (!remaining)
      delete this;
    return remaining;
  }
  HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
    remember();
    POINT p{};
    GetCursorPos(&p);
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) == ui.hwnd) {
      SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
      return S_OK;
    }
    auto it = before.find(taskbar_at(p));
    if (it == before.end() || insertion_gap(it->second, p) < 0) {
      SetCursor(LoadCursorW(nullptr, IDC_NO));
      return S_OK;
    }
    return DRAGDROP_S_USEDEFAULTCURSORS;
  }
  HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc, DWORD keys) override {
    if (esc || (keys & MK_RBUTTON))
      return DRAGDROP_S_CANCEL;
    if (keys & MK_LBUTTON)
      return S_OK;
    POINT p{};
    if (!export_release_point(p))
      GetCursorPos(&p);
    release = p;
    if (GetAncestor(WindowFromPoint(p), GA_ROOT) == ui.hwnd) {
      panel = true;
      return DRAGDROP_S_CANCEL;
    }
    if (requireShift && !(keys & MK_SHIFT))
      return DRAGDROP_S_CANCEL;
    HWND dest = taskbar_at(p);
    auto it = before.find(dest);
    if (it == before.end())
      return DRAGDROP_S_CANCEL;
    const auto &apps = it->second;
    const int gap = insertion_gap(apps, p);
    if (gap < 0)
      return DRAGDROP_S_CANCEL;
    slot = static_cast<size_t>(gap);
    bar = dest;
    // Hide the surface immediately, but leave the source HWND and its capture intact
    // until Explorer has received the OLE drop.
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(ui.hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    return DRAGDROP_S_DROP;
  }
};
static bool move_focused_button(IUIAutomation *uia, HWND bar, const Str &id, int direction) {
  ComPtr<IUIAutomationElement> root, button, focus;
  ComPtr<IUIAutomationCondition> condition;
  VARIANT key{};
  key.vt = VT_BSTR;
  key.bstrVal = SysAllocString((L"Appid: " + id).c_str());
  HRESULT hr = uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, key, &condition);
  VariantClear(&key);
  if (FAILED(hr) || FAILED(uia->ElementFromHandle(bar, &root)) ||
      FAILED(root->FindFirst(TreeScope_Descendants, condition.Get(), &button)) || !button)
    return false;
  for (int vk : {VK_MENU, VK_SHIFT, VK_CONTROL, VK_LWIN, VK_RWIN, VK_LBUTTON, VK_RBUTTON, VK_ESCAPE})
    if (GetAsyncKeyState(vk) & 0x8000)
      return false;
  BOOL same = FALSE;
  if (FAILED(button->SetFocus()) || FAILED(uia->GetFocusedElement(&focus)) || !focus ||
      FAILED(uia->CompareElements(button.Get(), focus.Get(), &same)) || !same ||
      GetAncestor(GetForegroundWindow(), GA_ROOT) != bar)
    return false;
  const WORD arrow = direction < 0 ? VK_LEFT : VK_RIGHT;
  WORD keys[] = {VK_MENU, VK_SHIFT, arrow, arrow, VK_SHIFT, VK_MENU};
  INPUT input[6]{};
  for (size_t i = 0; i < ARRAYSIZE(input); ++i) {
    input[i].type = INPUT_KEYBOARD;
    input[i].ki.wVk = keys[i];
    input[i].ki.dwFlags = (i >= 3 ? KEYEVENTF_KEYUP : 0) | (keys[i] == arrow ? KEYEVENTF_EXTENDEDKEY : 0);
  }
  return SendInput(ARRAYSIZE(input), input, sizeof(INPUT)) == ARRAYSIZE(input);
}
DragEnd drag_to_taskbar(const Str &path, POINT &release, Str &error) {
  ComPtr<IShellItem> item;
  ComPtr<IDataObject> data;
  ComPtr<IUIAutomation> uia;
  if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
      FAILED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) ||
      FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia)))) {
    error = L"Windows 无法拖动这个应用，入口仍在分组中。";
    return DragEnd::Unavailable;
  }
  ComPtr<TaskbarDrag> source;
  source.Attach(new TaskbarDrag(uia.Get()));
  DWORD effect = 0;
  HRESULT result = DoDragDrop(data.Get(), source.Get(), DROPEFFECT_LINK, &effect);
  release = source->release;
  if (source->panel)
    return DragEnd::Panel;
  if (!source->bar)
    return DragEnd::Cancel;
  hide();
  BOOL cloak = FALSE;
  DwmSetWindowAttribute(ui.hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
  if (result != DRAGDROP_S_DROP) {
    error = L"Windows 未接收这次任务栏拖放，应用仍在分组中。";
    return DragEnd::Cancel;
  }
  if (effect == DROPEFFECT_LINK) {
    const Str id = pin_identity(path);
    Str confirmedId;
    int lastIndex = -1;
    int observedIndex = -1;
    bool observedAtGap = false;
    ULONGLONG observedSince = 0;
    HWND previous = GetForegroundWindow();
    bool moved = false, verified = false;
    const auto deadline = GetTickCount64() + 2000;
    do {
      if (!IsWindow(source->bar))
        break;
      auto apps = ordered_apps(uia.Get(), source->bar);
      for (size_t i = 0; i < apps.size(); ++i) {
        if ((!id.empty() && id != apps[i].appId) ||
            (id.empty() && !source->at_slot(apps, i)))
          continue;
        const bool placed = source->at_slot(apps, i);
        // Explorer can report a temporary index while its insertion animation is running.
        // Let it finish before deciding either to remove our entry or to move its button.
        if (observedIndex != static_cast<int>(i) || observedAtGap != placed) {
          observedIndex = static_cast<int>(i);
          observedAtGap = placed;
          observedSince = GetTickCount64();
        }
        if ((!moved || placed) && GetTickCount64() - observedSince < 80)
          break;
        // During reordering only the index changes. Recheck the actual pin on arrival.
        if ((confirmedId != apps[i].appId || placed) && !pinned_launcher(apps[i].appId, path))
          continue;
        confirmedId = apps[i].appId;
        if (placed) {
          verified = true;
          break;
        }
        const int dest = source->destination(apps, id);
        HWND foreground = GetForegroundWindow();
        if (dest >= 0 && lastIndex != static_cast<int>(i) && dest != static_cast<int>(i) &&
            (foreground == previous || GetAncestor(foreground, GA_ROOT) == source->bar)) {
          lastIndex = static_cast<int>(i);
          moved |= move_focused_button(uia.Get(), source->bar, id, dest - lastIndex);
        }
        break;
      }
      if (verified)
        break;
      Sleep(moved ? 12 : 25);
    } while (GetTickCount64() < deadline);
    if (moved && IsWindow(previous) && GetAncestor(GetForegroundWindow(), GA_ROOT) == source->bar)
      SetForegroundWindow(previous);
    if (verified)
      return DragEnd::Pinned;
  }
  error = L"Windows 未确认应用已固定在松手的位置。入口仍在分组中。";
  return DragEnd::Cancel;
}
bool group_button_bounds(POINT p, const Str &expected, RECT &bounds) {
  ComPtr<IUIAutomation> uia;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
    return false;
  auto hit = button_at(uia.Get(), p);
  if (!hit || hit->id != expected)
    return false;
  bounds = hit->rect;
  return true;
}
static void post_hit(HWND h, UINT msg, Hit hit, POINT p, bool dragging = false) {
  hit.point = p;
  auto owned = std::make_unique<Hit>(std::move(hit));
  if (PostMessageW(h, msg, dragging, reinterpret_cast<LPARAM>(owned.get())))
    owned.release();
}
// The hook copies physical button edges. Shell and UI Automation calls stay off the hook thread.
struct ButtonEdges {
  unsigned presses = 0, releases = 0;
  POINT start{}, end{};
  HWND startBar{}, endRoot{};
  bool dragImage = false, cancelled = false, held = false;
};
static ButtonEdges edges;
static std::mutex edgeLock;
static HANDLE edgeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
static void record_taskbar_button(bool down, POINT point) {
  HWND root = GetAncestor(WindowFromPoint(point), GA_ROOT);
  wchar_t cls[64]{};
  GetClassNameW(root, cls, ARRAYSIZE(cls));
  {
    std::lock_guard<std::mutex> lock(edgeLock);
    if (down) {
      ++edges.presses;
      edges.start = point;
      edges.startBar = !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd") ? root : nullptr;
      edges.held = edges.startBar != nullptr;
      edges.cancelled = false;
    } else {
      if (!edges.held)
        return;
      edges.held = false;
      ++edges.releases;
      edges.end = point;
      edges.endRoot = root;
      edges.dragImage = !wcscmp(cls, L"SysDragImage");
      edges.cancelled = ((GetAsyncKeyState(VK_ESCAPE) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
    }
  }
  SetEvent(edgeEvent);
}
static LRESULT CALLBACK taskbar_input(int code, WPARAM message, LPARAM data) {
  if (code == HC_ACTION && (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP))
    record_taskbar_button(message == WM_LBUTTONDOWN, reinterpret_cast<const MSLLHOOKSTRUCT *>(data)->pt);
  return CallNextHookEx(nullptr, code, message, data);
}
// Install before the first gesture. A dedicated message loop keeps Shell/UIA calls
// and rendering out of the low-level callback's delivery path.
static std::thread inputThread;
bool start_taskbar_input() {
  HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ready)
    return false;
  bool installed = false;
  inputThread = std::thread([ready, &installed] {
    MSG msg{};
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    auto hook = SetWindowsHookExW(WH_MOUSE_LL, taskbar_input, GetModuleHandleW(nullptr), 0);
    installed = hook != nullptr;
    SetEvent(ready);
    if (hook) {
      while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        DispatchMessageW(&msg);
      UnhookWindowsHookEx(hook);
    }
  });
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
  return installed;
}
void stop_taskbar_input() {
  if (inputThread.joinable()) {
    PostThreadMessageW(GetThreadId(inputThread.native_handle()), WM_QUIT, 0, 0);
    inputThread.join();
  }
}
// Explorer can move the group button out from under the pointer during a native reorder.
// Keep its original drop location until this press ends.
struct ButtonDrag {
  Str source;
  POINT startPoint{};
  RECT sourceRect{};
  std::map<HWND, std::vector<Hit>> buttons;
  Hit target{};
  ULONGLONG entered = 0;
  bool armed = false;

  void drop(HWND h, IUIAutomation *uia, const ButtonEdges &input) {
    RECT panel{};
    if (armed && (input.endRoot == h || input.dragImage) && IsWindowVisible(h) &&
        GetWindowRect(h, &panel) && PtInRect(&panel, input.end)) {
      post_hit(h, WM_TASKBAR_DROP, target, input.end);
      return;
    }
    std::vector<HWND> destinations;
    {
      std::lock_guard<std::mutex> lock(watchLock);
      destinations = bars;
    }
    for (HWND dest : destinations) {
      RECT bounds{};
      if (!IsWindowVisible(dest) || !GetWindowRect(dest, &bounds) || !PtInRect(&bounds, input.end))
        continue;
      DWORD owner = 0, shell = 0;
      GetWindowThreadProcessId(dest, &shell);
      GetWindowThreadProcessId(input.endRoot, &owner);
      if (!input.dragImage && (!owner || owner != shell))
        continue;
      auto live = button_snapshot(uia, dest);
      auto match = group_drop_target(live, sourceRect, startPoint, input.end);
      const auto before = buttons.find(dest);
      if (!match && before != buttons.end())
        match = group_drop_target(before->second, sourceRect, startPoint, input.end);
      if (match) {
        Hit button = *match;
        button.appId = source;
        post_hit(h, WM_TASKBAR_DROP, button, input.end, true);
      }
      return;
    }
  }
  void clear_target(HWND h) {
    if (armed)
      PostMessageW(h, WM_TASKBAR_CANCEL, 0, 0);
    target = {};
    armed = false;
  }
  bool update(HWND h, HWND bar, IUIAutomation *uia, POINT p, bool down,
              HWND startBar, POINT start, const ButtonEdges *release,
              const std::vector<Hit> *beforePress) {
    if (startBar && uia) {
      // By the time UIA returns during a quick drag, Explorer may already be reporting
      // the source under the moving pointer. Prefer the layout seen before button-down.
      auto pressed = beforePress ? nullptr : button_at(uia, start, true);
      auto snapshot = beforePress ? *beforePress : button_snapshot(uia, startBar, true);
      const auto it = std::find_if(snapshot.begin(), snapshot.end(),
          [&](const Hit &b) { return PtInRect(&b.rect, start); });
      const Hit *button = pressed.get();
      if (!button && it != snapshot.end())
        button = &*it;
      if (button && !button->id.empty())
        suppress_button_hover(button->rect);
      else if (button && !button->appId.empty() && button->appId.rfind(L"BarStack.", 0) != 0) {
        source = button->appId;
        sourceRect = button->rect;
        startPoint = start;
        buttons.emplace(startBar, std::move(snapshot));
      }
    }
    if (source.empty())
      return false;
    RECT panel{};
    GetWindowRect(h, &panel);
    RECT bridge = target.rect;
    bridge.top = panel.bottom;
    const bool inPanel = armed && IsWindowVisible(h) &&
                         (PtInRect(&panel, p) || PtInRect(&bridge, p));
    bool cancelled = ((GetAsyncKeyState(VK_ESCAPE) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
    if (cancelled || !down) {
      if (!cancelled && release && !release->cancelled &&
          (abs(release->end.x - startPoint.x) >= GetSystemMetrics(SM_CXDRAG) ||
           abs(release->end.y - startPoint.y) >= GetSystemMetrics(SM_CYDRAG)))
        drop(h, uia, *release);
      clear_target(h);
      source.clear();
      buttons.clear();
      return true;
    }
    if (inPanel || (armed && PtInRect(&target.rect, p)))
      return true;
    const Hit *next = nullptr;
    if (bar) {
      if (!buttons.count(bar))
        buttons[bar] = button_snapshot(uia, bar);
      for (const auto &b : buttons.at(bar))
        if (!b.id.empty() && PtInRect(&b.rect, p)) {
          next = &b;
          break;
        }
    }
    if (armed && !next)
      return true;
    if (!next || next->id != target.id || !EqualRect(&next->rect, &target.rect)) {
      clear_target(h);
      if (next) {
        target = *next;
        entered = GetTickCount64();
      }
    } else if (GetTickCount64() - entered >= 160) {
      armed = true;
      target.appId = source;
      post_hit(h, WM_HIT, target, p);
    }
    return true;
  }
};
void watch(HWND h) {
  refresh_taskbars();
  std::vector<std::pair<Str, Str>> groups;
  for (int i = 0; i < num(L"groups"); i++)
    groups.push_back({get(L"group-id", i), get(L"group-name", i)});
  {
    std::lock_guard<std::mutex> guard(watchLock);
    identities = groups;
    guardEnabled = num(L"guard") != 0;
  }
  static bool started = false;
  if (started)
    return;
  started = true;
  std::thread([h] {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IUIAutomation> uia;
    POINT last{LONG_MIN, 0};
    ULONGLONG since = 0, retryAt = 0;
    HWND hoverBar = nullptr;
    RECT hoverButton{};
    bool sent = false;
    Str prepared;
    std::map<HWND, std::vector<Hit>> cache;
    unsigned seenGeneration = 0;
    ButtonDrag drag;
    unsigned seenPress = 0, seenRelease = 0;
    while (IsWindow(h)) {
      WaitForSingleObject(edgeEvent, drag.source.empty() ? 60 : 12);
      ButtonEdges input;
      {
        std::lock_guard<std::mutex> lock(edgeLock);
        input = edges;
      }
      const bool pressedEdge = input.presses != seenPress, releasedEdge = input.releases != seenRelease;
      seenPress = input.presses;
      seenRelease = input.releases;
      POINT p{};
      GetCursorPos(&p);
      bool dragging = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
      HWND root = GetAncestor(WindowFromPoint(p), GA_ROOT);
      HWND bar = nullptr;
      bool guard;
      {
        std::lock_guard<std::mutex> lock(watchLock);
        if (!PtInRect(&suppressedButton, p))
          SetRectEmpty(&suppressedButton);
        guard = guardEnabled;
        if (generation != seenGeneration) {
          cache.clear();
          hoverBar = nullptr;
          drag.clear_target(h);
          drag = {};
          seenGeneration = generation;
        }
        for (HWND handle : bars) {
          RECT bounds{};
          if (root == handle || (dragging && GetWindowRect(handle, &bounds) && PtInRect(&bounds, p))) {
            bar = handle;
            break;
          }
        }
      }
      // Explorer may already have replaced a taskbar before its broadcast reaches our window.
      if (!bar && root) {
        wchar_t cls[64]{};
        GetClassNameW(root, cls, ARRAYSIZE(cls));
        if (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd"))
          bar = root;
      }
      HWND startBar = pressedEdge ? input.startBar : nullptr;
      if (startBar && !uia)
        CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
      if (pressedEdge && !drag.source.empty()) {
        drag.clear_target(h);
        drag = {};
      }
      auto prior = cache.find(startBar);
      if (drag.update(h, bar, uia.Get(), p, input.held, startBar, input.start,
                      releasedEdge && !input.held ? &input : nullptr,
                      startBar == hoverBar && prior != cache.end() ? &prior->second : nullptr)) {
        hoverBar = nullptr;
        if (!dragging)
          cache.clear();
        continue;
      }
      if (!bar) {
        hoverBar = nullptr;
        continue;
      }
      if (hoverBar != bar || ((last.x != p.x || last.y != p.y) && !PtInRect(&hoverButton, p))) {
        if (!dragging)
          cache.erase(bar); // Explorer can rearrange pinned buttons between visits.
        hoverBar = bar;
        SetRectEmpty(&hoverButton);
        prepared.clear();
        since = GetTickCount64();
        retryAt = 0;
        sent = false;
      }
      last = p;
      if (sent || GetTickCount64() < retryAt)
        continue;
      if (guard && fullscreen(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST))) {
        retryAt = GetTickCount64() + 1000;
        continue;
      }
      if (!uia && FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&uia))))
        continue;
      if (!cache.count(bar))
        cache[bar] = button_snapshot(uia.Get(), bar, true);
      auto cached = [&]() -> const Hit * {
        for (const auto &entry : cache[bar])
          if (!entry.id.empty() && PtInRect(&entry.rect, p))
            return &entry;
        return nullptr;
      };
      const Hit *candidate = cached();
      if (candidate && prepared != candidate->id) {
        prepared = candidate->id;
        hoverButton = candidate->rect;
        post_hit(h, WM_PREPARE, *candidate, p);
      } else if (!candidate) {
        prepared.clear();
        for (const auto &entry : cache[bar])
          if (PtInRect(&entry.rect, p)) {
            hoverButton = entry.rect;
            break;
          }
      }
      extern int hover_delay(bool);
      if (GetTickCount64() - since < (UINT)hover_delay(dragging))
        continue;
      // Explorer's drag image can own the point. Query buttons under the taskbar HWND instead.
      if (dragging) {
        cache[bar] = button_snapshot(uia.Get(), bar, true);
        if (auto current = cached()) {
          hoverButton = current->rect;
          post_hit(h, WM_HIT, *current, p, true);
          sent = true;
        }
      } else {
        auto hit = button_at(uia.Get(), p);
        if (hit) {
          if (!candidate || candidate->id != hit->id || !EqualRect(&candidate->rect, &hit->rect))
            cache[bar] = button_snapshot(uia.Get(), bar, true);
          hoverButton = hit->rect;
          post_hit(h, WM_HIT, *hit, p);
          sent = true;
        } else {
          // Some taskbar elements have no matching ancestor at the pointer. Use fresh button bounds.
          cache[bar] = button_snapshot(uia.Get(), bar, true);
          if (auto current = cached()) {
            hoverButton = current->rect;
            post_hit(h, WM_HIT, *current, p);
            sent = true;
          } else {
            SetRectEmpty(&hoverButton);
            prepared.clear();
          }
        }
      }
      if (!sent)
        retryAt = GetTickCount64() + 1500;
    }
    uia.Reset();
    CoUninitialize();
  }).detach();
}
