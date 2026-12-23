# Christmas event for the 1943 maps: spec and status

The event's look, plan and rules were written by ThatZaliaSGuy (8 Dec 2026, with their hand-off of 9 Dec 2026, merged
in below). They were ThatZaliaSGuy's proposals; TekRantGaming's rulings on them (9 Dec 2026) are listed under
"TekRantGaming's decisions" at the end, and anything not ruled on there is still open. This document is the spec for finishing
it: what is done, what is left, how each piece should work, and the rules every piece follows.

## The idea

Every 1943 map, over the holidays: a snowy, overcast dusk with light snowfall; snow that blasts clear; Christmas
trees in the huts and houses; snowmen; tinsel and lights on the lamp posts' power lines and lights in the palms. Then
the fun part: Santa-suited USMC and elf-themed Japanese, candy-cane bazookas, rifles with striped wood, gingerbread
huts, and Santa's sleigh in place of the bomber run, dropping presents with a "Ho, ho, ho!".

## Rules for every piece

Adopted as project rules by TekRantGaming on 9 Dec 2026.

- **One switch, the event server's.** Everything is drawn or changed only while `ChristmasOn()` (`src/christmas.h`)
  is true, and only the server decides that (TekRantGaming, 9 Dec 2026: no date window, no player setting; "purely
  going to be enabled or disabled through access to an event server", as Community Night's was). The host writes
  `{"christmas": true}` to the server's `events.json` (see "Turning it on" below); `gmhost.py` sends it to every
  player in the match every 2 s (comms kind 17), and the game takes it only from an official Reborn server. With it
  off, the game must draw and sound exactly as without the event.
- **Art.** No art derived from the original game goes into git. Our own procedural geometry, or assets under CC0 or
  CC BY only (not CC BY-NC or ND, not Sketchfab's "Free Standard" or "Editorial"). Every CC BY asset is credited, with
  author and link, in `THIRD_PARTY_NOTICES.md`; keep each asset's source URL, author and licence in a notice file next
  to it. Check every itch.io pack's own licence page (free does not mean CC).
- **Fidelity.** Assets must fit the game's look (realistic, Xbox 360-era detail; not cartoon-styled). Decimate heavy
  models; give anything repeated (trees, hats, bulbs) a light mesh and a far LOD.
- **Cost.** Keep the whole event under about 0.5 ms of GPU a frame at 1280x720; each piece logs its own GPU section.
- **Lights.** Emissive only (no new light sources) unless a piece is measured and stays in budget.
- Each piece gets a decision entry in `bf/third_party/native-x-renderer/docs/decisions.md` (the event: D316 to D318,
  D414, D416 to D425).

## Done (on ThatZaliaSGuy's `local/sdk-v12-fixes`, 8 Dec 2026)

| Piece | Decision, commit | How it works |
|---|---|---|
| The switch | D316, e6ff3ef3; D414 (9 Dec) | `ChristmasOn()`, set only by the event server (`SetChristmas`, comms kind 17); one log line each time it turns on or off. The first version's `native_x_renderer_christmas` (auto by date/on/off) is gone |
| Christmas trees in huts and houses | D316 | A procedural cone-stack fir with emissive baubles and a star, one per building that has a room (the night rooms, D222), up to 32; on the room's floor, sized to its ceiling (1.2 to 1.9 m). Wake Island 30, Guadalcanal 28; maps whose buildings have no rooms get none |
| Snowmen | D316, 7ed4a6f6 | Three procedural spheres, carrot nose, eyes; six per map, spread over the buildings (farthest-point picking), 8 m out from their room; feet on the terrain's height map in the vertex shader |
| Weather | D317, 7ed4a6f6 | While on: dusk held at 17.17 h, cloud cover 0.75, weather 0.3 (no storm), -3 C, snow cover 0.75, light snowfall (`ChristmasWorld`/`ChristmasWeather`, applied in `World()` and before `SetRainMap`/`SetSnow`); it wins over the host's settings |
| Tinsel on the power lines | D317 | Poles from the level's lamps (Wake: 346 lamps, 92 poles); each pole joined to its two nearest by a twisted gold or silver ribbon with slowly twinkling bulbs every 1.5 m (105 garlands on Wake) |
| Snow that blasts clear | D318 | Every blast `FogBlast` receives also calls `ChristmasBlast`: a disc drawn into the rain blocker map (D304) 1.6 m over the terrain, so no snow lies there; it shrinks back over 180 s. `NXR_XMAS_BLAST=x,z,r,s` fires a test blast |

Cost measured: decorations 0.009 to 0.014 ms a frame; the blocker map with a blast patch 0.19 to 0.21 ms (no baseline
taken without patches).

Known issues in what is done:
- Garlands join the nearest poles, not the actual wires, so one can span where no wire runs. Better: find the wires'
  draws and follow them.
- Blast patches have stepped edges (the blocker map's 0.5 m texels), and snowflakes over a patch stop 1.6 m up.
- Trees are lit as if outdoors (only ambient occlusion darkens them); slightly bright in dark houses.
- Snowmen and trees get no snow-cover shading; snowmen are not checked for clear ground on every map.
- Only Wake Island (and Guadalcanal for placement) was checked; the 3-minute refill was not watched, and only the
  test blast was tried, not a real fight.
- Nothing is drawn when the native sky is off (the snowmen need its terrain capture).
- There is no "Christmas" entry in a menu: the game has no list of named weather presets.
- (ThatZaliaSGuy, 9 Dec) WeatherSphere's `fog_ps.glsl` takes its standalone snow's clock from `rain.z` (`tsec = rain.z`),
  which only the rain system fills: switch it to the snow's own clock. Snow fell in every test of 9 Dec (Windows and
  the ROG Ally, weather-system servers), so the case where it would stall is not yet known.

## Phase 2: the ten pieces, done (branch xmas-look, 9 and 10 Dec 2026)

ThatZaliaSGuy's plan ("phase 2" of their brief); TekRantGaming, 9 Dec 2026: all ten pieces wanted for this Christmas.
All ten are built on the local branch `xmas-look` (worktree `Recomp\xmas-look\wt`), each with its decision entry and
commit; nothing is pushed, merged or released. Tested on Wake Island and Guadalcanal with a local server registered as
official with a test key and `{"christmas": true}`; the pictures are in `runs\evidence` of that worktree (local only).

| # | Piece | Decision, commit | How it works |
|---|---|---|---|
| 1 | Lights in the palms | D416, 19bd7bdf5 | The palms' draws found by their trunk and crown textures (content keys), drawn again with emissive bulbs wound round them, twinkling; Wake and Guadalcanal |
| 2 | A model loader | D417, c98723536 | glTF binary (.glb) meshes with PBR textures, read off the frame, drawn instanced after the opaque world; our own procedural models from `tools/xmas_models.py` (CC0). Presents under the trees |
| 3 | Sounds and music | D418, 9bda9cd2d | Four public-domain carols and sleigh bells made as the game runs, quiet under the battle; a "Ho, ho, ho!" with bells when the air raid comes. Nothing recorded or downloaded |
| 4 | Snowball explosions | D419, d096d0eff | The particles of the level's particle atlas drawn as snow (their pixel shader patched): white bursts and shaded snow clouds Off since 19 Dec (D667): explosions and muzzle flashes are the game's own |
| 5 | Candy-cane bazooka | D420, cc231be80 | Both sides' bazooka textures recoloured on the GPU as red and white bands. Since D667 the Type 5 rifle's and the M1 Garand's wood too, red and green with white; D670: the nails are skin; D671: the grenades, thrown and launched, red (US) and green (Japan) |
| 6 | Uniforms | D420, cc231be80; D424, 73d3b5fca | USMC in Santa's red; the Japanese as elves: green cloth, red leather, red and white striped stockings; skin and folds kept |
| 7 | Hats | D421, f5651596a; D424, 73d3b5fca | A Santa hat on every soldier's head or helmet, found from the head and kit draws' own vertices and bones; red for the USMC, green for the elves. **Off since 0.4.8.10-test2** (TekRantGaming's playtest, 10 Dec 2026): `native_x_renderer_christmas_hats=true` turns them on again (D427) |
| 8 | Gingerbread huts | D422, 7108a68a3 | The beach houses' walls, frames and roof recoloured only in draws at a building with rooms: gingerbread walls, white icing, gumdrops on the roof |
| 9 | Santa's sleigh run | D423, 6a3bcb76f | The air raid's bombers drawn as Santa's sleigh and nine reindeer (Rudolph's nose glowing), the bombs as presents |
| 10 | Scout's explosive | D420, cc231be80; D424 | The charge's texture recoloured as a present (red paper, white spots, gold ribbon). A recolour of the game's charge, not the Sketchfab gift-box model (not downloaded: the site needs a sign-in) |

Cost (D425; measured at the test window's 3200 x 1800, the PC's 250 % scaling of 1280 x 720, so less at 1280 x 720):
the four Christmas sections together 0.04 to 0.15 ms a frame on Wake and Guadalcanal. At one spot on Guadalcanal the
decorations' section shows 0.2 to 0.4 ms, which is its render pass waiting on the game's work before it, not their
drawing (D425).

Left open:
- Seen only in the log or on one map: falling presents (the raid's cameras lose the bombs; D423), the Japanese raid's
  sleigh, the thrown charge on the ground (too small in a shot), the sleigh run on Guadalcanal.
- Not done: the game's own air raid siren (EA's mixer), a spoken "Merry Christmas!" (a voice for TekRantGaming to
  record), the explosions' warm flash of light, other buildings than the beach houses as gingerbread, other weapons
  than the bazooka.
- The Sketchfab models were not used: their downloads need a signed-in account. Our procedural models stand in.
- Iwo Jima and Coral Sea are not tested.

After the event (not needed for it): footprints and vehicle tracks in the snow, and snowstorm/blizzard stages
(specs exist in ThatZaliaSGuy's own AtmosphereKit project, not in this repository).

## Playtest fixes (0.4.8.10-test2, D427)

TekRantGaming's playtest of 0.4.8.10-test1 on the EU test server (10 Dec 2026), each fixed and tested old against new:
the hats off by one switch (players and vehicles); the boss's "stay on your carrier" line once at the fight's start
and once for a player the sea sends back (docs/CHRISTMAS-BOSS.md); the tree, its shots and Santa's Air Raid's
targets drawn at every angle (each depth partition's camera, not the terrain's only); the picture no longer frozen in
the air raid's bombers (only a draw's own matrix makes it a bomber's part); only still things in the snow's cover;
Coral Sea's planes 32 a kind while the mode runs (docs/CHRISTMAS-CORAL.md). Details in NXR's decisions.md, D427.

## Photo textures (D601, 12 Dec 2026)

Everything the event builds itself (the boss's tree and minions, Santa's Air Raid's things, the decorations and the
models) is textured with sixteen CC0 photo texture sets from ambientCG, at about 4.6 MB on disk: see
docs/CHRISTMAS-BOSS.md "Textures" and NativeXRenderer's decisions.md, D601.

## Polish pass (13 Dec 2026, branch xmas-polish)

TekRantGaming: "this update is just for fun ... a nice balancing pass ... look for bugs, fix bugs ... anything in game
that we have added that isn't properly textured ... all sound effects, please go online and find appropriate sound
effects". Done:

- **Sounds**: every made-up sound of the three modes, and the event's bell shakes and "Ho, ho, ho!", are recordings
  (43 MP3s, 1.4 MB, all CC0: `bf/data/christmas/sounds/NOTICE.md`, credited in THIRD_PARTY_NOTICES.md). The carols
  stay. Each mode's doc lists its sounds.
- **Textures**: the coal gets a photo layer (ambientCG Rock031, CC0), the antlers and horns the wood layer; the carried
  present's straps no longer slide. What still keeps its own look: water, clouds, foam, glass, skin, feathers, holly.
- **Balance** (for fun on mixed servers, from a few players to full with bots), each with before and after runs in
  its mode's doc:
  - The boss: bots count a quarter of a human in the tree's health, the attacks' density and a present's hits (they
    counted whole in the last two: a carrier sank on a server of bots); a server of bots now saves Christmas in about
    3.5 minutes with 16 or 61 bots.
  - Santa's Air Raid: a bot is an eighth of a player in Santa's health (3550 for 1 player and 61 bots, never brought
    down; now 881, his sack spills every run).
  - Present Run: a tree nobody holds takes either team's presents (first delivery 90 to 150 s instead of 200, the
    longest carry 158 s instead of 746, a team with no flag can still score); half the bots run for presents.
- **Bugs found and fixed**:

| Bug | Mode | Fix |
|---|---|---|
| A mode switched off mid-round: the host stopped relaying its state at once (the tree unseen, the deck lock on; Santa's Air Raid sent every bot off the server) | all | state relayed while fresh, look and music kept to the round's end; run t1: the raid played on to 40 - 26, the next Coral round without it |
| events.json deleted: only the look went off | all | the three modes switch off too |
| The ending music cut short (the win track after 8 s, the lose track half way) | boss | plays to its end; runs m1, m2 |
| A bomb could land on another depot after a wrecked one was taken out of the list | Coral | the bomb keeps its depot's site |
| Messages of 2 to 5 KB on a busy Iwo Jima or Coral Sea, past one datagram | Present Run, Coral | kept under 1380 bytes, names cut on a UTF-8 edge |
| The ticket hold raised the loser's counter back to 1 after the boss had ended the round | boss | lets go at the end |
| A throw volley over the 28 projectiles a message carries | boss | capped |
| Players kept the last ending and hidden ticket bars for up to 8 s after a mode's round | all | one "off" state at the round change |
| The send-back to the carrier cost -10 and counted a death and a suicide | boss | `server_stats::ModeKill` |
| Bots walked down the ramps for the locked boats into the well dock and were sent back, a suicide line in every kill feed each time (499 in 12 minutes); those waiting for a boat never fired | boss | no boats in the fight; run b4: 0 |
| The carried present's straps slid over the carrier's back | Present Run | framed on the carrier |
| Presents floated in the air: sites measured on the height map only (blind to the level's objects, smoothed between samples), a dropped one at its carrier's height, the tree piles' upper rings over the gaps of the first, and on a slope a box's low side hung | Present Run | every present on the level's real ground by the game's ray test (terrain, bunkers, rocks, decks), at the lowest under its corners; the piles on the server's ground round each tree; runs gb1 (before) and ga1 (after): every site and tree from two low sides |

- **Checked and working** (local dedicated server, throwaway test key, `events.json` as in each doc, 16 to 62 bots):
  every mode's round change and next round; draws (the boss's "Christmas saved", Present Run's 10 - 10, Coral's
  18 - 18 in run cb3); the event off (run e0, `{"christmas": false}` on Iwo Jima with 16 bots: all three modes
  "off", the game's ticket bars, no snow, decorations or mode HUD: plain Iwo Jima); the mode switched off mid-round (t1); the server stopped mid-fight (m2: the host stops relaying within 3 s
  and ends the music, players' games drop the look 5 s on, then the lost connection); the boss music's fight, rage,
  win and lose cues reaching the player (m1, m2, b6).
- **Known limits left**:
  - A mode switched on in a round's first 40 s starts in that round, not the next: on purpose, as a server's first
    round needs it (the host writes the mode files a moment after the level loads).
  - The boss's send-back of a soldier who leaves the deck still shows in the kill feed as a suicide (it costs nothing
    since the polish pass); with the bots off the boats only players who walk off see it.
  - The new HUD lines are machine translated, as the modes' other lines: a native speaker's look is still due.
- **For TekRantGaming to decide** (the polish pass ran unattended; nothing below was changed without his word):
  1. The boss's normal match before the fight: decided 14 Dec 2026, 15 minutes (900 s, `kMatchLimit`; D610).
  2. Present Run's `neutral_trees` default (on since the polish pass: a tree nobody holds takes either team's
     presents). Off brings back held trees only (the first delivery about 200 s in, a team with no flag cannot score).
  3. Present Run's home trees: on the carrier decks (now reachable, since the ground fix) or a beach spot per team.
  4. A server of bots alone saves Christmas in about 3.5 minutes with its carriers above 75 %: easy, on purpose for a
     fun event, or harder (a bot counts a quarter of a player now; a third gives the tree 27 % more health at 61 bots, by estimate about a
     minute longer; not run).
  5. The HUD lines in five languages are machine translated: a native speaker's look before the release.

## ThatZaliaSGuy's weather update in the event (14 Dec 2026, pull requests 159 and 161)

ThatZaliaSGuy's Krampus pull requests, merged into local 0.4.8.10 on 14 Dec 2026, change how the event's snow looks
(docs/WEATHER-AND-SKY.md has the whole update):

- **Snow on the ground and on tops, white grass and ferns while it snows** (D428, D447, D448, D526, D527): the grass
  and the game's own undergrowth turn grey-white as the snow builds up where you are, and back to green as it goes.
  The white blades reach however far off (`native_x_renderer_snow_grass_blades`, on), and the foliage's edges no
  longer keep the game's lime green (`native_x_renderer_surface_mask_near`, on).
- **Falling snow lit and counted from measured data**, snow trails and lens frost; most of it behind switches.
- **The renderer's grass prototype is gone** (D430/D431 in ThatZaliaSGuy's numbers): the game's own grass, ferns and
  bushes are drawn as on the Xbox 360, and the presets no longer set a grass distance. The event's decorations are
  drawn in the opaque effects as before, no longer "after the grass".
