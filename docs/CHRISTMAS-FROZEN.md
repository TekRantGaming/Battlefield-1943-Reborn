# Wake Island Frozen: Christmas Conquest on a frozen lagoon

TekRantGaming, 13 Dec 2026: "the map features a lagoon in the center i want us to freeze the water make it walkable for
players it should use ice textures you find online and friction and slipperiness should be applied to this area of the
map". The marked picture (kept outside git) outlines the area in red; a jagged line on the east side closes the
lagoon's mouth to the open sea.

Wake Island Frozen is normal Wake Island Conquest (flags, tickets, vehicles, the Christmas look) with the lagoon frozen:
soldiers walk, run, go prone and fight on the ice, slide on it, and drive onto it; boats meet it as a shore. It is a
second Wake Island level next to the boss fight's, switched on only by the event server.

## The area

- `tools/xmas_frozen/area.py` places TekRantGaming's picture on Wake Island's heightfield (2048 x 2048 samples, one a
  metre) and writes `bf/src/xmas_frozen_area.inc`: the samples that are ice, as runs. 505 runs, 91,714 samples
  (about 91,800 m2), the ground under them 205.9 to 215.4 m (the sea at 215.0 m). A second table lists the open
  water just outside the ice (1,071 samples, about 360 m of edge, mostly the east line) for the renderer.
- The east line is the picture's red line made ragged with noise, so it reads as broken ice, not a ruler's edge.
- The table is built once from the picture and the game files and committed; the game never reads the picture.

## How it works

### The level (every PC builds the same one)

