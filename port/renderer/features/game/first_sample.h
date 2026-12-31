// The game's draws drawn again with one sample over a scene drawn with several (host MSAA, draw/src/targets.h).
//
// The one sample image of a depth target holds what each pixel's first sample shows. That sample does not lie at the
// pixel's middle, where a draw of one sample is tested: on a slope it finds another depth there than its own, and is
// taken for hidden on about every second surface. Moved by the way from the first sample to the middle, the draw is
// tested at the very points the depth was taken at.
//
// NativeXRenderer 0.4.8.12 does not move them, so with MSAA its masks of the undergrowth (D432) and of what lies under
// snow and rain (D447) and its motion of single things (D48) have holes.
//
// Host C++20 with the Vulkan headers.
#pragma once

#include <cstdint>

#include "../../draw/src/host_draw.h"

namespace bf::render::features {

// A viewport moved so that the middle of each pixel shows what its first of `samples` samples showed. (Vulkan's standard
// places: with two samples the first lies at 12, 12 sixteenths of the pixel, with four at 6, 2.)
inline VkViewport at_first_sample(VkViewport viewport, uint32_t samples) {
  if (samples == 2) viewport.x -= 0.25f, viewport.y -= 0.25f;
  if (samples == 4) viewport.x += 0.125f, viewport.y += 0.375f;
  return viewport;
}

// Makes `over` draw a draw again that wrote its depth into a target of `samples` samples, over that depth's one sample
// image. `state` and `from`: the draw's own state and viewport; `viewport` is written and must live until the draw.
// With one sample nothing changes.
inline void over_first_sample(draw::DrawOver& over, const draw::FixedState& state, const VkViewport& from,
                              uint32_t samples, VkViewport& viewport) {
  if (samples < 2) return;
  viewport = at_first_sample(from, samples);
  over.viewport = &viewport;
  // The depth there comes out a rounding apart from the one written, so not equal to it alone: or a hair nearer, as in
  // NativeXRenderer's mask of the snow (D527).
  const bool reversed = state.depth_compare == VK_COMPARE_OP_GREATER ||
                        state.depth_compare == VK_COMPARE_OP_GREATER_OR_EQUAL;
  const bool forward = state.depth_compare == VK_COMPARE_OP_LESS || state.depth_compare == VK_COMPARE_OP_LESS_OR_EQUAL;
  if (!reversed && !forward) return;
  over.depth_compare = uint8_t(reversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL);
  over.change_bias = true;
  over.bias_constant = state.depth_bias_constant + (reversed ? 8 : -8);
  over.bias_slope = state.depth_bias_slope;
}

}  // namespace bf::render::features
