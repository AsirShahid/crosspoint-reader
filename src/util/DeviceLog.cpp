#include "DeviceLog.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "DeviceLogCore.h"
#include "network/NetMeter.h"
#include "sync/SyncRequest.h"
#include "util/DeviceHostname.h"
#include "util/UrlUtils.h"

#ifndef CROSSPOINT_VERSION
#define CROSSPOINT_VERSION "dev"
#endif

namespace devicelog {
namespace {

constexpr const char* kTag = "DEVLOG";
constexpr const char* kPath = "/.crosspoint/device.log";
constexpr const char* kOldPath = "/.crosspoint/device.log.1";
constexpr const char* kPosPath = "/.crosspoint/device.log.pos";
constexpr const char* kOptOut = "/.crosspoint/no-device-log";
constexpr size_t kRingBytes = 24 * 1024;
constexpr size_t kFallbackRingBytes = 6 * 1024;
constexpr uint32_t kRotateBytes = 192 * 1024;
// Raw bytes per PUT. Escaped it stays well under SyncRequest::BUFFER_SIZE.
constexpr size_t kChunkBytes = 8 * 1024;
constexpr int kMaxChunksPerUpload = 3;
constexpr unsigned long kRetryAfterFailureMs = 30000;

Ring ring;
portMUX_TYPE ringLock = portMUX_INITIALIZER_UNLOCKED;
bool active = false;
bool flushing = false;
uint32_t bootCount = 0;
uint32_t generation = 0;  // bumps when the file rotates, so the server can tell a new file from the old
uint32_t sentTo = 0;      // bytes of the current file the server has
uint32_t fileBytes = 0;   // size of the current file
unsigned long lastFailureAt = 0;
bool lastUploadFailed = false;
uint32_t failedSleepSends = 0;  // sleeps in a row whose own join or send failed; 3rd number in the pos file

// Called from logPrintf on any task. Short, takes no allocation, logs nothing.
void sink(const char* line) {
  if (!active || line == nullptr) return;
  const size_t n = strnlen(line, 256);
  portENTER_CRITICAL(&ringLock);
  ring.append(line, n);
  portEXIT_CRITICAL(&ringLock);
}

void savePos() {
  char text[40];
  // Firmware before ble.31 reads the first two numbers and ignores the third.
  snprintf(text, sizeof(text), "%u %u %u\n", static_cast<unsigned>(generation), static_cast<unsigned>(sentTo),
           static_cast<unsigned>(failedSleepSends));
  Storage.writeFile(kPosPath, String(text));
}

void loadPos() {
  generation = 0;
  sentTo = 0;
  failedSleepSends = 0;
  char text[40] = {};
  if (Storage.readFileToBuffer(kPosPath, text, sizeof(text) - 1) > 0) {
    unsigned g = 0;
    unsigned s = 0;
    unsigned f = 0;
    const int got = sscanf(text, "%u %u %u", &g, &s, &f);
    if (got >= 2) {
      generation = g;
      sentTo = s;
    }
    if (got == 3) failedSleepSends = f;
  }
  fileBytes = 0;
  HalFile f;
  if (Storage.openFileForRead(kTag, kPath, f)) {
    fileBytes = static_cast<uint32_t>(f.size());
    f.close();
  }
  if (sentTo > fileBytes) sentTo = fileBytes;  // the card was edited or swapped: start from what is there
}

void rotateIfNeeded() {
  if (fileBytes <= kRotateBytes) return;
  const uint32_t unsent = fileBytes - sentTo;
  Storage.remove(kOldPath);
  if (!Storage.rename(kPath, kOldPath)) {
    Storage.remove(kPath);
  }
  generation++;
  sentTo = 0;
  fileBytes = 0;
  savePos();
  LOG_INF(kTag, "device.log rotated; %u bytes were never sent", static_cast<unsigned>(unsent));
}

bool canUpload() { return KOREADER_STORE.hasCredentials() && !KOREADER_STORE.getServerUrl().empty(); }

}  // namespace

size_t pending() { return active ? ring.size() : 0; }

void flush() {
  if (!active || flushing || ring.size() == 0) return;
  flushing = true;
  HalFile f;
  if (Storage.openFileForAppend(kTag, kPath, f)) {
    char piece[512];
    for (;;) {
      size_t n;
      uint32_t dropped;
      portENTER_CRITICAL(&ringLock);
      dropped = ring.takeDropped();
      n = ring.take(piece, sizeof(piece));
      portEXIT_CRITICAL(&ringLock);
      if (n == 0 && dropped == 0) break;
      if (dropped > 0) {
        char note[72];
        const int len = snprintf(note, sizeof(note), "[LOG] %u bytes of log were lost before this point\n",
                                 static_cast<unsigned>(dropped));
        f.write(reinterpret_cast<const uint8_t*>(note), static_cast<size_t>(len));
        fileBytes += static_cast<uint32_t>(len);
      }
      if (n > 0) {
        f.write(reinterpret_cast<const uint8_t*>(piece), n);
        fileBytes += static_cast<uint32_t>(n);
      }
    }
    f.close();
  }
  flushing = false;
  rotateIfNeeded();
}

void begin() {
  if (Storage.exists(kOptOut)) return;
  if (active) return;
#ifdef BOARD_HAS_PSRAM
  char* storage = static_cast<char*>(heap_caps_malloc(kRingBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  size_t cap = kRingBytes;
  if (storage == nullptr) {
    storage = static_cast<char*>(malloc(kFallbackRingBytes));
    cap = kFallbackRingBytes;
  }
#else
  char* storage = static_cast<char*>(malloc(kFallbackRingBytes));
  const size_t cap = kFallbackRingBytes;
#endif
  if (storage == nullptr) return;
  ring.attach(storage, cap);
  loadPos();
  bootCount = 1;
  // The boot counter lives beside the position so lines from different boots can be told apart.
  {
    char text[16] = {};
    if (Storage.readFileToBuffer("/.crosspoint/device.log.boot", text, sizeof(text) - 1) > 0) {
      bootCount = static_cast<uint32_t>(strtoul(text, nullptr, 10)) + 1;
    }
    char out[16];
    snprintf(out, sizeof(out), "%u\n", static_cast<unsigned>(bootCount));
    Storage.writeFile("/.crosspoint/device.log.boot", String(out));
  }
  active = true;
  logSetSink(&sink);
  LOG_INF("BOOT", "boot=%u fw=%s reset=%d free_heap=%u", static_cast<unsigned>(bootCount), CROSSPOINT_VERSION,
          static_cast<int>(esp_reset_reason()), static_cast<unsigned>(ESP.getFreeHeap()));
}

bool uploadIfOnline() {
  if (!active) return false;
  if (WiFi.status() != WL_CONNECTED) return false;
  // Not gated on Sync Connection: the log always goes straight over Wi-Fi (SyncRequest), and
  // gating it on "Phone" meant a reader set that way never sent its log at all.
  if (!canUpload()) return false;
  if (lastUploadFailed && millis() - lastFailureAt < kRetryAfterFailureMs) return false;
  flush();
  if (fileBytes <= sentTo) return true;

  SyncRequest request;
  if (!request.ready()) {
    LOG_INF(kTag, "upload skipped: not enough heap for a TLS request");
    return false;
  }
  auto raw = makeUniqueNoThrow<char[]>(kChunkBytes);
  if (!raw) return false;
  const std::string url = UrlUtils::buildUrl(UrlUtils::ensureProtocol(KOREADER_STORE.getServerUrl()), "/inbox/log");

  for (int round = 0; round < kMaxChunksPerUpload && fileBytes > sentTo; ++round) {
    size_t got = 0;
    {
      HalFile f;
      if (!Storage.openFileForRead(kTag, kPath, f) || !f.seekSet(sentTo)) return false;
      const size_t want = fileBytes - sentTo < kChunkBytes ? fileBytes - sentTo : kChunkBytes;
      const int r = f.read(raw.get(), want);
      f.close();
      if (r <= 0) return false;
      got = static_cast<size_t>(r);
    }
    char* body = request.body();
    const size_t cap = SyncRequest::BUFFER_SIZE - 1;
    const int head = snprintf(body, cap,
                              "{\"dev\":\"%s\",\"fw\":\"%s\",\"boot\":%u,\"gen\":%u,\"from\":%u,\"up_ms\":%lu,\"log\":\"",
                              devicehost::mdnsName(), CROSSPOINT_VERSION, static_cast<unsigned>(bootCount),
                              static_cast<unsigned>(generation), static_cast<unsigned>(sentTo), millis());
    if (head <= 0 || static_cast<size_t>(head) + 4 >= cap) return false;
    size_t written = 0;
    const size_t used = jsonEscape(raw.get(), got, body + head, cap - static_cast<size_t>(head) - 3, &written);
    if (used == 0) return false;
    memcpy(body + head + written, "\"}", 2);
    JsonDocument response;
    const bool sent = request.sendBody(url, static_cast<size_t>(head) + written + 2, response);
    if (!sent || !response["ok"].as<bool>()) {
      lastUploadFailed = true;
      lastFailureAt = millis();
      LOG_ERR(kTag, "upload failed (sent=%d); %u bytes wait on the card", sent ? 1 : 0,
              static_cast<unsigned>(fileBytes - sentTo));
      return false;
    }
    lastUploadFailed = false;
    failedSleepSends = 0;
    sentTo += static_cast<uint32_t>(used);
    savePos();
  }
  return true;
}

void sendOnSleep(bool (*join)()) {
  if (!active) return;
  flush();
  if (WiFi.status() != WL_CONNECTED) {
    if (join == nullptr) return;
    const uint32_t unsent = fileBytes > sentTo ? fileBytes - sentTo : 0;
    const bool downloaded = netmeter::ranSince(0);
    if (!sleepJoinWanted(canUpload(), unsent, downloaded, failedSleepSends)) return;
    LOG_INF(kTag, "joining Wi-Fi to send %u B of log (%s)", static_cast<unsigned>(unsent),
            downloaded ? "downloads this wake" : "backlog");
    const bool sent = join() && uploadIfOnline();
    if (!sent) {
      if (failedSleepSends < 255) failedSleepSends++;
      savePos();
      LOG_INF(kTag, "log not sent on sleep (%u in a row); it waits on the card",
              static_cast<unsigned>(failedSleepSends));
    }
    return;
  }
  uploadIfOnline();
}

}  // namespace devicelog
