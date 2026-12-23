# Checks a release folder before it is published (King Kong's codex\check-package.ps1) and FAILS (exit 1) on any
# problem. Reads only; changes nothing.
#   powershell -File tools\check_package.ps1 -Release runs\release\0.2.0 -Version 0.2.0
# 1. The player zip's tree equals its bf-files.txt exactly (names, sizes, sha256), bf-files.txt itself aside; every
#    path safe; the version is -Version.
# 2. The assets (every file in the folder): only the player zip's name contains "windows-x64.zip" and only the
#    AppImage's "linux-x86_64.AppImage" and the macOS app's "macos-arm64.zip" (an updater takes the name that ends so;
#    old ones took any containing it);
#    SHA256SUMS.txt has a matching line for each of them.
# 3. Required files: the program, its runtime and renderer, the backend setting, the shader list, the fonts and
#    glyphs, bf-retired.txt, recomplauncher.json (RecompLauncher's file: the player zip's only, never a server package's),
#    the shipped pipeline set data/shaders/5841097E.nxr, checked by tools/nxr_lint.py (3b).
# 4. No stale files (*.pdb, *.map, *.old, *.new, the Xenos plugin); bf-retired.txt names no file the release ships.
param([Parameter(Mandatory)][string]$Release, [Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$problems = New-Object System.Collections.Generic.List[string]
function Bad([string]$m) { $problems.Add($m); Write-Host "FAIL: $m" }
$sha = [Security.Cryptography.SHA256]::Create()
function Hex([byte[]]$b) { -join ($b | ForEach-Object { $_.ToString('x2') }) }
function SafePath([string]$p) {
    if (!$p -or $p.Length -gt 1024 -or $p.StartsWith('/') -or $p -match '[\\:\x00-\x1f]') { return $false }
    foreach ($part in $p.Split('/')) { if ($part -eq '' -or $part -eq '.' -or $part -eq '..') { return $false } }
    return $true
}
function ParseList([string]$text, [string]$name) {
    $r = @{ Version = ''; Files = [ordered]@{} }
    $n = 0
    foreach ($line in $text -split "`n") {
        $n++; $line = $line.TrimEnd("`r")
        if ($line -eq '' -or $line.StartsWith('#')) { continue }
        if ($line.StartsWith('version ')) { $r.Version = $line.Substring(8); continue }
        if ($line -notmatch '^([0-9a-f]{64}) (\d+) (.+)$') { Bad "$name line ${n}: broken: $line"; continue }
        if (!(SafePath $Matches[3])) { Bad "$name line ${n}: unsafe path $($Matches[3])" }
        $r.Files[$Matches[3]] = @{ Sha = $Matches[1]; Size = [int64]$Matches[2] }
    }
    return $r
}

$Release = (Resolve-Path $Release).Path
$zips = @(Get-ChildItem $Release -File -Filter '*-windows-x64.zip')
if ($zips.Count -ne 1) { Bad "expected one player zip (*-windows-x64.zip) in $Release, found $($zips.Count)" }
$zipItem = $zips | Select-Object -First 1
$tree = [ordered]@{}
$listText = $null; $retiredText = $null; $nxrBytes = $null
if ($zipItem) {
    $z = [IO.Compression.ZipFile]::OpenRead($zipItem.FullName)
    try {
        foreach ($e in $z.Entries) {
            $p = $e.FullName -replace '\\', '/'
            if ($p.EndsWith('/')) { continue }
            $i = $p.IndexOf('/')
            if ($i -lt 0) { Bad "entry outside the zip's folder: $p"; continue }
            $rel = $p.Substring($i + 1)
            $s = $e.Open(); $m = New-Object IO.MemoryStream; $s.CopyTo($m); $s.Close(); $m.Position = 0
            $tree[$rel] = @{ Sha = (Hex $sha.ComputeHash($m)); Size = $e.Length }
            if ($rel -eq 'bf-files.txt') { $listText = [Text.Encoding]::UTF8.GetString($m.ToArray()) }
            if ($rel -eq 'bf-retired.txt') { $retiredText = [Text.Encoding]::UTF8.GetString($m.ToArray()) }
            if ($rel -eq 'data/shaders/5841097E.nxr') { $nxrBytes = $m.ToArray() }
        }
    } finally { $z.Dispose() }
}

# 1. tree == bf-files.txt
if ($null -eq $listText) { Bad 'bf-files.txt missing beside bf1943.exe in the zip' } else {
    $list = ParseList $listText 'bf-files.txt'
    if ($list.Version -ne $Version) { Bad "bf-files.txt version '$($list.Version)', expected '$Version'" }
    foreach ($p in $tree.Keys) {
        if ($p -eq 'bf-files.txt') { continue }
        if (!$list.Files.Contains($p)) { Bad "in the zip but not in bf-files.txt: $p"; continue }
        $want = $list.Files[$p]
        if ($want.Size -ne $tree[$p].Size -or $want.Sha -ne $tree[$p].Sha) { Bad "size or sha256 differs from bf-files.txt: $p" }
    }
    foreach ($p in $list.Files.Keys) { if (!$tree.Contains($p)) { Bad "in bf-files.txt but not in the zip: $p" } }
    if ($list.Files.Contains('bf-files.txt')) { Bad 'bf-files.txt lists itself' }
    "bf-files.txt: $($list.Files.Count) files, version $($list.Version); zip: $($tree.Count) files"
}

# 2. assets
$assets = Get-ChildItem $Release -File
$appimages = @($assets | Where-Object { $_.Name -like '*linux-x86_64.AppImage*' })
$macs = @($assets | Where-Object { $_.Name -like '*macos-arm64.zip*' })
foreach ($a in $assets) {
    if ($a.Name -like '*windows-x64.zip*' -and $zipItem -and $a.Name -ne $zipItem.Name) { Bad "asset name contains windows-x64.zip: $($a.Name)" }
    if ($a.Name -like '*linux-x86_64.AppImage*' -and -not $a.Name.EndsWith('linux-x86_64.AppImage')) { Bad "asset name contains linux-x86_64.AppImage: $($a.Name)" }
    if ($a.Name -like '*macos-arm64.zip*' -and -not $a.Name.EndsWith('macos-arm64.zip')) { Bad "asset name contains macos-arm64.zip: $($a.Name)" }
}
if ($appimages.Count -gt 1) { Bad "more than one AppImage: $(($appimages | ForEach-Object Name) -join ', ')" }
# The AppImage's name is the same in every release (no version: a Steam shortcut keeps starting the file of that name).
foreach ($a in $appimages) { if ($a.Name -ne 'BF1943-Reborn-linux-x86_64.AppImage') { Bad "the AppImage must be named BF1943-Reborn-linux-x86_64.AppImage, not $($a.Name)" } }
if ($macs.Count -gt 1) { Bad "more than one macOS app: $(($macs | ForEach-Object Name) -join ', ')" }
foreach ($a in $macs) { if ($a.Name -ne 'BF1943-Reborn-macos-arm64.zip') { Bad "the macOS app must be named BF1943-Reborn-macos-arm64.zip, not $($a.Name)" } }
$sums = Join-Path $Release 'SHA256SUMS.txt'
if (!(Test-Path $sums)) { Bad 'SHA256SUMS.txt missing' } else {
    $sumLines = Get-Content $sums
    foreach ($a in @($zipItem) + $appimages + $macs) {
        if (!$a) { continue }
        $h = (Get-FileHash $a.FullName -Algorithm SHA256).Hash.ToLower()
        $line = $sumLines | Where-Object { $_ -match "^([0-9a-f]{64})\s+\*?$([regex]::Escape($a.Name))$" } | Select-Object -First 1
        if (!$line) { Bad "SHA256SUMS.txt has no line for $($a.Name)" } elseif ($line.Substring(0, 64) -ne $h) { Bad "SHA256SUMS.txt does not match $($a.Name)" }
    }
}
foreach ($a in $appimages) {
    $b = [IO.File]::ReadAllBytes($a.FullName)
    if ($b.Length -lt 1MB -or $b[0] -ne 0x7f -or $b[1] -ne 0x45 -or $b[2] -ne 0x4c -or $b[3] -ne 0x46) { Bad "$($a.Name) is not a program (ELF)" }
}
foreach ($a in $macs) {
    $b = [IO.File]::ReadAllBytes($a.FullName)
    if ($b.Length -lt 1MB -or $b[0] -ne 0x50 -or $b[1] -ne 0x4b -or $b[2] -ne 3 -or $b[3] -ne 4) { Bad "$($a.Name) is not a zip" }
}
"assets: $(($assets | ForEach-Object Name) -join ', ')"

# 2b. The community server package: the manager, its page, its own Python and the package's version (a running
# manager updates itself from this zip and checks it against SHA256SUMS.txt); the Linux server files summed too.
$serverZip = @($assets | Where-Object { $_.Name -match '^BF1943-Reborn-Server-.*-windows\.zip$' }) | Select-Object -First 1
if (!$serverZip) { Bad 'no community server package (BF1943-Reborn-Server-<version>-windows.zip)' } else {
    $sz = [IO.Compression.ZipFile]::OpenRead($serverZip.FullName)
    try {
        $names = @($sz.Entries | ForEach-Object { ($_.FullName -replace '\\', '/') -replace '^[^/]+/', '' })
        foreach ($r in 'server/manager.py', 'server/manager_ui/index.html', 'server/gmhost.py', 'server/plasma.py', 'server/ed25519.py', 'server/stats.py', 'server/player_stats.py', 'server/careers.py', 'server/career_desk.py', 'server/career_backup.py', 'server/career_keys.py', 'server/text_filter.py', 'python/python.exe',
                       'python/pythonw.exe', 'bin/bf1943.exe', 'version.txt', 'server.default.json', 'BF1943 Server.bat') {
            if ($names -notcontains $r) { Bad "the server package lacks $r" }
        }
        # SDK v0.11: the runtime's modules beside the exe (the server loads the same ones; rexkernel.dll, rexkernelrd.dll...).
        foreach ($m in 'rexkernel', 'rexapp', 'rexgpu-xenos-bfnative', 'SDL3') {
            if (-not ($names | Where-Object { $_ -match "^bin/$([regex]::Escape($m))(rd|d)?\.dll$" })) { Bad "the server package lacks bin/$m.dll" }
        }
        foreach ($n in $names) { if ($n -match '(^|/)(official\.key|server\.json|recomplauncher\.json)$' -or $n -like 'game/*' -or $n -like 'logs/*') { Bad "the server package must not hold $n" } }
        $ve = $sz.Entries | Where-Object { ($_.FullName -replace '\\', '/') -match '^[^/]+/version\.txt$' } | Select-Object -First 1
        if ($ve) { $rd = New-Object IO.StreamReader($ve.Open()); $sv = $rd.ReadToEnd().Trim(); $rd.Close(); if ($sv -ne $Version) { Bad "the server package says version '$sv', expected '$Version'" } }
    } finally { $sz.Dispose() }
}
if (Test-Path $sums) {
    foreach ($a in @($assets | Where-Object { $_.Name -match '\.(flatpak|tar\.gz)$' -or $_.Name -match '^BF1943-Reborn-Server-.*\.(zip|AppImage)$' })) {
        $h = (Get-FileHash $a.FullName -Algorithm SHA256).Hash.ToLower()
        $line = (Get-Content $sums) | Where-Object { $_ -match "^([0-9a-f]{64})\s+\*?$([regex]::Escape($a.Name))$" } | Select-Object -First 1
        if (!$line) { Bad "SHA256SUMS.txt has no line for $($a.Name)" } elseif ($line.Substring(0, 64) -ne $h) { Bad "SHA256SUMS.txt does not match $($a.Name)" }
    }
}

# 3. required
foreach ($r in 'bf1943.exe', 'bf1943.toml', 'data/shaders/bf1943-shaders.list', 'data/shaders/5841097E.nxr',
               'data/startup/trg_studios.png', 'data/achievements/101.png', 'data/achievements/102.png',
               'data/achievements/103.png', 'data/modes/all.jpg', 'data/modes/classic.jpg', 'data/modes/night_ops.jpg',
               'data/modes/daybreak.jpg', 'data/modes/reborn_night.jpg', 'data/modes/christmas_event.jpg',
               'bf-retired.txt', 'README.txt', 'WebView2Loader.dll',
               'msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll', 'vcruntime140_1.dll', 'recomplauncher.json',
               'licences/NVIDIA DLSS.txt', 'licences/AMD FSR SDK.txt', 'licences/Intel XeSS.txt') {
    if (!$tree.Contains($r)) { Bad "required file missing: $r" }
}
# The temporal upscalers' vendor runtimes (NativeXRenderer D801 to D810): in the package exactly when the game offers
# them (bf/src/game_menu.cpp kTemporalUpscalers; false since 18 Dec 2026 for 0.4.8.12, the work kept for a later hotfix).
$temporalLine = Select-String -Path (Join-Path (Split-Path -Parent $PSScriptRoot) "bf\src\game_menu.cpp") `
    -Pattern '^inline constexpr bool kTemporalUpscalers = (true|false);' | Select-Object -First 1
if (-not $temporalLine) { Bad "no kTemporalUpscalers line in bf\src\game_menu.cpp" }
$temporalUpscalers = $temporalLine -and $temporalLine.Matches[0].Groups[1].Value -eq 'true'
foreach ($r in 'nvngx_dlss.dll', 'amd_fidelityfx_loader_vk.dll', 'amd_fidelityfx_upscaler_vk.dll', 'libxess.dll') {
    if ($temporalUpscalers -and !$tree.Contains($r)) { Bad "required file missing: $r (the temporal upscalers are offered)" }
    if (!$temporalUpscalers -and $tree.Contains($r)) { Bad "$r is in the package, but the temporal upscalers are not offered (kTemporalUpscalers false)" }
}
# SDK v0.11 (the port): the runtime is one DLL per module and SDL 3's own (with "rd" in a RelWithDebInfo build).
foreach ($m in 'rexkernel', 'rexapp', 'rexxam', 'rexgpu-xenos-bfnative', 'SDL3') {
    if (-not ($tree.Keys | Where-Object { $_ -match "^$([regex]::Escape($m))(rd|d)?\.dll$" })) { Bad "required file missing: $m.dll" }
}
foreach ($prefix in 'fonts/', 'glyphs/', 'licences/') {
    if (!($tree.Keys | Where-Object { $_.StartsWith($prefix) })) { Bad "no files under $prefix" }
}
# WeatherSphere's NOTICE and LICENSE (D524: the NOTICE goes, unchanged, with every copy).
foreach ($r in 'licences/WeatherSphere NOTICE.txt', 'licences/WeatherSphere.txt') {
    if (!$tree.Contains($r)) { Bad "required file missing: $r" }
}

# 3b. The shipped pipeline set (rendering plan stage 0 step 7, 5 Dec 2026): it parses, no retired formats, no records
# that the game would prepare twice, every pipeline's vertex shader translated, at least 2000 pipelines; counts by
# MSAA setting printed. 0.4.8.6 to 0.4.8.9 shipped a set no draw used (the vertex clip bit, D265).
if ($nxrBytes) {
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("bf-nxr-" + [Guid]::NewGuid().ToString('n') + '.nxr')
    [IO.File]::WriteAllBytes($tmp, $nxrBytes)
    try {
        $out = & python -I (Join-Path $PSScriptRoot 'nxr_lint.py') $tmp 2>&1
        $code = $LASTEXITCODE
        $out | ForEach-Object { "nxr: $_" }
        if ($code -ne 0) { Bad 'the shipped pipeline set data/shaders/5841097E.nxr fails tools/nxr_lint.py' }
    } finally { Remove-Item $tmp -ErrorAction SilentlyContinue }
}

# 4. stale
foreach ($p in $tree.Keys) {
    $l = $p.ToLowerInvariant()
    # v0.10's runtime and plugins (gone with SDK v0.11), and the Tracy profiler's client (never in a player's build).
    if ($l -in 'rexgpu-xenos.dll', 'rexruntime.dll', 'rexgpu-bfnative.dll' -or $l -like 'tracyclient*.dll' -or $l -match '\.(map|pdb|old|new)$') { Bad "stale file in the zip: $p" }
}
if ($null -ne $retiredText) {
    $ret = ParseList $retiredText 'bf-retired.txt'
    foreach ($p in $ret.Files.Keys) { if ($tree.Keys | Where-Object { $_ -ieq $p }) { Bad "bf-retired.txt names a file the release ships: $p" } }
    "bf-retired.txt: $($ret.Files.Count) paths"
}

if ($problems.Count) { Write-Host "PACKAGE CHECK FAILED: $($problems.Count) problems"; exit 1 }
'PACKAGE CHECK PASSED'
