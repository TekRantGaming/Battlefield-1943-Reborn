// See compute.h (task T-0212).
#include "compute.h"

#include <algorithm>
#include <cfloat>
#include <cstring>

namespace bf::render::features::ao {

namespace {

constexpr VkPipelineStageFlags kShaders = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

VkDescriptorType type_of(Slot slot) {
  return slot == Slot::kImage   ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
         : slot == Slot::kInput ? VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT
                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Programs.

bool Program::make_layouts(Work& work, std::initializer_list<Slot> slots) {
  work_ = &work;
  slots_.assign(slots.begin(), slots.end());
  backend::Device& device = work.device();
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  VkDescriptorSetLayoutBinding constants{};
  constants.binding = 0;
  constants.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  constants.descriptorCount = 1;
  constants.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  bindings.push_back(constants);
  // The samplers are immutable, as DiligentCore's immutable samplers of NativeXRenderer's passes.
  const VkSampler point = work.point(), linear = work.linear();
  for (uint32_t i = 0; i < slots_.size(); ++i) {
    VkDescriptorSetLayoutBinding b{};
    b.binding = i + 1;
    b.descriptorType = type_of(slots_[i]);
    b.descriptorCount = 1;
    b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | (slots_[i] == Slot::kInput ? 0 : VK_SHADER_STAGE_COMPUTE_BIT);
    if (slots_[i] == Slot::kPoint) b.pImmutableSamplers = &point;
    if (slots_[i] == Slot::kLinear) b.pImmutableSamplers = &linear;
    bindings.push_back(b);
  }
  VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set.bindingCount = uint32_t(bindings.size());
  set.pBindings = bindings.data();
  if (device.fn.vkCreateDescriptorSetLayout(device.handle, &set, nullptr, &set_layout_) != VK_SUCCESS) {
    set_layout_ = VK_NULL_HANDLE;
    return false;
  }
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.setLayoutCount = 1;
  layout.pSetLayouts = &set_layout_;
  if (device.fn.vkCreatePipelineLayout(device.handle, &layout, nullptr, &layout_) != VK_SUCCESS) {
    layout_ = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

bool Program::compute(Work& work, Code code, std::initializer_list<Slot> slots, const char* name) {
  destroy();
  name_ = name;
  if (!make_layouts(work, slots)) return false;
  backend::Device& device = work.device();
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = code.bytes;
  module.pCode = code.words;
  VkShaderModule shader = VK_NULL_HANDLE;
  if (device.fn.vkCreateShaderModule(device.handle, &module, nullptr, &shader) != VK_SUCCESS) return false;
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = shader;
  info.stage.pName = "main";
  info.layout = layout_;
  const VkResult result = device.fn.vkCreateComputePipelines(device.handle, VK_NULL_HANDLE, 1, &info, nullptr,
                                                             &pipeline_);
  device.fn.vkDestroyShaderModule(device.handle, shader, nullptr);
  if (result != VK_SUCCESS) {
    pipeline_ = VK_NULL_HANDLE;
    backend::log(2, "ao: no pipeline for %s: %s", name, backend::result_name(result));
    return false;
  }
  device.name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pipeline_), name);
  return true;
}

bool Program::graphics(Work& work, Code vertex, Code pixel, std::initializer_list<Slot> slots, Blend blend,
                       const char* name) {
  destroy();
  name_ = name;
  blend_ = blend;
  if (!make_layouts(work, slots)) return false;
  backend::Device& device = work.device();
  auto module = [&](Code code, VkShaderModule& out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.bytes;
    info.pCode = code.words;
    return device.fn.vkCreateShaderModule(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  return module(vertex, vertex_) && module(pixel, pixel_);
}

VkPipeline Program::pipeline_for(VkRenderPass pass, uint32_t samples) {
  auto it = pipelines_.find(pass);
  if (it != pipelines_.end()) return it->second;
  backend::Device& device = work_->device();
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = pixel_;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VkSampleCountFlagBits(std::max(samples, 1u));  // Vulkan's bits are the counts
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState attachment{};
  // The alpha channel is the game's: only red, green and blue are written.
  attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
  if (blend_ == Blend::kAll) attachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
  if (blend_ == Blend::kMultiply) {
    attachment.blendEnable = VK_TRUE;
    attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    attachment.colorBlendOp = VK_BLEND_OP_ADD;
    attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &attachment;
  const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = layout_;
  info.renderPass = pass;
  VkPipeline made = VK_NULL_HANDLE;
  const VkResult result = device.fn.vkCreateGraphicsPipelines(device.handle, VK_NULL_HANDLE, 1, &info, nullptr, &made);
  if (result != VK_SUCCESS) {
    made = VK_NULL_HANDLE;
    backend::log(2, "ao: no pipeline for %s: %s", name_.c_str(), backend::result_name(result));
  } else {
    device.name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), name_.c_str());
  }
  pipelines_[pass] = made;
  return made;
}

void Program::destroy() {
  if (!work_) return;
  backend::Device& device = work_->device();
  const auto& fn = device.fn;
  if (pipeline_) fn.vkDestroyPipeline(device.handle, pipeline_, nullptr);
  for (auto& [pass, pipeline] : pipelines_) {
    if (pipeline) fn.vkDestroyPipeline(device.handle, pipeline, nullptr);
  }
  if (vertex_) fn.vkDestroyShaderModule(device.handle, vertex_, nullptr);
  if (pixel_) fn.vkDestroyShaderModule(device.handle, pixel_, nullptr);
  if (layout_) fn.vkDestroyPipelineLayout(device.handle, layout_, nullptr);
  if (set_layout_) fn.vkDestroyDescriptorSetLayout(device.handle, set_layout_, nullptr);
  pipelines_.clear();
  pipeline_ = VK_NULL_HANDLE;
  vertex_ = pixel_ = VK_NULL_HANDLE;
  layout_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  work_ = nullptr;
}

// ---------------------------------------------------------------------------------------------------------------
// The work of a frame.

bool Work::create(backend::Device& device, uint32_t constant_bytes, uint32_t regions, std::string* error) {
  destroy();
  device_ = &device;
  const auto& fn = device.fn;
  auto fail = [&](const char* what) {
    if (error) *error = std::string("ao: ") + what;
    destroy();
    return false;
  };
  if (!allocator_.create(device, VkDeviceSize(32) << 20)) return fail("no allocator");
  // DiligentCore's SamplerDesc with NativeXRenderer's filters and clamp: lod 0 to FLT_MAX, no bias, no anisotropy,
  // no comparison.
  auto sampler = [&](VkFilter filter, VkSamplerMipmapMode mip, VkSampler& out) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = mip;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.minLod = 0.0f;
    info.maxLod = FLT_MAX;
    return fn.vkCreateSampler(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  if (!sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_) ||
      !sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_)) {
    return fail("no samplers");
  }
  const uint32_t align = uint32_t(std::max<VkDeviceSize>(device.properties.limits.minUniformBufferOffsetAlignment, 16));
  region_bytes_ = (constant_bytes + align - 1) / align * align;
  regions_ = std::max(regions, 1u);
  if (!allocator_.make_buffer(VkDeviceSize(region_bytes_) * regions_ * kPools, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                              backend::MemoryUse::kUpload, constants_) ||
      !constants_.data()) {
    return fail("no constant buffer");
  }
  const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 64},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256},
                                        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 256},
                                        {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 8}};
  for (Pool& p : pools_) {
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = 64;
    info.poolSizeCount = 4;
    info.pPoolSizes = sizes;
    if (fn.vkCreateDescriptorPool(device.handle, &info, nullptr, &p.pool) != VK_SUCCESS) {
      p.pool = VK_NULL_HANDLE;
      return fail("no descriptor pool");
    }
  }
  return true;
}

