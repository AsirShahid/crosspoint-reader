#pragma once

#include <esp_partition.h>

#include <cstddef>
#include <cstdint>

// X4 (and X3) factory bootloaders accept our patch_firmware_image.py-patched
// firmware.bin (web flasher proves this), but the running ESP-IDF's
// esp_image_verify rejects with bogus efuse-blk-rev errors. Both SD-card and
// OTA update paths bypass that runtime check by writing the OTA app partition
// raw and updating otadata directly — same scheme as the web flasher
// (crosspoint-reader-docs/src/lib/flasher/OtaPartition.ts).
//
// Layout reference: esp_flash_partitions.h. CRC covers ota_seq (4 bytes) only.

namespace ota_boot {

struct __attribute__((packed)) SelectEntry {
  uint32_t ota_seq;
  uint8_t seq_label[20];
  uint32_t ota_state;
  uint32_t crc;
};
static_assert(sizeof(SelectEntry) == 32, "SelectEntry must be 32 bytes");

constexpr uint32_t kOtaImgNew = 0;      // ESP_OTA_IMG_NEW
constexpr uint32_t kOtaImgInvalid = 3;  // ESP_OTA_IMG_INVALID
constexpr uint32_t kOtaImgAborted = 4;  // ESP_OTA_IMG_ABORTED
constexpr size_t kOtaSeqCrcLen = 4;

// CRC32-LE over the 4-byte ota_seq, init UINT32_MAX. Matches IDF and web flasher.
uint32_t computeSeqCrc(uint32_t seq);

// Switch the bootloader's selected app partition to `dest` by writing a fresh
// otadata entry into the inactive otadata slot. Bypasses esp_ota_set_boot_partition's
// esp_image_verify call. The bytes in `dest` must already be a valid app image
// (e.g. patch_firmware_image.py output) — caller is responsible for that.
//
// Returns true on success.
bool switchTo(const esp_partition_t* dest);

// Rollback. switchTo() stamps the new slot ESP_OTA_IMG_NEW, and the bootloader
// (built with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) boots it once in
// PENDING_VERIFY. main.cpp overrides verifyRollbackLater(), so nothing confirms
// that image until it has proved itself; a reset before then makes the
// bootloader mark it ABORTED and boot the previous slot.
//
// Confirms the running image if, and only if, it is still PENDING_VERIFY.
// Idempotent; a USB-flashed image (otadata state undefined) or an already
// confirmed one is left alone. Every update path calls this before it writes
// the other slot: esp_ota_begin() refuses with ESP_ERR_OTA_ROLLBACK_INVALID_STATE
// while the running image is unconfirmed, and the raw SD path would otherwise
// overwrite the only image the bootloader could fall back to.
// `why` goes in the log. Returns false only when confirming failed.
bool confirmRunningImage(const char* why);

// True, and logged, when the other app slot holds an update the bootloader
// rolled back (ABORTED) or the app rejected (INVALID).
bool lastUpdateRolledBack();

}  // namespace ota_boot
