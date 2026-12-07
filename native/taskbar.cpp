#include "platform.h"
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
    if (apps && hit.id.empty() && id && wcsncmp(id, L"Appid: ", 7) == 0 &&
        wcsncmp(id + 7, L"BarStack.", 9) != 0)
      hit.appId = id + 7;
    SysFreeString(id);
    SysFreeString(name);
    if ((!hit.id.empty() || !hit.appId.empty()) && SUCCEEDED(element->get_CachedBoundingRectangle(&hit.rect)) &&
        hit.rect.right > hit.rect.left)
      result.push_back(hit);
  }
  return result;
}
static std::unique_ptr<Hit> group_at(IUIAutomation *uia, POINT p) {
  ComPtr<IUIAutomationElement> element;
  if (FAILED(uia->ElementFromPoint(p, &element)))
    return {};
  ComPtr<IUIAutomationTreeWalker> walker;
  uia->get_ControlViewWalker(&walker);
  for (int depth = 0; element && depth < 6; depth++) {
    BSTR name = nullptr, automation = nullptr;
    CONTROLTYPEID type = 0;
    element->get_CurrentAutomationId(&automation);
    element->get_CurrentName(&name);
    element->get_CurrentControlType(&type);
    Str a = automation ? automation : L"", n = name ? name : L"";
    SysFreeString(automation);
    SysFreeString(name);
    Str matched = match_group(a, type == UIA_ButtonControlTypeId ? n : L"");
    if (!matched.empty()) {
      auto hit = std::make_unique<Hit>();
      hit->id = matched;
      hit->point = p;
      if (SUCCEEDED(element->get_CurrentBoundingRectangle(&hit->rect)) && PtInRect(&hit->rect, p))
        return hit;
    }
    ComPtr<IUIAutomationElement> parent;
    if (!walker || FAILED(walker->GetParentElement(element.Get(), &parent)))
      break;
    element = parent;
  }
  return {};
}
bool group_button_bounds(POINT p, const Str &expected, RECT &bounds) {
  ComPtr<IUIAutomation> uia;
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))))
    return false;
  auto hit = group_at(uia.Get(), p);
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
// Explorer can move the group button out from under the pointer during a native reorder.
// Keep its original drop location until this press ends.
struct ButtonDrag {
  Str source;
  std::map<HWND, std::vector<Hit>> buttons;
  Hit target{};
  ULONGLONG entered = 0;
  bool armed = false;

  void clear_target(HWND h) {
    if (armed)
      PostMessageW(h, WM_TASKBAR_CANCEL, 0, 0);
    target = {};
    armed = false;
  }
  bool update(HWND h, HWND bar, IUIAutomation *uia, POINT p, POINT previous, bool down, bool pressed) {
    if (pressed && bar && uia && GetAncestor(WindowFromPoint(p), GA_ROOT) == bar) {
      auto snapshot = button_snapshot(uia, bar, true);
      for (const auto &b : snapshot) {
        if (!b.id.empty() && PtInRect(&b.rect, p)) {
          // Let the shortcut handle this press, even if it lasts longer than the hover delay.
          suppress_button_hover(b.rect);
          break;
        }
        if (!b.appId.empty() && PtInRect(&b.rect, p) && PtInRect(&b.rect, previous)) {
          source = b.appId;
          break;
        }
      }
      if (!source.empty())
        buttons.emplace(bar, std::move(snapshot));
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
      if (!cancelled && armed && ((inPanel && PtInRect(&panel, p)) || PtInRect(&target.rect, p)))
        post_hit(h, WM_TASKBAR_DROP, target, p);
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
    if (!next || next->id != target.id || !EqualRect(&next->rect, &target.rect)) {
      clear_target(h);
      if (next) {
        target = *next;
        entered = GetTickCount64();
      }
    } else if (GetTickCount64() - entered >= 250) {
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
    POINT previous{LONG_MIN, LONG_MIN};
    bool wasDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    while (IsWindow(h)) {
      Sleep(drag.source.empty() ? 60 : 16);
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
      bool pressed = dragging && !wasDown;
      wasDown = dragging;
      if (pressed && bar && !uia)
        CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
      POINT before = previous;
      previous = p;
      if (drag.update(h, bar, uia.Get(), p, before, dragging, pressed)) {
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
        if (hoverBar != bar)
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
        cache[bar] = button_snapshot(uia.Get(), bar);
      auto cached = [&]() -> const Hit * {
        for (const auto &entry : cache[bar])
          if (PtInRect(&entry.rect, p))
            return &entry;
        return nullptr;
      };
      const Hit *candidate = cached();
      if (candidate && prepared != candidate->id) {
        prepared = candidate->id;
        hoverButton = candidate->rect;
        post_hit(h, WM_PREPARE, *candidate, p);
      } else if (!candidate)
        prepared.clear();
      extern int hover_delay(bool);
      if (GetTickCount64() - since < (UINT)hover_delay(dragging))
        continue;
      // Explorer's drag image can own the point. Query buttons under the taskbar HWND instead.
      if (dragging) {
        cache[bar] = button_snapshot(uia.Get(), bar);
        if (auto current = cached()) {
          hoverButton = current->rect;
          post_hit(h, WM_HIT, *current, p, true);
          sent = true;
        }
      } else {
        auto hit = group_at(uia.Get(), p);
        if (hit) {
          if (!candidate || candidate->id != hit->id || !EqualRect(&candidate->rect, &hit->rect))
            cache[bar] = button_snapshot(uia.Get(), bar);
          hoverButton = hit->rect;
          post_hit(h, WM_HIT, *hit, p);
          sent = true;
        } else {
          // Some taskbar elements have no matching ancestor at the pointer. Use fresh button bounds.
          cache[bar] = button_snapshot(uia.Get(), bar);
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
