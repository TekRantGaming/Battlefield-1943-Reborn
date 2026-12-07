# Bot Pilot Testing

The bot pilot takes over the player's controller and runs a scripted course: walk here, jump there, empty a magazine,
drive a jeep down a strip, fill a tank's machine gun with heat and let it cool. Every step gets measured, and the
numbers get compared against the original game.

This tool is for finding and fixing bugs at other tick rates and frame rates. The Xbox 360 ran at 30 ticks and 30
frames a second, so 30/30 is our truth, and the baselines come from there. Run the same course at 60 Hz, or 120 fps, or
whatever you're working on, and compare it to the baseline. If a jeep brakes shorter at 60 Hz, or a bolt-action cycles
faster, that's a bug to track down, not noise.

If you touch anything timing related, run the courses that cover it at the rates you changed and check them against
30/30 before you call it done.

The design and the full test list are in `docs/superpowers/specs/2026-12-04-bot-pilot-design.md`.

## What you need

- A dev build (`BF_DEV_TOOLS` on). On the Mac that's `bf/out/build/mac-arm64-dev`. The pilot, the scans and the test
  map hosting are all dev only. None of it is in the player build.
- The game files folder (`input/pkg` here).
- A muted settings file. Copy your `bf1943-settings.txt` somewhere, set the audio volumes to 0, and pass it with
  `--settings`. Every test run should be muted, the flags alone still let the menu music and chime play.
- Python 3. The scripts only use the standard library.

The pilot only runs in a match it hosts itself. Never point it at a public server.

## Running a course

`tools/pilot_rounds.py` starts the game, hosts a private match with no bots, hands the controller to the pilot, runs
the course and quits when it's done.

```
python3 tools/pilot_rounds.py \
  --build bf/out/build/mac-arm64-dev --game input/pkg --settings ~/pilot/muted-settings.txt \
  --version 0.4.8.9 --maps wake --minutes 30 \
  --course tools/pilot_courses/quick.course --out runs/quick-wake
```

The quick course takes about two minutes. When it finishes you'll see a line like this in `runs/quick-wake.txt`:

```
BF pilot test: course done (12 ok, 0 failed, 0 skipped)
```

Leave out `--rate` and `--fps` and you get 30/30. To test another rate, run the same course with a different
`--rate` or `--fps` and check it against the reference (see Checking against the reference below):

```
python3 tools/pilot_rounds.py \
  --build bf/out/build/mac-arm64-dev --game input/pkg --settings ~/pilot/muted-settings.txt \
  --version 0.4.8.9 --rate 60 --fps 60 --maps wake --minutes 30 \
  --course tools/pilot_courses/quick.course --out runs/quick-wake-60
python3 tools/pilot_reference.py check runs/quick-wake-60/results.jsonl
```

The options you'll use most:

| Option | What it does |
|---|---|
| `--course` | the course file to run |
| `--maps` | `wake`, `guadalcanal`, `iwo`, `coral`, `all`, or `custom:<map>` for a custom map |
| `--rate` | the match's tick rate. Defaults to 30, the baseline |
| `--fps` | the client's frame rate, 30 to 240 in steps of 30, or unlimited. Defaults to 30 for courses |
| `--minutes` | the round's time limit. Give it plenty, the run ends when the course does |
| `--out` | where the run's user folder, game log and results go |
| `--spots` | a different spots file (the default is `tools/pilot_courses/spots.txt`) |
| `--reference` | a reference run: Reborn's adjustments set back to the original game's, at 30/30 |

`--version` just keeps the what's-new screen from popping up. Use the current release.

## The test map

Vehicles need room, so there's a custom map for them: `pilot_range`. It's Wake Island with the sea leveled into a
400 m strip, a 120 m turning pad on its west side, and nothing else. No bases, flags, trees or rocks. Each side's jeep
and tank sit at the south end of the strip facing north, there's a jeep of each side on the pad, and a landing craft
in the water next to the strip.

To host it, add this line to your muted settings file:

```
cvar.bf_maps_dir = <repo>/tools/pilot_courses/maps
```

Then pass `--maps custom:pilot_range`. The server calls it `Pilot_range`, so that's the name in the spots file.

The map is generated. If you change `tools/pilot_courses/make_range_map.cpp`, rebuild it:

```
clang -c bf/third_party/miniz/miniz.c -o /tmp/miniz.o
clang++ -std=c++20 -I bf/src -I sdk/src-bf/thirdparty/tomlplusplus/include \
  tools/pilot_courses/make_range_map.cpp bf/src/map_file.cpp /tmp/miniz.o -o /tmp/make_range_map
/tmp/make_range_map tools/pilot_courses/maps/pilot_range.bfmap
```

A ramp with a drop of known height at the end is planned next, for acceleration on a slope and fall speed and damage.

## The courses

All of them live in `tools/pilot_courses/`.