- **The weather's sounds** are WeatherSphere's measured CC0 set; the old MP3s in `bf/data/sounds/weather` are gone.
  The event's own sounds in `bf/data/christmas/sounds` were cut from those MP3s by `tools/xmas_sounds.py` and are
  unchanged; running that tool again needs the MP3s from git history (before 14 Dec 2026).

Decision numbers: ThatZaliaSGuy's notes use D428 to D530. The event's own notes that had the same numbers were
renumbered in 0.4.8.10: the photo textures D428 -> **D601**, Wake Island Frozen's ice D429 -> **D602**, the polish
pass's textures D430 -> **D603**, the sky flash with plane guns D435 -> **D608** and the 0.4.8.10-test4 fixes from branch `black-models`, merged on TekRantGaming's word on 14 Dec 2026, D431 to
D434 there -> **D604** (Christmas recolours made again when their texture loads again), **D605** (the tree boss
stays on the sea when looked at from a carrier), **D606** (a resolve whose memory became another allocation is not
kept) and **D607** (the black soldiers' cause: standing resolves dropped once their memory is another allocation;
`NXR_SWEEP_ALLOCATIONS_OFF=1` turns it off).

## Lights, white grass and the event's own storm (14 Dec 2026, pull request 164)

ThatZaliaSGuy's pull request 164 (21 commits, D533 to D548), merged into local 0.4.8.10 on 14 Dec 2026 with his night
lamps commit it builds on (D528 to D530: broken lampposts dark, lights glowing in fog, explosion smoke steady).
Security checked first: nothing harmful (`F:\1943 Reborn\Recomp\review\krampus1214\scan-pr164.md`).

