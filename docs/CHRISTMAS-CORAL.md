# The Christmas event's second mode: "Santa's Air Raid"

1943 Reborn's second Christmas event mode (TekRantGaming's idea, 9 Dec 2026): a 20-minute team points race on
**Coral Sea**, in the air and over the islands. Gifts hang under balloons, Christmas crackers fly their loops, Krampus's
coal depots stand on the islands and Santa's sleigh crosses the sea twice. Every hit target scores for the shooter's
team; the team with more points when the 10 minutes are up wins, and equal points are a draw.

Switched on only by the event server (as the Christmas look and the boss mode are): never by a date, never by a
player's setting, never on in normal play. Games older than the mode ignore it and see a normal 20-minute round whose
winner the server decides.

## The match

| Target | Points | How many | Health | Back after |
|---|---|---|---|---|
| Gift (a present under three balloons) | 1 | 45: 9 clusters of 5, 110 to 290 m up | one hit | 10 s, the same place |
| Christmas cracker (spinning, a sparkle trail) | 5 | 7, each on its own loop (27 to 32 m/s) | a bar (about 1.5 s of a fighter's guns) | 10 s, its loop's start |
| Krampus's coal depot (on the islands) | 20 | 3 standing at a time, over 10 sites | a big bar (three good bombs, or long strafing) | 10 s, at another site |
| Santa's sleigh (Santa, six reindeer and Rudolph) | 50 | two runs: 5:00 and 12:30 | a large bar, bigger with more players (a bot an eighth of a player) | - |
| Golden gift (from Santa's sack) | 3 | 5, on parachutes, when Santa falls to half health | one hit | - |
| An enemy player killed | 2 | - | - | - |

- **Kills**: killing a player of the other team (in the air or on the ground, bots too) scores 2 for the killer's
  team and shows in the feed ("Name +2 KILL"). A pilot or driver who crashes or dies by their own hand within 10 s of
  a hit by the other side on their plane or vehicle is the kill of the one who last hit it. Otherwise a team kill, a
  suicide or a death to the world scores nothing.
  `kill_points` in the event server's tuning changes it (0 to 20; 0 is none).
- **Gifts** bob and turn under their balloons. A hit pops one (sparks, a pop) and it hangs there again 10 s later.
- **Crackers** fly fixed loops over the sea and islands, spinning, a trail of sparkles behind. Destroyed: a bang, a
  burst of confetti and a paper crown tumbling down.
- **Krampus's depots**: a black bin heaped with coal, two red horns, Krampus's banner, embers that glow more the more
  it is hurt, and a red beam of light 120 m up so pilots find it from afar. Bombs do most of the damage (a pilot's
  bomb button: the bomb is followed from the plane with its speed and lands where it would), guns chip at it. When one
  goes (a blast, coal flung out) the next site is shown at once with a gold beam and "NEXT DEPOT 0:10", and the depot
  rises out of the ground there 10 s later. The sites are picked so the three standing are, together, about as far
  from each team's carriers.
- **Santa**: 10 s before his run a bell and "SANTA IS COMING"; then "SANTA SPOTTED" and he crosses the map in 90 s
  from one corner to the other (the first run south west to north east, the second the mirror), weaving and swelling,
  his bells louder as he nears, "HO HO HO" now and then. At half health his sack spills the five golden gifts. The
  **last hit** scores the 50 points: the sleigh tumbles into the sea and Santa floats down under a red and white
  parachute (nobody is hurt). Not downed in time: "SANTA GOT AWAY".
- **The clock**: the round is 10 minutes (TekRantGaming, 15 Dec 2026; 20 until 0.4.8.11) (the server's time limit forced for the mode; the round timer above the
  ticket bars shows it, and the mode's own panel does). The tickets stand still: they do not count. "FINAL MINUTE" at
  19:00 (the clock pulses red; a tick each of the last ten seconds). At 20:00 the round ends by points: the losing
  team's tickets go to 0 (the game's own end of round); on a draw both teams' at once. The game has no draw: its end
  of round screen always names a winner ("YOUR TEAM LOST THE MATCH!"), so after a drawn match the players' games
  cover that headline with a slanted black plate of the same kind, "IT'S A DRAW!", and lay a ribbon across the
  screen's foot: "A DRAW: CHRISTMAS IS SHARED".
- **Weather**: Daybreak's dawn for the whole match (the event server runs `--daybreak`; with the tickets held it
  stays at first light). **No snow at any point** (TekRantGaming, 15 Dec 2026: "Not interested in snow starting us at
  all now during that particular map"): nothing falls, nothing lies, the grass stays green. Until 0.4.8.11 snow fell
  from 10:00 to 15:00 of the 20 minute match (5:00 to 7:30 of the 10 minute one) and lay after it. The players' games
  tell the renderer "no snow" every frame of the round (`SetEventSnow(0, 0)`), which also keeps away the snowfall and
  lying cover the Christmas event has on its other maps; the snowball explosions (D419) and the decorations stay.
- **Bots** play: in the mode they do not sit Coral Sea out, they take planes and fly at the targets (the nearest by a
  weighting that favours Santa, then depots and crackers), firing and bombing as players do.
- **Planes for a full server** (D427, TekRantGaming's playtest of 10 Dec 2026: with 62 bots and players, half
  stood on the carriers). Coral Sea's plane spawners allow 8 of their kind on the whole map (MaxVehiclesPerMap 8): 8
  planes a side. While the mode runs that is 32 on the server (four spawners of eight a side), set in the spawners'
  data at the mode's round start (found in about 0.1 to 0.2 s on a thread of its own) and put back to 8 when its
  round ends or the next starts; Classic Coral Sea is never changed. Runs c1 and c4 (62 bots, 64 slots): before, 16
  planes out and 46 of 62 soldiers on foot all round; after, 64 planes out, 61 manned, 1 soldier on foot, and "back to
  8" at the round's end. The server logs every 30 s of the mode "N planes out, M manned; A soldiers alive, F on foot",
  and "not on Coral Sea" once a round (it said so every 2 s before).
- **Planes for the players first** (TekRantGaming's 0.4.8.10-test4 play, 14 Dec 2026: "The nanosecond a plane spawns
  in, a bot teleports into the plane, stopping real players from being able to get into planes"). Each spawner keeps
  one plane on the deck at a time and makes the next 2 s after it leaves, and every bot took any free plane within
  160 m the moment it was made (the server seats it: no walk). Now (bots.cpp `UpdatePlanesFirst`, twice a second):
  each player on foot has the free plane nearest them within 250 m kept for them, and a plane made less than 6 s ago is
  left to the players while its side has a player not in a vehicle (on foot, or dead and about to spawn). Bots take
  every other plane as before; a server of bots alone flies as it did. The server logs every 30 s "planes for the
  players first: ... planes kept for them now; bots passed over a kept plane N times, a new one M times".
  `BF_BOTS_PLANES_FIRST_OFF=1` (tests): as before.

## How the things look

Every thing is built by NativeXRenderer from simple shapes each frame (boxes, tubes, spheres, cones) and painted in
its pixel shader with a **material**: a pattern worked out from the point's place on its own thing, so it moves and
turns with it, and fades to its average where a pixel is too coarse for it (no shimmer far off). No picture files.

| Material | On | Pattern |
|---|---|---|
| Wrapping paper | gifts, the sack's presents, confetti, paper crowns | diagonal stripes of a lighter tint, gold dots, paper grain |
| Satin ribbon | the gifts' ribbons and bows | fine threads, a sheen |
| Rubber | balloons | smooth, glossy, the sky in it |
| Crinkled foil | crackers, golden gifts | crinkles that catch the light, a printed band of white stars (turning with the cracker's spin) |
| Gold | trims, runners, crackers' bands | brushed, bright highlights |
| Felt / fur trim / beard / skin | Santa | a soft weave and folds; fluffy white; hanging strands; warm skin |
| Painted boards | the sleigh | plank seams, a gloss, the paint worn through to wood here and there |
| Coat / antler | the reindeer | hair along the body, a darker back and paler belly; pale streaked bone |
| Riveted iron / coal / horn / cloth / wood | Krampus's depots | panel seams, rivets and rust; black faceted lumps that glint; ridged horns dark at the root; a coarse banner weave; a grained pole |
| Leather | belts, boots, mittens, harness | near black, creased, dull |
| Silk | parachutes | ripstop squares, a soft sheen |

The colours are a little softer than the flat ones (less saturated and bright) and the things' own glow is less;
glossy materials take a highlight from the sun and a little of the sky. The bulbs, embers, beams and sparkles keep
their plain glowing colours, and the first Christmas mode's tree is drawn as before (its material is none).

## The HUD

In the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's pre-existing UI";
`bf/src/xmas_hud.h`, shared by the three modes): the HUD's own fonts and lettering (Eurostile Bold Condensed and
Artbrush, dark letters with a thin light edge), its ticket bars, flags, objective diamond, tagged vehicle corners,
arrow, name tag bar and black brush plate, all cut from the player's own game files at run time (shader_prep.cpp
`CutHudPieces`, never shipped; a stand in of ours until they are there).

- **The points** where the game's ticket bars are (the game's bars, clips of its Flash HUD movie, are emptied each
  time the player enters the playing scene while the mode runs), as Present Run's since 14 Dec 2026 (TekRantGaming:
  "the Eojima UI that we now have would work extremely well on our Coral C Christmas event ... we could just say
  points earned"): "POINTS EARNED" in the game's message lettering; under it each team's points in the game's figures
  (white with a dark edge, as its ammo count) beside its nation's small flag, the player's team on the left; "+N"
  rising beside them as a team scores. No bars.
