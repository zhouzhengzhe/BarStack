#pragma once
#include "platform.h"

// A drag keeps the grab offset: the icon can cover the group while the pointer
// is still in the neighbouring slot. Scale that offset on the receiving display.
inline const Hit *group_drop_target(const std::vector<Hit> &buttons, RECT source, POINT start, POINT end) {
  const LONG sourceWidth = source.right - source.left;
  if (sourceWidth <= 0)
    return nullptr;
  const Hit *best = nullptr;
  LONG bestDistance = LONG_MAX;
  for (const auto &button : buttons) {
    const RECT &r = button.rect;
    if (button.id.empty() || end.y < r.top || end.y >= r.bottom)
      continue;
    if (PtInRect(&r, end))
      return &button;
    const LONG width = r.right - r.left;
    const LONG grabOffset = start.x - (source.left + sourceWidth / 2);
    const LONG center = end.x - MulDiv(grabOffset, width, sourceWidth);
    const LONG groupCenter = r.left + width / 2;
    const LONG iconDistance = abs(center - groupCenter);
    const LONG pointerDistance = abs(end.x - groupCenter);
    const LONG distance = std::min(iconDistance, pointerDistance);
    // Standard Explorer buttons paint a 24 px glyph in a 44 px slot at 100%.
    // Two centred glyphs start overlapping when their centres are one glyph width apart.
    // During Explorer's insertion animation its reported slot edge can drift a few pixels.
    const LONG edgeTolerance = std::max<LONG>(1, MulDiv(width, 3, 44));
    if ((iconDistance < MulDiv(width, 24, 44) || pointerDistance <= width / 2 + edgeTolerance) &&
        distance < bestDistance) {
      best = &button;
      bestDistance = distance;
    }
  }
  return best;
}

// All rectangles and the release point are in physical desktop pixels on the same taskbar.
inline int insertion_gap(const std::vector<Hit> &apps, POINT p) {
  // Explorer also accepts the blank insertion slot just past its last button.
  if (!apps.empty()) {
    const RECT &last = apps.back().rect;
    if (p.y >= last.top && p.y < last.bottom && p.x >= last.right &&
        p.x < last.right + (last.right - last.left))
      return static_cast<int>(apps.size());
  }
  for (size_t i = 0; i < apps.size(); ++i) {
    const RECT &r = apps[i].rect;
    if (p.y < r.top || p.y >= r.bottom)
      continue;
    const LONG margin = std::max<LONG>(2, (r.right - r.left) / 3);
    if (p.x >= r.left && p.x < r.right)
      return static_cast<int>(i) + (p.x - r.left >= (r.right - r.left) / 2);
    if (i && p.x < r.left && p.x >= apps[i - 1].rect.right &&
        r.left - apps[i - 1].rect.right <= margin)
      return static_cast<int>(i);
  }
  return -1;
}

// A running application may already occupy one side of the user's chosen gap.
inline bool at_requested_gap(const std::vector<Hit> &before, size_t gap,
                             const std::vector<Hit> &after, size_t index) {
  const auto &id = after[index].appId;
  size_t left = gap, right = gap;
  if (left && before[left - 1].appId == id)
    --left;
  if (right < before.size() && before[right].appId == id)
    ++right;
  return (left ? index && before[left - 1].appId == after[index - 1].appId : index == 0) &&
         (right < before.size() ? index + 1 < after.size() && before[right].appId == after[index + 1].appId
                                : index + 1 == after.size());
}

// Reorder only when every other app is still in its original relative position.
inline int expected_index(const std::vector<Hit> &before, size_t gap, const std::vector<Hit> &after,
                          const Str &id) {
  size_t next = 0;
  int result = 0;
  for (size_t i = 0; i < before.size(); ++i) {
    if (before[i].appId == id)
      continue;
    if (next < after.size() && after[next].appId == id)
      ++next;
    if (next >= after.size() || after[next++].appId != before[i].appId)
      return -1;
    if (i < gap)
      ++result;
  }
  if (next < after.size() && after[next].appId == id)
    ++next;
  return next == after.size() && std::count_if(after.begin(), after.end(),
      [&](const Hit &h) { return h.appId == id; }) == 1 ? result : -1;
}
