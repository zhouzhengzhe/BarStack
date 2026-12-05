#include "platform.h"
#include <UIAutomation.h>
#include <mutex>
#include <thread>
#include <map>
static std::mutex watchLock;
struct Bar {
  HWND hwnd;
  RECT rect;
};
static std::vector<Bar> bars;
static unsigned generation = 0;
static bool guardEnabled = true;
void refresh_taskbars() {
  std::vector<Bar> found;
  for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
    HWND bar = nullptr;
    while ((bar = FindWindowExW(nullptr, bar, cls, nullptr))) {
      RECT r{};
      if (GetWindowRect(bar, &r))
        found.push_back({bar, r});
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
static std::vector<Hit> button_snapshot(IUIAutomation *uia, HWND bar) {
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
    SysFreeString(id);
    SysFreeString(name);
    if (!hit.id.empty() && SUCCEEDED(element->get_CachedBoundingRectangle(&hit.rect)) &&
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
    ULONGLONG since = 0;
    bool sent = false;
    Str prepared;
    std::map<HWND, std::vector<Hit>> cache;
    unsigned seenGeneration = 0;
    while (IsWindow(h)) {
      Sleep(60);
      POINT p{};
      GetCursorPos(&p);
      HWND bar = nullptr;
      bool guard;
      {
        std::lock_guard<std::mutex> lock(watchLock);
        guard = guardEnabled;
        if (generation != seenGeneration) {
          cache.clear();
          seenGeneration = generation;
        }
        for (const auto &b : bars)
          if (PtInRect(&b.rect, p)) {
            bar = b.hwnd;
            break;
          }
      }
      if (!bar) {
        sent = false;
        last.x = LONG_MIN;
        prepared.clear();
        continue;
      }
      bool dragging = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
      if (last.x != p.x || last.y != p.y) {
        last = p;
        since = GetTickCount64();
        sent = false;
      }
      if (sent)
        continue;
      if (!dragging && GetAncestor(WindowFromPoint(p), GA_ROOT) != bar)
        continue;
      if (guard && fullscreen(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST))) {
        sent = true;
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
      auto post = [&](UINT msg, const Hit &entry) {
        auto hit = std::make_unique<Hit>(entry);
        hit->point = p;
        if (PostMessageW(h, msg, 0, (LPARAM)hit.get()))
          hit.release();
      };
      const Hit *candidate = cached();
      if (candidate && prepared != candidate->id) {
        prepared = candidate->id;
        post(WM_PREPARE, *candidate);
      } else if (!candidate)
        prepared.clear();
      extern int hover_delay(bool);
      if (GetTickCount64() - since < (UINT)hover_delay(dragging))
        continue;
      sent = true;
      // Explorer's drag image can own the point. Query buttons under the taskbar HWND instead.
      if (dragging) {
        cache[bar] = button_snapshot(uia.Get(), bar);
        if (auto current = cached())
          post(WM_HIT, *current);
      } else {
        auto hit = group_at(uia.Get(), p);
        if (hit) {
          if (!candidate || candidate->id != hit->id || !EqualRect(&candidate->rect, &hit->rect))
            cache[bar] = button_snapshot(uia.Get(), bar);
          post(WM_HIT, *hit);
        } else if (candidate)
          cache.erase(bar);
      }
    }
    uia.Reset();
    CoUninitialize();
  }).detach();
}
