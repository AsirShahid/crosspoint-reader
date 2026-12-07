"""The Colemak rows of the on-screen keyboard (src/activities/util/ColemakLayout.h) against the layout itself."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SDK_UI = ROOT / "freeink-sdk/libs/ui/FreeInkUI/include"

harness = r"""
#include <cassert>
#include <cstring>
#include <string>

#include "activities/util/ColemakLayout.h"

namespace fui = freeink::ui;

namespace {
// Letters of a row in order, skipping the Shift and Del keys at the ends of the third row.
std::string letters(const fui::KeyboardKey* keys, const uint8_t count) {
  std::string out;
  for (uint8_t i = 0; i < count; ++i) {
    const fui::KeyboardKey& key = keys[i];
    if (key.kind != fui::KeyKind::Normal) continue;
    // One ASCII character per key; label, output and id all say the same thing.
    assert(key.label && key.output && std::strlen(key.label) == 1 && std::strcmp(key.label, key.output) == 0);
    assert(key.value == key.label[0]);
    assert(key.widthUnits == colemak_layout::KEY_WIDTH && key.enabled);
    out += key.label[0];
  }
  return out;
}

void controls(const fui::KeyboardKey* row) {
  const fui::KeyboardKey& shift = row[0];
  const fui::KeyboardKey& del = row[colemak_layout::ROW3_KEYS - 1];
  assert(shift.kind == fui::KeyKind::Shift && shift.value == fui::QWERTY_KEY_SHIFT && shift.output == nullptr);
  assert(del.kind == fui::KeyKind::Delete && del.value == fui::QWERTY_KEY_BACKSPACE && del.output == nullptr);
  assert(shift.widthUnits == colemak_layout::WIDE_CONTROL_WIDTH && del.widthUnits == colemak_layout::WIDE_CONTROL_WIDTH);
}
}  // namespace

int main() {
  using namespace colemak_layout;
  assert(ROW1_KEYS == 10 && ROW2_KEYS == 10 && ROW3_KEYS == 9);

  // The layout as Colemak defines it.
  const std::string lower = letters(ROW1, ROW1_KEYS) + "/" + letters(ROW2, ROW2_KEYS) + "/" + letters(ROW3, ROW3_KEYS);
  assert(lower == "qwfpgjluy;/arstdhneio/zxcvbkm");
  const std::string upper =
      letters(SHIFT_ROW1, ROW1_KEYS) + "/" + letters(SHIFT_ROW2, ROW2_KEYS) + "/" + letters(SHIFT_ROW3, ROW3_KEYS);
  assert(upper == "QWFPGJLUY:/ARSTDHNEIO/ZXCVBKM");
  // The URL keyboard's shifted top row: capitals, and ";" stays ";" (":" has its own key there).
  assert(letters(URL_SHIFT_ROW1, ROW1_KEYS) == "QWFPGJLUY;");
  assert(std::strcmp(URL_SHIFT_ROW1[9].alt, ":") == 0);

  // Every letter exactly once per layer: nothing unreachable, nothing doubled.
  for (char c = 'a'; c <= 'z'; ++c) {
    assert(std::count(lower.begin(), lower.end(), c) == 1);
    assert(std::count(upper.begin(), upper.end(), static_cast<char>(c - 'a' + 'A')) == 1);
  }

  // ";" and ":" are each other's long-press; letters carry no explicit alternate, so the SDK's
  // implicit case flip applies to them.
  assert(std::strcmp(ROW1[9].alt, ":") == 0 && std::strcmp(SHIFT_ROW1[9].alt, ";") == 0);
  for (uint8_t i = 0; i < 9; ++i) assert(ROW1[i].alt == nullptr && SHIFT_ROW1[i].alt == nullptr);
  for (uint8_t i = 0; i < ROW2_KEYS; ++i) assert(ROW2[i].alt == nullptr && SHIFT_ROW2[i].alt == nullptr);

  controls(ROW3);
  controls(SHIFT_ROW3);

  // Row widths in half-key units stay within the ten-key number row above them.
  int row3 = 0;
  for (uint8_t i = 0; i < ROW3_KEYS; ++i) row3 += ROW3[i].widthUnits;
  assert(ROW1_KEYS * KEY_WIDTH == 20 && ROW2_KEYS * KEY_WIDTH == 20 && row3 == 20);
  return 0;
}
"""

# Second part: the tables and the choice of layout in KeyboardEntryActivity.cpp, compiled as written.
activity = (ROOT / "src/activities/util/KeyboardEntryActivity.cpp").read_text()
tables = "constexpr uint8_t URL_KEY_WIDTH = 2;" + activity.split("constexpr uint8_t URL_KEY_WIDTH = 2;", 1)[1].split(
    "}  // namespace", 1)[0]
current_layout = "const fui::KeyboardLayout& KeyboardEntryActivity::currentLayout() const {" + activity.split(
    "const fui::KeyboardLayout& KeyboardEntryActivity::currentLayout() const {", 1)[1].split(
    "const fui::KeyboardKey* KeyboardEntryActivity::selectedKey() const {", 1)[0]
layout_set = (ROOT / "src/activities/util/KeyboardLayoutSet.h").read_text()
colemak_id = "inline constexpr freeink::ui::KeyboardLayoutId COLEMAK_EN" + layout_set.split(
    "inline constexpr freeink::ui::KeyboardLayoutId COLEMAK_EN", 1)[1].split(";", 1)[0] + ";"

wiring = r"""
#include <algorithm>
#include <cassert>
#include <cstring>
#include <set>
#include <string>