- A built-in level variant (`level_variants.cpp`, `coral_conquest.cpp`'s list): folder `wake_island_frozen`, level
  `Levels/Wake_island_frozen`, built at every game's start from the player's own game files into
  `<user>\cache\levels\wake_island_frozen\` (a stamp: rebuilt only when the game files, the version or the recipe
  change). Server and players build it from the same table and the same files, so they have the same ground.
- `reduced-level-00.fbrb`: Wake Island's level under its own name (`custom_maps.cpp` `BuildRenamedLevel`), its
  title still "Wake Island" (the bots' data, the map's pictures and the loading screen stay Wake Island's).
- `terrain-00.fbrb`: Wake Island's terrain with every ice sample raised to the ice's top, 215.4 m (40 cm over the
  sea, so the water never shows through it far off), and the coarse heights after them (`terrain_shape.h`). The
  game's own physics then has ground there: no swimming, soldiers and vehicles stand on it, boats beach on it.
- The ground's material map (0.5 m cells): the ice's cells become one material, `Rock` (Wake Island's few other
  Rock cells, about 300, become `Stone`). Footsteps and hits on the ice are hard ground's, not water's.
- The player's game reads the level's water height, night lamps and the Christmas tinsel's poles from
  Wake Island's own files (`shader_prep.cpp` `NoteGameFile`, which also knows the variant's `BFLEVELS:` device).
- The level's `materials_xenon.dbx`: Rock's physics properties against anything get friction modifiers of 0.4
  (1.0 elsewhere) for the vehicles' slide.

### The switch

- Only the event server's `events.json`: `{"christmas": true, "frozen": true}`. `server/xmas_frozen.py` (official
  packages only) writes `frozen_mode.txt` ("frozen 1") in the dedicated server's user folder; the game reads it
  every 2 s (`xmas_frozen.cpp`). The key also turns the Christmas look on.
- From the next Wake Island round the rotation loads `Levels/Wake_island_frozen` in place of `Levels/Wake_island_s`
  (`server_rotation.cpp`). Off ("frozen 0" or no key): Wake Island exactly as it always is, from its next round.
- Never by a date and never by a player's setting. Players' games are sent nothing: they know the level from the
  level they load (`LastLevelFolder()`).
- With the boss fight on too (`"boss": true` in the same `events.json`; its `event_mode.txt`, which this switch also
  reads): since D610 (TekRantGaming, 14 Dec 2026: "I want those to become one") every Wake Island round is Wake
  Island Frozen with the boss fight on it (`LevelFor`, `xmas_frozen.cpp`; `xmas_boss.cpp`). The tree stands in the sea
  south of the island, clear of the ice. Before D610 they took turns, frozen rounds without the boss (run f31).
- The EU test server since test7: `{"christmas": true, "frozen": true, "boss": true}`: every Wake Island round frozen
  with the boss.

### The soldiers' slip

- The game moves a soldier's velocity toward the one it wants each tick by a share (`sub_8291A390`: on the ground
  0.1 a tick to speed up, 0.8 to stop, at the game's 30 Hz). On the ice the share is smaller
  (`xmas_frozen_shared.h` `IceShare`): shares under 0.3 (speeding up) halved, every share at most 0.045. Walking on
  the ice the share falls from 0.8 to 0.045 a tick (0.553 to 0.023 at the 60 Hz the game runs): the velocity follows
  the stick with a time constant of about 0.7 s, so a running soldier glides about 3 m to a stop and swings wide
  when turning, where on land the stop is immediate.
- Only in the ground states (`kGroundStates`), only on the ice (the soldier's place from the deep water test,
  `sub_8252FB10`, looked up in the ice table), the same code on the server and in every player's game, bots too.

### The vehicles' slide

- The friction modifiers above (Rock against anything at 0.4). At 0.2 (run f11) a jeep held at full steering for
  2.5 s on the ice kept its line: it could not be steered away from the ice's edge. At 0.4 a jeep (f16) and a tank
  (f30) steer, slide and stop on it: the Sherman's coast to a stop takes about 2.5 times as long as on land, and in
  a turn it swings past the heading it steers for. [Results below.]

### The bots

- The level's title stays Wake Island, so the bots load Wake Island's learned routes, grid and navigation mesh. On a
  frozen round (`bots.cpp` `FreezeLagoon`) the grid's cells on the ice become ground at the ice's top (the ones it
  lacks are added) and the mesh's water polygons there become ground (`bot_nav.cpp` `WaterToGround`): the bots
  walk across the ice as across land.
- Nothing learned on a frozen round is saved or shared (`g_learn_frozen`): Wake Island's own files must keep the
  lagoon as water for its normal rounds.

### The look (NativeXRenderer D602, `christmas_ice.cpp`)

- The game gives the renderer the ice's place when the level loads (`SetFrozenIce`): a field of the signed distance
  to the ice's edge and how near the open sea is.
- The top: flat tiles 4 cm over the raised ground, cut to the field's edge with a little noise, drawn into the
  scene's colour and depth at the AO's moment in every depth partition (as the Christmas decorations).
- Its textures: ambientCG's CC0 sets Ice004 (the plates, cracks and scratches, 3 m a repeat), Ice001 (larger
  plates, 9 m, and the deeper layer) and Snow009A, packed by `tools/xmas_frozen/textures.py` into
  `bf/data/christmas/ice` (three 1024 x 1024 JPGs a layer, 2.4 MB).
- Depth: a darker, clearer layer seen 40 cm under the surface along the view (parallax), white where the surface is
  frosted and blue-green where it is clear, more frosted toward the shores.
- Snow on it (Snow009A): streaks the wind has laid across the ice and a rim along the shores; none along the open
  sea.
- Light: the sky's sun and ambient as the decorations have them, half greyed and a touch cooler (the warm under-cloud
  light alone made the far ice look like sand); the sky's reflection by Fresnel in the sky light's brightness, cool
  grey, and the sun's glint on the smooth parts (rougher with distance, so far cracks do not sparkle); the sun's light off where the game's shadow map has something over the ice (soldiers',
  vehicles' and buildings' shadows fall on it).
- The east edge: a slab's side from the top to 80 cm under it wherever the open sea is beside the ice.
- Snow: the weather's lying snow (the fog pass) lies in a ragged band 1 to 13 m wide along the shores (the drifts,
  blending the ice into the beach); a cover in the snow's blocker map keeps it off the rest of the ice.

## Older games

A game without Wake Island Frozen cannot load `Levels/Wake_island_frozen` (an unknown level: the game stops at the
level's load). The official servers' version gate keeps older games off the event server; a community server never
runs the mode (`xmas_frozen.py` ships only in the official packages, and the game's switch reads only the server's own
file). With the mode off, Wake Island is the same level as before for every version.

## Packages

The ice's pictures are `bf/data/christmas/ice` (nine JPGs and `LICENSE.txt`, 2.5 MB). Every build copies `bf/data` next
to the program (target `bf1943_data`, every platform). The Windows packages copy `data\christmas\ice`
(`tools/make_packages.ps1`), and the Linux AppImage copies the build's whole `data` folder (`tools/linux/build_appimage.sh`).
Checked 13 Dec on Linux (WSL) by running those two copy steps on this branch's tree, not a full Linux build:
`usr/bin/data/christmas/ice` holds all ten files. The renderer looks next to the program (`/proc/self/exe`), as the
Christmas models do. The servers need none of them (they draw nothing).

## Tuning

| What | Where | Now |
|---|---|---|
| Ice top | `xmas_frozen_shared.h` `kIceTop` (and `area.py` `ICE_TOP`) | 215.4 m (sea 215.0) |
| Soldiers: speeding up | `kIceSpeedUp`, `kIceSpeedUpBelow` | shares under 0.3 times 0.5 |
| Soldiers: most grip | `kIceMost` | 0.045 a tick (stopping 0.8 on land) |
| Vehicles | `kIceFriction` | 0.4 of the normal friction |
| Drift band | `christmas_ice.cpp` `kCoverPS` | 1 to 13 m along the shores |

A change to the ice top or the friction rebuilds the level on every PC (the stamp).

## Results

Local dedicated server on Wake Island (registered as official with a throwaway test key), `events.json`
`{"christmas": true, "frozen": true}`, NativeXRenderer, 3200 x 1800 window, 13 Dec 2026. Pictures outside git in
`Recomp\xmas-frozen\evidence`.

| Run | What | Result |
|---|---|---|
| f1 | a soldier walks from the east shore across the lagoon (16 bots) | walks on the ice the whole way at the ice's top, no swimming; the server and the game built the same level (91,714 samples, Rock friction 0.20); on the ice the move gain is 0.023 a tick (0.553 on land) |
| f6 | 62 bots, the player standing mid-lagoon | 16 different bots crossed the ice on foot in 4 minutes, all at 215.41 to 215.66 m (on the ice, none in the water), one bot vehicle on it; the bots' grid got 23,077 ice cells |
| f5, f7, f11 | a jeep from the west beach, friction 0.2 | drives onto the ice and across it at 18 m/s; full steering for 2.5 s barely changed its line, and it slid over the ice's outer edge into the open sea (it sinks there as off a beach) |
| f16 | the same jeep and inputs, friction 0.4 | coasting 16.5 to 11.1 m/s in 3 s, turned under the same steering, stayed on the ice and braked to a stop on it (12 m/s to 0 in about 3 s) |
| f14 | plain Wake Island in the rotation (`bf_map_rotation`), `"frozen": true`, the round ended after 70 s | the next round loaded `Levels/Wake_island_frozen` on the server and in the player's game; the renderer got the ice |
| f15 | the same with `"frozen": false` | the next round stayed `Levels/Wake_island_s` |
| f10 | the mode off (`"frozen": false`), the same spot | normal Wake Island: the lagoon is water (the player swims), the renderer draws no ice |
| f18 | a camera tour after the level-data fix (east edge from both shore ends, low, 70 m up) | the frozen level has its water height, grass map and 105 tinsel garlands like Wake Island; the jagged east edge and its slab side show from the shore and the air |
| f19 | the four menu presets (Low, Medium, High, Ultra; each one's settings as the menu sets them), the same three camera spots | the ice is drawn on every preset, the same on Low (GTAO and SSGI off) as on Ultra; the shadow map was there 600 of 600 frames; the ice's section at most 0.13 to 0.14 ms a 60-frame window on each |
| f30 | the Sherman by North Village (the flag taken first: the tank comes with it), driven north onto the ice by `BF_VEHICLE_DRIVE_TO` (dev builds only), a coast on land on the way; on the ice a coast, a full-lock turn at speed, a coast and the brake (no bots, frame bursts) | on land a coast from 7.8 m/s stopped in about 1.1 s (about 7 m/s2); on the ice from 6.5 m/s in 2.5 s and, after the turn, from 7.7 m/s in 2.9 s (about 2.6 m/s2); steering for a new heading it swung past it and was steered back; the brake held it still; on the ice the whole time at the ice's top (camera 217.5 m) |
| f31 | frozen and the boss both on, Wake Island alone in the rotation, a round every 70 s | Wake Island with the boss, Wake Island Frozen (no boss), Wake Island with the boss, Wake Island Frozen |
| GPU | the ice's own section ("Wake Island Frozen's ice") | median 0.18 ms (62 bots) to 0.22 ms, worst 0.32 ms of a 60-frame window (budget 0.5 ms) |

## Known limits

- The tank test (f30) ran with no bots: the Sherman by the lagoon's south shore comes with the North Village flag
  (it appears once a team holds that flag), and with bots on the server one of them took it first in every try.
- The soldiers' slip is the same for every speed and stance (`IceShare`); it was measured from the move gains, not
  felt with a controller.

- The ice is drawn at the ambient occlusion's moment, which every preset has (GTAO and SSGI are started whatever the
  menu says; Low and Potato only skip their passes): run f19 shows it on Low, Medium, High and Ultra. Only a GPU where
  GTAO and SSGI cannot start at all (their compute shaders refused) would show the raised lagoon bed instead; the
  Christmas decorations and the grass have the same limit there.
- Over the ice the falling snowflakes are hidden below about 2 m (the cover that keeps the lying snow off the ice is
  also the falling snow's roof).
- Bots on a frozen round learn nothing that is kept.

## Decisions waiting for TekRantGaming

Nothing below blocks the event; each has a default in place.

1. How slippery: soldiers glide about 3 m to a stop (`kIceMost` 0.045); vehicles keep 0.4 of their grip
   (`kIceFriction`). Both in `xmas_frozen_shared.h`; a change rebuilds the level on every PC.
2. Where the mode goes in the map loop: every Wake Island round is frozen while the key is on.
3. The boss and frozen on the same server: one mode since D610 (above).

## Credits

| Asset | Source | Author | Licence | Used for |
|---|---|---|---|---|
| Ice004 | https://ambientcg.com/view?id=Ice004 | Lennart Demes (ambientCG) | CC0 1.0 | the ice's plates, cracks and scratches |
| Ice001 | https://ambientcg.com/view?id=Ice001 | Lennart Demes (ambientCG) | CC0 1.0 | the larger plates and the deep layer |
| Snow009A | https://ambientcg.com/view?id=Snow009A | Lennart Demes (ambientCG) | CC0 1.0 | the snow streaks and shore rims |

Packed by `tools/xmas_frozen/textures.py` into `bf/data/christmas/ice` (its `LICENSE.txt`); listed in
`THIRD_PARTY_NOTICES.md`. Only the JPG pictures of the downloads were used; the downloads and a notice for each
(page, download address, author, licence) are kept outside git. Nothing from the original game's art is in git: the
level is built on each PC from the player's own game files.
