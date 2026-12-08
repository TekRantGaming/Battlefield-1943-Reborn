// NativeXRenderer - the night rooms (D222; TekRantGaming and contributors, see LICENSE, MIT): the buildings' rooms lit
// brighter at night in the fog pass, drawn inside WeatherSphere's sky as one of its extensions (ws::Extension,
// weathersphere/extension.h). Its constant slot: the sky block's ext_2 (rooms, room_info, room_depth; sky_block.h);
// its GLSL: shaders/night_rooms_ext.glsl (at WeatherSphere's //@ext points). Built with NXR_COMMUNITY_EXTENSIONS
// (CMake, ON by default); without it no rooms are lit (Sky::Inputs's rooms are not read).
#pragma once

namespace ws {
class Extension;
}

namespace native_x_renderer {

// The rooms as a WeatherSphere extension (registered by sky.cpp's SkyExtensions).
ws::Extension* NightRoomsExtension();

}  // namespace native_x_renderer
