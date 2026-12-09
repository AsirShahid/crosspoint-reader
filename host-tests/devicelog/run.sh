#!/bin/sh
# Builds and runs the device-log core tests. No device, no PlatformIO.
#   host-tests/devicelog/run.sh
set -e
cd "$(dirname "$0")"
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-devicelog-tests-$(cd ../.. && pwd | cksum | cut -d" " -f1)"
mkdir -p "$BUILD_DIR"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I../.. test_devicelog.cpp -o "$BUILD_DIR/test_devicelog"
"$BUILD_DIR/test_devicelog"
