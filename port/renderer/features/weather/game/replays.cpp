// See replays.h.
#include "replays.h"

#include <cstring>

#include "../shader_code.h"

namespace bf::render::weather {

void hand_over(gfx::IDeviceContext& context, gfx::ITexture* color, gfx::ITexture* depth) {
  context.use(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  if (depth) {
    context.use(depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  }
  context.end();
}

void edit_for_map(void* map_edit, draw::DrawConstants& c) {
  const MapEdit& e = *static_cast<const MapEdit*>(map_edit);
  if (c.stage == 0) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (float* at = c.at(e.reg + i)) std::memcpy(at, e.rows[i], sizeof(e.rows[i]));
    }
  }
  if (!c.system) return;
  for (int i = 0; i < 3; ++i) c.system->ndc_scale[i] = 1.0f, c.system->ndc_offset[i] = 0.0f;
  c.system->flags &= ~(3u << draw::kSysMsaaSamples);
}

bool ReplayProgram::make(gfx::IRenderDevice& device, const char* name) {
  if (state_) return state_ > 0;
  state_ = -1;
  device_ = &device.vulkan();
  const auto& fn = device_->fn;
  const ShaderCode* code = nullptr;
  for (const ShaderCode& c : weather_shaders()) {
    if (std::strcmp(c.name, name) == 0) code = &c;
  }
  if (!code) return false;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = code->bytes;
  module.pCode = code->words;
  const VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  if (fn.vkCreateShaderModule(device_->handle, &module, nullptr, &fragment_) != VK_SUCCESS ||
      fn.vkCreateDescriptorSetLayout(device_->handle, &layout, nullptr, &set_layout_) != VK_SUCCESS ||
      fn.vkCreateDescriptorPool(device_->handle, &pool, nullptr, &pool_) != VK_SUCCESS) {
    return false;
  }
  VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set.descriptorPool = pool_;
  set.descriptorSetCount = 1;
  set.pSetLayouts = &set_layout_;
  if (fn.vkAllocateDescriptorSets(device_->handle, &set, &set_) != VK_SUCCESS) return false;
  state_ = 1;
  return true;
}

void ReplayProgram::release(draw::HostDraws* draws) {
  if (device_) {
    const auto& fn = device_->fn;
    if (draws && draws->pipelines() && fragment_) draws->pipelines()->drop_over(fragment_, set_layout_);
    if (pool_) fn.vkDestroyDescriptorPool(device_->handle, pool_, nullptr);
    if (set_layout_) fn.vkDestroyDescriptorSetLayout(device_->handle, set_layout_, nullptr);
    if (fragment_) fn.vkDestroyShaderModule(device_->handle, fragment_, nullptr);
  }
  *this = ReplayProgram();
}

gfx::ITextureView* ReplayTarget::begin(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                                       const gfx::TextureDesc& desc, gfx::ITexture* depth, const draw::Target* target,
                                       draw::DrawOver& over) {
  commands_ = context.command_buffer();
  if (!commands_) return nullptr;
  const VkImageView depth_view = target ? target->attachment : VK_NULL_HANDLE;
  const uint64_t depth_image = target ? target->image.serial : 0;
  const bool sized = texture_ && texture_->GetDesc().Width == desc.Width && texture_->GetDesc().Height == desc.Height;
  if (!sized || depth_view_ != depth_view || depth_image_ != depth_image) {
    // The framebuffers of the replays go with their views. Rare: a new size of the picture, or a new depth target.
    if (texture_ || depth_view_) {
      backend::Queue& queue = device.vulkan().graphics;
      queue.wait(queue.mark());
      if (texture_) draws.drop_over(texture_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET)->handle());
      if (depth_view_) draws.drop_over(depth_view_);
    }
    depth_view_ = depth_view, depth_image_ = depth_image;
  }
  if (!sized) {
    texture_.Release();
    device.CreateTexture(desc, nullptr, &texture_);
    if (!texture_) return nullptr;
  }
  gfx::ITextureView* const view = texture_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET);
  const float start[4] = {0.0f, 1.0f, 0.0f, 0.0f};
  context.SetRenderTargets(0, nullptr, nullptr, gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.ClearRenderTarget(view, start, gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  hand_over(context, texture_, depth);
  over.color = view->handle(), over.color_format = VkFormat(desc.Format);
  if (target) over.depth = target->attachment, over.depth_format = target->format;
  over.color_only = !target;
  over.width = desc.Width, over.height = desc.Height;
  over.keep_open = true;
  return view;
}

void ReplayTarget::end(gfx::IDeviceContext& context, draw::HostDraws& draws) {
  draws.end_pass(commands_);
  context.begin(commands_);
  commands_ = VK_NULL_HANDLE;
}

void ReplayTarget::release(draw::HostDraws* draws) {
  if (draws) {
    if (texture_) draws->drop_over(texture_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET)->handle());
    if (depth_view_) draws->drop_over(depth_view_);
  }
  *this = ReplayTarget();
}

}  // namespace bf::render::weather
