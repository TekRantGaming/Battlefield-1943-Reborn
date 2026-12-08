// NativeXRenderer - Community Night 1 and Wake Island's show (TekRantGaming and contributors, 3 and 4 Dec 2026; see
// LICENSE, MIT), drawn inside WeatherSphere's sky as one of its extensions (ws::Extension, weathersphere/extension.h):
// the sky's palette, the clouds' and the lightning's colours to the beat, the neon80s theme, and the show's
// searchlights, lasers and mirror ball in the fog pass. Its constant slot: the sky block's ext_3 (disco, disco_b,
// show_a to show_d; sky_block.h); its GLSL: shaders/community_show_ext.glsl (at WeatherSphere's //@ext points) and
// shaders/community_show.glsl (the fog pass's functions, composed at run time). Built with NXR_COMMUNITY_EXTENSIONS
// (CMake, ON by default); without it SetSkyDisco does nothing and DiscoNow answers no show (sky.cpp).
#pragma once

namespace ws {
class Extension;
}

namespace native_x_renderer {

// The show as a WeatherSphere extension (registered by sky.cpp's SkyExtensions).
ws::Extension* CommunityShowExtension();

}  // namespace native_x_renderer
