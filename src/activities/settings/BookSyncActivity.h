#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/BookSyncManifest.h"

/**
 * On-demand book delivery: fetch the server's manifest, compare it with what is already on the SD
 * card, and download every missing book in one WiFi session with a progress screen.
 *
 * This is the "sync my library" flow the sleep-time plugin download cannot be: it runs while the
 * reader is awake and online, so it is not bound to the sleep drain's four-request budget, its
 * per-request window, or its 1 MiB default ceiling. One sync brings the whole library up to date.
 *
 * The manifest URL lives with the sync connection settings (CrossPoint Sync server URL + "/manifest"
 * by default), so it needs no separate setup for the common case.
 */
class BookSyncActivity final : public Activity {
 public:
  explicit BookSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~BookSyncActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state != State::DONE && state != State::FAILED; }
  // FORK: the manifest fetch and each book draw the download meter's line.
  bool drawsNetMeter() const override { return state == State::FETCHING_MANIFEST || state == State::DOWNLOADING; }
  // The phone handshake is polled from loop(); the default loop delay would stretch it out.
  bool skipLoopDelay() override { return bluetoothActive && state == State::WAITING_PHONE; }

 private:
  enum class State {
    CHECK_WIFI,
    WIFI_SELECTION,
    WAITING_PHONE,  // Bluetooth: CrossPoint Relay has not said hello yet
    FETCHING_MANIFEST,
    READY,  // summary shown, nothing to do
    DOWNLOADING,
    DONE,
    FAILED,
  };

  State state = State::CHECK_WIFI;
  std::string statusMessage;
  std::string errorMessage;

  // Set by the manifest fetch's input poll when Back (or Home) is pressed while
  // it waits on the network.
  bool manifestCancel = false;
  // True when sync is configured to go through the phone instead of WiFi.
  bool viaPhone = false;
  bool bluetoothActive = false;

  std::string manifestUrl;
  booksync::Manifest manifest;
  // Manifest paths already present on the SD card, normalised like the manifest.
  std::vector<std::string> presentPaths;
  std::vector<booksync::PendingBook> queue;

  size_t queueIndex = 0;
  // Books finished in earlier rounds, so the counter keeps climbing as the queue refills.
  size_t baseIndex = 0;
  int refreshRounds = 0;
  std::vector<std::string> failedDest;  // not retried by a refill
  // Why each failed book failed, for the result screen. Capped: `failed` keeps the true count.
  struct Failure {
    std::string title;
    std::string reason;
  };
  std::vector<Failure> failures;
  static constexpr size_t MAX_FAILURES_KEPT = 8;
  unsigned long doneAt = 0;
  void noteFailure(const booksync::PendingBook& item, std::string reason);
  static std::string httpReason(int status);
  size_t downloaded = 0;
  size_t failed = 0;
  size_t bytesDone = 0;
  size_t bytesTotal = 0;
  int lastDrawnPercent = -1;
  bool cancelRequested = false;
  unsigned long phoneDeadline = 0;
  static constexpr unsigned long PHONE_WAIT_MS = 45000;

  void beginSync();
  void connectWifi();
  void onWifiResult(bool connected);
  // Starts the phone transport and waits for CrossPoint Relay, like the progress sync does.
  void connectPhone();
  void fetchManifest();
  // Fetches and parses the manifest (Wi-Fi or phone). False on any failure; sets no screen state.
  bool loadManifest();
  // Re-reads the manifest once the queue is spent; true when new books were queued.
  bool refillQueue();
  // Walks `root` and fills presentPaths with normalised relative paths.
  void scanPresent();
  void startNextDownload();
  void finishSync();
  int currentPercent() const;
  // Redraws only when the whole percent changes (chunk callbacks fire far more often).
  void requestProgressRedraw();

  static std::string resolveManifestUrl();
  // The SD folder the manifest's relative paths hang from ("/" when unset).
  static std::string syncRoot();
};
