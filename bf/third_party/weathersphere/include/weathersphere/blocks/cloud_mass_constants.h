// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// Generated from spec/blocks/cloud_mass_constants.toml by tools/ws_spec.py: do not edit.
//
// WsCloudMassConstants - The clouds' mass as particles: the grid's step constants.
// It fills the GLSL block CloudMassConstants (std140, 112 bytes: shaders/vulkan/blocks/cloud_mass_constants.glsl). C or C++.
#ifndef WEATHERSPHERE_BLOCKS_CLOUD_MASS_CONSTANTS_H
#define WEATHERSPHERE_BLOCKS_CLOUD_MASS_CONSTANTS_H

#include <stddef.h>
#include <stdint.h>

#ifndef WS_BLOCK_ASSERT
#ifdef __cplusplus
#define WS_BLOCK_ASSERT(c, m) static_assert(c, m)
#else
#define WS_BLOCK_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif

typedef struct WsCloudMassConstants WsCloudMassConstants;
struct WsCloudMassConstants {
  float now[4];                 // @0, GLSL c_now: the grid's place: its first cell's corner (x, z), its size (m), the step's dt
  float last[4];                // @16, GLSL c_last: its place at the last step (x, z), the step's number, how much of this step's count the mass takes
  float wind[4];                // @32, GLSL c_wind: the clouds' wind (x, z; m/s), how many tracers, the count a cell holds on average (times 256)
  float map[4];                 // @48, GLSL c_map: the weather map: its drift (x, y; the clouds' units), cloud units a metre, 1 / its size
  float storm[4];               // @64, GLSL c_storm: a storm: its centre (x, z), its rain shield's radius, its strength
  float grid[4];                // @80, GLSL c_grid: the cells each way, the match's clock (s), a square's size (m), squares each way
  float eye[4];                 // @96, GLSL c_eye: the storm's eye's radius
};

WS_BLOCK_ASSERT(sizeof(WsCloudMassConstants) == 112, "WsCloudMassConstants: 112 bytes (std140)");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, now) == 0, "WsCloudMassConstants.now at 0");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, last) == 16, "WsCloudMassConstants.last at 16");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, wind) == 32, "WsCloudMassConstants.wind at 32");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, map) == 48, "WsCloudMassConstants.map at 48");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, storm) == 64, "WsCloudMassConstants.storm at 64");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, grid) == 80, "WsCloudMassConstants.grid at 80");
WS_BLOCK_ASSERT(offsetof(WsCloudMassConstants, eye) == 96, "WsCloudMassConstants.eye at 96");

#endif  // WEATHERSPHERE_BLOCKS_CLOUD_MASS_CONSTANTS_H
