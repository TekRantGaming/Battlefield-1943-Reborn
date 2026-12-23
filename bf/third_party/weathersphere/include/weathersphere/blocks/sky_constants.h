// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// Generated from spec/blocks/sky_constants.toml by tools/ws_spec.py: do not edit.
//
// WsSkyConstants - The sky's, clouds', fog's and weather passes' constants (Sky::Fill), one block for every pass of the sky.
// It fills the GLSL block SkyConstants (std140, 7952 bytes: shaders/vulkan/blocks/sky_constants.glsl). C or C++.
//
// Extension slots: a program may define each macro below before including this header, to its own fields
// of exactly the slot's size (the offsets asserted after the slot fail otherwise).
#ifndef WEATHERSPHERE_BLOCKS_SKY_CONSTANTS_H
#define WEATHERSPHERE_BLOCKS_SKY_CONSTANTS_H

#include <stddef.h>
#include <stdint.h>

#ifndef WS_BLOCK_ASSERT
#ifdef __cplusplus
#define WS_BLOCK_ASSERT(c, m) static_assert(c, m)
#else
#define WS_BLOCK_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif

#ifndef WS_SKY_CONSTANTS_EXT_1
#define WS_SKY_CONSTANTS_EXT_1 float bolt[4];  // (16 bytes: D192: x how many of the bolt's pieces (0: none); y its light now; z pixels a metre makes at 1 m)
#endif
#ifndef WS_SKY_CONSTANTS_EXT_2
#define WS_SKY_CONSTANTS_EXT_2 float ext_2[194][4];  // (3104 bytes)
#endif
#ifndef WS_SKY_CONSTANTS_EXT_3
#define WS_SKY_CONSTANTS_EXT_3 float ext_3[6][4];  // (96 bytes)
#endif

