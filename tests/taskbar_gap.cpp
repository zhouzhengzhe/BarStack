#include "../native/taskbar_gap.h"
#include <cassert>
#include <cstdio>

int main() {
  for (int scale : {100, 125, 150, 200}) {
    for (POINT origin : {POINT{800, 1032}, POINT{-1600, 300}, POINT{240, -52}}) {
      LONG width = 44 * scale / 100, height = 48 * scale / 100;
      LONG x = origin.x, y = origin.y;
      std::vector<Hit> apps(2);
      apps[0].rect = {x, y, x + width, y + height};
      apps[1].rect = {x + width + 2, y, x + 2 * width + 2, y + height};
      assert(insertion_gap(apps, {x + width, y + height / 2}) == 1);
      assert(insertion_gap(apps, {x + width - 2, y + 2}) == 1);
      assert(insertion_gap(apps, {x + width + 3, y + 2}) == 1);
      assert(insertion_gap(apps, {x + width / 2 - 1, y + 2}) == 0);
      assert(insertion_gap(apps, {x + width / 2, y + 2}) == 1);
      assert(insertion_gap(apps, {x + width, y - 1}) == -1);
      assert(insertion_gap(apps, {x + width, y + height}) == -1);
      assert(insertion_gap(apps, {apps.back().rect.right + width / 2, y + 2}) == 2);
      assert(insertion_gap(apps, {apps.back().rect.right + width, y + 2}) == -1);
      assert(insertion_gap({}, origin) == -1);
      apps[0].id = L"daily";
      const LONG mid = y + height / 2;
      const POINT grab{apps[1].rect.right - 2, mid};
      assert(group_drop_target(apps, apps[1].rect, grab, {apps[0].rect.right + 2, mid}) == &apps[0]);
      assert(!group_drop_target(apps, apps[1].rect, grab, grab));
      assert(!group_drop_target(apps, apps[1].rect, grab, {x, y - 1}));
      const POINT centered{apps[1].rect.left + width / 2, mid};
      assert(group_drop_target(apps, apps[1].rect, centered, {apps[0].rect.right + 1, mid}) == &apps[0]);
      assert(!group_drop_target(apps, apps[1].rect, centered, centered));
    }
  }
  std::vector<Hit> apps(3);
  apps[0].appId = L"A";
  apps[1].appId = L"Running";
  apps[2].appId = L"B";
  assert(at_requested_gap(apps, 1, apps, 1));
  assert(at_requested_gap(apps, 2, apps, 1));
  assert(!at_requested_gap(apps, 3, apps, 1));
  assert(expected_index(apps, 3, apps, L"Running") == 2);
  auto changed = apps;
  std::swap(changed.front(), changed.back());
  assert(expected_index(apps, 3, changed, L"Running") == -1);
  std::puts("PASS taskbar insertion geometry and existing running buttons");
}
