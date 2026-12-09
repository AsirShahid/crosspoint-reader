#pragma once

#include <Arduino.h>
#include <Logging.h>
#include <WiFi.h>

#include "DevMode.h"

// One re-association, for a request that got no answer at all.
//
// A reader that has sat asleep, or that idled between fetches with modem sleep
// on, can end up associated in status only: the access point dropped it, WiFi
// still reports WL_CONNECTED, and every SYN goes into the void until the
// station rejoins. That reads from the outside as "it thinks it is connected
// but it is not": the Wi-Fi screen says connected, and Weather, HOOPS, Hacker
// News, the book sync and Check for Updates all fail while a phone on the same
// network works.
//
// Rather than making the person open Wi-Fi and pick the network again, a
// request that never got a response drops the association, rejoins once and is
// run again. A link that is genuinely down costs one bounded wait (8 s) and
// then fails as before.
namespace radiorecovery {

constexpr unsigned long kRejoinWaitMs = 8000;

inline bool reassociate() {
#ifdef SIMULATOR
  return false;
#else
  // Developer Mode's page owns the radio for its whole life; re-joining under
  // it would fight the connection it is serving.
  if (devmode::holdsRadio()) return false;
  if (WiFi.getMode() == WIFI_MODE_NULL) return false;
  LOG_INF("WIFI", "no answer from the host; re-joining the access point once (status %d)",
          static_cast<int>(WiFi.status()));
  const unsigned long started = millis();
  WiFi.disconnect(false);
  delay(50);
  WiFi.reconnect();
  const unsigned long deadline = millis() + kRejoinWaitMs;
  while (WiFi.status() != WL_CONNECTED && millis() < deadline) delay(50);
  const bool up = WiFi.status() == WL_CONNECTED;
  LOG_INF("WIFI", "re-join %s after %lu ms", up ? "connected" : "failed",
          static_cast<unsigned long>(millis() - started));
  return up;
#endif
}

}  // namespace radiorecovery
