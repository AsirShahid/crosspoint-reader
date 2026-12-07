#pragma once
#include <Epub.h>

#include <functional>
#include <memory>
#include <optional>

#include "KOReaderSyncClient.h"
#include "ProgressMapper.h"
#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "network/QuietWifiJoin.h"

/**
 * Activity for syncing reading progress with KOReader sync server.
 *
 * Flow:
 * 1. Connect to WiFi (if not connected), or with Bluetooth sync wait for the phone to connect
 * 2. Calculate document hash
 * 3. Fetch remote progress
 * 4. Show comparison and options (Apply/Upload)
 * 5. Apply or upload progress
 */
class KOReaderSyncActivity final : public Activity, private UiAppHost {
 public:
  explicit KOReaderSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const std::string& epubPath,
                                CrossPointPosition localPosition, SavedProgressPosition localKoPos,
                                std::string localChapterName, const bool pluginEventsOnly = false,
                                const bool autoSync = false);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override {
    return state == CONNECTING || state == JOINING_WIFI || state == SYNCING || state == UPLOADING;
  }
  // Waiting for the phone: poll every pass so its hello is answered at once.
  bool skipLoopDelay() override { return bluetoothActive && state == CONNECTING; }

 private:
  enum State {
    WIFI_SELECTION,
    CONNECTING,
    SYNCING,
    SHOWING_RESULT,
    UPLOADING,
    UPLOAD_COMPLETE,
    SYNC_COMPLETE,
    NO_REMOTE_PROGRESS,
    SYNC_FAILED,
    NO_CREDENTIALS,
    JOINING_WIFI  // Sync On Book Open joining a saved network by itself (QuietWifiJoin)
  };

  std::shared_ptr<Epub> epub;  // null until lazy-loaded after TLS in performSync()
  std::string epubPath;
  std::string localChapterName;
  CrossPointPosition localPosition;

  State state = WIFI_SELECTION;
  std::string statusMessage;
  std::string documentHash;

  // Remote progress data
  bool hasRemoteProgress = false;
  KOReaderProgress remoteProgress;
  CrossPointPosition remotePosition;

  // Local progress as KOReader format (pre-computed before Epub was released)
  SavedProgressPosition localProgress;

  // Selection in result screen (0=Apply, 1=Upload)
  int selectedOption = 0;

  // Timed return for successful smart-sync terminal states.
  unsigned long autoReturnAt = 0;
  static constexpr unsigned long AUTO_RETURN_DELAY_MS = 1200;

  // Tracks whether this session activated WiFi. Set in onEnter past the credentials
  // check; checked in onExit to decide whether to silent-reboot. Can't rely on
  // WiFi.getMode() because performUpload() calls esp_wifi_stop() on the way out,
  // which makes WiFi.getMode() return WIFI_MODE_NULL.
  bool wifiActivated = false;

  // Reuses the KOReader WiFi connect/drain/return flow without a server: flush
  // plugged-outbox events instead of syncing progress.
  bool pluginEventsOnly = false;

  // Bluetooth sync: the phone relays the progress calls (src/sync/BleSyncLink.h). autoSync is the
  // Sync On Book Open launch: a shorter wait, and nothing to dismiss when the phone is not around.
  bool bluetoothActive = false;
  bool autoSync = false;
  unsigned long phoneDeadline = 0;
  static constexpr unsigned long PHONE_WAIT_MS = 45000;
  static constexpr unsigned long AUTO_PHONE_WAIT_MS = 10000;

  // Sync On Book Open over WiFi: nobody asked for this sync, so nobody is shown the Wi-Fi Networks
  // screen. A saved network in range is joined; otherwise the book opens.
  QuietWifiJoin quietWifi;
  bool quietWifiStarted = false;
  void startQuietWifi();
  void tickQuietWifi();
  void actOnQuietWifi(QuietWifiJoin::Action action);

  void onWifiSelectionComplete(bool success);
  void startBluetooth();
  void beginSync();
  void failWith(const char* message);
  void performSync();
  void performUpload();
  bool smartSyncEnabled() const;
  void markAutoReturn();
  void completeAlreadySynced();
  void ensureEpubLoaded();
  void saveProgressAndReturn(int spineIndex, int page);
  void returnToReader();

  // The UiAppHost app hosts the interactive states (SHOWING_RESULT compare
  // rows and the NO_REMOTE_PROGRESS upload prompt) so they get themed
  // rows/buttons and tap-flash; the header stays on GUI.drawHeader for the
  // battery indicator and the purely-informational states keep their raw
  // centered text.
  static void resultScreen(UiScreen& screen, void* user);
  static void onResultRow(const freeink::ui::ActionEvent& event, void* user);
  void buildResultScreen(UiScreen& screen);
  void chooseResultOption();
  void startUpload();
};
