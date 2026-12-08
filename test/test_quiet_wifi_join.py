"""Sync On Book Open over WiFi joins a saved network by itself or opens the book. It never waits on a list.

Part 1 drives the decisions (src/network/QuietWifiJoin.h). Part 2 compiles the sync screen's own
functions that act on them (KOReaderSyncActivity.cpp, as written) against a radio that behaves like
home, like being away, and like a router that has changed its password, and runs them tick by tick.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
activity = (ROOT / "src/activities/reader/KOReaderSyncActivity.cpp").read_text()

machine = r"""
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "network/QuietWifiJoin.h"

using Join = QuietWifiJoin;
using A = QuietWifiJoin::Action;

int main() {
  const unsigned long T = 5000;  // a start time that is not zero
  const std::vector<Join::Seen> none;

  {  // Nothing saved: give up at once, and nothing else ever.
    Join j;
    assert(j.start(T, 0, "") == A::GiveUp && j.finished() && !j.scanning() && !j.joining());
    assert(j.linked(T + 1, Join::Link::Up) == A::Wait && j.scanned(T + 1, Join::Scan::Done, none, "") == A::Wait);
  }
  {  // One saved network: joined directly, no scan.
    Join j;
    assert(j.start(T, 1, "Home") == A::Join && j.joining() && j.target() == "Home");
    assert(j.linked(T + 500, Join::Link::Pending) == A::Wait);
    assert(j.linked(T + 3000, Join::Link::Up) == A::Connected && j.finished() && j.target() == "Home");
    assert(j.linked(T + 3001, Join::Link::Up) == A::Wait);  // finished stays finished
  }
  {  // One saved network that is not there: the refusal ends it, with no second try at the same one.
    Join j;
    assert(j.start(T, 1, "Home") == A::Join);
    assert(j.linked(T + 2500, Join::Link::Refused) == A::GiveUp && j.finished());
  }
  {  // One saved network that never answers: the deadline ends it, exactly at the deadline.
    Join j;
    assert(j.start(T, 1, "Home") == A::Join);
    assert(j.linked(T + Join::JOIN_TIMEOUT_MS - 1, Join::Link::Pending) == A::Wait);
    assert(j.linked(T + Join::JOIN_TIMEOUT_MS, Join::Link::Pending) == A::GiveUp);
  }
  {  // The clock wrapping round during a join changes nothing.
    Join j;
    const unsigned long nearWrap = static_cast<unsigned long>(-1) - 2000;
    assert(j.start(nearWrap, 1, "Home") == A::Join);
    assert(j.linked(nearWrap + 1000, Join::Link::Pending) == A::Wait);  // 1 s in, before the wrap
    assert(j.linked(nearWrap + 4000, Join::Link::Pending) == A::Wait);  // 4 s in, past the wrap
    assert(j.linked(nearWrap + Join::JOIN_TIMEOUT_MS, Join::Link::Pending) == A::GiveUp);
  }
  {  // A count of one with no name to go with it cannot be joined.
    Join j;
    assert(j.start(T, 1, "") == A::GiveUp);
  }
  {  // Several saved: scan first. Away from all of them, the scan ends it and nothing is joined.
    Join j;
    assert(j.start(T, 3, "") == A::Scan && j.scanning());
    assert(j.scanned(T + 1000, Join::Scan::Running, none, "Home") == A::Wait);
    assert(j.scanned(T + 2500, Join::Scan::Done, none, "Home") == A::GiveUp && j.finished());
  }
  {  // A scan that fails, or never finishes, ends it too.
    Join broken;
    assert(broken.start(T, 2, "") == A::Scan);
    // Whatever list comes with a failed scan is not a scan result and is not used.
    assert(broken.scanned(T + 10, Join::Scan::Failed, {{"Home", -40}}, "") == A::GiveUp && broken.finished());
    Join endless;
    assert(endless.start(T, 2, "") == A::Scan);
    assert(endless.scanned(T + Join::SCAN_TIMEOUT_MS - 1, Join::Scan::Running, none, "") == A::Wait);
    assert(endless.scanned(T + Join::SCAN_TIMEOUT_MS, Join::Scan::Running, none, "") == A::GiveUp);
  }
  {  // Order: the network used last time first, even when weaker; then the strongest.
    Join j;
    assert(j.start(T, 3, "") == A::Scan);
    const std::vector<Join::Seen> seen = {{"Cafe", -40}, {"Home", -75}, {"Phone", -55}};
    assert(j.scanned(T + 2500, Join::Scan::Done, seen, "Home") == A::Join && j.target() == "Home");
    assert(j.linked(T + 6500, Join::Link::Refused) == A::Join && j.target() == "Cafe");
    // Two attempts and no more: Phone is never tried.
    assert(j.linked(T + 9000, Join::Link::Refused) == A::GiveUp && j.finished());
  }
  {  // The second network gets its own full deadline, and can succeed.
    Join j;
    assert(j.start(T, 2, "") == A::Scan);
    const std::vector<Join::Seen> seen = {{"Home", -60}, {"Phone", -50}};
    assert(j.scanned(T + 2500, Join::Scan::Done, seen, "") == A::Join && j.target() == "Phone");  // strongest first
    const unsigned long firstEnds = T + 2500 + Join::JOIN_TIMEOUT_MS;
    assert(j.linked(firstEnds, Join::Link::Pending) == A::Join && j.target() == "Home");
    assert(j.linked(firstEnds + Join::JOIN_TIMEOUT_MS - 1, Join::Link::Pending) == A::Wait);
    assert(j.linked(firstEnds + 3000, Join::Link::Up) == A::Connected && j.target() == "Home");
  }
  {  // One network heard from two access points is one attempt, placed by its stronger signal.
    Join j;
    assert(j.start(T, 2, "") == A::Scan);
    const std::vector<Join::Seen> seen = {{"Home", -80}, {"Phone", -60}, {"Home", -45}, {"Home", -50}, {"", -10}};
    assert(j.scanned(T + 2500, Join::Scan::Done, seen, "") == A::Join && j.target() == "Home");
    assert(j.linked(T + 5000, Join::Link::Refused) == A::Join && j.target() == "Phone");
    assert(j.linked(T + 8000, Join::Link::Refused) == A::GiveUp);
  }
  {  // Reports for the wrong stage are ignored.
    Join j;
    assert(j.linked(T, Join::Link::Up) == A::Wait && j.scanned(T, Join::Scan::Done, none, "") == A::Wait);
    assert(j.start(T, 2, "") == A::Scan);
    assert(j.linked(T + 1, Join::Link::Up) == A::Wait && j.scanning());
  }
  {  // The same object starts clean the second time.
    Join j;
    assert(j.start(T, 1, "Home") == A::Join);
    assert(j.linked(T + 100, Join::Link::Refused) == A::GiveUp);
    assert(j.start(T + 200, 1, "Work") == A::Join && j.target() == "Work");
    assert(j.linked(T + 300, Join::Link::Refused) == A::GiveUp);
  }
  std::puts("machine ok");
  return 0;
}
"""

# ---------------------------------------------------------------------------------------------
# Part 2: the sync screen's functions, as written.
# ---------------------------------------------------------------------------------------------
def function(name, until):
    start = activity.index("void KOReaderSyncActivity::" + name)
    return activity[start:activity.index("void KOReaderSyncActivity::" + until, start)]


quiet_functions = function("startQuietWifi() {", "startBluetooth() {")
# Keep only code: the block comment that introduces the next function is not part of these.
already_synced = function("completeAlreadySynced() {", "onWifiSelectionComplete(")

# What this test relies on in the parts it does not compile.
on_enter = function("onEnter() {", "onExit() {")
quiet_branch = on_enter.index("if (autoSync && WiFi.status() != WL_CONNECTED) {\n    startQuietWifi();\n    return;\n  }")
assert quiet_branch < on_enter.index("wifiActivated = true;"), "the radio is marked used before it is"
# The only place this screen builds the Wi-Fi Networks screen comes after the quiet branch has returned.
assert activity.count("make_unique<WifiSelectionActivity>") == 1
assert quiet_branch < on_enter.index("make_unique<WifiSelectionActivity>"), \
    "Sync On Book Open can still reach the Wi-Fi Networks screen"
loop = activity[activity.index("void KOReaderSyncActivity::loop() {"):]  # the last function in the file
assert re.match(r"void KOReaderSyncActivity::loop\(\) \{\s*if \(state == JOINING_WIFI\) \{\s*tickQuietWifi\(\);\s*return;\s*\}",
                loop), "loop() no longer runs the quiet join first"
for forbidden in ("WifiSelectionActivity", "startActivityForResult", "NETWORK_LIST"):
    assert forbidden not in quiet_functions, forbidden
# The upload path: an automatic sync returns before the "uploaded" screen is set up.
upload = function("performUpload() {", "onEnter() {")
assert re.search(r"if \(autoSync\) \{\s*returnToReader\(\);\s*return;\s*\}\s*\{\s*RenderLock lock\(\*this\);\s*"
                 r"state = UPLOAD_COMPLETE;", upload), "an automatic upload still stops on the result screen"
# Leaving after the radio was used still restarts the reader (and ble.11's test covers what follows).
assert re.search(r"if \(wifiActivated(?: && !devmode::holdsRadio\(\))?\) \{\s*WiFi\.disconnect\(false\);\s*delay\(30\);\s*silentRestartToReader\(\);\s*\}",
                 activity)

glue = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "network/QuietWifiJoin.h"

// ---- time: delay() and the test's ticks move it
static unsigned long nowMs = 0;
unsigned long millis() { return nowMs; }
void delay(const unsigned long ms) { nowMs += ms; }

#define LOG_INF(...) \
  do {               \
  } while (0)
#define tr(id) #id

struct RenderLock {
  template <class T>
  explicit RenderLock(T&) {}
};

struct MappedInputManager {
  enum class Button { Back };
  bool backReleased = false;
  bool wasReleased(Button) {
    const bool was = backReleased;
    backReleased = false;
    return was;
  }
};

using esp_err_t = int;
constexpr int ESP_OK = 0;
constexpr int ESP_MAC_WIFI_STA = 0;
esp_err_t esp_read_mac(uint8_t* mac, int) {
  for (int i = 0; i < 6; ++i) mac[i] = static_cast<uint8_t>(0xA0 + i);
  return ESP_OK;
}
namespace trustedtime {
int syncs = 0;
void startSync() { ++syncs; }
}  // namespace trustedtime

// ---- the radio
enum wl_status_t { WL_IDLE_STATUS, WL_NO_SSID_AVAIL, WL_CONNECTED, WL_CONNECT_FAILED, WL_DISCONNECTED };
constexpr int16_t WIFI_SCAN_RUNNING = -1;
constexpr int16_t WIFI_SCAN_FAILED = -2;
constexpr int WIFI_STA = 1;
constexpr int WIFI_ALL_CHANNEL_SCAN = 1;
constexpr int WIFI_CONNECT_AP_BY_SIGNAL = 0;

struct AccessPoint {
  std::string ssid;
  int32_t rssi;
  std::string password;
  bool silent = false;  // in range, but a join never completes or fails
};
struct ArduinoString {
  std::string s;
  const char* c_str() const { return s.c_str(); }
};
struct FakeWiFi {
  std::vector<AccessPoint> air;
  bool scanBroken = false;
  bool scanNeverEnds = false;

  bool radioOn = false;
  long scanStartedAt = -1;
  long joinStartedAt = -1;
  std::string joinSsid, joinPassword, hostname;
  std::vector<std::string> calls;

  void persistent(bool) {}
  void mode(int) { radioOn = true; }
  void disconnect(bool = false, bool = false) { joinStartedAt = -1; }
  int16_t scanNetworks(const bool async) {
    assert(async && radioOn);
    scanStartedAt = static_cast<long>(nowMs);
    calls.push_back("scan");
    return WIFI_SCAN_RUNNING;
  }
  int16_t scanComplete() const {
    if (scanBroken || scanStartedAt < 0) return WIFI_SCAN_FAILED;
    if (scanNeverEnds || nowMs - static_cast<unsigned long>(scanStartedAt) < 2500) return WIFI_SCAN_RUNNING;
    return static_cast<int16_t>(air.size());
  }
  ArduinoString SSID(const int i) const { return {air[static_cast<size_t>(i)].ssid}; }
  int32_t RSSI(const int i) const { return air[static_cast<size_t>(i)].rssi; }
  void scanDelete() { calls.push_back("scanDelete"); }
  void setScanMethod(int) {}
  void setSortMethod(int) {}
  void setHostname(const char* name) { hostname = name; }
  void begin(const char* ssid, const char* password = nullptr) {
    assert(radioOn);
    joinSsid = ssid;
    joinPassword = password ? password : "";
    joinStartedAt = static_cast<long>(nowMs);
    calls.push_back(std::string(password ? "begin+password:" : "begin:") + ssid);
  }
  wl_status_t status() const {
    if (joinStartedAt < 0) return WL_DISCONNECTED;
    const unsigned long elapsed = nowMs - static_cast<unsigned long>(joinStartedAt);
    const AccessPoint* ap = nullptr;
    for (const AccessPoint& candidate : air) {
      if (candidate.ssid == joinSsid && (!ap || candidate.rssi > ap->rssi)) ap = &candidate;
    }
    if (!ap) return elapsed >= 2500 ? WL_NO_SSID_AVAIL : WL_DISCONNECTED;
    if (ap->silent) return WL_DISCONNECTED;
    if (ap->password != joinPassword) return elapsed >= 4000 ? WL_CONNECT_FAILED : WL_DISCONNECTED;
    return elapsed >= 3000 ? WL_CONNECTED : WL_DISCONNECTED;
  }
};
static FakeWiFi WiFi;

// ---- the saved networks
struct WifiCredential {
  std::string ssid, password;
};
struct FakeStore {
  std::vector<WifiCredential> saved;
  std::string last;
  int loads = 0;
  int lastWrites = 0;
  void loadFromFile() { ++loads; }
  size_t getCredentialCount() const { return saved.size(); }
  std::optional<std::string> getSsidAt(const size_t i) const {
    return i < saved.size() ? std::optional<std::string>(saved[i].ssid) : std::nullopt;
  }
  std::optional<WifiCredential> findCredential(const std::string& ssid) const {
    for (const WifiCredential& c : saved) {
      if (c.ssid == ssid) return c;
    }
    return std::nullopt;
  }
  bool hasSavedCredential(const std::string& ssid) const { return findCredential(ssid).has_value(); }
  std::string getLastConnectedSsid() const { return last; }
  void setLastConnectedSsid(const std::string& ssid) {
    if (ssid == last) return;
    last = ssid;
    ++lastWrites;
  }
};
static FakeStore WIFI_STORE;

// ---- the sync screen, reduced to what these functions touch
struct KOReaderSyncActivity {
  enum State { WIFI_SELECTION, CONNECTING, SYNCING, SYNC_COMPLETE, JOINING_WIFI };
  State state = WIFI_SELECTION;
  std::string statusMessage;
  bool wifiActivated = false;
  bool autoSync = true;
  QuietWifiJoin quietWifi;
  bool quietWifiStarted = false;
  MappedInputManager mappedInput;

  int returned = 0;       // returnToReader(): the book opens
  int connected = 0;      // onWifiSelectionComplete(true): the sync goes ahead
  int paints = 0;
  int autoReturnsMarked = 0;
  void requestUpdate(bool = false) { ++paints; }
  void returnToReader() { ++returned; }
  void onWifiSelectionComplete(const bool ok) {
    assert(ok);
    ++connected;
  }
  void markAutoReturn() { ++autoReturnsMarked; }

  void startQuietWifi();
  void tickQuietWifi();
  void actOnQuietWifi(QuietWifiJoin::Action action);
  void completeAlreadySynced();
};

""" + quiet_functions + already_synced + r"""

namespace {
struct Outcome {
  bool synced = false;     // the sync went ahead on a network
  bool opened = false;     // gave up and opened the book
  unsigned long ms = 0;    // how long the reader made its owner wait
  bool radioUsed = false;  // wifiActivated: leaving will restart the reader
  std::string on;          // the network joined
  std::vector<std::string> calls;
};

Outcome run(const std::vector<WifiCredential>& saved, const std::vector<AccessPoint>& air, const std::string& last = "",
            const long pressBackAt = -1, const bool scanBroken = false, const bool scanNeverEnds = false) {
  nowMs = 1000;
  WiFi = FakeWiFi{};
  WiFi.air = air;
  WiFi.scanBroken = scanBroken;
  WiFi.scanNeverEnds = scanNeverEnds;
  WIFI_STORE = FakeStore{};
  WIFI_STORE.saved = saved;
  WIFI_STORE.last = last;
  trustedtime::syncs = 0;

  KOReaderSyncActivity screen;
  const unsigned long start = nowMs;
  screen.startQuietWifi();
  assert(screen.state == KOReaderSyncActivity::JOINING_WIFI && screen.paints == 1);
  assert(screen.returned == 0 && screen.connected == 0 && !screen.wifiActivated && !WiFi.radioOn);  // nothing in onEnter
  // The main loop, every 10 ms, for a minute at most.
  while (screen.returned == 0 && screen.connected == 0 && nowMs - start < 60000) {
    if (pressBackAt >= 0 && static_cast<long>(nowMs - start) >= pressBackAt) screen.mappedInput.backReleased = true;
    screen.tickQuietWifi();
    nowMs += 10;
  }
  assert(screen.returned + screen.connected == 1);  // one ending, and always an ending
  Outcome out;
  out.synced = screen.connected == 1;
  out.opened = screen.returned == 1;
  out.ms = nowMs - start;
  out.radioUsed = screen.wifiActivated;
  out.on = out.synced ? WIFI_STORE.last : "";
  out.calls = WiFi.calls;
  if (out.synced) {
    assert(trustedtime::syncs == 1 && WiFi.hostname == "CrossPoint-Reader-A0A1A2A3A4A5" && screen.wifiActivated);
  } else {
    assert(trustedtime::syncs == 0 && WIFI_STORE.lastWrites == 0);
  }
  assert(WIFI_STORE.loads == 1 || (pressBackAt == 0 && WIFI_STORE.loads == 0));
  return out;
}

bool has(const Outcome& o, const std::string& call) {
  for (const std::string& c : o.calls) {
    if (c == call) return true;
  }
  return false;
}
}  // namespace

int main() {
  const WifiCredential home{"Home", "hunter2"}, phone{"Phone", "tether"}, cafe{"Cafe", ""}, work{"Work", "office"};
  const AccessPoint homeAp{"Home", -55, "hunter2"}, phoneAp{"Phone", -45, "tether"}, cafeAp{"Cafe", -70, ""};

  {  // At home, one saved network: straight to it, no scan, about three seconds.
    const Outcome o = run({home}, {homeAp, {"Neighbour", -60, "x"}});
    assert(o.synced && o.on == "Home" && o.radioUsed && o.ms < 3500);
    assert(o.calls == std::vector<std::string>{"begin+password:Home"});
  }
  {  // The reported case's twin: away from the one saved network. The book opens by itself.
    const Outcome o = run({home}, {{"Hotel", -50, "x"}});
    assert(o.opened && !o.synced && o.ms < 3000 && o.radioUsed);
    assert(o.calls == std::vector<std::string>{"begin+password:Home"});
  }
  {  // The saved network is in range but never answers: ten seconds, then the book.
    const Outcome o = run({home}, {{"Home", -88, "hunter2", true}});
    assert(o.opened && o.ms >= 10000 && o.ms < 10500);
  }
  {  // The router's password changed: refused, then the book.
    const Outcome o = run({home}, {{"Home", -55, "new-password"}});
    assert(o.opened && o.ms < 4500);
  }
  {  // Nothing saved at all: the book opens at once and the radio is never started, so no restart.
    const Outcome o = run({}, {homeAp});
    assert(o.opened && o.ms <= 20 && !o.radioUsed && o.calls.empty() && !WiFi.radioOn);
  }
  {  // Several saved, none in range: one scan, then the book. Nothing is joined.
    const Outcome o = run({home, phone, work}, {{"Hotel", -50, "x"}, {"Lobby", -60, ""}});
    assert(o.opened && o.ms < 3000 && o.radioUsed);
    assert(o.calls == (std::vector<std::string>{"scan", "scanDelete"}));
  }
  {  // Several saved, two in range: the one used last time first, though the other is stronger.
    const Outcome o = run({home, phone, work}, {phoneAp, homeAp}, "Home");
    assert(o.synced && o.on == "Home" && o.ms < 6000);
    assert(o.calls == (std::vector<std::string>{"scan", "scanDelete", "begin+password:Home"}));
  }
  {  // No history: the stronger one.
    const Outcome o = run({home, phone}, {homeAp, phoneAp});
    assert(o.synced && o.on == "Phone" && WIFI_STORE.lastWrites == 1);
  }
  {  // Joining the network that was already the last one writes nothing to the card.
    const Outcome o = run({home, phone}, {homeAp}, "Home");
    assert(o.synced && WIFI_STORE.lastWrites == 0);
  }
  {  // The first refuses (password changed), the second is joined.
    const Outcome o = run({home, phone}, {{"Home", -40, "changed"}, phoneAp}, "Home");
    assert(o.synced && o.on == "Phone");
    assert(o.calls == (std::vector<std::string>{"scan", "scanDelete", "begin+password:Home", "begin+password:Phone"}));
  }
  {  // Three in range and the first two refuse: the third is not tried, the book opens.
    const Outcome o = run({home, phone, cafe}, {{"Home", -40, "changed"}, {"Phone", -50, "changed"}, cafeAp});
    assert(o.opened && !has(o, "begin:Cafe") && o.calls.size() == 4);
  }
  {  // Strong networks that are not saved do not use up the two attempts.
    const Outcome o = run({home, phone}, {{"Loud1", -20, "x"}, {"Loud2", -25, "x"}, {"Loud3", -30, ""}, homeAp});
    assert(o.synced && o.on == "Home");
    assert(o.calls == (std::vector<std::string>{"scan", "scanDelete", "begin+password:Home"}));
  }
  {  // An open network is joined without a password.
    const Outcome o = run({cafe, home}, {cafeAp});
    assert(o.synced && o.on == "Cafe" && has(o, "begin:Cafe"));
  }
  {  // The scan fails, or never comes back: the book opens.
    const Outcome failed = run({home, phone}, {homeAp}, "", -1, true);
    assert(failed.opened && failed.ms < 500);
    const Outcome endless = run({home, phone}, {homeAp}, "", -1, false, true);
    assert(endless.opened && endless.ms >= 8000 && endless.ms < 8500);
  }
  {  // Back at any point opens the book at once.
    const Outcome before = run({home}, {homeAp}, "", 0);
    assert(before.opened && before.ms <= 20 && !before.radioUsed && before.calls.empty());
    const Outcome duringJoin = run({home}, {homeAp}, "", 1500);
    assert(duringJoin.opened && duringJoin.ms >= 1500 && duringJoin.ms < 1600 && duringJoin.radioUsed);
    const Outcome duringScan = run({home, phone}, {homeAp}, "", 1000);
    assert(duringScan.opened && duringScan.ms >= 1000 && duringScan.ms < 1200);
  }
  {  // The worst case has an end: two networks that never answer.
    const Outcome o = run({home, phone}, {{"Home", -50, "hunter2", true}, {"Phone", -60, "tether", true}});
    assert(o.opened && o.ms < 2500 + 2 * QuietWifiJoin::JOIN_TIMEOUT_MS + 500);
  }

  {  // After the sync: an automatic one with nothing to report goes straight back to the book.
    KOReaderSyncActivity screen;
    screen.state = KOReaderSyncActivity::SYNCING;
    screen.completeAlreadySynced();
    assert(screen.returned == 1 && screen.paints == 0 && screen.autoReturnsMarked == 0 &&
           screen.state == KOReaderSyncActivity::SYNCING);
    // A sync someone asked for still says "already synced".
    KOReaderSyncActivity manual;
    manual.autoSync = false;
    manual.completeAlreadySynced();
    assert(manual.returned == 0 && manual.paints == 1 && manual.autoReturnsMarked == 1 &&
           manual.state == KOReaderSyncActivity::SYNC_COMPLETE);
  }
  std::puts("glue ok");
  return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="quiet-wifi-") as directory:
    path = Path(directory)
    for name, source in (("machine", machine), ("glue", glue)):
        (path / (name + ".cpp")).write_text(source)
        subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + str(ROOT / "src"),
                        str(path / (name + ".cpp")), "-o", str(path / name)], check=True)
        subprocess.run([str(path / name)], check=True, stdout=subprocess.DEVNULL)
print("Quiet WiFi join tests passed")
