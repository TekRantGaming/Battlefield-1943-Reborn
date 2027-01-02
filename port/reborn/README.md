# Reborn's own code on our runtime

Task T-0100. The C++ of Reborn itself (menus, settings, fixes, bots, hooks) builds on this layer and reads no
ReXGlue header. `docs/reborn-on-runtime.md` says what answers each use and what is left to which task.

| Path | What |
|---|---|
| `include/rex/` | the include names Reborn's code writes. Each only names a header of ours |
| `include/bf/reborn/` | the layer's headers |
| `src/` | the layer's code |
| `patches/` | the changes to Reborn's own files. Nothing is changed in Reborn's folder |
| `uses.tsv` | every use of ReXGlue in Reborn's source, with its replacement and its tasks |
| `parity_dependencies.tsv` | each row of docs/PARITY.md, with the replacements and tasks it depends on |
| `build/` | the build, the link, the two lists' generator, the pin of Reborn's source |
| `tests/` | the layer's checks |

## Build and test

```
python -I port/reborn/build/reborn_build.py compile            # Reborn and the layer: release, dev, all
python -I port/runtime/build/runtime_build.py compile          # the game code, for the link
python -I port/reborn/tests/run_tests.py                       # the checks
python -I port/reborn/build/uses.py --check                    # both lists are what the source gives
```

The program itself, with our host, platform and renderer, is linked by `port/app` (port/app/README.md).

The compile also works on Linux (WSL Ubuntu 24.04, clang 20): "For Linux" in port/app/README.md has every step.

WeatherSphere's core is written in Rust. A Linux with cargo builds it when the program is linked. A Linux without cargo
takes the library that Windows made for it in the same checkout, once for each version of Reborn:

```
python -I port/reborn/build/reborn_build.py weathersphere-for-linux     # on Windows
```

This needs Rust's standard library for Linux and no linker: `rustup target add x86_64-unknown-linux-gnu`, or the archive
rust-std of the version that `rustc --version` says, unpacked, with `--rust-std FOLDER`. A library that was made of another
version of Reborn is not taken, and the link says how to make a new one.

Everything goes to `build/reborn/`, which is ignored. Nothing here starts the game.

Reborn's source is that of 0.4.8.14, commit 7d2d6147, in `local/reborn-0814` (`build/source_pin.txt`). The libraries of
others are in `port/third_party`, as source. SDL 3 and FFmpeg's sound decoders become libraries of their own beside the
program (`build/sdl_build.py`, `build/ffmpeg_build.py`): FFmpeg is LGPL, and a player can replace both. Nothing comes from
the folder of ReXGlue's SDK.

A file of `src/` that needs one of those libraries is guarded by `BF_REBORN_LAYER`, since the repository's
compile check has none of them. `reborn_build.py` compiles those files with all warnings as errors.

## The patches

> **In this repository** the changes that the table below calls patches are already in `bf/src` and `server`: there is no folder
> `patches`, no pin of a source, and nothing is applied when the program is built. The table stays as the list of what was changed in
> the code of 0.4.8.14, and why. The lists `uses.tsv` and `parity_dependencies.tsv` with their script stayed behind too.

