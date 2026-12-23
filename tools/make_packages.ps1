# The release downloads (Battlefield 1943 Reborn, github.com/TekRantGaming/Battlefield-1943-Reborn, public):
#   runs\release\<version>\BF1943-Reborn-<version>-windows-x64.zip     the game for players
#   runs\release\<version>\BF1943-Reborn-Server-<version>-windows.zip  the community server package (any number of servers)
#   runs\release\<version>\BF1943-Reborn-linux-x86_64.AppImage  with -AppImage: the Linux game (tools\linux), its name the
#   same in every release (King Kong's rule since its v2.0.0): a new download keeps the name of the one a Steam shortcut
#   starts, and the updater writes each version over the file a player has, whatever its name
#   runs\release\<version>\BF1943-Reborn-macos-arm64.zip  with -MacApp: the macOS game (made on a Mac,
#   tools/macos/build_app.sh), its name the same in every release as the AppImage's
#   runs\release\<version>\BF1943-Reborn-OfficialServers-<version>-windows.zip  with -Official: TekRantGaming's private package
#   (the main backend and the official servers; never published, never in the release's sums)
#   with -LinuxFiles: the other Linux downloads this version built (WSL, tools\linux\build_flatpak.sh and
#   build_server.sh): the game's Flatpak, the server's Flatpak, AppImage and plain archive. They are copied in and
#   summed; a running server manager updates itself from the server's zip (Windows) or plain archive (Linux).
#   The server's Docker image, BF1943-Reborn-Server-<version>-docker.tar.gz (tools/docker/build_image.sh on that plain
#   archive, docs/DOCKER.md), comes the same way: every release with a Linux server archive has it (since 0.4.8.12).
# from the release build (bf\out\build\bf-relwithdebinfo), with the licences of everything in them. No game file goes
# in: players and hosts bring their own copy, installed once by the first start's setup (or the server's window). Nothing is uploaded: the release itself is made by hand on GitHub (reborn\docs\RELEASES.md).
# Usage: powershell -File tools\make_packages.ps1 -Version 0.1.0 -OnlineHost <address> (the main backend: the official one, or 127.0.0.1 for local tests)
param([Parameter(Mandatory = $true)][string]$Version, [string]$Preset = "bf-relwithdebinfo",
      [Parameter(Mandatory = $true)][string]$OnlineHost,  # the main backend (the official servers' address or name; no default: 0.1.5 and 0.1.6 went out pointing at 127.0.0.1)
      [switch]$Official,  # also the private official server package (TekRantGaming only; never uploaded)
      [switch]$OldBotData,  # a release with a shared bot data set over 2 days old (it stops without this: fetch the newest)
      [string]$AppImage = "",  # the Linux AppImage this version built (WSL, tools\linux\build_appimage.sh): a release file
      [string]$MacApp = "",  # the macOS app's zip this version built (on a Mac, tools/macos/build_app.sh): a release file
      [string[]]$LinuxFiles = @(),  # the other Linux downloads (*.flatpak, the server's *.AppImage, *-linux.tar.gz and *-docker.tar.gz)
      [switch]$NoDocker,  # a Linux server archive without its Docker image: only when TekRantGaming says this release goes without one
      # The Python the server package carries is made from this one (python.org's Windows build).
      [string]$Python = $(if ($env:BF_PYTHON) { $env:BF_PYTHON } else { "python" }))  # Python 3.12
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "bf\out\build\$Preset"
$nxr = Join-Path $root "bf\third_party\native-x-renderer"
$sdk = Join-Path $root "sdk\src-bf"
$out = Join-Path $root "runs\release\$Version"
if (Test-Path $out) { throw "release folder exists: $out" }
# The program's own version (CMake's BF_VERSION, what BfVersion() says) must be the release's exactly: the updater
# compares the release tag with it (a tag 0.2.1-preview is older than a program 0.2.1) and the first start check
# skips a bf-files.txt of another version. 0.1.x shipped 0.1.33 inside 0.1.33-preview.
$built = (Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern '^BF_VERSION:STRING=(.*)$').Matches.Groups[1].Value
if ($built -ne $Version) { throw "the build is version '$built', not ${Version}: build it with that version first (cmake -DBF_VERSION=$Version)" }
# Night Ops (bf/src/night_ops.h): in releases since 0.4.8 (TekRantGaming, 27 Nov 2026), so every build for players must
# have it, or a Night Ops or Daybreak server's maps are drawn by day in that player's game (until then only a test
# build, a version with -test, could have it).
$nightOps = (Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern '^BF_NIGHT_OPS:BOOL=(ON|TRUE|1)$' -Quiet)
if (-not $nightOps) { throw "the build has no Night Ops (BF_NIGHT_OPS OFF): players' games would draw Night Ops and Daybreak servers by day; build it with -DBF_NIGHT_OPS=ON" }
# The picture in picture sniper scope (bf/src/scope_pip.h): taken out of 0.4.1 at TekRantGaming's word (13 Nov 2026);
# only a test build may have it.
$scopePip = (Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern '^BF_SCOPE_PIP:BOOL=(ON|TRUE|1)$' -Quiet)
if ($scopePip -and $Version -notmatch '-test') { throw "the build has the picture in picture scope (BF_SCOPE_PIP ON): not for a release; build it with -DBF_SCOPE_PIP=OFF" }
# The server's Docker image goes with its Linux archive (TekRantGaming, 19 Dec 2026: every release from 0.4.8.12 on has a
# Docker package): this version's, made from that archive by tools/docker/build_image.sh, which tested it.
$linuxNames = @($LinuxFiles | ForEach-Object { Split-Path -Leaf $_ })
if (($linuxNames -contains "BF1943-Reborn-Server-$Version-linux.tar.gz") -and -not $NoDocker -and
    -not ($linuxNames -contains "BF1943-Reborn-Server-$Version-docker.tar.gz")) {
    throw ("no Docker image for the Linux server: make BF1943-Reborn-Server-$Version-docker.tar.gz with " +
           "tools/docker/build_image.sh (WSL, docs/DOCKER.md) and add it to -LinuxFiles (-NoDocker only on TekRantGaming's word)")
}
foreach ($n in $linuxNames) {
    if ($n -match '^BF1943-Reborn-Server-(.+)-docker\.tar\.gz$' -and $Matches[1] -ne $Version) { throw "the Docker image $n is not version $Version" }
}
New-Item -ItemType Directory -Force $out | Out-Null