void Work::destroy() {
  if (!device_) return;
  backend::Device& device = *device_;
  device.wait_idle();
  for (Retired& r : retired_) {
    for (VkImageView v : r.texture.mips) device.fn.vkDestroyImageView(device.handle, v, nullptr);
    if (r.texture.all) device.fn.vkDestroyImageView(device.handle, r.texture.all, nullptr);
    if (r.texture.mip0) device.fn.vkDestroyImageView(device.handle, r.texture.mip0, nullptr);
    allocator_.destroy(r.texture.image);
  }
  retired_.clear();
  for (Pool& p : pools_) {
    if (p.pool) device.fn.vkDestroyDescriptorPool(device.handle, p.pool, nullptr);
    p = Pool();
  }
  if (point_) device.fn.vkDestroySampler(device.handle, point_, nullptr);
  if (linear_) device.fn.vkDestroySampler(device.handle, linear_, nullptr);
  point_ = linear_ = VK_NULL_HANDLE;
  if (constants_.handle) allocator_.destroy(constants_);
  allocator_.destroy();
  device_ = nullptr;
  begun_ = false;
}

bool Work::begin(VkCommandBuffer cmd) {
  (void)cmd;
  if (!device_) return false;
  backend::Device& device = *device_;
  backend::Queue& queue = device.graphics;
  // What was recorded before this call is in a submitted command buffer by now: the queue's last point covers it.
  const uint64_t mark = queue.mark();
  for (Pool& p : pools_) {
    if (p.used && !p.point) p.point = mark;
  }
  for (Retired& r : retired_) {
    if (!r.point) r.point = mark;
  }
  // The images the GPU is past.
  for (size_t i = 0; i < retired_.size();) {
    Retired& r = retired_[i];
    if (!queue.passed(r.point)) {
      ++i;
      continue;
    }
    for (VkImageView v : r.texture.mips) device.fn.vkDestroyImageView(device.handle, v, nullptr);
    if (r.texture.all) device.fn.vkDestroyImageView(device.handle, r.texture.all, nullptr);
    if (r.texture.mip0) device.fn.vkDestroyImageView(device.handle, r.texture.mip0, nullptr);
    allocator_.destroy(r.texture.image);
    retired_.erase(retired_.begin() + ptrdiff_t(i));
  }
  current_ = (current_ + 1) % kPools;
  Pool& p = pools_[current_];
  if (p.used) {
    // Four frames back: passed long ago, unless the GPU is far behind.
    if (!queue.passed(p.point) && !queue.wait(p.point)) return begun_ = false;
    device.fn.vkResetDescriptorPool(device.handle, p.pool, 0);
  }
  p.used = true;
  p.point = 0;
  first_region_ = next_region_ = 0;
  return begun_ = true;
}

