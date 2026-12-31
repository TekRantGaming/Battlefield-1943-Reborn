// What the test asks of NativeXRenderer's own rules (nxr_hud.cc).
#pragma once
#include <cstdint>

#include "hud_place.h"

namespace reference {

using namespace bf::render::features::hud;

// The places the game projected, in the order it noted them. Both sides look here.
struct Marker {
  float x, y;
};
void set_markers(const Marker* markers, uint32_t count);
bool find_marker(double x, double y, double radius, double* marker_x, bool newest);

struct Result {
  Place place;
  Placed placed;
};
void reset();
// One draw as NativeXRenderer places it. `indexed`: the draw came with indices, so it has two copies.
Result place(const Draw& draw, const Settings& settings, const Target& target, const GuestRect& viewport,
             const GuestRect& scissor, bool indexed);
void end_frame(bool game_menu);
bool menu();
bool scope();
// Whether the draw is left out while the crosshair is hidden.
bool crosshair_drawn(const uint8_t* vertices, uint32_t stride_words, uint32_t count, const float* registers,
                     uint32_t sheet_width, uint32_t sheet_height, uint32_t sheet_format, bool depth_test);

}  // namespace reference
