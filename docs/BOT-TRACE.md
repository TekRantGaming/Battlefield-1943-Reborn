# The bots' trace, and making them play the objective

Started 2 Dec 2026. The aim: bots that are useful team mates, that Play The Objective (PTFO), measured on unmanned
runs instead of guessed.

## Running it

- `BF_BOT_TRACE=<seconds>` on a server (passed to a hosted test match as every `BF_BOT_*` setting is in developer
  builds) writes `bot_trace.jsonl` in its user folder: a snapshot of every player each `<seconds>` (15 by default in
  the runner), and every action as it happens.
- `tools/pilot_rounds.py ... --trace 15` hosts a match with bots, has the bot pilot play the player, plays the
  rotation to its end and runs the analysis. `--minutes 20 --tickets 0` plays whole rounds (on tickets, 20 min cap).
- `tools/bot_trace.py <bot_trace.jsonl> --png <folder>`: per map, the bots' time at a flag (within 25 m), crowding
  (team mates within 10 m), time at each flag, captures and the first one, the goals taken, every action's count, and
  a heat map (red team 1, blue team 2, white the flags, yellow the kills; 8 m a pixel). Standard library only.

## What is logged

| Event | When | Source |
|---|---|---|
| `snap` | every interval | place, heading, goal flag, defending, fighting, in a vehicle, crouched |
| `spawn`, `death` | a soldier appears or goes | the player's soldier |
| `kill` | a kill | both players and places, the weapon |
| `fire` | a burst starts | a bot's plan (`at_enemy` when it has one); a human's fire input (concept 7) |
| `heavy`, `throw`, `knife` | bazooka or AT, grenade or pack, knife at a fence | the bot's timers |
| `jump`, `crouch`, `stand` | a press | the input as the server has it: Jump (concept 12), ChangePose (15, a toggle) |
| `goal` | a new goal flag | the bot's plan (`defending`) |
| `vehicle_in`, `vehicle_out` | getting in or out | the bot's ride |
| `flag` | a flag changes hands | its owner, before and after |
| `level` | each level | its flags and places |

## First findings (Wake Island)

| | Before (2 min) | `BF_BOT_PTFO=1` (first round) |
|---|---|---|
| Team mates within 10 m | 1.67, 3 or more 19% of the time | 0.73, 3 or more 2% |
| Flags visited | 1 of 5 | all 5 |
| Captures | 1 | 17 over all 5 |
| Time at a flag | 12% | 10% |
| Fire bursts / kills | 26 / 0 | 1443 / 15 |

## Full rounds, PTFO on and off (2 Dec 2026, Mac Studio, 23 bots, 20 min rounds)

One round per map and setting (runs `full-ptfo2`, `full-base2`); a repeat pair is to say how much is noise.

| Map | At a flag (on / off) | Captures | Kills | Team mates within 10 m |
|---|---|---|---|---|
| Wake Island | 30% / 16% | 33 / 11 | 47 / 40 | 0.59 / 0.60 |
| Guadalcanal | 27% / 34% | 27 / 38 | 40 / 21 | 0.47 / 0.31 |
| Iwo Jima | 19% / 22% | 19 / 9 | 23 / 30 | 1.39 / 1.63 |

