#pragma once
// The freestanding half of the device log (DeviceLog.cpp): a byte ring that
// drops its oldest bytes, and the JSON string escaper the upload uses. No
// Arduino, no SD, so host-tests/devicelog can run it on the server.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace devicelog {

class Ring {
 public:
  void attach(char* storage, const size_t capacity) {
    buf_ = storage;
    cap_ = capacity;
    head_ = 0;
    len_ = 0;
    dropped_ = 0;
  }

  // Adds n bytes. When they do not fit the OLDEST bytes go, and the count is
  // kept so the file can say a gap exists rather than splice two lines together.
  void append(const char* s, size_t n) {
    if (buf_ == nullptr || cap_ == 0 || n == 0) return;
    if (n >= cap_) {
      dropped_ += static_cast<uint32_t>(len_ + (n - cap_));
      s += n - cap_;
      n = cap_;
      head_ = 0;
      len_ = 0;
    }
    const size_t over = len_ + n > cap_ ? len_ + n - cap_ : 0;
    if (over > 0) {
      head_ = (head_ + over) % cap_;
      len_ -= over;
      dropped_ += static_cast<uint32_t>(over);
    }
    const size_t tail = (head_ + len_) % cap_;
    const size_t first = n < cap_ - tail ? n : cap_ - tail;
    memcpy(buf_ + tail, s, first);
    memcpy(buf_, s + first, n - first);
    len_ += n;
  }

  // Moves up to max of the oldest bytes into out.
  size_t take(char* out, const size_t max) {
    const size_t n = max < len_ ? max : len_;
    const size_t first = n < cap_ - head_ ? n : cap_ - head_;
    memcpy(out, buf_ + head_, first);
    memcpy(out + first, buf_, n - first);
    head_ = cap_ == 0 ? 0 : (head_ + n) % cap_;
    len_ -= n;
    return n;
  }

  size_t size() const { return len_; }
  size_t capacity() const { return cap_; }
  // Bytes lost to overflow since the last call.
  uint32_t takeDropped() {
    const uint32_t d = dropped_;
    dropped_ = 0;
    return d;
  }
  bool hasDropped() const { return dropped_ != 0; }

 private:
  char* buf_ = nullptr;
  size_t cap_ = 0;
  size_t head_ = 0;
  size_t len_ = 0;
  uint32_t dropped_ = 0;
};

// Whether a sleep should join Wi-Fi only to send the log, when nothing else at that
// sleep joined it (every sync goes through the phone, no app was due). Yes after any
// download this wake: its NET lines are what the log is for, and the person was just
// on Wi-Fi. Yes for a backlog of kSleepJoinBacklog unsent bytes, so a reader that never
// syncs over Wi-Fi still sends its log now and then, but not after kSleepJoinTries
// such sends in a row failed (out of range, server down): each would cost a join on
// every sleep. Never without a login to send with, or with nothing to send.
constexpr uint32_t kSleepJoinBacklog = 16 * 1024;
constexpr uint32_t kSleepJoinTries = 2;
inline bool sleepJoinWanted(const bool canUpload, const uint32_t unsent, const bool downloadedThisWake,
                            const uint32_t failedSleepSends) {
  if (!canUpload || unsent == 0) return false;
  if (downloadedThisWake) return true;
  return unsent >= kSleepJoinBacklog && failedSleepSends < kSleepJoinTries;
}

// Writes the JSON-escaped form of in[0..n) into out (cap bytes, no terminator),
// stopping BEFORE a character that would not fit. Returns how many input bytes
// were consumed and sets *written to the bytes produced. Bytes >= 0x80 pass
// through (a log line cut at 256 bytes can end inside a UTF-8 sequence, so the
// receiver decodes with replacement).
inline size_t jsonEscape(const char* in, const size_t n, char* out, const size_t cap, size_t* written) {
  static const char hex[] = "0123456789abcdef";
  size_t o = 0;
  size_t i = 0;
  for (; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(in[i]);
    char tmp[6];
    size_t len;
    if (c == '"' || c == '\\') {
      tmp[0] = '\\';
      tmp[1] = static_cast<char>(c);
      len = 2;
    } else if (c == '\n') {
      tmp[0] = '\\';
      tmp[1] = 'n';
      len = 2;
    } else if (c == '\r') {
      tmp[0] = '\\';
      tmp[1] = 'r';
      len = 2;
    } else if (c == '\t') {
      tmp[0] = '\\';
      tmp[1] = 't';
      len = 2;
    } else if (c < 0x20) {
      tmp[0] = '\\';
      tmp[1] = 'u';
      tmp[2] = '0';
      tmp[3] = '0';
      tmp[4] = hex[c >> 4];
      tmp[5] = hex[c & 15];
      len = 6;
    } else {
      tmp[0] = static_cast<char>(c);
      len = 1;
    }
    if (o + len > cap) break;
    memcpy(out + o, tmp, len);
    o += len;
  }
  *written = o;
  return i;
}

}  // namespace devicelog
