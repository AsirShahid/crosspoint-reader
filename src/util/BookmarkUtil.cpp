#include "BookmarkUtil.h"

#include <Utf8.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

std::string BookmarkUtil::getBookmarksDir() { return "/.crosspoint/bookmarks/"; }

std::string BookmarkUtil::getBookmarkPath(const std::string& bookPath) {
  // remove leading slash and replace internal slashes to create a flat filename
  std::string bookName = std::string(bookPath).erase(0, 1);
  std::replace(bookName.begin(), bookName.end(), '/', '_');
  std::replace(bookName.begin(), bookName.end(), '\\', '_');
  const size_t lastDot = bookName.find_last_of('.');
  if (lastDot != std::string::npos) {
    bookName.erase(lastDot);
  }
  bookName += ".json";
  return getBookmarksDir() + bookName;
}

std::string BookmarkUtil::sanitizeBookmarkSummary(std::string summary) {
  // A run of whitespace becomes one space, and both ends are trimmed: this
  // used to delete the newlines that survived collapsing, which joined the
  // words either side of every line break.
  summary = utf8CollapseWhitespace(summary);
  // Cut on a character boundary; this also drops a split character left by older firmware.
  summary.resize(utf8SafeTruncateBuffer(summary.data(), std::min<int>(summary.size(), 72)));
  return summary;
}

uint64_t BookmarkUtil::syncId(const std::string& xpath) {
  uint8_t digest[32] = {};
  if (mbedtls_sha256(reinterpret_cast<const unsigned char*>(xpath.data()), xpath.size(), digest, 0) != 0) return 0;
  uint64_t id = 0;
  for (size_t i = 0; i < 8; ++i) id = id << 8 | digest[i];
  return id;
}

void BookmarkUtil::formatSyncId(const uint64_t id, char* out) {
  snprintf(out, SYNC_ID_HEX_SIZE, "%016llx", static_cast<unsigned long long>(id));
}

bool BookmarkUtil::parseSyncId(const char* hex, uint64_t& id) {
  if (!hex || strlen(hex) != SYNC_ID_HEX_SIZE - 1 || strspn(hex, "0123456789abcdef") != SYNC_ID_HEX_SIZE - 1) {
    return false;
  }
  id = strtoull(hex, nullptr, 16);
  return true;
}