The repeat pair (`full-ptfo3`, `full-base3`) says the noise is large (the baseline's Wake Island captures 11, then 37):

| Map | At a flag (on / off) | Captures | Kills |
|---|---|---|---|
| Wake Island | 25% / 27% | 47 / 37 | 56 / 48 |
| Guadalcanal | 35% / 40% | 27 / 19 | 16 / 30 |
| Iwo Jima | 18% / 28% | 23 / 31 | 31 / 58 |

Over both pairs: captures 176 on, 145 off (+21%); time at a flag 25.7% on, 27.8% off; kills 213 on, 227 off. Spreading
and wildcards turn more flags over but do not keep bots on them; Iwo Jima's flag time is lower with PTFO both times.

Coral Sea has no bots (they cannot fly: the server sits them out). Fixed on the way: the pilot never deployed again
after a death (the game dropped it, no round ended overnight), and a server crash in `Think` reading a squad leader
that had left to even the teams.

## Changes so far (all behind `BF_BOT_PTFO=1` until the full matches compare them)

1. Spread: a flag counts half again as far for each team mate already going for it, so an attack spreads over the
   near flags instead of every bot taking the nearest.
2. Wildcard: one bot in eight now and then goes for the far enemy flag nobody of its side is after (a back cap) and
   keeps to it for two minutes.
3. Holding: one bot in three that has just taken a flag stays 30 to 45 s against the counter-attack (in `full-ptfo2`).
4. Off at the objective: a passenger (not in a boat) gets off within 30 m of a flag its side does not hold.

Third pair (`full-ptfo4`, `full-base4`, with change 4): captures 62 on, 59 off; at a flag Wake 20/21%, Guadalcanal
24/39%, Iwo Jima 25/30%. Over nine rounds a setting: captures 238 on, 204 off (+17%); time at a flag 24.8% on,
28.6% off. Objective play turns more flags but keeps bots off them, every pair.

Change 4 never fired: the bots' rides are LCVP boats (passengers, left out on purpose: off on the beach) and tanks
and planes they drive themselves; no bot rode a land vehicle as a passenger. Their vehicle time is the landing craft.

## Deeper numbers (first two pairs)

| Run | Kill distance (median, 90%) | Bursts a kill | A capture holds (median) |
|---|---|---|---|
| ptfo2 | 31 m, 68 m | 63 | 27 s (64 changes) |
| ptfo3 | 35 m, 61 m | 62 | 30 s (82) |
| base2 | 47 m, 96 m | 94 | 23 s (43) |
| base3 | 36 m, 76 m | 53 | 20 s (72) |

Flags change hands every 20 to 30 s: captures ping-pong, nobody keeps them. The pilot (the player's seat) got no kill
in any run. `fire` events now carry `d`, the enemy's distance, and `bot_trace.py` prints bursts and kills by range.

## Tuning without a build

`BF_BOT_PTFO_TUNE=<hold share>,<hold s>,<spread>,<wildcard share>,<off at flags>` (default `0.33,30,0.5,0.125,1`;
the hold lasts 1 to 1.5 times its seconds, a wildcard bot goes half the times it chooses). `runs/bot-trace/queue2.sh`
runs hold-heavy (`0.67,60`), no spread, no wildcards and a baseline.

## Ideas, by what the trace says matters

- Ping-pong flags: a hold that lasts while enemies are near (not a timer), defenders that stay inside the capture
  radius (presence blocks a capture) but in cover, and the side's last flags weighted up when it holds fewer.
- Ticket awareness: the losing side attacks the nearest enemy flag together (no spread, no wildcards); the winning
  side holds what it has.
- Spawn-on-flag: a bot dead near a flag its side holds deploys there, not at the main base (shorter walks).
- Fire discipline by range, once `d` says where the misses are: no automatic fire past its reach, the sights up and
  a crouch for long shots.

- Time at flags is the weakest number: bots capture and leave. Holding (3) is the first answer; next, defenders that
  pick a spot with a view of the flag's approaches (cover facing the enemy's side) instead of standing on it.
- Fire without effect (1443 bursts, 15 kills): bursts at things out of reach or out of sight; a check on range and
  line of sight before a burst, and shorter bursts at long range.
- Riding: a third to two thirds of snapshots in vehicles, mostly as passengers. Rides that end at a flag (get off at
  the objective) rather than wherever the driver goes.
- Squads: a bot-led squad goes as one to its leader's order; spreading applies to the lone bots. Squad orders could
  use the same claims so two squads do not take the same flag.
- Wildcards that sneak: no sprint near the flag, a way round through cover, crouching on the approach (the trace
  already logs crouches for when they do).
- Team mate behaviour: follow a human's squad orders, cover a human taking a flag (stand off and watch the
  approaches), revive and resupply roles when the kits have them.
- Jumping and crouching: crouch behind low cover when fighting, jump small obstacles that the knife cannot break.
- Heat maps per minute (not only per round) to see where the front line moves, and replay of a round from the trace.

## Faster than real time, seeded runs (2 Dec 2026, 0.4.8.7)

