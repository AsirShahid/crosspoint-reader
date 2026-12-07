#include "BleSyncLink.h"

#if CROSSPOINT_BLE_SYNC

#include <ArduinoJson.h>
#include <BlePageTurner.h>
#include <HalStorage.h>
#include <Logging.h>
#include <NimBLEDevice.h>

#include <esp_timer.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {
// One service, three characteristics (docs/ble-sync.md).
constexpr char SERVICE_UUID[] = "15775fd0-4c21-4d3d-bb7c-43f7af860001";
constexpr char INFO_UUID[] = "15775fd0-4c21-4d3d-bb7c-43f7af860002";
constexpr char TX_UUID[] = "15775fd0-4c21-4d3d-bb7c-43f7af860003";  // reader -> phone, notify
constexpr char RX_UUID[] = "15775fd0-4c21-4d3d-bb7c-43f7af860004";  // phone -> reader, write
constexpr char DEVICE_NAME[] = "CrossPoint";

constexpr int PROTOCOL_VERSION = 3;
// 1 is the progress-only relay (docs/ble-sync.md); 2 adds streamed book transfer and 3 the plan
// request (docs/ble-book-transfer.md). The reader speaks all three: a v1 phone still relays progress,
// a v2 phone still streams books from the whole server manifest.
constexpr int PROTOCOL_VERSION_MIN = 1;
constexpr uint16_t PREFERRED_MTU = 247;
constexpr uint16_t DEFAULT_MTU = 23;
// Frame header: bit 7 marks the last frame of a message, bits 0-6 count frames (mod 128).
constexpr uint8_t FRAME_LAST = 0x80;
constexpr uint8_t FRAME_INDEX_MASK = 0x7F;
// A KOSync progress record with metadata is well under 2 KB; anything larger is not ours.
constexpr size_t MAX_MESSAGE = 4096;
// Above the phone's own HTTP limits (10 s connect + 15 s read), so its answer is never cut off.
constexpr uint32_t RESPONSE_TIMEOUT_MS = 30000;
// A book transfer is many chunks over a slow link, and how long the whole book takes depends on its
// size: a fixed total would cut off any book the link cannot finish inside it. So the limit is on
// silence. Each message from the phone restarts it; above the phone's 60 s HTTP read timeout, so a
// stalled server is reported by the phone rather than guessed at here.
constexpr uint32_t TRANSFER_IDLE_TIMEOUT_MS = 90UL * 1000UL;
// While waiting for the next chunk the transfer wakes this often to call the caller's progress
// callback, which is where the reader's buttons are read during a sync. Short enough that an
// ordinary press spans two reads (the input debounce needs two).
constexpr uint32_t TRANSFER_POLL_MS = 50;
// How long the Bluetooth host task holds back a finished message while the main task is still busy
// with the previous one (see RxCallbacks::onWrite).
constexpr uint32_t INBOX_WAIT_MS = 5000;
constexpr int LINK_FAILED = -1;

uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

