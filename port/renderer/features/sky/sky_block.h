// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and its NOTICE.
//
// The sky's constant block (sky.cpp and the extensions that fill parts of it: community_show.cpp, ../night/night_rooms.cpp).
//
// It is WeatherSphere's WsSkyConstants (weathersphere/blocks/sky_constants.h, generated from its
// spec/blocks/sky_constants.toml). Its extension slots: ext_1 is WeatherSphere's own bolt (the slot's default), ext_2
// holds the night rooms' fields and ext_3 the Community Night show's, at their places in the block, each filling its
// slot exactly (the extensions' files assert their offsets).
#pragma once

#define WS_SKY_CONSTANTS_EXT_2 float rooms[192][4]; float room_info[4]; float room_depth[4];  // D222: the rooms lit at night (night_rooms.cpp)
#define WS_SKY_CONSTANTS_EXT_3 float disco[4], disco_b[4]; float show_a[4], show_b[4], show_c[4], show_d[4];  // Community Night 1, Wake Island's show (community_show.cpp)
#include "weathersphere/blocks/sky_constants.h"

namespace bf::render::weather {

// The block itself: WeatherSphere's, with this renderer's fields in its extension slots (above, before the include).
struct SkyConstantBlock : ::WsSkyConstants {};

}  // namespace bf::render::weather
