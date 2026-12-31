// The screen's comfort. comfort.h says what it does and where it comes from.
#include "comfort.h"

#include <algorithm>
#include <cfloat>
#include <chrono>

namespace bf::render::features::hud {
namespace {

#include "comfort_spirv.inc"

// What a tile may jump over its reference at once (absolute, a share of the reference, at most), and how fast the
// reference rises (absolute and a share of it, a second). A flash is a pair of opposing changes of a tenth of the full
// brightness or more (WCAG 2.3.1): `minimal` never lets a tile jump that much, `reduced` takes about four fifths off.
struct Limits {
  float jump, jump_share, jump_most, rise, rise_share;
};
constexpr Limits kLimits[3] = {
    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
    {0.03f, 0.20f, 0.10f, 0.60f, 2.5f},
    {0.02f, 0.10f, 0.06f, 0.25f, 1.2f},
};
// After a longer gap (a stall while loading, a hidden window) the limiter starts again from the picture as it is.
constexpr float kGap = 0.5f, kLongestStep = 0.1f;

constexpr VkFormat kFormats[] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT};
constexpr present::Size kTileGrid{kComfortTilesX, kComfortTilesY};

double steady_seconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

bool Comfort::wanted() {
  now_ = wish_();
  now_.level = std::clamp(now_.level, 0, 2);
  if (now_.level == 0) have_history_ = false;  // switched on later, it starts from the picture as it is
  return (now_.level > 0 || now_.colour) && loaded_ != Loaded::kFailed;
}

bool Comfort::make_target(Step step, present::Size size, Target& target) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = kFormats[step];
  info.extent = {size.width, size.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | (step == kApply ? result_usage : 0);
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, target.image)) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = target.image.handle;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = info.format;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &view, nullptr, &target.view) != VK_SUCCESS) return false;
  VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  frame.renderPass = passes_[step];
  frame.attachmentCount = 1;
  frame.pAttachments = &target.view;
  frame.width = size.width;
  frame.height = size.height;
  frame.layers = 1;
  return device_->fn.vkCreateFramebuffer(device_->handle, &frame, nullptr, &target.framebuffer) == VK_SUCCESS;
}

void Comfort::drop_target(Target& target) {
  if (target.framebuffer) device_->fn.vkDestroyFramebuffer(device_->handle, target.framebuffer, nullptr);
  if (target.view) device_->fn.vkDestroyImageView(device_->handle, target.view, nullptr);
  if (target.image.handle) allocator_->destroy(target.image);
  target = Target();
}

void Comfort::rehearse(backend::Device& device) {
  Comfort trial(nullptr);
  trial.device_ = &device;
  trial.make_pipelines();
  trial.destroy();
}

bool Comfort::make_pipelines() {
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  const auto sampler = [&](VkFilter filter, VkSampler& out) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = filter == VK_FILTER_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.maxLod = FLT_MAX;
    return fn.vkCreateSampler(d, &info, nullptr, &out) == VK_SUCCESS;
  };
  if (!sampler(VK_FILTER_NEAREST, point_sampler_) || !sampler(VK_FILTER_LINEAR, linear_sampler_)) return false;

  // Bindings 1 and 2: the textures of a pass. (Binding 0 is where the original has its uniform buffer.)
  VkDescriptorSetLayoutBinding bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    bindings[i].binding = i + 1;
    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[i].descriptorCount = 1;
    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set_info.bindingCount = 2;
  set_info.pBindings = bindings;
  if (fn.vkCreateDescriptorSetLayout(d, &set_info, nullptr, &set_layout_) != VK_SUCCESS) return false;
  const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.setLayoutCount = 1;
  layout.pSetLayouts = &set_layout_;
  layout.pushConstantRangeCount = 1;
  layout.pPushConstantRanges = &range;
  if (fn.vkCreatePipelineLayout(d, &layout, nullptr, &layout_) != VK_SUCCESS) return false;

  // Each pass writes the whole of its image and leaves it to be read. Its two dependencies are all the barriers there
  // are: the last frame's reads are done before it writes, and what reads it waits for it.
  for (int step = 0; step < kSteps; ++step) {
    VkAttachmentDescription attachment{};
    attachment.format = kFormats[step];
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    constexpr VkPipelineStageFlags kReaders =
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    VkSubpassDependency dependencies[2] = {};
    dependencies[0] = {VK_SUBPASS_EXTERNAL, 0, kReaders | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    dependencies[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, kReaders,
                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0};
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 1;
    pass.pAttachments = &attachment;
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    pass.dependencyCount = 2;
    pass.pDependencies = dependencies;
    if (fn.vkCreateRenderPass(d, &pass, nullptr, &passes_[step]) != VK_SUCCESS) return false;
  }

  const auto module = [&](const uint32_t* words, size_t bytes) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = words;
    VkShaderModule out = VK_NULL_HANDLE;
    fn.vkCreateShaderModule(d, &info, nullptr, &out);
    return out;
  };
  const VkShaderModule vertex = module(kSpv_comfort_vs, sizeof(kSpv_comfort_vs));
  const VkShaderModule pixels[kSteps] = {module(kSpv_comfort_tiles_ps, sizeof(kSpv_comfort_tiles_ps)),
                                         module(kSpv_comfort_state_ps, sizeof(kSpv_comfort_state_ps)),
                                         module(kSpv_comfort_apply_ps, sizeof(kSpv_comfort_apply_ps))};
  bool ok = vertex && pixels[0] && pixels[1] && pixels[2];
  for (int step = 0; ok && step < kSteps; ++step) {
    VkPipelineShaderStageCreateInfo stages[2] = {};
    for (VkPipelineShaderStageCreateInfo& s : stages) {
      s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      s.pName = "main";
    }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = pixels[step];
    const VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colour{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    colour.attachmentCount = 1;
    colour.pAttachments = &blend;
    const VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &colour;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    info.renderPass = passes_[step];
    ok = fn.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &info, nullptr, &pipelines_[step]) == VK_SUCCESS;
    if (ok) device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pipelines_[step]), "comfort");
  }
  for (VkShaderModule m : {vertex, pixels[0], pixels[1], pixels[2]}) {
    if (m) fn.vkDestroyShaderModule(d, m, nullptr);
  }
  return ok;
}

