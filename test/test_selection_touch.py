"""Run with python3 test/test_selection_touch.py (requires a host C++ compiler).

FORK CHANGE: touch text selection on the X4 Pro. Compiles the production touch loop, drag, handle hit areas and
cancel against a scripted touch panel and a render lock that can be busy, then checks the reader's long-press
handover and the Control Center opt-out in the sources they live in.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/activities/reader/ClipSelectionActivity.cpp").read_text()
header = (ROOT / "src/activities/reader/ClipSelectionActivity.h").read_text()
geometry = (ROOT / "src/clippings/SelectionGeometry.h").read_text()
reader = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text()
manager = (ROOT / "src/activities/ActivityManager.cpp").read_text()
mapped = (ROOT / "src/MappedInputManager.cpp").read_text()


def block(text, signature):
    """The whole function or block starting at `signature`, by brace matching."""
    start = text.index(signature)
    line_start = text.rfind("\n", 0, start) + 1
    depth = 0
    for i in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[line_start:i + 1]
    raise ValueError(signature)


methods = "\n".join(block(source, f"ClipSelectionActivity::{name}(") for name in (
    "loop", "beginTouchDrag", "loopTouchDrag", "handleHitRect", "endpointAt", "selectIndex", "wordAt",
    "dragWordAt", "selectionContains", "nextPageStartIndexForTouchDrag", "cancel"))
constants = "\n".join(line for line in source.split("namespace {", 1)[1].split("}  // namespace", 1)[0].splitlines()
                      if line.startswith("constexpr int") or line.startswith("constexpr unsigned long"))
selection_actions = "constexpr ClippingResult::Action SELECTION_ACTIONS[]" + source.split(
    "constexpr ClippingResult::Action SELECTION_ACTIONS[]", 1)[1].split(";", 1)[0] + ";"
word_box = "struct WordBox {" + header.split("struct WordBox {", 1)[1].split("  };", 1)[0] + "};"
actions_visible = next(line for line in header.splitlines() if "bool actionsVisible() const" in line)
# What render() records about the frame it put on the panel.
paint_line = next(line for line in block(source, "void ClipSelectionActivity::render(").splitlines()
                  if "actionsHiddenOnScreen =" in line)
geometry_body = geometry.split("namespace selectionGeometry {", 1)[1].rsplit("}  // namespace selectionGeometry", 1)[0]

harness = r"""
#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <utility>

struct Rect {
  int x, y, width, height;
  explicit Rect(int x = 0, int y = 0, int width = 0, int height = 0) : x(x), y(y), width(width), height(height) {}
};
namespace selectionGeometry {
""" + geometry_body + r"""
}  // namespace selectionGeometry
unsigned long clockMs = 0;
unsigned long millis() { return clockMs; }
struct ClippingResult { enum class Action { Lookup, Clip, Bookmark }; };
struct ActivityResult { bool isCancelled = false; };
namespace {
""" + constants + "\n" + selection_actions + r"""
}  // namespace

// A blocking lock that finds a repaint in progress waits it out; the input sample this frame took before the
// wait is what it acts on afterwards. A try lock gives up instead.
struct RenderLock {
  enum class Mode { Blocking, Try };
  static inline bool busy = false;
  static inline int waits = 0;
  bool owned = true;
  RenderLock() {
    if (busy) {
      ++waits;
      busy = false;
    }
  }
  explicit RenderLock(Mode) : owned(!busy) {}
  bool ownsLock() const { return owned; }
};

struct MappedInputManager {
  enum class SwipeDir { None, Left, Right, Up, Down };
  bool held = false, tapped = false, pressed = false;
  int x = 0, y = 0;
  mutable bool suppressed = false;
  mutable int swallowed = 0;
  bool hasTouch() const { return true; }
  bool isScreenTouchHeld(int& outX, int& outY) const {
    if (!held || suppressed) return false;
    outX = x;
    outY = y;
    return true;
  }
  bool wasScreenTapped(int& outX, int& outY) const {
    if (!tapped || suppressed) return false;
    outX = x;
    outY = y;
    return true;
  }
  bool wasScreenTouchPressed(int& outX, int& outY) const {
    if (!pressed) return false;
    outX = x;
    outY = y;
    return true;
  }
  SwipeDir wasSwipe() const { return SwipeDir::None; }
  void swallowCurrentTouch() const {
    ++swallowed;
    suppressed = true;
  }
};
struct Input {
  enum : uint8_t { INPUT_CONFIRM = 16, INPUT_BACK = 32 };
  static uint8_t buttonEdges(const MappedInputManager&) { return 0; }
};
struct Popup {
  bool isActive() const { return false; }
  template <typename F>
  bool handleInput(const MappedInputManager&, F) { return false; }
};

