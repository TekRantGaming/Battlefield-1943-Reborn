# How a release is made

> This page is about the releases up to 0.4.8.14. The names of the files and what the updaters read are the same since 0.4.9. The
> scripts and checks that it names for the old base are at the tag `v0.4.8.14`.

A release is a git tag (`v<version>`, for example `v0.2.0`) with its files attached on the Releases page, published
as a normal release: GitHub's `releases/latest`, which the game's updater reads, never returns a prerelease or a draft.
The files are built from the development repository with its packaging scripts; this repository holds the public
pages and the releases only.

The updater reads the latest release's tag (the version, compared with the running program's), the file whose name
**ends** `windows-x64.zip` (Windows), `linux-x86_64.AppImage` (Linux) or `macos-arm64.zip` (macOS), and
`SHA256SUMS.txt`. So those names must
stay as they are, no other file's name may contain them, and the program's own version must be the tag's exactly.

| File | Built by | Holds |
|---|---|---|
| `BF1943-Reborn-<version>-windows-x64.zip` | `tools\make_packages.ps1 -Version <version> -AppImage <file>` | `bf1943.exe` at the top (started by itself: no batch file or script), its libraries, `data`, `fonts`, `glyphs`, the player guide, the licences, `recomplauncher.json` (RecompLauncher's file, from the repository's top), and the updater's lists `bf-files.txt` (every file with its size and SHA256) and `bf-retired.txt` (files earlier releases had that this one does not) |
| `BF1943-Reborn-Server-<version>-windows.zip` | the same run | `bin`, `server` (the backend and the hosts), the setup window and its scripts, the server guide, the licences |
| `BF1943-Reborn-linux-x86_64.AppImage` | `tools/linux/build_linux.sh` and `build_appimage.sh` (WSL), added by `-AppImage` | the Linux game in one file, with `recomplauncher.json` at its top, its name the same in every release (no version): a new download keeps the name a player's Steam shortcut starts, and the updater writes each version over the player's file |
| `BF1943-Reborn-macos-arm64.zip` | `tools/macos/build_app.sh <version>` on a Mac, added by `-MacApp` | `BF1943 Reborn.app`, signed (ad hoc until there is a Developer ID); its name the same in every release, as the AppImage's. The updater swaps the whole app; the player's `game` and `user` folders are in `~/Library/Application Support/BF1943 Reborn` |
| `BF1943-Reborn-Server-<version>-linux.tar.gz`, `BF1943-Reborn-Server-<version>-x86_64.AppImage` | `tools/linux/build_server.sh <version>` (WSL), added by `-LinuxFiles` | the Linux server: the plain archive (also what a running Linux manager updates from: no other file's name may end `-linux.tar.gz`) and the same in one file with its own Python |
| `BF1943-Reborn-Server-<version>-docker.tar.gz` | `tools/docker/build_image.sh` on that archive (WSL with Docker), added by `-LinuxFiles` | the Docker image `1943-reborn-server:<version>` (`docker load -i`): the Linux server archive unchanged on Ubuntu 24.04; see [DOCKER.md](DOCKER.md). Every release has it since 0.4.8.12; `make_packages.ps1` refuses a Linux server archive without it unless `-NoDocker` |
| `SHA256SUMS.txt` | the same run | the SHA256 of the zips, the AppImages, the archives, the Docker image and the game's three Windows binaries |

## Before a release goes up

1. Built from a clean commit with the release preset (RelWithDebInfo) at the release's version
   (`cmake -DBF_VERSION=<version>`), for Windows and for Linux (and on a Mac for macOS).
2. `make_packages.ps1` ends with `tools\check_package.ps1`, which refuses the release unless the player zip equals its
   `bf-files.txt`, the file names and `SHA256SUMS.txt` are right for the updaters, the required files are there and
   nothing stale is. No zip holds any game file (the packaging scripts refuse anything that looks like one).
3. A play test on the release build: join, play a round, leave, join again (the owner may skip it for a build).
4. A server test: start, a client joins every map, stop. The Docker image's own test is part of `build_image.sh` (the build check digest, a start, a server's ticks with `--game`, the health check, a clean stop).
5. The updater: an installed copy of the release updates itself to a test build served on the PC (the development
   repository's update test), on Windows, on Linux and on macOS.
6. Both zips scanned on VirusTotal; the links go in the release notes.
7. The release notes are the changelog's section for that version.
8. The LGPL parts (FFmpeg's decoders and libmspack, built into the runtime): before a public release, the source of
   our modified ReXGlue SDK is published too, as the LGPL asks of a library built into another.
9. **The low-end check** (since 0.4.8.6.1): developer builds (`bf-dev`) of the candidate and of the previous release,
   then `python tools\bench\lowend_gate.py --old <previous bf-dev folder> --new <candidate bf-dev folder>` from a
   Visual Studio prompt (it builds its stress helper with the compiler there). It holds the game to the minimum test
   PC profile below and refuses the release when the candidate makes more than 3% fewer frames a second (or 5% lower
   1% lows) than the previous release in any of its scenarios, or when the first person gun moves against the view
   more than before at a steady 45 FPS or at an uneven 38 to 66 FPS. About an hour and a half; it waits for the PC's
   game test slot. Its `report.md` goes to the owner with the release. A failure is looked into before the release,
   never waved through.
10. **The rendering checks** (since 0.4.8.10, the rendering plan's stage 5), on the candidate's `bf-dev` build:
    1. *The pipeline gate:* a match from a fresh user folder
       (`python -I tools\bench\gun_turns\gunrun.py <name> <bf-dev folder> 45 none BF_SPAWN_PRESSES=up,up,a,up,lsl,a,a,a`),
       then `python -I tools\bench\pipeline_gate.py runs\gun\<name>\bf1943.log`. It refuses more than 7 pipelines built
       in play, any draw skipped in play, and any pipeline or shader failure.
    2. *The validation tour:* the same match with the Khronos validation layer (`VK_LAYER_PATH` to
       `deps\vulkan-layers`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, its log to a file): no errors. The one
       known warning, `Undefined-Value-ShaderOutputNotConsumed-DynamicRendering`, is allowed.
    3. *The health counters* in the run's `BF summary` lines at 0, or at their known numbers: bad positions (skinned
       draws with bone values not numbers), refused graphics memory blocks, failed pipelines (D402), null page guard
       zeros.
    4. *Second start over a new driver:* `GUNRUN_SEED_USER=<a first run's user folder>` with its `.vkcache` driver id
       changed: the log says "another driver's", the shader page shows ("a new graphics card or driver"), and the gate
       passes.
    5. *Picture comparison* of the camera tours on NVIDIA, AMD Windows and the ROG Ally (Intel when there is one), and
       first person frame bursts at each level's start and at the first sight of bots.
    6. *The shipped pipeline set:* any renderer change that alters what a stored pipeline means refreshes
       `bf\data\shaders\5841097E.nxr` in the same change; the build's layout check (`cmake\modification_layout.cmake`)
       and `tools\nxr_lint.py` (run by `check_package.ps1`) refuse a stale one.
    7. *The ROG Ally's long match* (AMD, RADV): the candidate's Linux `bf-dev` build and the shipped set in a 5 minute
       hosted Daybreak match with 23 bots, played in first person with the right stick swung
       (`NOFREECAM=1 TURN=25,0.4,6 SECS=320 tools/linux/ally/render_check.sh start <name>`, the Ally test harness's
       rules: its own cache, nothing of the owner's touched). The pipeline gate on its log passes (the NVIDIA match
       ends at 45 s; Daybreak's later shaders only show here), `tools/bench/bad_positions.py` on its log finds no case
       inside a shader's declared constants (a case outside them is another shader's data, read only by a bone index past the shader's bones), and
       `tools/bench/band_scan.py` on its frames flags none. A second run with the bad position guard off (`NANCLIP=0`)
       is the band's canary: a flagged frame or an inside case there means a source of them came back (the first was
       the aim matrix's unwritten fourth words, fixed in `bf/src/look.cpp`), looked into before the release even
       though the guard hides it. Turning matters: without it the aim matrix source never fired.
11. Owner sign off (TekRantGaming) before the release is published.

## The minimum test PC profile

The low-end check stands in for the slowest PC the game is meant to hold 60 FPS on: a six core Zen 1 or Skylake
desktop (GitHub issue 127: Ryzen 5 1600, 8 GB, GTX 1660 Ti, Windows 10). On the development PC (a Ryzen 7 7800X3D)
`lowend_gate.py` gives the game 3 physical cores with one thread each (a job object's affinity, set before the game's
first thread runs) and keeps those cores' SMT siblings busy with `tools/bench/stress.c` (integer work and a 24 MB random
walk a thread), so each game thread runs at about a Zen 1 core's speed with a small share of the cache. The server runs
on the PC's last two cores, as a remote host would. The scenarios: the Potato preset with no frame limit, 24 bots,
Wake Island in a Reborn Operations storm, Guadalcanal at Daybreak (the weather look on) and Wake Island by day.
