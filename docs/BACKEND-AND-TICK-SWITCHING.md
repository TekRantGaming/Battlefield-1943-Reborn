# Switching backends and tick rates without restarting the game

Research of 1 Dec 2026 (macOS, Mac Studio). The goal: leaving a match, joining another server, or hosting one never
closes and reopens the program (on a Mac every restart shows the window's full-screen animation again).

## Backends: done (this pull request)

The game signs in to EA once and keeps that session. Tests, one run each:

| Test | Result |
|---|---|
| Every `XOnlineGetServiceInfo` call logged, a match left and another joined | The services were asked once, at the first sign in only |
| Ethernet unplugged at the menu, then a join | Nothing noticed; the join hung on loading |
| Xbox LIVE reported lost to every LIVE listener (`XN_LIVE_CONNECTIONCHANGED`, `XONLINE_S_LOGON_DISCONNECTED`), then back | Notices taken and ignored; the next join used the old session |
| The game's TCP connections to the backend shut down | "Connection to EA lost", the services asked again 15 ms later, a new sign in |

So a switch is: the address `XOnlineGetServiceInfo` answers changed (`online_services.cpp`, `SwitchOnlineBackend`),
then the game's connections to sign in (FESL, TCP 18241) and Theater (TCP 18246) shut down on a guest thread. The game
signs in to the new backend on its own. The lost connection notice it leaves is taken away by the menu driver
(`auto_join.cpp`) once Theater is connected again and has settled: an A pressed during the sign in stopped it. Joins
and hosting wait for the same moment (`OnlineBackendReady`, no game dialog open).

Used for: leaving a LAN or own-backend match (was a restart since 0.4.2), joining a server on its own backend (was
"Restart to join"), hosting a LAN match while the game runs (was a restart).

## Tick rate: not done, findings

A server of another tick rate still starts the program again (`TickPopup`). Two ways were tried.

### Changing the rate while the game runs (working, local: one tick constant)

`TickRate()` (`tick_rate.cpp`) is the one value; `ChangeTickRate` makes every copy the game made of it follow, between
matches, before a join or hosting:

| Where | What | Found by |
|---|---|---|
| The main loop's two timers, `sub_822C7270(timer, rate, mode)` from `0x8239709C` and `0x823970C8` | the rate at `+44`; the step `1/rate` at `+232` and `+152` to `+224`; `+240` = step x `+136` | the timer constructor |
| Every GameTime seen outside a match (`sub_822BB9F8`): one, `1FEB2A90`, made at start | the rate at `+4` (the step when `+40` is clear); its own step float at `+20` | the step scan below |
| The shared 1/30, `0x820071D4` (12 readers) | float `1/rate` | already in 0.4.x |

A match's own GameTime is made from the timers at its join, at the rate of that moment. GameTimes are recorded only
outside a match: a match's are freed when it ends.

The step scan (`BF_DEV_STEP_SCAN=<s>`, developer builds) logs every float or double equal to `1/rate` in the title's
heaps and image. At 30 and at 60 the same two addresses held the rate's step: `1FEB2AA4` (the GameTime's `+20`) and
`0x820071D4`. The image also holds constants that are always 1/30 (`0x820B47D8`, `0x8210DAB0`) and always 1/60
(`0x82008AF4`): a game started at 60 has them as they are too, so they are not copies of the rate (candidates for a
later look, as 0x820071D4 was).

The first two tries missed the GameTime: rewriting only the timers ran 30 ticks a second of 1/60 s each (half speed),
and adding the client update's step in place of the GameTime's felt "extremely rubber band-y".

Tests (developer build, `BF_TEST_HOST`, `BF_TEST_LEAVE`, `BF_TEST_AFTER_HOST`, `BF_WALK_TEST`), one run each:

