# The Christmas boss mode: "The Tree That Ate Christmas"

The first custom game mode of 1943 Reborn's Christmas event (TekRantGaming's idea, 9 Dec 2026; the three stage fight
since 10 Dec 2026). A Wake Island Conquest round that turns, when a team's tickets run out, into a co-op fight of both
teams against a giant Christmas tree monster that rises from the sea between the two aircraft carriers.

Switched on only by the event server (as the Christmas look is): never by a date, never by a player's setting, never
on in normal play. Games older than the mode ignore it and see a normal round with a long last stand.

## The match

1. **Wake Island at Christmas.** The Christmas look is on (the event's flag: decorated firs, snowmen, tinsel; and on a
   server that is not Classic, the Christmas weather: dusk, a light overcast, falling snow and snow cover, D317). A
   normal Conquest round, except that every flag a team takes earns it a **wrench**: a wrench and its count by each
   team's tickets, and "+1 WRENCH" as it is earned. Each wrench is 5 % more health for that team's carrier in the
   fight and a bigger repair at each stage's change (at most 10 count).
2. **No tickets left: the tree awakes.** The round does not end. "THE TREE AWAKENS"; every soldier is sent to their
   own team's carrier (killed and spawned there; the spawn screen's choice is moved to the carrier).
3. **The carriers are locked.** Boats and planes refuse every seat. Anyone who leaves their deck (walks off the edge,
   swims) is sent back to it: the deck's edges glow gold (red while a wave is coming). "STAY ON YOUR CARRIER" shows
   for 6 s at the fight's start (each player's first moments alive in it), then once more only for a player the sea
   sends back (its banner when that player is on the deck again), then not again that round (D427, TekRantGaming's
   playtest of 10 Dec 2026: it was on screen whenever a player stood within 6 m of a deck's edge). Dead players spawn
   on their carrier.
4. **The rise.** The tree (152 m, 1.65 times the first version's: a fir of jagged tiers on a trunk of bark, needles,
   snow on its tiers, icicles, glass baubles, a tinsel garland, a face with glowing eyes and a jagged mouth of ice
   teeth, two clawed branch arms, a thorn crown and a star; all of it textured by procedural patterns, D426) rises out
   of the sea over 26 s, timed so that its roar lands on the music's first big hit. The sea breaks round it: rings of
   foam spread from it every few seconds, the water round its trunk churns white, a curtain of spray goes up where its
   tiers break the surface and mist hangs over it. Risen, it is soaked: water streams and drips off its tiers for
   about a minute (and again after each wave it raises), the sound of it close by.
5. **The fight: three stages**, each a third of its health bar (the bar has a notch at each third). At each change it
   **hardens** for 9 s (no damage: "HARDENED: IT IS CHANGING"), convulses and roars; a gong; the crews of both
   carriers patch them ("YOUR CREWS PATCHED THE CARRIER": 2 % of their health and 2.5 % more a wrench).
   - **Stage 1, the Thrower**: presents and bauble bombs thrown in high arcs at either carrier (a red cross on the deck
     marks where each will land; shoot them down in flight), and **bauble bats** (glass baubles on leather wings) that
     dive at the decks in flocks.
   - **Stage 2, the Tide** ("THE TIDE TURNS"): everything of stage 1, and **waves**. It charges (6 s: its roots glow
     ice blue, its arms rise, "A WAVE IS COMING: SHOOT THE TREE TO BREAK IT"), then slams the sea and a pair of waves
     rolls out, one at **each** carrier, to hit both at once (a boom and the rush of the sea, a ring of swell, a wall
     of water each with foam on its crest, then a crash and a plume of spray up the hull and a shake). Damage to the
     tree in its charge of 1.5 % of its health breaks both waves to half height and half damage and staggers it: the
     co-op heart of the fight, since both teams' fire counts. Each wave washes up **gingerbread men**, who climb the
     hull, run across the deck and blow up after a lit fuse (its hiss; "GINGERBREAD MEN ON YOUR DECK: SHOOT THEM").
     Rime spreads over the tree.
   - **Stage 3, the Storm** ("THE STORM BREAKS"): a small hurricane forms over its head and spins (a dark cloud
     disc, a funnel, wisps, lightning flickering inside it, thunder). The sky darkens and the snow thickens. Out of it:
     **ice shard volleys** to shoot down, **dark angels** (raven-winged, with a cold glow) that glide to the decks, and
     **lightning**: a strike is marked on a deck first (a ring and a pillar of cold light, a buzz; "LIGHTNING MARKED ON
     YOUR DECK", and "LIGHTNING! GET CLEAR" to anyone standing in it), then the bolt (a flash over the whole view, a
     crack and thunder). Lightning also strikes the sea round the tree without harm. Stage 1's and 2's attacks go on.
     The music goes to its rage section.
6. **The time limit: 10 minutes** from its roar (TekRantGaming, 10 Dec 2026). The time left is under the tree's bar
   (red and pulsing in its last minute); "TWO MINUTES LEFT" and "ONE MINUTE LEFT" with a gong; a tick each of the last
   ten seconds. In the last two minutes it attacks faster.
7. **The HUD in the fight**: the game's own ticket bars and flag row are hidden; in their place the tree's bar (its
   colour by stage: green, blue, violet), its title, the clock, the stage's name ("STAGE 2 OF 3: THE TIDE"), and the
   two carriers' bars under it (the player's own on the left, each with its wrenches), then the warnings. How (xmas_boss_client.cpp): the flag row's draw (sub_82457EE8, draw only) is
   skipped by a hook while the fight is on; the ticket bars are clips of the game's Flash HUD movie
   (`_root.fCap.home` and `.away`), emptied once a fight through the Flash call queue (the next level's HUD movie has
   them again); the match's own clock (world_sync.cpp) is not drawn.
