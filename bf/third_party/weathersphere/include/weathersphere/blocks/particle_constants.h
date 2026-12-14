// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// Generated from spec/blocks/particle_constants.toml by tools/ws_spec.py: do not edit.
//
// WsParticleConstants - The weather particles' constants (the simulation and the draw).
// It fills the GLSL block ParticleConstants (std140, 3968 bytes: shaders/vulkan/blocks/particle_constants.glsl). C or C++.
#ifndef WEATHERSPHERE_BLOCKS_PARTICLE_CONSTANTS_H
#define WEATHERSPHERE_BLOCKS_PARTICLE_CONSTANTS_H

#include <stddef.h>
#include <stdint.h>

#ifndef WS_BLOCK_ASSERT
#ifdef __cplusplus
#define WS_BLOCK_ASSERT(c, m) static_assert(c, m)
#else
#define WS_BLOCK_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif

typedef struct WsParticleConstants WsParticleConstants;
struct WsParticleConstants {
  float view_proj[4][4];        // @0, GLSL p_view_proj: the view projection, column by column
  float eye[4];                 // @64, GLSL p_eye: the eye (xyz, world), the world's clock (w, s)
  float right[4];               // @80, GLSL p_right: the view's right (xyz), the step (w, s)
  float up[4];                  // @96, GLSL p_up: the view's up (xyz), how many slots in all (w)
  float sun[4];                 // @112, GLSL p_sun: toward the sun (xyz), the cloud base's height (w, m; a bolt is hidden above it)
  float sun_color[4];           // @128, GLSL p_sun_color: the sun's light (rgb), D468: the scene depth's collisions (w: +1 the bubbles' drops and flakes end where they cross what the view shows near the eye; +2 D469: a streak drawn between its two ends as the view shows them, a round drop end on; +4 D471: an eave's drips from its lip as the view shows it, none off a tall side; +8 D472: a bolt turned about its own world axis at each end, hidden by the scene each pixel, dimmed by the fog; +16 D475: no drips from fences, trees, palms or the undergrowth, the surface mask's alpha; +32 D476: an eave's drip from the edge the view shows, 5 cm out past it, under its lip; +64 D478: each sprite only its own cell, a wet spot not fogged grey; +128 D480: rain, drips, streams and droplets as clear water bending the scene copy; +256 D483: a crown stands on the surface, up the world's, turned to the eye about it only; +512 D484: the crowns, eave splashes and puddle jets as clear water too; +1024 D487: that clear water with no bending, the scene copy not sampled; +2048 D492: the snow's flakes lit and faded as measured)
  float ambient[4];             // @144, GLSL p_ambient: the sky's light (rgb), D466: the sea's height (w, m; -1e9 none: what drips over it lands there)
  float fog[4];                 // @160, GLSL p_fog: the fog's colour (rgb), its density (w, 1/m)
  float wind[4];                // @176, GLSL p_wind: the wind (xyz, m/s), the curl field's clock (w)
  float screen[4];              // @192, GLSL p_screen: the view's width and height (px), the depth's scale (metres = z / depth), emitters
  float screen_uv[4];           // @208, GLSL p_screen_uv: the view's share of the depth texture (xy) and of the scene copy (zw)
  uint32_t e_slots[16][4];      // @224: each emitter's first slot, its slots, where this step's spawns start, how many
  float e_life[16][4];          // @480: life min, max (s; 0 no age limit), mass min, max
  float e_size[16][4];          // @736: size min, max (m), alpha min, max
  float e_vel[16][4];           // @992: upward speed min, max (m/s), sideways spread (m/s), the share of the wind it drifts with
  float e_force[16][4];         // @1248: gravity (m/s^2, down), drag (1/s), curl noise (m/s^2), top speed (m/s; 0 none)
  float e_shape[16][4];         // @1504: streak: length base, random min, max (in sizes), the speed of full stretch (m/s; 0 a billboard)
  float e_grow[16][4];          // @1760: size at birth, at death (times), fade in, fade out (shares of life)
  float e_look[16][4];          // @2016: flipbook columns, rows, frames (0 a random cell), texture layer; a bolt: its colour (rgb)
  float e_spawn[16][4];         // @2272: spawn shape (0 a box round the eye, 1 points); box: half width, top, depth below the eye; points: first, count, the hot share of them (half the spawns pick from that share; 0 none)
  float e_spawn2[16][4];        // @2528: spawn jitter (m), offset along the point's normal (m), kill (0 age, 1 height, 2 either), blend (0 alpha, 1 add, 2 refraction, 3 a lightning bolt: added, hanging from its point along the point's normal, its brightness the measured curve cubed)
  float e_draw[16][4];          // @2784: cull distance (m), soft depth fade (m), width (sizes), lit (0 unlit, 1 sun and sky)
  float w_block_a[4];           // @3040: the blocker map: xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read
  float w_block_b[4];           // @3056: the blocker map: xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
  float w_block_c[4];           // @3072: the blocker map: x its lowest height, y its height range (m); z 1 with the puddles' mask; w unused
  float w_terr_scale[4];        // @3088: the terrain: world = (grid.x, height, grid.y) * scale + offset (xyz), unused (w)
  float w_terr_offset[4];       // @3104: the terrain's offset (xyz), unused (w)
  float w_terr_uv[4];           // @3120: the terrain: uv = grid * uv.xy + uv.zw
  float w_terr[4];              // @3136: the terrain: x its heightmap's size, y how its texels are read, z 1 with one; w unused
  float w_weather[4];           // @3152: the weather here: x the rain falling (0 to 1), y the snow falling (0 to 1), z the ground's soaking (0 to 1), w the gust's factor on the wind (1 steady)
  float w_drift[4];             // @3168: the measured drift (AtmosphereKit runtime.md 13): xyz the wind's way times (W / 10)^1.5 (W the 0 to 10 wind, gusts in), w the wind's speed (m/s, gusts in)
  float e_bubble[16][4];        // @3184: a bubble emitter (e_spawn.x 2 or 4): the box's half width round the eye (m), its top over the eye, its bottom under it (m), the drift's full speed (m/s: times w_drift); D446: on a landing emitter (e_spawn.x 3) w 1 lights its splashes white by the sky (2: D454, small, hard-edged and white under the scene's light); x its ring's final diameter at most (m; from half that), y its life at most (s; from 0.6 of that), z 1 a ring where it lands (2 only on a puddle; 0 none)
  float e_fade[16][4];          // @3440: near fade start, end (m from the eye; 0 0 none), what it dies on (1 the terrain, +2 cover: the blocker map), the quad (0 facing the eye or a streak, 1 lying flat, facing up)
  float e_motion[16][4];        // @3696: the share of its slots shown (0 to 1), flutter (m/s), flutter's rate (Hz), the curl noise's scale (1/m; 0: 0.5)
  float snow_fog[4];            // @3952, GLSL p_snow_fog: D502: the reference data's Ambient Fog Color (its dark value, measured: midday 0.084 0.032 0.021, night 0.0030 0.0039 0.0070; between them by the night's share), exposed as the scene is (rgb); w: +1 D506 no particle over the first person weapon, +2 D511 the flakes thinned to the measured counts by distance and stretched 0.020 s, +4 D538 every flake the measured 1.5 to 4 times the luminance behind it and stretched 0.020 s, +8 D540 each flake's core opaque (its alpha 1, not the 0.05 to 0.15 ramp), white at least as the sky's light makes it, +16 D546 that core the measured x1.33 the luminance behind it (no floor)
};