# Only our binaries: the game exe, its runtime and renderer, and the vendor libraries it loads: NVIDIA's DLSS, AMD's FSR
# SDK 2.4.0 loader and upscaler, Intel's XeSS (0.4.1, pull request 16: NativeXRenderer D167). Not the Xenos plugin
# (development only), nor AMD's FidelityFX SDK 1.1.4 library (frame generation's, not offered since 9 Nov 2026 and no
# longer fetched). The player download also gets data\shaders, our shader list (New-Bin -Shaders).
# 0.4.7 left the temporal upscalers' libraries out (none was offered then). They are offered again (NativeXRenderer
# D801 to D810: DLSS, FSR 3 and XeSS, chosen in Settings, Native the default), so they ship again: NVIDIA's DLSS runtime
# (NVIDIA's DLSS SDK, D805), AMD's FSR SDK 2.4.0 loader and upscaler (signed by AMD), Intel's XeSS. Their licences are
# in the licences folder. The updater keeps them: bf-retired.txt lists only files a package no longer ships.
$vendorFiles = @("nvngx_dlss.dll", "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll", "libxess.dll")
# 18 Dec 2026 (0.4.8.12, TekRantGaming: the temporal upscalers taken out again until the next hotfix, the work kept): the
# game's own switch decides (bf/src/game_menu.cpp kTemporalUpscalers); off, no vendor library ships, as in 0.4.7 to
# 0.4.8.11 (the code that would load them never runs).
$temporalLine = Select-String -Path (Join-Path $root "bf\src\game_menu.cpp") -Pattern '^inline constexpr bool kTemporalUpscalers = (true|false);' |
    Select-Object -First 1
if (-not $temporalLine) { throw "no 'inline constexpr bool kTemporalUpscalers = true|false;' line in bf\src\game_menu.cpp" }
$temporalUpscalers = $temporalLine.Matches[0].Groups[1].Value -eq 'true'
if (-not $temporalUpscalers) { $vendorFiles = @() }
Write-Host "temporal upscalers: $(if ($temporalUpscalers) { 'offered: their vendor libraries ship' } else { 'not offered (kTemporalUpscalers false): no vendor libraries' })"
# SDK v0.11+ (the port, 27 Nov 2026): the runtime is one DLL per module (rexkernel, rexxam, rexapp, rexgpu-xenos-bfnative
# and the others: about twenty, "rd" after the name in the RelWithDebInfo build), and SDL 3 is a DLL of its own. The game
# loads some of them only by name, from its settings (the audio, GPU, input and window drivers), so every module the
# build made goes in. v0.10's rexruntime.dll and rexgpu-bfnative.dll are gone: the updater removes them from players'
# folders through bf-retired.txt (made from the earlier release zips, below). The Tracy profiler's client (on in the
# SDK's own builds; it listens on the network) must not be in a player's build: build with -DREXGLUE_ENABLE_TRACY=OFF.
if (Get-ChildItem $build -Filter "TracyClient*.dll" -ErrorAction SilentlyContinue) {
    throw "the build has Tracy (TracyClient*.dll): not for players; build it with -DREXGLUE_ENABLE_TRACY=OFF"
}
$runtimeFiles = @(Get-ChildItem $build -File | Where-Object { $_.Name -match '^(rex[a-z0-9-]*|SDL3[a-z]*)\.dll$' } |
    ForEach-Object { $_.Name } | Sort-Object)
foreach ($need in @('rexkernel', 'rexapp', 'rexgpu-xenos-bfnative', 'SDL3')) {
    if (-not ($runtimeFiles | Where-Object { $_ -match "^$([regex]::Escape($need))(rd|d)?\.dll$" })) {
        throw "no $need DLL in the build ($build): is it an SDK v0.11 build of the game?"
    }
}
$binFiles = @("bf1943.exe") + $runtimeFiles  # and $vendorFiles in the player download
"runtime: $($runtimeFiles.Count) DLLs ($($runtimeFiles -join ', '))"
# The Visual C++ runtime the three need (15 Nov 2026), from the build machine's Visual Studio redistributable folder,
# beside them ("app-local", as Microsoft allows for these files): without it a PC that never installed the Visual C++
# Redistributable could not start the game ("MSVCP140.dll was not found"), and one with an older runtime than our
# toolset's (14.40 or newer) crashes on a std::mutex (Visual Studio 17.10's changed constructor). The game's folder
# comes first in Windows' search, so these are the ones used.
$crtFiles = @("msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")
# (Visual Studio 2022 is 64-bit and installs under Program Files by default; older layouts used Program Files (x86).)
$crtDir = Get-ChildItem "$env:ProgramFiles\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT",
                        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName "msvcp140.dll") } | Sort-Object { [version]($_.Parent.Parent.Name) } | Select-Object -Last 1
if (-not $crtDir) { throw "no Visual C++ redistributable folder (VC\Redist\MSVC\<version>\x64\Microsoft.VC143.CRT) on this machine" }
"Visual C++ runtime from $($crtDir.FullName)"

