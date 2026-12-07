#pragma once

#include <cstdint>
#include <functional>
#include <string>

// Reading-progress sync through a phone over Bluetooth LE (the CrossPoint Relay app in
// companion/android).
//
// The reader is a GATT server that advertises only while a sync waits for the phone. The phone
// holds the sync-server login and performs the two KOSync progress calls for the reader, so the
// reader sends no credentials. Protocol: docs/ble-sync.md.
//
// Built only where CROSSPOINT_BLE_SYNC is set (the X4 Pro profiles). Elsewhere every call is a
// stub that reports the link as unavailable.
//
// All calls run on the main loop (or the sleep path); the NimBLE host task only fills the
// receive buffer.
namespace bleSyncLink {

bool compiledIn();

// Starts the GATT server and advertising. Stops the page turner's radio first: it owns the
// stack otherwise. False: Bluetooth could not start.
bool open();

// True while open() succeeded and close() has not run.
bool isOpen();

// A phone connected, subscribed and said hello. Polls the receive side.
bool ready();

// Waits for ready() up to timeoutMs. False on timeout or when the link is not open.
bool waitReady(uint32_t timeoutMs);

// One request relayed by the phone to the sync server. Returns the HTTP status the phone got
// (>0), 0 when the phone could not reach the server, or a negative value when the link failed.
// response receives the server's JSON body (empty when there was none).
int exchange(const char* method, const std::string& path, const std::string& body, std::string& response);

// Streams one file through the phone into `destPath` (protocol 2, docs/ble-book-transfer.md).
// The phone fetches `path` (always /inbox/...) and sends it in chunks; the reader writes
// "<dest>.part" and renames it only after the byte count checks out. `progress` is called with the
// bytes written so far (may be null): after every chunk, and about every 50 ms while waiting for the
// next one, with the same numbers, so the caller can read the buttons and call cancelTransfer() even
// when the phone has gone quiet. Returns the HTTP status the phone got, or a negative value when the
// link failed or the transfer did not check out.
int fetchToFile(const std::string& path, const std::string& destPath,
                const std::function<void(size_t written, size_t total)>& progress);

// Protocol 3: asks the phone which books to send and streams its answer into `destPath` as a
// manifest-shaped JSON (same shape as the server's /inbox/manifest). This is what lets the app
// choose the books instead of the reader pulling the whole library. Same chunking and checks as
// fetchToFile; returns 200 on success.
int fetchPlanToFile(const std::string& destPath, const std::function<void(size_t written, size_t total)>& progress);

// Shared implementation of a streamed request. Internal: callers use fetchToFile/fetchPlanToFile.
int streamToFile(const char* kind, const std::string& path, const std::string& destPath,
                 const std::function<void(size_t written, size_t total)>& progress);

// True when the connected phone speaks transfer protocol 2 (docs/ble-book-transfer.md). A phone
// that only knows the progress relay answers protocol 1 and this stays false.
bool supportsTransfer();

// True when the phone speaks protocol 3 and can answer a plan request (fetchPlanToFile).
bool supportsPlan();

// Stops the streamed transfer in progress: fetchToFile returns a failure within one wait slice and
// the partial file is discarded. Meant to be called from the progress callback when the user backs
// out, because a book over Bluetooth can take minutes.
void cancelTransfer();

// Tells the phone the session is over, disconnects and shuts the stack down.
void close();

}  // namespace bleSyncLink
