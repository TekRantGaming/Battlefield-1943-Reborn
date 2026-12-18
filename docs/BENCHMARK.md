# Benchmark

16 Dec 2026 · design for TekRantGaming's approval · branch `benchmark` (from local 0.4.8.12)

**Version 2, 17 and 18 Dec 2026** (the run as it is now; "As built, version 2" at the end). TekRantGaming, after the
first build: "The full benchmark takes 11 minutes to run. That's ridiculous ... a benchmark that covers classic and
reborn operations. We'll forget Christmas ... no longer than 2 to 3 minutes ... Stuff that stresses the game out ...
a full line of explosions ... close-ups of actual battles happening between bots ... rapid changes to test the time of
day, the fog density. All of our graphical settings all need to be toggled from low to high." Christmas is gone, the
run is one map loaded once, about 2.5 minutes, and Feature cost is optional (off by default). Sections below that
describe the first version's scenes say so.

**18 Dec 2026, the cameras.** TekRantGaming, on version 2: "you basically just stay in the exact same location for 99%
of the entire benchmark ... Move around the map. Go to different perspectives. Different viewpoints. Attach the camera
to a soldier. Attach the camera to a vehicle for a little bit." The view now changes every 7 to 12 s: over a US and a
Japanese soldier's shoulder, chasing a tank or a jeep, flybys over different parts of the island, high over it, in the
battle, the destruction; and in Reborn Operations a new world with each view.

**18 Dec 2026, the scripted assault.** TekRantGaming, on the cameras: "a tank looked like it was just driving into a
rock and soldiers were just standing on the edge of a cliff. We should come up with predefined paths that work properly
in these benchmarks ... We need coordinated, scripted battles." The soldier and vehicle shots now film a scripted
assault instead of whichever bot was nearest: a Sherman down a real road, five US soldiers on the road behind it, five
Japanese soldiers on the Allied bunker's edge, every shell, rocket and grenade at a set time and mark (below). And
"make sure that the ticket count isn't low, otherwise an alarm will constantly play": the match has 9999 tickets a
side and no time limit (checked: 100% left at the end of a run). And "during a benchmark there should be no controler
vibrations sent": none while it runs.

A permanent, built-in benchmark, started from the main menu. It runs the game through scripted, repeatable scenes
at the player's own graphics settings and reports how the PC copes. It does two jobs:

- **For players:** "what frame rate do my settings give?", with a live overlay while it runs and a results page at
  the end.
- **For us:** a fixed yardstick for comparing builds. The same scenes, the same timeline and a saved report that a
  later build's report can be compared with, scene by scene, with the run-to-run noise stated.

The design follows the 12 answers of 16 Dec 2026 ("use your recommendations"), listed at the end. It reuses what
the project already has (below) and the lessons of the King Kong benchmark.

## What it builds on

| Already here | Where | Today |
| --- | --- | --- |
| The game's own free camera flown on spline paths (orbit, flags, props, pan, spot) | `bf/src/bench_freecam.cpp` | developer builds only |
| Explosive props and buildings destroyed by the game's own damage path, on the server | `bf/src/bench_explode.cpp` | developer builds only |
| Graphics presets applied at start, a runner that measures and compares | `BF_BENCH_PRESET`, `tools/bench/bench.py` | developer builds only |
| Every frame's time at the game's swap, the frame-time ring | `bf/src/frame_stats.cpp` | every build |
| GPU time per frame and per render pass (about 40 passes) | renderer `FrameTimer`, `SectionTimers` | every build |
| CPU, GPU, VRAM, RAM, temperature and clock sampling | `bf/src/perf_overlay.cpp` (PDH, NVML) | every build |
| An offline match on this PC: own LAN backend, bots, chosen maps and mode | `StartPrivateMatch` (Custom Match) | every build |
| Level changes without restarting the game; maps with fixed times (`wake:night`) | `server_rotation.cpp` | every build |
| Live time of day and weather, snapped instead of eased | `world::Request`, `SnapWorld`, `ClearGroundWeather` | every build |
| CPU, GPU, driver, OS and RAM of the PC | `report.cpp` `GetSystem` | every build (string only) |

The developer pieces move into release code behind the benchmark's own switch, so players' builds run the same
code we test with. Nothing they do happens outside a benchmark run.

**King Kong's lessons, applied here:**

- Replaying recorded input drifted by 5 to 33% per chapter, because the AI and the physics are not deterministic.
  Here nothing replays input: the camera follows a timeline, and the events that matter are scripted.
- Most of the run-to-run variance came from other programs on the PC. Every scene records the CPU and GPU used
  outside the game and is marked **busy** above a threshold.
- One pass is a measurement; three passes with the median taken are a comparison. Each result says which it is.
- A scene settles for a few seconds before it is measured: the fade-in, streaming, the first sight of the place.

## How a run works

1. **Start.** Main menu, Benchmark. The player picks Full run or one section, and optionally 3 passes and the
   options below.
2. **Offline match.** The game hosts a private LAN match on this PC: loopback only, its own backend, unlisted, no
   internet, a 64-player server filled with 63 bots (version 2; the first version: 32 and 31). The server runs at below-normal priority, and its CPU time is
   reported separately, because a player's server is normally on another machine. Game sound stays on (it is part
   of the load); Discord shows "Running the benchmark"; no stats, awards or achievements are counted.
