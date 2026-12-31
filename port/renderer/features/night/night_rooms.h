// The night rooms (D222; TekRantGaming and contributors), from NativeXRenderer (MIT, Copyright (c) 2026 Gustavo Garcia;
// LICENSE-NativeXRenderer), 0.4.8.12: the buildings' rooms lit brighter at night in the fog pass, drawn inside
// WeatherSphere's sky as one of its extensions (ws::Extension, weathersphere/extension.h). Its constant slot: the sky
// block's ext_2 (rooms, room_info, room_depth; sky_block.h); its GLSL: NativeXRenderer's shaders/night_rooms_ext.glsl,
// put in place by ../weather/shaders.py.
#pragma once

namespace ws {
class Extension;
}

namespace bf::render::weather {

// The rooms as a WeatherSphere extension (registered by sky.cpp's SkyExtensions).
ws::Extension* NightRoomsExtension();

}  // namespace bf::render::weather