- **The clock** between the two teams' points, in the lettering of world_sync.cpp's match clock (that clock is not
  drawn while the mode runs), red and pulsing in the final minute. Right of the game's flag row: "SANTA IN 0:42" in
  the minute before a run (until 0.4.8.11 also "SNOW" while it fell).
- **The score feed** on the right, no boxes: the side's small conquest flag, the name in its HUD colour, "+5 CRACKER",
  fading after 7 s.
- **Your own points**: a gold "+N" over the crosshair in the game's figures, with a chime.
- **Health bars**: the game's name tag bar over the crackers (within 650 m), the depots (1200 m) and Santa; Santa's
  also at the top, under the game's capture messages (the ticket bar's frame, the objective's gold), with the time
  left in his run.
- **Markers**: each standing depot (the game's tagged vehicle corners in red, its distance), the next depot (gold
  corners, its count down), Santa (the game's gold objective diamond; the game's arrow at the screen's edge, turned to
  him, when he is off screen).
- **Banners** in the game's capture message manner (an Artbrush title, its line in Eurostile, no box): the start,
  Santa coming / spotted / down / got away, the sack spilling, a depot destroyed (who scored), the final minute, the
  result. (The snow's banner went with the snow, 15 Dec 2026: the server no longer sends kEvSnow / kEvSnowEnd, and a
  game shows nothing for them.)
