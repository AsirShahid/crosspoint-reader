#include "BookSyncActivity.h"

#include "DevMode.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <KOReaderCredentialStore.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <memory>
#include <utility>

#include "MappedInputManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "CrossPointSettings.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"
#include "network/NetMeter.h"
#include "sync/BleSyncLink.h"
#include "util/DeviceLog.h"
#include "util/UrlUtils.h"

namespace {
constexpr const char* TAG = "BSYNC";
// The whole library arrives in one session, so the ceiling is the library, not
// one EPUB. A sync that would exceed this stops and reports; the next run picks
// up the rest because a delivered book is on the card and no longer pending.
constexpr size_t MAX_BOOK_BYTES = 64 * 1024 * 1024;
// Library paths deeper than this are not walked, matching the library builder.
constexpr int MAX_WALK_DEPTH = 5;
// Books added to the server or picked in the phone app mid-sync are collected by re-reading the
// manifest whenever the queue empties; this bounds how many times that can happen in one run.
constexpr int MAX_REFRESH_ROUNDS = 20;

// The whole queue downloads inside one loop() call, so the main loop is not there to read the buttons
// and a sync could not be stopped. The transfer callbacks call this instead, the way the font and
// catalog downloads pump input. True when the user wants out: Back, pressed or held (held counts
// because Bluetooth chunks can be far enough apart that a tap's release would be the only thing
// seen), or a power-button gesture that means sleep. The sleep itself is left to the main loop,
// which gets its next pass as soon as the sync stops.
bool stopRequested(const MappedInputManager& input) {
  input.update(true);
  return input.isPressed(MappedInputManager::Button::Back) || input.wasPressed(MappedInputManager::Button::Back) ||
         input.powerSleepClick() || input.powerSleepRequested();
}
}  // namespace

BookSyncActivity::BookSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("BookSync", renderer, mappedInput) {}

BookSyncActivity::~BookSyncActivity() = default;

void BookSyncActivity::onEnter() {
  Activity::onEnter();
  manifestUrl = resolveManifestUrl();
  if (manifestUrl.empty()) {
    state = State::FAILED;
    errorMessage = tr(STR_SYNC_BOOKS_NEEDS_SERVER);
    requestUpdate();
    return;
  }
  beginSync();
}

void BookSyncActivity::onExit() {
  Activity::onExit();
  if (bluetoothActive) {
    bleSyncLink::close();
    bluetoothActive = false;
  } else if (state == State::FAILED) {
    // A failed run is the one most worth reading; DONE already sent its log.
    devicelog::uploadIfOnline();
  }
  // Not if Developer Mode raised it: WiFi.disconnect() is unambiguous -- the
  // radio is off for everyone, including a connection this screen did not make.
  if (WiFi.getMode() != WIFI_MODE_NULL && !devmode::holdsRadio()) {
    WiFi.disconnect(false);
    delay(30);
  }
}

std::string BookSyncActivity::resolveManifestUrl() {
  const std::string& server = KOREADER_STORE.getServerUrl();
  if (server.empty()) return {};
  // The sync server serves the manifest next to its KOSync endpoints, so the
  // common case needs no second URL to configure.
  return UrlUtils::buildUrl(UrlUtils::ensureProtocol(server), "/inbox/manifest");
}

void BookSyncActivity::beginSync() {
  state = State::CHECK_WIFI;
  viaPhone = KOREADER_STORE.usesBluetooth();
  // tr() is a macro over StrId::; a conditional cannot be its argument.
  statusMessage = viaPhone ? tr(STR_WAITING_FOR_PHONE) : tr(STR_CHECKING_WIFI);
  requestUpdate(true);
  if (viaPhone) {
    connectPhone();
    return;
  }
  connectWifi();
}

void BookSyncActivity::connectPhone() {
  // Same lifecycle as a manual progress sync over Bluetooth: stop the page turner's radio, open the
  // GATT link, and wait for CrossPoint Relay to say hello.
  if (!bleSyncLink::open()) {
    LOG_ERR(TAG, "Bluetooth did not start");
    state = State::FAILED;
    errorMessage = tr(STR_BT_START_FAILED);
    requestUpdate();
    return;
  }
  bluetoothActive = true;
  state = State::WAITING_PHONE;
  statusMessage = tr(STR_WAITING_FOR_PHONE);
  phoneDeadline = millis() + PHONE_WAIT_MS;
  requestUpdate(true);
}

