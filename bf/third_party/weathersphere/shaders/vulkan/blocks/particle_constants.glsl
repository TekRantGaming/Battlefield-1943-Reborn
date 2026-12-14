// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// Generated from spec/blocks/particle_constants.toml by tools/ws_spec.py: do not edit.
// The ParticleConstants block (std140, 3968 bytes) - The weather particles' constants (the simulation and the draw).

layout(std140, set = 0, binding = 0) uniform ParticleConstants {
  vec4 p_view_proj[4];    // the view projection, column by column
  vec4 p_eye;             // the eye (xyz, world), the world's clock (w, s)
  vec4 p_right;           // the view's right (xyz), the step (w, s)
  vec4 p_up;              // the view's up (xyz), how many slots in all (w)
  vec4 p_sun;             // toward the sun (xyz), the cloud base's height (w, m; a bolt is hidden above it)
  vec4 p_sun_color;       // the sun's light (rgb), D468: the scene depth's collisions (w: +1 the bubbles' drops and flakes end where they cross what the view shows near the eye; +2 D469: a streak drawn between its two ends as the view shows them, a round drop end on; +4 D471: an eave's drips from its lip as the view shows it, none off a tall side; +8 D472: a bolt turned about its own world axis at each end, hidden by the scene each pixel, dimmed by the fog; +16 D475: no drips from fences, trees, palms or the undergrowth, the surface mask's alpha; +32 D476: an eave's drip from the edge the view shows, 5 cm out past it, under its lip; +64 D478: each sprite only its own cell, a wet spot not fogged grey; +128 D480: rain, drips, streams and droplets as clear water bending the scene copy; +256 D483: a crown stands on the surface, up the world's, turned to the eye about it only; +512 D484: the crowns, eave splashes and puddle jets as clear water too; +1024 D487: that clear water with no bending, the scene copy not sampled; +2048 D492: the snow's flakes lit and faded as measured)
  vec4 p_ambient;         // the sky's light (rgb), D466: the sea's height (w, m; -1e9 none: what drips over it lands there)
  vec4 p_fog;             // the fog's colour (rgb), its density (w, 1/m)
  vec4 p_wind;            // the wind (xyz, m/s), the curl field's clock (w)
  vec4 p_screen;          // the view's width and height (px), the depth's scale (metres = z / depth), emitters
  vec4 p_screen_uv;       // the view's share of the depth texture (xy) and of the scene copy (zw)
  uvec4 e_slots[16];      // each emitter's first slot, its slots, where this step's spawns start, how many
  vec4 e_life[16];        // life min, max (s; 0 no age limit), mass min, max
  vec4 e_size[16];        // size min, max (m), alpha min, max
  vec4 e_vel[16];         // upward speed min, max (m/s), sideways spread (m/s), the share of the wind it drifts with
  vec4 e_force[16];       // gravity (m/s^2, down), drag (1/s), curl noise (m/s^2), top speed (m/s; 0 none)
  vec4 e_shape[16];       // streak: length base, random min, max (in sizes), the speed of full stretch (m/s; 0 a billboard)
  vec4 e_grow[16];        // size at birth, at death (times), fade in, fade out (shares of life)
  vec4 e_look[16];        // flipbook columns, rows, frames (0 a random cell), texture layer; a bolt: its colour (rgb)
  vec4 e_spawn[16];       // spawn shape (0 a box round the eye, 1 points); box: half width, top, depth below the eye;
                          // points: first, count, the hot share of them (half the spawns pick from that share; 0 none)
  vec4 e_spawn2[16];      // spawn jitter (m), offset along the point's normal (m), kill (0 age, 1 height, 2 either), blend (0 alpha, 1 add, 2 refraction, 3 a lightning bolt: added,
                          // hanging from its point along the point's normal, its brightness the measured curve cubed)
  vec4 e_draw[16];        // cull distance (m), soft depth fade (m), width (sizes), lit (0 unlit, 1 sun and sky)
  vec4 w_block_a;         // the blocker map: xy the lean it is seen along (x, z a metre of fall), z the height the lean is from, w 1: read
  vec4 w_block_b;         // the blocker map: xy its middle (the leaned world x and z), z a texel's width (m), w its size (texels)
  vec4 w_block_c;         // the blocker map: x its lowest height, y its height range (m); z 1 with the puddles' mask; w unused
  vec4 w_terr_scale;      // the terrain: world = (grid.x, height, grid.y) * scale + offset (xyz), unused (w)
  vec4 w_terr_offset;     // the terrain's offset (xyz), unused (w)
  vec4 w_terr_uv;         // the terrain: uv = grid * uv.xy + uv.zw
  vec4 w_terr;            // the terrain: x its heightmap's size, y how its texels are read, z 1 with one; w unused
  vec4 w_weather;         // the weather here: x the rain falling (0 to 1), y the snow falling (0 to 1), z the ground's soaking (0 to 1), w the gust's factor on the wind (1 steady)
  vec4 w_drift;           // the measured drift (AtmosphereKit runtime.md 13): xyz the wind's way times (W / 10)^1.5 (W the 0 to 10 wind, gusts in), w the wind's speed (m/s, gusts in)
  vec4 e_bubble[16];      // a bubble emitter (e_spawn.x 2 or 4): the box's half width round the eye (m), its top over the eye, its bottom under it (m), the drift's full speed (m/s: times w_drift); D446: on a landing emitter (e_spawn.x 3) w 1 lights its splashes white by the sky (2: D454, small, hard-edged and white under the scene's light); x its ring's final diameter at most (m; from half that), y its life at most (s; from 0.6 of that), z 1 a ring where it lands (2 only on a puddle; 0 none)
  vec4 e_fade[16];        // near fade start, end (m from the eye; 0 0 none), what it dies on (1 the terrain, +2 cover: the blocker map), the quad (0 facing the eye or a streak, 1 lying flat, facing up)
  vec4 e_motion[16];      // the share of its slots shown (0 to 1), flutter (m/s), flutter's rate (Hz), the curl noise's scale (1/m; 0: 0.5)
  vec4 p_snow_fog;        // D502: the reference data's Ambient Fog Color (its dark value, measured: midday 0.084 0.032 0.021, night 0.0030 0.0039 0.0070; between them by the night's share), exposed as the scene is (rgb); w: +1 D506 no particle over the first person weapon, +2 D511 the flakes thinned to the measured counts by distance and stretched 0.020 s, +4 D538 every flake the measured 1.5 to 4 times the luminance behind it and stretched 0.020 s, +8 D540 each flake's core opaque (its alpha 1, not the 0.05 to 0.15 ramp), white at least as the sky's light makes it, +16 D546 that core the measured x1.33 the luminance behind it (no floor)
};
