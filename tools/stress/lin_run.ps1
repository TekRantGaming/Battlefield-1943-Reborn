# The Linux server under the stress harness, in WSL's Ubuntu-24.04 (Server Optimisations, 14 Dec 2026): the timing lock
# held from Windows around it (the run inside WSL cannot see it), the AppDir of bfos_linux.sh's build.
# Usage: lin_run.ps1 <run name> [-Minutes 30] [extra srvstress arguments...]
param([string]$Name, [int]$Minutes = 30, [Parameter(ValueFromRemainingArguments = $true)] $Rest)
$lock = 'F:\1943 Reborn\Recomp\optim-1214\timing.lock'
if ((Test-Path $lock) -and -not ((Get-Content $lock -Raw) -match 'Server Optimisations') -and
    ((Get-Date) - (Get-Item $lock).LastWriteTime).TotalMinutes -lt 30) { "another session holds the timing lock"; exit 1 }
$mine = -not (Test-Path $lock)
if ($mine) { Set-Content $lock "Server Optimisations (opt-server) $(Get-Date -Format 'yyyy-MM-dd HH:mm'): Linux server run $Name in WSL, $Minutes min" -Encoding utf8 }
try {
  # (an unquoted a,b reaches here as an array: joined back with commas)
  $extra = ($Rest | ForEach-Object { "'$((@($_)) -join ',')'" }) -join ' '
  $cmd = "cd '/mnt/f/1943 Reborn/Recomp/opt-server/wt' && python3 -I tools/stress/srvstress.py run --name $Name --root '/mnt/f/1943 Reborn/Recomp/opt-server/wt' --server-build /srv/jammy/root/bf-linux-opts/AppDir-linux-amd64-release/usr/bin --minutes $Minutes $extra"
  wsl.exe -d Ubuntu-24.04 -u root -e bash -c $cmd 2>&1 | Select-Object -Last 4
} finally {
  if ($mine) { Remove-Item $lock -ErrorAction SilentlyContinue }
}
