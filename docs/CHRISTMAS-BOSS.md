# The Christmas boss mode: "The Tree That Ate Christmas"

The first custom game mode of 1943 Reborn's Christmas event (TekRantGaming's idea, 9 Dec 2026; the three stage fight
since 10 Dec 2026). A Wake Island Conquest round that turns, after 10 minutes (or sooner, when a team's tickets run out), into a co-op fight of both
teams against a giant Christmas tree monster that rises from the sea between the two aircraft carriers.

Switched on only by the event server (as the Christmas look is): never by a date, never by a player's setting, never
on in normal play. Games older than the mode ignore it and see a normal round with a long last stand.

## The match

1. **Wake Island at Christmas.** The Christmas look is on (the event's flag: decorated firs, snowmen, tinsel; and on a
   server that is not Classic, the Christmas weather: dusk, a light overcast, falling snow and snow cover, D317). A
   normal Conquest round, except that every flag a team takes earns it a **wrench**: a wrench and its count by each
   team's tickets, and "+1 WRENCH" as it is earned. Each wrench is 5 % more health for that team's carrier in the
   fight and a bigger repair at each stage's change (at most 10 count). **10 minutes** (TekRantGaming, 12 Dec 2026:
   "give them 10min timer and after that 10min timer thats when the fight happens"; 3 minutes for his tests from the
   same day; **15 minutes** since 14 Dec 2026, his word: "from 3min to 15min", `kMatchLimit` in `xmas_boss_shared.h`): "THE TREE WAKES IN 9:41" under
   the game's flag row, red and pulsing in its last minute; "THE TREE STIRS" with a gong a minute before, a tick in
   each of the last ten seconds. (`match_seconds` in events.json changes it; the state carries the server's own, so
   the countdown always shows the server's.)
2. **Ten minutes up, or no tickets left: the tree awakes.** The round does not end. "THE TREE AWAKENS"; every soldier is sent to their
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
6. **The hit marker** (TekRantGaming, 12 Dec 2026: "a visual indicator that shooting the tree is damaging it"): every
   hit the server counts shows on the player's crosshair as four short strokes with a knock: white on the bark, gold
   and bigger on its face (double damage, a higher knock), grey on the hardened shell while it changes (no damage, a
   dull knock), small on a present, shard or minion. The server judges every shot (it always did: ShootRay), so the
   marker is the truth, not a guess: it lists who hit what in the last second (State::hits, by a hash of each
   player's name without its clan tag), and each game shows its own line's hits.
7. **The time limit: 10 minutes** from its roar (TekRantGaming, 10 Dec 2026). The time left is under the tree's bar
   (red and pulsing in its last minute); "TWO MINUTES LEFT" and "ONE MINUTE LEFT" with a gong; a tick each of the last
   ten seconds. In the last two minutes it attacks faster.
8. **The HUD in the fight**: the game's own ticket bars and flag row are hidden; in their place the tree's bar (its
   colour by stage: green, blue, violet), its title, the clock, the stage's name ("STAGE 2 OF 3: THE TIDE"), and the
   two carriers' bars under it (the player's own on the left, each with its wrenches), then the warnings. How (xmas_boss_client.cpp): the flag row's draw (sub_82457EE8, draw only) is
   skipped by a hook while the fight is on; the ticket bars are clips of the game's Flash HUD movie
   (`_root.fCap.home` and `.away`), emptied through the Flash call queue each time the player enters the playing
   scene (the HUD movie has them again after every deploy screen: emptied once a fight, they came back with the first
   respawn, run u0boss, 13 Dec 2026); the match's own clock (world_sync.cpp) is not drawn.
   **In the game's own manner** (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's pre-existing UI";
   `bf/src/xmas_hud.h`): every line is in the HUD's own fonts and lettering (Eurostile Bold Condensed for lines, Artbrush
   for titles: dark letters with a thin light edge, as its "IMPERIAL NAVY CAPTURED"); the wrench beside each count is
   the game's own (the repair tool's HUD icon); the carriers' bars are the game's own ticket bars (white frame, the
   blue or red fill, the nation's small flag), the player's own as the home bar on the left; the tree's bar is the
   ticket bar's frame stretched, its fill the game's fill in the stage's colour; the end of round ribbons lie on the
   game's black brush plate. The pieces are cut from the player's own game files at run time (shader_prep.cpp
   `CutHudPieces`, into `user\cache\extracted\menu`, menu art version 4) and never shipped; until they are there (or
   with `BF_DEV_NO_GAME_ART=1`) each draws a stand in of ours in the same place. Before the fight the wrench counts sit
   beside the game's own ticket bars (stage x 456..636 and 644..824, y 58..75, measured on run u0boss) and the wake
   clock right of its flag row.
9. **Endings.**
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
10. **Music**: TekRantGaming's track, arranged (tools/xmas_boss/arrange_music.py) and streamed by the event server
   as Community Night's songs were: its opening while the tree rises, the hit as it roars, a seamless loop of the
   intense middle while the fight lasts, an extra-intense loop from stage 3, and an ending for each outcome (the lost
   one for a sunk carrier and for the time running out). Since 0.4.8.11 the arranged files are in git and in every
   server package (`server/event`; TekRantGaming, 15 Dec 2026: copyright free, with full permission to share), so
   community servers can run the event; never in the game's own download.
   Since 0.4.8.11 (TekRantGaming, 15 Dec 2026: the music was only heard in stage 3) the music before the rage plays
   4 dB louder (`calm_db`): the whole track is set to -28 dB RMS and its rage is the loudest part, so in a full
   server's fight the opening and the loop went under the guns. The level eases into the rage's own as it enters.

## Balance

The target since 12 Dec 2026 (TekRantGaming: "it seems like the fight goes on for too long"): **about 4 to 5
minutes** for a lobby of average players, 3 at the fastest, under 6 for a weak lobby or a server of bots, so the fight
is the round's finale after its 10 minute match. (It was 7 to 8 by the model, and on the 64 bot test server always
the full 10: bots counted as players for its health, 133 000, so every stage dragged to its crack and the storm to
the clock.) The 10 minute limit stays as the backstop.

