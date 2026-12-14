# The Christmas event's third mode: "Present Run"

1943 Reborn's third Christmas event mode (TekRantGaming's idea and rulings, 13 Dec 2026): a 15-minute team race (20 until 14 Dec 2026) on
**Iwo Jima**. Every flag is a Christmas tree. Presents lie all over the island; players pick one up, carry it on their
back and bring it to a tree their team holds. Each present delivered is a point; the team that delivered the most when
the time is up wins ("the team that delivered the most Christmas this year"), and equal points are a draw. PvP stays as
it is: both teams, their kits and vehicles, shooting each other. A carrier who is killed drops the present, so presents
can be stolen.

It completes the event server's loop: **Wake Island** (the boss, co-op) -> **Coral Sea** (Santa's Air Raid, air) ->
**Iwo Jima** (Present Run, on foot and in vehicles) -> Wake Island again.

Switched on only by the event server (as the Christmas look and the other two modes are): never by a date, never by a
player's setting, never on in normal play. Games older than the mode ignore it and see a normal Iwo Jima round whose
winner the server decides. The plan it was built from, with TekRantGaming's rulings, is
`docs/CHRISTMAS-PRESENTS-PLAN.md`.

## The match

| What | Points | Notes |
|---|---|---|
| A present delivered | 1 | to a tree your team holds, a tree nobody holds, or your team's home tree (2 in the final 2 minutes) |
| The golden present delivered | 5 | dropped by Santa's sleigh at 7:00 and 14:00 (10 in the final 2 minutes) |
| A carrier killed by the other team (an intercept) | 1 | the killer's team; the carrier's present drops |
| A plain kill | 0 | `kill_points` in the tuning makes it count |
| Krampus's coal | 0 | one present in ten; found out only on picking it up |

- **15 minutes, by points** (TekRantGaming, 14 Dec 2026: "The game is supposed to end after 15 minutes"; 20 before): the round timer shows the clock, the tickets stand still, flags can
  still be taken. At 15:00 the losing team's tickets go to 0 (the game's own end of round); on a draw both teams' at
  once, with Coral Sea's "IT'S A DRAW!" plate over the game's headline and the "A DRAW: CHRISTMAS IS SHARED" ribbon.
- **Every flag is a tree**: a decorated 9 m fir at each of Iwo Jima's five island flags (LIGHT, HUT, MOUNTAIN,
  BUNKERS, AIRFIELD) and one on each team's carrier deck (its **home tree**; Iwo Jima's two bases are the carriers at
  sea). Its lights are green for your team's trees, red for the other team's, white and dim while nobody holds it; a
  home tree also has a ring of candles round its foot. The trees follow their flags: a flag taken changes its tree's
  lights within half a second (the server logs each change).
- **Delivering**: carry a present into a tree's circle (10 m level, 12 m up or down) of a tree your team holds, a tree
  nobody holds (since the polish pass; `"neutral_trees": false` in the tuning goes back to held trees only), or your
  home tree: +1 (+2 in the final 2 minutes), a chime, a burst of gold round the tree, and the present joins the
  **pile** under it (up to 30 drawn; a pile changes hands with its flag).
