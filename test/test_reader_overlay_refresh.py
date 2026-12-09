"""Run with python3 test/test_reader_overlay_refresh.py (requires a host C++ compiler).

FORK CHANGE: on the X4 Pro the panel drivers turn the first fast black-and-white paint after an anti-aliased
book page into a full-screen clean refresh unless reader refresh is on. What the reader paints over its page
and then gives back to it (toolbar menu, popups, the clip selection screen, the list menu) must therefore run
inside ReaderUtils::ReaderRefreshScope. This suite compiles the scope against a recording display to check that
it nests, then checks each paint site and the driver rule the app relies on, in the sources they live in.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRIVERS = ROOT / "freeink-sdk/libs/display/FreeInkDisplay/src/driver"
utils = (ROOT / "src/activities/reader/ReaderUtils.h").read_text()
reader = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text()
clip = (ROOT / "src/activities/reader/ClipSelectionActivity.cpp").read_text()
menu = (ROOT / "src/activities/reader/EpubReaderMenuActivity.cpp").read_text()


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


SCOPE = "ReaderUtils::ReaderRefreshScope"
# A declaration, not a mention in a comment.
SCOPE_DECL = re.compile(r"^\s*const ReaderUtils::ReaderRefreshScope \w+;", re.M)


def scope_at(text, start=0, end=None):
    """Offset of the first scope declaration in text[start:end], or -1."""
    m = SCOPE_DECL.search(text, start, len(text) if end is None else end)
    return m.start() if m else -1


def scope_before(body, *markers):
    """The scope is declared in `body` before the first occurrence of every marker."""
    at = scope_at(body)
    assert at >= 0, f"no {SCOPE} declared in:\n{body[:200]}"
    for marker in markers:
        where = body.find(marker)
        assert where >= 0, f"marker {marker!r} missing"
        assert at < where, f"{SCOPE} comes after {marker!r}"


# 1. The scope itself: only the outermost one switches reader refresh, so nesting (renderContents inside
#    a paint, or a popup inside the overlay tail) cannot switch it off early.
scope_src = block(utils, "inline std::atomic<int>& readerRefreshDepth()") + "\n" + block(
    utils, "struct ReaderRefreshScope {") + ";"
harness = r"""
#include <atomic>
#include <cassert>
#include <vector>
struct RecordingDisplay {
  std::vector<bool> calls;
  void setReaderRefresh(bool on) { calls.push_back(on); }
} display;
""" + scope_src + r"""
int main() {
  {
    ReaderRefreshScope outer;
    assert(display.calls == std::vector<bool>({true}));
    {
      ReaderRefreshScope inner;
      assert(display.calls.size() == 1);
    }
    assert(display.calls.size() == 1);  // still inside the outer scope: reader refresh stays on
  }
  assert(display.calls == std::vector<bool>({true, false}));
  {
    ReaderRefreshScope again;
  }
  assert(display.calls == std::vector<bool>({true, false, true, false}));
  assert(readerRefreshDepth().load() == 0);
  return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "scope.cpp"
    cpp.write_text(harness)
    exe = Path(tmp) / "scope"
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Werror", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# 2. Every paint over the page runs inside the scope.
# Toolbar chrome: every overlay paint goes through pushOverlayRefresh().
scope_before(block(reader, "void EpubReaderActivity::pushOverlayRefresh("), "displayBufferAsync", "displayBuffer(")
# Popups (Clipping saved, Bookmark added, ...) and the overlay after the page in renderBook(): the scope opens
# once the page is out (renderContents has its own) and before the first of them.
render_book = block(reader, "void EpubReaderActivity::renderBook(")
tail = render_book[render_book.rindex("renderContents("):]
scope_before(tail, "showPendingSyncSaveError();", "GUI.drawPopup(renderer, bookmarkRemoved",
             "GUI.drawPopup(renderer, I18N.get(clippingMessage))", "pushOverlayRefresh();")
# Every other direct FAST paint in the reader is inside the scope too. The one exception is the restore in
# closeOverlayToPage(), which runs only on panels outside the Xteink family.
for m in re.finditer(r"renderer\.displayBuffer(Async)?\(HalDisplay::FAST_REFRESH\)", reader):
    fn = reader.rfind("\nvoid EpubReaderActivity::", 0, m.start())
    name = reader[fn + 1:reader.index("(", fn)].split("::")[1]
    if name == "closeOverlayToPage":
        branch = reader[reader.rfind("if (", 0, m.start()):m.start()]
        assert "!xteinkClassPanel()" in branch, "closeOverlayToPage FAST paint now reachable on the X4"
        continue
    assert scope_at(reader, fn, m.start()) >= 0, f"unscoped FAST paint in {name}"
# The selection screen's first frame, and the list-style reader menu.
scope_before(block(clip, "void ClipSelectionActivity::render("), "actionPopup.processRender", "displayBuffer(")
scope_before(block(menu, "void EpubReaderMenuActivity::render("), "UiListActivity::render(")

# 3. The driver contract this depends on: each X4-family rule still exempts reader refresh.
for name in ("Ssd1677Driver.cpp", "Uc8179Driver.cpp", "Uc8279X4Driver.cpp"):
    text = (DRIVERS / name).read_text()
    promotions = [m.group(0) for m in re.finditer(
        r"if \(mode == RefreshMode::Fast && [^;]*?\)\s*\n?\s*mode = RefreshMode::Half;", text, re.S)
        if "_textAa" in m.group(0)]
    assert promotions, f"{name}: leaving-reader promotion not found"
    for promotion in promotions:
        assert "!_readerRefresh" in promotion, f"{name}: promotion no longer exempts reader refresh"

print("Reader overlay refresh: scope nesting, toolbar/popup/selection/menu paint sites and driver exemption passed")
