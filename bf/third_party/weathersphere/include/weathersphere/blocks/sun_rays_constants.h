// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// Generated from spec/blocks/sun_rays_constants.toml by tools/ws_spec.py: do not edit.
//
// WsSunRaysConstants - The screen-space sun rays' constants (mask, smear and composite passes).
// It fills the GLSL block SunRaysConstants (std140, 128 bytes: shaders/vulkan/blocks/sun_rays_constants.glsl). C or C++.
#ifndef WEATHERSPHERE_BLOCKS_SUN_RAYS_CONSTANTS_H
#define WEATHERSPHERE_BLOCKS_SUN_RAYS_CONSTANTS_H

#include <stddef.h>
#include <stdint.h>

#ifndef WS_BLOCK_ASSERT
#ifdef __cplusplus
#define WS_BLOCK_ASSERT(c, m) static_assert(c, m)
#else
#define WS_BLOCK_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif

typedef struct WsSunRaysConstants WsSunRaysConstants;
struct WsSunRaysConstants {
  float view[4];                // @0: the view in the colour: width, height; the half size textures: width, height
  float color_uv[4];            // @16: the view's share of the colour texture (xy); 1 with the world's depth (z); what is shown (w)
  float depth_uv[4];            // @32: the view's share of the view's depth texture (xy) and of the world's (zw)
  float sun[4];                 // @48: the sun in the view, 0 to 1 (xy); the strength (z); the view's width over its height (w)
  float mask[4];                // @64: a texel's light at most this many times its blue part (x); the light's own disc's radius, a share of the height, over which little is added (y; 0 none); the sun's glow's radius likewise (z)
  float smear[4];               // @80: this pass's share of the way to the sun (x), its fade per tap (y), the longest ray, a share of the height (z), the whole smear's share of the way (w)
  float tint[4];                // @96: the rays' colour (rgb); how much of them shows over what is at the eye (w)
  float flare[4];               // @112: D282: the lens's flare: its strength (x; 0 none); D284: the sun's disc's brightness (y; 0 not known)
};

WS_BLOCK_ASSERT(sizeof(WsSunRaysConstants) == 128, "WsSunRaysConstants: 128 bytes (std140)");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, view) == 0, "WsSunRaysConstants.view at 0");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, color_uv) == 16, "WsSunRaysConstants.color_uv at 16");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, depth_uv) == 32, "WsSunRaysConstants.depth_uv at 32");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, sun) == 48, "WsSunRaysConstants.sun at 48");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, mask) == 64, "WsSunRaysConstants.mask at 64");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, smear) == 80, "WsSunRaysConstants.smear at 80");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, tint) == 96, "WsSunRaysConstants.tint at 96");
WS_BLOCK_ASSERT(offsetof(WsSunRaysConstants, flare) == 112, "WsSunRaysConstants.flare at 112");

#endif  // WEATHERSPHERE_BLOCKS_SUN_RAYS_CONSTANTS_H