`tools/sim_rounds.py --speed 4 [--seed N]` runs a headless server alone (`--server`, bots playing alone, the trace on).
A 20 minute Wake Island round takes 305 s at 4x (240 ticks a second, about 2 ms of work a tick); several run at once.

How (developer builds only; release builds unchanged; `sim_clock.h`, `server_rotation.cpp`, `dev_call_rate.cpp`,
`frame_rate.cpp`, `bots.cpp`, and a guest tick hook in the SDK's clock that does nothing unless installed):
- `BF_SIM_SPEED=<n>` (n >= 1, set by `sim_rounds.py`) makes the server a simulation server:
  - each frame is one tick of one step: the main loop's two timers (sub_822C7388: the frame grid at +184, the ticks'
    clock at +188) give exactly one tick and a frame time of 1/rate, whatever the machine measured
    (`SimTimerStep`). The game otherwise ran 0 or 2 ticks in a frame that started early or late;
  - the game's clock comes from its frames: every read (time base, performance counter, system time, and the kernel's
    timestamp bundle, refreshed at each frame's start) gives the frame's number times one step. A level's start
    (`SimLevelLive`: the bots' first sight of its spawn points) jumps it to the next whole hour, so every run begins a
    level at the same time however long its load took. The date is fixed (1 Jan 2026);
  - the speed: only the frame grid's own clock (inside its timer step and the frame pace) runs n times as fast, so
    Game.MaxFps stays at the rate (the game reads it for more than the pace) and the game's own waits stay real;
  - the bots' level scan and their ways to the flags are worked out on the tick, not on threads of their own;
  - the bots, their routes' blocked spots, the round's time limit and the trace count game time (ticks times step).
- `BF_BOT_SEED=<n>` (`--seed`): the bots' random choices start from n.
- `BF_BOT_RAY_COST_MS` (`--ray-cost`, 0.03 with a seed): each ray charged a fixed cost; the bots' per-tick budgets
  (sight, paths, the scan) read a clock that moves only by those charges.
- `sim_rounds.py` also turns off the bots' load cap (`bf_bots_tick_budget=0`): it measures the machine's time.
- The trace's lines carry `k`, the server's tick, and positions to 0.1 mm. `tools/trace_diff.py A.jsonl B.jsonl`
  compares two runs line by line (ticks from each level's start) and prints the first difference.
  `BF_BOT_TRACE_WHO=<name>` logs one bot's steering every tick.
- Tried and dropped: the SDK's guest time scalar (it also stretches every wait the game makes: a level loaded 4x as
  slowly at 4x); Game.MaxFps times n (the game reads it beyond the pace: 2x and 4x matched each other, not 1x); the
  game's jobs on the main thread only (hung: some jobs are the workers'); one job at a time (`BF_SIM_JOBS=serial`:
  slower loads, no closer runs).

Same seed, same match? (Wake, seed 7, 2 minute rounds, the trace every 0.5 s to 0.1 mm)
- At one speed: two runs at 4x identical for the whole round (6012 lines); two at 1x identical (earlier build).
- Across speeds: 1x, 2x and 4x identical for 50 to 100 s; then a boat by a carrier, or a bot's choice at a fence,
  differs by 0.1 mm and the rounds part. Every clock the game reads now comes from its frames, so what is left is
  most likely the game's own threads that wake on the machine's time (sleeps and timed waits): at another speed they
  run a different number of times a frame. The next step: those waits on the frames' clock too.

1x against 4x, seeds 1-3, 20 minute Wake rounds (after the fixes above):

| Wake, 20 min | At a flag | Fighting | Captures | Kills |
|---|---|---|---|---|
| 1x | 11%, 11%, 16% | 22%, 26%, 28% | 23, 17, 25 | 43, 39, 46 |
| 4x | 13%, 16%, 10% | 20%, 15%, 26% | 15, 15, 9 | 42, 49, 52 |

The 4x fighting excess of the first way is gone. A neutral flag falls in 20.0 game seconds at both speeds, but the 4x
rounds took fewer flags in all three seeds: watch it, and compare bot settings at one speed until more seeds settle it.

Earlier (the first way, measured ray costs; before 0.4.8.7): 1x fought 9-11% of the time, 4x 17-21%.