typedef struct WsSkyConstants WsSkyConstants;
struct WsSkyConstants {
  float inv[3][4];              // @0, GLSL inv0, inv1, inv2: the world from clip x, y and w, rows
  float eye[4];                 // @48: xyz the camera; w the world's time, seconds
  float to_ndc[4];              // @64: the view's 0 to 1 coordinate to NDC (uv * xy + zw)
  float view[4];                // @80: xy the view's size in pixels; z the exposure; w the debug mode
  float sun_dir[4];             // @96: xyz toward the sun; w its energy
  float sun_color[4];           // @112: rgb; w the night, 0 to 1
  float moon_dir[4];            // @128: xyz toward the moon; w the cirrus's cover
  float moon_color[4];          // @144: rgb
  float moon_light[4];          // @160: rgb: the moon's light on the clouds
  float fog[4];                 // @176, GLSL fog_color: the sky's palette, horizon to zenith
  float zenith[4];              // @192, GLSL zenith_color
  float horizon[4];             // @208, GLSL horizon_color
  float mid[4];                 // @224, GLSL mid_color
  float cloud[4];               // @240: x the cover, y the type, z the base's altitude, w the layer's thickness
  float drift[4];               // @256: xy the clouds' drift, m; z their slow change; w their density
  float last[3][4];             // @272, GLSL last0, last1, last2: the last frame's clip x, y and w from a world direction, rows
  float last_to_ndc[4];         // @320: and its view coordinate to NDC
  float misc[4];                // @336: x this frame's number (the march's start in each pixel); y 1 with a last frame to blend; z the cloud layer's scale in the world; w how much of this frame the blend takes; in the wet copy (D470): x 1 the surface weather in the mesh's space (2: D473's raised beads and runs; 3: D477's, D217's beads and runs in metres from the bake), y 1 with the mesh baked, z 1 a weapon (0 a vehicle), w a developer's check (1 the mesh's facing, 2 its place's grid)
  float eye_world[4];           // @352: xyz the camera in the world; w the sea's height there; in the wet copy (D482): w 1 a vehicle's controls (its bake's facing w 2) get no beads or runs (0: they do)
  float fog_a[4];               // @368: x the haze's density at the sea, 1/m; y its scale height; z the ground fog's density; w its top over the sea
  float fog_b[4];               // @384: x the stored depth's numerator; y the rain shafts, 0 to 1; z 1 with the sea's height known; w the rain here, 0 to 1
  float flash[4];               // @400: xyz the lightning's place (x, the height over the sea, z); w its light now
  float cover_m[9][4];          // @416: the rain's cover: three cascades' transforms from the world, three rows each
  float rain[4];                // @560: x how far the rain leans (the tangent); y 1 with a cover map; the lens: z how many of the rain's drops, w of a splash's (view.z and view.w: how strongly each shows)
  float ssr[4];                 // @576: D190: x the sea's reflection of the renderer's own (0 off, 1 on); y the wind, 0 to 1
  WS_SKY_CONSTANTS_EXT_1  // @592: extension slot sky.common_block.1, 16 bytes
  float bolt_box[4];            // @608: the view's pixels it may show in (x0, y0, x1, y1)
  float bolt_seg[144][4];       // @624: each piece: its ends in the view's pixels (ax, ay, bx, by); their distances along the view, its half width (m), how bright
  float gale[4];                // @2928: D194: x the storm's mist, 0 to 1 (the ground fog filled in, low on the ground under what is seen)
  float storm_a[4];             // @2944: D208: the hurricane (storm.h): its centre (x, z), its eye's radius and its rain shield's
  float storm_b[4];             // @2960: its strength, its bands' turn, 1 while there is one, its volutus (D211)
  float layers[4];              // @2976: D211: x the altocumulus's cover, y its brightness; z the clouds' shadows on (D214)
  float storm_c[4];             // @2992: D229: the storm's clouds from the fluid: x on, y the density's gain, z the volume's width in rain shields, w the eye's opening
  float ground_w[4];            // @3008: D231: the ground fog pushed about: xy its field's corner in the world (x, z), z 1 / its size, w 1 with one
  float surf[4];                // @3024: D231: the surface fog: x its density (1/m), y its depth (m), z how sparse (the noise's level its patches begin at), w 1 with it
  float surf_b[4];              // @3040: x how high over the sea it reaches (m): low ground only
  float terr_scale[4];          // @3056: D231: the terrain: world = (grid.x, height, grid.y) * scale + offset; uv = grid * uv.xy + uv.zw
  float terr_offset[4];         // @3072
  float terr_uv[4];             // @3088
  float terr[4];                // @3104: x its heightmap's size, y how its texels are read, z 1 with one
  float mass_w[4];              // @3120: D232: the clouds' mass as particles: xy its grid's corner in the world (x, z), z 1 / its size, w 1 with one
  float mass_b[4];              // @3136: x the rain under its gathered mass at its most (the match's weather's)
  float wake_seg[48][4];        // @3152: D234: the planes' wakes: each piece's ends in the world (xyz) and how long ago (w), a then b
  float wake_n[4];              // @3920: x how many pieces
  WS_SKY_CONSTANTS_EXT_2  // @3936: extension slot sky.common_block.2, 3104 bytes
  float ground_f0[4];           // @7040: D267, third step: the ground fog's billows' two carried layers: their ages (s), layer 0's weight, 1 with them
  float ground_f1[4];           // @7056: each layer's shift in the noise (m): layer 0 xy, layer 1 zw
  float ground_f2[4];           // @7072: xy the wind (m/s; beyond the field the layers are carried by it alone)
  float shadow_map[4];          // @7088: D275: the clouds' shadow map: xy its middle (the layer's x, z), z how far across, w 1 with one
  float phys[4];                // @7104: D277: x 1: the physical sky (2: and its table is drawn); y how much haze (1: a clear day's); z 1: this draw fills the sky's table; w the air's depth toward a low sun (1: as it is)
  float frox[4];                // @7120: D290: the air's volume: x 1 with it this frame; y its reach (the view's depth, m); z its slices; w its columns across
  float frox_eye[4];            // @7136: the last frame's eye in the world (xyz); w 1 with a last volume to blend
  float frox_m[3][4];           // @7152, GLSL frox_m0, frox_m1, frox_m2: the last frame's clip x, y and w from a world offset from its eye, rows
  float frox_ndc[4];            // @7200: the last frame's view coordinate to NDC (uv * xy + zw)
  float frox_jit[4];            // @7216: this frame's place in a cell: xy across, z along (0 to 1); w the share of this frame in the blend
  float sky_cube[4];            // @7232: D291: the sky-light cube: x 1 while this draw makes it (the clouds' march or the sky's pass into its six faces side by side); y a face's size in texels; z 1: the fog pass reads it; w 1: the A/B test's mark (NXR_SKY_CUBE_AB)
  float cloud_light[4];         // @7248: D292: the clouds' light cache: x 1: the march reads it (+2: the A/B's mark); y the near volume's columns across; z its column's width (the layer's m); w over how many m the far one gives way to the march's own steps
  float cloud_light_b[4];       // @7264: x the volumes' lowest height (the layer's m), y their depth; zw the near one's middle column (whole columns, x and z)
  float cloud_light_c[4];       // @7280: x this frame's first row to make again, y every how many rows; z how far from its middle the near one is read whole (m, the larger of x and z), w over how many more m it gives way to the far one
  float cloud_light_d[4];       // @7296: the far volume: x its column's width, y how far from its middle it is read whole; zw its middle column
  float rain_cloud[4];          // @7312: D293: the rain cloud's dark foot: x the rain's state (0 none to 1 heavy), y how dark its foot at the most (0 to 1), z the A/B's mark (NXR_RAIN_BASE_AB: 2 on, 1 off)
  float world_light[4];         // @7328: D295: the world's light under the clouds: x the direct sun they leave it (1 clear), y 1: the sea's mirrored sky in their shade too, z the A/B's mark (NXR_WORLD_LIGHT_AB: 2 new, 1 old), w 1 while the clouds' shader draws the light's probe (Sky::ProbeWorldLight)
  float air_a[4];               // @7344: D296: the air in the world: x 1 with it this frame (the volume's light laid over the world); y the haze's density at the sea (1/m); z its scale height (m); w the A/B's mark (NXR_AIR_AB: 2 new, 1 old)
  float air_b[4];               // @7360: x how overcast the clouds round the eye leave the light (D295's measure, as the palette is greyed: 0 clear or broken, 1 a whole overcast); y what they let through of the sun (D295's probe, 1 clear); z D444: the distant blur (0 none, 1 the most); w 1: the sky's and the air's tables are bound for the volume
  float cloud_deck[4];          // @7376: D297: the broken deck (stratocumulus): x its cover (0: none), y its base, z its depth (the layer's units), w the weather map's r its sheet begins at
  float cloud_kinds[4];         // @7392: D297: x how far the clouds lean downwind a unit up (0: upright); y the weather map's g the rain cells begin at (2: none); z the A/B's mark (NXR_CLOUD_TYPES_AB: 2 new, 1 old); w 1: the rain's dark foot by the columns' depth, as D293 had it
  float rain_map[4];            // @7408: D298: the rain map round the eye (Sky::DrawRainMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: the fog pass reads it (+2: the A/B's mark, NXR_RAIN_MAP_AB; +4: rain cells or the rain set, read along the far shafts)
  float rain_map_b[4];          // @7424: x the weather outside a storm; y the rain everywhere (below 0: where the rain clouds are; native_x_renderer_rain_here); z the ground's wetness everywhere (below 0: as the rain left it; native_x_renderer_ground_wet); w the rain's fade over the cloud base (1 under it)
  float rain_map_c[4];          // @7440: the wetness's step (kRainMapCS): x seconds since the last; y how fast the rain wets (1/s at full rain); z how fast it dries (1/s with no rain); w 1: none kept (start again)
  float rain_map_d[4];          // @7456: xy the last map's first texel's corner (whole texels); z 1 with a last map to carry the wetness from; w 1 while any rain may fall (the far shafts are marched)
  float wind_map[4];            // @7472: D299: the wind map round the eye (Sky::DrawWindMap): xy its first texel's corner (whole texels, the world's x and z over z), z a texel's width (m), w 1: made, read (+2: the A/B's mark, NXR_WIND_FIELD_AB)
  float wind_b[4];              // @7488: xy the match's wind's way (where it blows to, the clouds' drift's and the rain's lean's, D300: -(6, 3) unit; world x and z); z its speed (m/s); w how much of the local wind (0: the match's alike everywhere, as before; 1 as derived; native_x_renderer_wind_local); in the wet copy (D470): xyz the world's down in the mesh's frame, w the texture's coordinates a metre of the mesh (D473: a bead's width in texels)
  float wind_c[4];              // @7504: the gusts carried with the wind: xyz the three sizes' offsets along it, in their own cells (wrapped at 256); in the wet copy (D470): the surface weather's layers, x wet, y frost, z dust, w snow (only the wet one drawn now)
  float glow[4];                // @7520: D301: the fog's glow (Sky::DrawGlow): x how much of the light the fog scatters comes back spread (0: none, the pass as before); y the A/B's mark (NXR_FOG_GLOW_AB: 2 on, 1 off); w the pyramid's last level
  float glow_b[4];              // @7536: D301, the pyramid's passes (kGlowPS): x 0 the first downsample, 1 a downsample, 2 an upsample; y the upsample's share of this level; zw the source's share of its texture (the view's)
  float glow_c[4];              // @7552: D301, likewise: xy the level drawn (texels); zw a texel of the source (0 to 1)
  float snow[4];                // @7568: D302: the snow: x the snow's share of what falls (0 all rain, 1 all snow: from the temperature), y the snow cover set everywhere (below 0: as it fell and melted; native_x_renderer_snow_cover), z 1: the fog pass draws the snow (falling and lying), w the temperature (degrees C)
  float snow_b[4];              // @7584: x how fast the cover grows (1/s at the heaviest snowfall), y how fast it melts (1/s), z 1 while any snow may lie in the rain map (its a), w the A/B's mark (NXR_SNOW_AB: 2 on, 1 off)
  float block_a[4];             // @7600: D304: the blocker map (Sky::BlockerTarget): xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read (+2: the A/B's mark, NXR_BLOCKER_AB)
  float block_b[4];             // @7616: xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
  float block_c[4];             // @7632: x its lowest height, y its height range (m), w flags: 1 the snow held by the world (D668), 2 the grass speckled (D669)
  WS_SKY_CONSTANTS_EXT_3  // @7648: extension slot sky.common_block.3, 96 bytes
  float precip_a[4];            // @7744: D305: the precipitation's fall (Sky::PrecipClocks): x its clock (s: only counting on, at most 0.025 a pass, wrapped at 3600), y the height the streaks are counted from (the eye's, followed), zw the wind at the eye for the lean (world x, z; the match's of 1), followed over a moment
  float precip_b[4];            // @7760: x the height the snow's flakes are counted from (the eye's, followed); y D447, D448: the white on the grass now (D428's, 0 to 1); z D446: the particles' clock (s, mod 4096: the drops' rings'), w 1 with the drops' own rings (RainRings); in the lens pass (D451, D452): y 1 with the drops and runs from the lens's textures (+2 D455: the frost as a layer, unbent; +4 D458: the drops sparse and larger; +8 D460: the storm's edges a soft blur; +16 D464: the frost's front and colour as measured), z the frost on the lens (0 to 1, eased), w how much the lens faces the rain
  float precip_c[4];            // @7776: x D453: 1 with the rain's beads on wet walls (the fog pass; +2 D456: the roads' look from the mask's mips, smoothly; +4 D458: no beads within 1.5 m, on the weapon; +8 D467: more run-off under an opening; +16 D475: none of the run-off or beads where the surface mask's alpha is set: fences, trees, palms, undergrowth; +32 D479: one implementation per effect, the older rain rings off where the AtmosphereKit ones draw; +64 D481: no puddles where the surface mask's alpha marks what is not the ground, vehicles too; +128 D485: where that alpha is a half (the sandbags) only the wet darkening, no puddle, sheen, rings, film or beads); y the lens's runs as it faces level (the lens's pass, D451); z 1: the new fall (0: as before, NXR_SKY_DEFINES=OLD_PRECIP_FALL and the A/B's off turns; +2: the A/B's mark); w the lens's runs' clock (the lens's pass only)
  float snow_d[4];              // @7792: D495: the snow's shelter map (Sky::DrawSnowShelter): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none, not read)
  float snow_e[4];              // @7808: D495: the shelter map's step (its compute pass only): xy the corner the last map had (texels), z the cover that grew this step on open ground, w the step's seconds (0: the last map not carried over)
  float snow_f[4];              // @7824: D501: the snow's trail field (SnowTrail, kSnowTrailCS): xy its corner (world x and z over a texel's width: texel 0's), z a texel's width (m), w its size (texels; 0: none or no print in it, not marched)
  float wind_fog[4];            // @7840: D503: the wind fog, read from the ground fog's fluid (ground_w, ground_f0 to f2): x its intensity (the weather's largest term / 5; 0: none), y 1 with it switched on (D302's blowing snow then gives way to it), zw the shift of its billows beyond the fluid's own drift (m, in the billows' turned frame, wrapped at their 8.75 m tile: the real wind's, where the fluid carries the ground fog's)
  float wind_fog_b[4];          // @7856: D503: the wind fog's light, the original's Ambient Fog Color x 1.3, exposed as the scene is (rgb); w D658: the aurora's strength (0: none)
  float cloud_move[4];          // @7872: D651: what to add to a cloud's place relative to the eye (world axes, m of the world) for its place relative to the last frame's eye, when it was there: xyz the eye's way since the last frame and the clouds' own drift together; w 1: to be used (0: the clouds' history goes by direction alone)
  float cloud_high[4];          // @7888: D654: the middle and the high clouds' kinds and where they begin: x the middle layer 0 small heaps in patches to 1 a grey sheet, y the high layer 0 streaks to 1 a thin veil; z the weather map's g and w its r that the middle and the high layer's cover begin at (their covers: layers.x, moon_dir.w)
  float night_sky[4];           // @7904: D662: the turn from the world (x east, y up, z north; read as zyx) to the stars' frame (X RA 0h, Y RA 6h, Z the north pole): a unit quaternion (cpp/port/celestial.h)
  float night_moon[4];          // @7920: D662: xyz the way of the moon's north on the sky; w 1 the night sky from real data, 0 the old one (NXR_SKY_DEFINES=OLD_NIGHT_SKY)
  float night_face[4];          // @7936: D662: xyz toward the moon's disc (moon_dir is where the night's light comes from: the same while the moon is up); w the share of the disc that is lit
};