bool Work::make(VkCommandBuffer cmd, Texture& out, VkFormat format, uint32_t width, uint32_t height, uint32_t mips,
                const char* name, bool storage, VkImageUsageFlags more) {
  out = Texture();
  backend::Device& device = *device_;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {std::max(width, 1u), std::max(height, 1u), 1};
  info.mipLevels = std::max(mips, 1u);
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0) | more;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_.make_image(info, backend::MemoryUse::kDevice, out.image)) return false;
  device.name(VK_OBJECT_TYPE_IMAGE, uint64_t(out.image.handle), name);
  out.width = info.extent.width;
  out.height = info.extent.height;
  auto view = [&](uint32_t base, uint32_t count, VkImageView& v) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, count, 0, 1};
    return device.fn.vkCreateImageView(device.handle, &vi, nullptr, &v) == VK_SUCCESS;
  };
  bool ok = view(0, info.mipLevels, out.all) && view(0, 1, out.mip0);
  out.mips.assign(info.mipLevels, VK_NULL_HANDLE);
  for (uint32_t m = 0; ok && m < info.mipLevels; ++m) ok = view(m, 1, out.mips[m]);
  if (!ok) {
    retire(out);
    return false;
  }
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = 0;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                          VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = out.image.handle;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, info.mipLevels, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, kShaders | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);
  return true;
}

void Work::retire(Texture& texture) {
  if (texture.image.handle || texture.all || texture.mip0 || !texture.mips.empty()) {
    retired_.push_back({texture, 0});
  }
  texture = Texture();
}

bool Work::write_constants(std::initializer_list<std::pair<const void*, uint32_t>> blocks) {
  if (!begun_ || next_region_ + blocks.size() > regions_) return false;
  first_region_ = next_region_;
  // The frame's part of the buffer is its pool's: begin() waited until the GPU was past the pool's last use. The writes
  // are seen by the submit that comes after them.
  for (const auto& [data, bytes] : blocks) {
    const VkDeviceSize at = VkDeviceSize(current_ * regions_ + next_region_) * region_bytes_;
    const uint32_t size = std::min(bytes, region_bytes_);
    std::memcpy(constants_.data() + at, data, size);
    allocator_.flush(constants_.memory, at, size);
    ++next_region_;
  }
  return true;
}

