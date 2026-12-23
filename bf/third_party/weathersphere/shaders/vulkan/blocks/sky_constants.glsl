// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// Generated from spec/blocks/sky_constants.toml by tools/ws_spec.py: do not edit.
// The SkyConstants block (std140, 7952 bytes) - The sky's, clouds', fog's and weather passes' constants (Sky::Fill), one block for every pass of the sky.
// Lines "//@ext <name> else <default>" are extension slots (cmake/embed_glsl.cmake): a program's own fields, or the default.

layout(std140, set = 0, binding = 0) uniform SkyConstants {
  vec4 inv0, inv1, inv2;  // the world from clip x, y and w, rows
  vec4 eye;               // xyz the camera; w the world's time, seconds
  vec4 to_ndc;            // the view's 0 to 1 coordinate to NDC (uv * xy + zw)
  vec4 view;              // xy the view's size in pixels; z the exposure; w the debug mode
  vec4 sun_dir;           // xyz toward the sun; w its energy
  vec4 sun_color;         // rgb; w the night, 0 to 1
  vec4 moon_dir;          // xyz toward the moon; w the cirrus's cover
  vec4 moon_color;        // rgb
  vec4 moon_light;        // rgb: the moon's light on the clouds
  vec4 fog_color, zenith_color, horizon_color, mid_color;  // the sky's palette, horizon to zenith
  vec4 cloud;             // x the cover, y the type, z the base's altitude, w the layer's thickness
  vec4 drift;             // xy the clouds' drift, m; z their slow change; w their density
  vec4 last0, last1, last2;  // the last frame's clip x, y and w from a world direction, rows
  vec4 last_to_ndc;          // and its view coordinate to NDC
  vec4 misc;                 // x this frame's number (the march's start in each pixel); y 1 with a last frame to blend; z the cloud layer's scale in the world; w how much of this frame the blend takes; in the wet copy (D470): x 1 the surface weather in the mesh's space (2: D473's raised beads and runs; 3: D477's, D217's beads and runs in metres from the bake), y 1 with the mesh baked, z 1 a weapon (0 a vehicle), w a developer's check (1 the mesh's facing, 2 its place's grid)
  vec4 eye_world;            // xyz the camera in the world; w the sea's height there; in the wet copy (D482): w 1 a vehicle's controls (its bake's facing w 2) get no beads or runs (0: they do)
  vec4 fog_a;                // x the haze's density at the sea, 1/m; y its scale height; z the ground fog's density; w its top over the sea
  vec4 fog_b;                // x the stored depth's numerator; y the rain shafts, 0 to 1; z 1 with the sea's height known; w the rain here, 0 to 1
  vec4 flash;                // xyz the lightning's place (x, the height over the sea, z); w its light now
  vec4 cover_m[9];           // the rain's cover: three cascades' transforms from the world, three rows each
  vec4 rain;                 // x how far the rain leans (the tangent); y 1 with a cover map; the lens: z how many of the rain's drops, w of a splash's (view.z and view.w: how strongly each shows)
  vec4 ssr;                  // D190: x the sea's reflection of the renderer's own (0 off, 1 on); y the wind, 0 to 1
//@ext sky.common_block.1 else   vec4 bolt;                 // D192: x how many of the bolt's pieces (0: none); y its light now; z pixels a metre makes at 1 m
  vec4 bolt_box;             // the view's pixels it may show in (x0, y0, x1, y1)
  vec4 bolt_seg[144];        // each piece: its ends in the view's pixels (ax, ay, bx, by); their distances along the view, its half width (m), how bright
  vec4 gale;                 // D194: x the storm's mist, 0 to 1 (the ground fog filled in, low on the ground under what is seen)
  vec4 storm_a;              // D208: the hurricane (storm.h): its centre (x, z), its eye's radius and its rain shield's
  vec4 storm_b;              // its strength, its bands' turn, 1 while there is one, its volutus (D211)
  vec4 layers;               // D211: x the altocumulus's cover, y its brightness; z the clouds' shadows on (D214)
  vec4 storm_c;              // D229: the storm's clouds from the fluid: x on, y the density's gain, z the volume's width in rain shields, w the eye's opening
  vec4 ground_w;             // D231: the ground fog pushed about: xy its field's corner in the world (x, z), z 1 / its size, w 1 with one
  vec4 surf;                 // D231: the surface fog: x its density (1/m), y its depth (m), z how sparse (the noise's level its patches begin at), w 1 with it
  vec4 surf_b;               // x how high over the sea it reaches (m): low ground only
  vec4 terr_scale, terr_offset, terr_uv;  // D231: the terrain: world = (grid.x, height, grid.y) * scale + offset; uv = grid * uv.xy + uv.zw
  vec4 terr;                 // x its heightmap's size, y how its texels are read, z 1 with one
  vec4 mass_w;               // D232: the clouds' mass as particles: xy its grid's corner in the world (x, z), z 1 / its size, w 1 with one
  vec4 mass_b;               // x the rain under its gathered mass at its most (the match's weather's)
  vec4 wake_seg[48];         // D234: the planes' wakes: each piece's ends in the world (xyz) and how long ago (w), a then b
  vec4 wake_n;               // x how many pieces
//@ext sky.common_block.2 else   vec4 ext_2[194];
  vec4 ground_f0;            // D267, third step: the ground fog's billows' two carried layers: their ages (s), layer 0's weight, 1 with them
  vec4 ground_f1;            // each layer's shift in the noise (m): layer 0 xy, layer 1 zw
  vec4 ground_f2;            // xy the wind (m/s; beyond the field the layers are carried by it alone)
  vec4 shadow_map;           // D275: the clouds' shadow map: xy its middle (the layer's x, z), z how far across, w 1 with one
  vec4 phys;                 // D277: x 1: the physical sky (2: and its table is drawn); y how much haze (1: a clear day's); z 1: this draw fills the sky's table; w the air's depth toward a low sun (1: as it is)
  vec4 frox;                 // D290: the air's volume: x 1 with it this frame; y its reach (the view's depth, m); z its slices; w its columns across
  vec4 frox_eye;             // the last frame's eye in the world (xyz); w 1 with a last volume to blend
  vec4 frox_m0, frox_m1, frox_m2;  // the last frame's clip x, y and w from a world offset from its eye, rows
  vec4 frox_ndc;             // the last frame's view coordinate to NDC (uv * xy + zw)
  vec4 frox_jit;             // this frame's place in a cell: xy across, z along (0 to 1); w the share of this frame in the blend
  vec4 sky_cube;             // D291: the sky-light cube: x 1 while this draw makes it (the clouds' march or the sky's pass into its six faces side by side); y a face's size in texels; z 1: the fog pass reads it; w 1: the A/B test's mark (NXR_SKY_CUBE_AB)
  vec4 cloud_light;          // D292: the clouds' light cache: x 1: the march reads it (+2: the A/B's mark); y the near volume's columns across; z its column's width (the layer's m); w over how many m the far one gives way to the march's own steps
  vec4 cloud_light_b;        // x the volumes' lowest height (the layer's m), y their depth; zw the near one's middle column (whole columns, x and z)
  vec4 cloud_light_c;        // x this frame's first row to make again, y every how many rows; z how far from its middle the near one is read whole (m, the larger of x and z), w over how many more m it gives way to the far one
  vec4 cloud_light_d;        // the far volume: x its column's width, y how far from its middle it is read whole; zw its middle column
  vec4 rain_cloud;           // D293: the rain cloud's dark foot: x the rain's state (0 none to 1 heavy), y how dark its foot at the most (0 to 1), z the A/B's mark (NXR_RAIN_BASE_AB: 2 on, 1 off)
  vec4 world_light;          // D295: the world's light under the clouds: x the direct sun they leave it (1 clear), y 1: the sea's mirrored sky in their shade too, z the A/B's mark (NXR_WORLD_LIGHT_AB: 2 new, 1 old), w 1 while the clouds' shader draws the light's probe (Sky::ProbeWorldLight)
  vec4 air_a;                // D296: the air in the world: x 1 with it this frame (the volume's light laid over the world); y the haze's density at the sea (1/m); z its scale height (m); w the A/B's mark (NXR_AIR_AB: 2 new, 1 old)
  vec4 air_b;                // x how overcast the clouds round the eye leave the light (D295's measure, as the palette is greyed: 0 clear or broken, 1 a whole overcast); y what they let through of the sun (D295's probe, 1 clear); z D444: the distant blur (0 none, 1 the most); w 1: the sky's and the air's tables are bound for the volume
  vec4 cloud_deck;           // D297: the broken deck (stratocumulus): x its cover (0: none), y its base, z its depth (the layer's units), w the weather map's r its sheet begins at
  vec4 cloud_kinds;          // D297: x how far the clouds lean downwind a unit up (0: upright); y the weather map's g the rain cells begin at (2: none); z the A/B's mark (NXR_CLOUD_TYPES_AB: 2 new, 1 old); w 1: the rain's dark foot by the columns' depth, as D293 had it
  vec4 rain_map;             // D298: the rain map round the eye (Sky::DrawRainMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: the fog pass reads it (+2: the A/B's mark, NXR_RAIN_MAP_AB; +4: rain cells or the rain set, read along the far shafts)
  vec4 rain_map_b;           // x the weather outside a storm; y the rain everywhere (below 0: where the rain clouds are; native_x_renderer_rain_here); z the ground's wetness everywhere (below 0: as the rain left it; native_x_renderer_ground_wet); w the rain's fade over the cloud base (1 under it)
  vec4 rain_map_c;           // the wetness's step (kRainMapCS): x seconds since the last; y how fast the rain wets (1/s at full rain); z how fast it dries (1/s with no rain); w 1: none kept (start again)
  vec4 rain_map_d;           // xy the last map's first texel's corner (whole texels); z 1 with a last map to carry the wetness from; w 1 while any rain may fall (the far shafts are marched)
  vec4 wind_map;             // D299: the wind map round the eye (Sky::DrawWindMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: made, read (+2: the A/B's mark, NXR_WIND_FIELD_AB)
  vec4 wind_b;               // xy the match's wind's way (where it blows to, the clouds' drift's and the rain's lean's, D300: -(6, 3) unit; world x and z); z its speed (m/s); w how much of the local wind (0: the match's alike everywhere, as before; 1 as derived; native_x_renderer_wind_local); in the wet copy (D470): xyz the world's down in the mesh's frame, w the texture's coordinates a metre of the mesh (D473: a bead's width in texels)
  vec4 wind_c;               // the gusts carried with the wind: xyz the three sizes' offsets along it, in their own cells (wrapped at 256); in the wet copy (D470): the surface weather's layers, x wet, y frost, z dust, w snow (only the wet one drawn now)
  vec4 glow;                 // D301: the fog's glow (Sky::DrawGlow): x how much of the light the fog scatters comes back spread (0: none, the pass as before); y the A/B's mark (NXR_FOG_GLOW_AB: 2 on, 1 off); w the pyramid's last level
  vec4 glow_b;               // D301, the pyramid's passes (kGlowPS): x 0 the first downsample, 1 a downsample, 2 an upsample; y the upsample's share of this level; zw the source's share of its texture (the view's)
  vec4 glow_c;               // D301, likewise: xy the level drawn (texels); zw a texel of the source (0 to 1)
  vec4 snow;                 // D302: the snow: x the snow's share of what falls (0 all rain, 1 all snow: from the temperature), y the snow cover set everywhere (below 0: as it fell and melted; native_x_renderer_snow_cover), z 1: the fog pass draws the snow (falling and lying), w the temperature (degrees C)
  vec4 snow_b;               // x how fast the cover grows (1/s at the heaviest snowfall), y how fast it melts (1/s), z 1 while any snow may lie in the rain map (its a), w the A/B's mark (NXR_SNOW_AB: 2 on, 1 off)
  vec4 block_a;              // D304: the blocker map (Sky::BlockerTarget): xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read (+2: the A/B's mark, NXR_BLOCKER_AB)
  vec4 block_b;              // xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
  vec4 block_c;              // x its lowest height, y its height range (m), w flags: 1 the snow held by the world (D668), 2 the grass speckled (D669)
//@ext sky.common_block.3 else   vec4 ext_3[6];
  vec4 precip_a;             // D305: the precipitation's fall (Sky::PrecipClocks): x its clock (s: only counting on, at most 0.025 a pass, wrapped at 3600), y the height the streaks are counted from (the eye's, followed), zw the wind at the eye for the lean (world x, z; the match's of 1), followed over a moment
  vec4 precip_b;             // x the height the snow's flakes are counted from (the eye's, followed); y D447, D448: the white on the grass now (D428's, 0 to 1); z D446: the particles' clock (s, mod 4096: the drops' rings'), w 1 with the drops' own rings (RainRings); in the lens pass (D451, D452): y 1 with the drops and runs from the lens's textures (+2 D455: the frost as a layer, unbent; +4 D458: the drops sparse and larger; +8 D460: the storm's edges a soft blur; +16 D464: the frost's front and colour as measured), z the frost on the lens (0 to 1, eased), w how much the lens faces the rain
  vec4 precip_c;             // x D453: 1 with the rain's beads on wet walls (the fog pass; +2 D456: the roads' look from the mask's mips, smoothly; +4 D458: no beads within 1.5 m, on the weapon; +8 D467: more run-off under an opening; +16 D475: none of the run-off or beads where the surface mask's alpha is set: fences, trees, palms, undergrowth; +32 D479: one implementation per effect, the older rain rings off where the AtmosphereKit ones draw; +64 D481: no puddles where the surface mask's alpha marks what is not the ground, vehicles too; +128 D485: where that alpha is a half (the sandbags) only the wet darkening, no puddle, sheen, rings, film or beads); y the lens's runs as it faces level (the lens's pass, D451); z 1: the new fall (0: as before, NXR_SKY_DEFINES=OLD_PRECIP_FALL and the A/B's off turns; +2: the A/B's mark); w the lens's runs' clock (the lens's pass only)
  vec4 snow_d;               // D495: the snow's shelter map (Sky::DrawSnowShelter): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none, not read)
  vec4 snow_e;               // D495: the shelter map's step (its compute pass only): xy the corner the last map had (texels), z the cover that grew this step on open ground, w the step's seconds (0: the last map not carried over)
  vec4 snow_f;               // D501: the snow's trail field (SnowTrail, kSnowTrailCS): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none or no print in it, not marched)
  vec4 wind_fog;             // D503: the wind fog, read from the ground fog's fluid (ground_w, ground_f0 to f2): x its intensity (the weather's largest term / 5; 0: none), y 1 with it switched on (D302's blowing snow then gives way to it), zw the shift of its billows beyond the fluid's own drift (m, in the billows' turned frame, wrapped at their 8.75 m tile: the real wind's, where the fluid carries the ground fog's)
  vec4 wind_fog_b;           // D503: the wind fog's light, the original's Ambient Fog Color x 1.3, exposed as the scene is (rgb); w D658: the aurora's strength (0: none)
  vec4 cloud_move;           // D651: what to add to a cloud's place relative to the eye (world axes, m of the world) for its place relative to the last frame's eye, when it was there: xyz the eye's way since the last frame and the clouds' own drift together; w 1: to be used (0: the clouds' history goes by direction alone)
  vec4 cloud_high;           // D654: the middle and the high clouds' kinds and where they begin: x the middle layer 0 small heaps in patches to 1 a grey sheet, y the high layer 0 streaks to 1 a thin veil; z the weather map's g and w its r that the middle and the high layer's cover begin at (their covers: layers.x, moon_dir.w)
  vec4 night_sky;            // D662: the turn from the world (x east, y up, z north; read as zyx) to the stars' frame (X RA 0h, Y RA 6h, Z the north pole): a unit quaternion (cpp/port/celestial.h)
  vec4 night_moon;           // D662: xyz the way of the moon's north on the sky; w 1 the night sky from real data, 0 the old one (NXR_SKY_DEFINES=OLD_NIGHT_SKY)
  vec4 night_face;           // D662: xyz toward the moon's disc (moon_dir is where the night's light comes from: the same while the moon is up); w the share of the disc that is lit
};
