# Christmas event for the 1943 maps: spec and status

The event's look, plan and rules were written by ThatZaliaSGuy (8 Dec 2026, with their hand-off of 9 Dec 2026, merged
in below). They were ThatZaliaSGuy's proposals; TekRantGaming's rulings on them (9 Dec 2026) are listed under
"TekRantGaming's decisions" at the end, and anything not ruled on there is still open. This document is the spec for finishing
it: what is done, what is left, how each piece should work, and the rules every piece follows.

## The idea

Every 1943 map, over the holidays: a snowy, overcast dusk with light snowfall; snow that blasts clear; Christmas
trees in the huts and houses; snowmen; tinsel and lights on the lamp posts' power lines and lights in the palms. Then
the fun part: Santa-suited USMC and elf-themed Japanese, candy-cane bazookas, gingerbread huts, explosions as giant
snowball bursts, and Santa's sleigh in place of the bomber run, dropping presents with a "Ho, ho, ho!".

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
| 4 | Snowball explosions | D419, d096d0eff | The particles of the level's particle atlas drawn as snow (their pixel shader patched): white bursts and shaded snow clouds |
| 5 | Candy-cane bazooka | D420, cc231be80 | Both sides' bazooka textures recoloured on the GPU as red and white bands |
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
- `renderer.cpp`: the decorations' draw after the grass in the opaque effects, its GPU section ("Christmas
  decorations"), and the calls into `ChristmasWorld`/`ChristmasWeather`/`ChristmasBlast`.
- Phase 2 (D416 to D425): `christmas_look.cpp` (the game's textures known by content key), `christmas_recolour.cpp`,
  `christmas_models.cpp` and `glb.cpp`, `christmas_hats.cpp`, `christmas_sleigh.cpp`, the draw hooks in `draw.cpp`;
  `bf/src/christmas_audio.cpp` (sounds); `tools/xmas_models.py` and `bf/data/christmas/*.glb` (our models).
- Decisions D316 to D318, D414 and D416 to D425 in `bf/third_party/native-x-renderer/docs/decisions.md`.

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
