#!/bin/sh
# Refresh Apps On Sleep: the rule, and the guarantees that make it safe.
#
#   1. sleeprefresh::due(), compiled and run (SleepRefreshCore.h is freestanding).
#   2. What main.cpp and the two apps cannot show on a laptop, read from source:
#      - it runs on an attended sleep only, AFTER the sleep screen is up and
#        AFTER Sync On Sleep (so an existing join is reused), and BEFORE the
#        radio is torn down;
#      - the setting gates it, and nothing joins unless something is due;
#      - the headless paths draw nothing and read no input (a paint would put
#        the RSS list over the sleep screen; an input pump would eat the press
#        that is supposed to wake the reader);
#      - it never arms the RTC: no timer wake exists for it.
#
#   host-tests/sleeprefresh/run.sh
set -eu
cd "$(dirname "$0")"
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-sleeprefresh-tests-$(cd ../.. && pwd | cksum | cut -d" " -f1)"
mkdir -p "$BUILD_DIR"
cat > "$BUILD_DIR/test_due.cpp" <<'CPP'
#include <cstdio>
#include "SleepRefreshCore.h"
using sleeprefresh::due;
using sleeprefresh::kIntervalSeconds;
static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL sleeprefresh  line %d: %s\n", __LINE__, #c); } } while (0)
int main() {
  const unsigned T = 1796000000u;  // a trusted 2026 time
  CHECK(due(T, 0));                              // never refreshed
  CHECK(due(0, T));                              // clock unknown: due, the join sets it
  CHECK(due(0, 0));
  CHECK(!due(T, T));                             // just refreshed
  CHECK(!due(T + kIntervalSeconds - 1, T));      // one second short
  CHECK(due(T + kIntervalSeconds, T));           // exactly six hours
  CHECK(due(T + 3 * kIntervalSeconds, T));
  CHECK(due(T, T + 60));                         // stamp in the future: clock went back
  CHECK(kIntervalSeconds == 6u * 3600u);
  CHECK(sleeprefresh::kBudgetMs >= 30000u && sleeprefresh::kBudgetMs <= 120000u);
  static_assert(due(1u, 0u), "constexpr");
  if (!fails) std::printf("PASS sleeprefresh  due(): %d checks\n", checks);
  return fails ? 1 : 0;
}
CPP
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I../../src/apps_local "$BUILD_DIR/test_due.cpp" -o "$BUILD_DIR/test_due"
"$BUILD_DIR/test_due"

cd ../..
python3 - <<'PY'
import re, sys
from pathlib import Path
fails = []
def need(cond, msg):
    if not cond: fails.append(msg)

main = Path("src/main.cpp").read_text()
rss = Path("src/apps_local/rss/RssActivity.cpp").read_text()
wx = Path("src/apps_local/weather/WeatherActivity.cpp").read_text()
hn = Path("src/apps_local/hackernews/HackerNewsActivity.cpp").read_text()
mod = Path("src/apps_local/SleepRefresh.cpp").read_text() + Path("src/apps_local/SleepRefreshCore.h").read_text()

# --- main.cpp: order inside enterDeepSleep ---------------------------------
body = re.search(r"\nvoid enterDeepSleep\(.*?\n\}\n", main, re.S)
need(body, "enterDeepSleep() not found")
if body:
    b = body.group(0)
    i_sleep = b.find("activityManager.goToSleep(fromTimeout);")
    i_sync = b.find("syncBookOnSleep(bluetoothStopped);")
    i_call = b.find("if (!unattended) refreshAppsOnSleep(bluetoothStopped);")
    i_down = b.find("WiFi.mode(WIFI_OFF);")
    need(i_call >= 0, "enterDeepSleep() must call refreshAppsOnSleep on attended sleeps only: `if (!unattended) refreshAppsOnSleep(bluetoothStopped);`")
    need(0 <= i_sleep < i_call, "refreshAppsOnSleep must run after the sleep screen is up (goToSleep)")
    need(0 <= i_sync < i_call, "refreshAppsOnSleep must run after syncBookOnSleep, so an existing join is reused")
    need(0 <= i_call < i_down, "refreshAppsOnSleep must run before the radio is torn down")

fn = re.search(r"static void refreshAppsOnSleep\(const bool allowNetwork\) \{(.*?)\n\}", main, re.S)
need(fn, "main.cpp lost refreshAppsOnSleep()")
if fn:
    f = fn.group(1)
    i_set = f.find("SETTINGS.refreshAppsOnSleep")
    i_due = f.find("sleeprefresh::anyDue(")
    i_join = f.find("joinWifiForSleep(false)")
    i_run = f.find("sleeprefresh::run(")
    need(i_set >= 0 and i_set < i_due, "the setting must be checked first")
    need(0 <= i_due < i_join < i_run, "nothing may join unless something is due: anyDue, then join, then run")

# --- no timer -----------------------------------------------------------------
need(not re.search(r"startDeepSleepArmed|esp_sleep_enable_timer_wakeup|liveTimer", mod),
     "Refresh Apps On Sleep must never arm the RTC")

