// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/particles/bindings.glsl: the weather particles' storage (backends/diligent/particles.cpp).
// A particle is four vec4: (position, age), (velocity, life; life <= 0 never spawned), (size, alpha, mass, seed),
// (the height it dies under, its streak's random length, its emitter, unused). A point is two vec4: (position, the
// height a drip from it dies under), (the surface's normal, unused).
// The simulation also reads the world round the eye (D434): the terrain's heightmap, the blocker map (the rain's and
// the snow's cover: what stands over a place along their way) and the puddles' breakup noise (D433's).

#ifdef PT_DRAW
layout(std430, set = 0, binding = 1) readonly buffer Particles { vec4 g_particles[]; };
#else
layout(std430, set = 0, binding = 1) buffer Particles { vec4 g_particles[]; };
layout(std430, set = 0, binding = 2) buffer Points { vec4 g_points[]; };
layout(set = 0, binding = 6) uniform sampler2DArray g_height;
layout(set = 0, binding = 7) uniform sampler2D g_block;
layout(set = 0, binding = 8) uniform sampler2D g_puddle_noise;
// D446: the drops' rings, where a landing emitter that rings (e_bubble.y > 0: the puddles' splashes) was born: 256 x 256
// cells of 12.5 cm round the world (by world x and z, wrapped: the same place the same cell whatever the eye does), each
// the last one born there: (x, z, its clock (p_eye.w mod 4096 s), its final diameter in mm (whole) + its life (s)).
layout(std430, set = 0, binding = 9) buffer RainRings { vec4 g_rain_rings[]; };
// D467, D468: the view's depth (as the draw's g_depth: metres = p_screen.z / depth, 0 the sky): where the openings'
// edges are (their drips) and what the bubbles' drops and flakes cross near the eye.
layout(set = 0, binding = 10) uniform sampler2D g_sim_depth;
// D475: the host's surface weather mask, pixel for pixel with the view's depth: its alpha where a fence, a tree, a palm
// or the undergrowth is the nearest thing (no run-off drips from them). A blank 1 x 1 without it.
layout(set = 0, binding = 11) uniform sampler2D g_sim_surface;
// D489: the world's depth before the first person weapon's draws cleared the view's (the host's copy, the same scale;
// the view's depth again without it): the nearer of the two is what is seen.
layout(set = 0, binding = 12) uniform sampler2D g_sim_world_depth;
#endif