// Standard base64 decode (the phone sends RFC 4648 alphabet, no line breaks). Returns the decoded
// byte count, or -1 on a bad character or a length that cannot be base64. `cap` bounds the write.
int decodeBase64(const char* in, size_t len, uint8_t* out, size_t cap) {
  if (len % 4 != 0) return -1;
  size_t written = 0;
  auto value = [](const char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  for (size_t i = 0; i < len; i += 4) {
    const bool pad2 = in[i + 2] == '=';
    const bool pad3 = in[i + 3] == '=';
    const int a = value(in[i]);
    const int b = value(in[i + 1]);
    const int c = pad2 ? 0 : value(in[i + 2]);
    const int d = (pad2 || pad3) ? 0 : value(in[i + 3]);
    if (a < 0 || b < 0 || c < 0 || d < 0) return -1;
    const uint32_t v = (static_cast<uint32_t>(a) << 18) | (static_cast<uint32_t>(b) << 12) |
                       (static_cast<uint32_t>(c) << 6) | static_cast<uint32_t>(d);
    const size_t bytes = pad2 ? 1 : (pad3 ? 2 : 3);
    if (written + bytes > cap) return -1;
    out[written++] = static_cast<uint8_t>((v >> 16) & 0xFF);
    if (bytes > 1) out[written++] = static_cast<uint8_t>((v >> 8) & 0xFF);
    if (bytes > 2) out[written++] = static_cast<uint8_t>(v & 0xFF);
  }
  return static_cast<int>(written);
}

// Shared with the NimBLE host task.
std::atomic<bool> connected{false};
std::atomic<bool> subscribed{false};
std::atomic<uint16_t> connHandle{0};
std::atomic<uint16_t> linkMtu{DEFAULT_MTU};
// The connected phone's hello was answered. Cleared on disconnect: a reconnecting phone greets again.
std::atomic<bool> helloDone{false};
// The phone's hello said it speaks protocol 2, so streamed book transfer is available.
std::atomic<bool> helloTransfer{false};
// ...and protocol 3, so it can answer a plan request (which books to send).
std::atomic<bool> helloPlan{false};
// Set by cancelTransfer(): the streamed transfer in progress stops at its next message.
std::atomic<bool> transferCancelled{false};

// Receive side: the host task reassembles frames into rxPartial and moves a finished message into
// inbox, then gives inboxReady. Single slot: a request gets one message back, and a streamed transfer
// is held to one undelivered message at a time (RxCallbacks::onWrite waits for the slot).
SemaphoreHandle_t rxMutex = nullptr;
SemaphoreHandle_t inboxReady = nullptr;
std::string rxPartial;
uint8_t rxNextIndex = 0;
bool rxOverflow = false;
std::string inbox;
bool inboxFull = false;

// Main-loop state.
bool linkOpen = false;
uint32_t nextRequestId = 0;
NimBLEServer* server = nullptr;
NimBLECharacteristic* txChar = nullptr;

void wakeWaiter() {
  if (inboxReady) xSemaphoreGive(inboxReady);
}

class ServerCallbacks final : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* srv, NimBLEConnInfo& info) override {
    connHandle.store(info.getConnHandle());
    linkMtu.store(DEFAULT_MTU);
    connected.store(true);
    // 7.5-15 ms intervals: a sync is a handful of round trips, so latency matters more than power.
    srv->updateConnParams(info.getConnHandle(), 6, 12, 0, 200);
    LOG_INF("BLESYNC", "Phone connected");
  }

  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, const int reason) override {
    connected.store(false);
    subscribed.store(false);
    helloDone.store(false);
    if (rxMutex) {  // a half-received message dies with its link
      xSemaphoreTake(rxMutex, portMAX_DELAY);
      rxPartial.clear();
      rxNextIndex = 0;
      rxOverflow = false;
      xSemaphoreGive(rxMutex);
    }
    LOG_INF("BLESYNC", "Phone disconnected (reason %d)", reason);
    wakeWaiter();
  }

  void onMTUChange(const uint16_t mtu, NimBLEConnInfo&) override {
    linkMtu.store(mtu);
    LOG_DBG("BLESYNC", "MTU %u", mtu);
  }
};

class TxCallbacks final : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, const uint16_t subValue) override {
    subscribed.store((subValue & 0x0001) != 0);
  }
};

class RxCallbacks final : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* characteristic, NimBLEConnInfo&) override {
    const NimBLEAttValue value = characteristic->getValue();
    if (value.size() < 1 || !rxMutex) return;
    const uint8_t header = value.data()[0];
    const bool last = (header & FRAME_LAST) != 0;
    const uint8_t index = header & FRAME_INDEX_MASK;