#include "activities/util/ColemakLayout.h"

namespace fui = freeink::ui;
namespace keyboard_layouts {
""" + colemak_id + r"""
}

namespace {
""" + tables + r"""
}  // namespace

// The SDK side, replaced: records which layout id it was asked for.
namespace {
const fui::KeyboardLayout SDK_LETTERS{nullptr, 0};
const fui::KeyboardLayout SDK_SYMBOLS{nullptr, 0};
fui::KeyboardLayoutId sdkAskedFor = fui::KeyboardLayoutId::ArabicAr;
int sdkCalls = 0;
}  // namespace
namespace freeink {
namespace ui {
const KeyboardLayout& builtinKeyboardLayout(KeyboardLayoutId id, bool, bool symbols, bool, bool) {
  sdkAskedFor = id;
  ++sdkCalls;
  return symbols ? SDK_SYMBOLS : SDK_LETTERS;
}
}  // namespace ui
}  // namespace freeink

struct KeyboardEntryActivity {
  enum class InputType { Text, Password, Url };
  InputType inputType = InputType::Text;
  fui::KeyboardLayoutId layoutId = fui::KeyboardLayoutId::QwertyEn;
  bool showLangKey = false;
  bool shifted = false;
  bool symbols = false;
  bool urlPanel = false;
  const fui::KeyboardLayout& currentLayout() const;
};
""" + current_layout + r"""