void BookSyncActivity::connectWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    onWifiResult(true);
    return;
  }
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR(TAG, "OOM: Wi-Fi selection");
    state = State::FAILED;
    errorMessage = tr(STR_MEMORY_ERROR);
    requestUpdate();
    return;
  }
  state = State::WIFI_SELECTION;
  requestUpdate();
  startActivityForResult(std::move(wifi),
                         [this](const ActivityResult& result) { onWifiResult(!result.isCancelled); });
}

void BookSyncActivity::onWifiResult(const bool connected) {
  if (!connected) {
    state = State::FAILED;
    errorMessage = tr(STR_WIFI_CONN_FAILED);
    requestUpdate();
    return;
  }
  fetchManifest();
}

bool BookSyncActivity::loadManifest() {
  // The manifest is small and bounded; buffer it and parse in one pass. The
  // library itself arrives through separate downloads below.
  std::string body;
  bool fetched = false;

  if (viaPhone) {
    // Same two-step over Bluetooth: the phone produces the manifest, then streams it back in chunks
    // into a temp file, which is read here. A phone that speaks protocol 3 answers a plan: the
    // manifest narrowed to the books the user chose in the app. An older phone only relays the
    // whole server manifest (/inbox/manifest is a legal transfer path for it).
    const std::string tmp = "/.crosspoint/manifest.sync.json";
    const bool plan = bleSyncLink::supportsPlan();
    const int status =
        plan ? bleSyncLink::fetchPlanToFile(tmp, nullptr) : bleSyncLink::fetchToFile("/inbox/manifest", tmp, nullptr);
    LOG_INF(TAG, "Manifest over Bluetooth via %s -> %d", plan ? "plan" : "full manifest", status);
    if (status >= 200 && status < 300) {
      fetched = Storage.readFileToString(TAG, tmp, booksync::MAX_MANIFEST_BYTES, body);
    } else {
      LOG_ERR(TAG, "Manifest transfer over Bluetooth failed (%d)", status);
    }
    Storage.remove(tmp.c_str());
  } else {
    body.reserve(8 * 1024);
    bool tooBig = false;
    // Cancellable: this is the first request after the Wi-Fi join, when a link
    // that reports connected but carries nothing (or a DNS server that never
    // answers) makes the connect and the lookup wait for their timeouts. This
    // used to run inside one unpumped fetchUrl, so the screen sat there with
    // Back dead until the user reset the device. The abort poll now reads Back
    // through every wait, as the OTA check does.
    manifestCancel = false;
    const auto pump = [this](size_t, size_t) {
      mappedInput.update();
      if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
        manifestCancel = true;
      }
    };
    const auto fetchedResult = HttpDownloader::fetchUrlAbortable(
        manifestUrl,
        [&body, &tooBig](const uint8_t* data, size_t len) {
          if (body.size() + len > booksync::MAX_MANIFEST_BYTES) {
            tooBig = true;
            return false;
          }
          body.append(reinterpret_cast<const char*>(data), len);
          return true;
        },
        // The login fetchUrl sent before the fetch became cancellable (ble.22 dropped it, and the
        // server has answered every Wi-Fi Sync Books with 401 since).
        pump, &manifestCancel, KOREADER_STORE.getUsername(), KOREADER_STORE.getPassword());
    fetched = fetchedResult == HttpDownloader::OK;
    if (tooBig) fetched = false;
    if (manifestCancel) {
      LOG_INF(TAG, "Manifest fetch stopped with Back");
      return false;
    }
  }

  if (!fetched) {
    LOG_ERR(TAG, "Manifest fetch failed (%u bytes)", (unsigned)body.size());
    return false;
  }

  const auto parsed = booksync::parseManifest(body, manifest);
  if (parsed != booksync::ParseError::Ok) {
    LOG_ERR(TAG, "Manifest parse failed (%d)", static_cast<int>(parsed));
    return false;
  }

  // The parsed manifest holds everything from here on; the raw text would otherwise sit in memory for
  // the whole run of downloads, each of which needs a TLS session's worth of heap.
  body.clear();
  body.shrink_to_fit();
  return true;
}

