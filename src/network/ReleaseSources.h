#pragma once

// Where the update check asks for the latest release, in the order it asks.
//
// FORK CHANGE: this list is this fork's own releases and nothing else.
// CrossPlay's version asked its own site (crossplay.ma-r-s.com/api/latest)
// and then ma-r-s/crossplay on GitHub. After the CrossPlay merge that made
// every unit check CrossPlay's v1.16.x instead of this fork's -ble.<n>
// builds: 1.16.1 is older than 2.1.0, so Check for Updates said "no update"
// for good, and a hung site request held the screen for up to a minute per
// source with no way out. The fork's releases are the only ones that carry
// Bluetooth progress sync, so they are the only ones a unit may install.
//
// The loop in OtaUpdater::checkForUpdate still walks this list, so a second
// source of THIS fork's releases (a mirror) can be appended without touching
// it. host-tests/devreport pins that nothing here points at ma-r-s.

namespace release_sources {

constexpr const char* const kUrls[] = {
    "https://api.github.com/repos/AsirShahid/crosspoint-reader/releases/latest",
};
constexpr int kCount = static_cast<int>(sizeof(kUrls) / sizeof(kUrls[0]));

}  // namespace release_sources
