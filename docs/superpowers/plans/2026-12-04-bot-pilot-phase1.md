# Bot Pilot Phase 1 (framework and movement) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The pilot runs a movement test course, unattended, on Wake Island, Guadalcanal and Iwo Jima, respawning when it
dies, and every result is compared with a reference recorded from the original game at 30 ticks and 30 frames a second.

**Architecture:** A pure C++ course runner (`bot_pilot_course.*`: parsing, steps, deaths, metrics; no game, no SDK)
is driven each server tick by a thin director (`bot_pilot.cpp`) inside the existing `PilotTick`; it overrides the
bots' brain's plan, which now travels as plan v2 (`bot_pilot_plan.h`) to the player's game (`dev_pad.cpp`), still as
controller input. Spots are per-map named places found from the navigation meshes; Python tools run courses, build
the reference and check runs against it. Phase 1 measures from the server only (position, the input's aim); the
player's game's own report (the view, ammunition) arrives with phase 2's weapons, where it is first needed; the spec's
"walk off an edge into water" row moves to phase 3 with the `water` spot.

**Tech Stack:** C++20 (the game, developer builds only), standalone clang++ unit tests in `bf/tests/`, Python 3
standard library tools.

**Spec:** `docs/superpowers/specs/2026-12-04-bot-pilot-design.md` (phase 1 of its Phases).

## Global Constraints

- Developer builds only (`#if defined(BF_DEV_TOOLS)` for game code); off unless `BF_BOT_PILOT` and `BF_PILOT_COURSE` are set.
- Hosted test matches only, never a public server; test runs muted; `BF_TEST_NO_HOST_INPUT=1` (pilot_rounds sets it).
- The server never writes the player's input or position: everything reaches the soldier as controller input.
- Every course must run on Wake Island, Guadalcanal and Iwo Jima; a course names spots, never coordinates.
- `flat` spot: at least 25 m long and 10 m wide, height varying less than 0.2 m, nothing in the way.
- A step interrupted by a death runs once more, then fails; steps marked `death=expected` count the death as their result.
- Reference: the original game at 30 ticks and 30 frames a second, Reborn's timing and logic adjustments off, three runs;
  tolerance = the three runs' spread, with a floor per metric kind; the user confirms the file once.
- No SDK changes. Iterate and test on the Mac only; other platforms in a later batched round. Commit locally, never push.
- Commits end with the session's Co-Authored-By and Claude-Session lines; code comments in the project's style (plain
  sentences, dated findings, run names).

## Review Focus

1. A course run on a map whose spots file lacks a spot the course uses: every step at that spot is reported `skipped`
   ("no spot flat on Guadalcanal") and the course goes on, never a hang or crash. (Task 1 test.)
2. A course file with an unknown keyword or a bad number: nothing runs, the log names the line ("course line 7:
   unknown key 'speeed'"). (Task 1 test.)
3. The pilot dies while being spawned or walking to a spot (not during a step): it is spawned again, at most 3 times,
   then that spot's steps are `skipped`. (Task 1 test.)
4. A step that never gets a live soldier (dead the whole time, or the sample stream stops): it ends after its seconds
   plus 30 s as `failed` ("no samples"), and the course goes on. (Task 1 test.)
5. Samples with gaps or time standing still (a server hitch, a sim at another speed): metrics ignore dt <= 0 and gaps
   over 0.5 s instead of producing infinite or zero speeds. (Task 1 test.)

---

### Task 1: The course runner (pure logic)

**Files:**
- Create: `bf/src/bot_pilot_course.h`, `bf/src/bot_pilot_course.cpp`
- Test: `bf/tests/bot_pilot_tests.cpp`

**Interfaces:**
- Produces (namespace `bf1943::pilot`):
  - `enum Button : uint16_t { kJump = 1, kCrouch = 2, kSprint = 4, kReload = 8, kFire = 16, kAds = 32, kB = 64 };`
  - `struct Step { enum Kind { kAt, kSurvey, kAct } kind; std::string name, spot; float move[2]{}; float look[2]{};
    uint16_t hold = 0, press = 0; float press_every = 0, seconds = 0, release_after = 0; bool crouch = false;
    bool death_expected = false; std::vector<std::string> measure; int line = 0; };`
  - `struct Course { std::vector<Step> steps; };`
  - `bool ParseCourse(const std::string& text, Course* out, std::string* error);`
  - `struct Spot { std::string map, name; float pos[3]; float heading; };`
  - `bool ParseSpots(const std::string& text, std::vector<Spot>* out, std::string* error);`
  - `const Spot* FindSpot(const std::vector<Spot>& spots, const std::string& map, const std::string& name);`
  - `struct Sample { double t; float pos[3]; float yaw, pitch; bool alive; };`
  - `struct Input { float move[2]{}; float look[2]{}; bool raw_look = false; uint16_t buttons = 0; };`
  - `struct Action { enum Kind { kInput, kSpawnAt, kGoto, kWait, kDone } kind; Input input; Spot spot; int step = -1; };`
  - `struct Result { std::string step, metric; double value = 0; std::string status, note; };`
    (`status`: `ok`, `failed`, `skipped`, `interrupted`, `death`)
  - `class Runner { public: Runner(Course course, std::vector<Spot> spots, std::string map); Action Tick(const Sample& s);
    std::vector<Result> TakeResults(); bool Done() const; };`
  - Metric functions over a step's samples: `double GroundSpeed(const std::vector<Sample>&)` (median of 1 s windows,
    the first second left out), `Drift`, `Rise` (median per press cycle of the highest point above the cycle's start),
    `AirTime`, `YawRate`, `PitchRate`, `PitchMin`, `PitchMax`, `TimeToSpeed` (to 90% of the step's final speed),
    `TimeToStop` (from `release_after` to under 0.3 m/s), `SprintTime` (the longest stretch over 1.1x the walk speed).

Course file format (one step a line, `#` comments, `key=value` words after the step's name):
```
at flat                         # spawn near the map's flat spot, walk to it, face its heading
survey                          # walk 25 m along the heading: height spread < 0.2 m and 20 m covered, else the spot's steps are skipped
step walk_forward move=0,1 seconds=8 measure=speed
step jump_stand press=jump/1.5 seconds=9 measure=rise,air_time
step crouch_walk crouch=1 move=0,1 seconds=8 measure=speed
step stop move=0,1 seconds=6 release_after=3 measure=time_to_speed,time_to_stop
step look_up look=0,1 seconds=3 measure=pitch_rate,pitch_max
step edge move=0,1 seconds=12 death=expected measure=drift
```
Buttons: `jump crouch sprint reload fire ads b`, joined by `+`. Spots file: `<map> <name> <x> <y> <z> <heading>` a line.

- [ ] **Step 1: Write the failing tests** in `bf/tests/bot_pilot_tests.cpp` (the style of `tick_math_tests.cpp`:
  `Check(bool, const char*)`, exit code = failures). Cases:
  - `ParseCourse` of the sample above: 6 steps; step 2 `press == kJump`, `press_every == 1.5f`; step 3 `crouch`; step 6
    `death_expected`.
  - Review Focus 2: `ParseCourse("step a speeed=1\n")` returns false, error contains `"line 1"` and `"speeed"`;
    `"step a seconds=x"` false with `"line 1"`.
  - `ParseSpots` of `"Wake_Island flat 1 2 3 0.5\nGuadalcanal flat 4 5 6 1"`: 2 spots; `FindSpot(.., "Guadalcanal", "flat")->pos[0] == 4`.
  - Review Focus 1: a Runner on map `Iwo_Jima` with spots for Wake only and the course `at flat / step a seconds=1` yields,
    on the first Tick, `Done()` soon and a Result `{step "a", status "skipped", note containing "no spot flat on Iwo_Jima"}`.
  - `GroundSpeed` of samples 0.05 s apart moving 0.2 m each along x for 5 s: 4.0 +- 0.01.
  - Review Focus 5: the same with one sample repeated (dt 0) and one 2 s gap: still 4.0 +- 0.05, no inf/NaN.
  - `Rise` of a y curve of three 0.4 m humps 1.5 s apart: 0.4 +- 0.01. `YawRate` of yaw rising 2 rad/s: 2.0 +- 0.01 (wrap across pi handled).
  - `TimeToStop` with speed 4 until t=3 (`release_after=3`), then 0 from t=3.2: 0.2 +- 0.06.
  - Death mid-step: a step of 5 s, `alive=false` at t=2: one `interrupted` Result, the next Action `kSpawnAt` the step's
    spot, then `kGoto`, then the step again; a second death: `failed`; then the next step.
  - Review Focus 3: deaths during `kGoto` 4 times: the spot's steps `skipped` with note `"could not reach"`.
  - Review Focus 4: a step whose samples are all `alive=false` for seconds+30: `failed`, note `"no samples"`.
  - `death=expected`: death at t=4 gives Result status `death`, value 4, and the course continues.

- [ ] **Step 2: Run to verify they fail**
  Run: `clang++ -std=c++20 -I bf/src bf/tests/bot_pilot_tests.cpp bf/src/bot_pilot_course.cpp -o /tmp/bot_pilot_tests && /tmp/bot_pilot_tests`
  Expected: compile error (`bot_pilot_course.h` not found).

- [ ] **Step 3: Implement `bot_pilot_course.h/.cpp`** with the interfaces above. The Runner is a state machine per
  step: `kAt` emits `kSpawnAt` then `kGoto` until within 1.5 m of the spot and facing its heading (0.1 rad), `kSurvey`
  drives forward 25 m along the heading and checks the height spread, `kAct` emits `Input` for `seconds` (crouch: a
  `kCrouch` press of 0.2 s at the start and at the end; `press`: pressed 0.2 s every `press_every`; `release_after`:
  move zero from then), collecting Samples, then computes each `measure` and emits Results named
  `<step>.<metric>`. No game or SDK includes.

- [ ] **Step 4: Run to verify they pass** (same command). Expected: no `FAIL` lines, exit 0.

- [ ] **Step 5: Commit**
  ```bash
  git add bf/src/bot_pilot_course.h bf/src/bot_pilot_course.cpp bf/tests/bot_pilot_tests.cpp
  git commit -m "Pilot: a course runner (steps, spots, deaths, movement metrics) with its tests"
  ```

### Task 2: Plan v2 and the player's game

**Files:**
- Create: `bf/src/bot_pilot_plan.h`
- Modify: `bf/src/bots.cpp` (`PilotPlan` at 8414 and its fill in `PilotTick`), `bf/src/dev_pad.cpp` (`Plan`, `Pilot()` at 169-220)

**Interfaces:**
- Consumes: `bf1943::pilot::Button` (Task 1).
- Produces: `struct PilotPlanV2 { uint8_t version = 2, alive = 0; uint16_t buttons = 0; uint16_t step = 0;
  uint8_t raw_look = 0, pad0 = 0; float forward = 0, strafe = 0, yaw_error = 0, pitch_error = 0, look_x = 0, look_y = 0;
  uint8_t fire = 0, sprint = 0, ads = 0, b = 0; };` with `static_assert(sizeof(PilotPlanV2) == 40)`. `step` is the
  course step + 1 (0: the brain plans). `raw_look`: `look_x/look_y` are the right stick as is, else the aim errors
  steer it as today.
- Produces (dev_pad.cpp): `constexpr std::pair<uint16_t, uint16_t> kPadFor[]` mapping each `Button` to the pad bit.

- [ ] **Step 1: Find the crouch and reload buttons.** Run a walk test standing still with each candidate held for
  0.2 s every 3 s and watch the view's height span (crouch drops the view):
  `BF_WALK_AMOUNT=0 python3 tools/pilot_rounds.py --build bf/out/build/mac-arm64-dev --game input/pkg --settings ../bench-kit/regress-settings.txt --version 0.4.8.8 --rate 30 --fps 30 --walk 20 --walk-press rs/3 --maps wake --minutes 1 --bots 2 --out runs/try-crouch-rs`
  then the same with `b/3` and `x/3` (`--walk-press` names: `a b x y ls rs lb rb`).
  Expected: one candidate gives a height span of 0.4 m or more with no jump; record it as crouch. Reload: the
  candidate whose press shows the game's reload (`BF_DEV_PADLOG=1` and the client log's weapon lines); if not visible
  yet, map X and leave a `ponytail:` note that phase 2 confirms it with the magazine count.

- [ ] **Step 2: Write the failing check**: in `bf/tests/bot_pilot_tests.cpp` add `Check(sizeof(PilotPlanV2) == 40, ...)`
  and that a default plan has `version == 2`. Run the Task 1 command: expected compile error (no `bot_pilot_plan.h`).

- [ ] **Step 3: Implement**: `bot_pilot_plan.h` as above; `bots.cpp` sends `PilotPlanV2` (the brain's fields as
  today, `buttons` from the bot's sprint and fire, `step` 0); `dev_pad.cpp` receives only `PilotPlanV2` (a datagram of
  another size or version is dropped, logged once) and maps: sticks as today, `raw_look` sticks directly, each
  `buttons` bit through `kPadFor` (jump A 0x1000, sprint the left stick's click 0x0040, fire the right trigger, ads the
  left trigger, b 0x2000, crouch and reload as Step 1 found).

- [ ] **Step 4: Verify**: the Task 1 test command passes; build `cmake --build bf/out/build/mac-arm64-dev`; then
  `python3 tools/regress.py --build bf/out/build/mac-arm64-dev --game input/pkg --settings ../bench-kit/regress-settings.txt --only rot-30 --out runs/regress-planv2`
  Expected: `rot-30 PASS` (the pilot plays as before through plan v2).

- [ ] **Step 5: Commit** `bot_pilot_plan.h`, `bots.cpp`, `dev_pad.cpp`, the test: "Pilot: plan v2 (every button, raw look, the course step) from the server to the player's game".

### Task 3: The director, spawning and walking to a spot

**Files:**
- Create: `bf/src/bot_pilot.cpp`
- Modify: `bf/src/bots.cpp` (`PilotTick`; a forced goal in `Think`; `SpawnPilotNear`), `bf/CMakeLists.txt` (both new
  `.cpp` files beside `src/online_trace.cpp` in the developer list)

**Interfaces:**
- Consumes: `Runner`, `Action`, `Sample`, `Result` (Task 1); `PilotPlanV2` (Task 2).
- Produces (bots.cpp): `bool SpawnPilotNear(PPCContext& ctx, uint8_t* base, uint32_t player, int team, const float at[3])`
  (the team's soldier spawn point nearest `at`, by `SpawnFor`'s list, through `sub_8236B688` as the bots' spawns);
  `Bot::forced_goal` (bool) and `Bot::forced_goal_pos[3]`: when set, `Think` walks there by the bots' paths and does not
  fight or pick flags.
- Produces (bot_pilot.cpp, namespace `bf1943::pilot`):
  `bool CourseOn();` and
  `void Drive(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t player, const Sample& s, PilotPlanV2* plan, const std::string& map);`
  which loads `BF_PILOT_COURSE` and `BF_PILOT_SPOTS` once (a parse error: logged with its line, nothing runs), calls
  `Runner::Tick`, and turns the Action into the plan (`kInput`), a spawn (`kSpawnAt`), the forced goal (`kGoto`), or
  nothing (`kWait`, `kDone`); writes each Result as a log line `BF pilot test: <step>.<metric> <value> <status> <note>`
  and as a JSON line to `BF_PILOT_RESULTS` (a file path), and `BF pilot test: course done (<n> ok, <n> failed, <n> skipped)` at the end.
- The map name: `MapFileName` of the level (`Wake_Island`, `Guadalcanal`, `Iwo_Jima`), as the spots file uses.

- [ ] **Step 1: Write the course** `tools/pilot_courses/smoke.course`: `at flat`, `step stand seconds=3 measure=drift`,
  `step walk move=0,1 seconds=5 measure=speed`; and a provisional `tools/pilot_courses/spots.txt` line for Wake only:
  the carrier deck's middle (from the pilot's spawn position logged by `BF bot pilot: alive at x y z`, heading along the
  deck).

- [ ] **Step 2: Run it to see it fail**:
  `BF_PILOT_COURSE=tools/pilot_courses/smoke.course BF_PILOT_SPOTS=tools/pilot_courses/spots.txt BF_PILOT_RESULTS=runs/pilot-smoke/results.jsonl python3 tools/pilot_rounds.py --build bf/out/build/mac-arm64-dev --game input/pkg --settings ../bench-kit/regress-settings.txt --version 0.4.8.8 --rate 30 --fps 30 --maps wake --minutes 3 --bots 0 --out runs/pilot-smoke`
  Expected: no `BF pilot test:` lines (nothing reads the course yet).

- [ ] **Step 3: Implement** `bot_pilot.cpp`, `SpawnPilotNear`, the forced goal, and in `PilotTick`: when `CourseOn()`,
  build the Sample (position, the input's yaw +136 and pitch +140, alive) and call `Drive` instead of the brain's
  fields; the course run hosts its match with `--bots 0` so flags keep their first owners.

- [ ] **Step 4: Run Step 2 again.** Expected: the server log has `BF pilot test: stand.drift` under 0.05 and
  `walk.speed` 3.9 to 4.1, both `ok`, and `course done (2 ok, 0 failed, 0 skipped)`.

- [ ] **Step 5: Commit**: "Pilot: the test director (courses, spawning near a spot, walking there, results)".

### Task 4: Spots on all three maps

**Files:**
- Create: `tools/find_spots.py`
- Modify: `tools/pilot_courses/spots.txt`

**Interfaces:**
- Consumes: `bot_nav_dump <file.nav>` output (`bf/tests/bot_nav_dump.cpp`: `area n x y z ...` a polygon a line; build
  it as its header says) for `bf/data/bots/navmesh/{Wake_Island,Guadalcanal,Iwo_Jima}.nav`.
- Produces: `find_spots.py <polys.txt> --map <name>` printing candidate `flat` spots as spots-file lines (a rectangle
  25 x 10 m wholly on walkable polygons whose heights vary < 0.2 m, the longest side's direction as the heading, the
  largest first), and `--self-test` (a synthetic flat square and a slope: the square found, the slope not).

- [ ] **Step 1: Write `--self-test` first**; run `python3 tools/find_spots.py --self-test`. Expected: fails (no script).
- [ ] **Step 2: Implement**; `--self-test` passes.
- [ ] **Step 3: Pick one `flat` for each map** (Wake may keep the deck if it is in the candidates), write them to
  `spots.txt`, and run `smoke.course` on each map (`--maps wake`, `guadalcanal`, `iwo`; the Step 2 command of Task 3).
  Expected on each: `survey` ok, `walk.speed` 3.9 to 4.1, `course done (... 0 failed, 0 skipped)`. A spot failing its
  survey: take the next candidate.
- [ ] **Step 4: Commit** `find_spots.py`, `spots.txt`: "Pilot: flat spots on Wake Island, Guadalcanal and Iwo Jima, found from the navigation meshes".

### Task 5: The movement courses

**Files:**
- Create: `tools/pilot_courses/movement.course`, `tools/pilot_courses/quick.course`

**Interfaces:**
- Consumes: the course format (Task 1), the buttons (Task 2), the `flat` spots (Task 4).
- Produces: `movement.course`: every phase 1 row of the spec's Movement table that the `flat` spot allows, each a step
  named after it: `stand`; `walk_forward/back/left/right` (`move=0,1`, `0,-1`, `-1,0`, `1,0`); four diagonals
  (`move=±0.707,±0.707`); `half_stick` (`move=0,0.5`); `start_stop` (`release_after`); `sprint`
  (`hold=sprint move=0,1`, `speed,sprint_time`); `sprint_turn` (`hold=sprint move=0,1 look=0.5,0 raw`); `turn_left`,
  `turn_right`, `turn_half` (`look=±1,0` / `0.5,0`, `yaw_rate`); `look_up`, `look_down` (`pitch_rate,pitch_max/min`);
  `jump_stand`; `jump_forward/back/left/right` and the four diagonals (`press=jump/1.5` with `move`, `rise,air_time,speed`);
  `jump_sprint`; `jump_cadence` (`hold=jump`); `crouch_walk_*` (the eight directions, `crouch=1`); `crouch_jump`
  (`crouch=1 press=jump/1.5`, `rise`); `crouch_sprint` (`crouch=1 hold=sprint move=0,1`, `speed`). Every step returns
  to the spot (`at flat`) before it, so each starts in the same place. `quick.course`: `stand`, `walk_forward`,
  `walk_left`, `sprint`, `turn_right`, `jump_stand`, `crouch_walk_forward` (about 2 minutes).

- [ ] **Step 1:** Write both files. **Step 2:** `ParseCourse` them in `bot_pilot_tests.cpp` (`Check` both parse; movement has at least 30 steps).
- [ ] **Step 3:** Run `movement.course` on Wake (Task 3's command with it). Expected: every step `ok` or a clearly
  named `failed`, `course done` reached, no hang.
- [ ] **Step 4: Commit**: "Pilot: the movement course and a quick course".

### Task 6: Running courses from the tools, and the reference

**Files:**
- Modify: `tools/pilot_rounds.py` (`--course`, `--spots`; results table), `tools/regress.py` (course cases)
- Create: `tools/pilot_reference.py`, `tools/pilot_reference_cvars.txt`, `tools/pilot_reference.json` (after the user's confirmation)

**Interfaces:**
- Consumes: the results JSON lines (Task 3).
- Produces: `pilot_rounds.py --course <file> [--spots <file>]` (sets `BF_PILOT_COURSE`, `BF_PILOT_SPOTS`,
  `BF_PILOT_RESULTS=<out>/results.jsonl`, `--bots 0`, ends the run at `course done`, prints one line per result);
  `pilot_reference.py build <run dir>... -o tools/pilot_reference.json` (per map and `step.metric`: the median of the
  runs and the tolerance `max(spread, floor)`, floors: speed 0.05 m/s, rates 0.03 rad/s, heights 0.03 m, times 0.05 s,
  drift 0.05 m) and `pilot_reference.py check <results.jsonl> --map <m>` (PASS/FAIL per metric, exit code = fails),
  with `--self-test`; `regress.py` cases `course-wake`, `course-guadalcanal`, `course-iwo` (`quick.course`, checked
  against the reference; without a reference file: reported, not checked).
- `pilot_reference_cvars.txt`: every Reborn setting that changes timing or gameplay, set to the original game's
  behavior, one `cvar.<name> = <value>` a line, written into the reference runs' settings (`pilot_rounds.py --reference`).

- [ ] **Step 1:** `pilot_reference.py --self-test` first (three fake runs: the median and tolerance; a check inside and
  outside it). Expected: fails, then passes after implementing.
- [ ] **Step 2:** List the adjustments: `grep -rn "REXCVAR_DEFINE_BOOL(bf_\|REXCVAR_DEFINE_.*(bf_" bf/src` and keep
  those that change movement, aim, input or timing (e.g. `bf_move_tick_scale`, head bob, look and vehicle smoothing,
  frame pacing); each with the value that gives the original behavior, and a comment saying why.
- [ ] **Step 3:** Implement the tool options and the regress cases; run
  `python3 tools/regress.py ... --only course-wake --out runs/regress-course` Expected: the case runs, `reported, not checked` (no reference yet).
- [ ] **Step 4: The reference runs**: `movement.course` three times on each map at `--rate 30 --fps 30 --reference`,
  then `pilot_reference.py build`; show the user the table (each metric, value, tolerance) and **wait for their
  confirmation** before writing `tools/pilot_reference.json`.
- [ ] **Step 5:** After confirmation: commit the tools, the cvars list and the reference; run
  `regress.py --only course` at 30/30 and at 60 Hz and 100 Hz (`--rate`): Expected: 30/30 passes; any 60/100 failures
  are findings for the tick-rate work, reported to the user, not hidden by tolerances.

### Task 7: Documentation

**Files:**
- Modify: `docs/BACKEND-AND-TICK-SWITCHING.md` (its "The bot pilot" section), `tools/regress.py` docstring

- [ ] **Step 1:** Describe courses, spots, results, the reference and how to run them; the phase 1 movement list.
- [ ] **Step 2: Commit**: "Docs: the pilot's test courses".