namespace {
int rowUnits(const fui::KeyboardRow& row) {
  int units = 0;
  for (uint8_t i = 0; i < row.count; ++i) units += row.keys[i].widthUnits;
  return units;
}

bool hasKind(const fui::KeyboardRow& row, const fui::KeyKind kind) {
  for (uint8_t i = 0; i < row.count; ++i) {
    if (row.keys[i].kind == kind) return true;
  }
  return false;
}

// What the SDK's keyboardOutputFor() would return: the first key with this id.
const char* outputFor(const fui::KeyboardLayout& layout, const int16_t value) {
  for (uint8_t r = 0; r < layout.rowCount; ++r) {
    for (uint8_t c = 0; c < layout.rows[r].count; ++c) {
      if (layout.rows[r].keys[c].value == value) return layout.rows[r].keys[c].output;
    }
  }
  return nullptr;
}

void checkLayout(const fui::KeyboardLayout& layout, const bool shifted, const bool langKey, const bool url) {
  assert(layout.rowCount == 5);
  std::set<int16_t> ids;
  for (uint8_t r = 0; r < layout.rowCount; ++r) {
    const fui::KeyboardRow& row = layout.rows[r];
    assert(row.keys && row.count > 0 && row.insetUnits == 0);
    // Every row is as wide as the ten-key rows, in half-key units.
    assert(rowUnits(row) == 20);
    for (uint8_t c = 0; c < row.count; ++c) {
      const fui::KeyboardKey& key = row.keys[c];
      assert(ids.insert(key.value).second);  // ids resolve within one layout, so they must not repeat
      if (key.kind == fui::KeyKind::Normal && key.value > 0) assert(key.output && key.output[0]);
    }
  }
  const fui::KeyboardKey* shiftRow1 = url ? cmk::URL_SHIFT_ROW1 : cmk::SHIFT_ROW1;
  assert(layout.rows[1].keys == (shifted ? shiftRow1 : cmk::ROW1) && layout.rows[1].count == 10);
  assert(layout.rows[2].keys == (shifted ? cmk::SHIFT_ROW2 : cmk::ROW2) && layout.rows[2].count == 10);
  assert(layout.rows[3].keys == (shifted ? cmk::SHIFT_ROW3 : cmk::ROW3) && layout.rows[3].count == 9);
  // Digits on top; a shifted text layer shows their symbols, a URL layer keeps the digits.
  assert(layout.rows[0].count == 10);
  assert(std::strcmp(layout.rows[0].keys[0].output, shifted && !url ? "!" : "1") == 0);
  const fui::KeyboardRow& bottom = layout.rows[4];
  assert(hasKind(bottom, fui::KeyKind::Mode) && hasKind(bottom, fui::KeyKind::Ok));
  assert(hasKind(bottom, fui::KeyKind::Lang) == langKey);
  assert(hasKind(bottom, fui::KeyKind::Space) == !url);
  if (url) assert(std::strcmp(outputFor(layout, '/'), "/") == 0 && std::strcmp(outputFor(layout, '.'), ".") == 0);
  // Typing "the" on it gives "the".
  const char* word = shifted ? "THE" : "the";
  for (const char* c = word; *c; ++c) {
    const char* out = outputFor(layout, *c);
    assert(out && out[0] == *c && out[1] == 0);
  }
}
}  // namespace

