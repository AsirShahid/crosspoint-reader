#pragma once

// The download meter's arithmetic and its words, freestanding so
// host-tests/netmeter can check them without a radio. NetMeter.h is the device
// half: the fetch paths feed it, screens read a View from it.
//
// Why a meter at all: a refresh that sat on "REFRESHING / Tom Ziller / 2 of 9"
// for three minutes looked exactly like a reader that had hung. It was moving
// 38 KB at 0.2 KB/s and then reconnecting, and nothing on the glass or in the
// log could say which. Now the screen says how much, how fast, and when
// nothing is arriving at all.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace netmeter {

// One transfer, as a screen draws it.
struct View {
  bool active = false;     // a request is under way
  bool receiving = false;  // its body has started arriving
  char host[40] = "";
  uint32_t bytes = 0;      // body bytes so far, every connection of this transfer
  uint32_t total = 0;      // the whole body when the server said, else 0
  uint32_t rateBps = 0;    // over the last few seconds, not since the start
  uint32_t elapsedMs = 0;  // since the request began
  uint32_t quietMs = 0;    // since the last body byte; before the first, since the start
  uint8_t attempts = 0;    // connections opened; 2 and up means it lost one and came back
};

// Quiet this long and the line says so instead of quoting a speed that is
// only the tail of a burst.
constexpr uint32_t kStalledMs = 3000;

// 0..100, or -1 when the size is unknown.
inline int percent(const View& v) {
  if (v.total == 0) return -1;
  if (v.bytes >= v.total) return 100;
  return static_cast<int>((static_cast<uint64_t>(v.bytes) * 100u) / v.total);
}

// "512 B", "38 KB", "1.4 MB". KB are 1024 bytes, rounded down, the way a
// counter that only ever climbs should read.
inline void formatBytes(const uint32_t bytes, char* out, const size_t cap) {
  if (bytes < 1024u) {
    snprintf(out, cap, "%u B", static_cast<unsigned>(bytes));
  } else if (bytes < 1024u * 1024u) {
    snprintf(out, cap, "%u KB", static_cast<unsigned>(bytes / 1024u));
  } else {
    const uint32_t tenths = static_cast<uint32_t>((static_cast<uint64_t>(bytes) * 10u) / (1024u * 1024u));
    snprintf(out, cap, "%u.%u MB", static_cast<unsigned>(tenths / 10u), static_cast<unsigned>(tenths % 10u));
  }
}

// "0.2 KB/s", "3.1 KB/s", "140 KB/s". One decimal under 10 KB/s, where the
// difference between 0.2 and 2 is the whole story.
inline void formatRate(const uint32_t bps, char* out, const size_t cap) {
  const uint32_t tenths = (bps * 10u + 512u) / 1024u;
  if (tenths < 100u) {
    snprintf(out, cap, "%u.%u KB/s", static_cast<unsigned>(tenths / 10u), static_cast<unsigned>(tenths % 10u));
  } else {
    snprintf(out, cap, "%u KB/s", static_cast<unsigned>((bps + 512u) / 1024u));
  }
}

// The meter's one line:
//   connecting       "Connecting to teamziller.com, 8 s"
//   connecting again "Reconnecting (try 2), 8 s"
//   moving           "38 KB of 100 KB at 3.1 KB/s"
//   moving, no size  "214 KB at 3.4 KB/s, 64 s"
//   nothing arriving "38 KB of 100 KB, nothing for 12 s"
inline void describe(const View& v, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (!v.active) return;
  const unsigned elapsedS = static_cast<unsigned>(v.elapsedMs / 1000u);
  if (!v.receiving || v.bytes == 0) {
    if (v.attempts > 1) {
      snprintf(out, cap, "Reconnecting (try %u), %u s", static_cast<unsigned>(v.attempts), elapsedS);
    } else {
      snprintf(out, cap, "Connecting to %s, %u s", v.host[0] ? v.host : "the site", elapsedS);
    }
    return;
  }
  char got[16];
  formatBytes(v.bytes, got, sizeof(got));
  char whole[16] = "";
  if (v.total > 0) formatBytes(v.total, whole, sizeof(whole));
  const char* of = v.total > 0 ? " of " : "";
  if (v.quietMs >= kStalledMs) {
    if (v.attempts > 1 && v.quietMs >= 2 * kStalledMs) {
      snprintf(out, cap, "%s%s%s, reconnecting (try %u)", got, of, whole, static_cast<unsigned>(v.attempts));
    } else {
      snprintf(out, cap, "%s%s%s, nothing for %u s", got, of, whole, static_cast<unsigned>(v.quietMs / 1000u));
    }
    return;
  }
  char rate[16];
  formatRate(v.rateBps, rate, sizeof(rate));
  if (v.total > 0) {
    snprintf(out, cap, "%s of %s at %s", got, whole, rate);
  } else {
    snprintf(out, cap, "%s at %s, %u s", got, rate, elapsedS);
  }
}

