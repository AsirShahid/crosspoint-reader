#pragma once

#include <string>

// Sync On Book Open: whether the book that has just come up on screen should sync now.
// Host-tested as written: test/test_sync_on_open_restart.py.
namespace syncEngine {

// True when the book just opened should sync now: the setting is on, a sync is configured, and no
// sync returned to this book in the last two minutes. Claiming records it. The caller picks the
// transport (Bluetooth when configured, otherwise WiFi), as for a manual sync.
bool claimSyncOnOpen(const std::string& bookPath);
// A sync is returning to this book.
void noteSyncedBook(const std::string& bookPath);
// setup() is about to reopen the book because the device restarted itself (silentRestartToReader():
// a WiFi sync ending, the page turner needing memory). Nobody opened a book, so the next claim says
// no. Without this, Sync On Book Open over WiFi syncs, restarts, and syncs again without end.
void noteInternalRestartIntoBook();

}  // namespace syncEngine
