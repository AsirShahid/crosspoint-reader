// The download meter's words and arithmetic (src/network/NetMeterCore.h).
//
// What it has to get right is what a person reads off a waiting screen: how
// much, how fast, and -- the case that started this -- when nothing is
// arriving at all, which a speed averaged since the start hides.

#include <cstdio>
#include <cstring>
#include <string>

#include "../../src/network/NetMeterCore.h"

namespace {

int failures = 0;
int checks = 0;

void check(const bool ok, const char* what, const int line) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("FAIL test_netmeter.cpp:%d  %s\n", line, what);
  }
}

void checkEqual(const std::string& actual, const std::string& expected, const char* what, const int line) {
  ++checks;
  if (actual != expected) {
    ++failures;
    std::printf("FAIL test_netmeter.cpp:%d  %s\n  got:  \"%s\"\n  want: \"%s\"\n", line, what, actual.c_str(),
                expected.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_EQ(actual, expected) checkEqual((actual), (expected), #actual, __LINE__)

std::string line(const netmeter::View& v) {
  char out[96];
  netmeter::describe(v, out, sizeof(out));
  return out;
}

netmeter::View moving(const uint32_t bytes, const uint32_t total, const uint32_t rate) {
  netmeter::View v;
  v.active = true;
  v.receiving = true;
  std::snprintf(v.host, sizeof(v.host), "%s", "www.teamziller.com");
  v.bytes = bytes;
  v.total = total;
  v.rateBps = rate;
  v.elapsedMs = 12000;
  v.quietMs = 100;
  v.attempts = 1;
  return v;
}

void testUnits() {
  char out[24];
  netmeter::formatBytes(512, out, sizeof(out));
  CHECK_EQ(std::string(out), "512 B");
  netmeter::formatBytes(38280, out, sizeof(out));
  CHECK_EQ(std::string(out), "37 KB");
  netmeter::formatBytes(1468006, out, sizeof(out));
  CHECK_EQ(std::string(out), "1.3 MB");
  // The two speeds in the 2026-12-09 log: Ziller and the Ringer.
  netmeter::formatRate(197, out, sizeof(out));
  CHECK_EQ(std::string(out), "0.2 KB/s");
  netmeter::formatRate(3355, out, sizeof(out));
  CHECK_EQ(std::string(out), "3.3 KB/s");
  // And the board's measured TLS rate, where tenths stop mattering.
  netmeter::formatRate(142336, out, sizeof(out));
  CHECK_EQ(std::string(out), "139 KB/s");
  netmeter::formatRate(0, out, sizeof(out));
  CHECK_EQ(std::string(out), "0.0 KB/s");
}

void testDescribe() {
  netmeter::View idle;
  CHECK_EQ(line(idle), "");
  netmeter::View connecting;
  connecting.active = true;
  std::snprintf(connecting.host, sizeof(connecting.host), "%s", "wp.theringer.com");
  connecting.elapsedMs = 8400;
  connecting.quietMs = 8400;
  connecting.attempts = 1;
  CHECK_EQ(line(connecting), "Connecting to wp.theringer.com, 8 s");
  connecting.attempts = 2;
  CHECK_EQ(line(connecting), "Reconnecting (try 2), 8 s");

  CHECK_EQ(line(moving(38u * 1024u, 100u * 1024u, 3174)), "38 KB of 100 KB at 3.1 KB/s");
  // Chunked: no size, so the time stands in for the bar.
  CHECK_EQ(line(moving(214u * 1024u, 0, 3481)), "214 KB at 3.4 KB/s, 12 s");

  // Nothing for a while: say that, not the tail of the last burst.
  netmeter::View stalled = moving(38u * 1024u, 100u * 1024u, 3174);
  stalled.quietMs = 12500;
  CHECK_EQ(line(stalled), "38 KB of 100 KB, nothing for 12 s");
  // Quiet and on a second connection: it lost one and is coming back.
  stalled.attempts = 2;
  CHECK_EQ(line(stalled), "38 KB of 100 KB, reconnecting (try 2)");
  // Under the stall line, a short gap still reads as moving.
  netmeter::View brief = moving(38u * 1024u, 100u * 1024u, 3174);
  brief.quietMs = netmeter::kStalledMs - 1;
  CHECK(line(brief).find("KB/s") != std::string::npos);

  // A screen narrower than the line gets a terminated prefix, never garbage.
  char tiny[8];
  netmeter::describe(moving(38u * 1024u, 100u * 1024u, 3174), tiny, sizeof(tiny));
  CHECK(std::strlen(tiny) == 7);
}

void testPercent() {
  CHECK(netmeter::percent(moving(0, 0, 0)) == -1);
  CHECK(netmeter::percent(moving(38280, 102786, 0)) == 37);
  CHECK(netmeter::percent(moving(102786, 102786, 0)) == 100);
  // A server that sent more than it promised does not draw past the end.
  CHECK(netmeter::percent(moving(200000, 102786, 0)) == 100);
  // Big files do not overflow on the way to a percentage.
  CHECK(netmeter::percent(moving(4000000000u, 4100000000u, 0)) == 97);
}

void testRateWindow() {
  netmeter::RateWindow w;
  w.reset(0);
  // 3 KB/s steadily for six seconds, a read every 100 ms.
  uint32_t bytes = 0;
  for (uint32_t t = 100; t <= 6000; t += 100) {
    bytes += 300;
    w.note(t, bytes);
  }
  const uint32_t steady = w.rate(6000);
  CHECK(steady >= 2900 && steady <= 3100);
  // Then nothing: the rate falls to nothing within the window, rather than
  // holding the old number while the screen claims it is moving.
  for (uint32_t t = 6500; t <= 11000; t += 500) w.note(t, bytes);
  CHECK(w.rate(11000) == 0);
  // A burst after the stall reads as the burst, not an average since start.
  for (uint32_t t = 11100; t <= 15000; t += 100) {
    bytes += 1400;
    w.note(t, bytes);
  }
  const uint32_t burst = w.rate(15000);
  CHECK(burst > 12000 && burst < 15000);
  // Too soon after a reset to say anything.
  netmeter::RateWindow fresh;
  fresh.reset(1000);
  fresh.note(1200, 5000);
  CHECK(fresh.rate(1200) == 0);
}

void testGaps() {
  netmeter::GapTally gaps;
  gaps.note(120);
  gaps.note(1999);
  gaps.note(2000);
  gaps.note(31200);
  CHECK(gaps.longestMs == 31200);
  CHECK(gaps.longGaps == 2);
}

void testNames() {
  char out[96];
  netmeter::hostOf("https://www.teamziller.com/rss/", out, sizeof(out));
  CHECK_EQ(std::string(out), "www.teamziller.com");
  netmeter::hostOf("https://user:secret@crosspoint.asir.dev:8443/opds?x=1", out, sizeof(out));
  CHECK_EQ(std::string(out), "crosspoint.asir.dev");
  netmeter::hostOf("", out, sizeof(out));
  CHECK_EQ(std::string(out), "");
  // The log names a request by host and path, never its query or a password.
  netmeter::logName("https://api.open-meteo.com/v1/forecast?latitude=40.8&key=abc", out, sizeof(out));
  CHECK_EQ(std::string(out), "api.open-meteo.com/v1/forecast");
  netmeter::logName("https://asir:hunter2@crosspoint.asir.dev/opds/books#top", out, sizeof(out));
  CHECK_EQ(std::string(out), "crosspoint.asir.dev/opds/books");
  CHECK(std::string(out).find("hunter2") == std::string::npos);
}

}  // namespace

int main() {
  testUnits();
  testDescribe();
  testPercent();
  testRateWindow();
  testGaps();
  testNames();
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