- **The bulbs light the world (D539):** the tinsel's and the palms' bulbs are coloured lights in the night pass while
  the event is on, at any hour, twinkling with their glass; the falling snow shows them in the air.
  `native_x_renderer_xmas_lights` (1.0; 0 off). Measured 0.055 ms a frame for 25 palms.
- **Since 19 Dec (D668, D669)** the lying snow is held by the world, so decks and roads no longer change as the view turns;
  the grass is speckled as the palms are, not white, and the snow's sparkle is gone. The white grass below shows only with
  `native_x_renderer_snow_grass_speckle` off.
- **White snow grass (D533, D534, D542):** the grass's and the undergrowth's colour maps taken toward the snow's white
  as it builds, and lifted to the lying snow's brightness.
- **No yellow glow under thin snow (D535, D536, D543):** the haze taken to grey; the terrain's grass layers keep their
  own texture.
- **Snow on the broadleaf trees' leaves (D537).**
- **The falling snow (D538, D540, D541, D546):** one look against sky and ground, dense and solid flakes, reaching the
  ground under a raised eye, each flake's core at the measured brightness.
- **The event's weather is a dynamic storm (D545, D547):** the official host (`server/gmhost.py`) wanders the blizzard
  between Light (75 %) and Medium (25 %) on a timer while the event is on; when it ends, the world goes back. Switches
  `--no-christmas-storm`, `--christmas-storm-max` (medium), `--christmas-storm-medium` (0.25), `--storm-wander`. The
  blizzard's Light, Medium and Heavy are lighter now everywhere (re-derived on the line from Soft to Full).