3. **Settings.** The player's graphics settings stay as they are, in every scene. The benchmark changes only these,
   and only for the run (never written to the settings file, restored at the end, even after a cancel or a crash
   on the next start):
   - The frame limit and vsync go off, so the run measures the PC. "Keep my frame limit" leaves them on (for
     checking stutter at a steady rate); the results say which.
   - The world: time of day, weather, storm, fog and snow, as each scene's script says. In a real match these are
     the server's, not the player's settings.
   - The HUD is hidden while the camera flies.
4. **Scenes.** The scenes run one after the other in one game session. The level changes through the server's
   rotation, so the game never restarts. Loading is not measured.
5. **Results.** The match closes, the results page opens, and the report is saved.

Cancel at any time with B, Esc or Back. Nothing is saved from a cancelled run, apart from a line in the log.

## Repeatability: how the same frames come back every run

| Source of change | What the benchmark does |
| --- | --- |
| Camera | A fixed timeline of spline paths and holds. Time runs on the wall clock, so a slow PC sees the same path with fewer frames. |
| Explosions, destroyed buildings | Scripted on the server through the game's own damage path, at fixed times and places on the camera's timeline. |
| The scripted assault | The same tank, road, marks, shots and times every run (above); only the bots' rifle fire is aimed live. |
| The battle (version 2) | Every bot goes for one flag and each side spawns at the spawn points on its side of it, so the fight is in the same place every run; the camera follows where it is hottest, read from the server. The fight itself is live AI (below). |
| The rest of the bots | Live AI, a fixed number, with a **fixed seed** (new `bf_bots_seed`, passed to the server) so they make the same choices from the same start. |
| The game's own randomness (particles, physics, sounds) | Not controllable. It moves the numbers a little; the median of 3 passes covers it. |
| Day and weather changes | Snapped at fixed times (`SnapWorld`), never the 25 s ease, so every pass draws the same sky. |
| Shaders built during the run | Counted (pipelines made in the measured time). A run that built shaders (the first after an update) is marked so in the results. |
| Other programs | Measured per scene; a busy scene is marked and left out of build comparisons. |

**Target:** on a quiet PC, two runs of the same build agree within 3% average FPS per scene and 2% overall. 1% lows
are noisier; the results report them but compare them with a wider margin (6%).

## The scenes (version 2)

One map, Guadalcanal (the jungle, the village, tanks and jeeps: the heaviest map for the processor), loaded once.
The three parts play in the same level one after the other; the first view settles 4 s, each next part 1 s.

| Part | Shots (seconds measured) |
| --- | --- |
| Settings, Potato to Ultra | The same still view over the battle at each preset's live settings: Potato, Low, Medium, High, Ultra, each 1 s to settle (not measured) and 3.5 s measured. Settings that need a restart (antialiasing mode, the upscalers, render scale, frame generation, HD textures) stay the player's. The player's own settings come back after it. Shown as its own rows; not in the whole run's figure. |
| Classic (the original world) | Flyover at speed 7 · Destruction 12 · In the battle 7 · The tank on the road 8 · With the squad 9 · Holding the bunker 9 · High over the island 7 |
| Reborn Operations (a world snapped in with each view) | Dawn, ground fog 7 (a flyby) · Fog rolling in 12 (a flyby over another part of the island, four steps from clear to thick fog, a new one every 3 s) · Night, over the battle 7 · Noon, overcast 8 (the tank on the road) · Dusk, rain 9 (with the squad) · Night battle, storm 9 (holding the bunker) |
| Feature cost (optional, off by default) | The night storm, the camera on one slow lap of the island's middle (972 m in about 190 s, 30 m over the highest ground near it: the Allied bunker, the village, the Axis bunker, the outpost, the hill), each feature in turn off 2 s, on 4 s, off 2 s, each after its settling time, as in the first version (below); the overlay says which feature and whether it is on or off. About 3 minutes more (scene version 2) |

