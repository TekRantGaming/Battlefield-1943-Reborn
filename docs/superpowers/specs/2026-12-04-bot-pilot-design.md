# The bot pilot: a test driver that plays like a bot (design, 4 Dec 2026)

## Intent

The pilot drives a real player's soldier with nobody at the controls. Today it can only follow the bots' plan
(move, aim, fire, sprint, B) or run a fixed walk/turn/jump test. It should become as capable as a bot, and improve
whenever the bots do, with two modes:

- **Test mode**: a diagnostic course of required tests, each measured and compared with the original game.
- **Play mode**: it plays a match on its own, navigates to the map's features (flags, vehicles, emplacements, water)
  and, eventually, fights like a bot.

Why: the tick-rate, frame-rate and platform work needs proof that the game still plays as the Xbox 360 game did, and
that proof has to come from the same path a person's input takes (controller, prediction, our input hooks, the
network). Bot sims cover the server; only a pilot covers the player's game.

## Goals

1. A course of tests run by one command, unattended, on the Mac first and on Windows and the Deck in batched rounds.
2. Every value compared with **the reference: the original game at 30 ticks a second and 30 frames a second, with
   Reborn's timing and logic adjustments switched off** (the recompiled code is the Xbox's own; the Xbox itself is not
   measured).
3. The pilot respawns and carries on when it dies, including when a test kills it.
4. A comprehensive movement catalogue (below), then weapons, swimming, emplacements and vehicles.
5. **Every test on all three infantry maps: Wake Island, Guadalcanal and Iwo Jima.** Nothing may depend on one map's
   layout (Guadalcanal has no carrier). Coral Sea (planes only) gets the plane tests in the vehicle phase.
6. Play mode: the bots' brain (`Think`) drives the pilot; anything the bots learn, the pilot gets without separate
   work.

## Non-goals

- Public or official servers: hosted test matches only, as today.
- Player builds: everything here is developer-build only (`BF_DEV_TOOLS`), off unless a test asks for it.
- Measuring a real Xbox 360.
- Arbitrary teleporting and mid-air spawns in the first phases (see Later).
- Network conditions (lag, loss): the network test plan's, optional, later.

## Anti-goals (a failure even if it works)

- The server writing the player's input or position directly to make a test pass: the input must go through the
  player's controller path, or the tests prove nothing about it.
- Tests that fail on noise: every tolerance comes from repeated reference runs, not a guess.
- A pilot brain separate from the bots': two brains drift apart and the pilot stops improving with the bots.
- A course that stops at the first problem: a failed or interrupted step is recorded and the course goes on.

## Constraints

- Developer builds only; hosted matches only; test runs muted; nobody at the machine steers a run
  (`BF_TEST_NO_HOST_INPUT`, keyboard and mouse off as a pad).
- No SDK changes without the user's OK; Windows and Linux behavior of player builds unchanged.
- Iterate on the Mac; run all three machines once enough changes are batched.
- Commit locally; push only when asked.

## Approaches

- **A. Server-side test director (chosen).** The server already thinks for the player's soldier with the bots' brain
  (`bots.cpp` `PilotTick`) and sends a plan that the player's game turns into controller input (`dev_pad.cpp`). A test
  director on the server runs a course, overriding the brain's plan step by step; the plan message grows to cover
  every control; the server spawns the pilot and practice targets where a step needs them and measures what it is
  authoritative over. Play mode is the brain with no course. Picked: one brain shared with the bots, and the server
  can set up what tests need (spawns, targets).
- B. Client-side scripts (extend `BF_WALK_TEST` and `BF_MATCH_SCRIPT` in `auto_join.cpp`). Quickest for button
  tests, but no navigation, targets or spawns, and it does not improve with the bots.
- C. Python runs the course, commanding the server's pilot over the network step by step. Easy to edit, but more
  moving parts and timing jitter between steps; A's course file gives most of that flexibility.

## How it works (decided)

