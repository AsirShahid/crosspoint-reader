"""Press and release orders for the Power + side button shortcuts (src/util/ButtonComboInput.h)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

harness = r"""
#include <cassert>
#include <cstdint>

#include "util/ButtonComboInput.h"

namespace {
constexpr uint8_t NONE = 0, SHOT = 1, BOOKMARK = 4;
using Frame = ButtonComboInput::Frame;

Frame frame(bool power, bool up, bool down, bool released = false) {
  Frame f;
  f.power = power;
  f.up = up;
  f.down = down;
  f.released = released;
  return f;
}
}  // namespace

int main() {
  // Default assignment: Down takes a screenshot, Up is not a shortcut.
  {
    ButtonComboInput combo;
    uint32_t now = 1000;
    // Power alone, then Power + Up: nothing claims the buttons, so sleep and page turns still work.
    auto r = combo.update(now++, frame(true, false, false), NONE, SHOT);
    assert(!r.active && !r.swallow && r.started == NONE && r.finished == NONE);
    r = combo.update(now++, frame(true, true, false), NONE, SHOT);
    assert(!r.active && !r.swallow && r.started == NONE && r.finished == NONE);
    r = combo.update(now++, frame(false, false, false, true), NONE, SHOT);
    assert(!r.active && !r.swallow);

    // Power, then Down: starts once, and every frame is swallowed while both are held.
    r = combo.update(now++, frame(true, false, false), NONE, SHOT);
    assert(!r.active);
    r = combo.update(now++, frame(true, false, true), NONE, SHOT);
    assert(r.active && r.swallow && r.started == SHOT && r.finished == NONE);
    for (int i = 0; i < 50; ++i) {
      r = combo.update(now++, frame(true, false, true), NONE, SHOT);
      assert(r.active && r.swallow && r.started == NONE && r.finished == NONE);
    }
    // Down comes up first (its release is swallowed), pressed again: no second screenshot.
    r = combo.update(now++, frame(true, false, false, true), NONE, SHOT);
    assert(r.active && r.swallow && r.started == NONE && r.finished == NONE);
    r = combo.update(now++, frame(true, false, true), NONE, SHOT);
    assert(r.active && r.swallow && r.started == NONE);
    r = combo.update(now++, frame(true, false, false, true), NONE, SHOT);
    assert(r.active && r.swallow && r.started == NONE);
    // Power comes up: finished, and that release frame is swallowed too (no power click, no sleep).
    r = combo.update(now++, frame(false, false, false, true), NONE, SHOT);
    assert(r.active && r.swallow && r.started == NONE && r.finished == SHOT);
    // Back to normal.
    r = combo.update(now++, frame(false, false, false), NONE, SHOT);
    assert(!r.active && !r.swallow && r.started == NONE && r.finished == NONE);
    // A side button alone is never a shortcut.
    r = combo.update(now++, frame(false, false, true), NONE, SHOT);
    assert(!r.active && !r.swallow);
    r = combo.update(now++, frame(false, false, false, true), NONE, SHOT);
    assert(!r.active && !r.swallow);
  }

  // Side button first, then Power: starts when both are down.
  {
    ButtonComboInput combo;
    uint32_t now = 5000;
    auto r = combo.update(now++, frame(false, true, false), BOOKMARK, SHOT);
    assert(!r.active && r.started == NONE);
    r = combo.update(now++, frame(true, true, false), BOOKMARK, SHOT);
    assert(r.active && r.swallow && r.started == BOOKMARK);
    // Power comes up first and Up stays down: wait for it, swallowing, then finish on its release.
    r = combo.update(now++, frame(false, true, false, true), BOOKMARK, SHOT);
    assert(r.active && r.swallow && r.finished == NONE);
    for (int i = 0; i < 300; ++i) {
      r = combo.update(now++, frame(false, true, false), BOOKMARK, SHOT);
      assert(r.active && r.swallow && r.finished == NONE);
    }
    r = combo.update(now++, frame(false, false, false, true), BOOKMARK, SHOT);
    assert(r.active && r.swallow && r.finished == BOOKMARK && r.started == NONE);
    r = combo.update(now++, frame(false, false, false), BOOKMARK, SHOT);
    assert(!r.active && !r.swallow && r.finished == NONE);
    // The next press starts a new one.
    r = combo.update(now++, frame(true, false, true), BOOKMARK, SHOT);
    assert(r.started == SHOT);
    r = combo.update(now++, frame(false, false, false, true), BOOKMARK, SHOT);
    assert(r.finished == SHOT && r.swallow);
  }

  // A side button that never comes up cannot hold the loop: give up after the wait.
  {
    ButtonComboInput combo;
    uint32_t now = 0xFFFFFF00u;  // the clock wraps during the wait
    auto r = combo.update(now, frame(true, true, false), BOOKMARK, NONE);
    assert(r.started == BOOKMARK);
    r = combo.update(now += 10, frame(false, true, false, true), BOOKMARK, NONE);
    assert(r.active && r.swallow && r.finished == NONE);
    r = combo.update(now += ButtonComboInput::SIDE_RELEASE_WAIT_MS - 1, frame(false, true, false), BOOKMARK, NONE);
    assert(r.active && r.swallow && r.finished == NONE);
    r = combo.update(now += 1, frame(false, true, false), BOOKMARK, NONE);
    assert(r.active && !r.swallow && r.finished == BOOKMARK);
    r = combo.update(now += 1, frame(false, true, false), BOOKMARK, NONE);
    assert(!r.active && !r.swallow && r.finished == NONE);
  }

  // Both side buttons: Down wins when it is assigned, otherwise Up's action runs. One action per
  // press of Power, even when the finger slides to the other side button.
  {
    ButtonComboInput combo;
    uint32_t now = 100;
    auto r = combo.update(now++, frame(true, true, true), BOOKMARK, SHOT);
    assert(r.started == SHOT);
    r = combo.update(now++, frame(true, true, false, true), BOOKMARK, SHOT);
    assert(r.active && r.swallow && r.started == NONE);
    r = combo.update(now++, frame(false, false, false, true), BOOKMARK, SHOT);
    assert(r.finished == SHOT);

    ButtonComboInput upOnly;
    r = upOnly.update(now++, frame(true, true, true), BOOKMARK, NONE);
    assert(r.started == BOOKMARK);
    r = upOnly.update(now++, frame(false, false, false, true), BOOKMARK, NONE);
    assert(r.finished == BOOKMARK && r.swallow);
  }

  // Both unassigned: the class never claims anything.
  {
    ButtonComboInput combo;
    uint32_t now = 1;
    for (int i = 0; i < 20; ++i) {
      const auto r = combo.update(now++, frame(true, i % 2 == 0, i % 3 == 0, i % 5 == 0), NONE, NONE);
      assert(!r.active && !r.swallow && r.started == NONE && r.finished == NONE);
    }
  }

  // The assignment changes while a shortcut is held (the setting is edited with the buttons): the
  // action that started is the one that finishes.
  {
    ButtonComboInput combo;
    uint32_t now = 1;
    auto r = combo.update(now++, frame(true, false, true), NONE, BOOKMARK);
    assert(r.started == BOOKMARK);
    r = combo.update(now++, frame(true, false, true), NONE, NONE);
    assert(r.active && r.swallow && r.started == NONE);
    r = combo.update(now++, frame(false, false, false, true), NONE, NONE);
    assert(r.finished == BOOKMARK && r.swallow);
  }
  return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="button-combo-input-") as directory:
    path = Path(directory)
    (path / "test.cpp").write_text(harness)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "src"),
                    str(path / "test.cpp"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("Button shortcut input tests passed")
