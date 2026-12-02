# How a release is made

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
| `SHA256SUMS.txt` | the same run | the SHA256 of the zips, the AppImage and the game's three Windows binaries |

## Before a release goes up

1. Built from a clean commit with the release preset (RelWithDebInfo) at the release's version
   (`cmake -DBF_VERSION=<version>`), for Windows and for Linux (and on a Mac for macOS).
2. `make_packages.ps1` ends with `tools\check_package.ps1`, which refuses the release unless the player zip equals its
   `bf-files.txt`, the file names and `SHA256SUMS.txt` are right for the updaters, the required files are there and
   nothing stale is. No zip holds any game file (the packaging scripts refuse anything that looks like one).
3. A play test on the release build: join, play a round, leave, join again (the owner may skip it for a build).
4. A server test: start, a client joins every map, stop.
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
10. Owner sign off (TekRantGaming) before the release is published.

## The minimum test PC profile

The low-end check stands in for the slowest PC the game is meant to hold 60 FPS on: a six core Zen 1 or Skylake
desktop (GitHub issue 127: Ryzen 5 1600, 8 GB, GTX 1660 Ti, Windows 10). On the development PC (a Ryzen 7 7800X3D)
`lowend_gate.py` gives the game 3 physical cores with one thread each (a job object's affinity, set before the game's
first thread runs) and keeps those cores' SMT siblings busy with `tools/bench/stress.c` (integer work and a 24 MB random
walk a thread), so each game thread runs at about a Zen 1 core's speed with a small share of the cache. The server runs
on the PC's last two cores, as a remote host would. The scenarios: the Potato preset with no frame limit, 24 bots,
Wake Island in a Reborn Operations storm, Guadalcanal at Daybreak (the weather look on) and Wake Island by day.
