#pragma once

// The download meter, device half. Every request through HttpDownloader and
// rss::fetchStreaming reports here: bytes as they arrive, each connection it
// opens, how its handshake went, and how it ended. Two things come of it.
//
//   1. A screen that is waiting on a download can draw how much has come and
//      how fast (View, from snapshot()), and is repainted every few seconds
//      while it waits (Activity::drawsNetMeter).
//   2. Each request leaves two lines in the device log with what a slow or
//      failed download needs to be told apart: time to first byte, the TLS
//      handshake and the record size the server agreed to, reconnects, gaps in
//      the body, the signal at each end, and the heap. Before this the log had
//      "64023ms, status 200, malformed" and the rest was a guess.
//
// One request at a time, as the firmware runs them. A request started inside
// another (a redirect helper, a nested fetch) counts toward the outer one.

#include <cstddef>
#include <cstdint>

#include "NetMeterCore.h"

namespace netmeter {

// Brackets one request. `tag` names the path in the log ("HTTP", "RSS").
void begin(const char* url, const char* tag);
// A connection is about to be opened for it (the first, a reconnect after a
// drop, or a hop after a redirect).
void attempt();
// Body bytes arrived and went to the caller.
void bytes(size_t n);
// The sink was rewound: the server is sending the body again from byte 0.
void rewound();
// The whole body's size, when the server gave one. 0 leaves it unknown.
void total(size_t whole);
// Time the fetch loop spent away from the socket: inside the caller's data
// callback (parsing, card or flash writes) and inside its abort poll (input).
// A slow transfer that spent most of its time here is the reader, not the
// link; the log's second line says how much.
void spentInData(uint32_t ms);
void spentInPoll(uint32_t ms);
// From the poll every fetch path runs while it waits: samples the heap, keeps
// the speed falling when nothing arrives, and repaints a screen that draws
// the meter. Cheap enough for every pass.
void tick();
// Ends the request begun last. `status` is the HTTP status, or 0 / negative for
// no answer; `outcome` one word for the log ("complete", "stopped", ...).
void finish(int status, const char* outcome);

// The request now, for a screen. Inactive when none is running.
View snapshot();
// True when a request was running at any point since `sinceMs` (millis()).
// The loop's LAG line says so, because a refresh that holds the loop for four
// minutes while it pumps input is not the same as a screen that froze.
bool ranSince(uint32_t sinceMs);

// The Wi-Fi link in one phrase for a log line: "rssi -67 dBm, channel 6, 11n".
// "no Wi-Fi" when the station is down.
void describeLink(char* out, size_t cap);

// Points the SDK's TLS trace and handshake hooks (SecureNetTrace.h) at the
// device log and at the request in hand. Once, at boot.
void installHooks();

// RAII for a request with more than one way out.
class Transfer {
 public:
  Transfer(const char* url, const char* tag) { begin(url, tag); }
  ~Transfer() {
    if (!finished_) finish(0, "abandoned");
  }
  void finish(const int status, const char* outcome) {
    if (finished_) return;
    finished_ = true;
    netmeter::finish(status, outcome);
  }
  Transfer(const Transfer&) = delete;
  Transfer& operator=(const Transfer&) = delete;

 private:
  bool finished_ = false;
};

}  // namespace netmeter
