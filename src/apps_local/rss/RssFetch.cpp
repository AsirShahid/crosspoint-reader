#include "RssFetch.h"

#include <Arduino.h>
#include <Logging.h>
#include <ResumableFetch.h>
#include <WiFi.h>

#include "../../network/NetMeter.h"
#include "../../network/RadioRecovery.h"
#include "../../network/WifiPowerSaveGuard.h"

namespace rss {
namespace {

// The same 60 s a socket operation that HttpDownloader waits. This was 20 s,
// and on the X4 Pro Weather (a 4 KB geocoder answer a server returns in half a
// second) and every HOOPS feed failed on it while XKCD and Check for Updates,
// which wait 60 s, got through: a TLS handshake on this radio can outlast 20 s.
// A dead host costs more now, but every caller polls Back and the sleep
// refresh has its own deadline, so nothing waits on it unstoppably.
constexpr uint32_t kTimeoutMs = 60000;
constexpr unsigned long kPollMs = 50;

}  // namespace

FetchOutcome fetchStreaming(const std::string& url, const std::function<bool(const uint8_t*, size_t)>& onData,
                            const std::function<bool()>& poll) {
  FetchOutcome outcome;
  // Entering the TLS stack with no radio panics the device rather than failing
  // (HttpDownloader.cpp says how Trivia found that out).
  if (WiFi.status() != WL_CONNECTED) {
    LOG_ERR("RSS", "no Wi-Fi; not fetching %s", url.c_str());
    return outcome;
  }
  WifiPowerSaveGuard psGuard;
  // FORK: the download meter and its two log lines (network/NetMeter.h).
  netmeter::Transfer meter(url.c_str(), "RSS");
  freeink::FetchSink sink;
  sink.write = [&onData](const uint8_t* data, const size_t len) {
    // Timed: parsing and the card writes for each post happen in here, inside
    // the read loop, so their cost reads as a slow link unless it is counted.
    const unsigned long started = millis();
    const bool keep = onData(data, len);
    netmeter::spentInData(static_cast<uint32_t>(millis() - started));
    if (!keep) return false;
    netmeter::bytes(len);
    return true;
  };
  sink.progress = [](size_t, const size_t total) { netmeter::total(total); };
  unsigned long lastPoll = 0;
  bool aborted = false;
  const auto shouldAbort = [&poll, &lastPoll, &aborted] {
    const unsigned long now = millis();
    if (!aborted && poll && now - lastPoll >= kPollMs) {
      lastPoll = now;
      netmeter::tick();
      const unsigned long started = millis();
      aborted = poll();
      netmeter::spentInPoll(static_cast<uint32_t>(millis() - started));
    }
    return aborted;
  };
  const auto attempt = [&]() {
  return freeink::fetchResumable(
      url, freeink::FetchOptions{},
      [](freeink::SecureHttpClient& http, bool) {
        // Runs once per connection: the first, each resume after a drop, and
        // each redirect hop.
        netmeter::attempt();
        http.setTimeout(kTimeoutMs);
        // As HttpDownloader does, for every fetch in this firmware.
        http.setInsecure();
        http.setUserAgent("CrossPlay-ESP32-" CROSSPOINT_VERSION);
      },
      sink, shouldAbort);
  };
  freeink::FetchResult result = attempt();
  // Nothing came back at all: the link may be associated in status only. One
  // re-join and one more try, as HttpDownloader does (RadioRecovery.h), so
  // Weather, HOOPS and RSS recover from a stale association by themselves.
  if (result.status < 0 && !result.aborted && !result.stopped && !aborted) {
    if (radiorecovery::reassociate()) result = attempt();
  }
  outcome.status = result.status < 0 ? 0 : result.status;
  outcome.bytes = result.bytes;
  outcome.complete = result.complete && result.status >= 200 && result.status < 300;
  outcome.stopped = result.stopped;
  outcome.aborted = result.aborted || aborted;
  meter.finish(result.status, outcome.complete  ? "complete"
                              : outcome.aborted ? "stopped"
                              : outcome.stopped ? "ended by the reader"
                              : result.status < 0 ? "no answer"
                                                  : "cut short");
  return outcome;
}

}  // namespace rss
