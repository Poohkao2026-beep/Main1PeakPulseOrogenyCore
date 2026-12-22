#!/bin/bash
# Usage: run.sh <peakpulse include dir> <runs> <messages per run> [compiler]
set -eu
INC=$1; RUNS=$2; N=$3; CXX=${4:-g++}
HERE=$(cd "$(dirname "$0")" && pwd); B=$(mktemp -d)
F="-std=c++20 -O2 -pthread -I$INC"
$CXX $F "$HERE/stale_lap.cpp" -o "$B/release"
$CXX $F -DPEAK_PULSE_SPSC_MUTATE_WEAKEN_ORDER "$HERE/stale_lap.cpp" -o "$B/relaxed"
echo "machine: $(uname -sm); compiler: $($CXX --version | head -1)"
for v in release relaxed; do for i in $(seq "$RUNS"); do echo "$v run$i $("$B/$v" "$N")"; done; done
rm -rf "$B"
