// The draws that are moved in the view (../view_moves.h), in the game: a hook on the draws' constants, on only while
// Reborn asks for a move. BF_FEATURES_MOVES=0 leaves it out.
//
// A pass that draws such a draw again from the game's own constants puts the same change in (put_moved). One that
// compares a draw's constants with those of the last frame leaves it alone.
#pragma once
#include <cstdint>
#include <cstring>

#include "../../../draw/src/host_draw.h"
#include "../view_moves.h"

namespace bf::render::features::motion {

// The change written into a draw's vertex constants.
inline void put_moved(const MovedDraw& moved, draw::DrawConstants& c) {
  if (!moved.moved() || c.stage != 0) return;
  for (uint32_t i = 0; i < 4; ++i) {
    if (float* const to = c.at(uint32_t(moved.camera) + i)) std::memcpy(to, moved.camera_rows + 4 * i, 16);
  }
  for (uint32_t i = 0; i < 3 && moved.world != kNoRegister; ++i) {
    if (float* const to = c.at(uint32_t(moved.world) + i)) std::memcpy(to, moved.world_rows + 4 * i, 16);
  }
}

}  // namespace bf::render::features::motion

// The change of the draw that was recorded last. Null: it was drawn where the game has it.
const bf::render::features::motion::MovedDraw* bf_features_moves_last();