- **The battle.** 63 bots, bolder than usual (`bf_bots_aggression` 0.8). The server takes the flag both sides' spawn
  points are nearest (Guadalcanal: the hill in the middle) and makes it every bot's flag; each side spawns at the
  level's soldier spawn points on its own side of it within 160 m (the flags' own points, whoever holds them, never
  the enemy's), and a bot on foot more than 150 m away has its life ended once to spawn there. From the bases (350 to
  400 m off) the two sides met only after two minutes; this way the fight is on by the time Classic starts. All the
  rest is the bots' own play: rifles, grenades, their kits' rockets, tanks and jeeps. Once a second the server writes
  where the fight is hottest (`hot.txt`: the bots fighting there, both sides near each other) and a place 24 m off and
  10 to 30 m over it with a clear view (the game's rays); "In the battle" films from there, eased, and
  "Night, over the battle" circles it.
- **Destruction.** The server lists the level's buildings with health (10 s into the level, once it has streamed in)
  and takes the densest row (the building with the most others within 90 m, up to 12, ordered along the row). One
  falls every 0.9 s from 1 s into the shot, and the explosive props within 40 m of them (up to 24) go off two at a time
  with the falls, while the camera glides along the row. Guadalcanal: a row of 12 buildings, 123 m long, every run.
- **The scripted assault** (`bf/src/benchmark_script.h`, the stage both sides read; the server's part in `bots.cpp`,
  the camera's in `benchmark.cpp`). Guadalcanal's dirt road from the US base's Sherman south to the Allied bunker,
  its centreline every 4 m as `tools/bench/road_route.py` finds it in the level's own ground material map ("Dirt") and
  heights: 260 m, 3 to 5 m to the road's edge.
  - **The tank.** As the round starts a US bot takes the base's Sherman (the game's seat call reaches it from
    anywhere) and drives it down the road, out of the base, to its park: 172 m along, on the valley's flat floor,
    facing down the road. It, and its driver, take no damage all match. At the cue it drives on at 4 m/s up the valley
    to 230 m, under the bunker (pure pursuit on the road 9 m ahead, its speed held to the plan), its gun on the next
    mark from 4 s before each shell's time: the bunker's propane tanks and explosive oil drums, then its sandbags (7,
    12, 17, 23 and 27 s). After the assault it turns round, drives back to its park and turns there to face down the
    road again (a full steer swings the Sherman round in a short arc; it may drift up to 10 m along the road doing
    so).
  - **The soldiers.** At the cue five US and five Japanese bots are cast (the same ones each time while they are free;
    never one in a vehicle). Each one's life is ended and it spawns again on its own mark, with its part's class (the
    US anti-tank man an Infantry kit's bazooka, the rifle grenadier a Rifleman's): the US squad on the road behind the
    tank, the Japanese on the bunker's edge 12 m over the valley, each with a clear line (the heights' own rays) to
    the tank's stop and the squad. The game's spawn takes the first free one of the spawn point's own spots, or the
    spawn point's transform when it has none: for the call the spots look empty and the transform holds the mark, both
    put back after it (moving the spawn point with its own set-transform call moved nothing it spawns at). The
    squad follows the tank on the road (7 to 15 m behind it, 1.5 m either side), takes cover behind it once it stops,
    and its two riflemen push up the road at 20 s; the Japanese hold their marks. Rifles fire in bursts, each on its
    own beat; the rockets, rifle grenades and grenades at set times and marks, aimed with their arcs (9 in all). They
    take no damage while it plays (29 s); then they go back to the bots' own play.
  - **The cue.** The player's game writes `cue.txt` (`assault <n>`, a new n each time) in the benchmark's folder 2 s
    before the first assault shot; the server reads it four times a second. While it plays the server writes
    `actors.txt` ten times a second (`t <s>`, then `tank`, `us <k>` and `jp <k>` with x y z), and the camera
    matches each to the game's own list of players (within 8 m; for the tank, the player seated in it), eased.
  - **The three views.** The tank on the road: from the road 11 m behind it, 4.2 m up, looking down the road past it.
    With the squad: 3.4 m behind and 2 m over a rifleman's right shoulder, along the road. Holding the bunker: 2.6 m
    behind and 3.3 m over a defender, down at the tank over the bunker's parapet.
  - **Timing.** Classic plays it after the flyover, the destruction and the battle, so the tank is parked by then
    (from the level's start: the take in about 15 s, the park about 35 s later); Reborn after three views and Classic's
    last, so the tank is back at its park and facing down the road again (about 25 s after the assault). In a Classic
    only run (`--bf_benchmark=classic`) the cue can come before the tank is parked: it then starts from where it is,
    the squad spawning behind it.
- **Flybys** start at different points of the low loop through the flags (each shot its own share of it), so each shows
  another part of the island.
- **The settings ladder goes first** so the battle forms while it plays. Its view glides slowly round the battle's flag
  in one movement over the whole ladder (2 degrees a second, 45 degrees in its 22.5 s), each preset on the next stretch
  of it (18 Dec 2026: replaying the same glide for each preset looked like a camera jumping back five times, the first
  thing a Full run shows). Until the server lays the firefight (about 1 s in) it circles the capture points' middle,
  then eases over 3 s to circle the firefight.

### The first version's scenes (16 and 17 Dec 2026, replaced)

Each scene lasts about 75 s: 5 s settling, then about 70 s measured, made of **shots** (a camera move with its
events). Results are kept per run, per section, per scene and per shot, so a slowdown can be traced to one shot.

### Classic (the original look: no time of day, no weather system)

| Scene | Shots |
| --- | --- |
| Wake Island | High orbit over the island and the carriers · low flyby through the flags · close-up of a firefight at the airfield (staged bots) · tank shelling a building until it falls · fuel drums going off |
| Guadalcanal | High orbit (jungle, the heaviest map for the processor) · low flyby along the beach and the village · close-up of a firefight in the trees · tank and building · props |

### Reborn Operations (every enhancement, day to night, all weather)

The world changes on a fixed timeline inside each scene, so every point where the picture can fall away is seen:

| Scene | Shots, each with its world |
| --- | --- |
| Guadalcanal | Dawn, clear, ground fog in the valleys · noon, overcast, wind · dusk, rain, wet ground and rain on the lens · night, full storm, lightning, lamps and their glow, lens flare |
| Iwo Jima | Morning, fair, sun rays over the beach · afternoon, heavy cloud, distance fog · dusk, storm building · night, rain and fog, flares and fire from the fighting |

Close-ups (staged bots, tank and building, props) are spread through both scenes as in Classic, so effects are
drawn in each kind of light.

### Christmas (permanent, whether the event is on or not)

| Scene | Shots |
| --- | --- |
| Wake Island Frozen | The frozen lagoon, falling and lying snow, the bulbs as lights, decorations · the boss fight, started at a fixed stage |
| Coral Sea, Santa's Air Raid | Many planes in the air, flak, presents, the carriers in snow |

The Christmas look and modes come today only from the official event server. The benchmark gets its own local
path: it turns the look on in its own match, starts each mode through the local server's mode file, and feeds the
mode's state to the game from the server's state file on this PC. This path works only inside a benchmark run;
real matches are unchanged.

### Feature cost (optional, on by default)

A still camera on fixed views of the Guadalcanal night storm (where every effect is on screen). Each enhancement is
turned off, then back on, in turn: 1 s to settle after each switch, then 3 s measured. The result is a table of
what each one costs on this PC, in GPU milliseconds and in FPS.

Covered: ambient occlusion, global illumination, shadow quality, soft shadows, reflections, sun rays, fast clouds,
antialiasing, MSAA, the temporal upscaler (off against the player's choice), sharpness, motion blur, lens flare,
lamp glow, rain on the lens, wet ground, ground fog, distance fog, clouds. Settings that need a restart (render
scale, frame generation, spatial upscaler on or off) are listed as not measured.

### Length

Version 2: about 2 min 15 s from the level's first view to the report, about 2.5 minutes from pressing Start (the
match's start and the level's loading included); Feature cost adds about 3 minutes.

The first version:

| Part | Measured | With loading |
| --- | --- | --- |
| Classic | 2 x 70 s | about 3 min |
| Reborn Operations | 2 x 90 s | about 4 min |
| Christmas | 2 x 70 s | about 3 min |
| Feature cost | about 100 s | about 2 min |
| Full run, 1 pass | | about 12 min |

3 passes run the whole timeline three times in a row (about 35 min); the level changes and loading repeat as in pass 1.

## The benchmark page

Under the new UI (light glass), reached from a new **Benchmark** row on Home, between Achievements and Settings.

- What it does, in two lines, and the player's current preset, resolution and upscaler ("runs at your settings").
- **Full run** (primary) or one section: Classic, Reborn Operations, Settings, Feature cost (version 2; Christmas is
  gone).
- Options: Passes 1 or 3 · Feature cost on/off (off by default since version 2) · Keep my frame limit.
- Estimated time. **Start.** **Last results** (the newest saved report). **Back.**
- Works with a controller, keyboard and mouse, like the other pages.

## The overlay

A small dark-glass panel at the top left, over the 3D view, during the run:

- Section, scene and shot, with progress (scene 3 of 7, a bar for the whole run).
- Current FPS, average so far, 1% low so far.
- A scrolling frame-time graph of the last 240 frames, with the 16.7 and 33.3 ms lines.
- "Busy PC" when other programs take CPU or GPU.
- F2 hides it (as the performance metrics overlay), B / Esc cancels.

Its cost is measured (overlay on against off on the feature-cost view) and stated in this document. The frame data
goes through a lock-free queue; the panel only reads it, and nothing sorts or writes files while frames are
measured.

## The results page

- **Summary wells:** average FPS, 1% low, 0.1% low, stutters (frames over 50 ms), with the confidence label
  (High, Medium, Low, or One pass).
- **Scenes:** one row per scene (shots on a press), with average, 1% low, 0.1% low, p99 frame time, GPU ms and
  whether the GPU or the processor was the limit.
- **Frame-time graph** of the whole run, scenes marked along it, stutters kept (peak per bucket).
- **Feature cost** table.
- **This PC:** CPU, GPU, driver, RAM, OS, graphics API, resolutions (output, render, upscaler), settings, version
  and commit.
- **Compare with an earlier run:** pick a saved report. Per scene: the difference in average FPS and 1% low, marked
  **faster**, **slower** or **within noise**. Noise is the larger of the two runs' spread (3 passes) or 3%. A
  warning shows when the PC, the settings or the scene versions differ.
- **Upscaler advice (D1005, 17 Dec 2026):** under the summary, one line when the run's temporal upscaler (FSR 3.1,
  DLSS or XeSS below the output's size) could not raise the frame rate on this PC: in at least half of the scenes timed
  on the GPU (two at least), the GPU would still not be the limit at the full size (its frame time, half of it taken
  as growing with the pixels, under 85% of the frame time). The same line goes into `results.txt`. It is advice only:
  TekRantGaming's decision 1 (17 Dec 2026) keeps the player's upscaler, never switched for them. It errs towards
  silence: a lightly loaded NVIDIA card lowers its clocks (perf-win d4_check: 1370 against 2820 MHz), which lengthens
  its GPU time, so some light runs get no line. `benchmark::AdviseUpscaler`, tested in `bf/tests/benchmark_tests.cpp`.
- Buttons: Run again · Open folder · Copy summary · Back.

## The saved report

`user\benchmarks\<yyyymmdd-hhmmss>\`:

| File | Contents |
| --- | --- |
| `results.txt` | The results page as text: easy to read, to paste in Discord or a GitHub issue |
| `results.json` | Everything, for comparing: schema version, build (version, commit, dirty, dev or release), the PC, every setting, run options, and per pass/section/scene/shot the figures below plus the busy readings |
| `frames.csv` | Every frame: pass, scene, shot, time, frame ms (and GPU ms where the renderer has it) |
| `frame-times.svg` | The graph |

Figures for each scope: frames, seconds, average FPS, 1% and 0.1% low (the average of the slowest 1% and 0.1% of
frame times, as FPS), p50, p95, p99 and worst frame time, stutters over 50 ms, GPU ms by render pass, game and
render thread CPU, process CPU, other programs' CPU and GPU, VRAM, GPU clock and temperature, pipelines built.

Every scene and shot has a stable id (`reborn.guadalcanal.night_storm`) and a version. When a scene's script
changes its version goes up, and a comparison shows that scene as "changed, not comparable" instead of a false
regression.

Nothing is uploaded.

## Running it

### From the menu

Main menu > **Benchmark**. Choose the run (Full run, or one section: Classic, Reborn Operations, Settings, Feature
cost), the passes (1, quicker; 3, steadier figures, each the median of three), Feature cost on or off (only for a
Full run), and the frame limit (off for the run, or keep yours). **Start**: the game starts its own match on this PC
and plays the run by itself. B, Esc or Back cancels at any time; opening the pause menu cancels too. F2 hides or shows
the overlay. At the end the results page opens: **X** compares with an earlier report (each press the next one),
**Y** opens the report's folder, **Back** copies a text summary, **A** runs it again. **Last results** on the
Benchmark page opens the newest saved report. Nothing is uploaded.

Leave other programs closed while it runs. The report says when another program used the processor or graphics card
(more than 30% CPU or 15% GPU on average, or bursts adding up to 3 s or more in a scene) and marks those figures busy.

### From a command line or a script (unattended)

Every switch is a command-line flag, never saved in the settings file:

| Flag | Meaning |
| --- | --- |
| `--bf_benchmark=full\|classic\|reborn\|settings\|features` | Start that run as soon as the menu (or the launcher) is ready |
| `--bf_benchmark_passes=3` | 1 to 5 passes (default 1); Feature cost plays once, in the last pass |
| `--bf_benchmark_features=true` | A Full run with Feature cost (default false since version 2; about 3 minutes more) |
| `--bf_benchmark_keep_limit=true` | Keep the player's frame limit and VSync (default: off for the run) |
| `--bf_benchmark_quit=true` | Quit the game once the report is written (also when the run cannot start) |
| `--bf_benchmark_out=<folder>` | Write the report there instead of `<user folder>/benchmarks/<time>` |
| `--fullscreen=false --window_start=background` | A window that opens behind everything without focus (the SDK copy's option), for runs beside other work |

Example, a 3 pass full run in a background window that quits by itself (PowerShell, from the game's folder):

```powershell
.\bf1943.exe --bf_benchmark=full --bf_benchmark_passes=3 --bf_benchmark_quit=true --bf_benchmark_out="D:\bench\run1" --fullscreen=false --window_start=background
```

On Linux the same flags follow the AppImage (`./BF1943-Reborn-linux-x86_64.AppImage --bf_benchmark=full ...`). A developer build
(`bf-dev`) also needs `--native_x_renderer=true --bf_engine_d3d_path=true --bf_discord_status=false`, as every dev test
run. `tools/run_game.ps1 -GameArgs '--bf_benchmark=full', ...` runs it in the test harness (own user folder, log,
screenshots at given seconds); the run's log lines all start `BF benchmark:`.

The game's exit code is not the result: read the report. A script waits for the process to end (with
`--bf_benchmark_quit=true`) and then reads `results.json`. A run that could not start writes no report and logs
`BF benchmark: the command line's run did not start: <why>`.

Bots and the match: the run hosts a LAN private match on this PC (TCP 18241 and the game's usual ports, loopback,
unlisted, 63 bots, `--bf_bots_seed=1943`, `--bf_bots_aggression=0.8`). Close any server running on the same PC first, or the run says so and stops.

### The report

`<user folder>/benchmarks/<yyyymmdd-hhmmss>/` (the folder that holds the game's settings; `--user_data_root` moves it):

| File | What |
| --- | --- |
| `results.json` | Everything, schema 1: the build (version, commit, dev or release), the PC (CPU, GPU, driver, RAM, OS, API), the picture (resolutions, upscaler, preset, frame limit, every graphics setting), the options, each pass's scopes (whole run > section > scene > shot: frames, average FPS, 1% and 0.1% low, p50/p95/p99, worst frame, stutters over 50 ms; counters: GPU ms a frame and by pass, CPU of the game, its server and other programs, GPU load, VRAM, RAM, GPU clock and temperature, busy bursts, pipelines built; the limit, GPU or CPU), the summaries (medians over the passes, spread, confidence, busy), the feature costs, notes |
| `results.txt` | The same as a readable table |
| `frames.csv` | Every measured frame: `pass,scene,shot,seconds,frame_ms` |
| `frame-times.svg` | The frame time graph of pass 1, scenes marked |

Scope ids are stable across builds (`reborn.guadalcanal.night_battle`, `settings.guadalcanal.ultra`); each scene carries a version that goes up when its
script changes, so a comparison never sets a changed scene against an old one.

### Comparing two reports

```powershell
python tools/bench/compare.py <report A> <report B>
python tools/bench/compare.py <A> <B> --json
python tools/bench/compare.py <A> <B> --fail-slower 5
```

A report is its folder or its `results.json`. Each scope gets A's and B's average FPS, the change, the noise margin
(3%, or the reports' own spread when wider; 6% for 1% lows) and a verdict: faster, slower, within_noise, busy (either
run was busy there: not compared), changed (the scene's version differs) or missing (not measured in one of them). `--fail-slower 5` exits 1
when any scope (the run, a section, a scene or a shot) is slower beyond noise by 5% or more. The results page's X does
the same comparison in the game.

For an optimisation, compare 3 pass runs of the two builds, on a quiet PC, at the same settings and resolution, and
look at the scene and shot that moved. A single pass is fine for a first look.

## For builds and automation

- `--bf_benchmark=full|classic|reborn|settings|features`, `--bf_benchmark_passes=3`, `--bf_benchmark_quit=true`
  (exit when done), `--bf_benchmark_out=<folder>`. Never saved in the settings file.
- `tools/bench/compare.py <A> <B> [--json] [--fail-slower PCT]`: two reports (their folders or results.json), the
  same comparison as the results page, as a table, with the noise margins. `--fail-slower 5` exits 1 when a scope is
  5% or more slower beyond noise, for a build gate.
- `tools/bench/bench.py` stays for developer measurements (presets, explosions on a timer, stutter hunts).

## Platforms

Windows and Linux, the same code. Steam Deck shares the Ally's path.

As built (17 Dec 2026): run and checked on Windows (this PC, a developer build). Linux: the Release build (no
developer tools, the Ubuntu 22.04 root, glibc 2.35) compiles and links with the benchmark in it; no run on Linux
yet, the ROG Ally's first run is the next check. On Linux the readings come from /proc (processors, memory) and the
amdgpu driver's files (GPU load, clock, temperature, video memory: the Ally has them; NVIDIA and Intel leave the GPU
counters empty). The game's own share of the GPU is not read there, so a report on Linux can mark a scene busy for
the processor but not for the graphics card. "Open folder" opens the folder with the desktop's own handler (the game's OpenUrl).

## What changes in the code

| Piece | Where |
| --- | --- |
| Benchmark controller: run state, scene timeline, overrides and restore, level changes | new `bf/src/benchmark.cpp` / `.h` |
| Scene and shot definitions: camera paths, world states, cues | new `bf/src/benchmark_scenes.cpp` |
| Measuring: frames from the swap hook, counters, busy detection, statistics | new `bf/src/benchmark_measure.cpp` / `.h`, hooks in `frame_stats.cpp` |
| Report writing and reading, comparison | new `bf/src/benchmark_report.cpp` / `.h` |
| Menu page, overlay, results and compare pages | new `bf/src/game_menu_benchmark.inc`, a row in `game_menu_home.inc` |
| Camera paths in release builds | the path code of `bench_freecam.cpp` moved out of the developer guard |
| Destruction in release builds | `bench_explode.cpp`'s damage path, driven by the benchmark's cue file |
| Staged bots, bots' seed | `bots.cpp` (server), switches passed by `private_match.cpp` |
| Christmas in the benchmark | the local look and mode path, gated on a benchmark match |
| Translations | every new text through `TR()`, all six languages (`tools/lang_tool.py`) |
| Offline tests | the statistics, report reading, comparison and noise rules, in `bf/tests` |

The client tells its own server what to do through files in the match's folder on this PC (as the explosion
trigger and the Christmas mode files do today), so there is no new network message, and nothing a real server
listens to changes.

