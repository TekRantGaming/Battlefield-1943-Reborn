// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_look.cpp and draw.cpp of 1943 Reborn 0.4.8.12 (D416, D539; MIT,
// LICENSE-NativeXRenderer beside this file), on our own replays.
//
// The palms' bulbs: the draws of the frame that sample the palms' bark are kept, and drawn again after the opaque world
// with a pixel shader of ours that adds glowing bulbs where their strings run, the depth tested equal. The trunks'
// places are told for their light (bulbs.h).
#pragma once

#include <cstdint>
#include <vector>

#include "../../draw/src/host_draw.h"
#include "../game/frame.h"
#include "../weather/game/replays.h"

namespace bf::render::event {

class Palms {
 public:
  enum Part : uint8_t { kNone, kTrunk, kCrown };
  // A draw of a palm, as it was just recorded.
  void keep(const draw::HostDraws& draws, const features::DrawInfo& info, Part part);
  bool any() const { return !kept_.empty(); }
  // Each trunk's foot and up axis, 6 floats each, of this frame.
  const std::vector<float>& places() const { return places_; }
  // The bulbs into the scene: `color` and `depth` are the targets the draws went into (their size is theirs). When both
  // have a multisampled twin of the same samples, the bulbs go into the twins.
  uint32_t draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                const draw::Target& color, const draw::Target& depth);
  void present() { kept_.clear(), places_.clear(); }
  // The GPU must be done with it.
  void release(draw::HostDraws* draws) { far_.release(draws), near_.release(draws); }

  struct Counts {
    uint64_t kept = 0, drawn = 0, waiting = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Kept {
    draw::RecordedDraw draw;
    Part part;
    bool near;  // its vertex shader the near palms'
  };
  std::vector<Kept> kept_;
  std::vector<float> places_;
  weather::ReplayProgram far_, near_;
  Counts counts_;
};

}  // namespace bf::render::event
