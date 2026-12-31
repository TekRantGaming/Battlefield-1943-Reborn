# Builds and runs the host tests of the threads group (task T-0037) on Windows. The sync group's core is built in
# too, since the threads group uses its guest memory helpers.
# Usage: powershell -NoProfile -File port/platform/core/threads/tests/run.ps1 [-Cxx clang++]
param([string]$Cxx = "clang++")
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Resolve-Path (Join-Path $here "..\..\..\..\..")
$out = Join-Path $root "build\platform_threads"
New-Item -ItemType Directory -Force $out | Out-Null
$exe = Join-Path $out "threads_tests.exe"
& $Cxx -std=c++20 -O2 -Wall -Wextra -Werror -I (Join-Path $here "..") `
    (Join-Path $here "threads_tests.cpp") (Join-Path $here "..\threads_entries.cpp") `
    (Join-Path $here "..\..\sync\sync_core.cpp") -o $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Task T-0251: the host sleep of SDK 0.12, on the real clock.
$exe = Join-Path $out "host_sleep_tests.exe"
& $Cxx -std=c++20 -O2 -Wall -Wextra -Werror -I (Join-Path $here "..") `
    (Join-Path $here "host_sleep_tests.cpp") (Join-Path $here "..\host_sleep.cpp") -o $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Task T-0109: the close of a timer, on the real timer service and dispatcher.
$core = Join-Path $here "..\.."
$exe = Join-Path $out "timer_close_tests.exe"
& $Cxx -std=c++20 -O2 -fwrapv -Wall -Wextra -Werror `
    (Join-Path $here "timer_close_tests.cpp") (Join-Path $core "threads/threads_entries.cpp") `
    (Join-Path $core "sync/sync_core.cpp") (Join-Path $core "sync/sync_entries.cpp") `
    (Join-Path $core "time/time_core.cpp") (Join-Path $core "time/timer_core.cpp") -o $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $exe
exit $LASTEXITCODE