void BookSyncActivity::fetchManifest() {
  state = State::FETCHING_MANIFEST;
  statusMessage = tr(STR_SYNC_BOOKS_FETCHING);
  requestUpdate(true);

  if (!loadManifest()) {
    if (manifestCancel) {
      // Back is a request to leave, not a failure to report: the screen it
      // returns to is the one it was opened from.
      finish();
      return;
    }
    state = State::FAILED;
    errorMessage = tr(STR_SYNC_BOOKS_MANIFEST_FAILED);
    requestUpdate();
    return;
  }

  scanPresent();
  queue = booksync::pendingBooks(manifest, presentPaths, syncRoot(), false, 0);
  LOG_INF(TAG, "Manifest: %u books, %u on card, %u to download", (unsigned)manifest.books.size(),
          (unsigned)presentPaths.size(), (unsigned)queue.size());

  if (queue.empty()) {
    state = State::READY;
    statusMessage = tr(STR_SYNC_BOOKS_UP_TO_DATE);
    requestUpdate();
    return;
  }
  state = State::DOWNLOADING;
  queueIndex = 0;
  downloaded = failed = 0;
  baseIndex = 0;
  refreshRounds = 0;
  failedDest.clear();
  failures.clear();
  statusMessage = tr(STR_SYNC_BOOKS_DOWNLOADING);
  requestUpdate(true);
  startNextDownload();
}

std::string BookSyncActivity::syncRoot() {
  // The folder the manifest's relative paths hang from. Both the scan and the
  // destination build use this one value, so a book found at a path is the same
  // book the queue would download to.
  return SETTINGS.opdsDownloadFolder[0] != '\0' ? std::string(SETTINGS.opdsDownloadFolder) : std::string("/");
}

void BookSyncActivity::scanPresent() {
  presentPaths.clear();
  const std::string root = syncRoot();

  // Iterative walk with an explicit stack, so depth is bounded without recursion
  // and a damaged card cannot recurse forever.
  struct Level {
    std::string dir;
    std::string rel;
    int depth;
  };
  std::vector<Level> stack;
  stack.push_back({root, "", 0});
  while (!stack.empty()) {
    Level level = std::move(stack.back());
    stack.pop_back();
    auto dir = Storage.open(level.dir.c_str());
    if (!dir || !dir.isDirectory()) {
      if (dir) dir.close();
      continue;
    }
    for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      // A long file name must come back whole: a truncated one never matches its manifest path, and
      // the book would download again on every sync. Same size the web server uses for card listings.
      char nameBuf[500];
      entry.getName(nameBuf, sizeof(nameBuf));
      const std::string name(nameBuf);
      if (name.empty() || name[0] == '.') {
        entry.close();
        continue;
      }
      std::string rel = level.rel.empty() ? name : level.rel + "/" + name;
      if (entry.isDirectory()) {
        if (level.depth + 1 <= MAX_WALK_DEPTH) {
          const std::string child = level.dir + (level.dir.back() == '/' ? "" : "/") + name;
          stack.push_back({child, rel, level.depth + 1});
        }
      } else if (name.size() > 5 && name.compare(name.size() - 5, 5, ".epub") == 0) {
        std::string normalised;
        if (booksync::normalizeBookPath(rel, normalised)) presentPaths.push_back(std::move(normalised));
      }
      entry.close();
    }
    dir.close();
  }
}

