#!/bin/bash
# The download meter's words and arithmetic (src/network/NetMeterCore.h): the
# line a waiting screen draws, the speed over the last few seconds, the gap
# tally the log reports, and the request names the log is allowed to print.
#
#   host-tests/netmeter/run.sh
set -e
cd "$(dirname "$0")"
BUILD_DIR="${TMPDIR:-/tmp}/$(basename "${CXX:-c++}")-netmeter-tests-$(cd ../.. && pwd | cksum | cut -d" " -f1)"
mkdir -p "$BUILD_DIR"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror test_netmeter.cpp -o "$BUILD_DIR/test_netmeter"
"$BUILD_DIR/test_netmeter"
