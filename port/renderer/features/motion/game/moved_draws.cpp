// The draws that moved by themselves, drawn again into the motion vectors (moved_draws.h).
#include "moved_draws.h"

#include <string>
#include <vector>

#include "../../../shaders/variants.h"
#include "../../game/first_sample.h"
#include "../motion_blur.h"

namespace bf::render::features::motion {

void MovedDraws::begin_frame(backend::Device& device) {
  if (used_) used_ = false, over_point_ = device.graphics.mark();
}

bool MovedDraws::begin(draw::HostDraws& draws, backend::Device& device, const draw::Target& depth) {
  draws_ = &draws;
  if (!make(device)) return false;
  // Another depth target (the render size changed): the framebuffers with the old one's view go once the GPU has done
  // the last frame that used them. Until then the camera's motion stands alone.
  if (over_depth_ != depth.attachment || over_image_ != depth.image.serial) {
    if (over_depth_ && !device.graphics.passed(over_point_)) return false;
    draws.drop_over(over_depth_);
    over_depth_ = depth.attachment;
    over_image_ = depth.image.serial;
  }
  return true;
}

void MovedDraws::draw(VkCommandBuffer cmd, const draw::RecordedDraw& drawn, const float* previous,
                      const draw::Target& depth, const ScreenImage& depths, const ScreenImage& vectors) {
  const draw::Pipelines::Shader* vertex = moving(drawn);
  if (!vertex) return;
  const float to_pixels[4] = {0.5f * drawn.viewport.width, 0.5f * drawn.viewport.height, 0.0f, 0.0f};
  draw::DrawOver over;
  over.who = "the motion of objects";
  over.fragment = shader_;
  over.set_layout = layout_, over.set = set_;
  over.color = vectors.attachment;
  over.color_format = vectors.format;
  over.depth = depths.attachment;
  over.depth_format = depths.format;
  over.width = depths.width, over.height = depths.height;
  over.write_mask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
  over.vertex = vertex;
  over.previous_values = previous;
  over.push = to_pixels;
  over.push_size = sizeof(to_pixels);
  over.keep_open = true;
  VkViewport viewport;
  over_first_sample(over, drawn.state, drawn.viewport, depth.msaa ? depth.msaa_samples : 1, viewport);
  const draw::DrawResult result = draws_->replay(cmd, drawn, over);
  ++(result == draw::DrawResult::kDrawn ? drawn_ : waiting_);
  if (result != draw::DrawResult::kDrawn) refused_ = result;
  used_ = true;
}

// What the repeated draws take: our pixel shader, and a set of its own, since a DrawOver with a shader must have one.
// The shader reads nothing from it, so it is empty.
bool MovedDraws::make(backend::Device& device) {
  if (set_) return true;
  if (failed_) return false;
  failed_ = true;
  const auto& fn = device.fn;
  size_t bytes = 0;
  VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  shader.pCode = words_ ? words_ : moved_pixel_shader(bytes);
  shader.codeSize = words_ ? bytes_ : bytes;
  const VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  if (fn.vkCreateShaderModule(device.handle, &shader, nullptr, &shader_) != VK_SUCCESS ||
      fn.vkCreateDescriptorSetLayout(device.handle, &layout, nullptr, &layout_) != VK_SUCCESS ||
      fn.vkCreateDescriptorPool(device.handle, &pool, nullptr, &pool_) != VK_SUCCESS) {
    return false;
  }
  VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set.descriptorPool = pool_;
  set.descriptorSetCount = 1;
  set.pSetLayouts = &layout_;
  if (fn.vkAllocateDescriptorSets(device.handle, &set, &set_) != VK_SUCCESS) set_ = VK_NULL_HANDLE;
  return set_ != VK_NULL_HANDLE;
}

// The vertex shader of a draw that also says where each vertex was in the last frame. Null: it cannot be made.
const draw::Pipelines::Shader* MovedDraws::moving(const draw::RecordedDraw& drawn) {
  draw::Pipelines& pipelines = *draws_->pipelines();
  bool known = false;
  const draw::Pipelines::Shader* made = pipelines.variant(*drawn.vertex, draw::kVariantMotion, &known);
  if (known) return made;
  const std::vector<uint32_t> words = draws_->words(*drawn.vertex);
  const std::vector<uint32_t> out = bf_shaders::MakeMotionVertexShader(words.data(), words.size());
  std::string error;
  return pipelines.add_variant(*drawn.vertex, draw::kVariantMotion, out.data(), out.size(), &error);
}

}  // namespace bf::render::features::motion
