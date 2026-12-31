// Which draws fill all of their color target, so that nothing of what was in it can be seen any more (given.h).
//
// The game clears neither the targets of its glow nor the one of the picture that goes to the screen: a draw goes over all
// of each. All those draws come from one vertex shader and have six vertices, the two halves of a rectangle. A vertex is
// five words, by vertex fetch constant 95: where it is, in pixels from the left and from the top (two floats), a color,
// and a place in a texture (two floats). The shader puts it at
//
//   x = (left + left) * c0.x + c255.x            c0.xy: one divided by the target's width and height
//   y = c255.y - top * c0.y - top * c0.y         c255.xy: -1, 1
//   z = w = 1
//
// So where the draw goes is worked out here, as the card will do it. Two triangles that are the halves of a rectangle meet
// each pixel once whose middle lies in it: the draw fills the target when the middle of every pixel does.
//
// No state: any thread.
#pragma once
#include <cstdint>

#include "../../backend/vk.h"

namespace bf::render::draw {

inline constexpr uint64_t kFillShader = 0x962547C8BB566F8Bull;  // the vertex shader
inline constexpr uint32_t kFillFetch = 95;                      // its vertex fetch constant
inline constexpr uint32_t kFillVertices = 6, kFillVertexBytes = 20;
inline constexpr uint32_t kFillFloats = 2;                      // the constants it reads: c0 and c255

struct FillDraw {
  const uint8_t* vertices = nullptr;  // six, as the game wrote them, in its byte order
  float c0[4] = {}, c255[4] = {};
  float ndc_scale[3] = {}, ndc_offset[3] = {};  // what the host's vertex shader does to the position at its end
  VkViewport viewport{};                        // as it is set
  VkRect2D scissor{};
  uint32_t width = 0, height = 0;               // of the target on the host
};
// Whether a draw of kFillShader whose pixels are all written goes over all of a target. Never yes for one that leaves out a
// pixel or that a card's rounding could make leave one out.
bool fills(const FillDraw& draw);

}  // namespace bf::render::draw
