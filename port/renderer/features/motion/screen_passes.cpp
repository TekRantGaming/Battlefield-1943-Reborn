// Full screen passes over the scene (screen_passes.h).
#include "screen_passes.h"

namespace bf::render::features::motion {

namespace {

constexpr uint32_t kPoolSets = 16;
constexpr VkAccessFlags kWrites = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;

// As the game's targets are used (draw/src/targets.cpp use_state), stage for stage: it records no barrier between two
// reads, so a read of ours must have waited for all the stages that read after it.
void state_of(ScreenUse use, bool depth, VkImageLayout& layout, VkPipelineStageFlags& stages, VkAccessFlags& access) {
  switch (use) {
    case ScreenUse::kSample:
      layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access = VK_ACCESS_SHADER_READ_BIT;
      break;
    case ScreenUse::kDraw:
      if (depth) {
        layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      } else {
        layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      }
      break;
    case ScreenUse::kCopyFrom:
      layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access = VK_ACCESS_TRANSFER_READ_BIT;
      break;
    case ScreenUse::kCopyTo:
      layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access = VK_ACCESS_TRANSFER_WRITE_BIT;
      break;
    case ScreenUse::kStorage:
      layout = VK_IMAGE_LAYOUT_GENERAL;
      stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      break;
  }
}

bool fail(std::string* error, const char* what) {
  if (error) *error = what;
  return false;
}

}  // namespace

bool ScreenPasses::create(backend::Device& device, backend::Allocator& allocator, const uint32_t* vertex,
                          size_t vertex_bytes, std::string* error) {
  destroy();
  if (!device.features.dynamic_rendering) return fail(error, "the device has no dynamic rendering");
  device_ = &device;
  allocator_ = &allocator;
  const auto& fn = device.fn;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = vertex_bytes;
  module.pCode = vertex;
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.maxLod = VK_LOD_CLAMP_NONE;
  bool ok = fn.vkCreateShaderModule(device.handle, &module, nullptr, &vertex_) == VK_SUCCESS;
  if (!ok) vertex_ = VK_NULL_HANDLE;
  for (VkSampler* s : {&point_, &linear_}) {
    const bool linear = s == &linear_;
    sampler.magFilter = sampler.minFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    sampler.mipmapMode = linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (!ok || fn.vkCreateSampler(device.handle, &sampler, nullptr, s) != VK_SUCCESS) {
      ok = false;
      *s = VK_NULL_HANDLE;
    }
  }
  if (!ok) {
    destroy();
    return fail(error, "the triangle's shader or its samplers could not be made");
  }
  return true;
}

void ScreenPasses::destroy() {
  if (!device_) return;
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  device_->wait_idle();
  for (Retired& r : retired_) free_image(r.image);
  retired_.clear();
  for (Program& p : programs_) {
    for (auto& [format, pipeline] : p.pipelines) {
      if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    }
    if (p.pixel) fn.vkDestroyShaderModule(d, p.pixel, nullptr);
    if (p.layout) fn.vkDestroyPipelineLayout(d, p.layout, nullptr);
    if (p.set_layout) fn.vkDestroyDescriptorSetLayout(d, p.set_layout, nullptr);
  }
  programs_.clear();
  for (VkDescriptorPool pool : pools_) fn.vkDestroyDescriptorPool(d, pool, nullptr);
  pools_.clear();
  pool_left_ = 0;
  if (point_) fn.vkDestroySampler(d, point_, nullptr);
  if (linear_) fn.vkDestroySampler(d, linear_, nullptr);
  if (vertex_) fn.vkDestroyShaderModule(d, vertex_, nullptr);
  point_ = linear_ = VK_NULL_HANDLE;
  vertex_ = VK_NULL_HANDLE;
  device_ = nullptr;
  allocator_ = nullptr;
}

int ScreenPasses::add(const ScreenProgram& info, std::string* error) {
  if (!device_ || info.textures > ScreenProgram::kTextures) return -1;
  const auto& fn = device_->fn;
  programs_.push_back({});
  Program& p = programs_.back();
  p.info = info;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = info.pixel_bytes;
  module.pCode = info.pixel;
  bool ok = fn.vkCreateShaderModule(device_->handle, &module, nullptr, &p.pixel) == VK_SUCCESS;
  if (!ok) p.pixel = VK_NULL_HANDLE;
  VkDescriptorSetLayoutBinding bindings[ScreenProgram::kTextures] = {};
  for (uint32_t i = 0; i < info.textures; ++i) {
    bindings[i].binding = i + 1;
    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[i].descriptorCount = 1;
    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[i].pImmutableSamplers = info.linear[i] ? &linear_ : &point_;
  }
  VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set.bindingCount = info.textures;
  set.pBindings = bindings;
  if (ok && fn.vkCreateDescriptorSetLayout(device_->handle, &set, nullptr, &p.set_layout) != VK_SUCCESS) {
    p.set_layout = VK_NULL_HANDLE;
    ok = false;
  }
  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, info.push_bytes};
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.setLayoutCount = 1;
  layout.pSetLayouts = &p.set_layout;
  layout.pushConstantRangeCount = info.push_bytes ? 1 : 0;
  layout.pPushConstantRanges = &push;
  if (ok && fn.vkCreatePipelineLayout(device_->handle, &layout, nullptr, &p.layout) != VK_SUCCESS) {
    p.layout = VK_NULL_HANDLE;
    ok = false;
  }
  if (!ok) {
    fail(error, info.name);
    return -1;
  }
  return int(programs_.size()) - 1;
}