## Order of work and proof

Each step is shown working in the game before the next, with evidence in `Recomp\benchmark\shots` (never in git):

1. Measuring, report and results page on a simple run (one Classic scene, camera only). Two runs agree.
2. The whole Classic section: staged bots, tank and building, props, Guadalcanal, the level change.
3. Reborn Operations: the world timeline.
4. Christmas: the local look and modes.
5. Feature cost, the overlay's measured cost, compare page and `compare.py`.
6. Repeatability: two full runs of the same build on a quiet PC (other load checked first), the spread per scene
   reported; a run on the Ally.

**Risks:** staged bots are new behaviour in the bots' code (if a bot cannot be held reliably, those close-ups fall
back to live bots plus scripted explosions, and the report says so). The Christmas boss's stages need a fixed
starting point that may take some digging. The local server shares the PC's processor; its share is reported, not
hidden.

## The answers of 16 Dec 2026

1. Fixed camera timeline, scripted destruction and tank fire, staged bots for close-ups, seeded live bots elsewhere.
2. Classic: Wake Island + Guadalcanal. Reborn Operations: Guadalcanal + Iwo Jima. Christmas: Wake Frozen with the
   boss + Coral Sea Air Raid.
3. About 60-70 s measured per scene, about 12 minutes; Full run or one section; 3 passes for build comparisons with
   a confidence label.