    xSemaphoreTake(rxMutex, portMAX_DELAY);
    if (index != rxNextIndex) {
      if (index == 0) {
        // The previous message was abandoned; this frame starts a new one. (Index 0 where 0 is
        // expected is either a new message or the 7-bit count wrapping inside a long one.)
        rxPartial.clear();
        rxOverflow = false;
      } else {
        rxOverflow = true;  // lost or reordered frame: discard the message at its end
      }
    }
    rxNextIndex = static_cast<uint8_t>((index + 1) & FRAME_INDEX_MASK);
    if (!rxOverflow) {
      if (rxPartial.size() + value.size() - 1 > MAX_MESSAGE) {
        rxOverflow = true;
      } else {
        rxPartial.append(reinterpret_cast<const char*>(value.data() + 1), value.size() - 1);
      }
    }
    bool delivered = false;
    if (last) {
      if (!rxOverflow) {
        // The inbox holds one message. A streamed book is a run of messages with no reply in between,
        // so the next one can be complete while the main task is still writing the previous chunk to
        // the card or redrawing the screen. Overwriting it would drop a chunk and fail the whole
        // book. Hold this one back instead: the phone writes with response, and that response is only
        // sent when this callback returns, so waiting here is what slows the phone down. Only this
        // host task writes rxPartial, so it is safe to let go of the mutex while waiting.
        for (uint32_t waited = 0; inboxFull && waited < INBOX_WAIT_MS; waited += 5) {
          xSemaphoreGive(rxMutex);
          vTaskDelay(pdMS_TO_TICKS(5));
          xSemaphoreTake(rxMutex, portMAX_DELAY);
        }
        inbox = std::move(rxPartial);
        inboxFull = true;
        delivered = true;
      }
      rxPartial.clear();
      rxOverflow = false;
      rxNextIndex = 0;
    }
    xSemaphoreGive(rxMutex);
    if (delivered) wakeWaiter();
  }
};

ServerCallbacks serverCallbacks;
TxCallbacks txCallbacks;
RxCallbacks rxCallbacks;

// Takes the finished inbound message, if any.
bool takeInbox(std::string& out) {
  if (!rxMutex) return false;
  xSemaphoreTake(rxMutex, portMAX_DELAY);
  const bool had = inboxFull;
  if (had) {
    out = std::move(inbox);
    inbox.clear();
    inboxFull = false;
  }
  xSemaphoreGive(rxMutex);
  return had;
}

// Waits for the next inbound message until deadlineMs. False on timeout or disconnect.
bool receive(std::string& out, const uint32_t deadlineMs) {
  while (true) {
    if (takeInbox(out)) return true;
    if (!connected.load()) return false;
    const uint32_t now = nowMs();
    if (static_cast<int32_t>(deadlineMs - now) <= 0) return false;
    xSemaphoreTake(inboxReady, pdMS_TO_TICKS(deadlineMs - now));
  }
}

// Sends one message as notification frames sized to the negotiated MTU.
bool send(const std::string& message) {
  if (!txChar || !connected.load() || !subscribed.load()) return false;
  const uint16_t mtu = linkMtu.load() < PREFERRED_MTU ? linkMtu.load() : PREFERRED_MTU;
  // ATT notification payload is MTU - 3; one more byte goes to the frame header.
  const size_t chunk = static_cast<size_t>(mtu - 4);
  uint8_t frame[PREFERRED_MTU];
  size_t offset = 0;
  uint8_t index = 0;
  do {
    const size_t len = (message.size() - offset) < chunk ? message.size() - offset : chunk;
    const bool last = offset + len >= message.size();
    frame[0] = static_cast<uint8_t>((index & FRAME_INDEX_MASK) | (last ? FRAME_LAST : 0));
    memcpy(frame + 1, message.data() + offset, len);
    // notify() fails while the host's buffers are all queued; give the controller time to drain.
    bool sent = false;
    for (int attempt = 0; attempt < 50 && !sent; ++attempt) {
      if (!connected.load()) return false;
      sent = txChar->notify(frame, len + 1, connHandle.load());
      if (!sent) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!sent) {
      LOG_ERR("BLESYNC", "Notify failed at frame %u", index);
      return false;
    }
    offset += len;
    index = static_cast<uint8_t>((index + 1) & FRAME_INDEX_MASK);
  } while (offset < message.size());
  return true;
}