| Course | What it covers |
|---|---|
| `quick.course` | the core of movement, about 2 minutes. `regress.py` runs it on every infantry map |
| `movement.course` | the full movement list: walking every direction, sprint, crouch, jumps, turning |
| `weapons.course` | every weapon of every class on both sides: shots, reloads, switches, draws |
| `ads.course` | aiming down sights for each class |
| `semi_rate.course` | semi-autos tapped as fast as possible and once a second |
| `bolt.course` | the scout's bolt-action |
| `charges.course` | the scout's charges, placed then set off |
| `aa_gun.course` | the anti-aircraft gun: range, aim rates, heat, mouse and stick, aim mode |
| `mg_tripod.course` | the tripod machine gun: range, aim rates, heat |
| `views.course`, `views_jeep.course` | first and third person camera distances |
| `jeep_range.course` | both jeeps on the test map: acceleration, braking, reverse, turns on the pad |
| `tank_range.course` | both tanks on the test map: driving, turret, cannon, machine gun heat, views |

The `*_probe`, `smoke` and `timer_scan` courses are short ones I used while building things. They're handy for
checking that something still works.

## Reading the results

Each run leaves a folder:

- `results.jsonl` has one line per measured result: step, metric, value, ok or failed, and a note.
- `user/bf1943.log` is the player's game log. The pilot writes lines starting with `BF pilot` there: each step's start,
  magazine counts, camera places, heat readings.
- The server's log has the course itself, every step and why anything got skipped.

A quick look at the results:

```
python3 -c "import json,sys; [print(r['step'], r['metric'], r['value'], r['status']) for r in map(json.loads, open(sys.argv[1]))]" runs/quick-wake/results.jsonl
```

Some numbers come from the player's side, so there are scripts that read them out of the game log.

Weapons (shot interval, reload, reload when empty, switch and draw times, when a secondary comes back):

```
python3 tools/pilot_weapons.py runs/weapons-wake --course tools/pilot_courses/weapons.course
```

