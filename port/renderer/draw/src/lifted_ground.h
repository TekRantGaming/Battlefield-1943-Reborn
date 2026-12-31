// The large map lifts Iwo Jima to the sea of the others, and with it the heights in the island's ground shaders
// (port/reborn/include/bf/reborn/game/large_shaders.h). In 30 of them an instruction changes, so their hash is another one
// and the lists that know a shader by its hash (the ground's, the outdoor light's, the shadows') would not know them: at
// night the island's ground stayed lit as by day. This leads from the changed program's hash to the game's own.
// {the changed program, the game's own}, sorted. It is made again when large_shaders.h or the island's lift changes.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>

namespace bf::render::draw {

struct LiftedGround {
  uint64_t hash, own;
};

inline constexpr LiftedGround kLiftedGround[] = {
#include "lifted_ground.inc"
};

inline uint64_t own_program(uint64_t hash) {
  const LiftedGround* const end = std::end(kLiftedGround);
  const LiftedGround* const it = std::lower_bound(std::begin(kLiftedGround), end, hash,
                                                  [](const LiftedGround& e, uint64_t h) { return e.hash < h; });
  return it != end && it->hash == hash ? it->own : hash;
}

}  // namespace bf::render::draw
