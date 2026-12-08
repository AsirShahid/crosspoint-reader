#pragma once

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "components/themes/BaseTheme.h"

namespace selectionGeometry {
// Consume press edges only: display refresh can outlast the input's held-state snapshot.
inline int horizontalIndex(const int selected, const int count, const bool leftPressed, const bool rightPressed,
                           const bool readingOrderRtl = false) {
  if (count <= 0) return -1;
  const int direction = static_cast<int>(rightPressed) - static_cast<int>(leftPressed);
  return std::clamp(selected + (readingOrderRtl ? -direction : direction), 0, count - 1);
}

inline int keepVisible(const int position, const int extent, const int start, const int size) {
  return position < start ? start - position : std::min(0, start + size - position - extent);
}

inline bool atBottomEdge(const Rect safe, const int lineHeight, const int x, const int y) {
  return x >= safe.x && x < safe.x + safe.width && y >= safe.y + safe.height - lineHeight;
}

inline bool nearerWord(const Rect candidate, const Rect current, const int x, const int y) {
  const auto distance = [x, y](const Rect word) {
    return std::pair{std::abs(word.y + word.height / 2 - y), std::max({word.x - x, 0, x - (word.x + word.width)})};
  };
  return distance(candidate) < distance(current);
}

inline Rect actions(const Rect safe, const int textTop, const int height, const int gap, const int preferredWidth = 0,
                    const int anchorX = 0, const int textBottom = 0, const int wordHeight = 0, const int handleSize = 0,
                    const int firstWordY = -1) {
  const int width = preferredWidth > 0 ? std::min(safe.width, preferredWidth) : safe.width;
  int popupY = textTop - height - gap;
  if (popupY < safe.y) {
    if (textBottom > 0) {
      const int startY = firstWordY >= 0 ? firstWordY : textTop;
      popupY = startY + wordHeight + handleSize + gap;
      const int below = textBottom + handleSize + gap;
      if (popupY + height + gap > textBottom - wordHeight && below + height <= safe.y + safe.height) {
        popupY = below;
      }
      popupY = std::min(popupY, safe.y + safe.height - height);
    } else {
      popupY = safe.y;
    }
  }
  popupY = std::max(safe.y, popupY);
  return Rect{std::clamp(anchorX, safe.x, safe.x + safe.width - width), popupY, width, height};
}

inline Rect button(const Rect actions, const int index, const int padding, const int count = 3) {
  const int width = (actions.width - padding * (count + 1)) / count;
  return Rect{actions.x + padding + index * (width + padding), actions.y + padding, width,
              actions.height - padding * 2};
}

inline bool contains(const Rect rect, const int x, const int y) {
  return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
}

inline int actionAt(const Rect actions, const int padding, const int x, const int y, const int count = 3) {
  for (int i = 0; i < count; ++i) {
    if (contains(button(actions, i, padding, count), x, y)) return i;
  }
  return -1;
}

// FORK CHANGE: the area that takes a press on a selection handle. A drawn handle is 24 px, about 3 mm on a
// 219 ppi panel and a third of a fingertip, so presses that land beside it missed and, on release, read as a
// tap outside the selection that dismissed it. The handle keeps its drawn size; only the area that accepts a
// press grows, to a `minSize` square around the handle's centre joined to the end word it belongs to.
inline Rect handleHitArea(const Rect handle, const Rect word, const int minSize) {
  const int width = std::max(handle.width, minSize);
  const int height = std::max(handle.height, minSize);
  const int squareX = handle.x + handle.width / 2 - width / 2;
  const int squareY = handle.y + handle.height / 2 - height / 2;
  const int left = std::min(squareX, word.x);
  const int top = std::min(squareY, word.y);
  const int right = std::max(squareX + width, word.x + word.width);
  const int bottom = std::max(squareY + height, word.y + word.height);
  return Rect{left, top, right - left, bottom - top};
}

// FORK CHANGE: which end a press grabs: 0 for the start, 1 for the end, -1 for neither. The two areas overlap
// on a one- or two-word selection; the handle whose centre is nearer the press wins there. An empty area (an
// end on another page) never matches.
inline int nearerHandle(const Rect startArea, const Rect startHandle, const Rect endArea, const Rect endHandle,
                        const int x, const int y) {
  const bool inStart = contains(startArea, x, y);
  const bool inEnd = contains(endArea, x, y);
  if (inStart != inEnd) return inStart ? 0 : 1;
  if (!inStart) return -1;
  const auto distance = [x, y](const Rect handle) {
    const int dx = handle.x + handle.width / 2 - x;
    const int dy = handle.y + handle.height / 2 - y;
    return dx * dx + dy * dy;
  };
  return distance(startHandle) <= distance(endHandle) ? 0 : 1;
}
}  // namespace selectionGeometry