function Copy-Licences([string]$dest) {
    $l = Join-Path $dest "licences"
    New-Item -ItemType Directory -Force $l | Out-Null
    # The port's own licence (25 Nov 2026): GPL 3 only, its section 7 permission, and the MIT notice for the code before.
    Copy-Item (Join-Path $root "LICENSE") (Join-Path $l "Battlefield 1943 Reborn (GNU GPL 3).txt")
    Copy-Item (Join-Path $root "LICENSE-EXCEPTION.md") (Join-Path $l "Battlefield 1943 Reborn (licence and additional permission).md")
    Copy-Item (Join-Path $root "LICENSE-MIT-EARLIER.md") (Join-Path $l "Battlefield 1943 Reborn (MIT, before 25 Nov 2026).md")
    Copy-Item (Join-Path $nxr "LICENSE") (Join-Path $l "NativeXRenderer.txt")
    Copy-Item (Join-Path $nxr "THIRD_PARTY_NOTICES.md") (Join-Path $l "NativeXRenderer third party notices.md")
    # WeatherSphere (bf\third_party\weathersphere; D509, D524): MIT or Apache 2.0, at the user's option;
    # its NOTICE goes with every copy.
    $ws = Join-Path $root "bf\third_party\weathersphere"
    Copy-Item (Join-Path $ws "NOTICE") (Join-Path $l "WeatherSphere NOTICE.txt")
    Copy-Item (Join-Path $ws "LICENSE") (Join-Path $l "WeatherSphere.txt")
    Copy-Item (Join-Path $ws "LICENSE-MIT") (Join-Path $l "WeatherSphere (MIT).txt")
    Copy-Item (Join-Path $ws "LICENSE-APACHE") (Join-Path $l "WeatherSphere (Apache 2.0).txt")
    Copy-Item (Join-Path $nxr "LICENSE-WeatherSphere.md") (Join-Path $l "WeatherSphere in NativeXRenderer.md")
    foreach ($p in @(@("diligent-core\License.txt", "DiligentCore.txt"), @("diligent-core\ThirdParty\SPIRV-Cross\LICENSE", "SPIRV-Cross.txt"),
                     @("diligent-core\ThirdParty\volk\LICENSE.md", "volk.txt"), @("fsr1\LICENSE.txt", "AMD FSR 1.txt"),
                     @("cas\LICENSE.txt", "AMD CAS.txt"), @("ffx_api\LICENSE.txt", "AMD FidelityFX SDK.txt"),
                     @("ffx_api2\LICENSE.txt", "AMD FSR SDK.txt"), @("fidelityfx-fsr3-vk\LICENSE.txt", "AMD FSR 3.1 for Linux (FidelityFX SDK 1.1.4).txt"),
                     @("xess\LICENSE.txt", "Intel XeSS.txt"),
                     @("nis\LICENSE.txt", "NVIDIA Image Scaling.txt"), @("smaa\LICENSE.txt", "SMAA.txt"),
                     @("king-kong-recompiled\LICENSE", "King Kong Recompiled.txt"))) {
        Copy-Item (Join-Path $nxr "thirdparty\$($p[0])") (Join-Path $l $p[1])
    }
    # NVIDIA's own DLSS SDK (NativeXRenderer D805, cmake/nvidia_dlss.cmake): its licence beside the runtime.
    $dlss = Get-ChildItem (Join-Path $build "_deps") -Directory -Filter "nvidia-dlss-*" -ErrorAction SilentlyContinue |
        Sort-Object Name | Select-Object -Last 1 | ForEach-Object { Join-Path $_.FullName "LICENSE.txt" }
    if ($dlss -and (Test-Path $dlss)) { Copy-Item $dlss (Join-Path $l "NVIDIA DLSS.txt") } else { throw "the DLSS licence is missing: $dlss" }
    # XeGTAO's notice is in the shader port's header.
    (Get-Content (Join-Path $nxr "src\gtao_shaders.h") -TotalCount 30 | Where-Object { $_ -like "//*" }) -replace '^// ?', '' |
        Set-Content (Join-Path $l "XeGTAO.txt") -Encoding utf8
    Copy-Item (Join-Path $root "bf\fonts\OFL.txt") (Join-Path $l "Oswald font.txt")
    # Noto Sans JP, our menus' Japanese (SIL OFL 1.1, Google's noto-cjk; bf/src/lang.h, 1 Dec 2026).
    Copy-Item (Join-Path $root "bf\fonts\NotoSansJP-OFL.txt") (Join-Path $l "Noto Sans JP font.txt")
    # The menu music's EA block layout follows vgmstream (bf\src\game_music.cpp; ISC licence).
    Copy-Item (Join-Path $root "bf\licences\vgmstream.txt") (Join-Path $l "vgmstream.txt")
    # Recast & Detour (recastnavigation 1.6.0, zlib licence): the bots' navigation mesh (bf\src\bot_nav.cpp, bots2-0486).
    Copy-Item (Join-Path $root "bf\third_party\recastnavigation\License.txt") (Join-Path $l "Recast and Detour.txt")
    Copy-Item (Join-Path $root "bf\glyphs\LICENSE.txt") (Join-Path $l "Button prompts.txt")
    Copy-Item (Join-Path $root "bf\third_party\webview2\LICENSE.txt") (Join-Path $l "Microsoft WebView2.txt")
    # Intel's CMAA2 (Apache License 2.0, Copyright (c) 2018 Intel Corporation), ported into the renderer's shaders (pull
    # request 16, src/cmaa_shaders.h): the licence's text, from the Vulkan headers' copy.
    Copy-Item (Join-Path $sdk "thirdparty\vulkan-headers\LICENSES\Apache-2.0.txt") (Join-Path $l "CMAA2 (Apache License 2.0).txt")
    Copy-Item (Join-Path $sdk "LICENSE") (Join-Path $l "ReXGlue SDK.txt")
    # Everything the SDK builds into its runtime: each third party folder's licence.
    $sdkl = Join-Path $l "ReXGlue SDK third party"
    New-Item -ItemType Directory -Force $sdkl | Out-Null
    Get-ChildItem (Join-Path $sdk "thirdparty") -Directory | ForEach-Object {
        $f = Get-ChildItem $_.FullName -File | Where-Object { $_.Name -match '^(LICEN[CS]E|COPYING|NOTICE)' } | Select-Object -First 1
        if ($f) { Copy-Item $f.FullName (Join-Path $sdkl "$($_.Name).txt") }
    }
    # FFmpeg is built with its decoders only, no GPL parts (LGPL 2.1); libmspack (the executable's LZX) is LGPL 2.1.
    Copy-Item (Join-Path $sdk "thirdparty\FFmpeg\COPYING.LGPLv2.1") (Join-Path $sdkl "FFmpeg.txt") -Force
    Copy-Item (Join-Path $sdk "thirdparty\libmspack\libmspack\COPYING.LIB") (Join-Path $sdkl "libmspack.txt")
}