int main() {
  checkLayout(COLEMAK_LAYOUT, false, false, false);
  checkLayout(COLEMAK_SHIFT_LAYOUT, true, false, false);
  checkLayout(COLEMAK_LANG_LAYOUT, false, true, false);
  checkLayout(COLEMAK_SHIFT_LANG_LAYOUT, true, true, false);
  checkLayout(URL_COLEMAK_LAYOUT, false, false, true);
  checkLayout(URL_COLEMAK_SHIFT_LAYOUT, true, false, true);

  // Which layout each keyboard state draws. Colemak's id must never reach the SDK.
  KeyboardEntryActivity kb;
  kb.layoutId = keyboard_layouts::COLEMAK_EN;
  assert(&kb.currentLayout() == &COLEMAK_LAYOUT);
  kb.shifted = true;
  assert(&kb.currentLayout() == &COLEMAK_SHIFT_LAYOUT);
  kb.showLangKey = true;
  assert(&kb.currentLayout() == &COLEMAK_SHIFT_LANG_LAYOUT);
  kb.shifted = false;
  assert(&kb.currentLayout() == &COLEMAK_LANG_LAYOUT);
  assert(sdkCalls == 0);
  kb.symbols = true;
  assert(&kb.currentLayout() == &SDK_SYMBOLS && sdkAskedFor == fui::KeyboardLayoutId::QwertyEn && sdkCalls == 1);
  kb.symbols = false;
  kb.inputType = KeyboardEntryActivity::InputType::Url;
  assert(&kb.currentLayout() == &URL_COLEMAK_LAYOUT);
  kb.shifted = true;
  assert(&kb.currentLayout() == &URL_COLEMAK_SHIFT_LAYOUT);
  kb.urlPanel = true;
  assert(&kb.currentLayout() == &URL_SNIPPET_LAYOUT);
  assert(sdkCalls == 1);

  // The other layouts are untouched: the SDK is asked for them by their own id, URLs stay QWERTY.
  KeyboardEntryActivity qwerty;
  qwerty.layoutId = fui::KeyboardLayoutId::QwertzDe;
  assert(&qwerty.currentLayout() == &SDK_LETTERS && sdkAskedFor == fui::KeyboardLayoutId::QwertzDe);
  qwerty.symbols = true;
  assert(&qwerty.currentLayout() == &SDK_SYMBOLS && sdkAskedFor == fui::KeyboardLayoutId::QwertzDe);
  qwerty.symbols = false;
  qwerty.layoutId = fui::KeyboardLayoutId::QwertyEn;
  qwerty.inputType = KeyboardEntryActivity::InputType::Url;
  assert(&qwerty.currentLayout() == &URL_LAYOUT);
  qwerty.shifted = true;
  assert(&qwerty.currentLayout() == &URL_SHIFT_LAYOUT);
  return 0;
}
"""

# Third part: the rows around the letters are copies of the SDK's English ones (it does not export
# them). Compared as source, so an SDK update that changes its rows fails here instead of leaving
# Colemak with a different digit or bottom row from QWERTY.
import re

sdk = (ROOT / "freeink-sdk/libs/ui/FreeInkUI/src/FreeInkUI.cpp").read_text()


def keys_of(source, name):
    body = re.search(r"KeyboardKey " + name + r"\[\] = \{(.*?)\};", source, re.S)
    assert body, name
    text = re.sub(r"\s+", "", body.group(1)).replace("fui::", "")
    return re.sub(r"\bU(KA|KS)\(", r"\1(", text)


for ours, theirs in (("URL_NUM_ROW", "NUM_ROW"), ("TEXT_NUM_SHIFT_ROW", "NUM_SHIFT_ROW"),
                     ("TEXT_BOTTOM", "EN_ROW4"), ("TEXT_LANG_BOTTOM", "LANG_ROW4")):
    assert keys_of(activity, ours) == keys_of(sdk, theirs), (ours, theirs)
# Same key geometry as the SDK's macros: plain keys two units, Shift and Del three.
assert re.search(r"constexpr uint8_t KEY_WIDTH = 2;", sdk) and re.search(r"constexpr uint8_t WIDE_CONTROL_WIDTH = 3;", sdk)


# Fourth part: which layouts are on and which one the keyboard opens on (KeyboardLayoutSet.cpp,
# compiled as written against stand-ins for the settings and the UI language).
i18n_stub = r"""
#pragma once
enum class Language { EN, FR, DE, ES, RU, UK, BE, KK, HE, AR, IT };
struct I18nStub {
  Language language = Language::EN;
  Language getLanguage() const { return language; }
};
inline I18nStub I18N;
"""
settings_stub = r"""
#pragma once
#include <cstdint>
struct SettingsStub {
  uint16_t keyboardLayouts = 0;
};
inline SettingsStub SETTINGS;
"""
layout_set_test = r"""
#include <cassert>

#include "CrossPointSettings.h"
#include "KeyboardLayoutSet.h"

namespace fui = freeink::ui;
using namespace keyboard_layouts;

