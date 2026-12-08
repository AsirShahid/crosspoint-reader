"""Sync On Book Open must run once per opening of a book, however the sync ends.

A sync over WiFi ends by restarting the reader back into the book (KOReaderSyncActivity::onExit), and a
restart empties RAM. This runs the firmware's own decision code (src/sync/SyncOnOpen.cpp) and its own
boot branch for that restart (src/main.cpp), one process per boot, so RAM is lost exactly when the
reader's is.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
main_cpp = (ROOT / "src/main.cpp").read_text()
sync_activity = (ROOT / "src/activities/reader/KOReaderSyncActivity.cpp").read_text()
reader = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text()

# What setup() does when the reader restarted itself back into a book: the body of that branch.
branch = re.search(
    r"\} else if \(resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&\s*"
    r"!APP_STATE\.openEpubPath\.empty\(\)\) \{\n(.*?)\n  \} else if", main_cpp, re.S)
assert branch, "the silent-restart-into-reader branch of setup() moved"
boot_branch = branch.group(1)
assert "activityManager.goToReader(APP_STATE.openEpubPath);" in boot_branch

# The parts of the device this test models by hand. If they change, the model below is out of date.
assert re.search(r"void KOReaderSyncActivity::returnToReader\(\) \{\s*syncEngine::noteSyncedBook\(epubPath\);\s*"
                 r"activityManager\.goToReader\(epubPath\);\s*\}", sync_activity), "returnToReader() changed"
assert re.search(r"if \(wifiActivated(?: && !devmode::holdsRadio\(\))?\) \{\s*WiFi\.disconnect\(false\);\s*delay\(30\);\s*silentRestartToReader\(\);\s*\}",
                 sync_activity), "the WiFi sync no longer restarts into the reader on exit"
assert "if (syncEngine::claimSyncOnOpen(epub->getPath()) && launchKOReaderSync(true)) return;" in reader

stubs = {
    "Arduino.h": "#pragma once\nunsigned long millis();\n",
    "KOReaderCredentialStore.h": """#pragma once
struct StoreStub {
  bool on = true;
  bool configured = true;
  bool getSyncOnOpen() const { return on; }
  bool canSyncProgress() const { return configured; }
};
inline StoreStub KOREADER_STORE;
""",
}

device = r"""
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <Arduino.h>
#include <KOReaderCredentialStore.h>

#include "sync/SyncOnOpen.h"

namespace {
unsigned long now = 0;
bool clockStopped = false;  // every millis() in this boot reads 0
void pass(const unsigned long ms) {
  if (!clockStopped) now += ms;
}
std::string openedBook;
struct {
  void goToReader(const std::string& path) { openedBook = path; }
} activityManager;
struct {
  std::string openEpubPath;
} APP_STATE;
}  // namespace
unsigned long millis() { return now; }

// EpubReaderActivity::loop(), once its first page is on screen. True when it handed over to a sync.
static bool readerShowsFirstPage() {
  pass(2500);
  return syncEngine::claimSyncOnOpen(openedBook);
}