- **Presents**: 24 lie on the island at any time at 57 sites measured on Iwo Jima's own ground
  (`tools/xmas_presents/layout.py`: dry land 2 m over the sea, which stands at 5.3 m on Iwo Jima; 30 to 170 m from a
  flag, not steep, 7 m from the level's objects and clear of trees and rocks, sites 22 m apart). One taken (or found to be coal) is replaced 15 s
  later at another site at least 25 m from other presents, 45 m from the trees and 30 m from players.
- **Picking up**: come within 2.2 m (level, 2.5 m up or down). **One at a time** (TekRantGaming's ruling): a carrier
  runs over other presents without taking them. The present rides on the carrier's back with straps over the
  shoulders, put on the soldier drawn nearest the carrier's place (the soldiers' head draws, as the hats found them);
  where no soldier is drawn there (a tank's crew), at the carrier's place.
- **Vehicles: no rules** (TekRantGaming's ruling): a player in a jeep, tank, boat or plane picks up and delivers by
  where they are, as on foot, and keeps the present when boarding anything.
- **Dropping**: a carrier killed (or who leaves, or changes sides) drops the present where they were. A dropped
  present glows and bobs for **30 s**: the other team takes it (a **steal**, in the feed) or the carrier's own team
  (a **recovery**). Untouched, it goes back to the island's sites.
- **Santa's sleigh** at 7:00 and 14:00: "THE SLEIGH IS COMING" 10 s before (the landing spot marked at once), then the
  sleigh and reindeer cross the island in 40 s ("HO HO HO", bells as it nears) and half way drop the **golden
  present** under a parachute over one of 26 middle sites. It lands, lies under a gold beam 100 m high, and is marked
  for everybody, as is whoever carries it. Dropped by a killed carrier and left 30 s, it moves to another middle site.
- **Krampus's coal**: one present in ten looks like any other. Picking it up: a puff of soot, Krampus's laugh, "COAL"
  in the feed, and it is gone (no points lost).
- **Double presents** in the final 2 minutes: every delivery counts double; "DOUBLE PRESENTS", the clock pulses red,
  the snow stays light (since D613).
- **Weather** (D613, TekRantGaming, 14 Dec 2026: like Wake Island's, "something similar ... unique in itself"): a
  low late afternoon winter sun (15:45), a little cloud and a light snowfall (a touch more than the boss round's), the
  event's lying snow, the whole round; the server's event storm stops in its rounds. (Before it: its own snow on the host's weather, heavier in the final 2 minutes.)

## HUD and sounds

- In the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's pre-existing UI";
  `bf/src/xmas_hud.h`, as Santa's Air Raid's): the HUD's own fonts and lettering, ticket bars, conquest flags,
  objective diamond, tagged corners, arrow and brush plate, cut from the player's own game files at run time and never
  shipped (a stand in of ours until they are there).
- Where the game's ticket bars are (they are emptied each time the player enters the playing scene while the mode
  runs): "GIFTS DELIVERED" in the game's message lettering and under it each team's count in the game's figures
  (white, as its ammo count) beside its nation's small flag, your team on the left, "+N" rising as a team scores. No
  bars since D614 (TekRantGaming, 14 Dec 2026: they read as Conquest's tickets; "we just need gifts delivered and a
  number"); the round's countdown between the two counts in the game's match clock lettering (red and pulsing in the
  final two minutes), the game's own clock hidden. Right of the game's flag row: "SLEIGH IN 0:42" in the minute before a run, "THE
  SLEIGH IS OVER THE ISLAND", "DOUBLE PRESENTS" (the final two minutes).
- The feed on the right, no boxes, the side's small flag first: "Name +1 DELIVERED", "Name +5 GOLDEN PRESENT",
  "Name STOLE", "Name RECOVERED", "Name +1 INTERCEPT", "Name COAL".
- Carrying: "CARRYING A PRESENT" (or "CARRYING THE GOLDEN PRESENT") in Artbrush over the game's bottom panel, with
  "Bring it to the green marker: a tree your team holds", and the nearest tree that takes it under a green flag marked
  "DELIVER HERE", with the game's arrow at the screen's edge when it is off screen. With no such tree: "No tree takes
  it now: take a flag or go home".
- Markers: the trees under the game's conquest flags (your team's blue, the other team's red, nobody's white; "TREE"
  or "HOME TREE"), carriers within 150 m (their names over their heads in their team's colour), dropped presents
  within 100 m (the game's tagged corners, their seconds left), the golden present always (the game's gold objective
  diamond; also its carrier).
- Banners, in the game's capture message manner (an Artbrush title, its line under it, no box): "PRESENT RUN" at the start, "YOU HAVE A PRESENT", "STOLEN!", "INTERCEPT", "KRAMPUS'S COAL", "THE SLEIGH IS
  COMING", "GOLDEN PRESENT DROPPED", "NAME HAS THE GOLDEN PRESENT", "GOLDEN PRESENT DELIVERED", "DOUBLE PRESENTS",
  the winner or "A DRAW" at the end; a tick each of the last ten seconds.
- Sounds from a place are heard only within their reach (14 Dec 2026, `xmas_sfx::Falloff`: docs/CHRISTMAS-CORAL.md
  "Sounds"): a present's rustle 120 to 300 m, a chime or pluck 200 to 250 m, a golden present 600 m, "Ho, ho, ho!" 1,400 m.
- Sounds, recordings since the polish pass (see docs/CHRISTMAS-BOSS.md "Sounds" for how they are made and mixed):
  wrapping paper rustling (pick up), a glockenspiel chime (deliver) and a glockenspiel run (the golden present), a
  plucked string (steal, intercept), a poof of smoke and a growling demon's laugh (Krampus's coal), sleigh bells and
  "Ho, ho, ho!", a hand bell for banners, a clock's tick, a "tada" fanfare at start and end.
- All of it in the six languages (`bf/lang/*.json`, machine made as the rest: native speakers should check).

## Bots

Bots play the mode (`xmas_presents::BotGoal`, asked by bots.cpp each think):

- A bot carrying a present heads for the nearest island tree that takes it (its team's, or nobody's); with none,
  its team's nearest flag (to take it); its home tree on the carrier only when within 80 m. While carrying it keeps that goal over any other plan.
- Half the bots (by a hash of the player, so it is steady) are **runners**: they fetch the nearest present (at most two
  bots after each present, eight after the golden one), a dropped present within 40 m and the golden present within
  250 m. With `"neutral_trees": false`, while their team holds fewer than two flags only 30 % run. The next 20 % are **hunters**: they chase the other
  team's carriers within 250 m. The rest take flags as before.
- A bot still on a carrier's deck (within 120 m of a home tree) takes no goal of the mode's, so it boards a boat or a
  plane to the island as it always does (run p2, before: runners sent from the deck at a present on the island walked
  past the boats, and in 4 minutes only 6 presents were picked up, none by the US).

## How it is built

| Part | Where | What |
|---|---|---|
| Shared facts | `bf/src/xmas_presents_shared.h`, `xmas_presents_sites.inc` | the rules' numbers, the 57 sites (26 middle), the sleigh's way, the state message (comms kind 20, big endian, version 2: heights in centimetres, each tree's ground round its foot) |
| Layout | `tools/xmas_presents/layout.py` | measures the sites on Iwo Jima's height map, objects and vegetation; writes the .inc |
| Rules | `bf/src/xmas_presents.cpp` (dedicated server) | the round's detection (Iwo Jima's flags), trees from `WorldFlags`, pick ups, carriers and drops from `WorldPlayers`, deliveries, the specials, the points, time up (match_rules.cpp), the ticket hold (xmas_boss.cpp), kills (server_stats.cpp), the bots' goals (bots.cpp) |
| Host | `server/xmas_presents.py` + `server/gmhost.py` | `"presents"` in events.json (true, or tuning: `minutes`, `count`, `carry_max`, `kill_points`, `intercept_points`, `golden_points`, `coal_every`); writes `presents_mode.txt`, relays `presents_state.bin` as kind 20 |
| Players' game | `bf/src/xmas_presents_client.cpp` | kind 20 (from official Reborn servers only), the scene, HUD, sounds, banners, the test camera |
| Drawing | `native-x-renderer/src/xmas_boss.cpp` (BossScene kinds 22 to 25) | the fir trees, the piles, the presents on the ground, the carried present (on the nearest drawn soldier: `christmas_hats.cpp` `ChristmasHeadNear`); the sleigh, parachute, beam, sparks and coal as Santa's Air Raid's |

**On the ground** (polish pass, 14 Dec 2026; TekRantGaming: "not all presents touch the ground. Some float in the
air ... It looks bad"): the sites' heights come from the height map, which knows nothing of the level's objects and is
smoothed between its 1 m samples, and a dropped present took its carrier's height. The server now puts every present
on the level's real ground with the game's own ray test against its collision (terrain, bunkers, rocks, decks:
`xmas_boss::GroundAt` in bots.cpp, the bots' `Ray`), under its middle and 8 points 0.7 m round it (its corners). It
stands at the lowest of them, 3 cm in, so on a slope it sinks into the high side and no corner hangs (at most 0.3 m
under its middle, so a ledge beside it is not followed down). A site's ground is found once a round (9 rays, 4
footings a server tick); a dropped present's from 1.5 m over its carrier down to the sea (none: it floats at the
water). The heights go to the players' games in centimetres rounded down (decimetres rounded to the nearest had held a
present up to 5 cm up). Each tree's ground at 16 points round its foot (8 ways at 1.1 m and 2.6 m) goes with it, and
the renderer stands every present of its pile on that ground, the lowest under its 4 corners: 10 in a ring at 1.5 m,
8 further out, 6 small ones by the trunk and the last 6 each on top of one of the first ring's (the old rings 2 to 4
stood in the air over the gaps of the first). A dropped present no longer bobs 8 cm up and down.

The trees moved too: a tree stood at its flag's place, which on the island is 0.9 to 1.2 m over the ground (run ga3:
the ground round all five island trees that much below), so the trees and piles were a metre up; on a carrier the
flag stands up on the ship's island, 19 m over the deck, which also put the home tree beyond the 12 m a carrier may
be above or below a tree to deliver (nobody on the deck could). Each tree now stands on the ground under its flag
when that is within 3 m, else on the lowest flat ground 5 to 18 m round it (the deck), the nearest. A site whose real
ground is over a metre above the height map's has an object on it (sites 41 and 42 stand by huts' walls, half inside
them, and the ray met the roofs 3.6 m up): it is not used again and its present goes to another site.

