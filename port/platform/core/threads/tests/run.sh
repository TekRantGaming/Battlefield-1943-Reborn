#!/bin/sh
# Builds and runs the host tests of the threads group (task T-0037) on Linux or in WSL.
# Usage: sh port/platform/core/threads/tests/run.sh [--sanitize] [compiler]   (default g++)
# --sanitize builds with the address sanitizer, which sees a timer that writes into a closed object (T-0109).
set -e
SANITIZE=""
if [ "${1:-}" = "--sanitize" ]; then
    SANITIZE="-g -fsanitize=address -fno-omit-frame-pointer"
    export ASAN_OPTIONS=detect_leaks=0
    shift
fi
CXX="${1:-g++}"
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${BF_BUILD_DIR:-/tmp/bf_platform_threads}"
mkdir -p "$OUT"
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror $SANITIZE -pthread -I"$HERE/.." \
    "$HERE/threads_tests.cpp" "$HERE/../threads_entries.cpp" "$HERE/../../sync/sync_core.cpp" -o "$OUT/threads_tests"
"$OUT/threads_tests"

# Task T-0251: the host sleep of SDK 0.12, on the real clock.
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror $SANITIZE -pthread -I"$HERE/.."     "$HERE/host_sleep_tests.cpp" "$HERE/../host_sleep.cpp" -o "$OUT/host_sleep_tests"
"$OUT/host_sleep_tests"

# Task T-0109: the close of a timer, on the real timer service and dispatcher.
CORE="$HERE/../.."
"$CXX" -std=c++20 -O2 -fwrapv -Wall -Wextra -Werror $SANITIZE -pthread \
    "$HERE/timer_close_tests.cpp" "$CORE/threads/threads_entries.cpp" \
    "$CORE/sync/sync_core.cpp" "$CORE/sync/sync_entries.cpp" \
    "$CORE/time/time_core.cpp" "$CORE/time/timer_core.cpp" -o "$OUT/timer_close_tests"
"$OUT/timer_close_tests"
