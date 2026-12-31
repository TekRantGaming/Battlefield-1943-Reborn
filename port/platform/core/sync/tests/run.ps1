# Builds and runs the host tests of the sync group (task T-0036) on Windows.
# Usage: powershell -NoProfile -File port/platform/core/sync/tests/run.ps1 [-Cxx clang++]
param([string]$Cxx = "clang++")
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Resolve-Path (Join-Path $here "..\..\..\..\..")
$out = Join-Path $root "build\platform_sync"
New-Item -ItemType Directory -Force $out | Out-Null
$exe = Join-Path $out "sync_tests.exe"
& $Cxx -std=c++20 -O2 -Wall -Wextra -Werror -I (Join-Path $here "..") `
    (Join-Path $here "sync_tests.cpp") (Join-Path $here "..\sync_core.cpp") (Join-Path $here "..\sync_entries.cpp") `
    -o $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $exe
exit $LASTEXITCODE