""" + word_box + r"""

struct ClipSelectionActivity {
  MappedInputManager mappedInput;
  Popup actionPopup;
  WordBox words[12];
  size_t wordCount = 12;
  int selected = 0, rangeStart = -1;
  uint8_t currentPageOffset = 0;
  bool touchDragSelecting = false;
  int dragOffsetX = 0, dragOffsetY = 0;
  bool touchDragHasMoved = false;
  int touchDragSlopPx = 0;
  bool actionsHiddenOnScreen = false;
  int touchDragStartX = 0, touchDragStartY = 0, touchDragPageEndIndex = -1;
  unsigned long touchDragPageEndHeldSince = 0;
  Rect actionBar{0, 400, 300, 40};
  int updates = 0, finished = 0, confirmed = -1;

  ClipSelectionActivity() {
    // Two rows of six words: 70 px wide on a 90 px pitch, 30 px tall, rows 40 px apart.
    for (int i = 0; i < 12; ++i) {
      words[i].x = static_cast<int16_t>(40 + (i % 6) * 90);
      words[i].y = static_cast<int16_t>(100 + (i / 6) * 40);
      words[i].width = 70;
      words[i].height = 30;
      words[i].row = static_cast<uint16_t>(i / 6);
      words[i].pageOffset = 0;
    }
  }
  void requestUpdate() { ++updates; }
  void setResult(ActivityResult&&) {}
  void finish() { ++finished; }
  int firstAction() const { return 0; }
  void confirmSelection(ClippingResult::Action action) { confirmed = static_cast<int>(action); }
  void loopButtons() {}
  bool handleButtons(uint8_t) { return false; }
  void moveToPage(int) {}
  int textOffset() const { return 0; }
  bool isWithinCurrentPageEndDwellSlop(int, int) const { return false; }
  // The drawn handle: 24 px under the word's leading or trailing edge, as on the reader's panel.
  Rect handleRect(int index, bool start) const {
    const WordBox& word = words[index];
    return Rect{start ? word.x - 24 : word.x + word.width, word.y + word.height, 24, 24};
  }
  int actionAt(int x, int y) const { return selectionGeometry::contains(actionBar, x, y) ? 0 : -1; }
""" + actions_visible + r"""
  void paint() {
""" + paint_line + r"""
  }
  void loop();
  void loopTouchDrag();
  void beginTouchDrag(int x, int y, int offsetX, int offsetY, int slopPx);
  Rect handleHitRect(int index, bool start) const;
  int endpointAt(int x, int y) const;
  void selectIndex(int index);
  int wordAt(int x, int y) const;
  int dragWordAt(int x, int y) const;
  bool selectionContains(int x, int y) const;
  int nextPageStartIndexForTouchDrag() const;
  void cancel();
};
""" + methods + r"""

int cx(const ClipSelectionActivity& a, int i) { return a.words[i].x + a.words[i].width / 2; }
int cy(const ClipSelectionActivity& a, int i) { return a.words[i].y + a.words[i].height / 2; }

// One loop pass with this frame's sample of the panel.
void frame(ClipSelectionActivity& a, bool held, int x, int y, bool tapped = false, bool pressed = false) {
  a.mappedInput.held = held;
  a.mappedInput.tapped = tapped;
  a.mappedInput.pressed = pressed;
  a.mappedInput.x = x;
  a.mappedInput.y = y;
  a.loop();
}

