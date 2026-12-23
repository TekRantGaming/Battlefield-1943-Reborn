# Bots and Custom Match options

Added from 18 to 19 Nov 2026 on `local/pc-improvements`, and still being worked on. This page describes the code as it
was on 19 Nov 2026; upstream's bot changes of 20 Nov, merged on 20 Nov, are summed up just below and change some of
what follows. Where something has only been seen in developer test runs, or not at all, it says so.

### Upstream's changes of 20 Nov 2026

Bots now run on every server as back-fill (TekRantGaming's commits, merged into this branch on 20 Nov):

- **Back-fill** (0fb2d849): bots take the room humans leave but 2 slots, so a joining player always gets in. Past that,
  a bot leaves from the side with more players (a dead one at once, a living one at its next death), through the game's
  own removal of a player; when a player leaves, a bot joins again.
- **The [BOT] tag** (7d2ce31b): every bot's name starts with the clan tag `[BOT]`, in the scoreboard, kill feed and name
  tags. "bot" is a reserved tag that players cannot take (in the game's text filter and the backend's).
- **Waiting on an empty server** (7d2ce31b): with no human on the server the bots stand still and cost almost nothing,
  until a player joins.
- **The landing craft** (26b9992d): a bot whose flag is across the sea takes a boat from its carrier, as driver or
  passenger, waits a few seconds for others, drives the way players drove (or straight for its flag) and gets out on
  the beach with the game's own button. Bots riding with a player get out where the player stops.
- **End of round names** (4e189d87): each bot gets a user id of its own, so every bot shows under its own name at a
  round's end (the "same name in every slot" bug).
- Through round changes, Linux servers, and an optimization pass (2ef4482f, 2c956e16, 350542a6).

In the merge, bots in a tank's or a plane's driver's seat drive them with this branch's code (b28008c6), and every
other seat uses upstream's riding and boat code.

- **Bots**: computer players that join a match, take flags, fight, learn each map from the players and talk in the
  text chat. Decision D198, mostly `bf/src/bots.cpp` and `bf/src/bot_chat.cpp`.
- **Custom Match options**: game mode, a map rotation submenu, tickets, match time and a dynamic storm, beside the
  Bots row. Decision D209, mostly `bf/src/match_rules.cpp`, `bf/src/gm_host.cpp` and the Custom Match page in
  `bf/src/game_menu_launcher.inc`.

The decisions are in `bf/third_party/native-x-renderer/docs/decisions.md`. How dedicated servers are run in general is
in [SERVER.md](SERVER.md).

## Bots

### What a bot is

The game has no AI of its own: the engine's AI data types are still in the executable, but no code thinks, finds a
path or aims for a soldier. So a bot here is a player made by the server itself (D198):

- It is made by the game's own player manager, with no network connection behind it, and given a team, a kit and a
  spawn point the way a joining player is.
- Once every server tick it is fed input as a client's message would bring it (the sticks, the buttons and the aim),
  through the same input step the game uses for a human.
- Everything runs in the server process. Every player's game sees ordinary players: soldiers in the world, names on
  the scoreboard, kills in the kill feed. Nothing has to be installed on the players' side.

Because a Custom Match is a hidden dedicated server started by the player's own game, the same code gives bots for
offline or LAN play and for real servers.

### How bots join

- **How many:** the Bots row of Custom Match (0 to the match's size), or `--bf_bots=<n>` on a dedicated server. 0 (the default)
  means no bots.
- **When:** about 10 seconds after a level is up. A bot that dies spawns again about 5 seconds later.
- **Which side:** each bot joins the side with fewer players at that moment, human players counted, so they come out
  half on each side. A bot keeps its side through the round's start (the game's own round start would otherwise
  re-team every player).
- **Never more than the free slots:** the server adds bots only up to the room the human players leave, counted
  against `bf_gm_max_players` (24 by default). This came from a match on 19 Nov 2026 with 23 bots and the player: one
  side was full and the 23rd bot got no team and never spawned.
- **Late joiners:** since 20 Nov a bot leaves to make room for a joining player (see "Upstream's changes" above).
- **Where they spawn:** at their own side's soldier spawn points. Spawn points that put the soldier straight into a
  vehicle are skipped once seen.
- **Class (0.4.8.6, bots2-0486):** one of the side's three kits, chosen at every spawn by quotas
  (`bot_brain.h` `ChooseClass`, TekRantGaming's pick of 1 Dec 2026):
  - at least one Scout for every five bots of a side;
  - no class above 45% of a side's bots;
  - a squad leans away from a class it already has (x0.6 a squad mate in it, as RCBot2 does);
  - the rest by how often human players pick each one (see "What bots learn").

  Before, the players' picks alone chose (about 40% Infantry, 45% Rifleman, 15% Scout from the shipped set), with
  nothing to balance a side: in one 30-bot Guadalcanal match 14 of the US side's 26 spawns were Infantry, the bazooka
  class. The server log gives the classes on each side every 30 s ("classes (Infantry/Rifleman/Scout)"). A bot only
  ever holds its own kit's weapons (the game's kit gives them).
- **Names:** a first and a last name for their side, from our own lists of common 1940s names: American given name
  first for the Marines, Japanese family name first for Japan (for example "Eugene Ross", "Fujita Makoto"). At most 15
  characters, the limit of a player's name, and never the same as another name on the server. Since 20 Nov every bot
  also wears the clan tag `[BOT]` (see above).
- **Idle kick:** bots are never kicked for idling.

### Flags and objectives

- A bot goes for the nearest flag its side does not hold and captures it by standing in its capture area. It keeps
  that goal until its side holds the flag, for 60 seconds at most, so it does not turn back and forth.
- Part of the time it defends instead: it goes to its side's nearest held flag. How often depends on how much the
  human players attack or defend (see "What bots learn").
- At a flag it moves between spots, new ones every 6 to 12 seconds. Two times in three it picks a spot its side has
  fought or waited from before, and it faces where enemy kills came from.
- If it cannot reach the flag's pole (two plans in a row ended short of it), it goes to a spot 6 to 14 m round it.
- Only Conquest flags are known to the bots. They play no other objective yet (see "Known gaps").

### Fighting

Rewritten for 0.4.8.6 (29 Nov 2026, TekRantGaming: "No wallhacks. No permanent enemy tracking. No omniscient
awareness"). The rules are in `bf/src/bot_brain.h` (plain arithmetic, tested by `bf/tests/bot_brain_tests.cpp`) and
how they read the game in `bots.cpp` (`Perceive`, `Think`). See "Perception and combat (0.4.8.6)" below for the reasons
and the measurements.

- **Sight:** a cone of focused vision round where the bot's head points (100 degrees across and about 105 high at the
  regular level), a wider band (150 degrees) that notices only movement and gunfire, and nothing behind it. Soldiers
  are noticed up to 110 m, vehicles up to 230 m. Anything in the cone must be in line of sight by the game's own ray
  test from the bot's eyes to the enemy's chest, head or hips (a vehicle's hull): the level, buildings, rocks, trees,
  vehicles and soldiers stop it, and a ray the game could not cast counts as no sight. A player who has crouched (its
  ChangePose presses, input concept 15, counted) is looked for at a crouching soldier's height and is harder to make
  out.
- **Spotting takes time:** awareness of each enemy builds while it is in sight, quickly near the middle of the view,
  close, moving or firing, slowly at the edge, far off or standing still, and a head over a wall at 40% of the speed.
  Out of sight it fades. An enemy is spotted at full awareness; only then can it be fought.
- **Hearing:** gunfire (70 m, a vehicle's gun twice that), sprinting (14 m) and walking (6 m) feet, engines (60 m) and
  planes give a rough place (2 m plus 15% of the distance off) and suspicion, never a spot: the bot turns to look.
- **Under fire:** an enemy firing with its aim on the bot tells it the rough way the shots come from; it turns to look
  and may take cover, but must still see the shooter to fire back.
- **Callouts:** a bot that spots an enemy tells its side; bots within 90 m of the place hear it a second or two later,
  4 m off, and look that way (suspicion only).
- **Memory:** a spotted enemy's last seen place is kept 9 s (6 to 15 by level). The bot watches that place, may go
  carefully to it (rarely into several enemies, never after the memory is gone) or throws a grenade there (see
  "Grenades" below) if it has
  one and the enemy went behind cover 8 to 26 m off. It never fires at an enemy it does not see.
- **Reaction:** from spotted to the first shot 0.32 to 0.62 s (by level), slower for a surprise, quicker for an enemy it
  was already looking for.
- **Aim:** an error when it takes a target, bigger the further it had to turn, settling over about a second to a sway
  that never goes; more sway for a moving target or while it moves itself; the aim lags a moving target by 0.2 s. It
  turns at most 3 radians a second, slowing onto the point. The trigger is held only while its aim sits on the point
  it aims at (the target's size at that range), so its hits come from that error, not from a perfect line.
- **Fire:** bursts (an automatic's as the players fire them), a rifle's taps, a bolt-action's single shots. A soldier
  beyond 30 m within its weapon's reach: the bot stands, aims down its sights and fires, with a side step now and
  then, as a player does; out of its reach it closes in. Before (run dmg7_wake24, Wake, 24 bots) 80% of the bots'
  trigger time was at 50 to 100 m, walking in and side stepping from the hip: 0.27 hits a second of trigger. After
  (dmg8_wake24): 1.03 hits a second, its fights nearer (25 to 50 m the most). Kills moved less (9 to 10 in 374 s):
  most hits at range are small (the game's damage falls off with distance, two in three under 15) and soldiers heal
  between them.
- **Range and plans:** a bot fights at its preferred range (closer when further, back when much nearer). Every 1.5 to
  3 s it weighs its plan (`bot_brain.h` ChoosePlan): fight; **cover** when fire comes its way, after a long exchange in
  the open or against a tank (a grid cell 3.5 to 10 m off that the enemy's eyes cannot see, by the game's rays);
  **retreat** when outnumbered with nobody of its side near; **avoid** a tank it has nothing for (to cover from it, or
  back to its side's nearest flag).
- **Dynamic aggression (`bf_bots_dynamic_aggression`, on):** when the human players on the other side are well
  ahead, a side's bots press harder. Every 2 seconds the server compares the humans' kills of that side's bots with
  its bots' kills of humans (older kills fade, half gone in 2 minutes) and the flags each side holds. The side's
  aggression, from 0 to 1, rises toward that over 90 seconds at most and falls back over 3 minutes. Level ground, or
  humans only a little ahead, keeps it at 0.
  - From 0.25: a bot that sees an enemy tells the bots of its side, which face that way as they go (for 5 seconds),
    and bots attack more often than they defend.
  - From 0.5: bot-led squads join each other's attacks on one flag and defend less, a squad leader waits 50 to 100 m
    short of the flag it attacks for two of its squad (12 seconds at most), two bots in three come at a flag from the
    side (a point 30 to 60 m off the straight way), and a third bot may take a tank. A bot squad leader calls the push
    in Team chat.
  - From 0.6: a bot goes after an enemy another bot saw within 45 m.
  - All the way up: the bots fight closer (preferred range down to 70%), aim up to 30% better, settle their aim faster,
    sprint more and pause less between bursts.
  - Not yet seen in a match.
- **Weapons:** a bot reads its kit's weapons in slot order (the soldier data's weapon list at +0x1B8, its count at
  +0x1B0; until 26 Nov 2026 the list was read at +0x1A8, which held no weapons, so no bot ever used anything but its
  gun) and tells the anti-tank weapon (M18, M18_jap), the rifle grenade (M1Garand_rgl, Type5_rgl) and a thrown grenade
  (US_Pineapple_Gren, Jap_Type97_Gren) apart by their names; the server log lists each kit's weapons as the level
  starts. An enemy in a tank is fought only with the anti-tank weapon or a rifle grenade (15 to 140 m); a bot with
  neither left leaves the tank alone and goes on with its flag. It switches as a player's buttons do
  (see "Weapon switching" below) and fires only once the server says the weapon is in its hands. The
  anti-tank weapon goes at an enemy in a vehicle within 150 m (a plane only within 120 m and 40 m over the bot), the
  rifle grenade at an enemy on foot 35 to 140 m off, a thrown explosive at one 8 to 25 m off just lost behind cover.
  One shot at a time, aimed up for the distance, 5, 6 and 3 a life at most; back to its gun when the fight ends. A
  bot's kills are logged with the weapon that made them. The names matched, the slot order and the arcs (shots at 70,
  40 and 18 m/s) are guesses until a match's log shows them.
- **Equipment (0.4.8.6):** the kit's weapons are told apart by name: the anti-tank weapon (M18, M18_jap), the rifle
  grenade, the grenade, the Specialist's explosive pack (Expack, Expack_Jap: never used before 0.4.8.6), its pistol and
  the Support's wrench, and the primary's kind (bolt-action, automatic, rifle). A tank gets the anti-tank weapon (8 to
  140 m) or a rifle grenade (15 to 110 m), never rifle fire; a Specialist stalks a tank that does not point its gun its
  way to a point 6 m behind it (on to where it last saw it when the hull hides it), throws its pack from under 10 m,
  keeps the detonator in hand, backs off and sets it off from 12 m (with the pack in hand LT, input concept 11,
  throws it and the trigger sets it off: the game's own prompt, "LT throw charges, RT detonate charges", run
  pack6_human; until 30 Nov 2026 the bots pulled the trigger to throw, and no pack ever left their hands); a bot
  with nothing for a tank gets out of its way. In cover after a shot, a bot peeks back out to fire again. Tank trials
  (30 Nov 2026, runs tank4 to tank7): a Support bot against a moving Sherman spotted it in 0.27 s and went cover,
  rocket, peek, rocket, cover (4 rockets); an Assault bot fired 6 rifle grenades from 20 to 35 m; a Specialist
  stalked, threw from 8 m and set the pack off from 12 to 13 m. A jeep's or a boat's crew gets the anti-tank weapon
  or rifle fire; a low plane the anti-tank weapon. A Specialist with its bolt-action takes its pistol under 12 m. A
  bot that hears or is told of a tank and has something for it goes to meet it, 45 m short.
  **Until 30 Nov 2026 none of this happened in the game:** the
  bots asked for their weapons with SelectWeapon1 to 4, which the server ignores, so every "rocket", rifle grenade,
  grenade and pack was a shot of the bot's gun (a client's pictures, run heavy2: a Support bot "firing its M18" with
  its Thompson in its hands), and no tank took damage. Fixed by weapon switching below.
- **Weapon switching (0.4.8.6):** the server keeps the name of the weapon in a soldier's hands (the object at the
  soldier's +0x200, a string at +0x13C..+0x140, empty until a life's first switch). A player's buttons, read from it
  (runs pady1 and weap5_k0 to k2): input concept 17 swaps the gun and the kit's secondary (Thompson and M18_US,
  Garand and US_riflegrenade, m1903 and m1911), 18 takes the grenade (US-HG; the trigger throws it and the gun comes
  back) or the Specialist's explosive pack (Expack_US, still in hand after the throw), 9 and 19 together the tool or
  blade (Wrench_US, bayonet_US, Knife); SelectWeapon1 to 4 and 20 do nothing. A bot presses the button for the kind
  it wants every 0.7 s until the server's name is that kind, gives up after 6 tries (back to its gun), and fires
  0.25 s after it has it. The names each kit's weapons show in a bot's hands are logged once
  ("in a bot's hands is its ..."). Run dmg5_guad24 (24 bots, Guadalcanal, the developer damage log): the M18, the
  rifle grenade and both sides' grenades in hand; two Chi-Has hit by bot rockets from 21 to 31 m, one from 100% to
  15% and 3%, the other to 64% and 29%. Every hit came from under 32 m and one rocket at 125 m and the rifle grenades
  from 57 to 74 m missed, so a bot takes its anti-tank weapon to a tank within 90 m and its rifle grenade within 60 m
  (a light vehicle 90 and 70 m).
- **Difficulty (0.4.8.6):** `bf_bots_difficulty` 0 recruit, 1 regular (default), 2 veteran, 3 elite sets all of it
  (see "Bot settings"); higher levels notice, react, aim and decide better and remember longer. No level sees behind
  itself or through anything.

### Perception and combat (0.4.8.6)

TekRantGaming's brief of 29 Nov 2026 asked for bots that "see what they are supposed to see" and "play by the same
fundamental rules as human players". What the bots did until then, and why players saw wallhacks:

| Before 0.4.8.6 | Effect |
|---|---|
| Any enemy within 12 m counted as seen, whichever way the bot faced ("as if heard") | it turned and shot at players behind it |
| Once it had a target, its field of view was not checked again | it tracked a player all the way round behind itself |
| A ray the game could not cast counted as a clear view | sight through anything, now and then |
| A lost enemy was fought 2.5 s at its last place, and fired at for 0.5 s after it went out of sight | shots into the wall a player had just stepped behind |
| Spotted, aimed and fired in one think (a quarter second) | instant lock |
| A tank's gun saw all round; a pilot knew every enemy soldier near its flag | omniscient vehicles |
| Bots without an anti-tank weapon ignored a tank and walked on | walking at tanks |

How the new rules read the game (`bots.cpp`):

- **BuildActors**, once a tick: every soldier's place (its vehicle's when it sits in one), speed, whether it fires
  (a human's trigger from its input; a bot's own) or sprints, where it aims (a human's input aim), its vehicle's kind
  (tank, plane, light).
- **Perceive**, at each think (and from a tank's gun sight or a plane's nose, with a wider cone and the rays started
  outside the hull): hearing, being shot at and callouts first (no rays), then up to 4 lines of sight to enemies in the
  cone (the target and one spotted enemy always; the others within 0.5 ms of rays a tick; a pair's answer is shared
  0.3 s between the two soldiers, since sight is about the same both ways). Each bot keeps up to 12 contacts.
- **Think**: the target (a spotted enemy in sight; one with an anti-tank weapon puts tanks first), its weapon
  (`ChooseWeapon`), its plan (`ChoosePlan`), the aim, the trigger, and the moves (`FindCover`, `RetreatPoint`). With no
  target: grenades where an enemy was lost, pursuit or watching, looking at sounds, cover from unseen fire, meeting a
  tank it was told of.

Telemetry:

- `bf_bots_audit` (`BF_BOT_AUDIT=1`): a line every 30 s with an independent check, by its own rays, of what each bot on
  foot fights: targets taken from behind or with no line of sight, shots fired with no line of sight, the time from
  spotting to the first shot (in the sighting it fires in: an enemy spotted, lost and seen again counts from its
  coming back into sight); and the perception's own counts (spotted by sight, sound, fire, callout; looks the ray
  budget did not allow).
- `BF_BOT_DAMAGE_LOG=1` (developer builds, the server): every hit the game deals, as its own damage handlers see it:
  a vehicle's (the amount and its health before and after), a soldier's (the amount, the shooter and the distance
  between them; the shooter is the player at **(giver) - 220, as the game's own handler reads it) and a prop's.
  Hits per distance against the audit's shot samples give the bots' lethality.
- `BF_BOT_INPUTLOG=1` (developer builds, the server): each human player's presses as they change, with the weapon
  in its hands: which button brings out, throws or sets off what.
- `bf_bots_log_perception` (`BF_BOT_PERCEPTION=1`): every sound noticed, spot (how far, how many degrees off the view,
  how long in sight, the reaction), loss of sight, plan, cover place and weapon pick, with the reason.
- The developer scenarios (`BF_BOT_SCENARIO`, developer builds, with `BF_BOTS=2 BF_BOT_SCENARIO_TEAM=1`): the first bot
  observes, the second stands in for an enemy player; each trial's place is found from the grid round the observer, on
  any map. `wall` (the stand-in behind a solid wall 6 to 22 m off: no ray reaches its head, chest or hips; it stands,
  side-steps, then fires at the observer), `clear` (the same in clear sight), `behind_walk` and `behind_run` (it walks
  or runs up to the observer's back), `break` (in sight 7 s, then behind cover), `tank_still` and `tank_move` (the
  stand-in drives a tank; the observer's kit from `BF_BOT_SCENARIO_KIT`, 0 Support, 1 Assault, 2 Specialist, or none
  with `BF_BOT_SCENARIO_NOEQUIP=1`). With `BF_BOT_SCENARIO_HUMAN=1` the test's own scripted player is the stand-in and
  the observer walks to its place round the player (for first person pictures). One line a trial: "BF bots scenario
  ...: heard, turned, spotted, first shot, shots with no line of sight, awareness at most".

Measured, server only (no humans, `BF_BOTS_PLAY_ALONE=1`), the same shipped grid, 5 minutes:

| Wake Island, 24 bots | before | after |
|---|---|---|
| shots fired with no line of sight to the target (samples every 0.25 s) | 88 of 258 (34.1%) | 1 of 115 (0.9%) |
| targets taken with no line of sight | 20 of 115 (17.4%) | 0 of 42 |
| targets taken over 60 degrees off the bot's facing | 7.8% | 4.8% (peripheral movement or a sound first) |
| server ticks | 60 | 60 |

With the later fixes (run sight_wake3): 0 of 517 shot samples with no line of sight, 1 of 167 targets taken with
none, no target taken from outside the peripheral view (over 80 degrees off), the bots' thinking 0.08 ms a tick.

62 bots on Guadalcanal (64 slots, 7 minutes, CPU load 5 to 15%): the released code 5.74 ms a tick (thinking 0.38),
the new code 5.31 to 5.51 ms (thinking 0.25), 60 server ticks both; 0 of 650 shot samples blind.

The scenarios (run scn_guad4, Guadalcanal, bots): in clear sight 29 to 35 m, spotted in 0.3 to 0.5 s, first shot 0.8
to 1.1 s; behind a wall 20 m away while the stand-in fired at it, heard and turned to the sound, never spotted, never
fired; walked up to from behind (20 m), heard at about 6 m, turned and spotted 1.1 s later, first shot 0.5 s after
that; run up to from behind, heard at once, turned once close; behind cover after being shot at, no shot after it got
there. With the test's own player as the stand-in (runs hum_guad6 to 8, first person pictures): behind a wall 25 m
away, never noticed; in clear sight 21 to 26 m, spotted in 0.3 to 0.55 s, first shot 0.8 to 1.1 s; the player walking
up to a bot's back from 13 m was heard at 5 m, the bot turned, spotted the player 1 s later and fired 0.65 s after.

Known: with all bots on both sides (no humans) the new bots kill fewer of each other than the old ones (12 to 14
against 33 to 45 in 7 minutes with 62 bots): they wait to spot and react, take cover and fall back, and never fire
at what they cannot see. Their aim model was corrected on 30 Nov (a settled aim was off by its full sway every shot).

### Grenades (0.4.8.6, bots2-0486)

TekRantGaming, 1 Dec 2026: "I don't want the bots to constantly throw grenades, as that would be annoying, I think it
would be nice to have that behaviour in there where they can throw grenades"; his pick: occasional.
- **When:** once a second a bot with a grenade left scores the enemies it knows of (`bot_brain.h` `GrenadeScore`,
  YaPB's and Game AI Pro's pattern). Worth a grenade:
  - two or more enemies within 4 m of each other;
  - one just gone behind cover (or showing only its head over it);
  - one dug in (not moving for 3 s) out of sight;
  - one in a flag's area.
- **Never:**
  - under 9 m (its own blast) or over 30 m;
  - with one of its side within 6 m of the spot;
  - with the arc blocked (two rays, up over the middle and down to the spot).
- **How often:** a bot waits 30 to 45 s after a throw, and a side throws at most two in any 10 s.
- **The throw:** the grenade taken (button 18), aimed up for the arc with a looser aim than a rifle's, thrown with the
  trigger; the gun comes back by itself.
- **Before:** one rule (an enemy lost behind cover 8 to 26 m off under 3 s ago), and half the bots that took a
  grenade never threw it (their aim did not settle in time).

### Getting around

**0.4.8.6 (bots2-0486): a navigation mesh, a better grid, and no more standing still.** TekRantGaming, 1 Dec 2026:
"Still quite often found bots stuck in certain locations or just standing still as if they'd given up. But still
can't figure out how to break fences." The study behind it (bot-research-0486, the shared notes) found:
- a pinned bot stopped pushing for 20 s on purpose (the "given up" bots);
- the 2 m grid treated a wall's or a fence's top as a 1.4 m step and missed doorways off a cell's centre line;
- stuck bots closed the steps round them one by one until no way was left;
- the shipped Guadalcanal and Iwo Jima grids were refused on every server;
- the melee at a fence reset itself, so one bot swung 44 times at one wall.

- **The navigation mesh** (`bot_nav.h`, `bot_nav.cpp`; Recast & Detour 1.6.0, zlib, `bf/third_party/recastnavigation`):
  - Where a map has `data/bots/navmesh/<map>.nav` (or the server's own `bots/navmesh/<map>.nav`), bots on foot route
    over it. Routes go round walls and through doorways, up stairs and ramps to upper floors, with 0.4 m kept from
    walls.
  - Its routes cost what the grid's did: often walked steps cheaper, where the side died dearer, the ways into its
    flag, 35 m round a tank it cannot hurt four times dearer.
  - Off the mesh (a deck, a vehicle's side) or in the water, a bot uses the grid; vehicles keep their own steering.
- **How a mesh is made** (developer builds, once per map; there is no level source, so the level is sampled as the
  game's own ray test sees it):
  - Run a server with `BF_BOT_NAVBUILD=1` and one bot. Every 0.2 m column of the play area (the spawns' and flags'
    120 m round) gets rays from above for its floors (up to six, 6 m apart at most: roofs, upper floors, decks).
  - Rays across at the knee and waist find what is thin: a fence, a rail, a thin wall.
  - Each column's slope is measured along the ground, up to 1 m each way (a drop or a wall ends it, so a platform's
    edge is no slope). Over 50 degrees it is no ground; over 30 degrees it is steep ground, which routes cross at three
    times the cost, only where there is no way round: soldiers crossing a steep hillside slide down it (2 Dec 2026,
    Guadalcanal's Japanese base: the route over the hill slid 3 or 4 bots a match into the strip behind the fence at
    its foot). The build log counts the columns left out as too steep.
  - Recast turns each 25.6 m tile into polygons, and the mesh is saved to `bots/navmesh/<map>.nav`.
  - Guadalcanal: 980 tiles, 47 million rays, 5 to 6 minutes on the development PC.
  - Vehicles parked at their spawns are looked through within their own size (planes 7.5 m, boats 6.5 m, tanks 4 m,
    jeeps 3 m), since they move. Fixed guns (HMG, Bofors) stay solid. The build log names each vehicle and how it was
    treated. (Until 2 Dec 2026 every vehicle had 5 m, guns too, so a gun nest's sandbags were left out of the mesh.)
  - With `BF_BOT_NAVBUILD_EXIT=1` the program ends once the mesh is saved (TerminateProcess on Windows: an ordinary
    exit hung in the null GPU's teardown).
  - The files go in `bf/data/bots/navmesh/` and ship beside the signed shared set, unsigned (TekRantGaming's choice,
    1 Dec 2026). A missing or damaged file leaves the map on the grid, and so does a file of another format version
    (version 2 since the slope rule, 2 Dec 2026: older meshes have no steep ground and are refused; make them again).
  - The meshes of 2 Dec 2026: Guadalcanal 42,990 polygons (8.6 MB), Wake Island 31,044 (6.4 MB), Iwo Jima 33,424
    (6.7 MB). Steep ground's edges split polygons, so there are 1.5 to 1.7 times as many as without the slope rule.
- **Fences:**
  - The game lets a soldier break a wooden fence with melee. The fence objects have health in the game data.
  - A bot's swing is its kit's melee weapon (the Infantry's wrench, the Rifleman's bayonet, the Scout's knife: the
    kit's melee slot, taken as a player's buttons take it), swung with the trigger, about every 0.4 s for 3 s. It
    stands at the fence facing it, within 1.3 m.
  - Before this change B on foot was pressed. B is also the game's enter-a-vehicle button, and judged from where the
    bot stood it cleared the way 2 times in 47 (run f7_guadalcanal_mesh). Earlier "broke" counts were mostly bots that
    had walked on during the swing.
  - In the mesh, something thin and lower than 1.7 m is a fence's area: routes may cross it (four times the cost of
    ground), and the point where a route enters it is marked. A bot coming to that point with something at its waist
    swings first, before pushing at it.
  - On the grid, a square where a swing cleared the way is remembered, and the next bot there swings first.
  - A swing that clears the way is logged ("broke what was in its way"); the steps there are opened again.
  - Two swings that do not clear it mark the place as unbreakable for the level (a sandbag wall, a kerb, barbed
    wire): never swung at again, and the routes go round it (YaPB's model).
  - Tries count per 2 m square for every bot, all level long: a bot going between two rocks no longer swings at the
    same one again and again (film_mid8, 2 Dec 2026), and a second bot at a place one bot already failed at counts on.
- **Getting unstuck** (`bot_brain.h` `UnstickStage`): stuck is under 0.6 m in 2 s while asking to move, forward or
  sideways. Each time in a row goes one step further:
  1. a side step (with a jump only when something is at its feet and nothing at its waist: a kerb, a step; bots
     that jumped at fences landed on top and stuck fast);
  2. backing off the way it came;
  3. a new way, with the step in front closed (on a mesh route, the spot kept off 20 s);
  4. 12 s without coming 3 m: back along its own trail (a point every 2 m it walked) to 10 m or more back;
  5. 20 s pinned: its flag given up for 2 minutes, and the trail walk again.

  It never stands still: until 0.4.8.6 a bot still pinned 25 s on stopped pushing for 20 s. A bot whose every step
  out of its square is closed by stuck closures has them cleared (the rays try again), and a search that finds no way
  is not repeated for 2 s.
  - **Frozen** (not 5 cm in 6 s while asking to move: wedged in the level's collision): it is logged with what is near
    it. It tries in turn, every 10 s: B, a jump backwards, crouching and backing out. The spot is kept off for the
    level by every other bot (the mesh's routes go round it, the grid's steps into it close).
  - **Off the mesh** (a corner the mesh left out): straight to the mesh's nearest point within 8 m, then a route.
    Off it (no polygon within 0.25 m) and stuck twice, it walks back the way it came, point by point along its trail:
    the mesh's nearest point may lie through the fence that holds it, and the way in is the way out.
  - **At its goal** (the goal on its own polygon): straight to it, with no search.
  - The cost line counts the mesh searches that gave no route by why: a start off it, a goal off it, no route,
    already there, and the walks back off it along the trail.
  - **A new life** starts with no trail.
- **The grid's steps** (`bot_brain.h` `StepWalkable`):
  - A climb over 0.55 m between two 2 m cells is a step only where the ground half way lies between them (a slope).
    Where it is level with one end, it is a ledge (a wall's top, a fence's rail), closed.
  - Down is always a step within the limit.
  - A second ray at the knee finds a fence's lower rail or a sandbag row the chest-high ray passed over.
  - Grids are "BGR3" from 0.4.8.6. Older ones (BGR2, and BGR1 apart from their wrong water) keep their cells, and
    their steps are tested again by the level's scan. The shipped Guadalcanal and Iwo Jima grids were refused on
    every server before.

- No navigation data ships with the game, so the bots build their own: a grid of 2 m cells learned with the game's
  own ray test (its collision), and an A* search over it.
- The first match on a map scans the whole reachable level once, from every spawn point and flag, a budget of rays
  each tick so the server keeps up (Guadalcanal took 86 seconds while the match ran). The grid is saved and loaded
  whole in later matches.
- Where human players walk becomes walkable ground for sure, whatever the rays found.
- Water is swimmable once its height is known, at ten times the cost of a step on land (three until 26 Nov 2026:
  on Wake the swim across the lagoon then beat the walk round it). A cell walked by a swimmer counts as water, not
  ground: before, swimmers' tracks were learned as ground, lines of "land" across the lagoon and out from the
  carriers that led bots into the water.
- **The way to each flag over the whole level** (26 Nov 2026): every three minutes the server works out, on a thread
  of its own, every cell's cost to reach each flag. A bot more than 70 m from a goal at its flag plans its path only
  to a point about 80 m along that way, so a long way round (Wake's lagoon) is always found; the path search alone
  looks at 4,000 cells, and Wake's walks round the lagoon need 14,000 to 31,000. The server log says "the ways to N
  flags worked out".
- A bot that gets stuck closes that step for a while and plans round it. Stuck in front of something low (blocked at
  the waist within 1.5 m, clear over the head), it knifes it for 2 seconds (B, as a player's B on foot), twice at most,
  before going round: a fence the game lets break falls. Not within 6 m of a vehicle, where B gets in it.
  Until 28 Nov 2026 ([issue 86](https://github.com/TekRantGaming/Battlefield-1943-Reborn/issues/86)) this never ran:
  the clear ray over the head failed the test, and the press added an input no button sets. In a 5 minute Wake match
  with 23 bots it now knifes about 70 times, and about half of those bots are moving again 10 seconds later; a fence
  seen falling to a bot's knife is still to be shown in a screenshot.
- A soldier standing in a boat is not walking: its track over the water is not learned as ground. Such tracks drew
  lines of "shore" out from both carriers, where bots then got off their boats.

### Squads

- Every 2 seconds a bot in no squad joins one of its side with room (4 a squad): one with a human player first, then
  one with bots, else a new one.
- A human player in no squad is put in a squad of its side with bots and room, and made its leader
  (`bf_bots_squad_humans`, on by default). Without such a squad the player chooses their own.
- Squad mates show in the brighter squad green, and the game's own name tag over a soldier shows a bot's name.
- Bots do not follow a squad leader's orders yet: each picks its own flag. They acknowledge an order in the chat
  ("Roger that") without acting on it.
- With squad management (pull request 154, [SQUADS.md](SQUADS.md), `bf_squads` on by default), players choose their
  squads, and the bots keep out of the way: a bot never joins a private squad and leaves one made private; a private
  squad led by a bot turns public again; a lead a player hands to a bot holds while that bot leads (the bots' rule
  that a player in a bot-led squad takes the lead is for the game's own joins only, S9).

### Vehicles

- **Riding along:** a bot within 6 m of a vehicle of its own side that a human drives (a swimmer next to a passing
  boat too) takes the first free seat other than the driver's, through the server's own seating. Checked twice a
  second.
- **A player gets a bot's seat** (23 Dec 2026, `bf_bots_give_seats`, on by default): the enter button at a vehicle
  bots of your side hold gives you its first seat that is free or a bot's, the driver's first. The bot moves to the
  next free seat; with none free it gets out and leaves that vehicle alone for 30 seconds. The change seat button goes
  to free seats and bots' seats alike, and a bot there swaps places with you. A real player's seat is never taken:
  only the free seats and the bots' are open until that player leaves theirs. Vehicles the enemy holds stay shut, a
  bot never takes another bot's seat, and spawning into a vehicle still takes a free seat only. The rule is the
  game's own, written for the AI players EA took out (`sub_822F2080`, `sub_82398B98`): it looks for the AI flag at
  player+532, which our bots cannot carry, so `bots.cpp` sets it on the bot in the asked seat for the length of that
  check alone. Test: `BF_BOT_SEATTEST=<seats>[,<seats that count as a player's>]` (developer builds) fills the
  vehicle a player walks up to.
- **Never with an enemy aboard** (28 Nov 2026): a bot gets into no vehicle, a tank, a plane or a boat to drive or a
  vehicle to ride in, while any of its seats holds a player of the other side, gun seats and passengers included. A
  bot on its way to a boat gives it up if an enemy gets in first.
- **Getting off** (27 Nov 2026): a passenger gets off when the vehicle has come 25 m or more and stopped (stood 2
  seconds, or moved under 4 m in 10 seconds: a boat grinding in the surf), when the driver's seat has been empty a
  second, or when the vehicle has not moved for 20 seconds, whoever drives. A bot boat driver gets off on the beach
  the same way.
- **Not at sea** (28 Nov 2026, [issue 82](https://github.com/TekRantGaming/Battlefield-1943-Reborn/issues/82)): the
  passengers of a boat a bot drives stay aboard unless a shore is within 40 m (120 or more cells of ground at most
  2.5 m over the water: Wake's beaches have 198 to 527, beside a carrier there are about 50), and a bot driver stuck at
  sea backs off up to 12 times (every other time the other way) before giving the boat up. Before, the landing boats
  that got stuck beside the Japanese carrier were left there within 30 seconds, and their crews swam 400 m to the
  island: 18% of the bots' positions in a 5 minute Wake match were swimming.
- **Waiting on the deck:** a bot on its carrier with no boat to take, whose flag is 250 m off and mostly over the sea,
  waits on the deck for the next boat, up to 90 seconds into its life, instead of walking off the deck and swimming.
- **A landing craft's places 3 to 5** keep the soldier as what its player controls (its own weapon in hand), and no
  button gets a soldier out of them. Bots now board boats only into seats 0 to 2 (the driver's and the two guns').
  A bot that is in such a place anyway is found by the boat's seats, stands still, and on the beach is moved by the
  server's seating to a gun seat the others have left, from which it gets off. Before this, a bot in such a place was
  taken for one on foot, rode to the beach and then walked against the boat for the rest of the match.
- **Tanks (new, commit b28008c6):** a bot within 20 m of a free Sherman or Japanese tank may take its driver's seat,
  two bots a side at most. It drives to the nearest flag its side does not hold and stops about 18 m short, follows
  the ground human players drove that tank over where that is shorter, steers round what is in front of it, and fires
  the gun at the nearest enemy soldier it can see within 150 m, a shot every 2.5 seconds. Something within 7 m ahead:
  it steers for the clearest of six ways up to a radian either side and slows down; not moving for 3 seconds, it backs
  off 1.5 seconds and turns hard 2 seconds (26 Nov 2026: a hard turn alone before; stuck tanks in a 6 minute
  Guadalcanal match with 16 bots went from 85 to 47).
- **Planes (new, commit b28008c6):** one bot pilot a side at most, in a Corsair or a Zero within 40 m. It takes off,
  climbs to about 100 m over the flags, banks toward the nearest flag its side does not hold and the enemy soldiers
  near it, dives on them, fires when lined up and pulls up about 75 m over the ground. On the Japanese airfield of
  Guadalcanal the ground ray found nothing, so a Zero on the runway read as 400 m up, banked at 19 m/s and crashed at
  every take-off (the player's match of 23 Nov 2026). Its height now counts from where it got in when the ray finds
  nothing, and it is flying only over 30 m up and 25 m/s. Not yet seen in a match.
- Tanks and planes were seen working only in developer runs (tank1, tank2, plane1 to plane3, night1). The player's
  report of 19 Nov 2026 that bots do not drive or fly was made before this, and the new code has not been confirmed
  in the player's own matches (see "Known issues").
- Tank drivers also fire at enemy vehicles in sight (aimed at the middle of the hull), whichever is nearest, a
  vehicle or a soldier.
- **Bailing out:** a bot in any seat watches its vehicle's health (the weakest of its health zones, read from the
  vehicle's own health object) and how fast it falls. Below 12%, or falling fast enough to be gone within 3 seconds
  (under 45%) or 6 seconds (under 30%), it gets out with the enter/exit button. It stays in if that does more for its
  side, while above 6%: its tank is finishing an enemy vehicle weaker than its own and under 25%, or it sits in the
  area of a flag its side has 75% or more taken. It also stays if getting out would not help: a plane 4 to 35 m up
  (too low for the parachute, too high to jump), or open sea with no flag within 300 m. Out of a plane higher up, it
  opens its parachute with A once it starts to fall (from 0.4 seconds out), and presses again 1.5 seconds later
  while still falling faster than 12 m/s, three tries at most. Bots do not board a vehicle under 40% health (a ride
  along: under 30%), nor one they bailed out of in the last minute.
- **Holding on (0.4.8.6.1):** players lost the kill on a tank they had worn down with rockets, because the bot got
  out the moment the rule above fired. Now, out of anything but a plane, a bot that would bail stays in while the
  other side has hit its vehicle in the last 5 seconds (it fights it out, and whoever finishes the vehicle gets the
  kill). Hit by the other side in the last 15 seconds, it also waits 3 to 6 seconds of its own (picked at random: the
  attacker's reload). It never stays more than 15 seconds past that moment: one still being hit then is left all the
  same. With no hit of the other side's in the last 15 seconds it gets out at once, as before: the game's own wear
  with no shooter (a tank driven into the sea loses about 16% a second, a landing craft wearing down 20%) would kill it
  for nobody's kill. It gets out only if the rule above still holds then; a vehicle whose fall stopped is kept. Planes bail at once as before: a parachute out of a falling plane makes sense, and the plane
  falls whoever shot it. The hits come from the vehicle damage handler (`sub_82316018`), with the shooter's side
  read from the damage giver. `bf_bots_bail_hold` (default on; off, or `BF_AB_BAIL_HOLD=0`, is the old rule) is the
  A/B switch. Every 30 seconds the log has a "BF bots: bail-outs since the start" line: doomed vehicles, bail-outs,
  deaths aboard (and whether the other side got the kill), the seconds from the old rule's moment, and the hits on
  vehicles by side.
- Tested with `BF_BOT_BAILTEST=1` (developer builds: every driver's vehicle counted as doomed 25 seconds after it got
  in), 23 Nov 2026. Run bail2: drivers of tanks and planes got out at once, and the bail lines came in Squad chat; the
  pilots died in the fall (one RB press, no parachute). Run bail3: A opened the parachute (40 m/s down to a steady
  8.7 m/s) and pilots who got out over 110 m up landed alive; RB did nothing, and a pilot out at 61 m died with the
  A press too late. The bots now press A first. A real bail (a vehicle shot to pieces) has not been seen yet.
- Jeeps, AA guns and other fixed guns are not driven or manned by bots.

### Chat: callouts and banter

Bots write in the text chat (`bot_chat.cpp`, D198's chat step, commit 34d0f2c1). Every line is our own writing.

- **All:** trash talk or a good sport's word after a kill or a death, a note on a long shot (over 120 m), jokes at a
  tank that killed them, and the other side joking about hacks during a human's infantry kill streak (at 5, 8, 12,
  then every third kill).
- **Team:** flags taken and lost ("We lost B (Village)! Need people there."), told by a squad leader of that side
  where there is one; praise for a teammate's long shot or streak; now and then a jab at a teammate who died again
  within 25 seconds.
- **Squad:** praise for a squad mate's kill, and a bot squad leader naming its next goal to its squad.
- **Replies:** a bot that can read the channel answers a player's line: greetings, thanks, "gg", praise, taunts,
  "hacks", "are you a bot", a call for help (it names the flag it is heading for), orders, and some questions. Lines it
  does not recognise get no answer.
- Each bot has its own temper by its name: a good sport, cheeky or salty.
- To keep the chat readable: a line waits 1 to 4 seconds before it is sent, a channel carries a bot line every 4 to 6
  seconds at most, a bot speaks at most once in 15 seconds, and only a share of events get a line.
- `bf_bot_chat` (on by default) turns all of it off.
- Bots have no voice. Their lines go out through the match's own host inside the game (`gm_host.cpp`), so they reach
  players in a Custom Match. A server run by the server package's `gmhost.py` does not carry them (see "Dedicated
  servers").

### On the scoreboard and in stats

- Each bot gets the score record a joining player's connection gets, so the in-match scoreboard lists bots with their
  kills and score (run score2: 12 a side).
- Each bot gets its own online id, so that what the game keeps by that id (the end of round scoreboard) tells them
  apart. This is the fix for every bot showing the same name at a round's end; it has not yet been seen at a round's
  end in a test (see "Known issues").
- Bots are kept out of the players' stats (the service record): a kill of a bot is counted as `botkills` and adds no
  score, a death to a bot is not counted, and bots get no stats or awards of their own. The `botkills` count is written
  to the server's stats file; a Bots counter in the backend and the game's menus is not built yet.

### What bots learn

Bots get better on a map with every match played on it, and they copy how the human players play (D198, commits
c18846b4, ed504263, 22a68ecd). It is kept in the match server's user folder, under `bots/`:

| File | What it holds |
|---|---|
| `bots/<map>.grid` | The level's navigation grid as scanned: cells, their ground height, open and closed steps. |
| `bots/<map>.txt` | Ground soldiers walked and how much each step is used (a human's walk counts 1, a bot's 0.5); kills made from and deaths at each cell, by side; where humans waited with an enemy near; the ways humans took into each flag in the minute before they captured it; human players' use of each vehicle and seat (time, where it went, where it killed from and how far). |
| `bots/style.txt` | The human players' style on all maps: sprinting and standing still, firing and with the sights, burst lengths, kill distances, kills from an enemy's side or back, attacking or defending near flags, and kits. |

- `<map>` is the map's title with anything but letters and digits made `_` (for example `Wake_Island`).
- For a Custom Match that folder is `private_match/user/` in the game's user folder; each server of the server package
  has its own.
- Files are saved every 20 seconds and at a level change. Older matches' style counts less at each load (times 0.7).
- In the bots' choices: often used steps and a flag's known ways in cost less on a route, cells where their side died
  cost more; at a flag they hold the spots their side fought and waited from, and watch where the enemy's kills came
  from.
- The match's own short memory: deaths and the enemy's firing spots of the last couple of minutes (fading over about
  120 seconds) make bots route away from them and watch that way.
- Kills from vehicles are kept apart from the soldiers' kill spots and the infantry style. What is learned about the
  players' vehicles is used by the bots' tanks (the ground players drove a tank over).
- Every value read back is checked: finite, not negative, cells within range (a weight of -1 or less made the route
  search's costs -inf or NaN). A step left of x = 0 is written as x + 2^29 (`CellX(key >> 3)` keeps 29 bits); the
  readers turn it back.

### The shared bot data

TekRantGaming, 26 Nov 2026: "we do this for the official servers only, and then we can, when we do like hot fixes and
releases, also include updated bot information for community servers". The plan and the reasons are in the shared
notes (`bots-shared-learning-plan.md`).

**The flow.** On an official server the game hands what its bots learned since the last hand-off to the main
backend; the backend merges every official server's hand-offs into one set and sends it back to them; the bots use
the newest set from their next level (the next map or round), so a server never restarts for it. Every release
carries the latest set beside the program, so community servers and offline Custom Matches start from it too.
Nothing is sent by, or to, a community server.

```
 official server: bots.cpp ──► bots/outbox/ ──► gmhost.py (BotShare) ──► main backend: plasma.py (BotData)
                                                                              │ botdata.py merge (own process)
 bots/network/ ◄── gmhost.py checks the signature ◄── signed set (out/<v>/) ◄─┘
 every package: bf/data/bots (botdata.py install) ──► <program>/data/bots/ ──► community servers, Custom Match
```

**The layers** (`bots.cpp` LoadLearned). `own` is the server's own learning (`bots/<map>.txt`, as before). The bots use
own + the shared set − `sent` (what of own an official server already handed in: `bots/sent/<map>.txt`), so nothing
counts twice. The shared set is the newer (its `version.txt`) of `bots/network/` (an official server's, written by its
host) and `<program>/data/bots/` (shipped). A server whose own grid is missing or only scanned in part takes the
shared set's finished grid: no scan of its own (it saves 0.5 to 2 ms a tick until a map is mapped).

**Hand-offs** (`bots.cpp` ShareLearned, only with `bf_bots_share`, which the server manager sets on an official
package): every `bf_bots_share_minutes` (15) and at each level change, `own − sent` goes into
`bots/outbox/<map>.<ms>.txt`, and the match's style since the last one into `bots/outbox/style.<ms>.txt`; a finished
level grid goes once into `bots/outbox/<map>.<ms>.grid`. A hand-off waits until `bf_bots_share_min_players` (3)
different human players have played the map since the last one, so none is one player's routes; the names are
counted in memory as hashes, never written. The host sends the outbox (zlib, base64, lines under 48,000 characters)
and deletes each file when the backend has it; a file the backend refuses goes to `bots/outbox/refused/`.

**The merge** (`server/botdata.py`, under the main backend's `--bot-data` folder; the manager gives
`<data>/botdata` on the official machine). The backend keeps each hand-off as it came (`in/<day>/<server>/`) and,
every `--bot-data-every` seconds (600) when something came in, runs `botdata.py merge` in its own process: every line
is checked again, the totals are faded (each count times 0.97 a day: about half after three weeks) and the new
hand-offs added; the most complete finished grid of each map is kept. The set goes to `out/<version>/` (each map's
`.txt` and `.grid`, `style.txt`, `version.txt`, `manifest.json` with each file's size and SHA-256, and
`manifest.sig`, signed with the network key made from `official.key`); the last three are kept. Hand-offs are deleted
after 90 days (the privacy page). `botdata.py rebuild --exclude <server>` makes the totals again from the hand-offs
kept, leaving one server out. Totals that start empty (a new machine, or the folder lost) start from the set shipped in
the backend's own package (`bin/data/bots`, `--seed`), so a new set never holds less than the last release's.
**A deploy to a new folder copies `<data>\botdata\` from the old one**, like the accounts and leaderboard files.

**Sending it back.** A new set goes to every official server over its registry link; a server that registers says
which set it has (`bot_data_have`) and gets a newer one at once. The host checks the manifest's signature against the
official machine's keys and every file's checksum, then writes `bots/network/`, `version.txt` last.

**A release.** Copy the newest set from the official machine (`<data>\botdata\out\<latest.txt's version>`), then
`python server/botdata.py install --from <that folder> --to bf/data/bots` (checks the signature; replaces the old set)
and commit `bf/data/bots`. The build copies it into `data/bots` beside the program; `tools/make_packages.ps1`, the
AppImage and `tools/linux/build_server.sh` carry it (both packages; a build without it warns). With no set there, the
bots learn as before.

**Every release ships the newest set** (TekRantGaming, 18 Dec 2026). Releases 0.4.8.8 to 0.4.8.11 shipped the set
built on 27 Nov because this step was missed, so community servers and Custom Matches started from three-week-old
learning while the official servers had moved on. `tools/make_packages.ps1` now checks two things:
- it stops when the build's `data/bots` is not the repository's `bf/data/bots` (build again);
- for a release (a version without `-`), it stops when the set was built more than 2 days ago.
  Fetch the newest set and install it, or pass `-OldBotData` to ship the old one on purpose.
  Test builds only warn.

**Size.** A set holds each map's learning, its finished grid and the style. A hand-off is a few KB to a few hundred
KB. The learning grows as the official servers play:
- 27 Nov: Wake from one busy server, about 280 KB of text (the grid 5.3 MB); a few MB in all.
- 18 Dec (set 1797600829, about 2,900 hand-offs since 26 Nov): about 93 MB in all, compressing well in the zips.
  Wake 30 MB, Iwo Jima 23 MB, Guadalcanal 18 MB, the tank-only rounds 4.7 MB, Coral Sea 2 MB of text, plus the grids.

**Privacy.** No names, ids, addresses or times are in any of it: counts per 2 m cell, sides 1 and 2, flag and vehicle
names. The backend keeps which official server handed each file in (its folder name) for 90 days, for `rebuild`.

**Switches.**

| Setting | Where | Default | What it does |
|---|---|---|---|
| `bf_bots_shared_data` | cvar; manager Settings "Bots start from the shared bot data" | on | Off: the bots use this server's own learning only. |
| `bf_bots_share` | cvar (the manager sets it on an official package) | off | Hand what is learned here to the shared set. |
| `bf_bots_share_minutes` | cvar | 15 | Minutes between two hand-offs. |
| `bf_bots_share_min_players` | cvar | 3 | Different human players on the map before a hand-off. |
| `--bot-data`, `--bot-data-every` | `plasma.py` | off, 600 s | The merge's folder (needs `--official-key-file`), and how often it runs. |
| `--bot-data-dir` | `gmhost.py` | beside `--map-file` | The game's `bots` folder. |

**Tests** (26 to 27 Nov 2026):
- `botdata.py` offline: bad lines left out, fading, the signature, a changed file caught, install, rebuild without a
  server, 90 days, an empty backend seeded once from the shipped set.
- A test backend and two hosts on 127.0.0.5 with a TEST key: the official host's outbox in, merged, the signed set back
  and installed in 33 s; the community host handed nothing in and got nothing.
- In game (run bs2: a dedicated server on Wake with 8 bots, one client, the test backend and an official test host;
  hand-offs every minute, a round ended by `BF_DEV_TICKETS`): round 1 took the shipped set (17,408 entries) and its
  finished grid (353,897 cells, no scan); five hand-offs went in, each merged and sent back within 10 s and checked;
  round 2 took "the official servers' latest" set (no restart), with its own learning counted once (own 3,541 entries,
  all handed). The bots' cost stayed at about 0.7 ms a tick; a level's load (the 5 MB grid read) took about 120 ms of
  one tick, as reading a server's own grid did before.

### Bot settings

| Setting | Where | Default | What it does |
|---|---|---|---|
| Bots | Custom Match row; `--bf_bots` | 0 | How many bots (0 to 24). |
| `bf_bots_give_seats` | cvar | on | A player gets the seat a bot of their side holds; the bot moves over or gets out. |
| `bf_bots_squad_humans` | cvar | off | A human in no squad is put in a squad with its side's bots, as its leader. |
| `bf_bot_chat` | cvar | on | Bots write in All, Team and Squad, and answer players. |
| `bf_bots_dynamic_aggression` | cvar | on | Bots press harder when the human players are well ahead (see "Fighting"). |
| `bf_bots_difficulty` | cvar; the server manager's edit form, "Bot skill" (`bots_skill` in server.json) | 1 | 0 recruit, 1 regular, 2 veteran, 3 elite: sets every value below. |
| `bf_bots_fov` | cvar | 0 (level's: 90 to 110) | The focused field of view, degrees across. |
| `bf_bots_fov_vertical` | cvar | 0 (105) | The field of view's height, degrees. |
| `bf_bots_view_distance` | cvar | 0 (level's: 85 to 140) | The furthest a soldier on foot is noticed, metres (vehicles 1.8 times or more). |
| `bf_bots_detect_time` | cvar | 0 (level's: 0.3 to 0.85) | Seconds to spot a still soldier in the middle of the view up close. |
| `bf_bots_reaction_ms` | cvar | 0 (level's: 190 to 550) | The shortest time from spotted to the first shot. |
| `bf_bots_accuracy` | cvar | 1.0 | A scale on the level's aim (2: half the error). |
| `bf_bots_turn_rate` | cvar | 0 (level's: 2.3 to 4.2) | Radians a second. |
| `bf_bots_memory` | cvar | 0 (level's: 6 to 15) | Seconds a lost enemy's last seen place is kept. |
| `bf_bots_hearing` | cvar | 1.0 | A scale on the hearing ranges (0: deaf). |
| `bf_bots_aggression` | cvar | -1 (level's) | 0 careful to 1 reckless: pursuit, retreat, cover. |
| `bf_bots_cover` | cvar | -1 (level's) | 0 to 1: how readily a pressed bot takes cover. |
| `bf_bots_engage_range` | cvar | 1.0 | A scale on the preferred fighting range. |
| `bf_bots_equipment` | cvar | on | Rocket launchers, rifle grenades, grenades and explosive packs. |
| `bf_bots_audit` | cvar | off | A sight audit every 30 s (below); also `BF_BOT_AUDIT=1`. |
| `bf_bots_navmesh` | cvar | on | Bots on foot route over the map's navigation mesh where it has one (off: the 2 m grid only; for A/B tests). |
| `bf_bots_log_perception` | cvar | off | Each bot's sights, sounds, plans and weapon picks in the log; also `BF_BOT_PERCEPTION=1`. |

There is no Co-op mode (bots on one team only) and no bot settings in the
server manager. They were asked for (D198) and are not built.

## Custom Match options

The **Custom Match** page hosts a match from the game: a hidden dedicated server on this PC that the player's game then
joins (`bf/src/private_match.cpp`). On 19 Nov 2026 it got a game mode, a map rotation submenu, tickets, match time and a
dynamic storm (D209), beside the Bots row of 18 Nov. The page's list scrolls when its rows are more than it holds.

The rows in order: Server name, Password, **Game mode**, Map (only while the rotation is off), **Map rotation**,
**Tickets**, **Match time**, Tick rate, **Bots**, Weather and time, Network type, then Show in browser and UPnP (not for
LAN), Port and Host the match. Since 27 Nov 2026 (hotfix 0.4.8.1) the Match tab's rows are Server name, Password,
**Server type**, **Server size**, Tickets, Match time, Bots, Tick rate, Show in browser, UPnP (Port) and Weather and
time; the game mode and the rotation are in the page's middle and right columns.

| Row | Choices | Default |
|---|---|---|
| Game mode | Conquest, Air Superiority, All modes, Capture the Flag (14 Dec 2026) | Conquest |
| Map | the maps of the game mode | as last chosen |
| Map rotation | opens its own list: Rotation, Rotate all maps, one row a map | off (all maps ticked) |
| Server type (27 Nov 2026) | Classic, Night Ops (18:30), Daybreak (06:10) | Classic |
| Server size (27 Nov 2026) | 24 (original), 32 (default), 64 | 32 |
| Tickets (CAPTURES TO WIN in Capture the Flag: 1, 2, 3, 5, 7, 10; default 3) | Auto, the map's own (130, Coral Sea 100), 25, 50, 75, 100, 150, 200, 250, 300, 400, 500, 750, 1000 | Auto |
| Match time | off (tickets only), 5, 10, 15, 20, 25, 30, 40, 45, 60, 90, 120 minutes | off |
| Bots | 0 to the server size, in steps of 1, shown as "8 - 4 A SIDE" | none |
| Dynamic storm (in Weather and time) | on or off | off |
| Storm type (in Weather and time, D224) | Storm (a thunderstorm), Hurricane | Storm |
| Weather type (in Weather and time, D520; in place of Storm type) | Fair, Rain, Snow, Dust (Custom: rows set by hand) | from the weather set before |
| Storm type (D520) | Soft (no storm: wet and dripping, a rare few flakes, settled dust; D523); Rain: Thunderstorm, Hurricane; Snow: Blizzard; Dust: Sandstorm | Soft |
| Intensity (D520; a storm's only) | Storm - Light, Storm - Medium, Storm - Heavy, Storm - Full; Custom once the clouds, weather, wind or fog are moved | Storm - Full |

### Game mode

Each map has one mode in the game's data: its level holds that mode's objects and no other's, and there is no mode
switch in the game. So the mode chooses the maps:

- **Conquest:** Wake Island, Guadalcanal, Iwo Jima.
- **Air Superiority:** Coral Sea.
- **All modes:** any of the four.
- **Capture the Flag** (ThatZaliaSGuy, pull requests 160 and 162): Guadalcanal, the two airfields' flags; the other maps
  show "NO CTF YET". The rules, HUD and settings: [CAPTURE-THE-FLAG.md](CAPTURE-THE-FLAG.md).

Changing the mode moves the Map row to a map of that mode.

### Map rotation

Map rotation opens a list of its own:

- **Rotation:** on or off. Off, the match plays the one map from the Map row, round after round. Switched on with no
  maps ticked, it ticks every map of the mode.
- **Rotate all maps:** switches the rotation on with every map of the game mode.
- **Wake Island, Guadalcanal, Iwo Jima, Coral Sea:** one switch each. A map of another mode shows "CONQUEST ONLY" or
  "AIR SUPERIORITY ONLY" and cannot be ticked. Ticking a map while the rotation is off starts a rotation of that map
  alone; unticking the last one switches the rotation off.
- **Back to the match.**

With the rotation on, the Map row is hidden and the Map rotation row shows "ALL n MAPS" or "n MAPS". The maps play in
turn, the next one after each round's end screen (45 seconds for a Custom Match). Settings saved before 19 Nov with
"all four maps in turn" become a rotation of all four in All modes.

### Tickets

Each team's tickets at a round's start. "The map's own" keeps the level's count: 130 on the Conquest maps, 100 on
Coral Sea. The server writes the chosen count into the game's own ticket counters, so the ticket bleed, the "tickets
low" warnings and the end of round all use it. Players' HUD ticket bars are scaled to the match's count.
Since 27 Nov 2026 "Auto" is the default, as on the servers of the server manager: the map's own grown with the
server size (175 at 32, 345 at 64; `--bf_match_tickets=0`); "the map's own" passes `-1`. A setting saved as 0 before
(the map's own at 24 players, the only size then) now reads as Auto, the same count at 24.

### Server type and server size

(TekRantGaming, 27 Nov 2026: "custom match screen parity in settings and bot counts ... a toggle for daybreak and
nightops presets like the servers have".) **Server type** runs the server package's events in the match's own host
(`gm_host.cpp`, `--bf_world_event` 1 or 2; the schedules are `server/gmhost.py`'s `NIGHT_OPS_STAGES` and
`DAYBREAK_STAGES`): the clock held at 18:30 or 06:10, a clear sky that clouds over from 40% of the round (the share of
its tickets the team with fewer has lost, `match_rules.cpp`), the storm rolling in from 55% and full from 80%; each new
round clear again. The host answers every player's game with the event's flags (4, 8 while an admin holds a setting, 16
Daybreak), so their games draw it, the F9 panel shows "Back to Night Ops" and the browser's TYPE says it (`night` or
`daybreak` in the registration). With an event the Weather tab is closed (the schedule sets the world). Only in builds
with `BF_NIGHT_OPS` (all of them since 0.4.8). Tests: `BF_DEV_EVENT_RAMP=<s>` runs the whole build in that many
seconds (dev builds; passed on to the match's server).

**Server size** passes `--bf_gm_max_players` (24, 32, 64) as the server manager does: the players' connections and each
team's cap grow with it (docs/SERVER-SIZES.md), the bots fill up to it (two places always kept free) and Auto tickets
follow it. The rail's plain rows share its height (26 to 37 units) so both new rows fit.

### Match time

How long a round lasts. When the time is up, the team with fewer tickets loses all the rest, through the game's own
loss of tickets, so its own end of round, winner and next map follow. With both teams level, the next ticket lost
decides. Every player sees the time left above the ticket bars (one colour throughout: TekRantGaming, 6 Dec 2026) and
"OVERTIME" when level at 0. On a dedicated server the host (`gmhost.py`) passes it on from the server's `match.txt`
(from 0.4.8.10; before, only a hosted match's players saw it).

Off ("OFF - TICKETS ONLY"), a round ends only when a team has no tickets left, as in the original game: no level has a
time limit of its own.

### Dynamic storm

Under Weather and time, after Weather. On, the weather builds from the Weather setting to a full storm over each round
and eases again: a smooth rise and fall over the match time, or over 30 minutes (repeating) without one, with a slow
swell on the way. Each new round starts it again. The wind follows it while the wind is set the same as the weather.
The F9 panel shows the weather moving and can switch the storm; moving the Weather slider by hand switches it off.

### Where the choices are kept

In the game's settings file, as `private_match_bots`, `private_match_size`, `private_match_event`, `private_match_mode`, `private_match_rotation`,
`private_match_rotation_maps` (one bit a map), `private_match_tickets`, `private_match_time_limit` and
`private_match_dynamic_storm`. Hosting passes them to the match's server as command-line flags.

### Offline LAN matches and the game's sign in (0.4.8.11)

A LAN match (Host on LAN, or Host online with no internet, which falls back to LAN) has its own backend inside the
match's server, and the running game moves to it with `SwitchOnlineBackend` (`bf/src/online_services.cpp`). That switch
makes the game sign in again only by ending its live connections to EA. With no internet the game was not signed in
(its main backend never answered), or after a LAN match it had just failed to sign in again to the main backend, so
there was nothing to end, nothing told it to sign in, and the page waited on "Joining your match" until its 150 s limit:
players' "stuck on Starting Match" (15 Dec 2026), every offline match after the first (the first one is met by the sign
in notice's own A, which the driver presses again and again before the game reaches its menu). Since 0.4.8.11 the
menu driver (`bf/src/auto_join.cpp`) asks the game itself, with its own sign in notice's commands
(`presenceRequestOnline 1`, `presenceRestartLogin`), when a switch has had no sign in for 8 s, at the game's main menu
only (before it, the notice's A asks again by itself; two asks at once signed in twice and froze the join's load), and
never within 16 s of another ask, up to 6 times a switch. Also since then, a LAN match whose own backend cannot take its
ports (TCP 18241, 18246, 18250) says so on the page at once (`gm_host.cpp` writes "no backend") instead of waiting.
Tests: the player package with `--bf_online_host=127.0.0.9` (no backend there), `BF_HOST_LAN_AT_START=1` (the page),
`BF_MENU_STEPS` clicks on Host on LAN, `BF_PAUSE_TEST` to leave the match, and `BF_DEV_CMDLOG=1` for the game's
commands.

## Dedicated servers

A dedicated server takes the same things as command-line flags of the game (`bin\bf1943.exe --server`):

| Flag | Default | Range | What it does |
|---|---|---|---|
| `--bf_bots=<n>` | 0 | 0 to 24 | Bots in the match. |
| `--bf_match_tickets=<n>` | 0 | -1 to 9999 | Each team's tickets. 0: automatic, the map's own scaled to `--bf_gm_max_players` past 24 (below). -1: the map's own at any size. |
| `--bf_match_time_limit=<minutes>` | 0 | 0 to 600 (0: none) | A round's time limit. |
| `--bf_world_dynamic_storm=true` | false | | The dynamic storm (run by the match's host, see below). |
| `--bf_bots_give_seats=false` | true | | Bots keep their vehicle seats, as before 0.4.8.14. |
| `--bf_bots_squad_humans=true` | false | | Players in no squad are put in squads with bots. |
| `--bf_bot_chat=false` | true | | Bots stay quiet. |
| `--bf_bots_dynamic_aggression=false` | true | | Bots do not press harder when the players are ahead. |
| `--bf_gm_max_players=<n>` | 24 | | The most players; bots fill only what humans leave of it. |

### Automatic tickets

TekRantGaming, 24 Nov 2026: on a bigger server more soldiers die, and a team loses a ticket for each one, so the
map's own count, made for 24 players, ran out much sooner. With `--bf_match_tickets` at 0 (the default), the server
scales the map's own count to its size (`--bf_gm_max_players`), to the nearest 5 (`match_rules.cpp` AutoTickets):

| Server size | Wake Island, Guadalcanal, Iwo Jima | Coral Sea |
|---|---|---|
| 24 and fewer | 130 (the map's own) | 100 |
| 32 | 175 | 135 |
| 64 | 345 | 265 |

The flags' bleed (about 4 tickets a minute while the enemy holds 3 of the 5 flags) is the level's and is not
scaled. A count chosen by the server's owner (above 0) is used on every map as it is, and -1 keeps the map's own at any
size. The server log says which it used ("BF match rules: the US's tickets 175 (automatic for this size; the level's
130, a server of 32)").

What works where:

- **Custom Match** (the game's own host, `gm_host.cpp`): everything. The game passes all of these itself.
- **Server package** (`server\manager.py` and `server\gmhost.py`): the manager passes the size, the bots and, since 24
  Nov 2026, the tickets (server.json `tickets`: `"auto"`, the default; `"map"`; or a number; the edit form's
  "Tickets, each team", whose Automatic choice shows the count for the Players chosen). gmhost.py reads each round's
  count from the server's `match.txt` and sends it to the players' games, so their HUD ticket bars fit it. The
  manager has no page settings for the other new options. The manager adds the game flags in the
  `BF_SERVER_GAME_ARGS` environment variable (separated by spaces) to every server it starts, which is meant for tests
  and tuning. From the code, not tested on a package server:
  - Bots, tickets and the time limit are run by the game server itself, so the flags take effect.
  - No clock shows for a time limit, because gmhost.py does not send the match's time (D209).
  - The dynamic storm does not run: the storm lives in the game's own host, and gmhost.py keeps its own world without
    one (it ignores the storm byte).
  - The bots' chat lines are not carried: they go out through the game's own host only.
  - The bots' room is counted against the game's `bf_gm_max_players`, which the manager does not set; its Max players
    setting goes to gmhost.py.

## The F9 admin panel

**F9** in a match opens the match admin's panel, for an admin only (`bf/src/world_sync.cpp`). In a Custom Match the
host's game is the admin (the server is given a key that only the host's game holds). On a server, the players whose
IDs are in its admin list are (the manager's Admin player IDs, gmhost.py `--admins`, or `bf_world_admins`). A player
without the right who presses F9 is shown their player ID to send to the server's owner.

Its rows: Time passes, Time of day, A day lasts, Cloud cover, Cloud change rate, Weather, Distance fog, Ground fog,
Wind, Cloud height and, last, **Dynamic storm** (a switch). The mouse works on every slider and box, a value can be
typed in, and the arrows step it. The panel has no bot, ticket or match time controls. The storm switch works only
where the match's host is the game's own (Custom Match). The switch and the host taking it were not tested (D209).

Two more rows (24 Nov 2026, `bf/src/free_cam.cpp`) are the admin's own, not the match's: **Free camera** flies the view
anywhere, through everything, while the soldier stands where he was (controller: left stick flies along the view, right
stick looks, A up, B down, LT faster, RT slower and finer, L3 fast on or off, LB and RB the base speed, Y hides the HUD,
Back ends it; the keyboard's bindings and the mouse work too), and **Hide HUD and UI** hides the game's HUD and every
overlay of ours while the panel and our menus are closed, in first person as well. On a Night Ops server the title bar
holds **Back to Night Ops (N)** (see WEATHER-AND-SKY.md).

## Known gaps

- No Co-op mode, no settings for bots in the server manager (the cvars above go through `BF_SERVER_GAME_ARGS`). Aggression changes by itself
  (`bf_bots_dynamic_aggression`); it has no level to pick.
- Bots play Conquest flags only. Air Superiority with bots, and bots on Coral Sea, have not been tested.
- Bots flank only under pressure (dynamic aggression at 0.5 or more), and do not take cover under fire (the fight has
  only side steps). They use no AA guns or jeeps.
- The level's own bail settings for a vehicle's spawner (`BotBailWhenHealthBelow`, `BotBailOutDelay`) are not read;
  the bots use the fixed thresholds and the holding on above.
- Bots do not follow a squad leader's orders.
- The Bots row's help text still says that bots fight on foot only and cannot leave Wake Island's carrier or fly; it
  predates the tank and plane code.
- On Guadalcanal some US bots stayed at their base (the hangars) in the first runs (D198, step 1). Not re-checked
  since.
- The service record's Bots counter (backend and menu) is not built; only the server's stats file counts `botkills`.
- The F9 storm switch, a new round restarting the storm, OVERTIME ending on the next ticket, and the mouse on the
  Custom Match page were not tested (D209). The time-left clock also shows on the deploy and loading screens of a
  running round.

## Known issues

Reported by the player on 19 Nov 2026 and not yet fixed or not yet confirmed fixed:

- **Bots do not drive or fly; they only ride along.** Since the report, commit b28008c6 lets bots drive tanks and fly
  fighter planes (see "Vehicles"). It was tested only in developer runs and has not been confirmed in the player's
  matches. Jeeps, boats and guns are still passenger-only.
- **At a round's end every bot showed the same name on the scoreboard, and the voice icons were misplaced.** The
  names are fixed (each bot has a user id of its own; upstream's 4e189d87, tested on the end screen). Nothing has been
  done about the voice icons.
- **Some bots at night showed floating headlights.** Three night test runs did not show it (every lit lamp was on a real
  vehicle being driven); set aside until it is seen again, with a screenshot of the map and the spot.
- **A dedicated server's package (gmhost.py and the manager) does not pass the new Custom Match options**, nor the
  bot count (see "Dedicated servers").

## For developers

### How it fits together

- `bf/src/bots.cpp`, `BotsTick`, runs on the server thread after the game's own tick (called from
  `bf/src/server_rotation.cpp`). It adds bots up to the wanted count and the room left, spawns the dead ones, and for
  each living bot either drives its vehicle (`TankTick`, `PlaneTick`) or thinks four times a second (`Think`: the
  enemy to fight, else the flag and the path) and sends one tick of input (`Drive`).
- A bot is made by the player manager's factory (`sub_82387EF0`, `sub_8238EFD8`), teamed by the game's team pick
  (`sub_82399AE8`), given its kit at player+500 from the level's TeamData, and spawned by the spawn point's own routine
  (`sub_8236B688`). Its input is its own EntryInput at player+280, filled each tick, then the soldier's input step
  (vtable +260), as a connection does. The game's AI player flag (player+532) must stay off: with it a soldier turns
  but never moves (D198).
- Hooks in `bots.cpp`: the team pick (a bot keeps its side), the round's start (bots skipped, so they spawn at their
  own side's points), the death scoring (no record, no crash), the idle kick, the spawn points' and vehicles'
  constructors and destructors.
- Score and name: `sub_8240DFE0` gives a bot its score record (scoreboard); its name also goes to player+0x18 (the
  name tag); its own online id at player+40 (the end of round scoreboard).
- Vehicles: the level's `ServerVehicleEntity` objects are tracked; seats are taken through `sub_82398B98`, the
  server's own seating of a client's request. A seated driver's input is the vehicle's analog concepts (D198 and the
  commit messages list which concept steers what).
- Squads: `sub_8237B320` (squad) and `sub_82375280` (leader), every 2 seconds.
- Stats: `bf/src/server_stats.cpp` asks `BotIsPlayer` and keeps bots out.
- Chat: `bots.cpp` tells `bot_chat.cpp` the kills, the flags' owners each second and the bots each tick;
  `gm_host.cpp` hands it players' lines (`BotsHeardChat`) and sends the bots' lines (`GmHostChat`) through its chat
  relay ("BF43COMM"), which was ported from gmhost.py for the game's own host in the same commit.
- Match rules: `bf/src/match_rules.cpp` hooks the ticket counter's constructor, reset and destructor
  (`sub_8232C780`, `sub_8232C890`, `sub_82321E88`) to write the tickets into InitialTicketCount, keeps the round's
  clock (stopped by `server_rotation.cpp` at the round's end), and calls `sub_82335388(counter, 0)` for the losing
  team when time is up. In a player's game it answers the HUD bar's getter `sub_8222B120` with the match's tickets for
  that one call site.
- The match's world: `gm_host.cpp` runs the dynamic storm and sends the storm flag, tickets, time limit and seconds
  left at the end of its "BF43WRLR" answer; `bf/src/world_sync.cpp` reads them, draws the time left and the F9 panel.
  Older games and hosts read none of the new bytes.
- The Custom Match page (`bf/src/game_menu_launcher.inc`, rows `kPmBots`, `kPmMode`, `kPmRotation`, `kPmTickets`,
  `kPmTimeLimit`, `kPmStorm` and the rotation rows) fills `PrivateMatchOptions` (`bf/src/private_match.h`), and
  `private_match.cpp` turns it into the server's command line.

### Cvars

| Cvar | File | Default |
|---|---|---|
| `bf_bots` | `bots.cpp` | 0 (clamped to 0 to 24) |
| `bf_bots_squad_humans` | `bots.cpp` | true |
| `bf_bots_shared_data` | `bots.cpp` | true |
| `bf_bots_navmesh` | `bots.cpp` | true |
| `bf_bots_share` | `bots.cpp` | false (the server manager sets it on an official package) |
| `bf_bots_share_minutes` | `bots.cpp` | 15 |
| `bf_bots_share_min_players` | `bots.cpp` | 3 |
| `bf_bot_chat` | `bot_chat.cpp` | true |
| `bf_match_tickets` | `match_rules.cpp` | 0, automatic (clamped to -1 to 9999) |
| `bf_match_time_limit` | `match_rules.cpp` | 0 minutes (clamped to 0 to 600) |
| `bf_world_dynamic_storm` | `gm_host.cpp` | false |
| `bf_gm_max_players` | `gm_host.cpp` | 24 |

### Developer and test switches

| Switch | Build | What it does |
|---|---|---|
| `BF_BOTS=<n>` | any | Bots on a server; overrides `bf_bots` when set. |
| `BF_BOT_INPUTLOG=1` | any | Logs each human's input concepts as they change (how the buttons were mapped). |
| `BF_BOT_VEHLOG=1` | developer (`BF_DEV_TOOLS`) | Logs the level's vehicles, places and seats every 20 s. |
| `BF_BOT_VEHTEST=<vehicle>` | developer | Seats the first bot in that vehicle and drives it through set inputs, logged. |
| `BF_BOT_TANKTEST=1` | developer | The same with a Sherman. |
| `BF_DEV_CHAT=<s>:<all\|team\|squad>:<text>[;...]` | developer | The player's game sends chat lines after the relay answers. |
| `BF_DEV_TICKETS=<after s>[,<offset hex>,<value>]` | developer | Logs the ticket counters; can set them to end a round on demand. |
| `BF_DEV_WORLD_PANEL=<seconds>` | developer | Opens the F9 panel by itself in a test run. |
| `BF_DEV_WORLD_PANEL_TIME`, `BF_DEV_WORLD_PANEL_BACK=<s>` | developer | The time that test types; its click on Back to Night Ops. |
| `BF_DEV_FREE_CAM=<s>`, `BF_DEV_FREE_CAM_SCRIPT` | developer | The free camera on in a test run, flown by a scripted pad (free_cam.cpp). |
| `BF_BOT_AUDIT=1` | any | The sight audit (`bf_bots_audit`). |
| `BF_BOT_PERCEPTION=1` | any | The perception log (`bf_bots_log_perception`). |
| `BF_BOT_SCENARIO=all`, or a list of `clear,wall,behind_walk,behind_run,break` | developer | The perception scenarios (with `BF_BOTS=2` and `BF_BOT_SCENARIO_TEAM=1`): see "Perception and combat (0.4.8.6)". |
| `BF_BOT_SCENARIO_TEAM=<1 or 2>` | developer | Every bot joins that side. |
| `BF_BOT_NAVBUILD=1` | developer | Makes the level's navigation mesh (one bot, standing still; see "Getting around"), saved to `bots/navmesh/<map>.nav`. |
| `BF_BOT_NAVBUILD_MS=<ms>` | developer | Its rays' time a tick (40 by default; 200 on a build server alone). |
| `BF_BOT_NAVBUILD_EXIT=1` | developer | The program ends once the mesh is saved. |
| `BF_BENCH_FREECAM=<s>,spot` with `BF_BENCH_SPOT=<x>,<y>,<z>,<look x>,<look y>,<look z>` | developer | A client's free camera still at a place, filming the bots there (bench_freecam.cpp). |

- `BF_HOST_LAN_AT_START=1` makes the game host a LAN Custom Match from its saved choices as it starts (the game also
  uses it to restart into a LAN host).
- `.handoff/scripts/run_bots.ps1` (local, not in git) runs a LAN Custom Match with bots from a copy under `runs\`: it
  sets `private_match_bots` in a copied settings file, and `-Learned <folder>` carries the bots' `bots\` files from run
  to run. The bots' log lines (`BF bots: ...`) are in `runs\<name>\user\private_match\server.log`.

### Commits

The main ones, all on 18 and 19 Nov 2026:

- 0088c405 bots step 0 (D198); 01cc63bc names and sides; 8e3013ce flags, navigation, sight and fire, stats;
  1bf498eb the Bots row; c18846b4 learning per map; ed504263 the players' style; 22a68ecd the players' vehicles;
  2b910301 squads; 7f08870b and e3430e42 names in the game's name tag; 32663e0a the scoreboard and the room limit;
  071f54e9 riding along; 34d0f2c1 chat; b28008c6 tanks, planes, fences and online ids.
- 8fdfd4bb Custom Match game mode, rotation, tickets, match time and dynamic storm (D209).
