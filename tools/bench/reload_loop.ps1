# Same level reloads on a dedicated server with bots (D1801): a server of our own (its own LAN backend on loopback,
# never the official backend or servers) plays Guadalcanal with 63 bots and --bf_benchmark_dir, as the built-in
# benchmark's match server does, and loads Guadalcanal again and again (level.txt, as the benchmark's next scene does).
# The game keeps a level's data through a restart of the same level, kits included. Before D1801 the bots set a
# player's kit (+500, the game's counted pointer to the kit's soldier data) with a plain store, and each of the game's
# own releases of it gave back a reference that was never taken: the soldier data's count fell from one load to the
# next, and after a few loads the game deleted the data while the team's kit still held it (ROG Ally, 18 Dec 2026: the
# loading thread's calls to 0 from sub_822CBFE8 and sub_822C64B8, then a hang or a crash).
# Each load the bots log each kit's soldier data with its count ("the level's kits and their soldier data: ... N refs");
# this lists those counts per load, and the invalid calls and crash reports in the server's log.
# Usage (from the repository): powershell -File tools\bench\reload_loop.ps1 -Name rl01 [-Loads 8] [-LevelSeconds 60]
#   [-Explode] [-RawKits] [-Build <a bf-dev folder>]. The run goes to runs\<name> (server.log, loop.txt, bench\).
#   -RawKits: BF_DEV_BOTS_RAW_KIT=1 (dev builds), the plain stores of 0.4.8.12, for the A/B.
#   -Explode: every prop the bench scan lists blown up each load (trigger.txt, as the benchmark's camera asks).
#   -TickBudget 0.01: the bots' load cap cuts 4 bots every 30 s (they leave at their deaths), as the Ally's slow tick,
#     its game joining and the teams' evening made bots leave there: each leave was one of the releases (D1801).
#   -Editor: an ordinary server reloaded by the map editor's reload.txt (--bf_editor_control) instead of the
#     benchmark's level.txt. Without its game a benchmark match server's bots do not spawn again after a reload, so
#     they hold no kit and leave nothing to release; here they play every load (no -Explode then).
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [int]$Loads = 8,
    [int]$LevelSeconds = 60,  # each load's play once its bots are in, before the next reload
    [switch]$Explode,
    [switch]$RawKits,
    [switch]$Editor,
    [double]$TickBudget = -1,  # --bf_bots_tick_budget (default: the server's own)
    [string]$Build = "",      # default: bf\out\build\bf-dev
    [string]$Addr = "127.0.0.31",
    [int]$BackendPort = 28641
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Build) { $Build = Join-Path $root "bf\out\build\bf-dev" }
$dir = Join-Path $root "runs\$Name"
if (Test-Path $dir) { throw "run folder exists: $dir" }
$bin = Join-Path $dir "bin"; $user = Join-Path $dir "user"; $bench = Join-Path $dir "bench"
New-Item -ItemType Directory -Force $bin, $user, $bench | Out-Null
Copy-Item (Join-Path $Build "bf1943.exe") $bin
Get-ChildItem $Build -Filter *.dll | Copy-Item -Destination $bin
foreach ($d in "data", "fonts", "glyphs") { $p = Join-Path $Build $d; if (Test-Path $p) { Copy-Item $p $bin -Recurse } }
(Get-FileHash (Join-Path $bin "bf1943.exe")).Hash | Set-Content (Join-Path $dir "exe.sha256")
$log = Join-Path $dir "server.log"
$gameRoot = $(if ($env:BF_TEST_GAME_ROOT) { $env:BF_TEST_GAME_ROOT } else { Join-Path $root "input\pkg" })
$args_ = @("--game_data_root=`"$gameRoot`"", "--user_data_root=`"$user`"", "--log_file=`"$log`"",
    "--fullscreen=false", "--window_start=hidden", "--server", "--cl=`"-dedicated -level Levels/Guadal_Canal`"",
    "--bf_map_rotation=guadalcanal", "--bf_round_end_delay=45", "--bf_gm_max_players=64", "--bf_bots=63",
    "--bf_bots_start_grace=0", "--bf_lan_backend=true", "--bf_lan_backend_local=true",
    "--bf_lan_backend_port=$BackendPort", "--bf_gm_backend=127.0.0.1:$($BackendPort + 9)",
    "--bf_gm_listen=$($Addr):$($BackendPort + 20)", "--bf_gm_name=reload-loop", "--bf_gm_listed=false",
    "--bf_gm_upnp=false", "--job_wait_floor_ms=20", "--bf_match_tickets=9999", "--bf_match_time_limit=0",
    $(if ($Editor) { "--bf_editor_control=`"$bench`"" } else { "--bf_benchmark_dir=`"$bench`"" }),
    "--bf_update_feed=http://127.0.0.1:9/no-feed",
    "--bf_report_endpoint=http://127.0.0.1:9/no-report")
