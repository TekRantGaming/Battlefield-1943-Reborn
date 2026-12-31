// The fetch that asks which tile of a larger texture a square of the ground has.
//
// The ground's burnt marks lie in tiles, 64 texels or so to a square of the ground's grid, and a small texture says for
// each square which tile it has. The ground's pixel shaders read a point P of it as
//
//   tile = the small texture at P
//   mark = the tiles at (tile + fraction(P x squares) x a + b) x c
//
// The fraction knows where the next square begins to the last bit. The fetch does not: a card rounds a coordinate to
// 1/256 of a texel, and the translator adds kRoundingOffset. So a strip in front of each square's edge took the next
// square's tile with its own place in it, and stood there as a line without the mark: 11 cm wide where a square is 32 m.
// This finds the first fetch, and the translation reads the middle of the texel that the fraction means (fetch.cpp,
// TranslatorConfig::exact_tiles). Standard C++20 only.
#pragma once

#include <cstdint>
#include <vector>

#include "analyze.h"

namespace bf_shaders::translate {

// The places in the program of the fetches that are read so, in order. A pixel shader is read straight through, as if
// everything in it happened once: some of the ground's have all of this behind a condition.
std::vector<uint32_t> FindTileIndexFetches(const Program& program);

}  // namespace bf_shaders::translate