bool Comfort::load(VkCommandBuffer cmd) {
  if (!make_pipelines() || !make_target(kTiles, kTileGrid, measured_) || !make_target(kState, kTileGrid, history_[0]) ||
      !make_target(kState, kTileGrid, history_[1])) {
    return false;
  }
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;

  const VkDescriptorPoolSize count{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 2;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &count;
  if (fn.vkCreateDescriptorPool(d, &pool, nullptr, &pool_) != VK_SUCCESS) return false;
  const VkDescriptorSetLayout layouts[2] = {set_layout_, set_layout_};
  VkDescriptorSetAllocateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  sets.descriptorPool = pool_;
  sets.descriptorSetCount = 2;
  sets.pSetLayouts = layouts;
  if (fn.vkAllocateDescriptorSets(d, &sets, state_sets_) != VK_SUCCESS) return false;
  for (int i = 0; i < 2; ++i) {
    write_set(state_sets_[i], 1, measured_.view, point_sampler_);
    write_set(state_sets_[i], 2, history_[i].view, point_sampler_);
  }

  // The histories are bound before they are written (the shaders do not read them then).
  VkImageMemoryBarrier barriers[2] = {};
  for (int i = 0; i < 2; ++i) {
    barriers[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barriers[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barriers[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barriers[i].srcQueueFamilyIndex = barriers[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[i].image = history_[i].image.handle;
    barriers[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  }
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                          0, nullptr, 2, barriers);
  current_ = 0;
  have_history_ = false;
  return true;
}

void Comfort::write_set(VkDescriptorSet set, uint32_t binding, VkImageView view, VkSampler sampler) {
  const VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = set;
  write.dstBinding = binding;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  device_->fn.vkUpdateDescriptorSets(device_->handle, 1, &write, 0, nullptr);
}

bool Comfort::make_sized(VkImageView picture, uint64_t number, present::Size size) {
  retire();
  sized_.picture = picture;
  sized_.number = number;
  sized_.size = size;
  ++stats_.sizes;
  if (!make_target(kApply, size, sized_.result)) return false;
  const VkDescriptorPoolSize count{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 3;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &count;
  if (device_->fn.vkCreateDescriptorPool(device_->handle, &pool, nullptr, &sized_.pool) != VK_SUCCESS) return false;
  const VkDescriptorSetLayout layouts[3] = {set_layout_, set_layout_, set_layout_};
  VkDescriptorSet sets[3] = {};
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = sized_.pool;
  info.descriptorSetCount = 3;
  info.pSetLayouts = layouts;
  if (device_->fn.vkAllocateDescriptorSets(device_->handle, &info, sets) != VK_SUCCESS) return false;
  sized_.tiles = sets[0];
  write_set(sets[0], 1, picture, linear_sampler_);
  for (int i = 0; i < 2; ++i) {
    sized_.apply[i] = sets[1 + i];
    write_set(sets[1 + i], 1, picture, point_sampler_);
    write_set(sets[1 + i], 2, history_[i].view, linear_sampler_);
  }
  return true;
}

void Comfort::drop_sized(Sized& sized) {
  drop_target(sized.result);
  if (sized.pool) device_->fn.vkDestroyDescriptorPool(device_->handle, sized.pool, nullptr);
  sized = Sized();
}

void Comfort::retire() {
  if (sized_.picture) retired_.push_back(sized_);
  sized_ = Sized();
}

void Comfort::draw(VkCommandBuffer cmd, Step step, const Target& target, present::Size size, VkDescriptorSet set) {
  const auto& fn = device_->fn;
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = passes_[step];
  begin.framebuffer = target.framebuffer;
  begin.renderArea.extent = {size.width, size.height};
  fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkViewport viewport{0.0f, 0.0f, float(size.width), float(size.height), 0.0f, 1.0f};
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  fn.vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_[step]);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);
}

VkImageView Comfort::apply(backend::Device& device, backend::Allocator& allocator, VkCommandBuffer cmd,
                           VkImageView picture, uint64_t number, present::Size size) {
  if (!picture || !size.width || !size.height || loaded_ == Loaded::kFailed) return VK_NULL_HANDLE;
  if (loaded_ == Loaded::kNo) {
    if (!ahead_.ready(device, "the screen's comfort", [&device] { rehearse(device); })) return VK_NULL_HANDLE;
    device_ = &device;
    allocator_ = &allocator;
    loaded_ = load(cmd) ? Loaded::kYes : Loaded::kFailed;
  }
  if (loaded_ != Loaded::kYes) {
    ++stats_.failures;
    return VK_NULL_HANDLE;
  }
  if (sized_.picture != picture || sized_.number != number || !(sized_.size == size)) {
    if (!make_sized(picture, number, size)) {
      ++stats_.failures;
      retire();
      return VK_NULL_HANDLE;
    }
  }
  used_ = true;

  const bool limit = now_.level > 0;
  const double now = limit ? (clock_ ? clock_() : steady_seconds()) : 0.0;
  float seconds = have_history_ ? float(now - last_measure_) : 0.0f;
  if (seconds > kGap) {
    have_history_ = false;
    seconds = 0.0f;
    ++stats_.started_again;
  }
  Constants k{};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) k.row[r][c] = now_.matrix[r * 3 + c];
  }
  const Limits& l = kLimits[now_.level];
  k.limits[0] = l.jump;
  k.limits[1] = l.jump_share;
  k.limits[2] = l.jump_most;
  k.limits[3] = l.rise;
  k.more[0] = l.rise_share;
  k.more[1] = std::clamp(seconds, 0.0f, kLongestStep);
  k.more[2] = limit ? 1.0f : 0.0f;
  k.more[3] = have_history_ ? 1.0f : 0.0f;
  k.size[0] = float(size.width);
  k.size[1] = float(size.height);
  k.size[2] = float(kComfortTilesX);
  k.size[3] = float(kComfortTilesY);
  device_->fn.vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(k), &k);
  if (limit) {
    draw(cmd, kTiles, measured_, kTileGrid, sized_.tiles);
    draw(cmd, kState, history_[current_ ^ 1], kTileGrid, state_sets_[current_]);
    current_ ^= 1;
    have_history_ = true;
    last_measure_ = now;
    ++stats_.measured;
  }
  draw(cmd, kApply, sized_.result, size, sized_.apply[current_]);
  ++stats_.pictures;
  return sized_.result.view;
}

void Comfort::close(uint64_t point) {
  if (!device_) return;
  // Not used in this frame: the view of the picture may be gone at the next use, and another one have its handle.
  if (!used_) retire();
  used_ = false;
  size_t kept = 0;
  for (Sized& s : retired_) {
    if (!s.point) s.point = point;
    if (device_->graphics.passed(s.point)) {
      drop_sized(s);
    } else {
      retired_[kept++] = s;
    }
  }
  retired_.resize(kept);
}

void Comfort::destroy() {
  if (device_) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    retire();
    for (Sized& s : retired_) drop_sized(s);
    for (Target* t : {&measured_, &history_[0], &history_[1]}) drop_target(*t);
    if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
    for (int step = 0; step < kSteps; ++step) {
      if (pipelines_[step]) fn.vkDestroyPipeline(d, pipelines_[step], nullptr);
      if (passes_[step]) fn.vkDestroyRenderPass(d, passes_[step], nullptr);
      pipelines_[step] = VK_NULL_HANDLE;
      passes_[step] = VK_NULL_HANDLE;
    }
    if (layout_) fn.vkDestroyPipelineLayout(d, layout_, nullptr);
    if (set_layout_) fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
    if (point_sampler_) fn.vkDestroySampler(d, point_sampler_, nullptr);
    if (linear_sampler_) fn.vkDestroySampler(d, linear_sampler_, nullptr);
  }
  retired_.clear();
  pool_ = VK_NULL_HANDLE;
  layout_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  point_sampler_ = linear_sampler_ = VK_NULL_HANDLE;
  loaded_ = Loaded::kNo;
  have_history_ = used_ = false;
  ahead_ = backend::Ahead();
  device_ = nullptr;
  allocator_ = nullptr;
}

}  // namespace bf::render::features::hud