if ($TickBudget -ge 0) { $args_ += "--bf_bots_tick_budget=$TickBudget" }
Set-Content (Join-Path $dir "args.txt") ($args_ -join " ") -Encoding ascii
$env:BF_LOOPBACK_ONLY = "1"; $env:BF_LOOPBACK_ADDR = $Addr; $env:BF_BACKEND_PORTS = "$BackendPort"
$env:SDL_WINDOW_ACTIVATE_WHEN_SHOWN = "0"; $env:BF_DEV_SCRIPTED = "1"; $env:BF_DEV_NO_OPEN = "1"
$env:BF_DEV_BOTS_RAW_KIT = $(if ($RawKits) { "1" } else { "" })
$proc = Start-Process -FilePath (Join-Path $bin "bf1943.exe") -ArgumentList $args_ -WorkingDirectory $bin -WindowStyle Hidden -PassThru
"server PID $($proc.Id)$(if ($RawKits) { ', BF_DEV_BOTS_RAW_KIT=1' })" | Tee-Object -FilePath (Join-Path $dir "loop.txt") -Append

function Lines([string]$pattern) {
    if (-not (Test-Path $log)) { return @() }
    return @(Select-String -Path $log -Pattern $pattern -SimpleMatch)
}
function Note([string]$t) { $line = "$(Get-Date -Format 'HH:mm:ss') $t"; $line; Add-Content (Join-Path $dir "loop.txt") $line }
# trigger.txt is open in the server now and then: appended with a retry (Add-Content failed "Stream was not readable").
function Append([string]$path, [string]$text) {
    for ($try = 0; $try -lt 20; $try++) {
        try { [System.IO.File]::AppendAllText($path, $text, [System.Text.Encoding]::ASCII); return } catch { Start-Sleep -Milliseconds 50 }
    }
    throw "could not append to $path"
}

$trigger = Join-Path $bench "trigger.txt"
try {
    for ($i = 1; $i -le $Loads; $i++) {
        $deadline = (Get-Date).AddSeconds(240)
        # The load's round (the game's own line), then the bots' kits (not on an editor reload: it does not tell the bots).
        while ((Lines "BF match rules: round ").Count -lt $i) {
            if ($proc.HasExited) { Note "load $($i): the server exited ($($proc.ExitCode))"; return }
            if ((Get-Date) -gt $deadline) { Note "load $($i): no round in 240 s (hung load?)"; return }
            Start-Sleep 1
        }
        $kitWait = (Get-Date).AddSeconds($(if ($Editor -and $i -gt 1) { 0 } else { 30 }))
        while ((Lines "the level's kits and their soldier data").Count -lt $i -and (Get-Date) -lt $kitWait -and -not $proc.HasExited) { Start-Sleep 1 }
        if ((Lines "the level's kits and their soldier data").Count -ge $i) {
            $kits = (Lines "the level's kits and their soldier data" | Select-Object -Last 1).Line
            $refs = ([regex]::Matches($kits, '(\d+) refs') | ForEach-Object { $_.Groups[1].Value }) -join " "
            Note "load $($i): the kits' soldier data references: $refs"
        } else { Note "load $($i): round $i on" }
        $start = Get-Date
        if ($Explode -and -not $Editor) {
            while ((Lines "BF explode: scan done").Count -lt $i -and ((Get-Date) - $start).TotalSeconds -lt 60) { Start-Sleep 1 }
            $props = @(Get-Content (Join-Path $bench "props.txt") -ErrorAction SilentlyContinue).Count
            for ($k = 0; $k -lt $props; $k += 8) {
                Append $trigger ((($k..([Math]::Min($k + 7, $props - 1))) -join "`n") + "`n")
                Start-Sleep -Milliseconds 300
            }
            Note "load $($i): $props props asked for"
        }
        while (((Get-Date) - $start).TotalSeconds -lt $LevelSeconds) {
            if ($proc.HasExited) { Note "load $($i): the server exited ($($proc.ExitCode))"; return }
            Start-Sleep 1
        }
        Note "load $($i): invalid calls so far $((Lines 'invalid or unregistered function').Count)"
        if ($i -lt $Loads) {
            if ($Editor) { Set-Content (Join-Path $bench "reload.txt") "Levels/Guadal_Canal" -Encoding ascii }
            else { Set-Content (Join-Path $bench "level.txt") "guadalcanal" -Encoding ascii }
        }
    }
    Start-Sleep 15
} finally {
    $leaves = " leaves " + [char]40  # a bot's leave: "<name> leaves (room for a player)"
    Note "end: invalid calls $((Lines 'invalid or unregistered function').Count), crash reports $((Lines 'BF crash report: Signal').Count), bots without a live kit $((Lines 'has no live kit').Count), bots that left $((Lines $leaves).Count)"
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}