| Patch | Files | Why |
|---|---|---|
| `0001-original-exports` | 10 | The original behind an import came from `rexruntime.dll` by name. It comes from the runtime's list of named functions |
| `0002-crash-report-function-table` | 1 | The table of the game's functions is declared by the game code's own header, no longer by an SDK header |
| `0003-renderer-queries` | 2 | The shader progress and the "Vulkan" answer came from looking for the GPU plugin's DLL |
| `0004-job-poll` | 1 | The hook of the game's job poll (0x82609000) calls ours (`src/job_poll.cpp`): the same steps, the search over the job slots done on the host. Reborn's own look at the slots before it is left out, since ours looks for a ready job first. And a thread that found none says that it rests, so that the line of a long frame can tell a wait for jobs from a thread without a processor (`renderer/sync/src/stood.h`) |
| `0005-one-shader-storage` | 1 | The start wrote the storage of the SDK's Direct3D 12 renderer too (`5841097E.xsh` and `.xpso` in the cache). No renderer of ours reads it: only the storage of the player's renderer is filled now |
| `0006-no-direct3d-12` | 2 | The choice of the graphics card for a Direct3D 12 renderer, with its setting `d3d12_adapter`: there is no such renderer. With it go `d3d12.dll` and `dxgi.dll` from the program's imports |
| `0007-our-program-messages` | 4 | What a player reads is about our program: the credits' parts and their translations, the log's build line, and the update row, which says that this build does not look for updates (with no address nothing is fetched) |
| `0008-level-folder` | 1 | The name of the level opened last has a lock of its own. The game's thread asked for it in the first frame of a level and stood 1.0 to 1.2 s, because a worker held the one lock of the file while it made the archives of the level variants. Since 0.4.8.14 the file's hook also asks for the player's folder at every open of the menus' folder (`output\xenon`), so what it asks for changes under both locks and is read under the short one. Every start names the folders twice. The second time no longer waits for the worker: at a first start the window stayed black until Wake Island Frozen was made (3 seconds alone on a fast PC, up to 40 on a busy one, in the original too) |
| `0009-tutorial-offline` | 1 | Help's tutorial picked before the game runs waited for a sign in that never comes where the backend cannot be reached, and stood on "Loading the training ground" for good. It now starts after 10 s at the sign in |
| `0010-prompt-pictures-read-ahead` | 1 | The button prompt pictures were opened one by one on the game's main thread at the first change from the controller's prompts to the keyboard's (one stop of 1,352 ms). A thread reads them all at the start; the prompts keep their style until it is through (the renderer and settings tracks' remedies in one) |
| `0011-on-foot-by-time` | 1 | Whether the soldier is on foot was asked by frames: his camera ran within the last 3. Under another camera (the free one, a benchmark's) it runs every 17 to 30 ms, so above 120 frames a second he counted as dead in between, and the deploy screen's pointer and the squads' bar came and went. The last 100 ms count too now |
| `0012-custom-match-notice` | 3 | A Custom match hosted after another one stood on "Joining your match": a notice of the game's own stood behind our page and our menu had the pad. The join now takes it away with A, once the game's own try to sign in is over (16 s): an A before that left the join without a sign in |
| `0013-mp3-tag` | 2 | The log said "ffmpeg: Header missing" for the Christmas song and for each voice recording. The tag at the head of such a file is passed over now, and a line names the file. The sound is the same, bit for bit (`docs/r2d/sweep.md`) |
| `0014-renderer-folder` | 4 | The renderer's files in the cache lie in `renderer`, not in `native_x_renderer`. A player's old folder gets the new name at the start (`take_over_storage` in `src/title_app.cpp`) |
| `0015-update-needed-box` | 2 | "Update needed" led to the update page, where a program without an update address can do nothing. With no address the box names both versions, says that this build does not update itself, and closes. For the player's own match it still offers Host offline, and Close ends that match's start, which could not be joined |
| `0016-damaged-files-message` | 4 | The first start compares the program's files with `bf-files.txt` and fetches what is missing or damaged. With no address it said nothing. Now a box at the main menu says how many files, and what to do, and the Update row says so too |
| `0017-own-sound-decoder` | 4 | The decoder of the game's sounds is ours (`port/platform/audio/sounds`, `port/app/src/bind_sound.cpp`). So two hooks of Reborn for the sound chip have no work any more: the function that frees a decoder (0x821AFE98) looked for a missing context of the chip, and the mixer's control step put the chip's work off to its end. Two lines of the diagnostics named the XMA decoder: they say whose time it is now |
| `0018-report-at-abort` | 1 | `abort()` (a call through an empty pointer, an exception nobody caught, a failed check of a library) ends the program past every handler: no crash report, and the log lost its last lines. Its signal writes the report now, with up to 40 callers instead of 16 |
| `0019-no-graphics-card-message` | 2 | On a PC without a driver for its graphics card, or with none that knows Vulkan 1.1, the program went on behind a black window. Its message box says now what is missing and what to install, in the program's six languages. `Overlay::can_draw` (`port/app/reborn_side/render_reborn.cpp`) finds it out before the first page is drawn |
| `0020-unreadable-game-file` | 3 | A file of the game that is missing or damaged (the Xbox's disc error) ended the program with SDK 0.12's text about "unimplemented file IO calls". The player gets Reborn's own page for a failed start now: what happened, the folder to rename so that the setup asks for the game again, and where the log is |
| `0022-no-hang-after-a-crash` | 1 | Windows can keep a crashed program for 20 seconds and more. The watch for a game that stands still then wrote a report about a hang, which is newer, so it took the crash's place in the player's report. After a crash that watch is silent |
| `0023-frame-without-the-chip` | 3 | Reborn's work of each frame hung on the console's display call (`VdSwap`), and what saves processor time in a wait hung on a function of the game's Direct3D library that asks the graphics chip again and again. Both went away with the chip. The work of a frame is a function that our Present calls (`port/app/src/bind_frame.cpp`), our renderer tells the length of each wait when it is over, and `bf_two_frames_in_flight` is a question that our wait asks. The setting `bf_d3d_throttle_wait` is gone, since nothing asks again and again: a settings file that still has it gives one line in the log |
| `0024-frame-begins-late` | 2 | The mouse's way was read, and the frame limit waited, before the waits that make a picture old. Both can come later now (`src/frame_beat.cpp`). The limit waits in front of the frame by default (`BF_RENDER_LIMIT_FRONT=0` is the way back), all proofs: `docs/r2d/core.md` |
| `0025-host-files-off-the-packets-thread` | 1 | In a match hosted from the menu one thread of the server passes every packet between the players and the game, and every 5 s it also wrote a small file for the menu and looked at two others. A file that did not answer for 1.6 s stopped both directions long enough for the game's protocol to lock up, and the player was out of the match (docs/r2d/net.md). The files have a thread of their own now, the thread of the packets comes before the other work of a full PC, and the log names the part of its work that ever takes longer than 0.35 s |
| `0026-calm-shader-page` | 1 | While the shaders are made, the page that says so is drawn at most 60 times a second. With no frame limit it was drawn 400 to 850 times a second, which took one of the three processors that a weak PC had for the shaders |
| `0027-level-archives` | 2 | The level of a custom map and Wake Island Frozen are made on the PC of each player. The four levels that they may take things from are read at the same time instead of one after the other, and a map that takes nothing from another level reads its own alone. Wake Island Frozen is one |
| `0028-hidden-film-passes-quickly` | 2 | From Play to the match the game goes through its own menu: a title film, a notice, the sign in and the join. All of that is behind our pages, but its film ran at its 30 pictures a second. Now up to 8 more pictures pass in a frame of the game while our page covers it, at most 20 seconds of film at the start and 4 in each step after it, and the waits between the steps are counted in the film's own pictures. `--bf_fast_hidden_menu=false` gives the old way |
| `0029-threads-without-a-name` | 1 | The log's line of the busiest threads called each thread without a name "unnamed". It says now which file such a thread comes from, for example "unnamed of nvoglv64.dll" for the graphics driver's own |
| `0040-server-tick-watched` | 1 | Reborn's probe of a server's tick (`BF_TICK_PROBE`) works on Linux alone. On Windows the tick tells our own watch now when it begins and ends (`port/app/src/bind_render_watch.cpp`). With `BF_SERVER_WATCH=60` it writes what every thread did when no tick began for 60 ms, into `server-stops.txt` beside the server's log |
| `0041-server-files-off-the-tick` | 10 | A server tells its host in small files how the round, the bots, the squads and the event modes go, and it looks at a few that the host leaves. All of that was done inside the tick. A disk under load holds such a file for up to 1.7 s, and nothing moves on the server meanwhile. The files have a thread of their own now (`src/tick_files.cpp`), the tick only hands its text over. Each file keeps its order, the server's ends wait until all is written (3 s at the longest), and a file that takes over a second is a warning in the log. `--bf_tick_files_thread=false` gives the old way |
| `0042-bots-grid-in-shares` | 1 | Every three minutes the bots work out the ways to the flags on a thread of its own, from a copy of their grid. The copy was made in one tick: 386,508 cells on Wake Island, 35 to 240 ms, and all players stood still for so long, in the original too. It takes at most 1.5 ms of a tick now, as Reborn's own periodic save does. `BF_BOTS_GRID_AT_ONCE=1` copies it in one tick again |
| `0043-achievement-sound-off-the-frame` | 1 | The popup of an achievement read its sound from the disk inside a frame of the window, with the popups' lock in its hand. On a full PC that took 4.6 s. The game's own thread needs the lock at the next unlock, so the whole game stood still for 2.5 s. The original has the same code. The sound is read and played on a thread of its own now. `BF_DEV_SLOW_CHIME=<ms>` makes the file slow, for a test |
| `0044-hosted-server-beside-the-game` | 1 | Our game runs one step above normal priority while it draws, and Windows gave the server of a match hosted from the menu normal priority. On three cores that server got no processor: it stood still for up to 2.4 s, and 99% of its ticks came within 63 ms, against 24 ms in the original. Now it gets the class of the game beside it, never a higher one, and 99% come within 24 ms (`docs/r2d/layer.md`). The match's own setting still puts it below normal. The game's log says which class the server has and why. A server of its own, with no game that started it, is as before |
| `0045-guest-memory-file-name` | 1 | A server on Linux writes every five minutes what its memory holds, and looks for the file of the game's memory by the name that ReXGlue gives it. Ours has a name of its own, so that part of the line was missing. |
| `0050-settings-file-whole` | 1 | The settings file also holds the player's name, the key of their career and the code that brings a protected name back. It was emptied first and then written, so a full disk or a program that ended in between lost all of it, and a file that another program held at the start was taken for a missing one: a new player was made and written over it. It goes through `src/player_file.cpp` now: whole or as it was, and never over a file that could not be read. Each start keeps a copy of what it read (`<file>.before`): a file that a power cut left full of zeros, as an older version can have, is not taken for a new player |
| `0051-update-for-every-name` | 1 | The updater unpacks with Windows' `tar.exe`, which opens no path with a letter outside the system's code page. The path has the player's user name, so an update failed for one of Čapek, Дмитрий or 日本. `tar.exe` runs in the folder now and gets short names. The log says when it fails |
| `0052-game-at-a-drive-root` | 1 | The match's server gets the game's folder in quotes. A folder that ends in a backslash, `D:\`, took the closing quote and the rest of the options with it. Such backslashes count twice now |
| `0053-protected-folder` | 1 | The player's files lie beside the program. In Program Files, in a folder that Windows protects, or after one start as an administrator nothing can be written there, and at every end the settings, the career, the achievements and the shaders were lost without a word. `src/player_folder.cpp` tries it with a file, and takes a folder of the player's account where it fails. What the player had is taken along |
| `0054-squad-colour-search` | 1 | Four seconds into each level all of the game's memory is searched for the squad's colour. On Windows that was every committed page: all 512 MB of physical memory, three times. It took 4 s of a processor, gave memory to the 160 MB that the game never touches, and put 1.2 GB on top of what the diagnostics show. Reborn mended the same on Linux in November. It reads what the game holds now, once (`held_memory` in `src/memory.cpp`), and looks at a word's first byte before it compares |
| `0055-wheel-without-notches` | 1 | A touch pad and a wheel without notches send one notch in many small steps, and each counted as a whole one: the marked row ran on by eight. The steps are added up now (`WheelNotches` in `src/keyboard_mouse.cpp`). A wheel with notches does what it did |
| `0056-shortcut-keys-back` | 1 | Five taps on Shift, the sprint key, bring Windows' question about Sticky Keys up over the game, and it takes the keyboard. While the window has the keyboard that shortcut rests (`src/shortcut_keys.cpp`, called by the window). The patch gives it back when the game crashes and when a start fails, where no window can |
| `0057-settings-without-a-wait` | 3 | The settings are saved by a thread of their own now (`src/player_file.cpp`), so what the menu saved a moment ago may not be on the disk yet. The diagnostics read what was saved last. A failed start and the restart after an update wait until all of it is on the disk, 10 s at most. The program that starts next waits until this one has ended |
| `0058-a-disk-that-seeks` | 3 | On a hard disk several readers at once are slower than one after the other. The pictures of the keys and the level builder take turns with the other readers of a first start and read in large calls. On an SSD nobody waits for a turn |
| `0059-a-test-leaves-the-pc-alone` | 3 | A scripted run (`BF_DEV_SCRIPTED=1`) opens no dialog of the system, leaves Steam and its list alone, and opens no page in the browser. It stood on the screen of whoever used the PC |
| `0060-archives-as-far-as-needed` | 3 | An archive of the game was read and unpacked whole to take one picture or one height out of it: 101 MB for the 0.6 MB of a small map, two archives at every load of a level for its lamps and the height of its water, and 431 MB at the first start for the 1,130 shaders. It is read and unpacked as far as the last thing that is wanted now, by an unpacker of ours that takes three quarters of miniz's time (`src/unpack.cpp`). Wake Island Frozen and the pictures that only a match shows are made at the lowest priority: a first start has the shaders to make meanwhile |
| `0061-next-map-first` | 2 | The shader page of a first start waits for what the menu is drawn with alone; the rest is made behind it (`docs/r2d/platform.md`, "Speed"). A join from the menu waited for none of it, and one from the launcher for that of all four maps. Now the renderer hears which map comes, makes what that one is drawn with first, and every join and the tutorial wait until so little of it is left that the join itself takes longer. The tutorial counts as a map of its own: it is drawn with things that no match on Wake Island has |
| `0062-start-without-waits` | 4 | Every start stood still for 80 to 128 ms to measure for the log how long a `Sleep(1)` takes, three times before and three times after Windows' timer was set. The timer is set at once now and the length is measured beside the start. The first Vulkan instance of the process, 0.2 to 0.6 s, begins on a thread of its own while the start reads the player's settings (`ListGpusAhead`) |
| `0063-own-threads-alone` | 1 | A picture of 25 to 70 ms every 5 s of every match, on a PC with many programs open or with few processors: the log's health lines asked Windows for every thread of the PC (`CreateToolhelp32Snapshot`: 80 ms for 10,000 of them) to find the hundred that are the game's. Windows is asked for those alone now, 0.3 ms (`port/platform/core/own_threads.h`) |
| `0064-system-line-beside-the-start` | 1 | Every Play waited 0.1 s for the log's line about the PC, which has the card's name out of the run's log and opened that file while it was written. The line is made beside the start now |
| `0065-menu-music-beside-the-menus` | 1 | The menus stood still while their music was read, 38 MB of it, each time it begins: half a second from a hard disk. On a PC without a sound device it was read again at every picture. It is read on a thread of its own now, and a device that is not there is asked for again every 5 s |
| `0066-helpers-below-the-game` | 1 | On a PC with few processors, up to four pictures of 50 to 140 ms a moment after the player stands in the world of a level: the search for the squad's colour reads 380 MB of the game's memory at the same priority as the game's threads. It stands below them now, as do the sounds of the Christmas modes while they are read, and at a first start the making of Wake Island Frozen and of the achievements' chime |
| `0067-no-waits-behind-our-pages` | 1 | After Exit Game our menu came back ten seconds later, a fixed time, though the game's own menu is up and online again after one or two and says so. It comes back then. And before a level loads, and before the game's menu comes back from one, the menu fades to black for 0.67 s while nothing else is done. Behind one of our pages nobody sees that, and the fade is at its end at once. `bf_fast_hidden_menu = false` is the way back, for this and for 0028 |
| `0069-benchmark-results-kept` | 6 | A benchmark wrote its results at its very end, left its match for ten seconds and showed them then. A game that crashed or was closed on the way there had no results, or had them in a folder that nobody looks into. What is measured is written after every scene now, whole or not at all, and results whose page never came up are shown at the next start, once, with a line that says why (`benchmark.h`, `TakeUnseen`). And when the page opens by itself, presses in its first second do not count: an Escape of a player who could not wait closed the results after a tenth of a second |
| `0070-one-entry-for-a-player-who-comes-back` | 1 | A player who left a server and came back within 30 seconds brought it down for everybody. For that time the server has the player twice, and it gave the career to the old copy again every second. Each time the list of medals on the way got one more entry for the old copy, and when that copy left only the first entry went. The next look at the list, within a second, read freed memory. It came with the careers of 0.4.8.13, and the game of the release does it to its servers in the same way (three rejoins, three crashes, 24 Dec 2026). Now a career that comes again takes the place of the entry that is there. Only the server that a player hosts from our program has this mend; the network's own servers need it too. |
| `0071-overlays-left-out` | 4 | An overlay or a recorder of another program that breaks ended the game at its first pictures, at every start. After such an end the next start goes without them, the one after it with them again, and they stay off only when starts with them end early and starts without them do not (`start_guard.cpp`, `port/app/reborn_side/layers_reborn.cpp`). This patch is what the player sees of it: a box that names the programs and says what is missing meanwhile, with Use them again. The box is in the six languages of the menu |
| `0072-benchmark-names-what-was-drawn` | 2 | The benchmark's report named an upscaling mode that was chosen in the same session, with its drawn size, while the renderer drew the old size without any upscaler until the next start. It names the size that was drawn now, and says that the mode waits for a restart. A preset with a row changed after it is "High (changed)", not "High". And `results.json` keeps every setting that a preset has: SMAA, the upscaler's mode, AO, GI and the detail distance were missing, so a comparison did not say that two runs differed in them |
| `0073-the-players-own-soldier` | 2 | A player whose life began on a squad mate inside a vehicle, the first life or one after a death, could not go on: for as long as they sat there the deploy screen counted as open, and the mouse, the keys and Escape did nothing. The program of 0.4.8.14 does the same (24 Dec 2026, `play.md`). Reborn learned which soldier is the player's own only from a turn of its view, and in the seats of a gunner and a passenger none comes. So it had no soldier, or the dead one, whose memory other things used by then, and read out of it that nobody sits in a vehicle. The soldier is the one that the game's player object names now. `bf_soldier_of_player = false` brings the old way back. |
| `0074-memory-in-a-crash-report` | 1 | A crash report had the registers of the game's thread and not what they lead to, so a call through an object that was not there could not be explained (24 December 2026, one of 412 runs). Now the text shows the first words at each of those addresses, with whatever reads as text left out, and the memory dump holds the game's stack and what lies round them (`bf/reborn/crash_memory.h`). `BF_CRASH_MEMORY=all` keeps the game's whole memory, for our own test runs |
| `0075-one-list-of-draws` | 1 | The hook of the game's loop over a list of draws (0x825B8ED0) calls ours (`port/app/src/bind_library_list.cpp`), which does the same work on the host or hands the call to the game's own function (`BF_DRAW_LIST`). Reborn's change of a setting before the call stays |
| `0076-the-map-that-is-played` | 1 | The pause menu and its field report named the map that the player had joined for, as the server list had it. The name was wrong after every change of map, in 0.4.8.14 too, and when the list was behind. Now the level that is loaded says which map it is; the list only adds the name of a map made from it (Wake Island Frozen) or of a custom map. Found on 25 December 2026 in the pictures of a test |
| `0077-damaged-large-files-found` | 2 | The check of the program's files at the first start of a version read only those up to 4 MB, so a font, the bots' maps or the program itself with a wrong byte stayed as they were. It reads all 263 MB now: 2 s from memory, more from a slow disk. Its thread works in Windows' background mode meanwhile, so the game's own reads and threads go first. Who swapped a large file on purpose gets the original back once for each version, as with the small files. Who swapped a large file on purpose gets the original back once for each version, as with the small files before |
| `0078-benchmark-cues-without-a-file-each-frame` | 1 | In the benchmark's scene of destruction the file with the orders for the server was opened in every frame, whether a building was due or not, on the thread that the frame waits for. On a full PC one such opening took 431 ms (25 December 2026), and it counted in the slowest frames of a player's result. 0.4.8.14 does the same. Now the file is opened only when something is written, about once in a third of a second |
| `0079-no-message-box-without-a-screen` | 2 | On Linux without a screen, over SSH for example, a start that failed ended in a crash: SDL opens its message box and writes into the window that it did not get. Now it is asked first whether there is a screen (`bf/reborn/message_box.h`). If not, the words go to the terminal and the log, and the program ends with exit code 1. Servers never met it, since their manager starts them without a screen on purpose |
| `0080-texts-over-each-other-in-the-menu` | 3 | The menu's first page at 1920 x 1080: the EARLY PLAYTEST stamp lay over the version beside it, its two lines touched each other, in German the second one went over the edge of the screen, and "Noch nicht hinzugefügt" lay under "Ein Druck". Small text is drawn larger than its size says, so making it smaller by the ratio of the widths was not enough. The same in 0.4.8.14 |
| `0081-the-idle-list-counts-whole-entries` | 1 | About one start in 300 (measured on a ROG Ally) could join nothing, whatever the player picked: each join stood on its loading screen for 30 seconds and ended in the main menu, until the program was started again. The game's network library (DirtySDK) starts a thread that calls every entry of a list each 50 ms, and right after that adds the only entry there is, the pass through the sockets. It raised the count first and wrote the entry then, with no lock (`sub_824942D0`), and a pass between the two took the empty entry off the list for good. Now the count comes last. `bf_net_idle_whole=false` is the game's order, and `BF_DEV_IDLE_GAP=200` in a developers' build makes the gap 200 ms long, so that the game's order loses the entry every time. Our servers never start that library. 0.4.8.14 has the same code; 323 plain starts of it lost nothing (25 December 2026, `docs/r2d/layer.md`) |
| `0082-the-map-by-its-level` | 1 | On Iwo Jima the log, Discord and the pause menu named another map: Wake Island. `MapOfLevel` read the map from the names of the flags, and the airfield of Iwo Jima is named CQ_MP_BASE_WAKE_AIRFIELD. 0.4.8.14 does the same. Now the level that the game has loaded says it, for a variant or a custom map the level that it was made from. It is the source that 0076 already used first for the pause menu, so all of them agree |
| `0083-no-more-than-the-screen` | 1 | The frame limit is the smaller one of the player's and the screen's rate, where V-Sync is on and the driver does not wait for the screen (MAILBOX, `src/frame_beat.cpp`). 0.4.8.14 has no such limit: a handheld with V-Sync on and no frame limit drew twice what it showed |
| `0084-home-until-the-sign-in` | 1 | In the first start after an update Home stands over the shader page. Back from one of its pages, before the sign in was through, showed the game's old menu, and without servers it stayed there until the next start. Now Home stays |
| `0085-a-server-ends-with-its-game` | 1 | The server of a match that a player hosts from the menu waits for Windows' word that its game has ended (`src/gm_host.cpp`). A game whose thread the graphics driver never lets go gives no such word, so its server ran on with nobody in it. Now it asks for the exit code too, twice a second. 0.4.8.14 has the fault |
| `0086-an-old-file-that-is-held` | 3 | An update renames each file it replaces to `<name>.old`, and a program that runs, or one that ended and cannot leave, holds it there. The next update found the name taken, undid itself and told the player to close a program that they could not see. Now there are three names, `.old`, `.old2` and `.old3`, and every start clears away what is no longer held (`src/update_files.cpp`). 0.4.8.14 has the fault |
| `0087-the-notice-before-the-training` | 1 | Without a server the game's sign in fails every 16 s, and its notice (Retry or Cancel) opens over its menu. The menu driver answers it, but not once the training is picked. The game then loads nothing before the answer: our page said that it loads for some 10 s, then the player stood before a notice that they never asked for. Now Cancel goes for them. A pick meets that second about once in 35. By reading, 0.4.8.14 has the same fault |
| `0089-a-server-gives-memory-back` | 2 | A server on Linux says when it begins to load a map (`src/bots.cpp`, `src/server_rotation.cpp`), and 20 seconds later the memory that the load took goes back to the system, on a thread of its own. With at most two heaps of glibc (`port/reborn/src/main.cpp`) a server on a processor of 16 threads held 178 MB of its own after 29 changes of the map, and 1,765 before. `BF_GIVE_BACK=0` is the way back. The numbers 0087 and 0088 are free or not joined yet |
| `0090-a-benchmark-behind-a-card-that-stands` | 2 | When a call into the graphics driver does not come back, the picture stands and the game runs on behind it, for up to 30 s. The benchmark ran on too: it counted pictures that nobody saw, called the run complete, and took a results page behind the frozen picture for one that the player had read. Now no scene ends while the card stands, that page counts as unseen, and the next start shows the scenes that were measured before it. It goes with patch 0069; 0.4.8.14 loses the results of such a run |
| `0091-an-update-and-a-power-cut` | 2 | Windows writes a file seconds after a program did. A PC that loses its power in between, or is switched off by force, keeps files of the right size that are full of zeros. An update copied its files, renamed them and started the new program at once, and the check of all files in the first start read them from memory, noted "passed", and no later start looked again. Now the program and its libraries go to the disk before they take their names, and their names before the old copies go (`src/update_files.cpp`). All others go there before the check notes that it passed, on its own thread (`src/update.cpp`). On Linux the AppImage goes to the disk before it takes the old one's place. The work is `to_the_disk` and `name_to_the_disk` in `player_file.h`. A power cut was not played |
| `0092-an-install-and-a-power-cut` | 2 | The game is installed once, each block compared with its checksum while it is unpacked, and nobody looks at its files again. A PC whose power went a few seconds later kept an installed game with files full of zeros. Now each file goes to the disk before the next one, and `default.xex`, which says that the game is there, takes its name last (`src/game_install.cpp`, the package and the copy of a folder). A texture pack that the player imports goes there before its name too (`src/game_menu.cpp`). The players whose voices are muted are saved as the settings are, whole (`src/comms.cpp`). What a server still has to tell the backend about its players (`src/careers.cpp`) and Steam's list of the player's other games (`src/steam_shortcut.cpp`) go to the disk before their names. A map that the program builds, and a server's ranks and medals, are given to the game only when they are as they were built, whatever broke them: the game believes them and ends at a broken map (`src/xmas_frozen.cpp`, `src/custom_maps.cpp`, `src/level_variants.cpp`, `src/progression.cpp`, with `port/reborn/src/whole_files.cpp`). The archive of Wake Island Frozen is made when the program begins, and once more right after the first start has installed the game, not in the first loading of that map (`src/level_variants.cpp`). What the program makes itself, `user/cache`, is looked after by `port/reborn/src/cache_keeper.cpp`, by the list of names in `port/reborn/src/cache_list.cpp`, and needs no patch. A new picture there wants its name on that list |
| `0093-a-match-beside-a-vpn` | 1 | A match that this PC hosts gives its server an address of its own inside the PC, 127.0.0.11. Some VPNs let nothing pass there but 127.0.0.1, and what is sent is gone without an error: the server ran and nobody could join it, not even its host. Two sockets try the address before the server starts (`src/match_address.cpp`). When nothing comes back the server lives on 127.0.0.1, at port 1003 or at the next block of ports that is free (`BF_LOOPBACK_SHIFT`). `BF_DEV_LOOPBACK_CUT=1` plays such a VPN in a developer's build (`port/app/reborn_side/cut_loopback.cpp`) |
| `0094-words-for-a-broken-game` | 2 | An archive of the installed game that a dead PC or a bad disk broke has no error of its own: a black or a loading picture stood without an end, or the game fell on that map. When the game drew no picture for 20 s or stands in a load as long, without opening a file, or when the run before fell, the archives' own checksums are looked at behind the game, and only a wrong one brings the words that Reborn has for a disc that cannot be read (`port/reborn/src/game_files.cpp`). The patch tells of each picture of the game and of the game's folder |
| `0095-an-old-cache-once` | 2 | What a version without the keeper of `user/cache` left there may be broken since a power cut, and nothing says so: the letters, pictures and sounds of the menus were missing for good. The first start with it takes them aside before the program makes what is missing out of the installed game (`src/shader_prep.cpp`), and what could not be made comes back. Which files that are, and that nothing else is touched: `port/reborn/src/cache_list.cpp` |
| `0096-the-parts-of-a-start` | 1 | One start in many once stood for 13 seconds, and nothing in its log told why. Now every start names its parts (`src/bf1943_app.cpp`, and `title_app.cpp` of ours): one line with the seconds of each, and for a part over two seconds a line while it stands and one when it is over, with the processor's time, the disk's load, the read that is under way and the free memory. The work is `start_parts.cpp` |
| `0097-the-menus-rest` | 4 | Home and the main menu with the game behind them are drawn at the chosen frame rate, with Unlimited 300 times a second, however long nobody is there. With `bf_menu_rest_fps` they come 30 times a second after 10 s without input, as Reborn has it for Home before the game (TekRantGaming's yes, 26 December 2026; 0 is the way back). The first input ends the wait. Not while the game starts or loads, not on another page, not while a film or a notice plays (`resting_menu.h`) |
| `0098-the-pad-in-hand-on-linux` | 1 | With the button prompts on "auto" the menus and the game show the buttons of the controller in the player's hands. On Linux the release never looked, and a PlayStation's controller and the Steam Deck itself got an Xbox controller's letters. Now it goes by the controller that is touched, as SDL names it (`src/pads_sdl.cpp`, `pad_in_hand`). Steam's own made up controller counts as a Deck's only on a Deck, and the built in controls of another handheld keep the Xbox letters that stand on them, whatever its system shows. The way back: the row Button prompts (`src/game_menu.cpp`) |
| `0099-a-join-past-the-limit` | 1 | A join goes by the game's pictures: its talk with the server takes a step in each, some 60 of them from the click to the loading screen, whatever a picture takes. At the usual limit of 60 frames a second that was a second of every join, behind our page, where nobody sees them. There the limit is 240 now, but for a limit of the screen or of a minimised window. `bf_fast_hidden_menu` (0028) is the way back |
| `0100-the-chosen-folder` | 1 | A new player may choose a folder with an unpacked game on the first page, and the program uses it where it is. The server of their own match and of the benchmark was still sent to the folder of before, where there is no game, and ended after half a second, until the program was started again (`src/bf1943_app.cpp`; the original does the same). Now the folder is named once more when the setup has it |
| `0101-the-reborn-controller-input` | 5 | A setting `bf_controller_reborn`, on as the game comes: the right stick on foot is read for every picture and turned by our own rules, as the mouse's movement already is (`src/look.cpp`; the arithmetic is ours, `src/stick_look.cpp`). Off, the stick is the game's own as before. For both of them the speed while aiming has sliders of its own, one for sights and one for scopes, for the game cuts it to a quarter there and no slider reached that. The menu rows of all this, of the gyro, of the rumble in the trigger and of a DualSense's triggers, with their words in five languages. Its page is `docs/r2d/controller.md` |
| `0102-the-smoothing-once` | 1 | The smoothing of movement between the game's 30 ticks a second writes every moving model two or three times a picture, each time worked out anew from the same two ticks at the same moment. Now it is worked out once and only looked at after that, and nothing is written where it stands already. The same bits. `BF_AB_TREES_NOCACHE=1` works it out every time as before |
| `0110-the-view-distance` | 1 | "Detail distance" wrote one number of the game's, that of trees and bushes, from a thread that searched all of the game's memory, on Windows only (`src/frame_rate.cpp`). Now `src/view_distance.cpp` of ours writes it where the game reads it, with the numbers of all other parts of the world, on Linux too. It is told whether the shadow quality is Ultra, for the sun's shadows follow only then. The setting `bf_dev_lod_scale` went with the thread. `docs/r2d/view-distance.md` |
| `0111-the-view-distance-in-words` | 2 | The help of "Detail distance" says in all six languages what follows it now: the ground's shape and the grass too, and the sun's shadows with the shadow quality on Ultra. The cost it promised was measured when only trees and bushes followed (`src/game_menu.cpp`, `src/lang_strings.inc`). `docs/r2d/view-distance.md` |
| `0136-the-bots-walk` | 1 | The bots from the ground up: they see who stands before them, follow their way without circles, walk to a vehicle before they get in, shoot from every seat, man the fixed guns, play Capture the Flag and fly on Coral Sea. The code is in `include/bf/reborn/game/bots_*.inc`, the patch hooks it into `bots.cpp`. `BF_BOTS_OLD=all`, or single parts, brings back the old bots. `docs/r2d/bots.md` |
| `0137-bots-fly-coral-sea-text` | 1 | The custom match page says that bots fly on Coral Sea. It said they sit it out |
| `0138-a-map-change-right-after-a-join` | 1 | A server that changes its map within ten seconds of a join is noticed: our screen of the next map comes, and the weather and the names follow the new level |
| `0139-the-stats-notice-waits-for-the-menu` | 1 | The notice that this match's stats are not recorded, or later, comes when no menu page is open |
| `0140-the-loading-page-takes-120-pictures` | 1 | With no frame limit the loading page before the main menu was drawn 300 to 1000 times a second while the menu's beach loaded; 120 now |
| `0141-start-the-run-in-german` | 2 | The benchmark's button says START THE RUN. It shared its text with the button that founds a squad, so in five languages it said "found" |
| `0150-the-temporal-upscalers` | 3 | The rows of the temporal upscalers are back (`kTemporalUpscalers`), off by default and in no preset: AMD FSR 1 stays the standard. NVIDIA DLSS, AMD FSR 4, AMD FSR 3.1 and Intel XeSS, each only where its maker's own check says that it runs on this card. These rows, their quality and the rows of the spatial upscaler apply at once, also in a match. One that does not start goes back to the choice of before. Only when the driver refused the device that all of them need is a new start asked for. No TAA and no frame generation, which our renderer has not. A library that ends the program while it is asked is asked twice at most (`src/game_menu.cpp`, `src/game_menu_launcher.inc`, `src/lang_strings.inc`). `docs/r2d/temporal.md` |
| `0160-bots-and-the-flag` | 3 | Capture the Flag: what the bots must know of the round, for them to call on the server's thread (`ForBots`, `BotWantsTake`, `BotWantsDrop` in `ctf.h`), and the rule that a real team mate takes the flag off a bot with the use key (`src/ctf_rules.h`). Tested by `tests/ctf_rules.py`. `docs/r2d/ctf.md` |
| `0161-ctf-on-wake-and-iwo` | 5 | Capture the Flag on Wake Island and Iwo Jima with bases on land. Both levels give each team an aircraft carrier, and Reborn took any point fixed to a team as its base, so the flags stood on the decks. The points and vehicles of each island are a table now (`include/bf/reborn/ctf_places.h`), which `src/ctf_places.cpp` writes into the level's data as the points are made. Points that can still be taken keep their letters on every map. A real player near a team mate bot with the flag sees the prompt to take it. The way back: `--bf_ctf_places=false` on the server. Sources and reasons: `docs/r2d/ctf.md`. |
| `0162-ctf-in-custom-match` | 5 | Custom Match offers Capture the Flag on Wake Island and Iwo Jima too, and its help no longer speaks of airfields alone, in all six languages. |
| `0163-ctf-on-linux-and-its-name` | 10 | The search for a level's flags reads the game's memory on Linux too, so a server there plays Capture the Flag, and a player's game there puts up Guadalcanal's poles. A server that says so in its list entry (`match_mode`) is marked with the mode in the browser, and the joining screen names it. At the other team's base of Wake Island and Iwo Jima the game's crossed out flag is gone. For tests: `BF_DEV_CTF_BOT_CARRIES=1` or `2`, `BF_DEV_CTF_OWN_KEPT=1`. |
| `0164-the-row-of-one-or-two-flags` | 1 | The row of the flags that can be taken stands in the middle under the ticket bars, in Capture the Flag on Wake Island and Iwo Jima, where it holds one flag or two. |
| `0165-ctf-with-the-host-outside` | 1 | A server that is started with `--bf_match_mode=ctf` and whose host is a program of its own (`gmhost.py`, as in the server packages) writes the flags' state for that host and reads the players' drop and take keys from it. Before, only the Christmas event's Capture the Flag did, and nobody on such a server saw a flag. |
| `0170-the-graphics-page-as-one-list` | 3 | Display and Graphics with its sub pages are one page now, a list with marks at the left and a paper that explains the chosen row (`include/bf/reborn/menu/graphics_page.inc`). The rows are Reborn's own, so the settings are the same. The search and the other settings pages know of it, and Main menu background stands under Gameplay. `BF_FEATURES_GRAPHICS_PAGE=0` brings the old pages back. `docs/r2d/graphics-page.md` |
| `0171-the-words-of-the-settings-pages` | 3 | The translations for the other settings pages, which are one list each like the graphics page (`include/bf/reborn/menu/list_pages.inc`, player 2's in `second_player_page.inc`). See the page |
| `0180-the-new-first-start` | 15 | The first start is new: the language, the game's files, building the game, the soldier, voice chat, one box at a time in the middle (`include/bf/reborn/menu/setup_page.inc`), our loading pictures (`loading_page.inc`) while the presets are tried out in a battle (`preset_test.inc`), and the live beach only after that. A player who updates gets the test once and no questions. Reborn's own setup pages are left out with `#if 0`. How it works and what is proven: `docs/r2d/first-start.md`. |
| `0185-offline-with-bots-and-custom-match` | 7 | Two new pages under PLAY (docs/r2d/match-pages.md): Offline with Bots (`offline_page.inc`), five kinds of match that start with one press on this PC alone, and Custom Match (`custom_match_page.inc`) with the presets of the dedicated servers, a list for everything and one button each for online and LAN. A match hosted online is listed unless its host says no. |
| `0190-split-screen-for-up-to-four` | 1 | The words of the split screen for up to four players in the menu's other languages. The rest of it is ours and no patch: the page |
| `0191-split-screen-the-next-match` | 2 | In the second match of one sitting without internet the other players of a split screen sign in anew by themselves and follow player 1 |
| `0195-the-game-on-other-monitors` | 3 | The game goes to another monitor at once, and the cameras take the new shape of the picture while a match runs. The marks of capture the flag stay on the monitor with the menus. See the page |
| `0196-the-words-for-other-monitors` | 1 | The words of the row "Across all monitors" in the menu's other languages |
| `0200-the-christmas-event-on-this-pc` | 9 | The Christmas event runs in a match that this PC hosts, as on the official servers, at any time of the year. Offline with Bots starts it. See the page |
| `0205-skip-to-the-next-map` | 9 | An admin ends the match in the F9 panel, and the server goes on to its next map with all players and bots. The dedicated servers' host needs `patches/server/0002-skip-to-the-next-map.patch` for it. See the page, "Skip to the next map" |
| `0206-the-first-starts-drives` | 3 | The list of files that the first start shows to a controller begins with the drives of the PC on Windows, and leads back to them. It knew drive C alone. See the page |
| `0207-the-words-for-two-worlds` | 2 | Capture the Flag and Air Superiority start in the original game's world or in that of Reborn Operations from the page Offline with Bots (`include/bf/reborn/menu/offline_page.inc`): their words, and keys for LT and RT. See the page |
| `0208-the-first-rounds-time` | 1 | A match of one's own in Reborn Operations tells its loading screen the first round's time and map as soon as they are dealt. Before, it said Night Ops for five seconds, whatever was dealt, and the join kept that to its end |
| `0209-air-superiority-on-the-islands` | 14 | Air Superiority on Wake Island, Guadalcanal and Iwo Jima: a level of its own for each, built on the PC from the player's own files when a match first loads it, with the Coral Sea's two carriers for each team and one ring over the island. In the server's map list, Custom Match and Offline with Bots; the bots fly there. See the page |
| `0210-large-map` | 1 | A trial, for tests only: a level archive given by `BF_DEV_LEVEL_ARCHIVE` may bring a ground of its own beside it. With it the first large map, the three islands in one sea, was looked at. No player gets to it. See the page |
| `0211-large-conquest` | 1 | The mode Large Conquest: the three islands in one sea for 64 players, fourteen flags with letters, docks, boats and three carriers for each team, its place in the menus, the row of flags, the map picture, and bots that cross the water. See the page |
| `0212-fsr-3-from-4k-up` | 2 | The presets High and Ultra take AMD FSR 3.1 at Performance by themselves, with a picture from 4K up and on a card of its own with 8 GB, in the menus before a match and only once. Every other player stays on AMD FSR 1. See the page |
| `0213-models-that-boats-carry` | 1 | Once a frame, when the vehicles have their places for it, the models of Large Conquest's rowing boats and carrier are put where those are (`src/carried_models.cpp`). See the page |
| `0214-chat-credits-and-the-end-of-the-season` | 7 | TekRantGaming's list of 29 December 2026: the menus' Christmas look is off (`kChristmasMenus`, `kChristmasLight`), the page "Two ways to play" is out, the credits are a page of ours (`menu/credits_page.inc`), the bots of an offline match write in the chat only when the page's switch says so, and stick response begins at Precise. Their words in five languages |
| `0215-walking-maps-over-a-deep-sea` | 1 | The builder of the bots' walking maps looks 160 m under the water instead of 40. In Large Conquest it did not reach the bed far from the islands, and left the open sea and the water beside the carriers out of the map |
| `0216-view-is-always-edit` | 1 | View belongs to "Edit" on the soldier card. On the benchmark's results it copied the summary, which Menu does now |
| `0217-quick-play-goes-straight-in` | 3 | Quick Play joins the server with the most players that has room. The page with the cards Classic and Reborn Operations is gone |
| `0218-words-of-the-cards` | 1 | The words of the new loading cards, their tips, the notice and the four parts of the bar of a first start, and the page YOUR OLD STATS, in five more languages |
| `0219-the-sign-in-behind-the-first-start` | 1 | A press on a controller in the boxes of the first start no longer reaches the game's own sign in behind them, which could keep the preset test waiting for four minutes |
| `0220-dev-lost-boats` | 1 | Developer builds only: `BF_DEV_LOSE_BOATS=seconds` ends every boat of the level once and says where each boat lies and which way it looks, so that a test shows that lost boats come back |
| `0221-listener-of-the-ended` | 1 | A player who was killed in a vehicle that ended in the same tick no longer crashes the server at the next spawn, and a bot takes no other seat in a wreck |
| `0222-seventeen-flags` | 1 | Large Conquest has seventeen flags, A to Q: the letters P and Q, their places in the icon sheet, and the texts that name the number in all six languages |
| `0223-the-guns-of-vehicles` | 2 | The pilot of a bomber sees his bombs and how long until the next ones (`game/bomb_hud.inc`). The bots know where the barrel of a gun points (`vehicle_guns.h`) and take a bomber for a plane |
| `0224-dev-level-for-own-server` | 1 | Developer builds only: the server that the game starts for its own match takes the level of `BF_DEV_LEVEL_ARCHIVE` too |
| `0228-the-mouse-in-a-drivers-first-person` | 2 | In the first person view of a jeep, a landing boat or a passenger's seat the mouse turned the drawn picture all the way round and left it there, as it goes round the vehicle in the outside view. Now it turns the head as the controller's stick does, as far as the seat lets it (`src/seat_look.cpp`). A second after the mouse was last moved the head turns back ahead: `bf_vehicle_look_rest`, 0 for never. The outside view stays. `BF_SEAT_LOOK=0` is the way before |
| `0240-a-video-that-the-menu-drives` | 2 | A YouTube video in the menu can be driven by the menu: where it begins, play, jump, volume, captions, and where it is now, by the player's own official interface. Developer builds only: `BF_DEV_VIDEO_SHOTS=folder` writes the web view's own picture |
| `0241-extras` | 2 | EXTRAS on the main menu: its page, its keys and sounds, and the menu's music waits while a film or a piece of music plays there (docs/r2d/extras.md) |
| `0242-the-words-of-extras` | 1 | The words of EXTRAS in five languages, read from `include/bf/reborn/menu/extras_words.inc` |
| `0250-a-mode-for-each-round` | 6 | A server's rotation mixes the modes: `wake-ctf`, `guadalcanal-ctf` and `iwo-ctf` are Capture the Flag on any server, the server writes the mode of its round to `rotation_now.txt` before the level loads, and the players' games ask for it as they make their level |
| `0271-eleven-flags` | 1 | The texts that name the number of Large Conquest's flags, eleven since 30 December 2026, in all six languages |
| `0272-every-flag-to-spawn-at` | 4 | The deploy screen on Large Conquest: every flag of the player's side can be chosen with the mouse, the right stick, up and down on the pad and the arrow keys |
| `0273-bots-spread-first-view` | 2 | Bots of Large Conquest spread over the map, swim no further than a strait and drive a boat on when its driver is gone (`game/bots_spread.inc`). Whoever gets into the bomber sees it from behind first |
| `0274-flag-row` | 1 | The row of Large Conquest's flags stands in the middle under the tickets, and no line shows under a flag |
| `0275-who-is-offered-what` | 1 | AMD FSR 3.1 is offered before the first answer of AMD's library, NVIDIA NIS on NVIDIA's cards alone |
| `0276-the-passengers-view-and-gun` | 2 | A passenger who looks around in a moving vehicle: view and gun are the frame's own and go with the vehicle, none of them jumps against the other |
| `0277-spot-marks-in-one-go` | 1 | Reborn's own marker for a place in a level (F4, only where a test zip's settings switch it on): the numbers go on after a new start, the clipboard holds every spot since the start, and the line on the screen goes after some seconds |
| `0278-names-in-the-sand` | 1 | Reborn's drawing in the sand of Wake Island's beach was one; four more names lie there now, at the spots TekRantGaming marked, each in the design they chose, one with a code to scan. The strokes and places are in `include/bf/reborn/sand_names.inc`; the five are made beside the game's own work while the island loads |
| `0279-large-conquest-without-numbers-of-flags` | 1 | The words of Large Conquest's loading card and of its tips while joining, in six languages: made for 64 players and war on a large scale, with twice the tickets, and no number of flags any more |
| `0280-custom-match-without-a-number-of-flags` | 1 | The page Custom Match says 64 players and twice the tickets for Large Conquest, no number of flags, in all six languages |
| `0281-guadalcanals-flags-to-carry` | 1 | Capture the Flag on Guadalcanal has its poles again, at the bases and in a carrier's hands. The search for them looked at another of the three places where the game sees the same memory, since patch 0163 |
| `0282-your-own-weapon-beside-a-flag-carrier` | 1 | Capture the Flag: your own weapon stays in your hands while a team mate with the flag stands beside you. Your arms were taken for the carrier's, and the weapon was gone until the carrier was 3 m away |
| `0283-large-conquest-is-a-huge-new-map` | 1 | The words for Large Conquest in five more languages. TekRantGaming, 30 December 2026: "3 islands and 1 sea sounds bad", and there are more islands than three |
| `0284-the-plane-marker-stays-the-games` | 1 | The marker on enemy planes in a fighter's cockpit view is the game's own again. 0.4.9 kept four lettered flags of Large Conquest in its place of the icon sheet, so P P Q Q stood there on every map (report 184) |
| `0285-the-words-for-unbinding` | 1 | The words for unbinding a key in five more languages. The unbinding itself is in our settings pages (`list_pages.inc`) |
| `0286-a-single-flag-in-the-middle` | 1 | The one flag of Air Superiority stands in the middle under the tickets on all four maps. The game lays the row out for five flags and keeps the first at its place, so a single one hung to the left, on the Coral Sea too |
| `0287-the-words-of-the-settings` | 4 | The settings say in plain words what a player sees and what it costs (TekRantGaming, 31 December 2026). Reads our `settings_words.inc`, their five languages. The others are the F9 panel, the reasons why a row is grey, the page that asks for the device and three notes of the graphics page. All other texts are in our own menu pages |
| `0270-no-trusted-servers` | 1 | A community server that the server list marks as trusted is an ordinary community server in the game: no gold mark, no line above it, no box before the join, nothing in the menu's small server list. TekRantGaming's word, since all servers stand on one page |
| `0296-arran-levels` | 4 | The levels of the Isle of Arran, our own map for Conquest, Large Conquest and Rush, are made on the PC when a match first loads them. See the page |
| `0297-arran-in-the-rotation` | 2 | A server's map list knows the island in all three modes |
| `0298-arran-on-the-screen` | 3 | Its name, its map picture and its flags on the deploy screen and in the match |
| `0299-arran-in-the-menus` | 10 | Offline with Bots, Custom Match, Quick Play and the server browser know it, in all the menu's languages |
| `0300-arran-bots` | 2 | Bots there: tanks that got stuck start again, each side's fighters are flown in the whole round, who is on his way to a plane, a tank or a gun looks for no boat |
| `0301-the-free-camera-goes-where-a-file-says` | 1 | For tests: the free camera goes from place to place as a file says (`scripts/r2d/look_round.py`) |
| `0302-a-ray-over-the-walking-map-ends` | 2 | A bot's look along its walking map always ends. On very steep land it could go on for ever |
| `0303-a-script-drives-slower` | 1 | For tests: a script that drives a vehicle can brake before a turn |
| `0305-the-two-sides` | 4 | On the Isle of Arran the squads are British and German, and the iron sight of the MP40 has a place of its own. See the page |

The patches apply to the source that `build/source_pin.txt` names, and the build refuses another one. It also refuses a patch on a file
that it leaves out (`src/compat_files.tsv`, answered): nobody would compile that change, so it belongs in our own file.

## Reborn 0.4.8.7 (task T-0243)

What came with 0.4.8.7 and holds for 0.4.8.14 too. Choices made unattended:

- `src/compat` of Reborn 0.4.8.7 comes after our include roots: our layer answers SDK 0.10's names, and compat fills
  only what our layer does not. So far that is `compat/fmt/format.h`, which maps fmt onto std::format (0.4.8.7 has
  no fmt library). The build tool puts compat after our roots (T-0257).
- Each `.cpp` of compat: our layer answers its names, or it builds on our layer. The choice of each, and what is left,
  is in `src/compat_files.tsv`. All eight are answered: built on our layer they would need SDK 0.12's own headers, and
  they define what our layer defines (the settings registry, six settings, `kernel_state()`). The build leaves them
  out (T-0260).
- Our log (`bf/reborn/log.h`) formats with std::format, and `rex/logging.h` brings `<fmt/format.h>` as SDK 0.10's
  header did, since 0.4.8.7's files call fmt::format without an include of their own.
- The log takes Reborn's file filter (`SetLogFileFilter`, its privacy filter) with SDK 0.12's limits (K13): at most
  4096 characters at a time, the line at 65536. A failed rotation never ended our log (it reports no error).
  `DrainLogFile` takes the log's lock only when it is free.
- `BaseHeap` has SDK 0.12's `GetHeapBase`, `GetHeapSize`, `GetPageSize`, K10's `QueryRangeCommittedReadable` and the
  page counts of the diagnostics (`GetTotalPageCount`, `GetUnreservedPageCount`, `GetLargestUnreservedRun`,
  `GetCommittedPages`), each counted from `query_region_info` when asked. `Memory::space().GetTitlePages()` is every
  committed page of the heaps: our memory group keeps no count of the title's own pages as SDK 0.12 does.
- SDK 0.12 names on our layer: `ThreadState::GetContext`, `GetThreadID`, `GetAddressSpace`; `rex/filesystem/xdbf.h`
  (our title data reader, now given as an object); `UnlockTime` (the unlock time as SDK 0.10's number and as SDK
  0.12's optional);
  `rex::audio::NotifyGameMixerTick` (calls what `bf::reborn::set_mixer_tick` was given)
  and `RaiseAudioThreadPriority`; `SelfQuitCause::kSettingsFailed` (`kDataUnreadable` is ours, for patch 0020);
  `KernelThread::IsStopPending` and `CheckStop`
  (never a stop: the game's threads run until the process ends); `rex::cvar::ListFlags`, `ListFlagsByCategory` and
  the `bridge` calls; `Window::sdl_window`; `rex/version.h`. SDK 0.12's name of the table of functions is not given
  here: the game file check takes the name for generated code, so the build writes that header into its stage
  (T-0262), and our runtime answers `Compare` and `address` (T-0259).
- `rex::apu::diag` (`src/audio_diagnostics.cpp`): the sound's counters of Reborn's Settings > Diagnostics, with SDK
  0.12's summary lines in the log while they are on. The platform's sound output notes what happens
  (`port/app/reborn_side/audio_reborn.cpp`), and so does the decoder of the game's sounds.
- `vulkan_device` is 0.4.8.7's own now (`gpu_preference.cpp`) and left `shared_settings.cpp`.
  `bf_brightness` and `bf_gamma` stay there, since `compat/graphics_hooks.cpp` is left out.

- Reborn 0.4.8.7's app is a `rex::app::TitleApp` (`bf/reborn/title_app.h`, `src/title_app.cpp`). The program's
  entry (`src/main.cpp`) hands the command line to Reborn's own main (`REX_TITLE_APP_MAIN`), which reads its settings
  into the one registry and drives the app. The comment at the top of `src/title_app.cpp` says what each phase does.
  `src/app.cpp` has the log's settings and what the app holds once the runtime is set up.
- SDK 0.12's settings registry (`bf/reborn/settings_registry.h`) is a view of the one registry: an SDK 0.12 name goes
  through a table to our SDK 0.10 name (`app.user_root` is `user_data_root`), and the title layer is a new lowest
  source, `Source::kTitle`, under the config file, the environment and the command line. The settings SDK 0.10 never
  had are ours under their SDK 0.12 names: `ui.title`, `ui.driver` (none: no window), `gpu.driver` (null: nothing
  drawn; vulkan: bfnative with a line in the log), `app.log_root`, `hid.shared_pads`, `hid.drivers`; and, kept with
  nothing to do on our layer, `ui.achievement_toast`, `runtime.keep_guest_memory_at_exit`.
- The UI system (`bf/reborn/ui_system.h`) is our window, overlay and drawer, or none when headless. Its listeners get
  the window's close, minimise, restore and focus as SDK 0.12's events. The close button asks the app to end
  (`rex::app::RequestShutdown(0)`); Reborn's main then ends the process with no teardown, as before.
  `rex::ui::compat` (Reborn's window facade) reads it, so `compat/ui_compat.cpp` is answered.
- The title runtime (`bf/reborn/title_runtime.h`) is a view of our kernel state: its achievements as SDK 0.12's
  manager (a registration is a guard), the attach callbacks, and the debug output's category. Log categories
  (`bf/reborn/log_category.h`) get their setting `log.categories.<name>`, the level of that category's lines. The
  guest's debug text is the category `title`, so Reborn's setting hides it as under SDK 0.12.
- The GPU: `IGraphicsSystem` (`bf/reborn/graphics.h`) is one class for the app's choice of renderer and for the one that
  runs. The second is `rex::system::bfnative_graphics()`, null until our render layer gives its three answers with
  `bf::reborn::set_render_calls`, as Reborn's is before its driver runs. Of the old driver's table (K15) Reborn's code
  asks only for the GPU's signals and the wait for the next one. The gamma ramp takes the picture curve of
  `bf_brightness` and `bf_gamma`.
- `kPPCImageConfig` is SDK 0.12's name of the image the generated init file describes: here a reference to
  SDK 0.10's `PPCImageConfig`.
- The kernel state gives SDK 0.12's thread registry (the host's guest threads, for `dev_stacks.cpp`). Objects by
  handle, waits and sockets are not in the layer: the files of Reborn that asked for them (`net_trace.cpp`,
  `socket_fixes.cpp`, `socket_overlapped.cpp`, `kernel_fixes.cpp`) are not built, and the platform's groups do their
  work (`src/compat_files.tsv`).
- SDK 0.12's modules and drivers (`bf/reborn/module.h`, `bf/reborn/driver.h`, with `rex/module.h`, `rex/driver*.h`,
  `rex/hid/pad.h` and `rex/hid/input_driver.h`), for `dev_pad.cpp` of the developers' build. TitleApp connects and
  starts the modules the app registers (OnRegisterModules), in order, and stops them in the reverse order at its
  end. Our layer loads no module of its own and no DLL. `hid.drivers` (default `sdl3`, as SDK 0.12) lists the pad
  drivers in order: `sdl3` and `xinput` are our SDL pads, once; another name is a pad driver of a started module, read
  through an adapter of our input system (`src/input_module_pads.cpp`: the packet goes up by one at each change, from
  1, and the keystrokes come from the states as for our SDL pads). A name no module gives is logged and skipped, as
  SDK 0.12 does. The keyboard and mouse and the stand in pad are always there. So with BF_DEV_PAD set (Reborn sets
  `hid.drivers` to `devpad`) the game reads the scripted pad and no real one.
- Which pad feeds which of the game's four users is SDK 0.12's rule (`src/input.cpp`): a pad that Windows gave an
  XInput number keeps it, the others take the lowest free one, and a pad keeps its number while it is there. The game
  has one player, user 0. One thing is ours: with no pad 0 the lowest one feeds that player, where SDK 0.12 leaves
  them with no pad (Windows calls the only pad the second, or the first pad's battery is empty and a second one lies
  there). `hid.shared_pads` gives every pad to user 0. Reborn's app sets it on Linux. A user who gets a first
  controller or loses the last one is a line in the log and the notice XN_SYS_INPUTDEVICESCHANGED for the game, as
  SDK 0.12's XAM sends it. The stand in is nobody's controller. The packet number a user reads goes up by one when
  something changed, whichever device it was.
- What a pad says of itself (`GetDeviceCapabilities`): a gamepad always, and wireless by its connection alone. SDK 0.12
  also tells a wheel or a guitar, and calls a pad on a battery wireless. The game keeps the answer and reads only
  whether there is a pad (`sub_821C7E20`, `sub_821CB600`). `tests/layer_tests.cpp`, `test_sdl_pads`, plays the whole
  way from SDL to the game's read with pads that SDL makes up inside the test program.
- SDK 0.12's fatal signal hook (`bf/reborn/crash.h`, `src/crash_posix.cpp`, `rex/platform/exception_handler.h`), for
  Reborn's crash reports on Linux. The first `SetFatalSignalHook` puts our reporter on SIGSEGV, SIGILL, SIGBUS, SIGFPE
  and SIGABRT where their action is the default: it calls the hook once, drains the log for 0.5 s under a 15 s
  watchdog, then ends the process by the signal's default action. SDK 0.12 also writes a raw report of its own; our
  layer does not. Signal handlers have a stack of their own on the main thread and on each thread of the game
  (`bf/runtime/crash_room.h`), so a stack that ran over gives a report too.
- The keystrokes of a pad from its states moved out of `src/pads_sdl.cpp` into `src/pad_keystrokes.cpp` unchanged,
  for both.
- `rex::Error` takes SDK 0.12's category and code, `rex::Result` takes `std::unexpected(rex::Error(...))`, and
  `rex::Ok()` is there.
- The keyboard and mouse (K07) were already as 0.4.8.7 has them: on by default, a bare Shift or Control is a key, a
  held modifier does not stop the other keys, mouse buttons 3 to 5 (`MMB`, `MB4` or `Mouse4`, `MB5` or `Mouse5`). The
  binds keep their SDK 0.10 names (`keybind_a` and so on), which Reborn's code reads through the bridge; the settings
  registry also takes SDK 0.12's `hid.keybind_a` for them.

Every file compiled in each variant: on Windows and on Linux 166 of 166 in release, dev and all (VERIFIED,
5 Dec 2026).

## Reborn 0.4.8.12 (22 Dec 2026)

`docs/recomp-into-decomp.md` is the job, `docs/r2d/layer.md` what was done here, with its results. What is new on the
layer, each as SDK 0.12 with 0.4.8.12's changes behaves:

- **The log** (`src/log.cpp`): SDK 0.12's line (`2026-12-22 12:00:00.123 I core       t1234 text`), CRLF on Windows,
  the console with every line, the lines before the file opened written first, a writer thread for the file filter
  with a queue of 100000 lines, a level for each category, two older files kept. The settings `log.file_writer_thread`
  and `log.console`. The first is on by default since 24 December 2026, so that a dedicated server, which has no filter,
  writes its log beside its tick too.
- **The end from outside** (`src/stop_signals.cpp`): Ctrl+C, Ctrl+Break and the close of a console, SIGINT and SIGTERM on
  Linux end the program as its window's cross does, as SDK 0.12 has it. A hosted server is ended that way.
- **The keys and the mouse** (`src/keyboard_mouse.cpp`): Reborn takes the keys itself now. `SetPadFeed(false)` leaves
  the pad untouched by them, `HeldBindButtons` gives the buttons their binds would press, `KeysHeld` says whether a
  bind's keys are down.
- **The title's file system** (`bf/reborn/file_system.h`): `level_variants.cpp` mounts its cache of built levels. The
  mount goes through the host to the platform's files group. A name is taken once, without regard to case.
- **The count of page changes** (`bf/reborn/virtual_memory.h`): the platform's memory group counts each change that can
  take guest memory away, so that `game_fixes.cpp` can keep what it knows of a page.
- `DesktopPixelsAnyTime`, `TitleApp::GetInput`, the event of a close request, `SetThreadNiceFallback`,
  `bf::reborn::window_focused`.
- **The last words** (`bf/reborn/crash.h`, `src/crash.cpp`, 23 Dec 2026): when the program ends by `abort()`, or by a
  fault before `App::OnInit`, the player reads SDK 0.12's message on Windows, "bf1943 crashed. The log file has the
  details." Reborn's report is written before it (`patches/0018`). On Linux an exception that nobody caught leaves its
  text in the log. Each thread of the game keeps 64 KB of its stack for the report of a stack that ran over
  (`port/loader/start/src/guest_thread.cpp`).
- **The sound's settings** by both names: `apu.mono` is `audio_mono`, and so on. The mix itself is the platform's.
- **The end**: a quit runs Reborn's own `OnShutdown` (the summary, the exit note), stops the modules and ends the
  process with Reborn's exit code. The game's threads are not stopped one by one as SDK 0.12 does it.

`patches/0001` has one place more: `level_variants.cpp` asks for the original of `NtQueryFullAttributesFile` in
`rexruntime.dll`, a name that no DLL of 0.4.8.12 has. In Reborn itself that is a call of address 0 when the game asks
for such a file (GUESS that it never does in a normal run).

## Reborn 0.4.8.14 (24 Dec 2026)

0.4.8.13 and 0.4.8.14 brought the careers (`careers.cpp`, `career_book.cpp`, `progression.cpp`, `round_medals.cpp`,
`game_menu_career.inc`), bots that give their seats to players, and more. The generated game code stays the same: the
SDK, the manifest and the overrides did not change. Reborn's code asks our layer for no name it did not have: all 218
files of the variant dev compiled at once (VERIFIED). `docs/r2d/layer.md` has the results.

- All 24 patches stay. 0.4.8.14 does none of them itself. Only `0008-level-folder` says more than before (the table).
- Reborn's miniz packs the level archives. It is built with its own quick way for the lowest level and with our checksum
  (`src/checksum.cpp`): one level of 103 MB takes 0.75 to 1.4 s instead of 3.0 s on a busy PC, and its file has 58 MB
  instead of 56 (VERIFIED with both on the same archive, what comes out of it is the same byte for byte).
- `pgo_writer.cpp` belongs to a measuring build of Reborn's own (`BF_PGO_GENERATE`) and is not in our program.
- `compat/cvar_bridge.cpp` knows the sound device's setting by both names now (`audio_device`, `apu.device`). Our
  settings registry did already.
- The renderer's new settings have their place in `port/renderer/features/api/settings.cpp`, written by its
  `settings.py`. Who draws them: `docs/r2d/layer.md`.
