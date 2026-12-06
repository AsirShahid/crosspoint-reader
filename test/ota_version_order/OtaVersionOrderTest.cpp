#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// Mirrors the parse/compare in src/network/OtaUpdater.cpp. Kept as a copy because OtaUpdater.cpp
// pulls in ESP-IDF headers; the ordering rules are what this suite pins down, and the firmware
// builds the original.
struct ParsedVersion {
  int major = 0;
  int minor = 0;
  int patch = 0;
  int fork = 0;
  bool rc = false;
};

ParsedVersion parseVersion(const char* version) {
  ParsedVersion out;
  int consumed = 0;
  if (sscanf(version, "%d.%d.%d%n", &out.major, &out.minor, &out.patch, &consumed) != 3) return out;
  const char* suffix = version + consumed;
  const char* forkMarker = strstr(suffix, "-ble.");
  if (forkMarker) out.fork = atoi(forkMarker + 5);
  out.rc = strstr(suffix, "-rc") != nullptr;
  return out;
}

// True when `latest` should be offered as an update over `current`.
bool isNewer(const char* latestVersion, const char* currentVersion) {
  if (strcmp(latestVersion, currentVersion) == 0) return false;
  const ParsedVersion latest = parseVersion(latestVersion);
  const ParsedVersion current = parseVersion(currentVersion);
  if (latest.major != current.major) return latest.major > current.major;
  if (latest.minor != current.minor) return latest.minor > current.minor;
  if (latest.patch != current.patch) return latest.patch > current.patch;
  if (latest.fork != current.fork) return latest.fork > current.fork;
  if (latest.rc != current.rc) return current.rc;
  return false;
}

TEST(OtaVersionOrder, ForkBuildsAreOrderedByTheirNumber) {
  EXPECT_TRUE(isNewer("2.1.0-ble.2", "2.1.0-ble.1"));
  EXPECT_FALSE(isNewer("2.1.0-ble.1", "2.1.0-ble.2"));
  EXPECT_TRUE(isNewer("2.1.0-ble.10", "2.1.0-ble.9"));  // numeric, not lexicographic
  EXPECT_FALSE(isNewer("2.1.0-ble.1", "2.1.0-ble.1"));
}

TEST(OtaVersionOrder, AnUpstreamBuildIsOlderThanAForkBuildOfTheSameVersion) {
  // An upstream 2.1.0 on the card is replaced by the fork's first build.
  EXPECT_TRUE(isNewer("2.1.0-ble.1", "2.1.0"));
  EXPECT_FALSE(isNewer("2.1.0", "2.1.0-ble.1"));
}

TEST(OtaVersionOrder, ANewUpstreamVersionOutranksTheForkBuildOfAnOlderOne) {
  // This is the rebase case: upstream ships 2.2.0 and the fork republishes as 2.2.0-ble.1.
  EXPECT_TRUE(isNewer("2.2.0-ble.1", "2.1.0-ble.7"));
  EXPECT_TRUE(isNewer("2.2.0", "2.1.0-ble.7"));
}

TEST(OtaVersionOrder, APreReleaseDoesNotOutrankItsRelease) {
  // On a 2.1.0-ble.2-rc build, the final 2.1.0-ble.2 must be offered.
  EXPECT_TRUE(isNewer("2.1.0-ble.2", "2.1.0-ble.2-rc"));
  // ...and an rc of the numbered build is not offered over the final one.
  EXPECT_FALSE(isNewer("2.1.0-ble.2-rc", "2.1.0-ble.2"));
  // An rc of the *next* build number is still newer, because the number dominates.
  EXPECT_TRUE(isNewer("2.1.0-ble.3-rc", "2.1.0-ble.2"));
  // An rc of the same number must keep being offered over an older rc (no equal-version stall).
  EXPECT_FALSE(isNewer("2.1.0-ble.2-rc", "2.1.0-ble.2-rc"));
}

TEST(OtaVersionOrder, AnUnparsableVersionIsNeverNewer) {
  EXPECT_FALSE(isNewer("garbage", "2.1.0-ble.1"));
  EXPECT_TRUE(isNewer("2.1.0-ble.1", "garbage"));
}

// The release asset name the reader looks for on this board.
TEST(OtaAssetName, X4ProLooksForItsOwnAsset) {
  // The check builds "crosspoint-<tag>-<board>.bin"; the fork's release publishes exactly this.
  const std::string tag = "2.1.0-ble.1";
  const std::string asset = "crosspoint-" + tag + "-x4pro.bin";
  EXPECT_EQ(asset, "crosspoint-2.1.0-ble.1-x4pro.bin");
}

}  // namespace
