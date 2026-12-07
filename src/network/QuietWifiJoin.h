#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Joining a saved Wi-Fi network when nobody asked for it: a sync that started on its own (Sync On
// Book Open). It tries what is saved and in range, and gives up quietly. It has no way to show a
// network list or ask for a password; that is the Wi-Fi Networks screen (WifiSelectionActivity), for
// a person choosing a network, and it is not involved here.
//
// Decisions only. The caller owns the radio and does what each Action says.
// Host-tested: test/test_quiet_wifi_join.py.
class QuietWifiJoin {
 public:
  enum class Action : uint8_t {
    Wait,       // nothing to do yet
    Scan,       // start a scan, then report it through scanned()
    Join,       // join target(), then report it through linked()
    Connected,  // on the network
    GiveUp,     // no saved network answered: carry on without one
  };
  enum class Scan : uint8_t { Running, Failed, Done };
  enum class Link : uint8_t { Pending, Up, Refused };
  // A saved network the scan found. One network may be listed once per access point.
  struct Seen {
    std::string ssid;
    int32_t rssi;
  };

  static constexpr unsigned long SCAN_TIMEOUT_MS = 8000;
  // Per network, as the join on the way into sleep (joinWifiForSleep in main.cpp).
  static constexpr unsigned long JOIN_TIMEOUT_MS = 10000;
  // A network can be in range and still refuse (changed password, weak signal), so a second one
  // gets a turn. No more: someone is waiting for their book.
  static constexpr size_t MAX_ATTEMPTS = 2;

  // savedCount: how many networks are saved. onlySsid: that network when there is exactly one; it
  // is joined directly, since a scan would only say whether to bother.
  Action start(const unsigned long now, const size_t savedCount, const std::string& onlySsid) {
    queue.clear();
    next = 0;
    if (savedCount == 0 || (savedCount == 1 && onlySsid.empty())) return finish(Action::GiveUp);
    if (savedCount == 1) {
      queue.push_back(onlySsid);
      return joinNext(now);
    }
    phase = Phase::Scanning;
    startedAt = now;
    return Action::Scan;
  }

  // While scanning() is true. savedInRange matters only when scan is Done; lastSsid is the network
  // joined last time, tried first when it is in range.
  Action scanned(const unsigned long now, const Scan scan, const std::vector<Seen>& savedInRange,
                 const std::string& lastSsid) {
    if (phase != Phase::Scanning) return Action::Wait;
    if (scan == Scan::Failed) return finish(Action::GiveUp);
    if (scan == Scan::Running) return now - startedAt >= SCAN_TIMEOUT_MS ? finish(Action::GiveUp) : Action::Wait;

    // Strongest entry of each network, then the last-used network first and the rest by signal.
    std::vector<Seen> best;
    for (const Seen& seen : savedInRange) {
      if (seen.ssid.empty()) continue;
      const auto same = std::find_if(best.begin(), best.end(), [&](const Seen& b) { return b.ssid == seen.ssid; });
      if (same == best.end()) {
        best.push_back(seen);
      } else if (seen.rssi > same->rssi) {
        same->rssi = seen.rssi;
      }
    }
    std::stable_sort(best.begin(), best.end(), [&](const Seen& a, const Seen& b) {
      const bool aLast = a.ssid == lastSsid;
      const bool bLast = b.ssid == lastSsid;
      if (aLast != bLast) return aLast;
      return a.rssi > b.rssi;
    });
    for (size_t i = 0; i < best.size() && i < MAX_ATTEMPTS; ++i) queue.push_back(best[i].ssid);
    return joinNext(now);
  }

  // While joining() is true.
  Action linked(const unsigned long now, const Link link) {
    if (phase != Phase::Joining) return Action::Wait;
    if (link == Link::Up) return finish(Action::Connected);
    if (link == Link::Refused || now - startedAt >= JOIN_TIMEOUT_MS) return joinNext(now);
    return Action::Wait;
  }

  bool scanning() const { return phase == Phase::Scanning; }
  bool joining() const { return phase == Phase::Joining; }
  bool finished() const { return phase == Phase::Finished; }
  // The network to join, or the one joined. Valid from the first Action::Join.
  const std::string& target() const { return current; }

 private:
  enum class Phase : uint8_t { Idle, Scanning, Joining, Finished };

  Action finish(const Action result) {
    phase = Phase::Finished;
    return result;
  }

  Action joinNext(const unsigned long now) {
    if (next >= queue.size()) return finish(Action::GiveUp);
    current = queue[next++];
    phase = Phase::Joining;
    startedAt = now;
    return Action::Join;
  }

  Phase phase = Phase::Idle;
  unsigned long startedAt = 0;
  std::vector<std::string> queue;
  size_t next = 0;
  std::string current;
};