// Handles a message outside a request: the phone's hello.
void handleUnsolicited(const std::string& message) {
  JsonDocument doc;
  if (deserializeJson(doc, message) != DeserializationError::Ok) return;
  if (doc["t"] != "hello") return;
  // The phone states its own version; ours must be at least 1 (progress relay) and the phone's
  // transfer support is what enables streamed books.
  const int phoneVersion = doc["v"] | 1;
  helloTransfer.store(phoneVersion >= 2);
  helloPlan.store(phoneVersion >= 3);
  JsonDocument reply;
  reply["t"] = "hello";
  reply["v"] = PROTOCOL_VERSION;
  reply["fw"] = CROSSPOINT_VERSION;
  std::string out;
  serializeJson(reply, out);
  helloDone.store(send(out));
  LOG_INF("BLESYNC", "Hello from phone (app %s, v%d%s%s): %s", doc["app"] | "?", phoneVersion,
          helloTransfer.load() ? ", books" : "", helloPlan.load() ? ", plan" : "",
          helloDone.load() ? "ready" : "reply failed");
}

void resetState() {
  connected.store(false);
  subscribed.store(false);
  linkMtu.store(DEFAULT_MTU);
  helloDone.store(false);
  helloTransfer.store(false);
  helloPlan.store(false);
  server = nullptr;
  txChar = nullptr;
  if (rxMutex) {
    xSemaphoreTake(rxMutex, portMAX_DELAY);
    rxPartial.clear();
    rxPartial.shrink_to_fit();
    inbox.clear();
    inbox.shrink_to_fit();
    inboxFull = false;
    rxOverflow = false;
    rxNextIndex = 0;
    xSemaphoreGive(rxMutex);
  }
}
}  // namespace

bool bleSyncLink::compiledIn() { return true; }

bool bleSyncLink::isOpen() { return linkOpen; }