int main() {
  const uint16_t english = bitAt(0);
  const uint16_t russian = bitAt(4);
  const uint16_t colemak = bitAt(10);
  assert(ALL[0].id == fui::KeyboardLayoutId::QwertyEn && ALL[4].id == fui::KeyboardLayoutId::CyrillicRu);
  assert(ALL[10].id == COLEMAK_EN && ALL[10].name && ALL[10].language == Language::EN);
  // Only Colemak carries a name of its own; the rest are listed by language.
  for (uint8_t i = 0; i < 10; ++i) assert(ALL[i].name == nullptr);
  // Its id is outside every layout the SDK has.
  for (uint8_t i = 0; i < 10; ++i) assert(ALL[i].id != COLEMAK_EN && static_cast<int>(ALL[i].id) < 0x80);

  // Never configured, English UI: QWERTY alone, as before this build.
  SETTINGS.keyboardLayouts = 0;
  assert(enabled() == english && startingLayout() == fui::KeyboardLayoutId::QwertyEn);
  assert(urlLayout() == fui::KeyboardLayoutId::QwertyEn);
  assert(next(fui::KeyboardLayoutId::QwertyEn) == fui::KeyboardLayoutId::QwertyEn);
  // A mask saved by an older build has no Colemak bit and gains none.
  SETTINGS.keyboardLayouts = static_cast<uint16_t>(english | russian);
  assert(enabled() == (english | russian));

  // English and Colemak: opens on QWERTY, the language key goes to Colemak and back.
  SETTINGS.keyboardLayouts = static_cast<uint16_t>(english | colemak);
  assert(enabled() == (english | colemak));
  assert(startingLayout() == fui::KeyboardLayoutId::QwertyEn && urlLayout() == fui::KeyboardLayoutId::QwertyEn);
  assert(next(fui::KeyboardLayoutId::QwertyEn) == COLEMAK_EN && next(COLEMAK_EN) == fui::KeyboardLayoutId::QwertyEn);

  // Colemak alone: it is a Latin layout, so QWERTY is not forced back on, and the keyboard
  // opens on Colemak with nowhere else to go.
  SETTINGS.keyboardLayouts = colemak;
  assert(enabled() == colemak);
  assert(startingLayout() == COLEMAK_EN && next(COLEMAK_EN) == COLEMAK_EN);
  // URLs follow: Colemak there too.
  assert(urlLayout() == COLEMAK_EN);

  // Russian UI with Russian and Colemak: opens on Russian, the language key reaches Colemak.
  I18N.language = Language::RU;
  SETTINGS.keyboardLayouts = static_cast<uint16_t>(russian | colemak);
  assert(enabled() == (russian | colemak));
  assert(startingLayout() == fui::KeyboardLayoutId::CyrillicRu);
  // A URL keyboard never opens on a non-English layout.
  assert(urlLayout() == fui::KeyboardLayoutId::QwertyEn);
  assert(next(fui::KeyboardLayoutId::CyrillicRu) == COLEMAK_EN && next(COLEMAK_EN) == fui::KeyboardLayoutId::CyrillicRu);
  // Russian alone still gets English added for passwords and URLs: QWERTY, not Colemak.
  SETTINGS.keyboardLayouts = russian;
  assert(enabled() == (russian | english));
  return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="colemak-layout-") as directory:
    path = Path(directory)
    (path / "test.cpp").write_text("#include <algorithm>\n" + harness)
    (path / "wiring.cpp").write_text(wiring)
    for name in ("test", "wiring"):
        # SDK headers come in as system headers: they are not this test's to lint.
        subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "src"),
                        "-isystem", str(SDK_UI), str(path / (name + ".cpp")), "-o", str(path / name)], check=True)
        subprocess.run([str(path / name)], check=True)
    (path / "stubs").mkdir()
    (path / "stubs/I18n.h").write_text(i18n_stub)
    (path / "stubs/CrossPointSettings.h").write_text(settings_stub)
    (path / "layout_set.cpp").write_text(layout_set_test)
    util = ROOT / "src/activities/util"
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(path / "stubs"), "-I" + str(util),
                    "-isystem", str(SDK_UI), str(path / "layout_set.cpp"), str(util / "KeyboardLayoutSet.cpp"),
                    "-o", str(path / "layout_set")], check=True)
    subprocess.run([str(path / "layout_set")], check=True)
print("Colemak layout tests passed")