void BookSyncActivity::startNextDownload() {
  // A loop, not recursion: the library can hold hundreds of books and each
  // frame would sit on the small main-task stack while its download runs.
  while (!cancelRequested) {
    if (queueIndex >= queue.size() && !refillQueue()) break;
    const auto& item = queue[queueIndex];
    const std::string& dest = item.destPath;

    // Create the destination folder(s): a manifest path may be nested, and the
    // download cannot create parents itself.
    const size_t slash = dest.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
      const std::string dir = dest.substr(0, slash);
      if (!Storage.exists(dir.c_str()) && !Storage.mkdir(dir.c_str())) {
        LOG_ERR(TAG, "mkdir failed: %s", dir.c_str());
        noteFailure(item, tr(STR_SYNC_BOOKS_ERR_SD));
        failed++;
        queueIndex++;
        continue;
      }
    }

    statusMessage = item.book->title.empty() ? item.book->path : item.book->title;
    // A new book starts at 0%; without this the last book's 100% sat on screen until the first chunk.
    bytesDone = 0;
    bytesTotal = 0;
    lastDrawnPercent = -1;
    requestUpdate(true);

    bool delivered = false;
    std::string lastReason;
    if (viaPhone) {
      // The phone fetches the book and streams it; the manifest's url is server-relative, and the
      // phone only relays /inbox/*, which is exactly where /inbox/book/<id> lives.
      const std::string path = booksync::transferPath(*item.book);
      const int status = path.empty() ? -1 : bleSyncLink::fetchToFile(
          path, dest, [this](size_t done, size_t total) {
            bytesDone = done;
            bytesTotal = total;
            // Also called while the phone is silent (see fetchToFile), so a stalled book can be left.
            if (stopRequested(mappedInput)) {
              cancelRequested = true;
              bleSyncLink::cancelTransfer();
            }
            requestProgressRedraw();
          });
      delivered = status >= 200 && status < 300;
      if (!delivered) {
        LOG_ERR(TAG, "Bluetooth book transfer failed (%d): %s", status, path.c_str());
        lastReason = path.empty() ? std::string(tr(STR_SYNC_BOOKS_ERR_CANT_RELAY)) : httpReason(status);
      }
    } else {
      // Resolved against the manifest's host: the server sends "/inbox/book/<id>", which is not a
      // URL an HTTP client can open on its own.
      const std::string url = booksync::downloadUrl(*item.book, manifestUrl);
      const auto result = HttpDownloader::downloadToFile(
          url, dest,
          [this](size_t done, size_t total) {
            bytesDone = done;
            bytesTotal = total;
            // The download checks this flag after every chunk.
            if (stopRequested(mappedInput)) cancelRequested = true;
            requestProgressRedraw();
          },
          &cancelRequested, KOREADER_STORE.getUsername(), KOREADER_STORE.getPassword());
      if (result == HttpDownloader::ABORTED) cancelRequested = true;
      delivered = result == HttpDownloader::OK;
      if (!delivered && result != HttpDownloader::ABORTED) {
        LOG_ERR(TAG, "Download failed (%d, http %d): %s", static_cast<int>(result), HttpDownloader::lastStatus(),
                url.c_str());
        lastReason = result == HttpDownloader::FILE_ERROR ? std::string(tr(STR_SYNC_BOOKS_ERR_SD))
                                                          : httpReason(HttpDownloader::lastStatus());
        Storage.remove(dest.c_str());
      }
    }

    if (delivered) {
      downloaded++;
      library::markLibraryIndexDirty();
    } else if (!cancelRequested) {
      noteFailure(item, lastReason);
      failed++;
    }
    queueIndex++;
    if (cancelRequested) break;
  }
  finishSync();
}

std::string BookSyncActivity::httpReason(const int status) {
  if (status <= 0) return tr(STR_SYNC_BOOKS_ERR_NO_RESPONSE);
  return "HTTP " + std::to_string(status);
}

void BookSyncActivity::noteFailure(const booksync::PendingBook& item, std::string reason) {
  failedDest.push_back(item.destPath);
  if (failures.size() >= MAX_FAILURES_KEPT) return;
  failures.push_back({item.book->title.empty() ? item.book->path : item.book->title, std::move(reason)});
}

bool BookSyncActivity::refillQueue() {
  // The queue is spent. Ask again: a book added on the server or chosen in the phone app while this
  // sync ran joins it, so nobody has to start Sync Books a second time. Books that already failed
  // this run are not retried, or one bad file would keep the sync going to the round limit.
  if (refreshRounds >= MAX_REFRESH_ROUNDS) return false;
  refreshRounds++;
  const size_t finished = baseIndex + queue.size();
  // The old queue points into the manifest that is about to be replaced.
  queue.clear();
  if (!loadManifest()) {
    LOG_ERR(TAG, "Manifest refresh failed; finishing with what was downloaded");
    return false;
  }
  scanPresent();
  auto fresh = booksync::pendingBooks(manifest, presentPaths, syncRoot(), false, 0);
  for (auto it = fresh.begin(); it != fresh.end();) {
    bool skip = false;
    for (const auto& bad : failedDest) {
      if (bad == it->destPath) {
        skip = true;
        break;
      }
    }
    it = skip ? fresh.erase(it) : it + 1;
  }
  LOG_INF(TAG, "Refresh %d: %u more to download", refreshRounds, (unsigned)fresh.size());
  if (fresh.empty()) return false;
  baseIndex = finished;
  queue = std::move(fresh);
  queueIndex = 0;
  return true;
}