# --- RSS headless: no paint, no input ----------------------------------------
ra = re.search(r"\nint RssActivity::refreshAll\(\) \{(.*?)\n\}\n", rss, re.S)
need(ra, "RssActivity::refreshAll() not found (expected to return int)")
if ra:
    hb = re.search(r"if \(headless_\) \{(.*?)\} else \{", ra.group(1), re.S)
    need(hb, "refreshAll() must branch on headless_ before painting")
    if hb:
        need(not re.search(r"requestUpdate|pumpRefreshInput|mappedInput", hb.group(1)),
             "refreshAll()'s headless branch must not paint or read input")
    need("writeStamp()" in ra.group(1), "every refresh that read a feed must stamp the profile")
pf = re.search(r"bool RssActivity::pollDuringFetch\(\) \{(.*?)\n\}", rss, re.S)
need(pf and pf.group(1).find("if (headless_)") >= 0 and
     pf.group(1).find("if (headless_)") < pf.group(1).find("pumpRefreshInput"),
     "pollDuringFetch() must answer headless before it pumps input")
ro = re.search(r"int RssActivity::refreshOnSleep\(.*?\{(.*?)\n\}", rss, re.S)
need(ro and ro.group(1).find("headless_ = true") >= 0 and
     ro.group(1).find("headless_ = true") < ro.group(1).find("refreshAll()"),
     "refreshOnSleep() must set headless_ before refreshAll()")
need(ro and "->onEnter(" not in ro.group(1), "refreshOnSleep() must not enter the activity")

# --- Weather headless ---------------------------------------------------------
pr = re.search(r"bool WeatherActivity::pollDuringRequest\(\) \{(.*?)\n\}", wx, re.S)
need(pr and pr.group(1).find("if (headless_)") >= 0 and
     pr.group(1).find("if (headless_)") < pr.group(1).find("mappedInput.update()"),
     "WeatherActivity::pollDuringRequest() must answer headless before it pumps input")
wo = re.search(r"bool WeatherActivity::refreshOnSleep\(.*?\{(.*?)\n\}", wx, re.S)
need(wo and wo.group(1).find("headless_ = true") >= 0 and
     wo.group(1).find("headless_ = true") < wo.group(1).find("fetchForecast()"),
     "WeatherActivity::refreshOnSleep() must set headless_ before fetching")

# --- Hacker News headless -----------------------------------------------------
sr = Path("src/apps_local/SleepRefresh.cpp").read_text()
ad = re.search(r"bool anyDue\(.*?\{(.*?)\n\}", sr, re.S)
need(ad and "HackerNewsActivity::sleepRefreshDue()" in ad.group(1), "anyDue() must ask Hacker News")
rn = re.search(r"void run\(.*?\{(.*?)\n\}", sr, re.S)
need(rn and re.search(r"if \(HackerNewsActivity::sleepRefreshDue\(\)\) \{\s*hn = HackerNewsActivity::refreshOnSleep\(", rn.group(1)),
     "run() must refresh Hacker News only when it is due")
def body(name):
    m = re.search(r"\n[\w:<>,\s]*HackerNewsActivity::" + name + r"\(.*?\) \{(.*?)\n\}\n", hn, re.S)
    need(m, "HackerNewsActivity::%s() not found" % name)
    return m.group(1) if m else ""
ho = body("refreshOnSleep")
need(ho.find("headless_ = true") >= 0 and ho.find("headless_ = true") < ho.find("fetchFrontPage()"),
     "HackerNewsActivity::refreshOnSleep() must set headless_ before fetching")
need("->onEnter(" not in ho, "HackerNewsActivity::refreshOnSleep() must not enter the activity")
need("lastStatus() == 429" in ho, "the read ahead must stop on the extractor's rate limit (429)")
need("kMinReadAheadMs" in ho, "no read ahead may start without kMinReadAheadMs of budget left")
# Everything the headless path runs must draw nothing and read no input.
for name in ("refreshOnSleep", "fetchFrontPage", "parseFrontPage", "keepFrontPage", "extractArticle", "keepArticle"):
    need(not re.search(r"requestUpdate|RenderLock|showNotice|showDocument|mappedInput\.|ensureConnected|startActivityForResult",
                       body(name)),
         "HackerNewsActivity::%s() runs headless and must not paint, read input or raise the picker" % name)
ea = body("extractArticle")
need(re.search(r"if \(headless && static_cast<int32_t>\(millis\(\) - deadline\) >= 0\)", ea),
     "extractArticle() must give up at the deadline when headless")
sd = body("sleepRefreshDue")
need("Storage.exists(" in sd and sd.find("Storage.exists(") < sd.find("sleeprefresh::due("),
     "Hacker News is due only once a front page has been loaded on the card")

if fails:
    for f in fails: print("FAIL sleeprefresh ", f)
    sys.exit(1)
print("PASS sleeprefresh  after the sleep screen, joins only when due, draws nothing, no timer")
PY
