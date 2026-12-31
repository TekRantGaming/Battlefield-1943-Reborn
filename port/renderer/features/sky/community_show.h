// Community Night 1 and Wake Island's show (TekRantGaming and contributors, 3 and 4 Dec 2026), from NativeXRenderer (MIT,
// Copyright (c) 2026 Gustavo Garcia; LICENSE-NativeXRenderer), 0.4.8.12: drawn inside WeatherSphere's sky as one of its
// extensions (ws::Extension, weathersphere/extension.h): the sky's palette, the clouds' and the lightning's colours to
// the beat, the neon80s theme, and the show's searchlights, lasers and mirror ball in the fog pass. Its constant slot:
// the sky block's ext_3 (disco, disco_b, show_a to show_d; sky_block.h); its GLSL: NativeXRenderer's
// shaders/community_show_ext.glsl and community_show.glsl, put in place by ../weather/shaders.py.
#pragma once

namespace ws {
class Extension;
}

namespace bf::render::weather {

// The show as a WeatherSphere extension (registered by sky.cpp's SkyExtensions).
ws::Extension* CommunityShowExtension();

}  // namespace bf::render::weather