int main() {
  {
    // One hold sweeps the passage: the long-pressed word stays the anchor, the live finger is the end.
    ClipSelectionActivity a;
    a.selected = a.rangeStart = 1;
    a.beginTouchDrag(cx(a, 1), cy(a, 1), 0, 0, LONG_PRESS_SWEEP_SLOP_PX);  // onEnter, at the long-press point
    a.paint();
    assert(!a.actionsHiddenOnScreen);  // the first frame already carries the action bar
    frame(a, true, cx(a, 1), cy(a, 1));
    assert(a.selected == 1 && a.updates == 0);
    frame(a, true, cx(a, 3), cy(a, 3));
    assert(a.rangeStart == 1 && a.selected == 3 && a.updates == 1);
    a.paint();
    assert(a.actionsHiddenOnScreen);  // mid-drag frames leave the bar off
    // A repaint owns the lock: the drag neither waits on it nor acts on the samples taken meanwhile.
    RenderLock::busy = true;
    frame(a, true, cx(a, 4), cy(a, 4));
    frame(a, true, cx(a, 5), cy(a, 5));
    assert(a.selected == 3 && a.updates == 1 && RenderLock::waits == 0);
    RenderLock::busy = false;
    frame(a, true, cx(a, 5), cy(a, 5));
    assert(a.selected == 5 && a.updates == 2);  // straight to where the finger is, never through word 4
    // The lift ends the drag and brings the bar back, and nothing is dismissed or swallowed.
    frame(a, false, cx(a, 5), cy(a, 5));
    assert(!a.touchDragSelecting && a.updates == 3);
    assert(a.rangeStart == 1 && a.selected == 5 && a.finished == 0 && a.mappedInput.swallowed == 0);
    a.paint();
    assert(!a.actionsHiddenOnScreen);
  }
  {
    // A hold released where it started costs no repaint: the panel already shows the word and its bar.
    ClipSelectionActivity a;
    a.selected = a.rangeStart = 2;
    a.beginTouchDrag(cx(a, 2), cy(a, 2), 0, 0, LONG_PRESS_SWEEP_SLOP_PX);
    a.paint();
    frame(a, true, cx(a, 2) + 2, cy(a, 2) + 1);  // finger jitter under the movement threshold
    frame(a, false, cx(a, 2), cy(a, 2));
    assert(!a.touchDragSelecting && a.updates == 0 && a.selected == 2 && a.rangeStart == 2);
  }
  {
    // A caller that suppressed its contact (the dictionary viewer) reads as an immediate lift: one word.
    ClipSelectionActivity a;
    a.selected = a.rangeStart = 4;
    a.beginTouchDrag(cx(a, 4), cy(a, 4), 0, 0, LONG_PRESS_SWEEP_SLOP_PX);
    a.paint();
    a.mappedInput.suppressed = true;
    frame(a, true, cx(a, 4), cy(a, 4));
    assert(!a.touchDragSelecting && a.updates == 0 && a.selected == 4 && a.finished == 0);
  }
  {
    // A finger resting on a long-pressed word drifts; inside the SDK's hold slop that is not a sweep, even where
    // the drift reaches the gap beside the next word. Past it, the sweep takes over.
    ClipSelectionActivity a;
    const int pressX = a.words[1].x + a.words[1].width - 10;  // near the end of word 1
    a.selected = a.rangeStart = 1;
    a.beginTouchDrag(pressX, cy(a, 1), 0, 0, LONG_PRESS_SWEEP_SLOP_PX);
    a.paint();
    const int driftX = pressX + 25;  // in the gap, nearer word 2 than word 1
    assert(a.dragWordAt(driftX, cy(a, 1)) == 2);
    frame(a, true, driftX, cy(a, 1));
    assert(a.selected == 1 && a.rangeStart == 1 && a.updates == 0);
    frame(a, false, driftX, cy(a, 1));
    assert(!a.touchDragSelecting && a.updates == 0 && a.selected == 1);
    // The same start swept on to word 2 extends.
    ClipSelectionActivity b;
    b.selected = b.rangeStart = 1;
    b.beginTouchDrag(pressX, cy(b, 1), 0, 0, LONG_PRESS_SWEEP_SLOP_PX);
    frame(b, true, cx(b, 2), cy(b, 2));
    assert(b.selected == 2 && b.rangeStart == 1 && b.updates == 1);
  }
  {
    // A press beside the drawn end handle, outside its 24 px, grabs it and drags the end.
    ClipSelectionActivity a;
    a.rangeStart = 1;
    a.selected = 3;
    const Rect drawn = a.handleRect(3, false);
    const int px = drawn.x + drawn.width + 16, py = drawn.y + drawn.height + 16;
    assert(!selectionGeometry::contains(drawn, px, py));
    frame(a, false, px, py, false, true);
    assert(a.touchDragSelecting && a.selected == 3 && a.rangeStart == 1);
    frame(a, true, px + (cx(a, 5) - cx(a, 3)), py);
    assert(a.selected == 5 && a.rangeStart == 1);
    frame(a, false, px, py);
    // A tap that reaches for an end without landing on the selection keeps it.
    const Rect end = a.handleRect(5, false);
    frame(a, false, end.x + end.width + 16, end.y + end.height + 16, true);
    assert(a.finished == 0);
    // A tap clear of the selection and both ends dismisses it, and ends the contact with it.
    frame(a, false, 700, 380, true);
    assert(a.finished == 1 && a.mappedInput.swallowed == 1);
  }
  {
    // A press finds no handle beyond a fingertip's reach.
    ClipSelectionActivity a;
    a.rangeStart = 1;
    a.selected = 3;
    const Rect drawn = a.handleRect(3, false);
    frame(a, false, drawn.x + 80, drawn.y + 80, false, true);
    assert(!a.touchDragSelecting);
  }
  {
    // On a one-word selection both areas cover the word; the nearer handle takes the press.
    ClipSelectionActivity a;
    a.selected = a.rangeStart = 2;
    assert(a.endpointAt(a.words[2].x + 5, a.words[2].y + a.words[2].height + 10) == 0);
    assert(a.endpointAt(a.words[2].x + a.words[2].width - 5, a.words[2].y + a.words[2].height + 10) == 1);
    // An end on another page of the window has no handle here.
    a.rangeStart = 2;
    a.selected = 9;
    a.words[9].pageOffset = 1;
    const Rect drawn = a.handleRect(9, false);
    assert(a.endpointAt(drawn.x + 4, drawn.y + 4) == -1);
  }
  {
    // The action bar can sit inside an end's enlarged area: a press there is never a drag, and its tap acts.
    ClipSelectionActivity a;
    a.rangeStart = 1;
    a.selected = 3;
    const Rect drawn = a.handleRect(3, false);
    a.actionBar = Rect{drawn.x - 10, drawn.y + 30, 200, 40};
    const int px = drawn.x + 5, py = drawn.y + 40;
    assert(selectionGeometry::contains(a.handleHitRect(3, false), px, py));
    frame(a, false, px, py, false, true);
    assert(!a.touchDragSelecting);
    frame(a, false, px, py, true);
    assert(a.confirmed == 0 && a.finished == 0);
  }
  {
    // handleHitArea keeps the drawn handle inside a fingertip-sized square joined to its word.
    const Rect handle{100, 130, 24, 24};
    const Rect word{40, 100, 70, 30};
    const Rect area = selectionGeometry::handleHitArea(handle, word, 72);
    assert(area.x == 40 && area.y == 100 && area.x + area.width == 148 && area.y + area.height == 178);
    assert(selectionGeometry::nearerHandle(Rect{}, Rect{}, Rect{}, Rect{}, 0, 0) == -1);
  }
}
"""

with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory) / "selection_touch.cpp"
    executable = Path(directory) / "selection_touch"
    cpp.write_text(harness)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", str(cpp), "-o",
                    str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

# onEnter follows the long-pressing finger instead of waiting for it to lift.
on_enter = block(source, "void ClipSelectionActivity::onEnter(")
assert "beginTouchDrag(initialX, initialY, 0, 0, LONG_PRESS_SWEEP_SLOP_PX);" in on_enter, "onEnter no longer follows the long-press"
assert "ignoreInitialTouch" not in source + header, "the selection waits for the long-press to lift again"

# The reader hands its long-press over live and takes it back whenever the selection does not open.
long_press = reader[reader.index("int selectionX = 0;"):]
long_press = long_press[:long_press.index("return;\n  }") + len("return;\n  }")]
assert "wasScreenLongPressKeepingContact(selectionX, selectionY)" in long_press, long_press
assert "if (!startClipSelection(selectionX, selectionY)) mappedInput.swallowCurrentTouch();" in long_press, long_press
start_clip = block(reader, "bool EpubReaderActivity::startClipSelection(")
before_launch = start_clip.split("startActivityForResult(std::move(activity)", 1)[0]
early_returns = re.findall(r"\breturn\b[^;]*;", before_launch)
assert early_returns and all(r == "return false;" for r in early_returns), early_returns
assert start_clip.rstrip().endswith("return true;\n}"), "startClipSelection must report the launch"

# Only the keeping variant leaves the contact live.
assert "suppressTouchContact" not in block(mapped, "bool MappedInputManager::wasScreenLongPressKeepingContact(")
assert "suppressTouchContact" in block(mapped, "bool MappedInputManager::wasScreenLongPress(")

# A selection drag from the top lines downward stays the selection's, not the Control Center's.
light_panel = manager[manager.index("currentActivity->name != \"FrontlightPanel\""):]
light_panel = light_panel[:light_panel.index("{")]
assert "currentActivity->allowsLightPanelGesture()" in light_panel, light_panel
assert "bool allowsLightPanelGesture() const override { return false; }" in header

print("Touch selection checks passed")