WS_BLOCK_ASSERT(sizeof(WsParticleConstants) == 3968, "WsParticleConstants: 3968 bytes (std140)");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, view_proj) == 0, "WsParticleConstants.view_proj at 0");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, eye) == 64, "WsParticleConstants.eye at 64");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, right) == 80, "WsParticleConstants.right at 80");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, up) == 96, "WsParticleConstants.up at 96");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, sun) == 112, "WsParticleConstants.sun at 112");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, sun_color) == 128, "WsParticleConstants.sun_color at 128");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, ambient) == 144, "WsParticleConstants.ambient at 144");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, fog) == 160, "WsParticleConstants.fog at 160");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, wind) == 176, "WsParticleConstants.wind at 176");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, screen) == 192, "WsParticleConstants.screen at 192");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, screen_uv) == 208, "WsParticleConstants.screen_uv at 208");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_slots) == 224, "WsParticleConstants.e_slots at 224");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_life) == 480, "WsParticleConstants.e_life at 480");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_size) == 736, "WsParticleConstants.e_size at 736");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_vel) == 992, "WsParticleConstants.e_vel at 992");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_force) == 1248, "WsParticleConstants.e_force at 1248");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_shape) == 1504, "WsParticleConstants.e_shape at 1504");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_grow) == 1760, "WsParticleConstants.e_grow at 1760");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_look) == 2016, "WsParticleConstants.e_look at 2016");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_spawn) == 2272, "WsParticleConstants.e_spawn at 2272");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_spawn2) == 2528, "WsParticleConstants.e_spawn2 at 2528");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_draw) == 2784, "WsParticleConstants.e_draw at 2784");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_block_a) == 3040, "WsParticleConstants.w_block_a at 3040");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_block_b) == 3056, "WsParticleConstants.w_block_b at 3056");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_block_c) == 3072, "WsParticleConstants.w_block_c at 3072");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_terr_scale) == 3088, "WsParticleConstants.w_terr_scale at 3088");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_terr_offset) == 3104, "WsParticleConstants.w_terr_offset at 3104");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_terr_uv) == 3120, "WsParticleConstants.w_terr_uv at 3120");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_terr) == 3136, "WsParticleConstants.w_terr at 3136");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_weather) == 3152, "WsParticleConstants.w_weather at 3152");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, w_drift) == 3168, "WsParticleConstants.w_drift at 3168");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_bubble) == 3184, "WsParticleConstants.e_bubble at 3184");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_fade) == 3440, "WsParticleConstants.e_fade at 3440");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, e_motion) == 3696, "WsParticleConstants.e_motion at 3696");
WS_BLOCK_ASSERT(offsetof(WsParticleConstants, snow_fog) == 3952, "WsParticleConstants.snow_fog at 3952");

#endif  // WEATHERSPHERE_BLOCKS_PARTICLE_CONSTANTS_H