VkPipeline ScreenPasses::pipeline(Program& p, VkFormat format) {
  for (const auto& [made, pipeline] : p.pipelines) {
    if (made == format) return pipeline;
  }
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex_;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = p.pixel;
  stages[0].pName = stages[1].pName = "main";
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
  blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
  if (p.info.over) {
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
  } else {
    blend.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
  }
  VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  const VkPipelineColorBlendAttachmentState blends[2] = {blend, blend};
  const uint32_t targets = p.info.second != VK_FORMAT_UNDEFINED ? 2 : 1;
  color.attachmentCount = targets;
  color.pAttachments = blends;
  const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  const VkFormat formats[2] = {format, p.info.second};
  rendering.colorAttachmentCount = targets;
  rendering.pColorAttachmentFormats = formats;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &samples;
  info.pColorBlendState = &color;
  info.pDynamicState = &dynamic;
  info.layout = p.layout;
  VkPipeline made = VK_NULL_HANDLE;
  if (device_->note(device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &made),
                    p.info.name) != VK_SUCCESS) {
    made = VK_NULL_HANDLE;
  } else {
    ++stats_.pipelines;
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), p.info.name);
  }
  p.pipelines.push_back({format, made});
  return made;
}

bool ScreenPasses::prepare(int program, VkFormat format) {
  return program >= 0 && size_t(program) < programs_.size() && pipeline(programs_[size_t(program)], format);
}

void ScreenPasses::begin() {
  const uint64_t mark = device_->graphics.mark();
  for (Program& p : programs_) {
    for (Set& s : p.sets) {
      if (s.in_use) s.in_use = false, s.point = mark;
    }
  }
  for (Retired& r : retired_) {
    if (r.in_use) r.in_use = false, r.point = mark;
  }
  free_retired();
}

bool ScreenPasses::drained() {
  if (!device_) return true;
  begin();
  if (!retired_.empty()) return false;
  for (const Program& p : programs_) {
    for (const Set& s : p.sets) {
      if (!device_->graphics.passed(s.point)) return false;
    }
  }
  return true;
}

bool ScreenPasses::free_retired() {
  for (size_t i = 0; i < retired_.size();) {
    if (!retired_[i].in_use && device_->graphics.passed(retired_[i].point)) {
      free_image(retired_[i].image);
      retired_.erase(retired_.begin() + ptrdiff_t(i));
    } else {
      ++i;
    }
  }
  return retired_.empty();
}

VkDescriptorSet ScreenPasses::take_set(Program& p) {
  for (Set& s : p.sets) {
    if (!s.in_use && device_->graphics.passed(s.point)) {
      s.in_use = true;
      return s.set;
    }
  }
  const auto& fn = device_->fn;
  if (!pool_left_) {
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kPoolSets * ScreenProgram::kTextures};
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = kPoolSets;
    info.poolSizeCount = 1;
    info.pPoolSizes = &size;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
    pools_.push_back(pool);
    pool_left_ = kPoolSets;
  }
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = pools_.back();
  info.descriptorSetCount = 1;
  info.pSetLayouts = &p.set_layout;
  Set s;
  if (fn.vkAllocateDescriptorSets(device_->handle, &info, &s.set) != VK_SUCCESS) {
    pool_left_ = 0;
    return VK_NULL_HANDLE;
  }
  --pool_left_;
  ++stats_.sets;
  s.in_use = true;
  p.sets.push_back(s);
  return s.set;
}

// ---- Images ----

bool ScreenPasses::make(OwnImage& out, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                        const char* name) {
  if (out.image && out.width == width && out.height == height && out.format == format) return true;
  retire(out);
  if (!device_ || !width || !height) return false;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  OwnImage made;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, made.memory)) return false;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = made.memory.handle;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = format;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &view, nullptr, &made.sampled) != VK_SUCCESS) {
    allocator_->destroy(made.memory);
    return false;
  }
  made.image = made.memory.handle;
  made.attachment = made.sampled;
  made.format = format;
  made.width = width;
  made.height = height;
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(made.image), name);
  ++stats_.images;
  out = made;
  return true;
}