### Pieces

1. **Plan v2** (server -> player's game, UDP, once a server tick). Today: forward, strafe, yaw error, pitch error,
   fire, sprint, ADS, alive, B. Added: jump, crouch (the pose toggle), reload, weapon slot wanted (primary, secondary,
   thrown, kit tool, knife), throw/place, detonate, enter/exit, the left trigger and right trigger as analog values,
   and later vehicle controls (throttle, brake, steer, the right stick for turrets and planes). A version number and the
   course step number, so the player's game can log which step each input belongs to.
2. **The player's game** (`dev_pad.cpp`) maps plan v2 onto the controller, through the game's own button layout, and
   reports back to the server once a second what only it sees (ammo in the magazine and in reserve, the weapon held,
   the view's position and turn), on a second UDP port.
3. **The test director** (server, a new `bot_pilot.cpp` beside `bots.cpp`): reads a course file, runs its steps in
   order, overrides the brain's plan during a step, measures, and logs one result line per step.
4. **Spawning**: the pilot spawned at a named spawn point (the game's own spawn call, `sub_8236B688(spawn point,
   player)`, as the bots' spawns use) before a step that needs a place: a land flag its team holds, a carrier where the
   map has one, a vehicle seat. Named spots that are not spawn points (a flat stretch, the water, an emplacement) are
   reached by walking from the nearest spawn point.
8. **Test spots, per map** (`tools/pilot_courses/spots.txt`): for each of Wake Island, Guadalcanal and Iwo Jima, the
   places the course uses, each a position, a heading and the spawn point it is reached from:
   - `flat`: a stretch of level ground (or Wake's carrier deck) at least 25 m long and 10 m wide, with no obstacle;
   - `water`: open water reachable on foot (a beach, a pier, or the carrier's edge);
   - `slope`: a known slope, and `drop`: a known drop (land tests);
   - `range`: open ground with 50 m of clear sight, for weapons and practice targets (often the same as `flat`);
   - `fixed_gun:<kind>` and vehicle spawns: found from the level, not listed by hand.
   A course names spots (`at flat`), never coordinates, so one course runs on every map. A survey step checks a spot
   before it is used (the ground's height under the stretch varies less than 0.2 m; nothing in the way, by the bots'
   own path checks) and the course fails that spot's steps clearly if a game update or a map change moved it.
5. **Practice targets**: bots with their thinking off (`Think` skipped, no input written), spawned at a step's spot,
   standing, crouched or strafing on a set pattern; on either team.
6. **Course files**: plain text, one step a line, in `tools/pilot_courses/` (e.g. `quick.course`, `full.course`).
   Read by the server at the match's start (`BF_PILOT_COURSE=<file>`); a new test needs no rebuild.
7. **Results**: one line per step in the server log (`BF pilot test: <step> <metric> <value> ...`) and a JSON
   lines file beside it; `tools/pilot_rounds.py` and `tools/regress.py` read the file, compare with the reference and
   print PASS/FAIL per step.

### Death and respawning

- When the pilot dies during a step, the step is marked interrupted (the cause, where it was), the pilot respawns at
  the step's spawn point (or its team's default one), and the step runs once more. A second interruption fails the
  step and the course moves on.
- Steps that are expected to kill (a fall from height, the explosive pack's blast at close range) say so in the course
  file; their death is the measurement, not an interruption.
- The deploy screen: the pilot deploys as today (A), or at the step's spawn point when one is named.

### The reference

- A reference run: the full course at 30 ticks and 30 frames a second, with every Reborn adjustment that changes
  timing or gameplay switched off (each has a cvar or developer switch; the builder lists them, e.g.
  `bf_move_tick_scale`, recoil and aim smoothing, head bob, frame pacing), three times.
- Its values become `tools/pilot_reference.json`: each metric's value and its tolerance (the spread of the three runs,
  with a floor per metric kind). The user confirms the file once; it is committed and changed only on purpose.
- Every later run compares with it. A metric outside its tolerance fails its step. Metrics that vary by nature (a
  route's time through bots) are recorded, never checked.

## The test catalogue

Each test: where, what the pilot does, what is measured. "Windows" are the 5 s windows the walk test already uses.
Speeds are across the ground, from the server's position (authoritative) and the player's view (what the player sees);
both are recorded. Turn rates come from the view.

### Movement (each map's `flat` spot: Wake's deck or level ground; a short stretch, no full-length walks)

| Test | Input | Measured |
|---|---|---|
| Stand still | nothing, 5 s | drift (should be 0), view steadiness |
| Walk forward, back, strafe left, strafe right | full stick, one direction each, 2 windows | speed each |
| Walk diagonals (4) | full stick at 45 degrees | speed each (the game's diagonal speed) |
| Half stick | 50% forward | speed (the stick's response) |
| Start and stop | full stick from still; release at speed | time to 90% speed; time to still |
| Sprint | sprint toggle, forward | speed, how long a sprint lasts, recovery before the next |
| Sprint turning | sprint with a turn | speed while turning; whether the turn ends the sprint |
| Turn | right stick full left, full right, half | yaw rate each |
| Look | right stick full up, full down | pitch rate; the pitch limits |
| Jump standing | A, standing | rise, time in the air |
| Jump moving | A while walking forward, back, left, right, each diagonal | rise, distance covered in the air, speed after landing |
| Jump sprinting | A while sprinting | rise, distance; whether the sprint survives the jump |
| Jump cadence | A held / pressed again on landing | the shortest time between jumps |
| Crouch | crouch toggle | time down, time up, the view's drop |
| Crouch walk | crouched, forward, back, strafe, diagonals | speed each |
| Crouch and jump | A while crouched | whether it stands, jumps, or nothing |
| Crouch sprint | sprint while crouched | whether it stands to sprint; speed |
| Walk off an edge into water | from the `water` spot's edge (Wake's deck, a pier or a bank) | fall time, landing in water, damage taken |

### Land (a land flag's spawn point)

| Test | Input | Measured |
|---|---|---|
| Walk on other ground | forward, strafe on sand, grass, wood or metal where a map has them | speed (against `flat`'s) |
| Slopes | up and down a known slope | speed each way |
| Fall from height | walk off a known drop (expected death allowed) | fall speed, damage at landing |

### Water (each map's `water` spot)

| Test | Input | Measured |
|---|---|---|
| Swim | forward, back, strafe, diagonals | speed each |
| Swim sprint | sprint in water | speed (or that it cannot) |
| Into and out of water | from a beach | time to start swimming, time to stand |

### Weapons (each map's `range` spot, practice targets at known ranges)

**Every class of both sides**: the three kits (Infantry, Rifleman, Scout; the game's Support, Assault, Specialist), the
US's and Japan's (their weapons differ), each run as its own pass: the pilot spawns with that kit (the kit is the
player's soldier data, set before the spawn, as the bots' kits are) and runs the weapon tests with everything it
carries.

**Every ammunition type, all of it**: each weapon and each ammunition the kit has (bullets, rifle grenades, rockets,
grenades, explosive packs, the tool), fired or thrown until every round in the weapon and in reserve is gone, with a
reload after each magazine. Each magazine is a measurement; the pass ends with the kit empty, and the reserve's count
at each reload checks the ammunition the game gives.

| Test | Input | Measured |
|---|---|---|
| Magazine after magazine | fire held until the weapon and its reserve are empty, reloading each time | shots a magazine, magazines carried, rate of fire, time to empty |
| Reload | reload with rounds left; reload empty | time each; rounds after; reserve after |
| Aim down sights | ADS on and off | time to zoom in and out; the view's zoom |
| Recoil and spread | bursts at a target at 10, 25, 50 m | hits, the view's kick per shot |
| Secondary | switch, then every round of it as above | switch time, rate, reload times |
| Thrown explosives | every grenade or explosive pack, at targets at known ranges | throw distance, fuse or detonation time, damage at distances, how many carried |
| Rifle grenades, rockets | every one, at a target or a parked vehicle | flight time, damage, how many carried, reload time each |
| Melee speed | knife swings in the air, then at a standing target | time a swing takes, time until the next swing, swings to kill |
| Melee distance | a standing target at 1.0, 1.5, 2.0, 2.5, 3.0 m (and the lunge, if the game has one) | the farthest that hits; the lunge's distance |
| Damage | each weapon at targets at 10, 25, 50 m | damage per hit, shots to kill |
| Tool | the repair tool on a damaged vehicle | repair rate |

### Emplacements and vehicles (later phases)

The user's rules (5 Dec 2026):

- **No ammunition and no reload timers on vehicles' and mounted guns: heat only.** Firing fills a heat gauge; when it
  is full the gun stops until the heat has gone down. Dissipation is timed from partial heat and from full heat (they
  may not fall at the same speed), and from almost-full heat.
- **The planes' bomb**: a countdown after each bomb dropped.
- **Every discrepancy is the point.** A difference between tick rates (the bots' landing craft: 0 to 8 m/s in
  0.67-0.70 s at 30 Hz, 0.97-1.13 s at 60 and 100 Hz, three seeds), between sides, between first and third person, or
  between mouse and stick is a finding to record and account for, not a side question.
- **Sides**: boats, jeeps and tanks are believed the same for both teams (the user: no numerical differences
  expected); each is tested on both sides to confirm it. Planes differ by design: the American Corsair and the
  Japanese Zero handle differently, and each is measured on its own (their difference is the reference, not a fault).
- **Camera**: most vehicles and mounted guns have a first- and a third-person view. Every test of a seat with both is
  run in both, and the camera's distance from the vehicle is measured in each (a wrong distance at a tick rate, or a
  bug, shows here).
- **Mouse and stick**: aiming is driven by the pad's right stick and by the mouse (simulated), each test in both:
  mouse aiming is where inconsistencies have been found.

**Every vehicle type** the maps have, both sides' (found from each level's vehicle spawn points, which the server
already records and names), and every fixed gun. Each in every seat that has controls (the driver's, the gunners').

**Mounted guns** (fixed guns, and the guns of jeeps, boats, tanks and planes), each:

| Test | Measured |
|---|---|
| Horizontal range | the full sweep left and right: a full circle, or its two extents |
| Vertical range | the lowest and highest aim |
| Aim time | bottom to top, top to bottom; a full right circle (or right extent), a full left circle (or left extent); the diagonals |
| Heat | fire until full: the time to fill and the rate; the stop at full; dissipation from full heat; from almost full; from partial heat |
| Getting on and off | enter and exit time |

Expected ranges (the user; each confirmed by the tests):

| Gun | Horizontal | Vertical |
|---|---|---|
| Boat .50 cal | full circle | limited |
| Jeep .50 cal | full circle | limited |
| Land-mounted .50 cal | limited, its own extents (may differ per placement: unconfirmed, every placement tested) | limited |
| Anti-aircraft gun | full circle | a half sphere: a lower limit, straight up at the top |

**Vehicles:**

| Test | Input | Measured |
|---|---|---|
| Jeeps | spawn in the seat or walk and enter; full throttle, full lock, brake, reverse | top speed, acceleration (0 to 8 m/s), braking distance, turn rate, reverse speed; the passenger gun as a mounted gun |
| Tanks | as jeeps; the turret and its guns | speeds as jeeps; turret traverse; the guns as mounted guns |
| Landing craft and boats | as jeeps, on water; beaching | speeds as jeeps; time to beach; the gun as a mounted gun |
| Planes (Corsair, Zero: each its own) | from its spawn: take off, climb, level, turn, dive; guns; bombs; bail out | take-off speed, climb rate, top speed, turn rate, the guns as mounted guns, the bomb's countdown after each drop, parachute fall speed |
| Bombers | enter the radio room (its nearest flag captured by either team first: any player may use them once that flag is taken); the camera moves to the bombers; steer left and right; drop | the radio room's activation, steering rate, the drop, the return to the soldier outside the radio room, the cooldown between uses |

The bombers' cooldown is long: their tests are spread through the other vehicle tests (a course takes the radio room
whenever the cooldown has run), so no course waits on it.

**Tanks** (the user, 6 Dec 2026): the hull (driving) and the turret (the cannon's aim) are controlled independently,
and the treads let the hull turn in place, without moving forward. The cannon fires slow shots on a reload timer (the
red circle on the HUD); holding RB fires the machine gun, which is heat based. So a tank's tests are: the hull's
speeds and its turn in place (left and right, standing still: the turn rate), the turret's traverse and the gun's
pitch while the hull stands, the turret held on a heading while the hull turns (the two independent), the cannon's
reload time, and the machine gun as a mounted gun (heat).

### The test map (`custom:pilot_range`)

The user chose a custom test map for the vehicle tests (6 Dec 2026): `tools/pilot_courses/make_range_map.cpp` builds
`tools/pilot_courses/maps/pilot_range.bfmap` with the map editor's file code (a 400 m strip and a 120 m turning pad on
Wake Island's sea, each side's jeep and tank at the strip's south end, a landing craft beside it). Runs host it with
`pilot_rounds.py --maps custom:pilot_range` and the settings line `cvar.bf_maps_dir = <repo>/tools/pilot_courses/maps`.

To add (the user, 6 Dec 2026; after this week, when usage resets):

- **A ramp** for acceleration on a slope (up and down): a vehicle's speed and its time to a speed climbing, against the
  flat strip's.
- **A drop at the ramp's end, of a known height**, for the vehicle's fall: its fall speed, the landing (damage to the
  vehicle and its driver), and the time to drive on. A few heights (a ramp per height, or one ramp ending over
  stepped ground) to find where damage starts.
- The same drop serves the soldier's fall tests (phase 3's `drop` spot) on a known height.

## Play mode

- The pilot with no course: `Think` as the bots use it, the pilot's own spawn choices, and the bots' goals (flags,
  enemies). New abilities the bots gain (driving, flying, fighting better) reach the pilot through plan v2 as the
  pilot's message grows to carry them.
- "Navigate to a feature": a course step or a play-mode goal of the form `goto <feature>` (a flag, a vehicle kind,
  an emplacement, the water, a named spot), using the bots' paths.
- Runs report what the pilot did (time at flags, captures, kills, deaths, vehicle time), as the bot trace does.

## Phases

1. Plan v2, the director, course files, results lines, death and respawn handling, spawning at a named spawn point,
   the three maps' `flat` spots; the movement catalogue on all three maps; the reference run for movement.
2. Weapons at each map's `range` with practice targets: all three classes of both sides, every ammunition type expended and
   reloaded, melee speed and distance (needs the soldier's health and the magazine's count: see Open).
3. The `water`, `slope` and `drop` spots; land and water tests on all three maps.
4. Emplacements and vehicles.
5. Play mode's `goto <feature>` and reports.
6. Fighting: the pilot fights as bots do, measured against bots (kills, deaths, time to kill).

`regress.py` gets a quick course (a few minutes: the core movement and one magazine) and a full course.

## Status (6 Dec 2026)

The user's direction: build the tools and test them at 30 Hz / 30 fps only, for the baselines (the Xbox 360's rate is
the truth); runs at other tick rates come once the tools are done. Usage is low this week: documentation, tests and a
PR of the existing pilot tools first; the ramp, drop and the remaining vehicles after the reset.

Done (branch `bot-pilot`, local commits; the 30 Hz numbers are in the session memory files):

- Phase 1 and 2: courses, results, the director, death and respawn, spots, movement and weapons baselines.
- `at <spot> spawn`: the side's spawn point (and its copies and spawn spots) moved to a spot, the nearest flag taken;
  a plain `at` puts them back. Redeploy respawns.
- Seats: `until=vehicle`, the seat in each sample, the seated pilot steering in place; buttons `view` (D-pad up),
  `throttle` (LT), `brake` (LB), `alt_fire` (RB), `aim=mouse` (the simulated mouse); `tap=` for a press's length.
- Scans (dev builds): `BF_PILOT_TIMER_SCAN` (found nothing for the put-away weapon timers), `BF_PILOT_HEAT_SCAN`
  (finds and watches a heat gauge: the AA gun's), the camera's place (`BF pilot view`).
- `tools/pilot_vehicles.py`: per step, a seat's parts and limits, turn rates, the camera's distances, the heat gauge.
- Measured at 30 Hz: the AA gun (range, aim rates, heat, mouse and stick, aim mode), the tripod machine gun, the
  jeeps (driving, cameras), the tanks (driving, turret, cameras).

Next:

1. The tank run `runs/pilot-tank3` (`tank_range.course`: the cannon's reload timer scanned on step 13, the machine
   gun's heat on steps 14-15): read it with `pilot_vehicles.py` and the "BF pilot timer: step 13" lines.
2. Tests (`bf/tests/bot_pilot_tests.cpp`, the tools' self-tests), then the PR of the pilot tools.
3. After the reset: the tank's turn in place and turret-hold steps, the ramp and drop, landing craft and boats, the jeep
   passenger's .50 cal, planes, bombers, first and third person and mouse and stick in every seat.

## Open (for the builder to find; each blocks only its tests)

- The soldier's health (for damage and practice targets) and the magazine's count (for magazine and reload tests): not
  mapped yet (vehicle health is: `VehicleHealth`). Find both, or measure from the player's game (the HUD's numbers).
- The game's button layout for crouch, reload and the weapon slots on the controller (`docs/input-concepts.md` has
  the concepts: 15 the pose toggle, 20 reload, 22 sprint; the pad mapping is the game's default layout).
- Whether the spawn call works for a human player mid-round (it does for bots), and what the deploy screen does
  meanwhile; and setting the player's kit (and side) before it, as the bots' are, for each class pass.
- Each weapon's ammunition: magazine and reserve counts per ammunition type (the kit's weapon list is mapped:
  `bots.cpp` kit weapons, +0x1B8), and whether the game has a knife lunge.
- The vehicles' and fixed guns' seats with controls, their heat (vehicles' and mounted guns' only gauge), the planes'
  bomb countdown, the bombers' cooldown and the radio room's flag; the camera's distance in first and third person;
  the pilot's simulated mouse aiming.
- The spots themselves: one `flat`, `water`, `slope`, `drop` and `range` on each of Wake Island, Guadalcanal and Iwo
  Jima, found from the bots' navigation data (the level's walkable cells and their heights) and checked in a run.
- The list of Reborn adjustments to switch off for the reference run, each with its switch.
- Whether a server-side position write moves a player's soldier cleanly (the Later teleport).

## Later

- Teleporting to any spot and mid-air starts (a server-side position write, if it moves the soldier cleanly).
- Network conditions on courses (optional, the network test plan).
- Coral Sea's plane course beyond the vehicle phase's plane tests.

## Calls made here (not the user's)

- A new `bot_pilot.cpp` for the director (bots.cpp is 10,000 lines); the brain stays in bots.cpp.
- Course files as plain text in `tools/pilot_courses/`; results as JSON lines plus log lines.
- A step interrupted by a death runs once more, then fails.
- Tolerances from three reference runs' spread, with a floor per metric kind.
- Test spots are named per map in one file and surveyed before use, so a course is the same on every map.
- The `flat` spot's minimum size (25 m by 10 m, 0.2 m of height variation) and the survey's checks.
