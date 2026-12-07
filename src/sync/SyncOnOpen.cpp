#include "SyncOnOpen.h"

#include <Arduino.h>
#include <KOReaderCredentialStore.h>

namespace {
// The book a sync last returned to, and when. Opening it again from that return must not start
// another sync. RAM only: a wake from deep sleep is a reset, and should sync.
std::string lastSyncedBook;
unsigned long lastSyncedAt = 0;
bool hasSynced = false;
constexpr unsigned long SYNC_ON_OPEN_QUIET_MS = 2UL * 60UL * 1000UL;

// The reader is about to come up because the device restarted itself, not because anyone opened a
// book. Set by setup() and used up by the first claim after it.
bool openIsInternalRestart = false;
}  // namespace

void syncEngine::noteSyncedBook(const std::string& bookPath) {
  lastSyncedBook = bookPath;
  lastSyncedAt = millis();
  hasSynced = true;
}

void syncEngine::noteInternalRestartIntoBook() { openIsInternalRestart = true; }

bool syncEngine::claimSyncOnOpen(const std::string& bookPath) {
  // Used up here whatever the settings say: the exemption is for this open, not one saved for later.
  const bool internalRestart = openIsInternalRestart;
  openIsInternalRestart = false;

  if (!KOREADER_STORE.canSyncProgress() || !KOREADER_STORE.getSyncOnOpen()) return false;
  if (internalRestart) {
    // A WiFi sync ends by restarting into the book, and the restart emptied the record above. It
    // counts as that sync returning: no sync now, and the quiet two minutes start again.
    noteSyncedBook(bookPath);
    return false;
  }
  if (hasSynced && bookPath == lastSyncedBook && millis() - lastSyncedAt < SYNC_ON_OPEN_QUIET_MS) return false;
  noteSyncedBook(bookPath);
  return true;
}
