// SPDX-License-Identifier: MIT OR Apache-2.0
// The things of the event's rounds as triangles (boss.h draws them): the boss's tree, what it throws and its minions, the
// gifts and the sleigh of Santa's Air Raid, the trees and presents of a Present Run. Only the processor works here, so
// that a test can hold every vertex against the original's (test/test_things.cpp).
//
// The shapes are NativeXRenderer's (xmas_boss.cpp of 1943 Reborn 0.4.8.14, MIT, LICENSE-NativeXRenderer beside this file).
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "../api/api.h"

namespace bf::render::event {

// The place and the colour, the part and the place in the thing's own frame, the normal and the glow.
struct ThingVertex {
  float v[12];
};
static_assert(sizeof(ThingVertex) == 48);

class ThingVertices {
 public:
  const ThingVertex* data() const { return data_.get(); }
  size_t size() const { return size_; }
  // Room for `count` more after the last one. All of it must be written.
  ThingVertex* add(size_t count) {
    if (size_ + count > room_) grow(size_ + count);
    ThingVertex* const at = data_.get() + size_;
    size_ += count;
    return at;
  }
  // The next one goes to `size`. What lies there and behind it stays until it is written over.
  void go_to(size_t size) { size_ = size; }

 private:
  void grow(size_t least);
  std::unique_ptr<ThingVertex[]> data_;
  size_t size_ = 0, room_ = 0;
};

// The boss's tree in its own space, posed by the vertex shader.
ThingVertices BuildTree();

// The other things of a frame. Most of a Present Run stands still: the vertices of such a thing stay from frame to frame.
class Things {
 public:
  struct Range {
    size_t first = 0, count = 0;
  };
  // Those of `scene` at `now` (seconds, a PC's steady clock) for a camera at `eye`. With `anew` nothing stays.
  void build(const api::BossScene& scene, double now, const float eye[3], bool anew = false);
  const ThingVertices& solid() const { return solid_; }
  // The effects that let the picture through, drawn after the sea.
  const ThingVertices& effects() const { return effects_; }
  // The vertices of solid() that may be others than after the build before.
  const std::vector<Range>& changed() const { return changed_; }

 private:
  struct Kept {
    api::BossScene::Thing thing;
    size_t count = 0;
    size_t lights = 0;   // a tree's: its first light's vertex, counted from its own first
    bool still = false;  // nothing of it but a tree's lights moves with the clock or the camera
  };
  void change(size_t first, size_t count);

  ThingVertices solid_, effects_;
  std::vector<Kept> kept_;
  std::vector<Range> changed_;
};

}  // namespace bf::render::event
