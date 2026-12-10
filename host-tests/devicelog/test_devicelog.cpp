// Host test for the freestanding half of the device log. A check names what it
// guards; a mutant of the ring or the escaper must turn at least one red.
#include <cstdio>
#include <string>

#include "src/util/DeviceLogCore.h"

static int checks = 0;
static int failed = 0;
#define CHECK(cond, what)                                   \
  do {                                                      \
    ++checks;                                               \
    if (!(cond)) {                                          \
      ++failed;                                             \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, what); \
    }                                                       \
  } while (0)

static std::string drain(devicelog::Ring& r) {
  std::string out;
  char piece[7];  // deliberately not a divisor of any capacity
  for (;;) {
    const size_t n = r.take(piece, sizeof(piece));
    if (n == 0) break;
    out.append(piece, n);
  }
  return out;
}

int main() {
  {
    char store[16];
    devicelog::Ring r;
    r.attach(store, sizeof(store));
    r.append("abc\n", 4);
    r.append("def\n", 4);
    CHECK(r.size() == 8, "size after two appends");
    CHECK(drain(r) == "abc\ndef\n", "bytes come out oldest first");
    CHECK(r.size() == 0 && !r.hasDropped(), "empty and nothing lost");
  }
  {
    char store[10];
    devicelog::Ring r;
    r.attach(store, sizeof(store));
    r.append("0123456789", 10);  // exactly full
    CHECK(!r.hasDropped() && r.size() == 10, "exactly full drops nothing");
    r.append("AB", 2);  // wraps and evicts 01
    CHECK(r.hasDropped(), "overflow is noted");
    CHECK(r.takeDropped() == 2 && r.takeDropped() == 0, "the dropped count is exact and resets");
    CHECK(drain(r) == "23456789AB", "the oldest bytes went, the newest stay, across the wrap");
  }
  {
    char store[8];
    devicelog::Ring r;
    r.attach(store, sizeof(store));
    r.append("xy", 2);
    r.append("ABCDEFGHIJKL", 12);
    CHECK(r.size() == 8, "oversized append fills the ring");
    CHECK(r.takeDropped() == 2 + 4, "oversized append counts old bytes and the cut head");
    CHECK(drain(r) == "EFGHIJKL", "oversized append keeps exactly the last capacity bytes");
  }
  {
    char store[8];
    devicelog::Ring r;
    r.attach(store, sizeof(store));
    for (int i = 0; i < 100; ++i) {
      char b[3] = {static_cast<char>('a' + i % 26), static_cast<char>('A' + i % 26), '\n'};
      r.append(b, 3);
    }
    CHECK(r.size() == 8, "a long run stays at capacity");
    const std::string tail = drain(r);
    CHECK(tail.size() == 8 && tail.substr(tail.size() - 3) == "vV\n", "the newest line is last after 100 appends");
  }
  {
    // No storage attached: appends are ignored, not a crash.
    devicelog::Ring r;
    r.append("x", 1);
    CHECK(r.size() == 0, "an unattached ring holds nothing");
  }
  {
    char out[64];
    size_t w = 0;
    const char in[] = "a\"b\\c\nd\te\r\x01";
    const size_t used = devicelog::jsonEscape(in, sizeof(in) - 1, out, sizeof(out), &w);
    CHECK(used == sizeof(in) - 1, "everything consumed when it fits");
    CHECK(std::string(out, w) == "a\\\"b\\\\c\\nd\\te\\r\\u0001", "quote, backslash, newline, tab, CR and control bytes");
  }
  {
    char out[4];
    size_t w = 0;
    // "\n" needs two bytes; with 3 free after "ab" it must not be split.
    const size_t used = devicelog::jsonEscape("ab\ncd", 5, out, 3, &w);
    CHECK(used == 2 && w == 2, "stops before an escape that would not fit");
    size_t w2 = 0;
    const size_t used2 = devicelog::jsonEscape("\x01", 1, out, 5, &w2);
    CHECK(used2 == 0 && w2 == 0, "a six byte escape is not cut to fit five");
  }
  {
    // The escaped text decodes back to the original: check against a minimal decoder.
    const std::string original = std::string("line \"one\"\n[123] [INF] [X] path\\to\\file\t\x02 end\n");
    char out[256];
    size_t w = 0;
    devicelog::jsonEscape(original.data(), original.size(), out, sizeof(out), &w);
    std::string back;
    for (size_t i = 0; i < w; ++i) {
      if (out[i] != '\\') {
        back += out[i];
        continue;
      }
      ++i;
      switch (out[i]) {
        case 'n': back += '\n'; break;
        case 'r': back += '\r'; break;
        case 't': back += '\t'; break;
        case '"': back += '"'; break;
        case '\\': back += '\\'; break;
        case 'u': {
          back += static_cast<char>(std::stoi(std::string(out + i + 3, 2), nullptr, 16));
          i += 4;
          break;
        }
      }
    }
    CHECK(back == original, "escape then decode round-trips");
  }
  {
    using devicelog::kSleepJoinBacklog;
    using devicelog::sleepJoinWanted;
    // Asir's case: every sync through the phone, a HOOPS refresh this wake, a few KB of NET lines.
    CHECK(sleepJoinWanted(true, 3000, true, 0), "downloads this wake send a small log");
    CHECK(sleepJoinWanted(true, 3000, true, 9), "downloads this wake send even after failed sleeps");
    CHECK(!sleepJoinWanted(true, 3000, false, 0), "a small log and no downloads costs no join");
    CHECK(sleepJoinWanted(true, kSleepJoinBacklog, false, 0), "a backlog sends on its own");
    CHECK(!sleepJoinWanted(true, kSleepJoinBacklog - 1, false, 0), "just under the backlog does not");
    CHECK(sleepJoinWanted(true, kSleepJoinBacklog, false, 1), "one failed sleep send still retries the backlog");
    CHECK(!sleepJoinWanted(true, 100000, false, 2), "two failed sleep sends stop the backlog joins");
    CHECK(!sleepJoinWanted(false, 100000, true, 0), "no login, no join");
    CHECK(!sleepJoinWanted(true, 0, true, 0), "nothing unsent, no join");
  }
  std::printf("devicelog: %d checks, %d failed\n", checks, failed);
  return failed == 0 ? 0 : 1;
}