Vehicles and mounted guns (the seat's aim limits, turn rates, camera distances, heat):

```
python3 tools/pilot_vehicles.py runs/tank-range --course tools/pilot_courses/tank_range.course
```

For heat you need the bf_debug_vehicle_mouse cvar on in the settings file (`cvar.bf_debug_vehicle_mouse = true`) for
the aim numbers, and a heat scan for the gauge (see Scans below).

## Checking against the reference

The reference is the original game's numbers, built from reference runs (three per map, `--reference`, 30/30). Build
it, then check any later run against it:

```
python3 tools/pilot_reference.py build runs/ref-wake-1 runs/ref-wake-2 runs/ref-wake-3 -o tools/pilot_reference.json
python3 tools/pilot_reference.py check runs/quick-wake/results.jsonl
```

Each result gets a PASS or FAIL. The tolerance is the spread of the reference runs, or a floor per kind of metric,
whichever is bigger. The exit code is the number of failures.

## Writing a course

A course is a plain text file, one line per step. `#` starts a comment.

```
# Walk and jump on Wake Island's carrier deck
at flat
survey
step stand seconds=4 measure=drift
step walk_forward move=0,1 seconds=5 measure=speed
step jump_stand press=jump/1.5 seconds=6 measure=rise,air_time
```

The lines:

- `kit 0`, `kit 1` or `kit 2` picks the class for the steps after it (rifleman, infantry, scout). If the pilot's life
  is a different class it redeploys.
- `at <spot>` spawns at the side's base and walks to the spot, then faces its heading.
- `at <spot> spawn` spawns right at the spot. The pilot moves its side's spawn point there, takes the nearest flag,
  and redeploys if it's alive somewhere else. A plain `at` afterward puts everything back.
- `survey` walks 25 m along the heading and checks the ground is flat. If it isn't, that spot's steps get skipped.
- `step <name> ...` is a step. The name shows up in the results, so make them unique.

What a step can do:

| Key | Meaning |
|---|---|
| `move=x,y` | left stick, -1 to 1. `0,1` is forward |
| `look=x,y` | right stick, -1 to 1 |
| `hold=<buttons>` | buttons held the whole step, joined with `+` |
| `press=<buttons>/<s>` | buttons pressed every `s` seconds |
| `tap=<s>` | how long each press lasts |
| `release_after=<s>` | let go of the held buttons after `s` seconds |
| `seconds=<s>` | how long the step runs |
| `crouch=1` | crouched for the step |
| `aim=mouse` | the right stick's input goes through the mouse path instead |
| `until=held` | end the step once the weapon in hand changes |
| `until=vehicle` | end the step once the seat changes (getting in or out) |
| `death=expected` | a death in this step isn't a failure (explosives) |
| `measure=<metrics>` | what to measure, joined with commas |

Buttons are the game's actions, not physical buttons: `jump crouch sprint reload fire ads melee next_weapon
previous_weapon quick_switch view throttle brake alt_fire`. `view` is D-pad up (first and third person), `throttle` is
LT, `brake` is LB (and reverse when held long enough), `alt_fire` is RB (the tank's machine gun). `melee` is B, which
is also how you get in and out of a seat.

Metrics: `speed drift rise air_time yaw_rate pitch_rate pitch_min pitch_max time_to_speed time_to_stop sprint_time
draw_time seat_time top_speed time_to_8 stop_time stop_distance`.

A typical vehicle block looks like this:

```
at tank_jp_spawn spawn
at tank_jp
step enter press=melee/1 seconds=8 until=vehicle measure=seat_time
step accelerate hold=throttle seconds=14 measure=top_speed,time_to_8
step brake hold=brake seconds=6 measure=stop_time,stop_distance
step turret_right look=1,0 seconds=12
step mg_fill hold=alt_fire seconds=20
step mg_cool seconds=15
step exit press=melee/1 seconds=6 until=vehicle measure=seat_time
```

Spawn the pilot 7 to 10 m from a vehicle and let it walk the rest, facing the vehicle. Spawning right on top of it
doesn't work, and pressing B while facing along the jeep doesn't get you in.

When you count steps (for the scans below), count from 1 and count every `at`, `survey` and `step` line. `kit` lines
don't count.

## Spots

Spots are in `tools/pilot_courses/spots.txt`, one per line:

```
<map> <name> <x> <y> <z> <heading> [<team>]
Wake_Island flat -558.0 228.80 27.0 -1.5708 1
```

The map name is the game's (`Wake_Island`, `Guadalcanal`, `Iwo_Jima`, `Pilot_range`). Heading is in radians. Team is
1 for the US, 2 for Japan, and it's the side whose spawn reaches the spot.

Two tools help find spots:

```
# flat ground from the bots' nav data (bot_nav_dump is built from bf/tests/bot_nav_dump.cpp)
bot_nav_dump bf/data/bots/navmesh/Wake_Island.nav > polys.txt
python3 tools/find_spots.py polys.txt --map Wake_Island --length 25 --width 10 --spread 0.2

# vehicle and fixed gun spawners, with where they sit and which way they face
python3 tools/level_objects.py --vehicles input/pkg wake_island_s   # or guadal_canal, iwo_jima_s, coral_sea
```

Run a new spot with a short course first. If the pilot can't get there it'll die or get stuck and skip the steps.

## Scans

These are environment variables for digging values out of memory when we don't know where the game keeps them. Set
them in front of `pilot_rounds.py`. They're dev only and only log. They never stop a run.

| Variable | What it does |
|---|---|
| `BF_PILOT_HEAT_SCAN=<fire>,<cool>` | finds a heat gauge: what rises during step `fire` and only falls during step `cool`, then watches it for the rest of the run |
| `BF_PILOT_TIMER_SCAN=<step>` | looks for anything counting at a steady rate during that step (a reload timer) |
| `BF_PILOT_AMMO_SCAN=<rounds>` | looks for the magazine's count |
| `BF_PILOT_STATE_WATCH=<bytes>` | logs the weapon state's fields that change, every 0.25 s |
| `BF_PILOT_SHOTS=<step>:<s>,...` | takes a screenshot `s` seconds into each step listed |

For example, the tank run with the cannon's timer scanned on step 13, the machine gun's heat on 14 and 15, and a
screenshot 4 seconds into step 14:

```
BF_PILOT_TIMER_SCAN=13 BF_PILOT_HEAT_SCAN=14,15 BF_PILOT_SHOTS=14:4 python3 tools/pilot_rounds.py \
  --build bf/out/build/mac-arm64-dev --game input/pkg --settings ~/pilot/range-settings.txt \
  --version 0.4.8.9 --maps custom:pilot_range --minutes 30 \
  --course tools/pilot_courses/tank_range.course --out runs/tank-range
```

The timer scan has never found the put-away weapon timers, so those get measured from the outside instead (how long
until the weapon comes back in hand).

## Tests

The course parser and the runner are pure logic with no game, so they test fast:

```
clang++ -std=c++20 -I bf/src bf/tests/bot_pilot_tests.cpp bf/src/bot_pilot_course.cpp -o /tmp/bot_pilot_tests
/tmp/bot_pilot_tests
```

It should end with `0 failed`. The Python tools each have a self-test:

```
python3 tools/pilot_weapons.py --self-test
python3 tools/pilot_vehicles.py --self-test
python3 tools/pilot_reference.py --self-test
python3 tools/find_spots.py --self-test
```

And `tools/regress.py` runs the quick course on Wake, Guadalcanal and Iwo Jima as part of the regression suite and
checks it against the reference.

## Things that will bite you

- The match goes through the main servers, and they turn away a build older than the latest release. The game just
  sits in the menus with "refused by the version gate" in its log. Pass `--lan` to host on the match's own backend
  instead, or merge the new release first.
- Don't rebuild the dev build while a run is using it.
- If a run gets killed, find its process ID and kill that. Don't kill by name, you'll take out other runs too.
- On the Mac there's no `timeout` command. Background the run and wait on it instead.
- Flag area vehicles only exist once their flag is held. That's why the vehicle courses use the test map.
- The AA gun has no first person view. It has an aim mode on the left trigger instead.
- Diagonal stick input reads about 0.17 at the corner on the controller path. The mouse path doesn't do this. It's a
  finding, keep it in mind when reading diagonal aim numbers.
- Mouse turn rates from `bf_debug_vehicle_mouse` are fine at 30 Hz but aren't reliable for comparing tick rates.
