# Before/after profile of the server's tick (Server Optimisations, 14 Dec 2026): two dev builds, the same load (62 bots
# playing alone on Guadalcanal), BF_DEV_PROFILE sampling 2 minutes from 5 minutes in. Usage: prof_ab.ps1 <before dir> <after dir> <prefix>
param([string]$Before, [string]$After, [string]$Prefix = 'pr')
$env:PATH = "$env:LOCALAPPDATA\Programs\Python\Python312;" + $env:PATH
$root = 'F:\1943 Reborn\Recomp\opt-server\wt'
Set-Location $root
$common = @('--root', $root, '--bots', '62', '--minutes', '8', '--events', 'christmas', '--rotation', 'guadalcanal',
            '--env', 'BF_DEV_PROFILE=300,120', '--server-arg=--bf_bots_start_grace=0', '--server-arg=--bf_bots_play_alone=true')
foreach ($pair in @(@('Before', $Before), @('After', $After))) {
  if ((Get-Content 'F:\1943 Reborn\Recomp\game.lock' -ErrorAction SilentlyContinue) -match 'user') { 'user holds the game slot'; exit 1 }
  python -I tools\stress\srvstress.py run --name "$Prefix$($pair[0])" --server-build $pair[1] @common 2>&1 | Select-Object -Last 2
}
