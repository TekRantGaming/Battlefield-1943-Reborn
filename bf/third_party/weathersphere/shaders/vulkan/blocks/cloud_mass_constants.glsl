// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// Generated from spec/blocks/cloud_mass_constants.toml by tools/ws_spec.py: do not edit.
// The CloudMassConstants block (std140, 112 bytes) - The clouds' mass as particles: the grid's step constants.

layout(std140, set = 0, binding = 0) uniform CloudMassConstants {
  vec4 c_now, c_last, c_wind, c_map, c_storm, c_grid, c_eye;
};