bool Work::offset_of(uint32_t region, uint32_t& offset) const {
  if (first_region_ + region >= next_region_) return false;
  offset = (current_ * regions_ + first_region_ + region) * region_bytes_;
  return true;
}

VkDescriptorSet Work::set_for(Program& program, std::initializer_list<View> views) {
  if (!begun_ || views.size() != program.slots_.size()) return VK_NULL_HANDLE;
  backend::Device& device = *device_;
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = pools_[current_].pool;
  info.descriptorSetCount = 1;
  info.pSetLayouts = &program.set_layout_;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (device.fn.vkAllocateDescriptorSets(device.handle, &info, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
  std::vector<VkWriteDescriptorSet> writes;
  std::vector<VkDescriptorImageInfo> images(views.size());
  VkDescriptorBufferInfo buffer{constants_.handle, 0, region_bytes_};
  VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  w.dstSet = set;
  w.dstBinding = 0;
  w.descriptorCount = 1;
  w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  w.pBufferInfo = &buffer;
  writes.push_back(w);
  uint32_t i = 0;
  for (const View& v : views) {
    if (!v.view) return VK_NULL_HANDLE;
    images[i].imageView = v.view;
    images[i].imageLayout = v.layout;
    VkWriteDescriptorSet t{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    t.dstSet = set;
    t.dstBinding = i + 1;
    t.descriptorCount = 1;
    t.descriptorType = type_of(program.slots_[i]);
    t.pImageInfo = &images[i];
    writes.push_back(t);
    ++i;
  }
  device.fn.vkUpdateDescriptorSets(device.handle, uint32_t(writes.size()), writes.data(), 0, nullptr);
  return set;
}

bool Work::dispatch(VkCommandBuffer cmd, Program& program, uint32_t region, std::initializer_list<View> views,
                    uint32_t groups_x, uint32_t groups_y, After after) {
  uint32_t offset = 0;
  if (!program.pipeline_ || !offset_of(region, offset)) return false;
  const VkDescriptorSet set = set_for(program, views);
  if (!set) return false;
  const auto& fn = device_->fn;
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline_);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout_, 0, 1, &set, 1, &offset);
  fn.vkCmdDispatch(cmd, std::max(groups_x, 1u), std::max(groups_y, 1u), 1);
  if (after == After::kNothing) {
    if (timer_) timer_->passed(cmd, program.name_);
    return true;
  }
  // The writes since the last barrier, for the next pass, copy or draw; and the next pass's writes after their reads.
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                          VK_ACCESS_TRANSFER_WRITE_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, kShaders | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                          &barrier, 0, nullptr, 0, nullptr);
  if (timer_) timer_->passed(cmd, program.name_);
  return true;
}

bool Work::draw(VkCommandBuffer cmd, Program& program, VkRenderPass pass, uint32_t region,
                std::initializer_list<View> views, int32_t x, int32_t y, uint32_t width, uint32_t height,
                uint32_t samples) {
  uint32_t offset = 0;
  if (!offset_of(region, offset)) return false;
  const VkPipeline pipeline = program.pipeline_for(pass, samples);
  if (!pipeline) return false;
  const VkDescriptorSet set = set_for(program, views);
  if (!set) return false;
  const auto& fn = device_->fn;
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, program.layout_, 0, 1, &set, 1, &offset);
  // NativeXRenderer's Viewport (depth 0 to 1) and scissor of the picture.
  VkViewport viewport{float(x), float(y), float(width), float(height), 0.0f, 1.0f};
  VkRect2D scissor{{x, y}, {width, height}};
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  if (timer_) timer_->passed(cmd, program.name_);
  return true;
}

void Work::after_transfer(VkCommandBuffer cmd) {
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, kShaders | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                   1, &barrier, 0, nullptr, 0, nullptr);
  if (timer_) timer_->passed(cmd, "copy");
}

}  // namespace bf::render::features::ao