function New-Bin([string]$dest, [switch]$Shaders, [switch]$Flat) {
    # The player's download keeps bf1943.exe at its top, started by itself (TekRantGaming, 7 Nov 2026: an exe, never a .bat or
    # a script; King Kong's layout). The server package keeps bin\ (its scripts start bf1943.exe from there).
    $bin = if ($Flat) { $dest } else { Join-Path $dest "bin" }
    New-Item -ItemType Directory -Force $bin | Out-Null
    foreach ($f in $binFiles) { Copy-Item (Join-Path $build $f) $bin }
    foreach ($f in $crtFiles) { Copy-Item (Join-Path $crtDir.FullName $f) $bin }
    Copy-Item (Join-Path $build "fonts") (Join-Path $bin "fonts") -Recurse  # our menus' font (Oswald, OFL)
    # The shared bot data (bf\data\bots, filled by server\botdata.py install at each release): the official servers'
    # merged learning, that every server's and every offline match's bots start from (bf\src\bots.cpp SharedPick).
    # Both packages. No players in it: counts per 2 m cell of each map.
    $botData = Join-Path $build "data\bots"
    if (Test-Path (Join-Path $botData "version.txt")) {
        $to = Join-Path $bin "data\bots"
        New-Item -ItemType Directory -Force $to | Out-Null
        Get-ChildItem $botData -File | Where-Object { $_.Extension -in ".txt", ".grid", ".json", ".sig" } |
            Copy-Item -Destination $to
        # The levels' navigation meshes (data\bots\navmesh\<map>.nav, bots2-0486: made on a developer's machine with
        # BF_BOT_NAVBUILD, unsigned, beside the signed set; a server without one routes over the grid).
        if (Test-Path (Join-Path $botData "navmesh")) {
            New-Item -ItemType Directory -Force (Join-Path $to "navmesh") | Out-Null
            Get-ChildItem (Join-Path $botData "navmesh") -File -Filter *.nav | Copy-Item -Destination (Join-Path $to "navmesh")
        }
    } else {
        Write-Warning "no shared bot data in the build ($botData): the package carries none (server\botdata.py install)"
    }
    # The set must be the official servers' newest at a release (TekRantGaming, 18 Dec 2026: "when we release 0.4.8.12,
    # all of the new data is included in that build, and also for our community servers"; 0.4.8.8 to 0.4.8.11 shipped
    # the set of 27 Nov because the release step was missed). The build's copy must be the repository's (a stale build
    # folder), and a release (a version without "-") stops when the set is over 2 days old: fetch the newest from the
    # official machine and install it (docs/BOTS-AND-CUSTOM-MATCH.md, "A release"), or -OldBotData to ship it anyway.
    $repoBots = Join-Path $root "bf\data\bots\version.txt"
    $buildBots = Join-Path $botData "version.txt"
    if ((Test-Path $repoBots) -and (Test-Path $buildBots) -and
        ((Get-Content $repoBots -Raw).Trim() -ne (Get-Content $buildBots -Raw).Trim())) {
        throw "the build's bot data ($buildBots) is not the repository's (bf\data\bots): build again first"
    }
    if (Test-Path $buildBots) {
        $botText = Get-Content $buildBots -Raw
        if ($botText -match 'built (\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) UTC') {
            $built = [datetime]::ParseExact($Matches[1], 'yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture,
                [Globalization.DateTimeStyles]::AssumeUniversal -bor [Globalization.DateTimeStyles]::AdjustToUniversal)
            $age = ([datetime]::UtcNow - $built).TotalDays
            $line = "shared bot data: set built {0} UTC, {1:N1} days old" -f $Matches[1], $age
            if ($age -gt 2 -and $Version -notmatch '-') {
                if (-not $OldBotData) {
                    throw "$line. A release carries the official servers' newest set: install it (server\botdata.py install, docs/BOTS-AND-CUSTOM-MATCH.md 'A release') and build again, or pass -OldBotData"
                }
                Write-Warning "$line (-OldBotData: shipped anyway)"
            } elseif ($age -gt 2) {
                Write-Warning "$line (a test build: fine; a release would stop here)"
            } else {
                Write-Host $line
            }
        }
    }
    # The custom maps the team made with the map editor (maps/*.bfmap, tools/add_map.py): our own placements only, each
    # built by the player's game from its own game files. Beside the game, and in the server package's bin.
    $maps = @(Get-ChildItem (Join-Path $root "maps") -Filter *.bfmap -File -ErrorAction SilentlyContinue)
    if ($maps.Count) { New-Item -ItemType Directory -Force (Join-Path $bin "maps") | Out-Null; $maps | Copy-Item -Destination (Join-Path $bin "maps") }
    # Our shader list (data\shaders: where each shader is in the player's game files, and the pipelines' render
    # state; no shader code), read at the first start (bf\src\shader_prep.cpp). Missing from every package up to
    # 0.1.5, so players' first sessions built all pipelines during play. Not for a server (it draws nothing).
    if ($Shaders) {
        # The temporal upscalers' vendor runtimes: the player's only (a server draws nothing).
        foreach ($f in $vendorFiles) { Copy-Item (Join-Path $build $f) $bin }
        # The launcher's button glyphs (Kenney's CC0 Input Prompts, glyphs\LICENSE.txt): the player's only.
        Copy-Item (Join-Path $build "glyphs") (Join-Path $bin "glyphs") -Recurse
        # The weather's sounds (bf\src\weather_audio.cpp, D512: the measured CC0 set's Ogg Vorbis recordings in their
        # folders, and their NOTICE.md): the player's only. A build without them plays no weather sounds.
        $weather = Join-Path $build "data\sounds\weather"
        if (Test-Path $weather) {
            $to = Join-Path $bin "data\sounds\weather"
            New-Item -ItemType Directory -Force $to | Out-Null
            foreach ($sub in 'rain', 'wind', 'distant_thunder', 'close_thunder') {
                New-Item -ItemType Directory -Force (Join-Path $to $sub) | Out-Null
                Get-ChildItem (Join-Path $weather $sub) -File -Filter *.ogg | ForEach-Object { Copy-Item $_.FullName (Join-Path $to $sub) }
            }
            Copy-Item (Join-Path $weather "NOTICE.md") $to
        } else {
            Write-Warning "no weather sounds in the build ($weather): the package has none"
        }
        # The storms' radar patterns (bf\src\storm_patterns.cpp, D228: baked from public domain NWS radar by
        # tools\storm_bake.py): the player's only. Without them the hurricane keeps its own shape.
        $storms = Join-Path $build "data\weather\storms"
        if (Test-Path $storms) {
            $to = Join-Path $bin "data\weather\storms"
            New-Item -ItemType Directory -Force $to | Out-Null
            Get-ChildItem $storms -File -Filter *.bin | ForEach-Object { Copy-Item $_.FullName $to }
        } else {
            Write-Warning "no storm patterns in the build ($storms): the package has none"
        }
        # The Christmas event's models (NativeXRenderer D417, tools\xmas_models.py: our own, CC0): the player's only. Only
        # drawn while the event server has Christmas on; without them the event has no presents, hats, sleigh or gifts.
        $xmas = Join-Path $build "data\christmas"
        if (Test-Path $xmas) {
            $to = Join-Path $bin "data\christmas"
            New-Item -ItemType Directory -Force $to | Out-Null
            Get-ChildItem $xmas -File -Filter *.glb | ForEach-Object { Copy-Item $_.FullName $to }
            # D601: the photo textures (tools\xmas_textures.py: ambientCG's CC0 sets) and their licence note.
            $photos = Join-Path $xmas "textures"
            if (Test-Path $photos) {
                $pto = Join-Path $to "textures"
                New-Item -ItemType Directory -Force $pto | Out-Null
                Get-ChildItem $photos -File | Where-Object { $_.Extension -in ".jpg", ".txt" } |
                    ForEach-Object { Copy-Item $_.FullName $pto }
            } else {
                Write-Warning "no Christmas photo textures in the build ($photos): the event keeps its own patterns"
            }
            # The modes' sound recordings (bf\src\xmas_sfx.cpp, tools\xmas_sounds.py: CC0 recordings) and their notice.
            $sounds = Join-Path $xmas "sounds"
            if (Test-Path $sounds) {
                $sto = Join-Path $to "sounds"
                New-Item -ItemType Directory -Force $sto | Out-Null
                Get-ChildItem $sounds -File | Where-Object { $_.Extension -in ".mp3", ".md" } |
                    ForEach-Object { Copy-Item $_.FullName $sto }
            } else {
                Write-Warning "no Christmas sound recordings in the build ($sounds): the modes keep their made sounds"
            }
            # The Christmas menus' music (ZALIAS's Holiday Mayhem and its notice, bf\src\game_music.cpp MenuMusicFile;
            # played while bf\src\launcher_kit.h kChristmasMenus is on). Without it the menus play the game's own music.
            $music = Join-Path $xmas "music"
            if (Test-Path $music) {
                $mto = Join-Path $to "music"
                New-Item -ItemType Directory -Force $mto | Out-Null
                Get-ChildItem $music -File | Where-Object { $_.Extension -in ".mp3", ".md" } |
                    ForEach-Object { Copy-Item $_.FullName $mto }
            } else {
                Write-Warning "no Christmas menu music in the build ($music): the menus play the game's own music"
            }
            # D602: Wake Island Frozen's ice textures (tools\xmas_frozen\textures.py: ambientCG's CC0 sets) and their note.
            $ice = Join-Path $xmas "ice"
            if (Test-Path $ice) {
                $ito = Join-Path $to "ice"
                New-Item -ItemType Directory -Force $ito | Out-Null
                Get-ChildItem $ice -File | Where-Object { $_.Extension -in ".jpg", ".txt" } |
                    ForEach-Object { Copy-Item $_.FullName $ito }
            } else {
                Write-Warning "no ice textures in the build ($ice): Wake Island Frozen's ice is drawn plain"
            }
        } else {
            Write-Warning "no Christmas models in the build ($xmas): the package has none"
        }
        # The news window's YouTube player (bf\src\news_video.cpp, docs\NEWS.md): Microsoft's WebView2 loader, signed by
        # Microsoft (no submission of ours needed). The player's only.
        Copy-Item (Join-Path $root "bf\third_party\webview2\x64\WebView2Loader.dll") $bin
        $list =Join-Path $build "data\shaders\bf1943-shaders.list"
        if (-not (Test-Path $list)) { throw "no shader list in the build: $list" }
        # The list and NativeXRenderer's translations and pipelines (players draw with Vulkan only); not the Direct3D
        # 12 pipeline file, a type the check below keeps out of packages.
        $shaderDir = Join-Path $bin "data\shaders"
        New-Item -ItemType Directory -Force $shaderDir | Out-Null
        Get-ChildItem (Join-Path $build "data\shaders") -File | Where-Object { $_.Extension -in ".list", ".nxr" } |
            Copy-Item -Destination $shaderDir
        # The TRG Studios logo (TekRantGaming's own studio logo, his card's ink only): the startup card made from it on the
        # player's own card paper (bf\src\shader_prep.cpp MakeTrgCard).
        $logo = Join-Path $build "data\startup\trg_studios.png"
        if (-not (Test-Path $logo)) { throw "no TRG Studios logo in the build: $logo" }
        New-Item -ItemType Directory -Force (Join-Path $bin "data\startup") | Out-Null
        Copy-Item $logo (Join-Path $bin "data\startup")
        # The pictures of Reborn's own achievements (bf\src\reborn_achievements.cpp), our own drawing
        # (tools\make_reborn_achievements.py): 64 x 64 PNGs, one per achievement.
        $ach = Join-Path $build "data\achievements"
        if (-not (Get-ChildItem $ach -Filter *.png -ErrorAction SilentlyContinue)) { throw "no achievement pictures in the build: $ach" }
        New-Item -ItemType Directory -Force (Join-Path $bin "data\achievements") | Out-Null
        Get-ChildItem $ach -Filter *.png | Copy-Item -Destination (Join-Path $bin "data\achievements")
        # The server type page's four cards (bf\src\game_menu_modes.inc): stills from the 0.4.8 trailer's own footage.
        $modes = Join-Path $build "data\modes"
        if (-not (Get-ChildItem $modes -Filter *.jpg -ErrorAction SilentlyContinue)) { throw "no server type pictures in the build: $modes" }
        New-Item -ItemType Directory -Force (Join-Path $bin "data\modes") | Out-Null
        Get-ChildItem $modes -Filter *.jpg | Copy-Item -Destination (Join-Path $bin "data\modes")
        # "Two ways to play" (bf\src\game_menu_briefing.inc, 0.4.8.6): its four same-spot pictures and TekRantGaming's
        # recorded narration (two_ways_to_play.wav, his own recording, the one WAV a package may carry).
        $briefing = Join-Path $build "data\briefing"
        if (-not (Test-Path (Join-Path $briefing "two_ways_to_play.wav"))) { throw "no Two ways to play narration in the build: $briefing" }
        New-Item -ItemType Directory -Force (Join-Path $bin "data\briefing") | Out-Null
        Get-ChildItem $briefing -File | Where-Object { $_.Extension -in ".jpg", ".wav" } | Copy-Item -Destination (Join-Path $bin "data\briefing")
        # The first start's narrator (bf\src\game_menu_voiceover.inc, 0.4.8.6): TekRantGaming's recorded lines, an MP3
        # and its transcript per screen, in data\voice\<en|fr|de|it|es|ja> (about 22 MB).
        $voice = Join-Path $build "data\voice"
        if (-not (Get-ChildItem $voice -Recurse -Filter *.mp3 -ErrorAction SilentlyContinue)) { throw "no voice lines in the build: $voice" }
        foreach ($lang in Get-ChildItem $voice -Directory) {
            $to = Join-Path $bin "data\voice\$($lang.Name)"
            New-Item -ItemType Directory -Force $to | Out-Null
            Get-ChildItem $lang.FullName -File | Where-Object { $_.Extension -in ".mp3", ".txt" } | Copy-Item -Destination $to
        }
    }
    # The main backend players and servers use (bf_online_host): the official one, or this PC for tests.
    Set-Content (Join-Path $bin "bf1943.toml") -Encoding ascii -Value @"
# Battlefield 1943 Reborn: runtime settings. The menu keeps its own in user\bf1943-settings.txt.
bf_online_host = "$OnlineHost"
"@
}

