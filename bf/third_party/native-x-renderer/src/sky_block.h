// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-WeatherSphere.md.
//
// NativeXRenderer - the sky's constant block (sky.cpp and the extensions that fill parts of it: community_show.cpp,
// night_rooms.cpp).
//
// It is WeatherSphere's WsSkyConstants (weathersphere/blocks/sky_constants.h, generated from its
// spec/blocks/sky_constants.toml). Its extension slots: ext_1 is WeatherSphere's own bolt (the slot's default); with
// NXR_COMMUNITY_EXTENSIONS (CMake, ON by default) ext_2 holds the night rooms' fields and ext_3 the Community Night
// show's, at their places in the block (the GLSL's are the pieces sky.common_block.2 and .3 of
// shaders/night_rooms_ext.glsl and community_show_ext.glsl), each filling its slot exactly (the extensions' files
// assert their offsets). Without them the slots are WeatherSphere's padding (ext_2, ext_3), the block the same size.
#pragma once

#if NXR_COMMUNITY_EXTENSIONS
#define WS_SKY_CONSTANTS_EXT_2 float rooms[192][4]; float room_info[4]; float room_depth[4];  // D222: the rooms lit at night (night_rooms.cpp)
#define WS_SKY_CONSTANTS_EXT_3 float disco[4], disco_b[4]; float show_a[4], show_b[4], show_c[4], show_d[4];  // Community Night 1, Wake Island's show (community_show.cpp)
#endif
#include "weathersphere/blocks/sky_constants.h"

namespace native_x_renderer {

// The block itself: WeatherSphere's, with this renderer's fields in its extension slots (above, before the include).
struct SkyConstantBlock : ::WsSkyConstants {};

}  // namespace native_x_renderer
