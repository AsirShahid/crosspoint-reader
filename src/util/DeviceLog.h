#pragma once

#include <cstddef>
#include <cstdint>

// A log that outlives the serial cable. Every LOG_ERR/LOG_INF line goes into a
// RAM ring, is appended to /.crosspoint/device.log on the SD card at quiet
// moments, and is PUT to <sync server>/inbox/log after a Wi-Fi sync, so a
// problem seen on the reader can be read on the server with its timings.
//
// Opt out: create /.crosspoint/no-device-log on the card. Nothing is captured
// or sent while it exists. Over Bluetooth nothing is sent (the phone relay only
// carries the progress paths); lines wait on the card for the next Wi-Fi sync.
namespace devicelog {

// After the SD card is mounted. Registers the log sink and writes a BOOT line.
void begin();

// Appends what the ring holds to the card. Cheap when there is nothing, and
// never called from the render task.
void flush();

// Bytes waiting in the ring.
size_t pending();

// Flushes, then sends what the server has not seen. Only when Wi-Fi is up and
// the sync server login is set; a false return loses nothing, the lines stay
// on the card for the next attempt. Blocks for one TLS exchange (about a second).
bool uploadIfOnline();

}  // namespace devicelog