# ---- the player download: the first start's setup asks for the player's package and installs it (game_menu.cpp)
# The name ends windows-x64 (the zip's name then ends windows-x64.zip): the asset the launcher's updater looks for in
# a GitHub release (bf\src\update.cpp).
$name = "BF1943-Reborn-$Version-windows-x64"
$c = Join-Path $out $name
New-Bin $c -Shaders -Flat
Copy-Licences $c
Set-Content (Join-Path $c "README.txt") -Encoding ascii -Value @"
Battlefield 1943 Reborn $Version (github.com/TekRantGaming/Battlefield-1943-Reborn)

A fan project: not made, endorsed or supported by Electronic Arts or DICE. No game files are included.

1. Start bf1943.exe (Battlefield 1943 Reborn). Your settings, log and crash reports go in the folder 'user'.
2. The first time, select your own Battlefield 1943 (Xbox 360) package: the single file in 5841097E\000D0000 from
   your console's storage, or a folder that holds it. It is installed into the folder 'game', once.
3. Quick Play joins the busiest server with room; the server browser lists every official and community server.
4. Flying with mouse and keyboard is not right yet: take a boat to get to land, or use a controller to fly.
5. Updates install themselves when the game starts (from GitHub, checked before anything is changed).

Settings: our menu (Settings). Crash and hang reports go to user\crashes. Licences: the folder 'licences'.