bool bleSyncLink::open() {
  if (linkOpen) return true;
  // The page turner owns the stack whenever it runs; it must be fully down before we take it.
  if (!bleturner::stopNow(2000)) {
    LOG_ERR("BLESYNC", "Page turner radio did not stop");
    return false;
  }
  if (NimBLEDevice::isInitialized()) {
    LOG_ERR("BLESYNC", "Bluetooth stack already in use");
    return false;
  }
  if (!rxMutex) rxMutex = xSemaphoreCreateMutex();
  if (!inboxReady) inboxReady = xSemaphoreCreateBinary();
  if (!rxMutex || !inboxReady) {
    LOG_ERR("BLESYNC", "OOM: semaphores");
    return false;
  }
  resetState();

  if (!NimBLEDevice::init(DEVICE_NAME)) {
    LOG_ERR("BLESYNC", "NimBLE init failed");
    return false;
  }
  NimBLEDevice::setMTU(PREFERRED_MTU);

  server = NimBLEDevice::createServer();
  server->setCallbacks(&serverCallbacks, false);
  // A dropped link comes back: the phone retries while this sync still waits.
  server->advertiseOnDisconnect(true);
  NimBLEService* service = server->createService(SERVICE_UUID);
  NimBLECharacteristic* info = service->createCharacteristic(INFO_UUID, NIMBLE_PROPERTY::READ);
  char infoJson[96];
  snprintf(infoJson, sizeof(infoJson), "{\"v\":%d,\"fw\":\"%s\"}", PROTOCOL_VERSION, CROSSPOINT_VERSION);
  info->setValue(infoJson);
  txChar = service->createCharacteristic(TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  txChar->setCallbacks(&txCallbacks);
  NimBLECharacteristic* rx =
      service->createCharacteristic(RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(&rxCallbacks);
  if (!server->start()) {
    LOG_ERR("BLESYNC", "GATT server start failed");
    NimBLEDevice::deinit(true);
    resetState();
    return false;
  }

  // The 128-bit service UUID fills most of the 31-byte advertisement; the name goes in the scan response.
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  NimBLEAdvertisementData advData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  advData.setCompleteServices(NimBLEUUID(SERVICE_UUID));
  NimBLEAdvertisementData scanData;
  scanData.setName(DEVICE_NAME);
  adv->setAdvertisementData(advData);
  adv->setScanResponseData(scanData);
  adv->enableScanResponse(true);
  // 50-100 ms: found quickly by a phone's low-duty background scan, and only for a few seconds.
  adv->setMinInterval(80);
  adv->setMaxInterval(160);
  if (!adv->start()) {
    LOG_ERR("BLESYNC", "Advertising start failed");
    NimBLEDevice::deinit(true);
    resetState();
    return false;
  }
  linkOpen = true;
  LOG_INF("BLESYNC", "Advertising for the phone");
  return true;
}

bool bleSyncLink::ready() {
  if (!linkOpen || !connected.load()) return false;
  std::string message;
  while (takeInbox(message)) handleUnsolicited(message);
  return helloDone.load() && subscribed.load();
}

bool bleSyncLink::waitReady(const uint32_t timeoutMs) {
  const uint32_t deadline = nowMs() + timeoutMs;
  while (linkOpen) {
    if (ready()) return true;
    const uint32_t now = nowMs();
    if (static_cast<int32_t>(deadline - now) <= 0) return false;
    const uint32_t slice = (deadline - now) < 100 ? (deadline - now) : 100;
    xSemaphoreTake(inboxReady, pdMS_TO_TICKS(slice));
  }
  return false;
}

int bleSyncLink::exchange(const char* method, const std::string& path, const std::string& body,
                          std::string& response) {
  response.clear();
  if (!ready()) return LINK_FAILED;
  const uint32_t id = ++nextRequestId;
  std::string message;
  {
    JsonDocument doc;
    doc["t"] = "req";
    doc["id"] = id;
    doc["m"] = method;
    doc["p"] = path;
    if (!body.empty()) doc["b"] = serialized(body);
    serializeJson(doc, message);
  }
  if (message.size() > MAX_MESSAGE || !send(message)) return LINK_FAILED;

  const uint32_t deadline = nowMs() + RESPONSE_TIMEOUT_MS;
  std::string in;
  while (receive(in, deadline)) {
    JsonDocument doc;
    if (deserializeJson(doc, in) != DeserializationError::Ok) continue;
    if (doc["t"] == "hello") {  // a phone that reconnected mid-request greets again
      handleUnsolicited(in);
      continue;
    }
    if (doc["t"] != "res" || doc["id"].as<uint32_t>() != id) continue;
    const int status = doc["s"] | LINK_FAILED;
    const JsonVariantConst result = doc["b"];
    if (!result.isNull()) serializeJson(result, response);
    LOG_DBG("BLESYNC", "%s %s -> %d (%u bytes)", method, path.c_str(), status, (unsigned)response.size());
    return status;
  }
  LOG_ERR("BLESYNC", "%s %s: no answer from the phone", method, path.c_str());
  return LINK_FAILED;
}

int bleSyncLink::fetchToFile(const std::string& path, const std::string& destPath,
                             const std::function<void(size_t, size_t)>& progress) {
  if (!ready()) return LINK_FAILED;
  // One book at a time, and never outside the inbox tree the phone is allowed to relay.
  if (path.rfind("/inbox/", 0) != 0 || path.find("..") != std::string::npos) return LINK_FAILED;
  return streamToFile("get", path, destPath, progress);
}

int bleSyncLink::fetchPlanToFile(const std::string& destPath, const std::function<void(size_t, size_t)>& progress) {
  if (!ready()) return LINK_FAILED;
  // The phone answers with a manifest-shaped JSON of the books it wants sent (protocol 3).
  return streamToFile("plan", "", destPath, progress);
}

// Shared body of a streamed request: send the request message, then write "data" chunks to
// destPath until "end". `path` is empty for request kinds that carry no path (plan).
int bleSyncLink::streamToFile(const char* kind, const std::string& path, const std::string& destPath,
                              const std::function<void(size_t, size_t)>& progress) {
  const std::string partPath = destPath + ".part";
  // Start over: a stale partial from a previous attempt would be mixed with new bytes.
  Storage.remove(partPath.c_str());

  HalFile file;
  if (!Storage.openFileForWrite("BLESYNC", partPath, file)) {
    LOG_ERR("BLESYNC", "cannot open %s", partPath.c_str());
    return LINK_FAILED;
  }

  size_t written = 0;
  size_t total = 0;
  bool totalKnown = false;
  int status = LINK_FAILED;
  bool ok = false;

  const uint32_t id = ++nextRequestId;
  {
    JsonDocument doc;
    doc["t"] = kind;
    doc["id"] = id;
    if (!path.empty()) {
      doc["p"] = path;
      doc["off"] = 0;
    }
    std::string message;
    serializeJson(doc, message);
    if (message.size() > MAX_MESSAGE || !send(message)) {
      file.close();
      Storage.remove(partPath.c_str());
      return LINK_FAILED;
    }
  }

  // A book takes minutes, not the 30 s a progress answer gets: wait as long as the phone keeps talking.
  uint32_t deadline = nowMs() + TRANSFER_IDLE_TIMEOUT_MS;
  transferCancelled.store(false);
  std::string in;
  while (true) {
    // Wait in short slices instead of one long one: between chunks, and while the phone says nothing
    // at all, the caller still gets its callback and can cancel. The idle deadline is unchanged.
    const uint32_t now = nowMs();
    const int32_t left = static_cast<int32_t>(deadline - now);
    if (left <= 0) break;
    const uint32_t slice = std::min<uint32_t>(static_cast<uint32_t>(left), TRANSFER_POLL_MS);
    const bool got = receive(in, now + slice);
    if (!got) {
      if (!connected.load()) break;
      if (progress) progress(written, totalKnown ? total : 0);
    }
    if (transferCancelled.load()) {
      LOG_INF("BLESYNC", "transfer cancelled at %u bytes", (unsigned)written);
      break;
    }
    if (!got) continue;
    deadline = nowMs() + TRANSFER_IDLE_TIMEOUT_MS;
    JsonDocument doc;
    if (deserializeJson(doc, in) != DeserializationError::Ok) continue;
    if (doc["t"] == "hello") {
      handleUnsolicited(in);
      continue;
    }
    if (doc["id"].as<uint32_t>() != id) continue;

    const char* kind = doc["t"] | "";
    if (std::strcmp(kind, "meta") == 0) {
      status = doc["s"] | LINK_FAILED;
      if (status < 200 || status >= 300) break;
      const long long len = doc["len"] | -1LL;
      if (len > 0) {
        total = static_cast<size_t>(len);
        totalKnown = true;
      }
      continue;
    }
    if (std::strcmp(kind, "data") == 0) {
      const long long offset = doc["o"] | -1LL;
      if (offset < 0 || static_cast<size_t>(offset) != written) {
        LOG_ERR("BLESYNC", "chunk gap at %lld, have %u", offset, (unsigned)written);
        break;
      }
      const std::string encoded = doc["d"] | "";
      // One framed message is at most MAX_MESSAGE, so the decoded chunk fits here.
      uint8_t chunk[MAX_MESSAGE];
      const int n = decodeBase64(encoded.data(), encoded.size(), chunk, sizeof(chunk));
      if (n <= 0) break;
      if (file.write(chunk, static_cast<size_t>(n)) != static_cast<size_t>(n)) {
        LOG_ERR("BLESYNC", "SD write failed at %u", (unsigned)written);
        break;
      }
      written += static_cast<size_t>(n);
      if (progress) progress(written, totalKnown ? total : 0);
      continue;
    }
    if (std::strcmp(kind, "end") == 0) {
      const long long n = doc["n"] | -1LL;
      if (n < 0 || static_cast<size_t>(n) != written) {
        LOG_ERR("BLESYNC", "size mismatch: end says %lld, wrote %u", n, (unsigned)written);
        break;
      }
      if (totalKnown && total != written) {
        LOG_ERR("BLESYNC", "size mismatch: meta said %u, wrote %u", (unsigned)total, (unsigned)written);
        break;
      }
      ok = true;
      break;
    }
    if (std::strcmp(kind, "err") == 0) {
      status = doc["s"] | LINK_FAILED;
      break;
    }
  }

  file.flush();
  file.close();
  if (!ok) {
    Storage.remove(partPath.c_str());
    LOG_ERR("BLESYNC", "transfer failed: %s (status %d)", path.c_str(), status);
    return status < 0 ? status : LINK_FAILED;
  }
  // Commit with the same park-and-swap the plugin download uses, so a failed rename cannot lose
  // an existing book at the destination.
  const std::string bak = destPath + ".bak";
  Storage.remove(bak.c_str());
  const bool hadDest = Storage.exists(destPath.c_str());
  if (hadDest && !Storage.rename(destPath.c_str(), bak.c_str())) {
    Storage.remove(partPath.c_str());
    return LINK_FAILED;
  }
  if (!Storage.rename(partPath.c_str(), destPath.c_str())) {
    Storage.remove(partPath.c_str());
    if (hadDest) Storage.rename(bak.c_str(), destPath.c_str());
    return LINK_FAILED;
  }
  Storage.remove(bak.c_str());
  LOG_INF("BLESYNC", "received %s (%u bytes)", path.c_str(), (unsigned)written);
  return status;
}

bool bleSyncLink::supportsTransfer() { return ready() && helloTransfer.load(); }
bool bleSyncLink::supportsPlan() { return ready() && helloPlan.load(); }
void bleSyncLink::cancelTransfer() { transferCancelled.store(true); }

void bleSyncLink::close() {
  if (!linkOpen) return;
  if (server) server->advertiseOnDisconnect(false);
  NimBLEDevice::getAdvertising()->stop();
  if (connected.load() && helloDone.load()) {
    send("{\"t\":\"bye\"}");
    vTaskDelay(pdMS_TO_TICKS(150));  // let the last notification leave before the link drops
  }
  if (connected.load() && server) {
    server->disconnect(connHandle.load());
    for (int i = 0; i < 50 && connected.load(); ++i) vTaskDelay(pdMS_TO_TICKS(10));
  }
  NimBLEDevice::deinit(true);
  resetState();
  linkOpen = false;
  LOG_INF("BLESYNC", "Closed");
}

#else  // CROSSPOINT_BLE_SYNC

bool bleSyncLink::compiledIn() { return false; }
bool bleSyncLink::open() { return false; }
bool bleSyncLink::isOpen() { return false; }
bool bleSyncLink::ready() { return false; }
bool bleSyncLink::waitReady(uint32_t) { return false; }
int bleSyncLink::exchange(const char*, const std::string&, const std::string&, std::string& response) {
  response.clear();
  return -1;
}
int bleSyncLink::fetchToFile(const std::string&, const std::string&, const std::function<void(size_t, size_t)>&) {
  return -1;
}
int bleSyncLink::fetchPlanToFile(const std::string&, const std::function<void(size_t, size_t)>&) { return -1; }
int bleSyncLink::streamToFile(const char*, const std::string&, const std::string&,
                              const std::function<void(size_t, size_t)>&) {
  return -1;
}
bool bleSyncLink::supportsTransfer() { return false; }
bool bleSyncLink::supportsPlan() { return false; }
void bleSyncLink::cancelTransfer() {}
void bleSyncLink::close() {}

#endif  // CROSSPOINT_BLE_SYNC
