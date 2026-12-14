# Player-build frame time A/B (Server Optimisations, 14 Dec 2026): the frame timer hook (sub_822C7388) is now in every
# build, players' too, where ServerFramePace must return at once. Two release player builds, interleaved A B A B, one
# client each run against the same local server (62 bots), frame stats every 5 s (BF_FRAME_STATS=1), uncapped.
# Usage: cl_ab.ps1 <before build dir> <after build dir> [-Prefix cl] [-Minutes 4] [-Pairs 2]
param([string]$Before, [string]$After, [string]$Prefix = 'cl', [int]$Minutes = 4, [int]$Pairs = 2)
$env:PATH = "$env:LOCALAPPDATA\Programs\Python\Python312;" + $env:PATH
$env:BF_FRAME_STATS = '1'
$root = 'F:\1943 Reborn\Recomp\opt-server\wt'
Set-Location $root
$srv = Join-Path $root 'bf\out\build\bf-relwithdebinfo'
$common = @('--root', $root, '--server-build', $srv, '--bots', '62', '--minutes', "$Minutes", '--clients', '1',
            '--life', '9000,9000', '--events', 'christmas', '--rotation', 'guadalcanal',
            '--server-arg=--bf_bots_start_grace=0', '--client-arg=--bf_max_fps=0',
            '--client-arg=--native_x_renderer_present_mode=immediate')
for ($i = 1; $i -le $Pairs; $i++) {
  foreach ($pair in @(@('B', $Before), @('A', $After))) {
    if ((Get-Content 'F:\1943 Reborn\Recomp\game.lock' -ErrorAction SilentlyContinue) -match 'user') { 'user holds the game slot'; exit 1 }
    python -I tools\stress\srvstress.py run --name "$Prefix$($pair[0])$i" --client-build $pair[1] @common 2>&1 | Select-Object -Last 1
  }
}