The carried present needs the soldiers' head draws, which the hats read. The hats stay off (D427); the head draws are
read only while the mode draws a carrier (`ChristmasHeadsWanted`: the hats' switch, or a carrier in the last 1.5 s),
and nothing else of the hats runs.

Tuning on the event server (events.json):

```json
{"christmas": true, "presents": {"minutes": 20, "count": 24, "carry_max": 1, "kill_points": 0,
 "intercept_points": 1, "golden_points": 5, "coal_every": 10, "neutral_trees": true}}
```

`"presents": true` is the same with every default.

## Tests

Local dedicated server on Iwo Jima (bf-dev, NativeXRenderer), registered as official with a throwaway key, the event
server's events.json `{"christmas": true, "presents": ...}`, bots, the scripted test player auto joining (window in the
background, sound on), `BF_DEV_PRESENTS_CAM=1` (the test camera: a carrier, a tree, a present, the sleigh, the golden
present, 6 s each, at a standing soldier's eyes) and `BF_DEV_NO_IDLE_KICK=1`. 13 Dec 2026, RTX 4070 Ti, 3200x1800.
The runs' logs and pictures are in the worktree's `runs\` (not committed).

| Run | Set up | What it showed |
|---|---|---|
| p2 | 4 min, 22 players (21 bots) | the round found, the 7 trees (homes on the carriers), trees following their flags, both sleigh runs, golden pick ups, coal, double presents, time up, **round 2 ran the mode again**. Found: a golden present landed under water (Iwo Jima's sea is at 5.3 m, not 0: the sites measured again), the sleigh line over the flag icons (moved under them), bots sent from the carrier decks walking past the boats (fixed: no goal on the deck) |
| p3 | 8 min, 22 players | bots ashore by 72 s; 12 pick ups, 8 deliveries by both teams, the golden present delivered **+5** and, in the final 2 minutes, **+10** (double), double deliveries +2, coal 3 times; Japan 20 - US 5; round 2 again |
| p4 | 7 min, 64 slots, 62 bots | 20 pick ups, 10 deliveries, **carrier kills +1 each** ("Yamada Yoshio (Japan) +1 an intercept (Hank Wilson carried a present): US 3 - Japan 1"), drops, recoveries, coal 4. Found: a killed carrier "recovered" its own present in the same tick (fixed: a soldier just named killed picks nothing up for 5 s) |
| p5 | 5 min, 62 bots, `BF_DEV_PRESENTS_TIE=1` | **the draw**: "time is up: US 7 - Japan 7: a draw", the game's "IT'S A DRAW!" with "A DRAW: CHRISTMAS IS SHARED"; the golden present delivered; first person frame bursts (below) |
| p6 | `"presents": false`, 16 bots | **plain Iwo Jima**: "the event server's mode is off", the game's ticket bars, no panel, no trees, the boss pass 0.000 ms |
| p7 | **20 min, `"presents": true`** (every default), 62 bots | the whole round: 93 pick ups, **75 deliveries**, 2 golden (+5 each), **8 steals**, 1 recovery, **12 carrier kills**, 6 coal, double presents at 18:00, time up at 20:00 (Japan 64 - US 39), round 2 again. The sleigh: warned at 6:50 and 13:50, over the island at 7:00 and 14:00, the golden present down at 7:20 and 14:20. **A carrier in a vehicle**: "Henry Sullivan (US) carrying a present boards a Sherman", drove 300 m with it, was killed in it (Japan +1), and Japan stole the present 3 s later. No exception or crash in any run |

**Polish pass** (13 Dec 2026, branch xmas-polish, `xmas-polish\scripts\xt.ps1`; runs in that worktree's `runs\`):

| | p7 (before: held trees only) | p1 (after: trees nobody holds take presents too) | pb1 (after) |
|---|---|---|---|
| Set up | 20 minutes, 62 bots | 8 minutes, 62 bots | 20 minutes, 62 bots |
| First delivery | about 200 s | about 150 s (90 s in its round 2) | 117 s |
| Deliveries | about 18 in the first 8 minutes | 26 and the golden present | 85 and both golden presents: US 78 - Japan 39 |
| Carrying a present to a tree (median, 90th percentile, longest) | 34 s, 254 s, 746 s | 38 s, 146 s, 158 s (p2: 26 s, 51 s, 103 s) | 46 s, 142 s, 389 s |

p2 (5 minutes, `BF_DEV_PRESENTS_TIE=1`, the bots' detail log): the draw again ("US 10 - Japan 10: a draw") and round 2
ran the mode again. pb1: the sleigh at 7:00 and 14:00, intercepts 11 and 4, steals 7 and 2, Krampus's coal 5 and 2,
round 2 ran the mode again. The time to the first presents is mostly the crossing: every soldier spawns on a carrier at sea
and needs a boat or a plane (bots ashore at about 70 s).

**Frame bursts** (p5, `BF_DEV_PRESENTS_BURST=1` with `NXR_FRAME_DUMP=<dir>,rain,90,2`: 22 to 23 frames in a row of
each view at eye height): the tree (frame to frame change 1.1 of 255 on average: only the snow), a present on the
ground (1.2 to 1.3), a carrier running with the golden present on his back (11 to 12 as the camera follows him, three
frames 23 to 35 where the test camera turns with the bot's yaw; the present stays on his back in every frame). Looked at
in the pictures: the trees at every flag (lights in the holder's colour, baubles, the star; the lights made smaller and
warm white after p3, where they read as big white diamonds), piles, presents with ribbons, the golden present's glow and
beam, the parachute, the sleigh over the island, the carried present on soldiers of both teams (lowered between the
shoulder blades after p2, where it sat at the head), the HUD (points panel, sleigh line, carrying line, markers, feed,
banners), and the Christmas look on Iwo Jima (snow on the ground, palms and huts with lights, the uniforms, falling
snow).

**On the ground** (14 Dec 2026, Iwo Jima, 4 bots, `BF_DEV_PRESENTS_ALLSITES=1` (a present at every site, none taken
up), `BF_DEV_PRESENTS_PILE=30` (every tree's pile full), `BF_DEV_PRESENTS_CAM=2` (the ground tour: every tree from 6 m
at 1.2 m over its foot and every present from 3 m at 0.9 m over it, two sides each, 128 views) with
`NXR_FRAME_DUMP=<dir>,rain,520,3,4`; pictures and pairs in `xmas-polish\evidence\ground`):

| | gb3 (before: `BF_DEV_PRESENTS_NOGROUND=1`, `NXR_XMAS_OLD_PILE=1`) | ga3, ga4, ga5 (after) |
|---|---|---|
| The 57 sites | at the height map's height: the real ground under them 0 to 0.53 m lower (6 sites 0.33 m or more: a present in the air with its shadow under it), sites 41 and 42 half inside huts | each on the ground found under its corners; 41 and 42 not used (their real ground 3.6 m up, the huts' roofs) |
| The island trees | at their flags, 0.9 to 1.2 m over the ground; piles a block of boxes in the air, upper rings over the gaps | on the ground; every present of a pile on it, the LIGHT tree's on its slope (-0.6 to +1.1 m round it) |
| The carrier trees | on their flags up on the ships' islands, 19 and 25 m over the decks, piles in the air over the sea | on the flight decks beside the islands, 5 and 8 m from the flags (ga5); all 16 points round them on the deck |

The rays: about 600 at a round's start (57 sites x 9, 7 trees x up to 100), spread at 4 footings a server tick.

**GPU cost** (the renderer's own sections, every 600 frames, p7, 3200x1800 rather than the budget's 1280x720): the
mode's drawing ("Christmas boss") 0.139 ms a frame median, 0.184 at the 95th percentile; with its effects and the rest
of the Christmas look (decorations, palm lights, models) about 0.21 ms median, under the event's 0.5 ms.

## Known limits

- **Bots are slower than players** at the start: they spawn on the carriers and need a boat or a plane, so the first
  presents are picked up after about 90 s and the first delivered after 90 to 150 s (polish pass, p1). They deliver steadily after that (75 in 20 minutes in p7). They do not
  dodge or plan routes for carrying; hunters chase carriers within 250 m.
- **The home trees stand on the carrier decks** (Iwo Jima's bases), far from the island: in practice teams deliver to
  the island trees they hold or nobody holds. (Until the polish pass's ground fix they stood up on the ships' islands,
  19 and 25 m over the decks, out of reach: no delivery to a home tree from the deck could count.) Bots carry home only when already within 80 m of their home tree.
- **A carrier in a vehicle**: the present is drawn on the soldier drawn nearest the carrier's place; where no soldier is
  drawn (inside a tank) it is drawn at the carrier's place, on the vehicle.
- **The hats' head reading** runs while a carrier is drawn (the hats themselves stay off): a small cost on the render
  thread, measured inside the sections above.
- **Translations** of the 38 new lines are machine made, as the rest: native speakers should check them.
- **The test camera's carrier view** follows the server's yaw of a bot, which turns in steps (a dev tool only; the
  players' own view is the game's).
- **Not tested**: a human player carrying a present (only bots carried in the tests), a full server of humans, the
  Linux server, an older game joining (by design it ignores kind 20 and sees a normal Iwo Jima round).