void ScreenPasses::retire(OwnImage& image) {
  if (image.image) retired_.push_back({image, 0, true});
  image = OwnImage();
}

void ScreenPasses::free_image(OwnImage& image) {
  if (before_free_ && image.sampled) before_free_(before_free_context_, image.sampled);
  if (image.sampled) device_->fn.vkDestroyImageView(device_->handle, image.sampled, nullptr);
  if (image.memory.handle) allocator_->destroy(image.memory);
  image = OwnImage();
}

// ---- Recording ----

void ScreenPasses::use(VkCommandBuffer cmd, std::initializer_list<std::pair<ScreenImage*, ScreenUse>> uses) {
  VkImageMemoryBarrier barriers[4];
  uint32_t count = 0;
  VkPipelineStageFlags from = 0, to = 0;
  for (const auto& [image, use] : uses) {
    VkImageLayout layout;
    VkPipelineStageFlags stages;
    VkAccessFlags access;
    state_of(use, (image->aspects & VK_IMAGE_ASPECT_DEPTH_BIT) != 0, layout, stages, access);
    if (image->layout == layout && !(image->access & kWrites) && !(access & kWrites)) {
      // Read in this layout before: only stages that the last barrier did not name need another.
      if ((image->stages & stages) == stages) continue;
    }
    if (count == 4) {
      device_->fn.vkCmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, count, barriers);
      count = 0, from = to = 0;
    }
    VkImageMemoryBarrier& b = barriers[count++];
    b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = image->access & kWrites;
    b.dstAccessMask = access;
    b.oldLayout = image->layout;
    b.newLayout = layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image->image;
    b.subresourceRange = {image->aspects, 0, 1, image->layer, 1};
    from |= image->stages;
    to |= stages;
    image->layout = layout;
    image->stages = stages;
    image->access = access;
  }
  if (count) device_->fn.vkCmdPipelineBarrier(cmd, from, to, 0, 0, nullptr, 0, nullptr, count, barriers);
}

void ScreenPasses::copy(VkCommandBuffer cmd, const ScreenImage& from, const ScreenImage& to) {
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, from.layer, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, to.layer, 1};
  region.extent = {from.width, from.height, 1};
  device_->fn.vkCmdCopyImage(cmd, from.image, from.layout, to.image, to.layout, 1, &region);
}

bool ScreenPasses::draw(VkCommandBuffer cmd, int program, const ScreenImage& target, uint32_t width, uint32_t height,
                        std::initializer_list<const ScreenImage*> inputs, const void* push, bool keep,
                        const ScreenImage* second) {
  if (program < 0 || size_t(program) >= programs_.size()) return false;
  Program& p = programs_[size_t(program)];
  const VkPipeline pipeline = this->pipeline(p, target.format);
  if (!pipeline || inputs.size() != p.info.textures) return false;
  if ((second != nullptr) != (p.info.second != VK_FORMAT_UNDEFINED)) return false;
  const VkDescriptorSet set = take_set(p);
  if (!set) return false;
  const auto& fn = device_->fn;
  VkDescriptorImageInfo images[ScreenProgram::kTextures];
  VkWriteDescriptorSet writes[ScreenProgram::kTextures];
  uint32_t n = 0;
  for (const ScreenImage* input : inputs) {
    images[n] = {VK_NULL_HANDLE, input->sampled, input->layout};
    writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[n].dstSet = set;
    writes[n].dstBinding = n + 1;
    writes[n].descriptorCount = 1;
    writes[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[n].pImageInfo = &images[n];
    ++n;
  }
  fn.vkUpdateDescriptorSets(device_->handle, n, writes, 0, nullptr);
  VkRenderingAttachmentInfo attachments[2];
  for (uint32_t i = 0; i < 2; ++i) {
    const ScreenImage& to = i && second ? *second : target;
    attachments[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachments[i].imageView = to.attachment;
    attachments[i].imageLayout = to.layout;
    attachments[i].loadOp = keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  }
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {width, height}};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = second ? 2 : 1;
  rendering.pColorAttachments = attachments;
  fn.vkCmdBeginRendering(cmd, &rendering);
  const VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {width, height}};
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &set, 0, nullptr);
  if (p.info.push_bytes) {
    fn.vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, p.info.push_bytes, push);
  }
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRendering(cmd);
  ++stats_.passes;
  return true;
}

}  // namespace bf::render::features::motion