The numbers (`namespace tune` in bf/src/xmas_boss.cpp) and why:

| What | Value | Why |
|---|---|---|
| The tree's health | 3000 + 1200 a human + 300 a bot | grows with what shoots it (a human puts about 5 damage a second on it, a bot about 1.7 since the polish pass's bot fix, run b4): 22 200 at 16 humans, 41 400 at 32, 24 000 for 2 humans and 62 bots, 9 000 for 1 human and 16 bots |
| Soft cap (no melting) | past 0.55 % of its health a second (over ~3 s), fire does a third | a third of the bar takes at least ~60 s, so the fight at least ~3 min, however many fire |
| A stage dragging | stages 1 and 2: after 80 s its bark cracks: hits count 1x more each 30 s (up to 3x) and it bleeds a third of its health over 70 s. Stage 3: after 90 s, bleeding over 120 s | every fight reaches the storm, and ends in about 6 minutes at the worst unless a carrier sinks |
| Stage 3 | a little thicker than before: throws every 12 s, waves 40, shards 9, lightning 18, angels 22 | shorter, it is still where a carrier can be lost |
| Carriers | 4000, +5 % a wrench | |
| Carriers before the storm (unseen) | under 55 % its hits shrink, to an eighth near 20 %; never under 20 % in stages 1 and 2 | no carrier lost before stage 3, without the players seeing a safety net: the bar still creeps down (TekRantGaming, 10 Dec 2026: every player sees every stage, with a fighting chance throughout) |
| Into the storm | the crews' patch brings each carrier to 45 % at least | stage 3, the real fight, starts winnable |
| Most one hit can take | 4 % of a carrier | no instant wipes: at least 25 hits to sink a full carrier |
| Repair at a stage's change | 2 % + 2.5 % a wrench | the match's wrenches still matter in the fight |
| Damage to a carrier | present 40, bauble 100, ice shard 45, bat 25, gingerbread man 45, angel 80, wave 120 (broken 60), lightning 50 | |
| Hits to bring down | a present 6 + 0.6 a player, at least 8 (a bot a quarter; a rifle hit 1, an AA gun's 3); a bauble 3x, a shard 0.8x, a bat 0.6x, a gingerbread man 0.8x, an angel 2.5x | a full server still has to aim |
| Breaking a wave | 1.5 % of the tree's health in its 6 s charge | about 66 damage a second at 16 players: most of both teams on the tree, or a few AA guns (4 % was out of reach under the soft cap) |
| Pace, seconds between (each carrier's own; stages 1/2/3) | throws 8.5/11/12, bats 26/34/40, waves –/32/40 (both carriers), gingerbread men –/40/52, shards –/–/9, lightning –/–/18, angels –/–/22 | each stage adds its own attacks; the earlier ones slow down so the new ones have room |
| Density | throws and shards come 0.6x to 1.5x as often by players on (16 = 1x; a bot a quarter) | more players, more to shoot down (polish pass: bots counted whole, 62 bots made it 1.5x and 43 hits a present, run b1: the Japanese carrier sank 100 s into the storm) |
| The last two minutes | attacks 1.5x as often | the finale |

**With player count**: the tree's health and the attacks' density both grow with players, and the hits to bring a
present down too, so the fight's length hardly changes from 8 to 64 players (the model below). Bots count for a
quarter of a human in all three: a bot puts about 1.7 damage a second on the tree, a human about 5 (polish pass,
13 Dec 2026; the 0.3 measured before, runs b2 to b16, was of bots that mostly stood waiting for a boat and never
fired). Measured with one scripted player who does not shoot, each run two fights:

| Run | Bots | Tree's health, density | Fight (stages) | Carriers at the end |
|---|---|---|---|---|
| b1 (before: bots whole in density and hits, waiting for boats) | 61 | 16 400, 1.50 | 322 s (119/85/118), a carrier sunk | US 3070, Japan 0 |
| b3 (a bot a sixth in density and hits) | 61 | 16 400, 0.70 | 251 and 261 s | 85 to 88 % |
| b4 (and the bots off the boats) | 61 | 16 400, 0.70 | 167 and 172 s: the soft cap's floor | 90 to 95 % |
| b5 (a bot a quarter, now) | 61 | 22 500, 1.02 | 220 and 207 s (71/70/79, 64/67/76) | 77 to 91 % |
| b6 (a bot a quarter, now) | 16 | 9 000, 0.60 | 213 and 210 s (61/70/82, 64/71/75) | 83 to 93 % |

With humans who shoot the fight runs longer than with bots alone (more health each), the model's 4 to 5 minutes.

**The model** (`Recomp\xmas-boss2\scripts\balance_sim.py`, a time step model of these numbers; each player puts
`dps` damage a second on what they aim at, each team spends up to 60 % of its fire on what flies at its carrier and
brings down up to a share of it; a bot 0.3 on the tree), 12 Dec 2026's numbers: an average lobby (5 a player, 85 % of
threats down) wins in 4.3 to 4.8 minutes at 8 to 64 players; a strong one (8+) in 3.2 to 3.6 (the soft cap); a weak
one (3) in 5.2 to 5.4. Servers mostly of bots (1 to 16 humans with 16 to 62 bots) in 3.5 to 5.5. A lobby that brings
down half of what flies at it ends the storm with its carriers at 40 to 75 %; at a third, 20 to 75 %, a weak one
near sinking: the storm stays the real fight. (Stages 1 and 2 cannot sink a carrier: the unseen taper below.)

## Switching it on

`events.json` on the event server (gmhost.py `--events-file`, read every 2 s):

```json
{"christmas": true, "boss": {"music": "/srv/xmas/xmas_boss_music.json"}}
```

The event server is best run with `--custom-world --weather-system` (gmhost.py): a Classic server keeps the original
game's world locked, so its players get the decorations but not the Christmas weather (run xb2).

`"boss": true` is the mode with its defaults and no music. The table's other keys: `hp_scale`, `carrier_scale`,
`attack_scale` (numbers, 1 the default), `match_seconds` (the normal match before the fight, 900 the default since 14 Dec 2026; 60 to
3600), `volume` (the music's, 1 the default), `calm_db` (how much louder the music is before its rage, 4 the
default, 0 to 10), `enabled` (false: off). The mode turns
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
| Photo textures | `native-x-renderer/src/christmas_textures.cpp` (D601), `bf/data/christmas/textures` (`tools/xmas_textures.py`) | ambientCG's CC0 texture sets as two texture arrays; sampled from three sides by the tree, its minions and thrown things, Santa's Air Raid's things and the decorations |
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
  unless something comes close. They neither seek a boat nor wait on the deck for one, nor try a plane's seat
  (bots.cpp `boss_fight`; until the polish pass they walked down the ramps for the locked boats into the well dock,
  and the deck lock sent them back: 499 times in run b1's 12 minutes, each a suicide in the kill feed, and those
  waiting for a boat never fired).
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

Recordings since the polish pass (13 Dec 2026): short MP3s in `bf/data/christmas/sounds` (mono, 48 kHz, 80 kbit/s),
cut and levelled by `tools/xmas_sounds.py` from CC0 recordings on Freesound and ThatZaliaSGuy's CC0 weather sounds;
every source, author and licence in that folder's `NOTICE.md` (credited in THIRD_PARTY_NOTICES.md). `xmas_sfx.cpp`
decodes them (the SDK's FFmpeg) on a thread once the mode is live, each scaled to its made sound's peak, so the mix is
as it was: the Game sound device, the master and effects volumes, panned and fading by where the sound is. A missing
file keeps its made sound (sines and noise, as before); `BF_XMAS_MADE_SOUNDS=1` keeps them all.

Since 14 Dec 2026 each sound from a place has a reach past which it is not heard (`xmas_sfx::Falloff`, see
docs/CHRISTMAS-CORAL.md "Sounds"): the tree's own voice, a carrier sunk or struck by a wave 1,500 to 2,400 m (both decks
hear it, full within 300 m as before), a present striking a deck 1,200 m, a swarm or a shard volley 1,200 m, a throw
900 m, a gingerbread man or ice angel broken 500 m, a present shot down 500 m, a lightning mark 400 m, a fuse 250 m.

The boss's (xmas_boss_client.cpp): the roar (two monster roars, slowed), the evil laugh, the far explosion, the big
splash, a glockenspiel chime, a whoosh, a wrench on metal (a wrench earned), a tree's creak (the groan), and for the
three stages the weather's own distant thunder and close strike, ocean waves' rush and crash, a screech (bats), a
goblin's cackle and a burning fuse (gingerbread men), an angelic choir, breaking glass and a crunchy biscuit, a gong,
an earthquake's rumble (the rise), an electric buzz (the lightning mark), metal repair clanks (the crews), breaking
icicles (the ice volley), knocks on a wooden door (the hit marker's three: face, bark, shell), a clock's tick for the
last ten seconds, and two loops: the hurricane's wind and cave drips. Nothing from the original game or any other.

## Tests

- `python -I server/test_xmas_boss.py`: the switch, the mode file, the state relay (versions 1 and 2), the music's
  loop and rage branch.
- In game (dev builds): `BF_DEV_BOSS=1` (the mode without a host), `BF_DEV_BOSS_AT=<s>` (the tree awakes that long
  into a round; the match's countdown counts to it), `BF_DEV_BOSS_FIRE=1` (every human fires at the tree, its face
  every other second: the hit marker's test), `BF_DEV_BOSS_STAGE=2|3` (the fight starts in that stage), `BF_DEV_BOSS_END=save|sink|time` (an
  ending 75 s into the fight; time: the clock jumps to 70 s left), `BF_DEV_BOSS_HP_SCALE`,
  `BF_DEV_BOSS_CARRIER_SCALE`, `BF_DEV_BOSS_CAM=1` (the player's camera cycles five views of the fight;
  `BF_DEV_BOSS_VIEW=1..5` holds one; `BF_DEV_BOSS_EYE="x,y,z,tx,ty,tz"` a view of the test's own), `NXR_XMAS_PHOTOS=0|ab`
(the photo textures off, or on and off by turns, 5 s each: D601), `BF_DEV_RESPAWN=1` (the test player presses A on the deploy screen after a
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
- 12 Dec 2026 (TekRantGaming's three asks):
  - The match's countdown (b19, b21; `BF_DEV_BOSS_AT` sets the server's limit, which the state carries): "THE TREE WAKES
    IN" counting down right of the flag row, red in its last minute, clear of the game's "... CAPTURED" lines (under
    the flag row it ran into them, b20); "THE TREE STIRS" at one minute; the tree woke at the limit.
  - The hit marker (b20, `BF_DEV_BOSS_FIRE=1`: the test player fires at the tree, its face every other second): the
    server and the game found the same player's line (name hash 0a8a10 in both logs); gold strokes on face hits,
    white on the bark, grey on the hardened shell at the stage changes.
  - The balance (1 human and 16 bots, the tree at 7400): b19 381 s (stages 127/89/165 s; carriers ended at 29 % and
    14 %: the storm still a fight), b20 277 s with the test player firing (104/74/99 s), against 534 s and a sunk
    carrier for the same lobby before (b6). The storm's crack was then brought from 100/140 s to 90/120 s.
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

The photo textures (D601, 12 Dec 2026): +0.014 ms a frame in the fight's five test views, +0.16 ms at the most with
the tree's face and arms filling a close view (3200 x 1800); about 45 MB of video memory; nothing far off (they fade
to their mean and are not read).

## Textures (D601, 12 Dec 2026)

TekRantGaming: "Can everything be textured now?", with CC0 photo textures. Sixteen of ambientCG's sets (bark, needles,
ice, snow, paper, satin, felt, fur, leather, wood, brushed metal, iron, foil, gingerbread, sugar, rubber) are in
`bf/data/christmas/textures`, made by `python -I tools/xmas_textures.py <folder of the unpacked 1K-JPG zips>`. The
tree's bark, needles, icicles, ice shards, snow and gingerbread men take them over their own colours and patterns, as do
Santa's Air Raid's presents, balloons, ribbons, foil, Santa, his sleigh and reindeer, the depots' iron and the
parachutes; since the polish pass also the coal (ambientCG Rock031) and the antlers and horns (the wood layer). So do
the decorations (snowmen, firs, tinsel) and the models (`tools/xmas_models.py`, run after it: their
textures baked from the photos). The water, cloud, foam, glass, skin, feathers and holly keep their own looks. Without
the folder the event draws as before. Details, tuning and costs: NativeXRenderer's decisions.md, D601.

## Known limits

- The switch to the fight sends every soldier to their carrier through the game's own suicide (the deck lock too):
  since the polish pass it costs nothing (no -10, no death or suicide in the stats: `server_stats::ModeKill`), but
  the kill feed still shows it as a suicide (name, cross, name: run b1's screenshot).
- Parked planes stay on the decks (only their seats are refused), and the game still shows "press to enter" by them.
- The hits are the mode's own rays from each soldier's aim, not the game's bullets: close, not exact.
- A server of bots alone saves Christmas in about 3.5 minutes with its carriers above 75 % (runs b5, b6): an easy
  win, as a fun event should be; the storm is the real fight only with humans in it.
- A scripted test player with no input is kicked by the server's idle kick after some minutes (a test matter only:
  `BF_DEV_NO_IDLE_KICK=1` on the test server's run keeps it in).

## The song and light show at 7:00 (D611, 14 Dec 2026)

TekRantGaming's Kinetic Krampus plays for every player when the tree's countdown reaches 7:00, with a calm Christmas
light show (warm white and gold searchlights, red, gold and green fans, a mirror ball) moving in step with it; night
falls over 2.5 s just before it and day comes back as fast after. It ends with the song (3:40, so at 3:20 on the countdown). The
server's `community_night.json` turns it on: `"boss_show": {"music": "kinetic_krampus.bfmusic", "at_left": 422.5,
"look": 4, "disco": false}` (server/community_night.py; the .bfmusic starts with 2.5 s of quiet for the night to fall). Since 0.4.8.11 the song is in
git and every server package (`server/event/kinetic_krampus.bfmusic`, with `server/event/christmas_show.json`, the file a
community Christmas Event server's manager starts its host with); never in the game's own download.
