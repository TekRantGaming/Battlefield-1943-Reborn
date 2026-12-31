// Draws kept to be drawn again (task T-0209, item 3): NativeXRenderer's DrawPath keeps the draws its motion, glass and
// sea passes draw a second time (KeepMotionDraw, KeepGlassDraw in its draw.cpp). Here a feature names the classes it
// wants (frame.h DrawClass); each draw of those classes is kept whole, its native state copied, and the feature draws it
// again on our HostDraws at its point of the frame, into the targets then bound or with its own pipeline (the
// feature's task; draw_over, task T-0264, gives the feature's fragment module, target and depth test). The kept draws
// of a frame go at its Present.
//
// Host C++20 with the Vulkan headers.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "../../device/src/state.h"
#include "../../draw/src/host_draw.h"
#include "frame.h"

namespace bf::render::features {

struct KeptDraw {
  bf::device::State state;     // the native state at the draw, copied
  draw::DrawCall call;         // its call, with `state` pointing at the copy above
  DrawPoints points;
};

class KeptDraws {
 public:
  // The classes kept from now on (0: none, the default).
  void want(uint32_t classes) { wanted_ |= classes; }
  void stop(uint32_t classes) { wanted_ &= ~classes; }
  uint32_t wanted() const { return wanted_; }

  // A draw the frame classed: kept when any of its classes is wanted. True when kept.
  bool offer(const draw::DrawCall& call, const DrawPoints& points);
  // This frame's kept draws, in their order, and those of one class.
  size_t size() const { return kept_.size(); }
  const KeptDraw& at(size_t i) const { return *kept_[i]; }
  std::vector<const KeptDraw*> of(uint32_t classes) const;
  // Draws a kept draw again as it was drawn (HostDraws::draw with its kept call). The caller ends the render pass it
  // left open before it records anything else, as for any draw.
  static draw::DrawResult draw_again(draw::HostDraws& draws, VkCommandBuffer cmd, const KeptDraw& kept, uint64_t frame);
  // Task T-0264: draws a kept draw again with a feature's own fragment module, color attachment, depth and set
  // (HostDraws::draw_over with its kept call; NativeXRenderer's DrawSkinOver). No render pass is left open.
  static draw::DrawResult draw_over(draw::HostDraws& draws, VkCommandBuffer cmd, const KeptDraw& kept, uint64_t frame,
                                    const draw::DrawOver& over);
  // At Present: the frame's kept draws go.
  void clear() { kept_.clear(); }
  uint64_t kept_total() const { return total_; }

 private:
  uint32_t wanted_ = 0;
  std::vector<std::unique_ptr<KeptDraw>> kept_;  // stable addresses: KeptDraw::call points into its own object
  uint64_t total_ = 0;
};

}  // namespace bf::render::features
