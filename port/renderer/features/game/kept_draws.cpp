// Draws kept to be drawn again (task T-0209): kept_draws.h.
#include "kept_draws.h"

namespace bf::render::features {

bool KeptDraws::offer(const draw::DrawCall& call, const DrawPoints& points) {
  if (!(points.classes & wanted_) || !call.state) return false;
  auto kept = std::make_unique<KeptDraw>();
  kept->state = *call.state;
  kept->call = call;
  kept->call.state = &kept->state;
  kept->call.changes = nullptr;  // they were against the draw before it
  kept->points = points;
  kept_.push_back(std::move(kept));
  ++total_;
  return true;
}

std::vector<const KeptDraw*> KeptDraws::of(uint32_t classes) const {
  std::vector<const KeptDraw*> out;
  for (const auto& k : kept_) {
    if (k->points.classes & classes) out.push_back(k.get());
  }
  return out;
}

draw::DrawResult KeptDraws::draw_again(draw::HostDraws& draws, VkCommandBuffer cmd, const KeptDraw& kept,
                                       uint64_t frame) {
  draw::DrawCall call = kept.call;
  call.state = &kept.state;
  call.frame = frame;
  return draws.draw(cmd, call);
}

draw::DrawResult KeptDraws::draw_over(draw::HostDraws& draws, VkCommandBuffer cmd, const KeptDraw& kept,
                                      uint64_t frame, const draw::DrawOver& over) {
  draw::DrawCall call = kept.call;
  call.state = &kept.state;
  call.frame = frame;
  return draws.draw_over(cmd, call, over);
}

}  // namespace bf::render::features