- **The wind fog's colour by what the wind carries (D548);** the wind fog itself stays off (D503).
- Merge fixes (074cd0c82): the storm does not run on Classic servers (their games refuse it), and a Reborn
  Operations server's Night Ops or Daybreak round keeps its own world after a plain round.

Open: an admin's weather change is overwritten by the storm while the event is on; the storm is on by default on every
non-Classic event server and sets the distance fog to 62 to 75 %; the private-match host (`gm_host.cpp`) is untested
with it; the thunderstorm's and sandstorm's middle rows are still on the old base.

## An admin's time and weather during the event (D609, 14 Dec 2026)

While the event is on, every player's game holds its own dusk (17:10) and overcast, and the host's event storm
(D545) sets the weather. Once a server admin changes the world with F9 (not on Night Ops or Daybreak), the host stops
the event's storm and tells every player's game (flag 8, "held"), which then draws the host's hour, clouds, weather
and fog; the cold and the lying snow stay the event's. It lasts until the event ends or the host restarts. Checked
with `tools/test_christmas_admin.py` and a local run (an admin's noon drawn on Wake Island Frozen).

## Assets chosen (Sketchfab, all checked 8 Dec 2026)

| For | Model | Author | Licence | Size | Notes |
|---|---|---|---|---|---|
| Hats | [Christmas Hat With Bones](https://sketchfab.com/3d-models/christmas-hat-with-bones-eb9c5ddd1c324d3889188a07fd75c1c9) | BloodTea | CC BY (credit asked) | 4.5k tris | Has bones for a floppy tip; red and green |
| Sleigh | [Santa Claus's Sleigh](https://sketchfab.com/3d-models/santa-clauss-sleigh-00dfee50afad4153880d3a04d9a040aa) | unleasharun | CC BY | 36.7k tris | Substance Painter PBR; usable nearly as is, plus a far LOD; reindeer not included |
| Trees | [Christmas Tree 2](https://sketchfab.com/3d-models/christmas-tree-2-7529dc05f04847b798f2ee89bc4dd5ca) | rhcreations | CC BY | 75.7k tris | Decimate to 3k to 5k tris (up to 32 a map); made for Cycles, bake its materials to plain textures; replaces D316's procedural tree |
| Light bulbs | [Christmas Lights](https://sketchfab.com/3d-models/christmas-lights-6413f8ee17ed46199feca4ca4efe761b) | tronk | CC BY | 72.7k verts | Take one bulb, decimate to a few hundred verts, instance it along the strings |
| Scout's explosive | [Explosive Christmas Gift](https://sketchfab.com/3d-models/explosive-christmas-gift-7f10bfc8ddd04284a20eff2ecbda5966) | NaN_4aki | CC BY | 7.3k tris | **Check first:** its page calls it a Christmas skin for another game's satchel charge; if the mesh is that game's, build our own gift-box charge instead |

Rejected: [Xmas Tree - Cartoonish & Stylized](https://sketchfab.com/3d-models/xmas-tree-cartoonish-stylized-9ae4764ab7924aa785f7682d1329bac8)
(Sketchfab "Free Standard" licence, not CC: its files cannot go in a public repo; 421k vertices; cartoon style).

Other sources ThatZaliaSGuy listed as acceptable: CC0 or CC BY packs on
[itch.io](https://itch.io/game-assets/free/tag-3d/tag-christmas) (check each pack's licence), Sketchfab models
filtered to Downloadable with CC0 or CC BY, CC0 texture libraries (uniforms, gingerbread), CC0 sounds and music.
Sketchfab downloads may need a login. TekRantGaming approved downloading the five models in the table above (9 Dec 2026), credited as the rules say; any
other download needs his go-ahead first. None was downloaded (see phase 2); the Scout's charge is a recolour (D420), so
the gift box's check is not needed.

## Where the code is

- `bf/third_party/native-x-renderer/src/christmas.cpp`, `christmas.h`: the switch, placement, meshes, weather
  override, blasts.
- `renderer.cpp`: the decorations' draw in the opaque effects, its GPU section ("Christmas
  decorations"), and the calls into `ChristmasWorld`/`ChristmasWeather`/`ChristmasBlast`.
- Phase 2 (D416 to D425): `christmas_look.cpp` (the game's textures known by content key), `christmas_recolour.cpp`,
  `christmas_models.cpp` and `glb.cpp`, `christmas_hats.cpp`, `christmas_sleigh.cpp`, the draw hooks in `draw.cpp`;
  `bf/src/christmas_audio.cpp` (sounds); `tools/xmas_models.py` and `bf/data/christmas/*.glb` (our models).
- Decisions D316 to D318, D414 and D416 to D425 in `bf/third_party/native-x-renderer/docs/decisions.md`.

## The modes' HUD in the game's own UI (13 Dec 2026)

TekRantGaming asked for the event's UI to fit into the game's own wherever possible (the game's real wrench on Wake
Island for one). `bf/src/xmas_hud.h` / `.cpp`, shared by the three modes' HUDs, draws in the game's manner: its fonts
(Eurostile Bold Condensed, Artbrush) and its lettering (dark letters with a thin light edge, light ones with a dark
edge), its ticket bars (frames, blue and red fills, small flags), the repair tool's wrench, the conquest flags, the
objective diamond, the tagged vehicle corners, the player's arrow, the name tag bar and the menus' black brush plate.
The pieces are read from the player's own game files at run time and never shipped: shader_prep.cpp `CutHudPieces`
cuts them into `user\cache\extracted\menu` with the rest of the menu art (art version 4); until they are there, or
with `BF_DEV_NO_GAME_ART=1`, each draws a stand in of ours in the same place. Text with a letter the game's font lacks
(Japanese; Artbrush has no Ë) is drawn whole in ours (launcher_kit.cpp `GameText`). Santa's Air Raid and Present Run
show their points in the game's own ticket bars in their place (the game's bars emptied while the mode runs) and
their clock where every timed match's clock is; the boss fight keeps the place it took on 10 Dec. Each mode's doc has
its HUD's details (before and after pictures: `Recomp\xmas-ui\evidence`, outside git).

## Testing

Run a local dedicated server registered as official with a test key (never `official.key`), its `events.json` set to
`{"christmas": true}`, on Wake Island (map 0) and the other maps; check each piece with the switch on and off (off
must show no change), the GPU sections in the log, and no device losses. A test blast: `NXR_XMAS_BLAST=x,z,r,s`.
`server/test_comms.py` covers the server side (`test_events_christmas_switch`).

## Turning it on (event servers)

On the server's machine, next to its broadcast file (or wherever `gmhost.py --events-file` points):

```json
{"christmas": true}
```

Within 2 s the host logs "comms: the Christmas event is on" and every player in the match gets it; `false`, an
unreadable file or no file is off, and players' games turn it off within 10 s of the last word from the server. A
byte order mark (Notepad, Windows PowerShell) is fine. Community and Classic servers can write the file too, but the
game ignores the event from any server that is not an official Reborn one. On a Classic official server the
decorations show but the game's own sky stays: the snowy dusk and the snow on the ground need the weather system
(Night Ops, Daybreak, Reborn Operations or a server with `--weather-system`).

### Its own card in the server list (15 Dec 2026)

TekRantGaming asked for the event to have its own category: "I want our Christmas event to live solely in there. And
any community servers that are running the event to also show there." The server type page (Quick Play and the
Server Browser, `game_menu_modes.inc`) has a third card, CHRISTMAS EVENT, after Classic and Reborn Operations:

- **How a server lands there.** From what the server runs, never from its name. `gmhost.py christmas_listed()` reads
  the same switch as above (the events file, `Comms.events_flags`) and says `"christmas": true/false` in its
  registration and in every status (every 5 s), so turning the file on or off moves the server within a few seconds.
  `plasma.py` lists it as `"christmas": true` for an **official** server only while `COMMUNITY_EVENTS` is off (it is
  now: community servers cannot run the event yet). A later update that lets them only needs `COMMUNITY_EVENTS = True`
  on the backend (`BF_COMMUNITY_EVENTS=1` for tests); the game needs no change. The listing still says
  `"event": "reborn_ops"`, so a game from before 15 Dec lists the event server under Reborn Operations as before.
- **The game.** `ServerInfo::christmas` (server_list.h). `kEventChristmas` passes only those servers; Classic and
  Reborn Operations (the cards, the browser's TYPE chip, Quick Play) leave them out. Quick Play from the card joins
  only an event server. `fill_first` treats event servers as a kind of their own.
- **When it shows.** Through the Christmas update (`kit::Christmas()`, `kChristmasMenus`; dev builds
  `BF_DEV_MENU_SEASON=off` hide it) and whenever a listed server runs the event. With no event server listed its foot
  says NOT RUNNING RIGHT NOW, Quick Play says the event is not running, and the browser opened from it says so. Setting
  `kChristmasMenus` false after the event takes the card away (unless a server still runs the event).
- **Its picture** is our own drawing (`kit::ChristmasCardArt`, launcher_season.cpp): a frozen lagoon at night, lit
  palms, a decorated tree and presents. No picture file.
- Test: `python -I tools/test_christmas_listing.py` (a backend, an official event server, an official one without it
  and a community one claiming it; the switch off and on again).

## Hand-off from ThatZaliaSGuy (9 Dec 2026)

ThatZaliaSGuy's hand-off note was meant to ship with pull request 153; its plan, assets, rules and known issues are
merged into the sections above. What it adds:

- **Where their work stood.** The event was built on their own SDK 12 line (`local/sdk-v12-fixes`: e6ff3ef3, 7ed4a6f6,
  eec3aa29 the placement fix, the spec 2397b14f) and sent as pull request 153 (fork branch `weather-christmas`,
  57adb1fd: weather, WeatherSphere and Christmas) and pull request 154 (fork branch `mnk-squads-wake`, 6a43e310,
  stacked on 153: mouse and keyboard, squads, Wake Island). WeatherSphere is public at
  github.com/ThatZaliaSGuy/WeatherSphere (main 023dc55); both pull requests pin be2bc69.
- **Their first job: a match with each pull request.** Neither had been played when they handed over. Done here on
  9 Dec 2026 on the 0.4.8.10 line: Christmas on and off from the event server on Wake Island (Classic and Night Ops
  servers), mouse and keyboard, squads, on Windows and on the ROG Ally (Linux); other maps not yet.
  Results in the 0.4.8.10 test log (local, `runs\r0410\PR-TESTS.md`).
- **WeatherSphere's fluid move (unfinished on their side).** 023dc55 moves the ground fog's fluid solver from the
  renderer (`native-x-renderer/src/fluid.cpp`, `fluid.h`) into WeatherSphere. To finish it: move the submodule to it,
  `git rm` the renderer's `fluid.cpp`/`fluid.h`, update `LICENSE-WeatherSphere.md`, run WeatherSphere's proofs; then
  step 9 of their layout plan. Here, 0.4.8.10 pins aa5277a (be2bc69 plus our snow fix D415, not yet on their GitHub)
  and still has the renderer's `fluid.cpp`. Moving to 023dc55 is new contributor code: scan it as a pull request.
- **Their own tree only (nothing to do here):** their SDK 12 mouse-and-keyboard commit 0f9d5d58 does not build alone
  (pull request 154 carries it corrected), and their `.gitmodules` points WeatherSphere at a local path (ours, from the
  pull request, uses the GitHub address).

## TekRantGaming's decisions (9 Dec 2026)

1. All ten "Left to do" pieces are wanted for this Christmas: lights and sounds, snowball explosions and the candy-cane
   bazooka, Santa and elf soldiers with hats, and the sleigh run, gingerbread huts and gift-box charge.
2. The five Sketchfab models in "Assets chosen" may be downloaded when a piece needs them, credited in
   `THIRD_PARTY_NOTICES.md`.
3. ThatZaliaSGuy's rules (the 0.5 ms budget, emissive lights only, a realistic look, CC0 or CC BY art only) are
   project rules.
4. WeatherSphere stays on the tested aa5277a for the event; the move to their 023dc55 (the fluid move) comes after it.

Still open: whether the tree model replaces the procedural tree in the huts, and the after-event work (footprints and
vehicle tracks, snowstorm and blizzard stages).