- **A draw**: the game's black brush plate over its end of round headline, "IT'S A DRAW!", and another across the foot.
  The plate reaches the page's right edge: the game's headline is longer in some languages (Italian's reaches it).
- **Languages**: text with a letter the game's font lacks is drawn whole in ours. The game's Artbrush atlases hold a
  placeholder box for about 200 codes (Ë, Ç, Â, Ï, Û, Æ, Œ, Ÿ and the lower case accented letters among them):
  bf_font.cpp `FindBoxes` finds the box (one bitmap shared by 16 or more codes) and `GameText` treats those as missing.

## Sounds

Recordings since the polish pass (13 Dec 2026): short MP3s in `bf/data/christmas/sounds` (mono, 48 kHz, 80 kbit/s),
cut and levelled by `tools/xmas_sounds.py` from CC0 recordings on Freesound and ThatZaliaSGuy's CC0 weather sounds;
every source, author and licence in that folder's `NOTICE.md` (credited in THIRD_PARTY_NOTICES.md). `xmas_sfx.cpp`
decodes them (the SDK's FFmpeg) on a thread once the mode is live, each scaled to its made sound's peak, so the mix is
as it was: the Game sound device, the master and effects volumes, panned and fading by where the sound is. A missing
file keeps its made sound (sines and noise, as before); `BF_XMAS_MADE_SOUNDS=1` keeps them all.

**Heard only near where they happen** (TekRantGaming, 14 Dec 2026: "I shouldn't be able to hear a player at the other
side of the map popping a balloon"): every sound from a place (all three modes) goes through `xmas_sfx::Falloff`: full
within an eighth of its reach, then half as loud each doubling of the distance, faded to nothing over the last 40% and
silent past its reach. Reaches here: a gift's pop and a golden gift 300 m, a cracker 500 m, a bomb 600 m, the next
depot's tick 700 m, a depot 900 m, Santa's sleigh, "Ho, ho, ho!" and his fall 1,400 m. Before, sounds fell as
1 / (1 + distance / (reach / 2)) and were cut only below 4%: a pop 1 km away still played at 14%. The announcer's cues
(the banners' bells and fanfares, the clock's ticks, a player's own points' chime) stay heard everywhere.
`BF_XMAS_SOUND_REACH_OLD=1` (tests): the old fall; `BF_DEV_XMAS_SOUND_LOG=1`: each sound's distance and level logged.

The raid's (xmas_coral_client.cpp): a balloon bursting, a party cracker with a firecracker's crackle, a large
explosion (the depot), a man's "Ho, ho, ho!", sleigh bells (a second, again each second while Santa is within 700 m,
louder as he nears), a glockenspiel chime (golden gifts, your own points), a hand bell (the banners), a clock's tick
(the last ten seconds) and a "tada" fanfare (the start and the end).

## Switching it on

`events.json` on the event server (gmhost.py `--events-file`, read every 2 s):

```json
{"christmas": true, "coral": true}
```

or with its tuning (each scale 1 the default; `minutes` 20, `kill_points` 2):

```json
{"christmas": true, "coral": {"minutes": 10, "santa_scale": 1.0, "cracker_scale": 1.0, "depot_scale": 1.0, "kill_points": 2}}
```

The event server is best run with `--custom-world --weather-system --daybreak`: Daybreak's dawn for the match, with no
snow (since 15 Dec 2026). A Classic server keeps the original world (its players still get the
targets, the HUD and the Christmas look). The mode turns the Christmas look on, as `"christmas": true` does.

- gmhost.py (`server/xmas_coral.py`) writes `coral_mode.txt` (`coral 1` and the tuning) into the dedicated server's
  user data folder (match.txt's folder); the server reads it every 2 s and runs the mode from the next Coral Sea round
  (found by spawn points by both teams' carriers). Any other level is a normal round.
- The server writes its state to `coral_state.bin` there ten times a second; gmhost.py relays it to every player as
  comms kind 19 (C_CORAL) while it is fresh (3 s).
- Players' games take kind 19 only from an official Reborn server (world::JoinedReborn), as kinds 13, 17 and 18.

## The parts

| Part | Where | What |
|---|---|---|
| Shared facts | `bf/src/xmas_coral_shared.h` | Coral Sea's layout, the crackers' loops and Santa's runs (both sides work out the same places from the same clocks), the schedule, the state message (kind 19) |
| Layout | `tools/xmas_coral/layout.py` | measures the gift clusters, loops, runs and depot sites against Coral Sea's own ground and objects, and prints the tables |
| Rules | `bf/src/xmas_coral.cpp` (dedicated server) | the switch, the targets, the hits and bombs, the points, Santa, the depots, the clock and the ending |
| World access | `bf/src/bots.cpp` (`xmas_boss::WorldPlayers`: planes' noses, the bomb button), `bf/src/match_rules.cpp` (the time limit, time up, the round's clock), `bf/src/xmas_boss.cpp` (the ticket hold, shared), `bf/src/server_stats.cpp` (the game's kills: NoteKill) | |
| Bots | `bf/src/bots.cpp` | in the mode: no sitting out, planes taken, flown at the mode's targets and at the other team's planes they spot (always within 400 m, a third of them within 900 m, led by the bullets' time); the hits on a vehicle's driver noted for a crash's kill (LastEnemyHitOn); a bot that passes within 230 m of its target pointing well away flies straight on for 5 s before it turns back (it circled its target before) |
| Host | `server/xmas_coral.py` (with `server/gmhost.py`) | the switch, `coral_mode.txt`, kind 19 |
| Players' game | `bf/src/xmas_coral_client.cpp` | kind 19, the scene, no snow (`SetEventSnow(0, 0)`), the sounds, the HUD |
| Drawing | `native-x-renderer/src/xmas_boss.cpp` | the new things (gift, cracker, sleigh and reindeer, depot, beam, confetti, crown, parachute, coal) in BossScene, its tree off (`tree = false`); their materials (Mesh::mat and Frame: the kind's float carries kind + 32 x material, the vertex's second vec4 its place on its thing; kPS's Surface) and the camera's place for the highlights (worked out from the projection) |
| Weather | `native-x-renderer/src/christmas.cpp` | `SetEventSnow(fall, cover)`: the Christmas weather keeps the host's own world (Daybreak) and snows by amount (Santa's Air Raid sends 0, 0 since 15 Dec 2026: no snow) |
| Text | `bf/lang/*.json`, `bf/src/lang_strings.inc` | the mode's lines in six languages |

### The server (xmas_coral.cpp)

- **Ticket hold**: mode 1's hook on the ticket setter (`sub_82335388`) asks this mode first: while it runs, the
  counters stay where they are. Only the mode's own end call sets 0.
- **The clock**: match_rules.cpp's time limit is the mode's length while it runs; at time up it hands the ending to
  the mode (`TimeUp`), which compares the points.
- **Hits** (approximate by design, as mode 1): a pilot fires along the plane's nose (its matrix) every 80 ms while
  the guns' trigger is down, a soldier or gunner along its aim every 110 ms. The ray is tested against spheres round
  the targets (gifts 4.5 m, crackers 6 m, Santa's sleigh 7 m and his reindeer 4.5 m, golden gifts 4 m, depots 9 m);
  the nearest it passes through takes the damage. Bots' rays are a little wider (their aim's spread) and 60 % of their
  shots count.
- **Bombs**: on a pilot's bomb button (input 8, pressed), a bomb falls from the plane with its speed (worked out from
  its place a moment before); it lands at the depot's height, and a depot within 24 m takes damage by how near.
  Bot pilots have no bomb button of their own (their controls stop at the guns): the server drops one for a bot when
  its sum says it would land within 14 m of a standing depot, at most every 2.5 s.
- **Which team is which**: the game's team 1 may be either side on a Pacific level; the server finds it from the
  spawn points by each team's carriers (the state's flags bit 2: team 1 is Japan's).

### The state message (kind 19)

Big endian, version 1, a whole snapshot each time: version, phase, seq, the match's clock and length, both teams'
points, the result, flags (1 the final minute, 2 team 1 is Japan's); the 45 gifts as bits; each cracker's state,
lap clock and health; Santa's state, run, sack, clock, health, maximum and place; up to 16 golden gifts (id, state,
age, where they spilled); up to 12 depots (site, state, clock, health, maximum); up to 32 events (id, type, team,
points, place in whole metres and the scorer's name; each sent for 1.5 s, games play each id once).

## Tests

- In game (dev builds): `BF_DEV_CORAL=1` (the mode without a host), `BF_DEV_CORAL_MINUTES=<m>` (a shorter match:
  every time in the schedule scaled, except the 10 s warnings and respawns and the final minute),
  `BF_DEV_CORAL_CAM=1` (the player's camera cycles views: gifts, a cracker, a depot, the middle; Santa's sleigh while
  he flies; with `BF_DEV_CORAL_BURST=1` and `NXR_FRAME_DUMP=<dir>,rain,90,2` the depot and Santa seen close, 25 and
  16 m, and frames in a row of each: the polish pass's texture checks), `BF_DEV_CORAL_TIE=1` (both teams' points made equal 20 s before the end: the draw),
  `BF_DEV_CORAL_SANTA_SCALE=<k>` (Santa's health times k), `BF_DEV_NO_IDLE_KICK=1` (on the server: a scripted test
  player who watches through the test camera is not idle-kicked after five minutes).
- `--bf_bots_start_grace=0` on the server lets bots play from the first minute.
- The test runs (xmas-coral\scripts\xc.ps1: a dedicated server on Coral Sea, gmhost.py with its own throwaway key,
  `"coral": {"minutes": 6}`) and their contact sheets: see the session's evidence folder.

### Results (9 Dec 2026)

Local dedicated server on Coral Sea, 16 bots, one scripted test player watching through the test camera, the event
server's events.json with `"coral"`, `--custom-world --weather-system --daybreak`; 6-minute matches (the schedule
scaled: Santa at 1:30 and 3:45, snow from 3:00 to 4:30, the final minute at 5:00):

- **xc1** (full tuning): the mode found Coral Sea, three depots stood, gifts and crackers drawn and scored by bots,
  Santa came twice ("SANTA IS COMING", spotted, got away with 1273 of 1300), the snow came and went on time, the final
  minute at 5:00, and time up ended the round by points (the US 20 - Japan 5). The next round ran the mode again from
  0. (The test player was idle-kicked at 5:26: since then `BF_DEV_NO_IDLE_KICK=1`.)
- **xc2** (Santa x0.25, bots flying the new way): bots scored 68 gifts and 9 crackers and bombed depots; Santa got
  away twice (259 and 184 of 325 left).
- **xc3** (Santa x0.08, depots x0.35, the tie test, the textured build): Santa's sack spilled its golden gifts at half
  health, two were scored (+3 each), and Santa was **shot down** (+50, the sleigh into the sea, Santa under his
  parachute); two depots were **bombed out** (+20 each) and the next rose at a new site 10 s later; the tie test made
  the points equal 20 s before the end and the end was **a draw** (122 - 122) with the ribbon over the end of round
  screen.
- **xc5** (2-minute matches, the tie test): two draws in a row; the "IT'S A DRAW!" plate over the game's headline and the ribbon under it on the end of round screen; the mode ran again each round.

- **xc8** (4 minutes, kills scoring, bots fighting the other team's planes): six enemy kills, three a side, each +2
  for the killer's team and in the feed ("Name +2 KILL"); 32 - 33 at time up. (No crash came within 10 s of an
  enemy's hit in it: the crash's credit is not yet seen in a match.)

Contact sheets and log lines: `F:\1943 Reborn\Recomp\xmas-coral\evidence\` (local, not in the repository).

### Polish pass (13 Dec 2026, branch xmas-polish)

TekRantGaming: balanced for fun on casual servers, from a few players to full with bots. Runs on a local dedicated
server, registered as official with a throwaway key, 62 bots and the test player, 6-minute matches
(`xmas-polish\scripts\xt.ps1`):

| | c1 (before) | c2 (after) |
|---|---|---|
| Santa's health | 3550 ("62 players": bots counted whole) | 881 (1 player and 61 bots, a bot an eighth) |
| Taken off in his runs | 207, 642 | 465, 498 |
| His sack (golden gifts at half health) | never | every run; a golden gift scored (+3) |
| Points at time up | US 198 - Japan 256 | US 190 - Japan 180 |

The gifts, crackers, depots, kills and the round after (round 2 ran the mode again from 0 in both) were as before.
Fixed in the same pass (see the commits): a mode switched off mid-round now plays its round to the end for everyone
(before, players lost it at once and every bot left Coral Sea); a bomb lands on its own depot (it kept the depot's
place in a list that shifts); the state message is kept under 1380 bytes; one "off" state at the round change. The
sounds are recordings (above). Run cb1 and cb2 (`BF_DEV_CORAL_BURST=1`): the reindeer's antlers from 16 m in 35
frames in a row (no flicker), the depot's coal and Krampus's horns from 25 m (cb2; at 12 m in cb1 the camera was in
the island's bushes). Run cb3 (3-minute match, 16 bots, `BF_DEV_CORAL_TIE=1`): "time is up: US 18 - Japan 18: a
draw", the player's game got the ending at 18 - 18, and round 2 ran the mode again.

## Known limits

- Hits are the mode's own rays along a plane's nose or a soldier's aim, not the game's bullets: close, not exact.
- Bombs are the mode's own, worked out from the bomb button: the game's own bomb still drops and explodes where it
  falls, and only the mode's sum scores.
- **Santa's health** is 450 + 50 a player, at least 8 players' worth, a bot counting an eighth of a player, times
  `santa_scale` (polish pass). A server of bots alone spills his sack every run but does not finish him (c2: 881
  health, the bots took 465 and 498); a player or two joining in can. Not yet tried with real players.
- Bots' bombs are dropped for them by the server (they have no bomb button); a bot's sight is good to about 3 to 15 m.
- The draw's plate covers the end of round screen's headline where it is on a 16:9 screen (the screen fitted whole);
  other shapes of screen are not checked.
- Not yet tested: a whole 20-minute match, several real players, a Linux server, a game older than the mode on the
  event server.
- The things are drawn by NativeXRenderer (on by default); with it off a player sees the HUD and hears the sounds but
  not the targets.
