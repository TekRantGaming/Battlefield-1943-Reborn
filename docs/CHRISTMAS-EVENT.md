# Christmas event for the 1943 maps: spec and status

The event's look and rules come from the project owner (ThatZaliaSGuy, 8 Dec 2026). This document is the spec for
finishing it: what is done, what is left, how each piece should work, and the rules every piece follows.

## The idea

Every 1943 map, over the holidays: a snowy, overcast dusk with light snowfall; snow that blasts clear; Christmas
trees in the huts and houses; snowmen; tinsel and lights on the lamp posts' power lines and lights in the palms. Then
the fun part: Santa-suited USMC and elf-themed Japanese, candy-cane bazookas, gingerbread huts, explosions as giant
snowball bursts, and Santa's sleigh in place of the bomber run, dropping presents with a "Ho, ho, ho!".

## Rules for every piece

- **One switch.** Everything is drawn or changed only while `ChristmasOn()` (`src/christmas.h`) is true. The setting
  `native_x_renderer_christmas` is `auto` (default: on from 20 Dec to 6 Jan by the local clock), `on` or `off`. With
  it off, the game must draw and sound exactly as without the event.
- **Art.** No art derived from the original game goes into git. Our own procedural geometry, or assets under CC0 or
  CC BY only (not CC BY-NC or ND, not Sketchfab's "Free Standard" or "Editorial"). Every CC BY asset is credited, with
  author and link, in `THIRD_PARTY_NOTICES.md`; keep each asset's source URL, author and licence in a notice file next
  to it. Check every itch.io pack's own licence page (free does not mean CC).
- **Fidelity.** Assets must fit the game's look (realistic, Xbox 360-era detail; not cartoon-styled). Decimate heavy
  models; give anything repeated (trees, hats, bulbs) a light mesh and a far LOD.
- **Cost.** Keep the whole event under about 0.5 ms of GPU a frame at 1280x720; each piece logs its own GPU section.
- **Lights.** Emissive only (no new light sources) unless a piece is measured and stays in budget.
- Each piece gets a decision entry in `bf/third_party/native-x-renderer/docs/decisions.md` (the event so far: D316 to
  D318).

## Done (on ThatZaliaSGuy's `local/sdk-v12-fixes`, 8 Dec 2026)

| Piece | Decision, commit | How it works |
|---|---|---|
| The switch | D316, e6ff3ef3 | `native_x_renderer_christmas` (auto/on/off), `ChristmasOn()`; one log line at start saying on or off and why |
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

## Left to do, in order (cheapest first)

1. **Lights in the palms.** Small emissive bulbs in a few colours, slowly twinkling, wound round palm trunks and
   crowns. Palms are drawn by the forest system, not as placed objects, and the renderer cannot yet tell a palm's draw
   from another tree's. Lead: the rain blocker map already sees alpha-tested draws with their world matrices; identify
   the palm's mesh there (by shader and vertex count, as grass and blocker draws are recognised) and keep their
   positions. Cap the count.
2. **A model loader.** The renderer has no importer. Load glTF 2.0 (`.glb`) meshes with their base colour, normal and
   roughness/metal textures into the event's own draws (static meshes; a simple skinned path for the hat). Everything
   below that uses a downloaded model needs it.
3. **Sounds and music.** CC0 Christmas ambient music on the maps (quiet, under the battle). The air raid's alert
   replaced by a CC0 "Ho, ho, ho!", sleigh bells and "Merry Christmas!". Find where the game plays its ambience and
   the raid alert.
4. **Snowball explosions.** Blasts as giant snowball bursts: white puffs and flying snow chunks in place of fire and
   smoke (the explosion's particle draws recoloured or replaced while on).
5. **Candy-cane bazooka.** A red and white spiral texture on the bazooka (the weapon skin path, `weapon_skin.cpp`, may
   already swap weapon textures). Other weapons may follow ("etc.").
6. **Uniforms.** USMC as Santa suits (red, white fur trim, black belt); Japanese as elves (green and red, stripes).
   CC0 Christmas textures may be used. A texture swap or pattern over the uniform textures, chosen by faction.
7. **Hats.** A Santa hat on every soldier, red for the USMC, the same hat recoloured green for the Japanese, on the
   head bone, replacing or over the helmet. Model chosen (below).
8. **Gingerbread huts.** The huts and houses (the buildings with rooms, as for the trees) textured as gingerbread:
   brown walls, white icing trim on the edges and roof, sweets on the roof. The hard part: only those buildings' draws.
9. **Santa's sleigh run.** The bomber run's planes replaced by Santa's sleigh with reindeer, following the bombers'
   path; the falling bombs drawn as wrapped presents. Model chosen for the sleigh (below); reindeer still needed.
10. **Scout's explosive.** The Scout's charge as an explosive gift box (model candidate below, with a check).

After the event (not needed for it): footprints and vehicle tracks in the snow, and snowstorm/blizzard stages
(specs exist in the owner's AtmosphereKit project).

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

Other sources the owner approved: CC0 or CC BY packs on
[itch.io](https://itch.io/game-assets/free/tag-3d/tag-christmas) (check each pack's licence), Sketchfab models
filtered to Downloadable with CC0 or CC BY, CC0 texture libraries (uniforms, gingerbread), CC0 sounds and music.
Sketchfab downloads may need a login.

## Where the code is

- `bf/third_party/native-x-renderer/src/christmas.cpp`, `christmas.h`: the switch, placement, meshes, weather
  override, blasts.
- `renderer.cpp`: the decorations' draw after the grass in the opaque effects, its GPU section ("Christmas
  decorations"), and the calls into `ChristmasWorld`/`ChristmasWeather`/`ChristmasBlast`.
- Decisions D316 to D318 in `bf/third_party/native-x-renderer/docs/decisions.md`.

## Testing

Run with `--native_x_renderer_christmas=on` on Wake Island (map 0) and the other maps; check each piece with the
switch on and off (off must show no change), the GPU sections in the log, and no device losses. A test blast:
`NXR_XMAS_BLAST=x,z,r,s`.
