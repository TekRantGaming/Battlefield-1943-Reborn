# Frame pace A/B on the release build (Server Optimisations, 14 Dec 2026): runs on/off interleaved, the same load in each
# (62 bots playing alone, Wake Island and Guadalcanal with boss and Frozen taking turns on Wake, 3-minute rounds).
# Usage: fp_ab.ps1 <prefix> <minutes> <pairs>
param([string]$Prefix = 'fp', [int]$Minutes = 15, [int]$Pairs = 2)
$env:PATH = "$env:LOCALAPPDATA\Programs\Python\Python312;" + $env:PATH
$root = 'F:\1943 Reborn\Recomp\opt-server\wt'
Set-Location $root
$rel = "$root\bf\out\build\bf-relwithdebinfo"
$common = @('--root', $root, '--server-build', $rel, '--bots', '62', '--minutes', "$Minutes",
            '--events', 'christmas,boss,frozen', '--rotation', 'wake,guadalcanal',
            '--server-arg=--bf_bots_start_grace=0', '--server-arg=--bf_bots_play_alone=true',
            '--server-arg=--bf_match_time_limit=3')
for ($i = 1; $i -le $Pairs; $i++) {
  foreach ($pace in @('true', 'false')) {
    if ((Get-Content 'F:\1943 Reborn\Recomp\game.lock' -ErrorAction SilentlyContinue) -match 'user') { 'user holds the game slot'; exit 1 }
    $name = "$Prefix" + $(if ($pace -eq 'true') { 'On' } else { 'Off' }) + "$i"
    python -I tools\stress\srvstress.py run --name $name @common "--server-arg=--bf_server_frame_pace=$pace" 2>&1 | Select-Object -Last 2
  }
}
