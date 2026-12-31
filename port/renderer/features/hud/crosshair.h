// The crosshair left out of the HUD while the player aims with a launcher or over an iron sight, but not the hit marker
// (docs/r2d/hud.md). NativeXRenderer 0.4.8.12's rule (draw.cpp, HideCrosshair; MIT, Copyright (c) 2026 Gustavo
// Garcia), written again. test/ checks it against its own text.
#pragma once
#include <cstdint>

namespace bf::render::features::hud {

// The sheet of the game's crosshairs and gunsights: 256 x 256, guest format 8 8 8 8.
constexpr bool is_crosshair_sheet(uint32_t width, uint32_t height, uint32_t format) {
  return width == 256 && height == 256 && format == 6;
}

// Whether a draw from that sheet is the hit marker (the sheet's sprite at 180, 2, of 32 x 32 pixels). `vertices`: what
// its first vertex stream holds, big endian, `size` bytes of it readable, `stride_words` words a vertex, `count` of
// them. `registers`: the vertex shader's 256 float constants, of which c11 and c12 place the quad on the sheet.
bool is_hit_marker(const uint8_t* vertices, uint64_t size, uint32_t stride_words, uint32_t count,
                   const float* registers);

}  // namespace bf::render::features::hud