8. **Endings.**
   - **The tree falls** first: it topples and sinks, "YOU SAVED CHRISTMAS": the round is a **draw** (both teams'
     tickets to 0 in the same tick). The game has no draw of its own: its end of round screen still names one team
     the winner, so a ribbon laid over its slanted "YOUR TEAM WON THE MATCH!" banner, tilted as it is, says
     "A DRAW: CHRISTMAS IS SAVED" for everyone (TekRantGaming, 10 Dec 2026: the event's word over the game's).
   - **A carrier sinks** first (possible in stage 3 only): the tree laughs ("HO HO HO") and sinks back into the sea,
     "CHRISTMAS IS LOST", and the team whose carrier survived wins.
   - **The time runs out** with the tree standing: it laughs and sinks, "CHRISTMAS IS RUINED": the tree wins and
     **both teams lose** (both tickets to 0, as the draw's); a red ribbon over the game's winner banner, as the
     draw's, "THE TREE WINS: CHRISTMAS IS RUINED". The round
     ends and the server goes on to its next match as after any round.
9. **Music**: TekRantGaming's track, arranged (tools/xmas_boss/arrange_music.py) and streamed by the event server
   as Community Night's songs were: its opening while the tree rises, the hit as it roars, a seamless loop of the
   intense middle while the fight lasts, an extra-intense loop from stage 3, and an ending for each outcome (the lost
   one for a sunk carrier and for the time running out). The track and its arranged files stay on the event server:
   never in git, a release or a download.

## Balance

The target: **about 7 to 8 minutes** of the 10 for a lobby of average players, so that both teams see all three
stages with time to spare, and the clock is a real threat to a weak lobby. Long enough to be an event, short enough
to stay a round's finale rather than a second round.

The numbers (`namespace tune` in bf/src/xmas_boss.cpp) and why:

| What | Value | Why |
|---|---|---|
| The tree's health | 5000 + 2000 a player (humans and bots; 8 at least) | grows with the players who shoot it: 37 000 at 16, 69 000 at 32 |
| Soft cap (no melting) | past 0.3 % of its health a second (over ~3 s), fire does a third | a third of the bar takes at least ~110 s, so the fight at least ~6 min, however many fire |
| A stage dragging (1 and 2 only) | after 120 s its bark cracks: hits count 1x more a minute (up to 4x) and it bleeds a third of its health over 120 s | every fight reaches stage 3 (by ~8.5 min at the worst: a server of bots alone) |
| Stage 3 | no crack | the storm is the race against the clock |
| Carriers | 4000, +5 % a wrench | |
| Carriers before the storm (unseen) | under 55 % its hits shrink, to an eighth near 20 %; never under 20 % in stages 1 and 2 | no carrier lost before stage 3, without the players seeing a safety net: the bar still creeps down (TekRantGaming, 10 Dec 2026: every player sees every stage, with a fighting chance throughout) |
| Into the storm | the crews' patch brings each carrier to 45 % at least | stage 3, the real fight, starts winnable |
| Most one hit can take | 4 % of a carrier | no instant wipes: at least 25 hits to sink a full carrier |
| Repair at a stage's change | 2 % + 2.5 % a wrench | the match's wrenches still matter in the fight |
| Damage to a carrier | present 40, bauble 100, ice shard 45, bat 25, gingerbread man 45, angel 80, wave 120 (broken 60), lightning 50 | |
| Hits to bring down | a present 6 + 0.6 a player (a rifle hit 1, an AA gun's 3); a bauble 3x, a shard 0.8x, a bat 0.6x, a gingerbread man 0.8x, an angel 2.5x | a full server still has to aim |
| Breaking a wave | 1.5 % of the tree's health in its 6 s charge | about 66 damage a second at 16 players: most of both teams on the tree, or a few AA guns (4 % was out of reach under the soft cap) |
| Pace, seconds between (each carrier's own; stages 1/2/3) | throws 8.5/11/14, bats 26/34/40, waves –/32/46 (both carriers), gingerbread men –/40/52, shards –/–/11, lightning –/–/22, angels –/–/26 | each stage adds its own attacks; the earlier ones slow down so the new ones have room |
| Density | throws and shards come 0.6x to 1.5x as often by players on (16 = 1x) | more players, more to shoot down |
| The last two minutes | attacks 1.5x as often | the finale |

**With player count**: the tree's health and the attacks' density both grow with players, and the hits to bring a
present down too, so the fight's length hardly changes from 8 to 64 players (the model below). Bots count as
players for health; they are weak shots (16 bots alone put 2 to 4 damage a second on the tree, runs b2 to b5), which
the crack covers.

**The model** (`Recomp\xmas-boss2\scripts\balance_sim.py`, a time step model of these numbers; each player puts
`dps` damage a second on what they aim at, each team spends up to 60 % of its fire on what flies at its carrier and
brings down up to a share of it): an average lobby (5 a player, 85 % of threats down) wins in 6.8 to 7.8 minutes at
8 to 64 players with its carriers at 75 to 90 %; a strong one (8+) in 5.6 to 5.8 (the soft cap); a weak one (3) wins
only near the end (9.2 to 10 min) or runs out of time. A lobby that lets half of what flies through still wins at
5 a player but ends stage 3 with its carriers at 20 to 50 %; at 3 a player and half through, a carrier sinks.

## Switching it on

`events.json` on the event server (gmhost.py `--events-file`, read every 2 s):

```json
{"christmas": true, "boss": {"music": "/srv/xmas/xmas_boss_music.json"}}
```

The event server is best run with `--custom-world --weather-system` (gmhost.py): a Classic server keeps the original
game's world locked, so its players get the decorations but not the Christmas weather (run xb2).

`"boss": true` is the mode with its defaults and no music. The table's other keys: `hp_scale`, `carrier_scale`,
`attack_scale` (numbers, 1 the default), `volume` (the music's, 1 the default), `enabled` (false: off). The mode turns
the Christmas look on for the server's players as `"christmas": true` does.

- gmhost.py writes `event_mode.txt` (`boss 1` and the scales) into the dedicated server's user data folder (match.txt's
  folder); the server reads it every 2 s. It runs the mode from the next round on Wake Island (found by its carriers'
  spawn points); any other level is a normal round.
- The server writes its state to `boss_state.bin` there ten times a second; gmhost.py relays it to every player as
  comms kind 18 (C_BOSS) while it is fresh (3 s) and streams the music cues on kind 13.
- Players' games take kind 18 only from an official Reborn server (world::JoinedReborn), as kinds 13 and 17.

## The parts

| Part | Where | What |
|---|---|---|
| Rules and the boss | `bf/src/xmas_boss.cpp` (dedicated server) | phases, stages, wrenches, ticket hold, the switch's deaths, spawn redirect, seat refusal, deck lock, the attacks and minions, the hits, damage, the clock, the endings |
| Shared facts | `bf/src/xmas_boss_shared.h` | Wake's carriers, the tree's place and body, the storm, the arcs and the minions' paths, the state message (kind 18) |
| World access | `bf/src/bots.cpp`, `bf/src/match_rules.cpp` (the `xmas_boss` bridge functions) | players, spawn points, vehicles, flags, ticket counters |
| Host | `server/xmas_boss.py` (with `server/gmhost.py`) | the switch, `event_mode.txt`, kind 18, the music |
| Players' game | `bf/src/xmas_boss_client.cpp` | kind 18, the scene for the renderer, the shake, the flash, the sounds, the HUD |
| Drawing | `bf/third_party/native-x-renderer/src/xmas_boss.cpp` (D426) | the tree, its projectiles and minions, bursts, waves, the wake, the storm and lightning, the decks' strips; see-through effects after the sea |
| Shake | `native-x-renderer/src/sky.cpp` (the lens pass) | BossQuake: a rumble of the picture |
| Weather | `native-x-renderer/src/christmas.cpp` | the storm darkens the Christmas sky and thickens its snow (BossStormNow) |

### The server (xmas_boss.cpp)

- **Ticket hold**: the game's ticket setter (`sub_82335388`) is hooked: while the mode is on, a counter never goes
  under 1 in the match (its first try starts the fight) and stays where it is in the fight. Only the mode's own end
  call sets 0.
- **To the carriers**: every soldier killed with the game's own kill (`sub_82303A68`, what the suicide calls), then
  the spawn hook (`sub_8236B688`, game_fixes.cpp) gives each spawn its team's carrier spawn point.
- **Seat refusal**: the seating call (`sub_82398B98`) is skipped for boats and planes while the fight is on (its
  callers ignore its result). Parked planes stay where they stand, unusable.
- **Deck lock**: every 250 ms, a soldier off its deck box (or more than 4 m under it) is killed and spawns on its deck
  again (2 s grace after a spawn).
- **Hits**: every soldier with the trigger down fires a ray from its eye along its aim at its weapon's pace (on foot
  0.11 s, in a gun 0.08 s, three times the damage); the ray is tested against the projectiles and minions first (the
  nearest), then the tree's face (double damage) and its body (spheres up its trunk). Bots hit half their shots.
  Approximate by design: the game's own bullets are not followed.
- **Bots** in the fight stand on their deck and shoot the nearest thing coming (their own carrier's first, a
  gingerbread man on their deck most of all), else the tree; 40 % of them (by where they stand) keep on the tree
  unless something comes close.
- **Minions** are sent as a start, an end, a seed and a length; every game works out where each is from its age
  (`MinionAt`), as the projectiles' arcs, so they move smoothly between messages.
- **Which team is which carrier** is found from the spawn points each round (team 1 on the US carrier on Wake; the
  state's flags bit 4 says otherwise).
- Every 30 s of the fight it logs the stage, the tree's and the carriers' health, the damage by team and what was
  shot down and what got through (the balance's evidence).

### The state message (kind 18)

Big endian, version 2 (version 1's first 46 bytes unchanged, so older hosts' reads of the ending and the flags stand),
a whole snapshot each time (a lost one costs nothing): version, phase, seq, the phase's time, the two teams'
wrenches, the tree's health and maximum, each carrier's, the tree's animation and its time, its target, the ending
(1 saved, 2 the US won, 3 Japan won, 4 the tree won: the time ran out), flags (1 stage 3, 2 tickets frozen, 4 team 1
on the Japanese carrier, 8 hardened, 16 and 32 the US and Japanese carriers held at their floor, 64 its bark
cracked), how far it has risen; then the stage, the stage's time, the storm's strength, the fight's time, how wet it
is; then up to 28 projectiles (id, kind, state, target, age, flight, health, from and to in whole metres), up to 20
minions, up to 4 waves (bit 0x80 of the state: broken) and up to 24 events (each sent for 1.5 s, games play each id
once). Under 1400 bytes at its fullest.

## Sounds

All made by the game at its start (xmas_boss_client.cpp, no files): the roar, the laugh, booms, splashes, chimes,
whooshes, clinks, the groan (the first version's), and for the three stages thunder (near and far), the bolt's
crack, the wave's rush and crash, the bats' screech, the gingerbread men's cackle and fuse hiss, the angels' choir,
shattering glass and crumbling biscuit, the stage's gong, the rise's rumble, the lightning mark's buzz, the crews'
clank, the ice volley, and two loops: the storm's wind and the drips off the tree. Nothing downloaded, nothing from
the original game.

## Tests

- `python -I server/test_xmas_boss.py`: the switch, the mode file, the state relay (versions 1 and 2), the music's
  loop and rage branch.
- In game (dev builds): `BF_DEV_BOSS=1` (the mode without a host), `BF_DEV_BOSS_AT=<s>` (the tree awakes that long
  into a round), `BF_DEV_BOSS_STAGE=2|3` (the fight starts in that stage), `BF_DEV_BOSS_END=save|sink|time` (an
  ending 75 s into the fight; time: the clock jumps to 70 s left), `BF_DEV_BOSS_HP_SCALE`,
  `BF_DEV_BOSS_CARRIER_SCALE`, `BF_DEV_BOSS_CAM=1` (the player's camera cycles five views of the fight;
  `BF_DEV_BOSS_VIEW=1..5` holds one), `BF_DEV_RESPAWN=1` (the test player presses A on the deploy screen after a
  death too: needed, the switch to the fight kills everyone). `--bf_bots_start_grace=0` on the server lets bots play
  from the first minute.
- The balance model: `python balance_sim.py [share brought down]` (Recomp\xmas-boss2\scripts).

Tested in game (10 Dec 2026; a local dedicated server, Wake Island, 16 bots and one scripted player, the mode on by
events.json; runs b1 to b11, contact sheets in Recomp\xmas-boss2\evidence):
- A full fight, bots alone (b6): the rise, stage 1 222 s, stage 2 166 s (both carriers hit by each pair of waves,
  the same moment), stage 3 146 s, then the Japanese carrier sank 534 s in (the US won; the US carrier at 65 of
  4000). The bots brought down few of the tree's throws (44 presents and 155 minions in all; 53 throws landed on
  each carrier), so their carriers took far more than a lobby of players would let through. The round then went on
  to the next as usual, the game's ticket bars back.
- b5 (the same, before the bots' 40 % on the tree): stage 1 238 s.
- The time running out (b7, `BF_DEV_BOSS_END=time`): the clock red in its last minute, "CHRISTMAS IS RUINED", the
  end of round with the "THE TREE WINS" ribbon, both teams' tickets to 0, the next round.
- The tree falling (b8, b9, b11, `save`): "A DRAW: CHRISTMAS IS SAVED" over the end of round. A carrier sinking (b6,
  b10, `sink`).
- The fight's HUD (b6): the game's ticket bars and flag row gone in the fight; the tree's bar, the clock and the
  carriers' bars at the top.
- The carriers before the storm (b16, the carriers at 30 % of their health so they get there fast): through stages 1
  and 2 both crept down to 29 %, still moving, never held at a line or sunk; at stage 3 the crews' patch brought both
  to 45 %.
- The ribbons over the game's winner banner (b17 saved, b18 the time running out): opaque, tilted as the banner.
- The GPU (b8 to b13, `NXR_GPU_SECTIONS_TEST=90`; `NXR_XMAS_FX_AB=1|2` leaves the effects' draws, or their whole pass,
  out of every other 90 frames): below.

## GPU

The renderer's decision D426 (bf/third_party/native-x-renderer/docs/decisions.md) has the figures. In short, on the
RTX 4070 Ti at 3200 x 1800: the tree and its solid parts 0.03 to 0.11 ms a frame on average by stage (0.33 at the
most, close by in the storm); its see-through effects about 0.1 to 0.15 ms (their GPU section shows more, up to
0.9 ms in stage 3, but most of that is the wait for the fog pass before it: the frame is only 0.15 ms faster
without them); up to about 0.7 ms for a few seconds as the tree rises or falls in a close view. With the
decorations, the event is about 0.3 ms a frame on average in the fight, inside its 0.5 ms. The ROG Ally at
1280 x 720: about 0.8 times these (an estimate, not measured on it).

## Known limits

- The switch to the fight kills every soldier with the game's own suicide: each player's score shows a suicide (-10).
- Parked planes stay on the decks (only their seats are refused), and the game still shows "press to enter" by them.
- The hits are the mode's own rays from each soldier's aim, not the game's bullets: close, not exact.
- Bots are poor shots at the tree; a server of bots alone reaches stage 3 by the crack and then runs out of time.
- A scripted test player with no input is kicked by the server's idle kick after some minutes (a test matter only:
  `BF_DEV_NO_IDLE_KICK=1` on the test server's run keeps it in).
