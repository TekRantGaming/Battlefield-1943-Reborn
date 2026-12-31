// See keep_out.h (track api of docs/recomp-into-decomp.md).
#include "keep_out.h"

namespace bf::render::features::ao {

namespace {

#include "keepout_spirv.inc"

constexpr uint32_t kOutputWidth = 1280, kOutputHeight = 720;  // Battlefield 1943's profile (frame_points.h)

void image_barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags from_stage, VkAccessFlags from_access,
                   VkPipelineStageFlags to_stage, VkAccessFlags to_access) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = from_access;
  barrier.dstAccessMask = to_access;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, from_stage, to_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

}  // namespace

bool KeepOut::create(Work& work, draw::HostDraws& draws, std::string* error) {
  destroy();
  work_ = &work;
  draws_ = &draws;
  backend::Device& device = work.device();
  const auto& fn = device.fn;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = sizeof(kKeepOutPs);
  module.pCode = kKeepOutPs;
  VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 1;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set.descriptorSetCount = 1;
  bool ok = fn.vkCreateShaderModule(device.handle, &module, nullptr, &fragment_) == VK_SUCCESS &&
            fn.vkCreateDescriptorSetLayout(device.handle, &layout, nullptr, &set_layout_) == VK_SUCCESS &&
            fn.vkCreateDescriptorPool(device.handle, &pool, nullptr, &pool_) == VK_SUCCESS;
  if (ok) {
    set.descriptorPool = pool_;
    set.pSetLayouts = &set_layout_;
    ok = fn.vkAllocateDescriptorSets(device.handle, &set, &set_) == VK_SUCCESS;
  }
  if (!ok) {
    if (error) *error = "ao: the keep out mask's objects could not be made";
    destroy();
    return false;
  }
  return true;
}

void KeepOut::destroy(draw::Pipelines* pipelines) {
  if (work_ && work_->ready()) {
    backend::Device& device = work_->device();
    const auto& fn = device.fn;
    forget_framebuffers();
    if (pipelines && fragment_) pipelines->drop_over(fragment_, set_layout_);
    if (pool_) fn.vkDestroyDescriptorPool(device.handle, pool_, nullptr);
    if (set_layout_) fn.vkDestroyDescriptorSetLayout(device.handle, set_layout_, nullptr);
    if (fragment_) fn.vkDestroyShaderModule(device.handle, fragment_, nullptr);
    work_->retire(mask_);
  }
  pool_ = VK_NULL_HANDLE;
  set_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  fragment_ = VK_NULL_HANDLE;
  kept_.clear();
  used_ = 0;
  on_ = false;
  work_ = nullptr;
  draws_ = nullptr;
}

// The framebuffers made with the mask or the depth view so far. They were used in earlier frames only, whose commands
// are submitted, so waiting for the queue's last point is enough. Rare: a new picture size, or a new depth target.
void KeepOut::forget_framebuffers() {
  if (!draws_ || (!depth_view_ && !mask_)) return;
  backend::Queue& queue = work_->device().graphics;
  queue.wait(queue.mark());
  if (mask_) draws_->drop_over(mask_.all);
  if (depth_view_) draws_->drop_over(depth_view_);
  depth_view_ = VK_NULL_HANDLE;
}

void KeepOut::drawn(const draw::DrawCall& call, bool depth_test, uint32_t classes) {
  if (!on_ || !depth_test || !call.state || (classes & features::kClassWeapon)) return;
  // Of the output's size: the first colour surface bound, else the depth.
  const draw::GuestSurface* sized = nullptr;
  for (const draw::GuestSurface& s : call.surfaces) {
    if (s && !sized) sized = &s;
  }
  if (!sized || sized->width != kOutputWidth || sized->height != kOutputHeight || used_ >= kMostDraws) return;
  if (used_ == kept_.size()) kept_.push_back(std::make_unique<Kept>());
  Kept& kept = *kept_[used_++];
  kept.state = draws_->last().fixed.state;
  kept.viewport = draws_->last().host_viewport;
  features::KeptDraw& k = kept.draw;
  k.state = *call.state;
  k.call = call;
  k.call.state = &k.state;
  ++counts_.kept;
}

View KeepOut::mask(VkCommandBuffer cmd, draw::Targets& targets, draw::Target& depth, uint64_t frame) {
  const uint32_t count = used_;
  used_ = 0;
  if (!work_ || !count || !depth.attachment) return {};
  if (depth.attachment != depth_view_ || depth.image.serial != depth_image_ || !mask_ ||
      mask_.width != depth.width || mask_.height != depth.height) {
    forget_framebuffers();
    if (!mask_ || mask_.width != depth.width || mask_.height != depth.height) {
      work_->retire(mask_);
      if (!work_->make(cmd, mask_, VK_FORMAT_R8_UNORM, depth.width, depth.height, 1, "ao keep out mask", false,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        return {};
      }
    }
    depth_view_ = depth.attachment;
    depth_image_ = depth.image.serial;
  }
  backend::Device& device = work_->device();
  const VkImage image = mask_.image.handle;
  image_barrier(device, cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue zero{};
  const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &whole);
  image_barrier(device, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  targets.use(cmd, depth, draw::TargetUse::kAttachment);
  draw::DrawOver over;
  over.who = "the occlusion's mask";
  over.fragment = fragment_;
  over.color = mask_.all;
  over.color_format = VK_FORMAT_R8_UNORM;
  over.depth = depth.attachment;
  over.depth_format = depth.format;
  over.width = depth.width;
  over.height = depth.height;
  over.write_mask = VK_COLOR_COMPONENT_R_BIT;
  over.set_layout = set_layout_;
  over.set = set_;
  over.keep_open = true;
  uint32_t drawn = 0;
  const uint32_t samples = depth.msaa ? depth.msaa_samples : 1;
  for (uint32_t i = 0; i < count; ++i) {
    const Kept& k = *kept_[i];
    draw::DrawOver one = over;
    VkViewport viewport;
    features::over_first_sample(one, k.state, k.viewport, samples, viewport);
    const draw::DrawResult result = features::KeptDraws::draw_over(*draws_, cmd, k.draw, frame, one);
    if (result == draw::DrawResult::kDrawn || result == draw::DrawResult::kUploads) {
      ++drawn;
    } else if (result == draw::DrawResult::kCompiling) {
      ++counts_.waiting;
    }
  }
  draws_->end_pass(cmd);
  image_barrier(device, cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  counts_.drawn += drawn;
  if (!drawn) return {};
  ++counts_.masks;
  return mask_.general();
}

}  // namespace bf::render::features::ao
