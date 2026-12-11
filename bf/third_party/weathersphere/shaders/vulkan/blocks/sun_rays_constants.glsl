// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// Generated from spec/blocks/sun_rays_constants.toml by tools/ws_spec.py: do not edit.
// The SunRaysConstants block (std140, 128 bytes) - The screen-space sun rays' constants (mask, smear and composite passes).

layout(std140, set = 0, binding = 0) uniform SunRaysConstants {
  vec4 view;      // the view in the colour: width, height; the half size textures: width, height
  vec4 color_uv;  // the view's share of the colour texture (xy); 1 with the world's depth (z); what is shown (w)
  vec4 depth_uv;  // the view's share of the view's depth texture (xy) and of the world's (zw)
  vec4 sun;       // the sun in the view, 0 to 1 (xy); the strength (z); the view's width over its height (w)
  vec4 mask;      // a texel's light at most this many times its blue part (x); the light's own disc's radius, a share
                  // of the height, over which little is added (y; 0 none); the sun's glow's radius likewise (z)
  vec4 smear;     // this pass's share of the way to the sun (x), its fade per tap (y), the longest ray, a share of
                  // the height (z), the whole smear's share of the way (w)
  vec4 tint;      // the rays' colour (rgb); how much of them shows over what is at the eye (w)
  vec4 flare;     // D282: the lens's flare: its strength (x; 0 none); D284: the sun's disc's brightness (y; 0 not known)
};