4. The player's settings stay theirs; the benchmark drives the world. Feature cost section, on by default.
5. Day-to-night and weather timeline, snapped.
6. Frame limit and vsync off for the run, with "Keep my frame limit".
7. Christmas permanent, through a benchmark-only local path.
8. Offline LAN match on this PC, 32 players with bots, sound on.
9. Full statistics per scene; report in `user\benchmarks\`.
10. Compare page, `--bf_benchmark`, `tools/bench/compare.py`.
11. New-UI overlay, F2 hides, B / Esc cancels.
12. Windows and Linux, checked on the Ally.

## As built (17 Dec 2026, the first version)

What the first build did, where it differs from the plan above, and what it measured.

### The run

| Section | Scenes and shots (seconds measured) |
| --- | --- |
| Classic | Wake Island and Guadalcanal, 85 s each: Flyover 15 · Low flyby 20 · Close-up 20 · Building falls 15 · Explosions 15 |
| Reborn Operations | Guadalcanal: Dawn, ground fog 22 · Noon, overcast 23 · Dusk, rain 22 · Night, storm 23. Iwo Jima: Morning, fair · Afternoon, heavy cloud · Dusk, storm building · Night, rain and fog (the same lengths) |
| Christmas | Wake Island Frozen, 80 s: The frozen lagoon 20 · Snowfall 20 · Close-up in the snow 15 · The boss rises 25. Santa's Air Raid (Coral Sea), 70 s: The carriers in the snow 20 · Chasing a cracker 25 · Through the presents 25 |
| Feature cost | Guadalcanal, the night storm, a still view: each feature off 2 s, on 4 s, off 2 s, each after its settling time (1 s; shadow quality 1.5 s; MSAA 3 s; the world's three 2 s); about 3 min |

A Full run of 1 pass took 13 minutes with Feature cost on this PC, from the start to the report (about 10 without).

- **Firefight close-ups.** Staged bots take marks around a capture point the server chooses (the nearest pair of the
  two teams' land spawn points when the level has one, else a capture point between the first bots), and a bot more than 60 m from
  its mark is respawned once at the spawn nearest it. On Wake Island the bots often reach their marks after the
  close-up has passed: the shot then shows the flag and its surroundings without the fight.
- **Building falls.** The server lists the level's buildings with health and brings down the one nearest the
  explosive props' cluster (within 150 m) 3 s into the shot, through the game's own damage path. Guadalcanal: 77
  listed, a house next to the props falls every run. Wake Island: none near the cluster, so the shot films the props.
- **Tank fire: not built.** The plan's staged tank shelling the building was left out; the building is brought down
  directly instead, so the destruction and its cost are measured, but no tank or shells are in the shot.
- **Christmas.** The local path of the plan: the run writes the modes' switch files (`frozen_mode.txt`,
  `event_mode.txt` with `boss 1` and `match_seconds 60`, `coral_mode.txt`) into its own server's folder, turns the
  Christmas look on for its own match only (`benchmark::ChristmasScene`, comms.cpp), and gives the game the modes'
  state from the server's state files ten times a second, as an event server's messages would. The boss wakes 60 s
  into the round and rises during "The boss rises"; "Chasing a cracker" follows one of the air raid's crackers from
  the mode's state. Santa's own runs (5 and 12.5 minutes into the raid) fall outside the run.
- **Feature cost.** 16 live features: ambient occlusion, global illumination, shadow quality, soft shadows,
  reflections, sun rays, fast clouds, MSAA, motion blur, lens flare, lamp glow, rain on the lens, wet ground, ground
  fog, distance fog, clouds. "On" is the player's own value, or a standard one when theirs is off (the report says
  so). Antialiasing, the upscaler, sharpness, render scale, frame generation and the spatial upscaler apply at the
  next start and are listed as not measured. Off, on, off (not off then on) because the storm drifts over seconds:
  with a single off then on, ambient occlusion came out at -0.3 ms. A cost within about 0.3 ms of zero is noise.

### Repeatability, measured

This PC: Ryzen 7 7800X3D, RTX 4070 Ti (driver 621.40), 64 GB, Windows 11, Vulkan, 3200 x 1800, no upscaler, no
frame limit. Three Full runs of the same build in a row on a quiet PC (other programs about 4% CPU and under 1% GPU; no
scene busy):

| Scope | Run 1 | Run 2 | Run 3 | Runs 2 and 3 |
| --- | --- | --- | --- | --- |
| Whole run | 97.1 | 95.2 | 94.8 | -0.4% |
| Classic | 109.9 | 109.9 | 109.8 | -0.1% |
| Reborn Operations | 92.0 | 88.4 | 87.3 | -1.3% |
| Christmas | 88.8 | 86.5 | 86.7 | +0.2% |

- Runs 2 and 3 meet the target: 0.4% over the whole run, every section and every scene within 3% (the widest scene
  2.0%). Single shots (15 to 25 s) spread more, up to about 5%; 1% lows up to about 20% in a shot. Compare scenes,
  and use 3 passes for a decision.
- Run 1, the first after a fresh build, was 3 to 6% faster in every GPU-limited scene, at the same GPU clock
  (2,790 MHz), temperature (84 C) and other load. The cause is not found. Until it is, leave the first run after a
  build out of a comparison, or run 3 passes.
- Feature cost from run to run (GPU ms it adds): MSAA 2x 1.3 to 1.6, fast clouds -1.2 to -1.4 (a saving), ambient
  occlusion 0.7 to 1.1, rain on the lens 0.3 to 0.6, global illumination 0.1 to 0.5, soft shadows 0.2 to 0.3;
  removing the clouds of the night storm made frames 0.9 ms slower every time (more open sky to draw); the rest within
  noise.
- **This PC's ceiling.** Classic reads 110 FPS, limited by the processor, in every shot: the game's documented
  processor limit on this PC (docs/PERFORMANCE.md). Its GPU time is about 5 ms a frame there, so Classic on this PC
  measures the processor side only; on a slower graphics card it measures the card. Reborn Operations and Christmas are
  limited by the graphics card here (9.5 to 15.7 ms a frame).
- Test runs start from a copy of the same user folder, so each built 260 to 330 pipelines during its measurement
  (the report notes it). A player's second run builds almost none: the game keeps the pipelines it met.

Evidence (frames, reports, comparisons) is kept out of git in `F:\1943 Reborn\Recomp\benchmark\shots`.

## As built, version 2 (17 and 18 Dec 2026)

One pass on this PC (Ryzen 7 7800X3D, RTX 4070 Ti, 3200 x 1800 output, DLSS Quality, the Ultra preset, no frame
limit), a developer build, other programs busy at times (the report marks those shots):

| Scope | Avg FPS | 1% low |
| --- | --- | --- |
| Whole run (Classic and Reborn Operations) | 78.7 | 37.0 |
| Classic | 86.5 | 36.4 |
| Reborn Operations | 70.3 | 38.3 |
| Settings: Potato · Low · Medium · High · Ultra | 98.1 · 97.5 · 85.5 · 82.6 · 76.9 | |

- From the level's first view to the report: 2 min 15 s (run v2g); from Start, 2 min 26 s.
- **The battle**, run by run while it was built: from the bases the two sides met two minutes in (v2a to v2e, at most
  a skirmish on camera); every bot sent to the hill flag from the bases piled up at the Japanese base (v2b, v2c). With
  the front spawns (v2f, v2g) 56 bots were sent to the front once, the fight at the hill scored 20 to 43 (bots fighting
  and both sides within 45 m) from 40 s into the level, and the close-ups show both sides, grenades and smoke at the
  flag.
- **The destruction row** needed the server's scan later on the benchmark's own level: at 2 s into the level it listed
  1 building (v2a); at 10 s, 829 health components and a row of 12 (v2b on).
- **Repeatability** of version 2 is not measured yet: the runs while it was built had other programs busy. The
  battle is live AI from a seeded start, so "In the battle" will spread more than the scripted shots; compare scenes,
  and use 3 passes for a decision.
- Seen once, not chased here: on one run a hillside's ground drew flat grey for a moment during "In the battle"
  (v2f), after the settings ladder had changed the texture settings and given them back.

## As built, the cameras (18 Dec 2026)

Run v3d on this PC (other programs busy at times): 2 min 18 s from the level's first view to the report. The camera
followed a US soldier, a Sherman (Classic) and a Chi-Ha with its headlamp on (Reborn's dusk), a Japanese soldier, and
flew the island from three starting points. Frames in the run's folder, out of git.

- Found on the way: on the client a player in a vehicle has the vehicle at both +0x130 and +0x138 (vtable 0x82006DC8),
  not his soldier, so a reading that wants a soldier there loses everyone in a vehicle (run v3diag).
- The vehicle's shot needs a manned vehicle: on Guadalcanal the bots take the Shermans, the Chi-Has and the planes in
  the first seconds of the match. With none manned it follows a soldier instead.

## As built, the scripted assault (18 Dec 2026)

Runs v4b to v4j on this PC. In v4j (the full run): the Sherman taken 23 s after the level's start and parked 36 s
later; both assaults played with the tank parked and facing down the road at the cue (5 s to spare each time), 10
soldiers of 10 on their marks (0.0 m off), the tank on the road to 228 m, 5 shells and 9 rockets and grenades each;
the camera on its actor within 0.2 m; tickets 100% left at the end; about 2.5 minutes from the level's first view to
the report. Other programs were busy on this PC during these runs, so their frame rates are not comparable. Frames in
the runs' folders, out of git.

- Found on the way: an entity's set-transform call (vtable +68) is the same function for a soldier, a vehicle and a
  flag, and only writes the entity's transform record; for a soldier or a vehicle the physics keeps its own place, so
  it moves neither (run v4a). For a spawn point it moves the point but not where it spawns, which is the first free
  one of its own spots (run v4b; the spawn function sub_8236B688, the spots' queue at +184).
- The first stage, the road into the Village from the Hill, was 370 m from any tank's spawn; the US base's Sherman is
  at the start of its own road and there every round whoever holds the flags.
- Driving the Sherman: a full steer with no throttle does not turn it on the spot but swings it round in a short arc,
  gathering speed (130 degrees in 4 s, 3 m/s on the valley floor, v4g); braking it whenever it passed 1 m/s made the
  turn crawl (about 14 degrees a second, v4g, v4i); backing up, it goes at 0.8 m/s and stuck on the valley's slope
  (v4h). So it turns round at each end rather than backing, its park is on flat ground, and a turn there may carry it
  up to 10 m along the road before it counts as having left its park (with 1.5 m it went back to driving to the park,
  turning the other way, and never settled, v4e).
- With the tank's return straight after Classic's assault, Reborn's cue came while it was still turning (v4d);
  Classic's last view (High over the island) now plays after its assault and gives it 7 s more.
- The benchmark checks that its ports are free before it starts: a test backend of another program on this PC on the
  same port (even on another loopback address) stops it with a message (v4i's first try).

## As built, Feature cost's flight (18 Dec 2026)

TekRantGaming, 18 Dec 2026, of the first Feature cost scene: "it sits here on Guadalcanal for really no reason, and
it looks like the camera's glitching out. It tries to pan and then bounces back". Each of its 96 shots (16 features,
six shots each) began the same short pan over the battle again, so the view swung for a second or two and jumped
back, 96 times in three minutes; and its title read "Feature cost · Feature cost".

- Now (scene version 2) the camera flies one slow lap of Guadalcanal's middle over the whole scene (`Cam::kTour`):
  its place comes from the scene's time, not the shot's, so a new shot never moves it. The lap (`kTour` in
  `bf/src/benchmark_script.h`, from `tools/bench/tour_route.py`) passes the Allied bunker, the village, the Axis
  bunker, the outpost and the hill: 972 m, about 5 m a second, 30 m over the highest ground within 35 m (33 to 78 m
  over the ground under it), looking ahead and down at about 24 degrees. Every run shows the same views at the same
  times.
- The measuring is as before: each feature off 2 s, on 4 s, off 2 s, each after its settling time; "off" is the two
  2 s together, either side of "on", so a steady change in the view (now the flight as well as the storm) cancels
  out. A feature that costs less than the view's own change over those 11 s (about 70 m of flight) is noise.
- The overlay reads "Feature cost · Guadalcanal" and, under it, the feature and whether it is on or off now
  ("Global illumination · Off"). A scene whose title is its section's is drawn once ("Settings, Potato to Ultra").
- Runs f1 (Feature cost alone) and f2 (the full run with Feature cost) on this PC: the lap from the scene's first
  frame to its last with no jump, every feature switched, the report's table complete, the same views at the same
  times in both runs. Five other games of other programs were running on this PC's graphics card (69 to 88% busy)
  in both, so their costs are not this PC's: from one run to the other 10 features of 16 agreed within 0.5 ms (MSAA
  1.8 and 2.0 ms, global illumination 1.2 and 1.1 ms), lens flare and rain on the lens within 0.9 ms; ambient
  occlusion, wet ground, ground fog and clouds did not (clouds 8.3 and 2.9 ms). The run-to-run check on a quiet PC is still to do. Frames out of git:
  `F:\1943 Reborn\Recomp\benchmark\feature-flight-frames.jpg`.