int BookSyncActivity::currentPercent() const {
  if (bytesTotal == 0) return 0;
  return static_cast<int>(static_cast<uint64_t>(bytesDone) * 100 / bytesTotal);
}

void BookSyncActivity::requestProgressRedraw() {
  // E-ink: redraw when the whole percent changes, not on every received chunk.
  const int percent = currentPercent();
  if (percent == lastDrawnPercent) return;
  lastDrawnPercent = percent;
  requestUpdate();
}

void BookSyncActivity::finishSync() {
  state = State::DONE;
  doneAt = millis();
  statusMessage = tr(STR_SYNC_BOOKS_DONE);
  LOG_INF(TAG, "Sync finished: %u downloaded, %u failed", (unsigned)downloaded, (unsigned)failed);
  // FORK: the device log goes up with the sync (over Wi-Fi only; a no-op over Bluetooth).
  if (!bluetoothActive) devicelog::uploadIfOnline();
  requestUpdate();
}

void BookSyncActivity::loop() {
  if (state == State::WAITING_PHONE) {
    if (bleSyncLink::ready()) {
      state = State::FETCHING_MANIFEST;
      fetchManifest();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        static_cast<long>(millis() - phoneDeadline) >= 0) {
      state = State::FAILED;
      errorMessage = tr(STR_PHONE_NOT_FOUND);
      requestUpdate();
    }
    return;
  }
  if (state == State::WIFI_SELECTION || state == State::CHECK_WIFI || state == State::FETCHING_MANIFEST) {
    // Child activity and the blocking fetch drive their own progress.
    return;
  }
  int x = 0;
  int y = 0;
  if (state == State::DOWNLOADING) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) cancelRequested = true;
    // The transfer pump updates the screen; nothing else to do until it ends.
    return;
  }
  // The result screen stays until a press that comes after it: a button released a moment after the
  // sync ends (a held Back, a late tap) must not whisk away a failure the user has not seen.
  if (state == State::DONE && millis() - doneAt < 1500) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
    finish();
  }
}

void BookSyncActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_SYNC_BOOKS));

  const int mid = pageHeight / 2;

  switch (state) {
    case State::CHECK_WIFI:
    case State::WIFI_SELECTION:
    case State::WAITING_PHONE:
    case State::FETCHING_MANIFEST: {
      renderer.drawCenteredText(UI_10_FONT_ID, mid, statusMessage.c_str());
      // FORK: while the manifest comes, how much and how fast (NetMeter.h).
      char meter[72];
      netmeter::describe(netmeter::snapshot(), meter, sizeof(meter));
      if (meter[0] != '\0' && state == State::FETCHING_MANIFEST) {
        renderer.drawCenteredText(SMALL_FONT_ID, mid + renderer.getLineHeight(UI_10_FONT_ID) * 2, meter);
      }
      break;
    }

    case State::DOWNLOADING: {
      const int side = metrics.contentSidePadding;
      const int textWidth = pageWidth - side * 2;
      const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
      const std::string counter = std::string(tr(STR_BOOK)) + " " + std::to_string(std::min(baseIndex + queueIndex + 1, baseIndex + queue.size())) + " " +
                                  tr(STR_SYNC_BOOKS_OF) + " " + std::to_string(baseIndex + queue.size());
      // Long titles wrap to three lines inside the margins instead of running off both edges.
      const auto titleLines =
          renderer.wrappedText(UI_10_FONT_ID, statusMessage.c_str(), textWidth, 3, EpdFontFamily::BOLD);
      const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
      const int blockHeight = lineH + metrics.verticalSpacing * 2 + static_cast<int>(titleLines.size()) * lineH +
                              metrics.verticalSpacing * 2 + metrics.progressBarHeight + 15 + lineH +
                              metrics.verticalSpacing + smallH;
      int y = mid - blockHeight / 2;
      renderer.drawCenteredText(UI_10_FONT_ID, y, counter.c_str());
      y += lineH + metrics.verticalSpacing * 2;
      for (const auto& line : titleLines) {
        renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str(), true, EpdFontFamily::BOLD);
        y += lineH;
      }
      y += metrics.verticalSpacing * 2;
      // total = 1 keeps an empty bar and "0%" up before the first byte arrives, so nothing jumps in.
      GUI.drawProgressBar(renderer, Rect{side, y, textWidth, metrics.progressBarHeight},
                          bytesTotal > 0 ? bytesDone : 0, bytesTotal > 0 ? bytesTotal : 1);
      // FORK: the speed under the bar's percentage, or that nothing is
      // arriving (NetMeter.h). The bar alone sat still through a stall.
      {
        char meter[72];
        netmeter::describe(netmeter::snapshot(), meter, sizeof(meter));
        if (meter[0] != '\0') {
          renderer.drawCenteredText(SMALL_FONT_ID, y + metrics.progressBarHeight + 15 + lineH + metrics.verticalSpacing,
                                    meter);
        }
      }
      break;
    }

    case State::READY:
      renderer.drawCenteredText(UI_10_FONT_ID, mid, statusMessage.c_str(), true, EpdFontFamily::BOLD);
      break;

    case State::DONE: {
      const int side = metrics.contentSidePadding;
      const int textWidth = pageWidth - side * 2;
      const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
      const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
      const size_t shown = std::min<size_t>(failures.size(), 4);
      const int gap = metrics.verticalSpacing;
      const int listH = static_cast<int>(shown) * (lineH + smallH + gap) + (failed > shown ? lineH : 0);
      const int blockH = lineH * (failed > 0 ? 3 : 2) + (failed > 0 ? gap * 2 + listH : 0);
      int y = std::max(metrics.topPadding + metrics.headerHeight + gap * 2, mid - blockH / 2);
      renderer.drawCenteredText(UI_10_FONT_ID, y, statusMessage.c_str(), true, EpdFontFamily::BOLD);
      y += lineH;
      const std::string counts = std::to_string(downloaded) + " " + std::string(tr(STR_SYNC_BOOKS_NEW));
      renderer.drawCenteredText(UI_10_FONT_ID, y, counts.c_str());
      y += lineH;
      if (failed > 0) {
        const std::string failedText = std::to_string(failed) + " " + std::string(tr(STR_FAILED_LOWER));
        renderer.drawCenteredText(UI_10_FONT_ID, y, failedText.c_str(), true, EpdFontFamily::BOLD);
        y += lineH + gap * 2;
        // Which books, and why: the one thing a failed sync has to say.
        for (size_t i = 0; i < shown; i++) {
          const std::string title =
              renderer.truncatedText(UI_10_FONT_ID, failures[i].title.c_str(), textWidth, EpdFontFamily::BOLD);
          const std::string reason =
              renderer.truncatedText(SMALL_FONT_ID, failures[i].reason.c_str(), textWidth, EpdFontFamily::REGULAR);
          renderer.drawText(UI_10_FONT_ID, side, y, title.c_str(), true, EpdFontFamily::BOLD);
          y += lineH;
          renderer.drawText(SMALL_FONT_ID, side, y, reason.c_str());
          y += smallH + gap;
        }
        if (failed > shown) {
          const std::string more = "+" + std::to_string(failed - shown) + " " + std::string(tr(STR_SYNC_BOOKS_MORE));
          renderer.drawText(UI_10_FONT_ID, side, y, more.c_str());
        }
      }
      break;
    }

    case State::FAILED:
      renderer.drawCenteredText(UI_10_FONT_ID, mid - 20, tr(STR_ERROR_MSG), true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, mid + 10, errorMessage.c_str());
      break;
  }

  const auto labels = mappedInput.mapLabels(state == State::DOWNLOADING ? tr(STR_CANCEL) : tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
