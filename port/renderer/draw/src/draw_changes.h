// What changed from one draw to the next (docs/r2d/core.md, "What changed").
//
// Two draws after another share most of their state: over a frame of Wake Island three in a hundred have other
// registers, half of them other fetch constants, a quarter another vertex shader. So whoever makes the draws says what
// it changed (DrawCall::changes), and the draws look at nothing else: what did not change is not read, hashed, looked
// up or copied again.
//
// A set bit says that a part may hold something new. A clear bit is a promise that it holds what it held at the draw
// given to HostSession::draw before this one, whatever became of that draw. Too many bits cost time, one too few
// draws with old values. BF_DRAW_CHECK_CHANGES=1 in the environment compares each promise with the state and logs the
// ones that were broken (HostDraws::broken_changes).
//
// Rules for whoever makes the draws:
// 1. The changes are against the draw given to HostSession::draw before, not to HostSession::ask.
// 2. The changes of a call that was not given to draw are added to those of the next one (add).
// 3. The part of a draw (initiator, index buffer, index offset) and the frame are read at every draw. The second part
//    of a call and those after it have no other changes (none).
// 4. A draw without changes (null) is always right: then the draws compare the state themselves.
// 5. The call and its state hold every value all the same: hooks read them, and the first draw after something else was
//    drawn (a draw_over, a replay) looks at all of them again.
//
// Plain C++20.
#pragma once
#include <cstdint>

namespace bf::render::draw {

struct DrawChanges {
  uint64_t vertex = ~uint64_t(0), pixel = ~uint64_t(0);  // the float constants of State::sent in groups of four
                                                         // vectors, the first group in the top bit
  uint32_t fetch = ~uint32_t(0);  // the fetch constants of State::sent, slots of six words, the first in the top bit
  uint32_t lines = ~uint32_t(0);  // bf::device::Fields in lines of 64 bytes, the first in the lowest bit
  bool bool_loop = true;          // State::sent.bool_loop
  bool clip_planes = true;        // State::sent.clip_plane
  bool programs = true;  // the DrawCall's hashes, pixel_loaded and the three registers of the shader objects
  bool surfaces = true;  // the DrawCall's five surfaces

  void none() {
    vertex = pixel = 0;
    fetch = lines = 0;
    bool_loop = clip_planes = programs = surfaces = false;
  }
  void add(const DrawChanges& o) {
    vertex |= o.vertex;
    pixel |= o.pixel;
    fetch |= o.fetch;
    lines |= o.lines;
    bool_loop |= o.bool_loop;
    clip_planes |= o.clip_planes;
    programs |= o.programs;
    surfaces |= o.surfaces;
  }
  bool any() const { return vertex || pixel || fetch || lines || bool_loop || clip_planes || programs || surfaces; }
};

}  // namespace bf::render::draw
