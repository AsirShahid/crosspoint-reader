#include "NetMeter.h"

#include <Arduino.h>
#include <Logging.h>
#include <SecureNetTrace.h>

#include <cstdio>
#include <cstring>
#include <mutex>

#ifndef SIMULATOR
#include <WiFi.h>
#include <esp_wifi.h>
#endif

#include "../activities/ActivityManager.h"

namespace netmeter {
namespace {

constexpr const char* kTag = "NET";
// A screen showing the meter is repainted this often while a request runs.
// The panel takes about 610 ms a frame on the X4 Pro (device log, 2026-12-09),
// so this keeps the glass under a third busy and still reads as live.
constexpr uint32_t kRepaintMs = 2500;
// The heap's largest block is a walk of the free list; twice a second is plenty
// to catch the low point of a transfer.
constexpr uint32_t kHeapSampleMs = 500;

struct Record {
  bool active = false;
  int depth = 0;
  char tag[8] = "";
  char name[72] = "";
  char host[40] = "";
  uint32_t startedMs = 0;
  uint32_t attemptStartedMs = 0;
  uint32_t firstByteMs = 0;  // 0 until the first body byte
  uint32_t lastByteMs = 0;
  uint32_t bytes = 0;
  uint32_t total = 0;
  uint8_t attempts = 0;
  uint8_t handshakes = 0;
  uint8_t traceLines = 0;
  // The first handshake of this request, which is the one a slow start is in.
  uint32_t tcpMs = 0;
  uint32_t tlsMs = 0;
  char tlsVersion[12] = "";
  uint16_t maxFragment = 0;
  GapTally gaps;
  RateWindow rate;
  int8_t rssiStart = 0;
  uint8_t channel = 0;
  uint32_t freeStart = 0;
  uint32_t blockStart = 0;
  uint32_t blockMin = 0;
  uint32_t lastHeapMs = 0;
  // Away from the socket (spentInData / spentInPoll).
  uint32_t dataMs = 0;
  uint32_t dataMaxMs = 0;
  uint32_t pollMs = 0;
  uint32_t pollMaxMs = 0;
  uint32_t polls = 0;
};

std::mutex lock;
Record rec;
uint32_t lastRepaintMs = 0;
uint32_t lastEndedMs = 0;  // when the last request finished, for ranSince()

uint32_t now() { return millis(); }

int8_t currentRssi() {
#ifndef SIMULATOR
  if (WiFi.status() == WL_CONNECTED) return static_cast<int8_t>(WiFi.RSSI());
#endif
  return 0;
}

void sampleHeap(Record& r, const uint32_t at) {
#ifndef SIMULATOR
  if (r.lastHeapMs != 0 && at - r.lastHeapMs < kHeapSampleMs) return;
  r.lastHeapMs = at;
  const uint32_t block = ESP.getMaxAllocHeap();
  if (r.blockMin == 0 || block < r.blockMin) r.blockMin = block;
#else
  (void)r;
  (void)at;
#endif
}

void maybeRepaint(const uint32_t at) {
  if (at - lastRepaintMs < kRepaintMs) return;
  lastRepaintMs = at;
  if (activityManager.currentDrawsNetMeter()) activityManager.requestUpdate(true);
}

const char* phyName() {
#ifndef SIMULATOR
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return "?";
  if (ap.phy_11ax) return "11ax";
  if (ap.phy_11n) return "11n";
  if (ap.phy_11g) return "11g";
  if (ap.phy_11b) return "11b";
#endif
  return "?";
}

void onTrace(const char* line) {
  {
    std::lock_guard<std::mutex> guard(lock);
    if (rec.active && rec.traceLines < 0xFF) ++rec.traceLines;
  }
  LOG_INF(kTag, "%s", line);
}

void onHandshake(const freeink::TlsHandshakeInfo& info) {
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return;
  if (rec.handshakes < 0xFF) ++rec.handshakes;
  if (rec.handshakes > 1) return;
  rec.tcpMs = info.tcpMs;
  rec.tlsMs = info.handshakeMs;
  snprintf(rec.tlsVersion, sizeof(rec.tlsVersion), "%s", info.version ? info.version : "");
  rec.maxFragment = info.maxFragment;
}

}  // namespace

void begin(const char* url, const char* tag) {
  const uint32_t at = now();
  std::lock_guard<std::mutex> guard(lock);
  if (rec.active) {
    ++rec.depth;
    return;
  }
  rec = Record{};
  rec.active = true;
  rec.depth = 1;
  snprintf(rec.tag, sizeof(rec.tag), "%s", tag ? tag : "");
  logName(url, rec.name, sizeof(rec.name));
  hostOf(url, rec.host, sizeof(rec.host));
  rec.startedMs = at;
  rec.rate.reset(at);
  rec.rssiStart = currentRssi();
#ifndef SIMULATOR
  rec.channel = static_cast<uint8_t>(WiFi.channel());
  rec.freeStart = ESP.getFreeHeap();
  rec.blockStart = ESP.getMaxAllocHeap();
  rec.blockMin = rec.blockStart;
  rec.lastHeapMs = at;
#endif
  // The first frame of a waiting screen is already on the glass; the next one
  // is due a full interval from now, not at once.
  lastRepaintMs = at;
}

void attempt() {
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return;
  if (rec.attempts < 0xFF) ++rec.attempts;
  rec.attemptStartedMs = now();
}

void bytes(const size_t n) {
  if (n == 0) return;
  const uint32_t at = now();
  {
    std::lock_guard<std::mutex> guard(lock);
    if (!rec.active) return;
    if (rec.firstByteMs == 0) {
      rec.firstByteMs = at;
    } else {
      rec.gaps.note(at - rec.lastByteMs);
    }
    rec.lastByteMs = at;
    rec.bytes += static_cast<uint32_t>(n);
    rec.rate.note(at, rec.bytes);
    sampleHeap(rec, at);
  }
  maybeRepaint(at);
}

void spentInData(const uint32_t ms) {
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return;
  rec.dataMs += ms;
  if (ms > rec.dataMaxMs) rec.dataMaxMs = ms;
}

void spentInPoll(const uint32_t ms) {
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return;
  rec.pollMs += ms;
  ++rec.polls;
  if (ms > rec.pollMaxMs) rec.pollMaxMs = ms;
}

void rewound() {
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return;
  rec.bytes = 0;
  rec.rate.reset(now());
}

void total(const size_t whole) {
  if (whole == 0) return;
  std::lock_guard<std::mutex> guard(lock);
  if (rec.active) rec.total = static_cast<uint32_t>(whole);
}

void tick() {
  const uint32_t at = now();
  {
    std::lock_guard<std::mutex> guard(lock);
    if (!rec.active) return;
    rec.rate.note(at, rec.bytes);
    sampleHeap(rec, at);
  }
  maybeRepaint(at);
}

void finish(const int status, const char* outcome) {
  Record r;
  {
    std::lock_guard<std::mutex> guard(lock);
    if (!rec.active) return;
    if (--rec.depth > 0) return;
    r = rec;
    rec.active = false;
    lastEndedMs = now();
  }
  const uint32_t at = now();
  const uint32_t ms = at - r.startedMs;
  // Bytes over the time the body was actually arriving, which is the speed of
  // the link; bytes over the whole request would fold the connect into it.
  const uint32_t bodyMs = r.firstByteMs != 0 ? r.lastByteMs - r.firstByteMs : 0;
  const uint32_t bodyRate = bodyMs > 0 ? static_cast<uint32_t>((static_cast<uint64_t>(r.bytes) * 1000u) / bodyMs) : 0;
  char rate[16];
  formatRate(bodyRate, rate, sizeof(rate));
  char size[24] = "";
  if (r.total > 0) snprintf(size, sizeof(size), " of %u", static_cast<unsigned>(r.total));

  // A request that went cleanly and quickly is one line: the log holds 24 KB
  // between uploads, and a sleep refresh that reads twenty articles would
  // otherwise spend most of it saying nothing went wrong.
  const bool clean = outcome != nullptr && strcmp(outcome, "complete") == 0 && r.attempts <= 1 && r.traceLines == 0;
  if (clean && ms < 3000) {
    LOG_INF(kTag, "%s %s: complete, status %d, %u B in %u ms, rssi %d dBm", r.tag, r.name, status,
            static_cast<unsigned>(r.bytes), static_cast<unsigned>(ms), static_cast<int>(r.rssiStart));
    return;
  }
  LOG_INF(kTag, "%s %s: %s, status %d, %u%s B in %u ms, %s", r.tag, r.name, outcome ? outcome : "", status,
          static_cast<unsigned>(r.bytes), size, static_cast<unsigned>(ms), rate);

  char first[24];
  if (r.firstByteMs != 0) {
    snprintf(first, sizeof(first), "%u ms", static_cast<unsigned>(r.firstByteMs - r.startedMs));
  } else {
    snprintf(first, sizeof(first), "never");
  }
  char tls[64];
  if (r.handshakes > 0) {
    char records[16];
    if (r.maxFragment > 0) {
      snprintf(records, sizeof(records), "%u B", static_cast<unsigned>(r.maxFragment));
    } else {
      snprintf(records, sizeof(records), "16 KB");
    }
    snprintf(tls, sizeof(tls), "tcp %u ms, tls %u ms %s, %s records", static_cast<unsigned>(r.tcpMs),
             static_cast<unsigned>(r.tlsMs), r.tlsVersion, records);
  } else {
    snprintf(tls, sizeof(tls), "no handshake");
  }
  const int8_t rssiEnd = currentRssi();
  uint32_t blockEnd = 0;
#ifndef SIMULATOR
  blockEnd = ESP.getMaxAllocHeap();
#endif
  // Start/end/lowest of the largest free block: a TLS record needs ~17 KB in
  // one piece, so a low point under that explains a read that died mid-body.
  LOG_INF(kTag,
          "  first byte %s, %u conn, %s, longest gap %u ms (%u over 2 s), rssi %d/%d dBm ch %u, "
          "block %u/%u/%u KB, free %u KB%s",
          first, static_cast<unsigned>(r.attempts), tls, static_cast<unsigned>(r.gaps.longestMs),
          static_cast<unsigned>(r.gaps.longGaps), static_cast<int>(r.rssiStart), static_cast<int>(rssiEnd),
          static_cast<unsigned>(r.channel), static_cast<unsigned>(r.blockStart / 1024u),
          static_cast<unsigned>(blockEnd / 1024u), static_cast<unsigned>(r.blockMin / 1024u),
          static_cast<unsigned>(r.freeStart / 1024u), r.traceLines > 0 ? ", NET lines above say why" : "");
  // The rest of the time was the socket: the link, the TLS layer or the server.
  // A large share here instead points at the reader's own work in the loop.
  LOG_INF(kTag, "  reader busy %u ms in data (longest %u ms), %u ms in input over %u polls (longest %u ms)",
          static_cast<unsigned>(r.dataMs), static_cast<unsigned>(r.dataMaxMs), static_cast<unsigned>(r.pollMs),
          static_cast<unsigned>(r.polls), static_cast<unsigned>(r.pollMaxMs));
}

View snapshot() {
  View v;
  const uint32_t at = now();
  std::lock_guard<std::mutex> guard(lock);
  if (!rec.active) return v;
  v.active = true;
  v.receiving = rec.firstByteMs != 0;
  snprintf(v.host, sizeof(v.host), "%s", rec.host);
  v.bytes = rec.bytes;
  v.total = rec.total;
  v.rateBps = rec.rate.rate(at);
  v.elapsedMs = at - rec.startedMs;
  v.quietMs = rec.firstByteMs != 0 ? at - rec.lastByteMs : v.elapsedMs;
  v.attempts = rec.attempts;
  return v;
}

bool ranSince(const uint32_t sinceMs) {
  std::lock_guard<std::mutex> guard(lock);
  if (rec.active) return true;
  return lastEndedMs != 0 && static_cast<int32_t>(lastEndedMs - sinceMs) >= 0;
}

void describeLink(char* out, const size_t cap) {
  if (cap == 0) return;
#ifndef SIMULATOR
  if (WiFi.status() != WL_CONNECTED) {
    snprintf(out, cap, "no Wi-Fi");
    return;
  }
  snprintf(out, cap, "rssi %d dBm, channel %d, %s", static_cast<int>(WiFi.RSSI()), static_cast<int>(WiFi.channel()),
           phyName());
#else
  snprintf(out, cap, "simulated");
  (void)phyName;
#endif
}

void installHooks() {
  freeink::setNetTrace(&onTrace);
  freeink::setTlsHandshakeHook(&onHandshake);
}

}  // namespace netmeter