WS_BLOCK_ASSERT(sizeof(WsSkyConstants) == 7952, "WsSkyConstants: 7952 bytes (std140)");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, inv) == 0, "WsSkyConstants.inv at 0");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, eye) == 48, "WsSkyConstants.eye at 48");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, to_ndc) == 64, "WsSkyConstants.to_ndc at 64");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, view) == 80, "WsSkyConstants.view at 80");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, sun_dir) == 96, "WsSkyConstants.sun_dir at 96");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, sun_color) == 112, "WsSkyConstants.sun_color at 112");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, moon_dir) == 128, "WsSkyConstants.moon_dir at 128");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, moon_color) == 144, "WsSkyConstants.moon_color at 144");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, moon_light) == 160, "WsSkyConstants.moon_light at 160");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, fog) == 176, "WsSkyConstants.fog at 176");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, zenith) == 192, "WsSkyConstants.zenith at 192");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, horizon) == 208, "WsSkyConstants.horizon at 208");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, mid) == 224, "WsSkyConstants.mid at 224");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud) == 240, "WsSkyConstants.cloud at 240");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, drift) == 256, "WsSkyConstants.drift at 256");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, last) == 272, "WsSkyConstants.last at 272");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, last_to_ndc) == 320, "WsSkyConstants.last_to_ndc at 320");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, misc) == 336, "WsSkyConstants.misc at 336");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, eye_world) == 352, "WsSkyConstants.eye_world at 352");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, fog_a) == 368, "WsSkyConstants.fog_a at 368");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, fog_b) == 384, "WsSkyConstants.fog_b at 384");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, flash) == 400, "WsSkyConstants.flash at 400");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cover_m) == 416, "WsSkyConstants.cover_m at 416");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain) == 560, "WsSkyConstants.rain at 560");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, ssr) == 576, "WsSkyConstants.ssr at 576");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, bolt_box) == 608, "WsSkyConstants.bolt_box at 608");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, bolt_seg) == 624, "WsSkyConstants.bolt_seg at 624");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, gale) == 2928, "WsSkyConstants.gale at 2928");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, storm_a) == 2944, "WsSkyConstants.storm_a at 2944");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, storm_b) == 2960, "WsSkyConstants.storm_b at 2960");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, layers) == 2976, "WsSkyConstants.layers at 2976");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, storm_c) == 2992, "WsSkyConstants.storm_c at 2992");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, ground_w) == 3008, "WsSkyConstants.ground_w at 3008");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, surf) == 3024, "WsSkyConstants.surf at 3024");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, surf_b) == 3040, "WsSkyConstants.surf_b at 3040");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, terr_scale) == 3056, "WsSkyConstants.terr_scale at 3056");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, terr_offset) == 3072, "WsSkyConstants.terr_offset at 3072");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, terr_uv) == 3088, "WsSkyConstants.terr_uv at 3088");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, terr) == 3104, "WsSkyConstants.terr at 3104");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, mass_w) == 3120, "WsSkyConstants.mass_w at 3120");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, mass_b) == 3136, "WsSkyConstants.mass_b at 3136");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wake_seg) == 3152, "WsSkyConstants.wake_seg at 3152");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wake_n) == 3920, "WsSkyConstants.wake_n at 3920");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, ground_f0) == 7040, "WsSkyConstants.ground_f0 at 7040");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, ground_f1) == 7056, "WsSkyConstants.ground_f1 at 7056");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, ground_f2) == 7072, "WsSkyConstants.ground_f2 at 7072");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, shadow_map) == 7088, "WsSkyConstants.shadow_map at 7088");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, phys) == 7104, "WsSkyConstants.phys at 7104");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, frox) == 7120, "WsSkyConstants.frox at 7120");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, frox_eye) == 7136, "WsSkyConstants.frox_eye at 7136");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, frox_m) == 7152, "WsSkyConstants.frox_m at 7152");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, frox_ndc) == 7200, "WsSkyConstants.frox_ndc at 7200");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, frox_jit) == 7216, "WsSkyConstants.frox_jit at 7216");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, sky_cube) == 7232, "WsSkyConstants.sky_cube at 7232");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_light) == 7248, "WsSkyConstants.cloud_light at 7248");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_light_b) == 7264, "WsSkyConstants.cloud_light_b at 7264");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_light_c) == 7280, "WsSkyConstants.cloud_light_c at 7280");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_light_d) == 7296, "WsSkyConstants.cloud_light_d at 7296");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain_cloud) == 7312, "WsSkyConstants.rain_cloud at 7312");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, world_light) == 7328, "WsSkyConstants.world_light at 7328");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, air_a) == 7344, "WsSkyConstants.air_a at 7344");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, air_b) == 7360, "WsSkyConstants.air_b at 7360");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_deck) == 7376, "WsSkyConstants.cloud_deck at 7376");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_kinds) == 7392, "WsSkyConstants.cloud_kinds at 7392");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain_map) == 7408, "WsSkyConstants.rain_map at 7408");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain_map_b) == 7424, "WsSkyConstants.rain_map_b at 7424");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain_map_c) == 7440, "WsSkyConstants.rain_map_c at 7440");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, rain_map_d) == 7456, "WsSkyConstants.rain_map_d at 7456");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wind_map) == 7472, "WsSkyConstants.wind_map at 7472");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wind_b) == 7488, "WsSkyConstants.wind_b at 7488");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wind_c) == 7504, "WsSkyConstants.wind_c at 7504");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, glow) == 7520, "WsSkyConstants.glow at 7520");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, glow_b) == 7536, "WsSkyConstants.glow_b at 7536");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, glow_c) == 7552, "WsSkyConstants.glow_c at 7552");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, snow) == 7568, "WsSkyConstants.snow at 7568");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, snow_b) == 7584, "WsSkyConstants.snow_b at 7584");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, block_a) == 7600, "WsSkyConstants.block_a at 7600");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, block_b) == 7616, "WsSkyConstants.block_b at 7616");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, block_c) == 7632, "WsSkyConstants.block_c at 7632");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, precip_a) == 7744, "WsSkyConstants.precip_a at 7744");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, precip_b) == 7760, "WsSkyConstants.precip_b at 7760");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, precip_c) == 7776, "WsSkyConstants.precip_c at 7776");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, snow_d) == 7792, "WsSkyConstants.snow_d at 7792");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, snow_e) == 7808, "WsSkyConstants.snow_e at 7808");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, snow_f) == 7824, "WsSkyConstants.snow_f at 7824");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wind_fog) == 7840, "WsSkyConstants.wind_fog at 7840");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, wind_fog_b) == 7856, "WsSkyConstants.wind_fog_b at 7856");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_move) == 7872, "WsSkyConstants.cloud_move at 7872");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, cloud_high) == 7888, "WsSkyConstants.cloud_high at 7888");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, night_sky) == 7904, "WsSkyConstants.night_sky at 7904");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, night_moon) == 7920, "WsSkyConstants.night_moon at 7920");
WS_BLOCK_ASSERT(offsetof(WsSkyConstants, night_face) == 7936, "WsSkyConstants.night_face at 7936");

#endif  // WEATHERSPHERE_BLOCKS_SKY_CONSTANTS_H