If Windows says a file such as "rexkernel.dll is either not designed to run on Windows or it contains an error" (Bad Image,
0xc0e90002), Windows 11's Smart App Control has not cleared this build's files yet. It is not a broken download.
"@
# RecompLauncher's file (the repository's recomplauncher.json) beside bf1943.exe: how the launcher installs, sets up and
# starts the game. The player's download only, never a server package.
Copy-Item (Join-Path $root "recomplauncher.json") $c

# ---- the server downloads (SERVERS-PLAN.md section 7): the community package for everyone (its servers only in the
# Community list; the main backend is the official one, $OnlineHost), and with -Official the private one for TekRantGaming
# (this PC runs the main backend; servers official with official.key, which is never in a package). The server
# manager (server\manager.py, TekRantGaming's new one of 13 Nov 2026: a page in the browser) installs the game once
# and runs any number of servers; both packages have the same manager and everything it does.
function New-ServerPackage([string]$sname, [bool]$official) {
    $s = Join-Path $out $sname
    New-Bin $s
    Copy-Licences $s
    $sv = Join-Path $s "server"
    New-Item -ItemType Directory -Force (Join-Path $sv "manager_ui") | Out-Null
    Copy-Item (Join-Path $root "server\plasma.py"), (Join-Path $root "server\ed25519.py"), (Join-Path $root "server\stats.py"), (Join-Path $root "server\player_stats.py"), (Join-Path $root "server\careers.py"), (Join-Path $root "server\career_desk.py"), (Join-Path $root "server\career_backup.py"), (Join-Path $root "server\career_keys.py"), (Join-Path $root "server\text_filter.py"), (Join-Path $root "server\gmhost.py"), (Join-Path $root "server\manager.py"), (Join-Path $root "server\bans.py"), (Join-Path $root "server\dashboard.py"), (Join-Path $root "server\botdata.py") $sv
    # The Christmas event's modes (server\xmas_boss.py, the Wake Island boss; server\xmas_coral.py, Santa's Air Raid;
    # server\xmas_presents.py, Present Run on Iwo Jima; server\xmas_frozen.py, Wake Island Frozen's switch), Capture
    # the Flag (server\xmas_ctf.py) and Community Night (server\community_night.py, the Wake Island light show), with
    # the event's music (server\event): in every server package since 0.4.8.11 (TekRantGaming, 15 Dec 2026: the
    # Christmas event and Capture the Flag are community servers' options too; the music is copyright free and ours to
    # share). Before, the official package's only (gmhost.py runs none of them without their files).
    Copy-Item (Join-Path $root "server\community_night.py"), (Join-Path $root "server\xmas_boss.py"), (Join-Path $root "server\xmas_coral.py"), (Join-Path $root "server\xmas_presents.py"), (Join-Path $root "server\xmas_frozen.py"), (Join-Path $root "server\xmas_ctf.py") $sv
    New-Item -ItemType Directory -Force (Join-Path $sv "event") | Out-Null
    foreach ($f in 'xmas_boss_fight.bfmusic', 'xmas_boss_win.bfmusic', 'xmas_boss_lose.bfmusic', 'xmas_boss_music.json', 'kinetic_krampus.bfmusic', 'christmas_show.json') {
        $from = Join-Path $root "server\event\$f"
        if (-not (Test-Path $from)) { throw "the Christmas event's file $from is missing" }
        Copy-Item $from (Join-Path $sv "event")
    }
    Copy-Item (Join-Path $root "server\manager_ui\index.html"), (Join-Path $root "server\manager_ui\dash.js"), (Join-Path $root "server\manager_ui\public.html") (Join-Path $sv "manager_ui")
    Copy-Item (Join-Path $root "tools\server_package\open_firewall.ps1") $s
    # The package's own Python (tools\server_package\make_python_runtime.py): a host installs nothing. python.org's
    # files, signed by the Python Software Foundation; their licence goes with the others.
    & $Python -I (Join-Path $root "tools\server_package\make_python_runtime.py") (Join-Path $s "python") | Out-Host
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path (Join-Path $s "python\python.exe"))) { throw "the server package's Python could not be made from $Python" }
    Move-Item (Join-Path $s "python\LICENSE.txt") (Join-Path $s "licences\Python.txt")
    Set-Content (Join-Path $s "version.txt") $Version -Encoding ascii
    [ordered]@{ version = 3; upnp = $true; backend = $OnlineHost
                servers = @([ordered]@{ name = "Battlefield 1943 Reborn"; description = ""; maps = @("wake", "guadalcanal", "iwo", "coral")
                                        round_end_delay = 45; listed = $true; port = 18300 }) } |
        ConvertTo-Json -Depth 5 | Set-Content (Join-Path $s "server.default.json") -Encoding ascii
    # package.json: the official package (TekRantGaming only), and a game with Night Ops (test builds): the window's Night Ops
    # box and the hosts' --night only then (server/manager.py package_flags).
    $pkg = [ordered]@{}
    if ($official) { $pkg.official = $true }
    if ($nightOps) { $pkg.night_ops = $true }
    if ($pkg.Count) { $pkg | ConvertTo-Json -Compress | Set-Content (Join-Path $s "package.json") -Encoding ascii }
    # "BF1943 Server.bat" opens the manager's page (and starts the manager in the background when it is not running:
    # it has no window of its own); a failure stays on screen. The other two are for a PC that runs unattended.
    Set-Content (Join-Path $s "BF1943 Server.bat") -Encoding ascii -Value "@echo off`r`n`"%~dp0python\python.exe`" `"%~dp0server\manager.py`" open`r`nif errorlevel 1 pause"
    Set-Content (Join-Path $s "Start servers (no window).bat") -Encoding ascii -Value "@echo off`r`n`"%~dp0python\python.exe`" `"%~dp0server\manager.py`" start`r`nif errorlevel 1 pause"
    Set-Content (Join-Path $s "Stop servers.bat") -Encoding ascii -Value "@echo off`r`n`"%~dp0python\python.exe`" `"%~dp0server\manager.py`" quit"
    Set-Content (Join-Path $s "Open firewall ports.bat") -Encoding ascii -Value "@echo off`r`npowershell -NoProfile -ExecutionPolicy Bypass -File `"%~dp0open_firewall.ps1`""
    $readme = if ($official) { @"
Battlefield 1943 Reborn Official Servers $Version (TRG Studios only: never share this package)

The main backend players log in to, and the official servers (the Official list in the game's server browser).
Needs your own Battlefield 1943 (Xbox 360) package, and official.key. Nothing else to install.

1. Copy official.key next to this file (your own copy; it is never in a download).
2. Open 'BF1943 Server.bat': the server manager opens in your browser. Install the game from your package (Game
   files), add your servers (each its own name, description, maps, players and port), and Start all.
3. On a hosted server (Windows Server), run 'Open firewall ports.bat' once, and open the same ports in your host's
   own firewall: TCP 18241, 18246 and 18250 (the main backend), UDP 18300 and one more for each extra server.
The manager keeps running in the background and starts a server again if it stops; 'Stop servers.bat' ends it.
'Start servers (no window).bat' starts them with the saved settings (for a PC that starts them by itself).
Everything the community package has is here too: the region, messages to the players with a countdown, updates
(on your word only: the Updates page's button; official servers never update by themselves), the logs.
The main backend lets in only players on the newest release: it reads the game's release feed on GitHub every
five minutes, and an older game gets a pop-up with Update now. In server.json, "version_gate": false lets every
version in, and "required_version": "0.4.0" names the version by hand in place of the feed.
"@ } else { @"
Battlefield 1943 Reborn Server $Version (github.com/TekRantGaming/Battlefield-1943-Reborn)

Run your own Battlefield 1943 servers, listed in the game's server browser under Community.
Needs your own Battlefield 1943 (Xbox 360) package, installed once. Nothing else to install.

1. Open 'BF1943 Server.bat': the server manager opens in your browser (http://127.0.0.1:18280/).
2. Game files: install the game from your package.
3. Servers: each has its own name, description, maps, players and port. Start all.
4. Network: pick your region (players see it with its flag). 'LAN only' keeps your servers off the main list:
   players then join with Direct connect, by this PC's address.
5. Messages: tell everyone on a server about an update or a restart, with a countdown, or type your own.
The manager keeps running in the background and starts a server again if it stops; new releases install
themselves (Updates). 'Stop servers.bat' ends everything; 'Start servers (no window).bat' is for a PC that starts
its servers by itself.
Players reach your servers on UDP 18300, 18301 and on (one port each server): leave 'Open the ports' on behind a
home router, or open them yourself. On a hosted server run 'Open firewall ports.bat' once.
Upload: each player gets about 11 kB/s, so a full 64 player server needs about 6 Mbit/s up; with less, set
"update_rate": 10 in server.json (the game's own rate, about half the traffic).
"@ }
    Set-Content (Join-Path $s "README.txt") -Encoding ascii -Value $readme
    return $s
}
$sname = "BF1943-Reborn-Server-$Version-windows"
$s = New-ServerPackage $sname $false
$serverDirs = @($s)
if ($Official) {
    $oname = "BF1943-Reborn-OfficialServers-$Version-windows"
    $serverDirs += New-ServerPackage $oname $true
}

# bf1943.exe's file details must be this release's (bf\src\bf1943_version.rc.in, BF_VERSION when building): an
# anonymous unsigned exe looks worse to Smart App Control and scanners (King Kong's lesson).
# Its version is the release's exactly (as BF_VERSION above: from 0.2.0 the program and the release carry one version).
$details = (Get-Item (Join-Path $c "bf1943.exe")).VersionInfo
if ($details.CompanyName -ne 'TekRantGaming' -or $details.FileVersion -ne $Version) {
    throw "bf1943.exe's file details are '$($details.CompanyName)' $($details.FileVersion), not TekRantGaming $Version (build with -DBF_VERSION=$Version)"
}

# The player's download is started from bf1943.exe only: no batch file or script in it.
$scripts = Get-ChildItem $c -Recurse -File | Where-Object { $_.Extension -in @('.bat', '.cmd', '.ps1', '.vbs', '.js') }
if ($scripts) { throw "scripts in the player download: $($scripts.FullName -join ', ')" }
if (-not (Test-Path (Join-Path $c "bf1943.exe"))) { throw "bf1943.exe is not at the top of the player download" }

# No game file may be in a package.
# No official key either, and nothing extracted from the game (pictures or sounds: our CC0 glyphs, the font, the TRG
# Studios logo and our own achievement pictures only; our own recordings: TekRantGaming's narration, the voice lines'
# MP3s and the one WAV of Two ways to play).
foreach ($dir in @($c) + $serverDirs) {
    $bad = Get-ChildItem $dir -Recurse -File | Where-Object { ($_.Extension -in @('.xex', '.fbrb', '.zz', '.xpso', '.xmp', '.key', '.res') -or
        ($_.Extension -eq '.wav' -and $_.FullName -notlike '*\data\briefing\two_ways_to_play.wav')) -or
        $_.Length -gt 200MB -or ($_.Extension -eq '.png' -and $_.FullName -notlike '*\glyphs\*' -and
        $_.FullName -notlike '*\data\startup\trg_studios.png' -and $_.FullName -notmatch '\\data\\achievements\\\d+\.png$') }
    if ($bad) { throw "not allowed in a package: $($bad.FullName -join ', ')" }
}
# The updater's lists (bf\src\update_files.h): every file of the player download with its hash (bf-files.txt), and the
# files earlier downloads had that this one does not (bf-retired.txt). An installed update follows them exactly.
& (Join-Path $PSScriptRoot "make_manifest.ps1") -Root $c -Version $Version
# The first SDK v0.11 release (the port): v0.10's runtime (rexruntime.dll, rexgpu-bfnative.dll, rexgpu-xenos.dll)
# leaves players' folders only through bf-retired.txt, which make_manifest.ps1 makes from the earlier release zips in
# runs\release. Packaged where they are missing, every player keeps the old DLLs (harmless: nothing loads them).
$retiredText = Get-Content (Join-Path $c "bf-retired.txt") -Raw -ErrorAction SilentlyContinue
if (-not ($retiredText -match ' rexruntime\.dll')) {
    Write-Warning ("bf-retired.txt names no rexruntime.dll: no earlier release zip in $(Join-Path $root 'runs\release'), so " +
                   "players keep v0.10's runtime DLLs. Package where the earlier releases are, or copy their " +
                   "*windows-x64.zip into runs\release\<version>\ first.")
}
Compress-Archive -Path $c -DestinationPath (Join-Path $out "$name.zip")
# The Linux game, one file: its name ENDS with linux-x86_64.AppImage (the updater's asset, bf\src\update.cpp) and has no
# version, the same in every release (see the top).
if ($AppImage) {
    if (-not (Test-Path $AppImage)) { throw "no AppImage at $AppImage" }
    Copy-Item $AppImage (Join-Path $out "BF1943-Reborn-linux-x86_64.AppImage")
}
# The macOS game, one file: its name ENDS with macos-arm64.zip (the updater's asset, bf\src\update.cpp) and has no
# version, as the AppImage's.
if ($MacApp) {
    if (-not (Test-Path $MacApp)) { throw "no macOS app zip at $MacApp" }
    Copy-Item $MacApp (Join-Path $out "BF1943-Reborn-macos-arm64.zip")
}
foreach ($dir in $serverDirs) { Compress-Archive -Path $dir -DestinationPath "$dir.zip" }
# The other Linux downloads, as built (their names are the build scripts': none ends with the game AppImage's).
foreach ($f in $LinuxFiles) {
    if (-not (Test-Path $f)) { throw "no Linux file at $f" }
    if ((Split-Path -Leaf $f) -notmatch '\.(flatpak|AppImage|tar\.gz)$') { throw "not a Linux download: $f" }
    Copy-Item $f $out
}
Get-ChildItem $out -Filter *.zip | ForEach-Object { "{0}  {1:N1} MB" -f $_.Name, ($_.Length / 1MB) }

# For the Microsoft developer submission (microsoft.com/wdsi/filesubmission, "Software developer"), which clears new
# files for Smart App Control and Defender (King Kong's procedure; testers got "Bad Image 0xc0e90002" without it):
# our unsigned files (the exe, the SDK's modules and SDL 3) in a zip with the password "infected", and the hashes of
# everything for VirusTotal.
$sub = Join-Path $out "ms-submission"
New-Item -ItemType Directory -Force $sub | Out-Null
$ours = $binFiles | ForEach-Object { Join-Path $c $_ }
# A DLL whose hash changed since the last release has no reputation yet: it needs this submission before testers get
# it (Kong: put the released DLL back unless the code really changed). The exe changes every release.
$last = Get-ChildItem (Join-Path $root "runs\release") -Directory | Where-Object { $_.Name -ne $Version -and (Test-Path (Join-Path $_.FullName "SHA256SUMS.txt")) } |
    Sort-Object LastWriteTime | Select-Object -Last 1
if ($last) {
    $before = Get-Content (Join-Path $last.FullName "SHA256SUMS.txt")
    foreach ($dll in $runtimeFiles) {
        $h = (Get-FileHash (Join-Path $c $dll) -Algorithm SHA256).Hash.ToLower()
        if ($before -notcontains "$h  $dll") { "NEW $dll since $($last.Name) ($($h.Substring(0, 8))): submit it to Microsoft before testers get this build" }
        else { "$dll unchanged since $($last.Name) ($($h.Substring(0, 8)))" }
    }
}
$sevenZip = @((Get-Command 7z -ErrorAction SilentlyContinue).Source, "$env:ProgramFiles\7-Zip\7z.exe") | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if ($sevenZip) {
    & $sevenZip a -tzip -pinfected (Join-Path $sub "BF1943-Reborn-$Version-binaries.zip") $ours | Out-Null
} else {
    Compress-Archive -Path $ours -DestinationPath (Join-Path $sub "BF1943-Reborn-$Version-binaries.zip")
}
# The release's sums: the public downloads only (the official server package is never published).
$sums = @(Get-ChildItem $out -Filter *.zip | Where-Object { $_.Name -notlike '*OfficialServers*' }) +
        @(Get-ChildItem $out -Filter *.AppImage) + @(Get-ChildItem $out -Filter *.flatpak) +
        @(Get-ChildItem $out -Filter *.tar.gz) + @($ours | ForEach-Object { Get-Item $_ })
$sums | ForEach-Object { "{0}  {1}" -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(), $_.Name } |
    Set-Content (Join-Path $out "SHA256SUMS.txt") -Encoding ascii
"Microsoft submission: $(Join-Path $sub "BF1943-Reborn-$Version-binaries.zip") (password: infected)"
# Nothing goes out unless the release folder passes (King Kong's check): the zip equals its bf-files.txt, the asset
# names and SHA256SUMS.txt are right for the updaters, nothing stale. The official package (never published) is moved
# out of the release folder first.
$officialFiles = @(Get-ChildItem $out -File | Where-Object { $_.Name -like '*OfficialServers*' })  # not $official: -Official
if ($officialFiles) {
    $aside = Join-Path $root "runs\release-official\$Version"
    New-Item -ItemType Directory -Force $aside | Out-Null
    $officialFiles | Move-Item -Destination $aside -Force
    "official package moved to $aside"
}
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "check_package.ps1") -Release $out -Version $Version
if ($LASTEXITCODE -ne 0) { throw "the release folder failed its check (tools\check_package.ps1)" }