// One boot of the reader. argv: <1 when this boot is the silent restart into the reader> <wifi|bt>
// <book path> <scenario>. Prints SYNC for every sync started; exits 10 when the device restarts
// itself back into the book, 0 when the reader is left showing the page.
int main(int, char** argv) {
  const bool silentRestartIntoReader = std::strcmp(argv[1], "1") == 0;
  const bool wifi = std::strcmp(argv[2], "wifi") == 0;
  const std::string scenario = argv[4];
  APP_STATE.openEpubPath = argv[3];
  clockStopped = scenario == "millis-zero";
  pass(700);
  if (scenario == "setting-off-at-restart") KOREADER_STORE.on = !silentRestartIntoReader;
  if (scenario == "setting-off") KOREADER_STORE.on = false;
  if (scenario == "not-configured") KOREADER_STORE.configured = false;

  if (silentRestartIntoReader) {
""" + boot_branch + r"""
  } else {
    activityManager.goToReader(APP_STATE.openEpubPath);  // the user opened it, or the reader woke up
  }

  for (int visit = 0; visit < 4; ++visit) {
    if (!readerShowsFirstPage()) break;
    std::puts("SYNC");
    pass(9000);
    // KOReaderSyncActivity::returnToReader(), then its onExit().
    syncEngine::noteSyncedBook(openedBook);
    activityManager.goToReader(openedBook);
    if (wifi) return 10;  // silentRestartToReader(): RAM is gone, setup() runs again
  }
  std::puts("READING");

  if (scenario == "reopen-later") {
    // Back to Home and into the same book three minutes on: that is an opening, and syncs.
    now += 3UL * 60UL * 1000UL;
    activityManager.goToReader(openedBook);
    std::puts(readerShowsFirstPage() ? "LATER-SYNC" : "LATER-NONE");
  }
  if (scenario == "reopen-soon") {
    // Back to Home and straight back in: still inside the two quiet minutes.
    now += 20000;
    activityManager.goToReader(openedBook);
    std::puts(readerShowsFirstPage() ? "SOON-SYNC" : "SOON-NONE");
  }
  if (scenario == "setting-off-at-restart") {
    // The setting was off for the open after the restart. Turned on later, the next opening syncs:
    // the restart's exemption was for that one open, not saved up.
    KOREADER_STORE.on = true;
    now += 3UL * 60UL * 1000UL;
    activityManager.goToReader(openedBook);
    std::puts(readerShowsFirstPage() ? "LATER-SYNC" : "LATER-NONE");
  }
  return 0;
}
"""


def run(binary, transport, scenario="plain", book="/Books/Author/Title.epub", max_boots=12):
    """Boots the device until it stays on the page. Returns (syncs, boots, lines)."""
    rtc, syncs, lines = "0", 0, []
    for boot in range(1, max_boots + 1):
        result = subprocess.run([str(binary), rtc, transport, book, scenario], capture_output=True, text=True)
        out = result.stdout.split()
        syncs += out.count("SYNC")
        lines += out
        if result.returncode == 10:
            rtc = "1"  # armSilentReboot(SILENT_REBOOT_TARGET_READER)
            continue
        assert result.returncode == 0, (result.returncode, result.stderr)
        return syncs, boot, lines
    return syncs, None, lines  # never settled: the reader keeps syncing and restarting


with tempfile.TemporaryDirectory(prefix="sync-on-open-") as directory:
    path = Path(directory)
    (path / "stubs").mkdir()
    for name, text in stubs.items():
        (path / "stubs" / name).write_text(text)
    (path / "device.cpp").write_text(device)
    binary = path / "device"
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(path / "stubs"), "-I" + str(ROOT / "src"),
                    str(path / "device.cpp"), str(ROOT / "src/sync/SyncOnOpen.cpp"), "-o", str(binary)], check=True)

    # The reported failure: Sync On Book Open over WiFi. One opening, one sync, then the page.
    syncs, boots, lines = run(binary, "wifi")
    assert boots is not None, f"WiFi: the reader never stays on the page ({syncs} syncs in 12 boots)"
    assert (syncs, boots) == (1, 2), f"WiFi: {syncs} syncs over {boots} boots, expected 1 sync and 1 restart"
    assert lines[-1] == "READING"

    # Over Bluetooth nothing restarts; the sync must still run once.
    assert run(binary, "bt")[:2] == (1, 1)

    # The restart must not cost later openings their sync, or allow one inside the quiet two minutes.
    for transport in ("wifi", "bt"):
        syncs, boots, lines = run(binary, transport, "reopen-later")
        assert syncs == 1 and lines[-1] == "LATER-SYNC", (transport, lines)
        syncs, boots, lines = run(binary, transport, "reopen-soon")
        assert syncs == 1 and lines[-1] == "SOON-NONE", (transport, lines)

    # A sync recorded at millis() == 0 is still a sync that happened (0 must not mean "never").
    assert run(binary, "bt", "millis-zero")[:2] == (1, 1)

    # Off means off, and so does a reader with no sync set up.
    for transport in ("wifi", "bt"):
        assert run(binary, transport, "setting-off")[:2] == (0, 1)
        assert run(binary, transport, "not-configured")[:2] == (0, 1)

    # A restart whose open did not sync anyway (setting off) leaves nothing behind.
    syncs, boots, lines = run(binary, "wifi", "setting-off-at-restart")
    assert lines[-1] == "LATER-SYNC", lines

print("Sync On Book Open restart tests passed")
