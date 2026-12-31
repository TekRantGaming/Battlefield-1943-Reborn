#!/bin/sh
# Builds and runs the host tests of the sync group (task T-0036) on Linux or in WSL.
# Usage: sh port/platform/core/sync/tests/run.sh [compiler]   (from the repository root; default g++)
set -e
CXX="${1:-g++}"
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${BF_BUILD_DIR:-/tmp/bf_platform_sync}"
mkdir -p "$OUT"
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I"$HERE/.." \
    "$HERE/sync_tests.cpp" "$HERE/../sync_core.cpp" "$HERE/../sync_entries.cpp" -o "$OUT/sync_tests"
"$OUT/sync_tests"
