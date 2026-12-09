"""Run with python3 test/test_side_pair_input.py (requires a host C++ compiler).

FORK CHANGE: the Hold Side Up + Down shortcut (src/util/SidePairInput.h). Compiles the state machine against a
scripted pair of side buttons sampled every 10 ms, the way loop() samples them, and a reader that turns a page on
every press it is shown (the default) or on every release it is not kept from. Then checks the wiring in
main.cpp, MappedInputManager and the settings in the sources they live in.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

harness = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "util/SidePairInput.h"

namespace {
constexpr uint8_t NONE = 0, SHOT = 1, REFRESH = 2, BOOKMARK = 4;
constexpr uint32_t STEP = 10;  // loop() period while awake

// When each button goes down and comes up again (ms from the start); -1 means never.
struct Script {
  int upDown = -1, upUp = -1, downDown = -1, downUp = -1;
  int powerDown = -1, powerUp = -1;
};

struct Outcome {
  int pressTurns = 0;    // pages a press-mode reader turned
  int releaseTurns = 0;  // pages a release-mode reader turned
  int started = 0, finished = 0;
  uint8_t startedAction = NONE, finishedAction = NONE;
  int startedAt = -1;
  int firstTurnAt = -1;  // when the press-mode reader first saw a press
  int swallowedFrames = 0;
};

bool held(int down, int up, int t) { return down >= 0 && t >= down && (up < 0 || t < up); }

Outcome run(const Script& s, uint8_t action, int until = 3000) {
  SidePairInput pair;
  Outcome o;
  bool upWas = false, downWas = false;
  for (int t = 0; t <= until; t += STEP) {
    SidePairInput::Frame f;
    f.power = held(s.powerDown, s.powerUp, t);
    f.up = held(s.upDown, s.upUp, t);
    f.down = held(s.downDown, s.downUp, t);
    f.upPressed = f.up && !upWas;
    f.downPressed = f.down && !downWas;
    const bool upReleased = !f.up && upWas, downReleased = !f.down && downWas;
    f.released = upReleased || downReleased;
    upWas = f.up;
    downWas = f.down;
    const auto r = pair.update(1000 + t, f, action);
    if (r.started) {
      ++o.started;
      o.startedAction = r.started;
      o.startedAt = t;
    }
    if (r.finished) {
      ++o.finished;
      o.finishedAction = r.finished;
    }
    if (r.swallow) {
      ++o.swallowedFrames;
      continue;  // loop() returns before any screen runs
    }
    // What MappedInputManager hands a screen in this frame.
    const bool upPress = r.deliverUpPress || (f.upPressed && !r.maskUpPress);
    const bool downPress = r.deliverDownPress || (f.downPressed && !r.maskDownPress);
    const int presses = (upPress ? 1 : 0) + (downPress ? 1 : 0);
    if (presses && o.firstTurnAt < 0) o.firstTurnAt = t;
    o.pressTurns += presses;
    o.releaseTurns += (upReleased ? 1 : 0) + (downReleased ? 1 : 0);
  }
  return o;
}
}  // namespace

int main() {
  // 1. A quick tap of one button turns exactly one page, a little late (never more than the wait).
  for (uint8_t action : {REFRESH, BOOKMARK}) {
    Script s;
    s.downDown = 100;
    s.downUp = 130;
    const auto o = run(s, action);
    assert(o.pressTurns == 1 && o.releaseTurns == 1 && o.started == 0 && o.finished == 0);
    assert(o.firstTurnAt >= 100 && o.firstTurnAt <= 130);
  }
  // 2. A held single press is handed on once the wait is over, and only once.
  {
    Script s;
    s.upDown = 100;
    s.upUp = 1500;
    const auto o = run(s, REFRESH);
    assert(o.pressTurns == 1 && o.started == 0 && o.swallowedFrames == 0);
    assert(o.firstTurnAt >= 100 + (int)SidePairInput::PAIR_WAIT_MS && o.firstTurnAt <= 100 + (int)SidePairInput::PAIR_WAIT_MS + (int)STEP);
  }
  // 3. Both pressed together and held: no page turns either way, the refresh fires once at the hold time, while
  //    still held, and the release frames are swallowed.
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.upUp = s.downUp = 900;
    const auto o = run(s, REFRESH);
    assert(o.pressTurns == 0 && o.releaseTurns == 0);
    assert(o.started == 1 && o.startedAction == REFRESH && o.finished == 1 && o.finishedAction == REFRESH);
    assert(o.startedAt >= 100 + (int)SidePairInput::PAIR_HOLD_MS && o.startedAt < 900);
  }
  // 4. Thumbs a little apart (the second within the wait), either order: still no page turn.
  for (int gap : {10, 30, 50}) {
    for (bool upFirst : {true, false}) {
      Script s;
      (upFirst ? s.upDown : s.downDown) = 100;
      (upFirst ? s.downDown : s.upDown) = 100 + gap;
      s.upUp = upFirst ? 800 : 820;
      s.downUp = upFirst ? 830 : 800;
      const auto o = run(s, REFRESH);
      assert(o.pressTurns == 0 && o.releaseTurns == 0 && o.started == 1);
    }
  }
  // 5. Too far apart: the first press already counted as a page turn (and is not taken back); the pair still
  //    forms and refreshes.
  {
    Script s;
    s.upDown = 100;
    s.downDown = 100 + SidePairInput::PAIR_WAIT_MS + 40;
    s.upUp = s.downUp = 900;
    const auto o = run(s, REFRESH);
    assert(o.pressTurns == 1 && o.releaseTurns == 0 && o.started == 1);
  }
  // 6. Let go before the hold time: nothing at all, and the next lone press works normally.
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.downUp = 300;
    s.upUp = 450;
    auto o = run(s, REFRESH, 600);
    assert(o.pressTurns == 0 && o.releaseTurns == 0 && o.started == 0 && o.finished == 0);
    // Same pair, then a lone tap afterwards: one page.
    SidePairInput pair;
    uint32_t t = 1000;
    SidePairInput::Frame f;
    f.up = f.down = f.upPressed = f.downPressed = true;
    assert(pair.update(t, f, REFRESH).swallow);
    f = {};
    f.released = true;
    t += 200;
    assert(pair.update(t, f, REFRESH).swallow);  // the last release frame is the pair's
    f = {};
    f.down = f.downPressed = true;
    t += 100;
    auto r = pair.update(t, f, REFRESH);
    assert(r.maskDownPress && !r.swallow);
    f.downPressed = false;
    t += SidePairInput::PAIR_WAIT_MS;
    r = pair.update(t, f, REFRESH);
    assert(r.deliverDownPress && !r.swallow);
  }
  // 7. Held long: one refresh, not one per hold period.
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.upUp = s.downUp = 2900;
    const auto o = run(s, REFRESH, 3000);
    assert(o.started == 1 && o.finished == 1 && o.pressTurns == 0 && o.releaseTurns == 0);
  }
  // 8. Other actions report the same way; main.cpp decides which run at the start and which at the end.
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.upUp = s.downUp = 800;
    const auto o = run(s, BOOKMARK);
    assert(o.startedAction == BOOKMARK && o.finishedAction == BOOKMARK && o.pressTurns == 0);
  }
  // 9. Not assigned: the buttons are left exactly alone (no wait, no swallowing, no action).
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.upUp = s.downUp = 900;
    const auto o = run(s, NONE);
    assert(o.pressTurns == 2 && o.releaseTurns == 2 && o.started == 0 && o.swallowedFrames == 0);
    assert(o.firstTurnAt == 100);
  }
  // 10. Power held (its own shortcuts own the side buttons): no wait and no pair.
  {
    Script s;
    s.powerDown = 50;
    s.powerUp = 1000;
    s.upDown = s.downDown = 100;
    s.upUp = s.downUp = 900;
    const auto o = run(s, REFRESH);
    assert(o.started == 0 && o.swallowedFrames == 0 && o.firstTurnAt == 100);
  }
  // 11. Power pressed while a side press waits: the press is handed on at once, not dropped.
  {
    Script s;
    s.downDown = 100;
    s.powerDown = 120;
    s.downUp = 400;
    s.powerUp = 500;
    const auto o = run(s, REFRESH);
    assert(o.pressTurns == 1 && o.firstTurnAt == 120 && o.started == 0);
  }
  // 12. One button stays down after the pair: its release is swallowed, but only for RELEASE_WAIT_MS.
  {
    Script s;
    s.upDown = s.downDown = 100;
    s.downUp = 700;
    s.upUp = 700 + SidePairInput::RELEASE_WAIT_MS + 500;
    const auto o = run(s, REFRESH, 4000);
    assert(o.started == 1 && o.pressTurns == 0);
    assert(o.releaseTurns == 1);  // the late release is the user's again
    assert(o.swallowedFrames < (int)((600 + SidePairInput::RELEASE_WAIT_MS) / STEP) + 5);
  }
  std::puts("side pair ok");
  return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "side_pair.cpp"
    cpp.write_text(harness)
    exe = Path(tmp) / "side_pair"
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "src"), str(cpp), "-o",
                    str(exe)], check=True)
    # stderr is left alone, so a failed assertion names its line.
    out = subprocess.run([str(exe)], check=True, stdout=subprocess.PIPE, text=True).stdout
    assert "side pair ok" in out


def block(text, signature):
    start = text.index(signature)
    line_start = text.rfind("\n", 0, start) + 1
    depth = 0
    for i in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[line_start:i + 1]
    raise ValueError(signature)


main = (ROOT / "src/main.cpp").read_text()
mapped = (ROOT / "src/MappedInputManager.cpp").read_text()
mapped_h = (ROOT / "src/MappedInputManager.h").read_text()
settings_h = (ROOT / "src/CrossPointSettings.h").read_text()
settings = (ROOT / "src/CrossPointSettings.cpp").read_text()
settings_list = (ROOT / "src/SettingsList.cpp").read_text()
settings_activity = (ROOT / "src/activities/settings/SettingsActivity.cpp").read_text()
english = (ROOT / "lib/I18n/translations/english.yaml").read_text()

loop = block(main, "void loop()")
# The pair runs every frame, before the screens: its gate is set, its swallow returns before activityManager.loop().
pair_at = loop.index("sidePair.update(")
gate_at = loop.index("mappedInputManager.setSidePressGate(")
swallow_at = loop.index("if (combo.swallow || pair.swallow) return;")
screens_at = loop.rindex("activityManager.loop();")
assert pair_at < gate_at < swallow_at < screens_at
# Not while a Power shortcut owns the buttons.
assert re.search(r"sidePair\.update\(millis\(\), pairFrame,\s*combo\.active \?", loop)
# Refresh runs the same manual refresh as every other trigger, at the start of the hold; a screenshot too.
started = loop[gate_at:swallow_at]
assert "pair.started == CrossPointSettings::COMBO_REFRESH" in started and "manualScreenRefresh();" in started
assert "pair.started == CrossPointSettings::COMBO_SCREENSHOT" in started
assert "pair.finished != CrossPointSettings::COMBO_REFRESH" in started
refresh = block(main, "static void manualScreenRefresh()")
assert "activityManager.handleForcedRefresh()" in refresh and "HALF_REFRESH" in refresh
assert loop.count("manualScreenRefresh();") == 2  # the pair, and the power click / home button path

# The gate: per frame, presses only, physical side buttons only.
update = block(mapped, "void MappedInputManager::update(")
assert update.index("gpio.update();") < update.index("sidePressMask = sidePressDeliver = 0;")
read = block(mapped, "bool MappedInputManager::readButton(")
assert "fn == &HalGPIO::wasPressed" in read and "HalGPIO::BTN_UP" in read and "HalGPIO::BTN_DOWN" in read
assert read.index("sidePressDeliver & bit") < read.index("sidePressMask & bit") < read.index("return (gpio.*fn)")
assert "void setSidePressGate(" in mapped_h

# The setting: Refresh Screen by default, persisted, in Controls > Side buttons, with its label.
assert "uint8_t comboUpDown = COMBO_REFRESH;" in settings_h
assert 'doc["comboUpDown"] = comboUpDown;' in settings
assert re.search(r'comboUpDown =\s*clamp\(doc\["comboUpDown"\] \| \(uint8_t\)COMBO_REFRESH', settings)
assert 'buildButtonComboSetting(StrId::STR_COMBO_UP_DOWN, &CrossPointSettings::comboUpDown, "comboUpDown")' in settings_list
side = block(settings_activity, "bool belongsToControlsGroup(")
side = side[side.index("case ControlsGroup::Side:"):side.index("case ControlsGroup::Touch:")]
assert '"comboUpDown"' in side
assert re.search(r'^STR_COMBO_UP_DOWN: ".+"$', english, re.M)

print("Side pair shortcut: tap, hold, pair, staggered thumbs, early release, Power, wiring and setting passed")