// Bytes per second over roughly the last four seconds. A sample every half
// second at most, so a burst of 2 KB reads does not fill the window with one
// instant and call it the rate.
class RateWindow {
 public:
  static constexpr uint32_t kSampleMs = 500;
  static constexpr int kSamples = 9;  // eight intervals: four seconds

  void reset(const uint32_t nowMs) {
    count_ = 0;
    head_ = 0;
    push(nowMs, 0);
  }
  // Called with the running byte count whenever bytes arrive or time passes.
  void note(const uint32_t nowMs, const uint32_t bytes) {
    lastMs_ = nowMs;
    lastBytes_ = bytes;
    if (count_ == 0 || nowMs - newest().ms >= kSampleMs) push(nowMs, bytes);
  }
  uint32_t rate(const uint32_t nowMs) const {
    if (count_ == 0) return 0;
    const Sample& oldest = samples_[(head_ + kSamples - count_) % kSamples];
    const uint32_t span = nowMs - oldest.ms;
    if (span < kSampleMs) return 0;
    const uint32_t bytes = (lastBytes_ > oldest.bytes ? lastBytes_ - oldest.bytes : 0);
    return static_cast<uint32_t>((static_cast<uint64_t>(bytes) * 1000u) / span);
  }

 private:
  struct Sample {
    uint32_t ms = 0;
    uint32_t bytes = 0;
  };
  const Sample& newest() const { return samples_[(head_ + kSamples - 1) % kSamples]; }
  void push(const uint32_t ms, const uint32_t bytes) {
    samples_[head_] = Sample{ms, bytes};
    head_ = (head_ + 1) % kSamples;
    if (count_ < kSamples) ++count_;
    lastMs_ = ms;
    lastBytes_ = bytes;
  }
  Sample samples_[kSamples];
  int head_ = 0;
  int count_ = 0;
  uint32_t lastMs_ = 0;
  uint32_t lastBytes_ = 0;
};

// Gaps between body reads: the longest, and how many ran two seconds or more.
// A link that is merely slow moves a little every few hundred milliseconds; a
// link that is losing packets moves in bursts with seconds of nothing between,
// which is a retransmit timer, and these two numbers tell the two apart.
struct GapTally {
  static constexpr uint32_t kLongGapMs = 2000;
  uint32_t longestMs = 0;
  uint16_t longGaps = 0;
  void note(const uint32_t gapMs) {
    if (gapMs > longestMs) longestMs = gapMs;
    if (gapMs >= kLongGapMs && longGaps < 0xFFFF) ++longGaps;
  }
};

// The host of a URL, into out: "https://www.teamziller.com/rss/" gives
// "www.teamziller.com". Empty when there is none.
inline void hostOf(const char* url, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (url == nullptr) return;
  const char* start = strstr(url, "://");
  start = start ? start + 3 : url;
  // Credentials before an @ are not part of the name and never go in a log.
  const char* at = strchr(start, '@');
  const char* slash = strchr(start, '/');
  if (at != nullptr && (slash == nullptr || at < slash)) start = at + 1;
  size_t n = 0;
  while (start[n] != '\0' && start[n] != '/' && start[n] != ':' && start[n] != '?' && start[n] != '#') ++n;
  if (n >= cap) n = cap - 1;
  memcpy(out, start, n);
  out[n] = '\0';
}

// Host and path without the query, cut to fit: what a log line names a
// request by. Queries carry keys and tokens; they never go in the log.
inline void logName(const char* url, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (url == nullptr) return;
  char host[64];
  hostOf(url, host, sizeof(host));
  const char* start = strstr(url, "://");
  start = start ? start + 3 : url;
  const char* path = strchr(start, '/');
  size_t pathLen = 0;
  if (path != nullptr) {
    while (path[pathLen] != '\0' && path[pathLen] != '?' && path[pathLen] != '#') ++pathLen;
  }
  snprintf(out, cap, "%s%.*s", host, static_cast<int>(pathLen), path ? path : "");
}

}  // namespace netmeter