| Test | Client ticks | Walking (5 s windows) |
|---|---|---|
| Started at 60, switched to 30, hosted a 30 Hz match | 30.0 a second, 0.0333 s | 4.00 m/s, 0 steps back |
| Started at 30 (baseline), same match | 30.0, 0.0333 s | 4.00 m/s, 0 steps back |
| Started at 30, switched to 60, hosted a 60 Hz match | 60.0, 0.0167 s | 4.00 m/s, 0 steps back |
| Started at 60 (baseline), same match | 60.0, 0.0167 s | 4.00 m/s, 0 steps back |
| 60 -> 30 (hosted match, Wake) -> left -> 60 (the official Classic server, Guadalcanal), one run | 30.0, then 60.0 | 4.00, then 4.21 to 4.50 m/s; 0 steps back |
| The same at 60 throughout (baseline, no switch) | 60.0, 60.0 | 4.00, then 4.32 to 4.50 m/s (Guadalcanal's slope); 0 steps back |

With the bot pilot (below) driving the player, in hosted matches with bots: 60 -> 30 with 23 bots for 4 minutes and
30 -> 60 with 12 bots for 2.5 minutes, each 30.0 or 60.0 client ticks a second at the right step and 0 rubber
banding jumps; the pilot crossed Wake Island between the flags.

### Any tick rate (developer builds, 2 Dec 2026)

Players get 30 and 60 only. Developer builds take any whole rate 20 to 240 (`tick_math.h`), so the game's tick-counted
logic can be measured at rates nobody plays yet; each place that counts ticks carries a `Tick-rate sensitive:` comment
(`grep -rn "Tick-rate sensitive" bf/src`). Measured with bot sim rounds (`tools/sim_rounds.py --rate N`, the trace and
`BF_DEV_RATE_PROBE=1`, compared by `tools/rate_compare.py`), Wake Island, 4 min, seeds 1 to 3:

| | 30 | 60 | 90 | 120 | 121 |
|---|---|---|---|---|---|
| Ticks a game second | 30.0 | 60.0 | 90.0 | 120.0 | 121.0 |
| Walking, median m/s | 4.02 | 3.98 | 3.94 | 3.99 | 4.03 |
| Vehicles' top speed (p90) m/s | 18.2 | 18.1 | 18.2 | 18.1 | 18.3 |
| Soldier still to 3.6 m/s, s | 0.57-0.60 | 0.60-0.63 | | 0.57-0.60 | |
| Landing craft turn at full lock, rad/s | 0.27 | 0.28 | | 0.20-0.28 | |
| Death to respawn, s | 5.04 | 5.02 | | 5.01 | |

- The 100 Hz "fire drop" (154 bursts against 513 to 681) was one seed's game: across seeds, fire per bot-minute is
  1.6 to 2.2 at 30 and 1.5 to 5.3 at 120 (fire, kills and flags vary 50% and more between seeds of one rate).
- The landing craft accelerates (the same speed at the same moment after it starts) and turns alike at every rate.
  Bots' boats circle their last waypoint near the beach far more at 30 (38 to 72 five-second logs a round) than at 60
  and up (5 to 13): the bots' steering, with a tick's less delay at a higher rate; a bot fix, not a rate one.
- The image's fixed 1/60 (`0x82008AF4`) has ten readers; two run every tick (`dev_call_rate.cpp`, `BF_CALL_RATE=1`):
  `sub_8233A4C0` multiplies it by its argument, 5 x the tick's dt (compensated), and `sub_82922200` (physics) gets the
  dt too and keeps 1/60 as a fixed inner step (left: the physics measured alike). The fixed 1/30s at `0x820B47D8` and
  `0x8210DAB0` are not read by a `lis`/`lfs` pair anywhere in the code (data, or unused).

### The bot pilot (developer builds)

`BF_BOT_PILOT=<port>` on a test run: the match's server (`bots.cpp` `PilotTick`) plans for each human player's
soldier as for a bot (`Think`: goal, way, enemy) and sends the plan to `127.0.0.1:<port>` every server tick; the
player's game (`dev_pad.cpp`) turns it into a controller's input: left stick to move, right stick toward the planned
aim (`BF_BOT_PILOT_TURN=<gain>,<yaw sign>,<pitch sign>`, default `2.5,1,1`), RT to fire, LT to aim, the left stick's
click to sprint, B for the knife or enter and exit. The server writes nothing into the player's input, so the input
goes the whole way a person's does. With `BF_AUTO_JOIN=1 --bf_dev_no_auto_join=true BF_TEST_HOST=<s>,<rate>,<bots>`
a run hosts its own match with bots and plays it with nobody at the controls. Hosted matches only (never a public
server). macOS, Linux and Windows (Winsock there; the Windows developer build compiles, not yet run). Bots, and so the
pilot, do not drive or fly yet.

`tools/pilot_rounds.py` runs whole rotations that way: every map (or a list), a time limit and tickets per round, the
match's rate and the rate the game starts at (a live switch when they differ), on LAN or online, and stops after the
last round with a summary: the switch, the client's ticks a second, rubber banding, the server's maps, the pilot's
life and deaths, crashes. Test settings: `BF_TEST_MAPS`, `BF_TEST_TIME_LIMIT`, `BF_TEST_TICKETS`.

#### Test courses (phase 1: movement)

The pilot also runs fixed tests (docs/superpowers/specs/2026-12-04-bot-pilot-design.md). A course file
(`tools/pilot_courses/*.course`, the format in `bot_pilot_course.h`) lists steps: `at <spot>` goes to a named spot,
`survey` walks 25 m along it and skips the spot's steps unless the ground stays within 0.2 m, and `step` holds
input for some seconds (`move=`, `look=`, `hold=`, `press=<buttons>/<s>`, `crouch=1`, `release_after=`) and
measures it: `speed drift rise air_time yaw_rate pitch_rate pitch_min pitch_max time_to_speed time_to_stop
sprint_time` (a speed is the least-squares slope of distance against time; the courses leave sprint_time out, as a
sprint has no limit to time: run pilot-discover1 sprinted a 20 s circle whole). The server's runner (`bot_pilot_course.cpp`, pure logic with its tests in `bf/tests/bot_pilot_tests.cpp`;
`bot_pilot.cpp` drives it) walks the pilot to the spot (straight there within 35 m, else, or after 5 s without
getting a metre nearer, with the bots' brain), faces it so every step's movement runs
along the spot (a strafe faces across it), sends the step's input as plan v2 (`bot_pilot_plan.h`), and writes each
result as a log line `BF pilot test: <step>.<metric> <value> <status> <note>` and a JSON line in `BF_PILOT_RESULTS`.

- Spots (`tools/pilot_courses/spots.txt`) are 25 x 10 m flats near a side's home spawn, found by
  `tools/find_spots.py` from the navigation meshes: Wake Island's US carrier deck, Guadalcanal by Japan's spawn
  (the US base's route snagged), Iwo Jima by the US base. The flags start neutral, so only home spawns deploy; a
  spot's side is played first (selectTeam, then a new life).
- Deaths: a death on the way, or 20 s without getting nearer or turning toward the heading, ends that life
  (suicide) and the player deploys again with A. The server never spawns the player itself: its spawn
  (`sub_8236B688`) gave a soldier that never took the player's input. A step that dies is run once more, then
  fails; `death=expected` steps record the death instead.
- A step leaving the surveyed strip stops moving (its time still runs) and is measured only up to there. Speeds,
  start and stop times and the pitch rate are taken over 0.2 s spans, since the server's ticks come unevenly. The pose follows the soldier's tracked pose
  (crouch pressed until it matches), since a sprint stands it up.
- Courses: `movement.course` (66 results: stand, walking in 8 directions, half stick, start and stop, sprint, turns,
  looks, jumps in every direction, jump while sprinting, jump cadence, crouch, crouched walking in 8 directions,
  crouched jump and sprint) and `quick.course` (9 results, about 3 minutes).

`pilot_rounds.py --course <file> [--spots <file>]` runs one (no bots), ends at `course done (n ok, n failed, n
skipped)` and prints the results. `--reference` (only at `--rate 30 --fps 30`) sets Reborn's adjustments back to the
original game's (`tools/pilot_reference_cvars.txt`): the Xbox 360's 30 ticks at 30 frames are the values of truth.
`tools/pilot_reference.py build` makes `tools/pilot_reference.json` (each result's median of three reference runs a
map, with a tolerance; `--leave-out <step.metric>` for one measured too noisily, which `check` then only notes) and
`check` compares a run with it; `regress.py`'s `course-*` cases run the quick course on
each infantry map and check it.

A LAN match hosted before the game's first match still does not switch backends in developer test runs: the game's
connections are shut down but it never signs in again (runs lan2 to lan6; neither the connection's own thread, BF's
menu entered again, nor a Quick Match asked of the old connection woke it). After one match it switches as in players'
games. Not yet known whether a player's first action being Host on LAN does the same.

Our own code reads the rate live everywhere (`TickRate()`, `TickSeconds()`): `frame_rate.cpp` (30 FPS locks only at
30 ticks: `ApplyFrameRate` again after a switch), `look.cpp`, `native_input.cpp`, `recoil.cpp`, `remote_ease.cpp`,
`tick_blend.cpp`, `vehicle_mouse.cpp`, and `tick_rate.cpp`'s movement, jump, swim and gun scaling; server side
`bots.cpp`, `gm_host.cpp`, `server_rotation.cpp`, `private_match.cpp`. None keeps a copy.

Not yet tested after a switch: vehicles and aircraft, a long match, Windows and Linux.

### Starting only the Xbox 360 game again inside the program

The SDK can (`TitleApp::UnloadTitle`, `LaunchTitle`). Tried with the renderer kept across it (DiligentCore makes one
Vulkan device a process: a second `Initialize` failed with "can not simultaneously create more than one instance and
logical device"), its draw path made again from the new title's memory, and the menu driver reset. The game booted
again behind our menu in about 11 s at the new rate (30.0 ticks a second, 0.0333 s a tick). But our code assumes one
launch a run: in a level after the restart, `look.cpp`'s yaw hook read the last launch's soldier (SIGBUS), and the
colours were wrong (the renderer's register and surface state). 38 files hold 157 hooks and 13 run threads that read
guest memory; each would need a reset. Shelved.
