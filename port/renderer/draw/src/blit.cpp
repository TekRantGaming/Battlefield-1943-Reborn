// The copies of a resolve on the host (task T-0041). blit.h says what is done and where the rules come from.
#include "blit.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace bf::render::draw {

namespace {

// The SPIR-V of ../shaders, written by test/run.py (kBlitVertex and the nine pixel shaders).
#include "blit_spirv.inc"

struct Code {
  const uint32_t* words;
  size_t bytes;
};

Code pixel_code(BlitSource kind) {
  switch (kind) {
    case BlitSource::kColor: return {kBlitColor, sizeof(kBlitColor)};
    case BlitSource::kDepth: return {kBlitDepth, sizeof(kBlitDepth)};
    case BlitSource::kColorScaled: return {kBlitColorScaled, sizeof(kBlitColorScaled)};
    case BlitSource::kDepthScaled: return {kBlitDepthScaled, sizeof(kBlitDepthScaled)};
    case BlitSource::kDepthStencilPacked: return {kBlitDepthStencilPacked, sizeof(kBlitDepthStencilPacked)};
    case BlitSource::kColorMsaa: return {kBlitColorMsaa, sizeof(kBlitColorMsaa)};
    case BlitSource::kDepthMsaaToDepth: return {kBlitDepthMsaaToDepth, sizeof(kBlitDepthMsaaToDepth)};
    case BlitSource::kDepthToDepth: return {kBlitDepthToDepth, sizeof(kBlitDepthToDepth)};
    case BlitSource::kColorDelta: return {kBlitColorDelta, sizeof(kBlitColorDelta)};
    case BlitSource::kCount: break;
  }
  return {nullptr, 0};
}

// Binding 0 the color source (linear filter), 1 the depth source, 2 the stencil (point filter); for host MSAA
// (T-0222) 3 a multisampled color source, 4 a multisampled depth source, 5 kColorDelta's `before` (point filter, only
// fetched).
constexpr uint32_t kBindings = 6;
constexpr uint32_t kBindingColor = 0, kBindingDepth = 1, kBindingStencil = 2, kBindingColorMs = 3,
                   kBindingDepthMs = 4, kBindingBefore = 5;

// The binding a kind reads its source through.
uint32_t source_binding(BlitSource kind) {
  switch (kind) {
    case BlitSource::kColor:
    case BlitSource::kColorScaled:
    case BlitSource::kColorDelta:
      return kBindingColor;
    case BlitSource::kColorMsaa: return kBindingColorMs;
    case BlitSource::kDepthMsaaToDepth: return kBindingDepthMs;
    default: return kBindingDepth;
  }
}

void fail(std::string* error, const char* what, VkResult result) {
  if (error) *error = std::string(what) + ": " + backend::result_name(result);
}

}  // namespace

BlitConstants blit_constants(const BlitRect& from, const BlitRect& to, const BlitOptions& options) {
  BlitConstants c{};
  c.source[0] = from.x;
  c.source[1] = from.y;
  c.source[2] = int32_t(from.width);
  c.source[3] = int32_t(from.height);
  c.target[0] = to.x;
  c.target[1] = to.y;
  c.target[2] = options.swap_red_blue ? 1 : 0;
  c.target[3] = int32_t(options.swizzle);
  c.values[0] = options.scale;
  c.values[1] = options.float_7e3 ? 1.0f : 0.0f;
  c.values[2] = options.fixed16 ? 1.0f : 0.0f;
  c.values[3] = options.depth_float24 ? 1.0f : 0.0f;
  c.msaa[0] = int32_t(options.samples);
  c.msaa[1] = options.sample;
  return c;
}

bool blit_scissor(const BlitRect& to, uint32_t target_width, uint32_t target_height, VkRect2D& out) {
  // NativeXRenderer's scissor is the rectangle as it is; pixels outside the target are not drawn either way.
  const int64_t x1 = std::max<int64_t>(to.x, 0), y1 = std::max<int64_t>(to.y, 0);
  const int64_t x2 = std::min<int64_t>(int64_t(to.x) + to.width, target_width);
  const int64_t y2 = std::min<int64_t>(int64_t(to.y) + to.height, target_height);
  if (x2 <= x1 || y2 <= y1) return false;
  out.offset = {int32_t(x1), int32_t(y1)};
  out.extent = {uint32_t(x2 - x1), uint32_t(y2 - y1)};
  return true;
}

bool Blitter::create(backend::Device& device, backend::Queue& queue, std::string* error, uint32_t sets_per_pool) {
  destroy();
  device_ = &device;
  queue_ = &queue;
  sets_per_pool_ = sets_per_pool ? sets_per_pool : 1;
  const auto& fn = device.fn;
  const VkDevice d = device.handle;

  auto module = [&](const uint32_t* words, size_t bytes, VkShaderModule& out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = words;
    const VkResult result = fn.vkCreateShaderModule(d, &info, nullptr, &out);
    if (result != VK_SUCCESS) fail(error, "vkCreateShaderModule", result);
    return result == VK_SUCCESS;
  };
  bool ok = module(kBlitVertex, sizeof(kBlitVertex), vertex_);
  for (size_t k = 0; ok && k < size_t(BlitSource::kCount); ++k) {
    const Code code = pixel_code(BlitSource(k));
    ok = module(code.words, code.bytes, pixel_[k]);
  }

  // NativeXRenderer's two immutable samplers, as DiligentCore makes them from its SamplerDesc: linear or point in
  // every filter, clamped to the edge, every level.
  auto sampler = [&](VkFilter filter, VkSamplerMipmapMode mip, VkSampler& out) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = mip;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.minLod = 0.0f;
    info.maxLod = FLT_MAX;
    const VkResult result = fn.vkCreateSampler(d, &info, nullptr, &out);
    if (result != VK_SUCCESS) fail(error, "vkCreateSampler", result);
    return result == VK_SUCCESS;
  };
  ok = ok && sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_);
  ok = ok && sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_);

  if (ok) {
    const VkSampler immutable[kBindings] = {linear_, point_, point_, point_, point_, point_};
    VkDescriptorSetLayoutBinding bindings[kBindings] = {};
    for (uint32_t b = 0; b < kBindings; ++b) {
      bindings[b].binding = b;
      bindings[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      bindings[b].descriptorCount = 1;
      bindings[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
      bindings[b].pImmutableSamplers = &immutable[b];
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = kBindings;
    info.pBindings = bindings;
    const VkResult result = fn.vkCreateDescriptorSetLayout(d, &info, nullptr, &set_layout_);
    if (result != VK_SUCCESS) fail(error, "vkCreateDescriptorSetLayout", result);
    ok = result == VK_SUCCESS;
  }
  if (ok) {
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(BlitConstants)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &set_layout_;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    const VkResult result = fn.vkCreatePipelineLayout(d, &info, nullptr, &layout_);
    if (result != VK_SUCCESS) fail(error, "vkCreatePipelineLayout", result);
    ok = result == VK_SUCCESS;
  }
  if (ok && !next_pool()) {
    if (error) *error = "vkCreateDescriptorPool failed";
    ok = false;
  }
  if (!ok) destroy();
  return ok;
}

void Blitter::rehearse(backend::Device& device) {
  Blitter trial;
  if (!trial.create(device, device.graphics, nullptr, 1)) return;
  trial.pipeline(BlitSource::kDepth, VK_FORMAT_R32_SFLOAT, VK_SAMPLE_COUNT_1_BIT);
  for (const VkFormat format : {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8_UNORM, VK_FORMAT_R32G32B32A32_SFLOAT}) {
    trial.pipeline(BlitSource::kColor, format, VK_SAMPLE_COUNT_1_BIT);
  }
}

void Blitter::rehearse_settings(backend::Device& device, bool unorm24) {
  Blitter trial;
  if (!trial.create(device, device.graphics, nullptr, 1)) return;
  // What the drawing thread made itself in a match in which each setting of the picture was changed once (24 Dec 2026).
  trial.pipeline(BlitSource::kDepthMsaaToDepth, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_SAMPLE_COUNT_1_BIT);
  if (unorm24) trial.pipeline(BlitSource::kDepthMsaaToDepth, VK_FORMAT_D24_UNORM_S8_UINT, VK_SAMPLE_COUNT_1_BIT);
  trial.pipeline(BlitSource::kColorMsaa, VK_FORMAT_R16G16B16A16_SFLOAT, VK_SAMPLE_COUNT_1_BIT);
  trial.pipeline(BlitSource::kColorMsaa, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT);
  trial.pipeline(BlitSource::kColorScaled, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT);
  for (const VkSampleCountFlagBits samples : {VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_2_BIT}) {
    trial.pipeline(BlitSource::kColorDelta, VK_FORMAT_R16G16B16A16_SFLOAT, samples);
    trial.pipeline(BlitSource::kColor, VK_FORMAT_R8G8B8A8_UNORM, samples);
  }
}

void Blitter::destroy() {
  if (device_) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    for (VkFramebuffer f : open_framebuffers_) fn.vkDestroyFramebuffer(d, f, nullptr);
    for (const Closed& c : closed_framebuffers_) fn.vkDestroyFramebuffer(d, c.framebuffer, nullptr);
    for (Pool& p : pools_) fn.vkDestroyDescriptorPool(d, p.pool, nullptr);
    for (auto& [key, pipeline] : pipelines_) {
      if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    }
    for (auto& [format, pass] : passes_) fn.vkDestroyRenderPass(d, pass, nullptr);
    if (layout_) fn.vkDestroyPipelineLayout(d, layout_, nullptr);
    if (set_layout_) fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
    if (linear_) fn.vkDestroySampler(d, linear_, nullptr);
    if (point_) fn.vkDestroySampler(d, point_, nullptr);
    if (vertex_) fn.vkDestroyShaderModule(d, vertex_, nullptr);
    for (VkShaderModule& m : pixel_) {
      if (m) fn.vkDestroyShaderModule(d, m, nullptr);
      m = VK_NULL_HANDLE;
    }
  }
  open_framebuffers_.clear();
  closed_framebuffers_.clear();
  pools_.clear();
  pipelines_.clear();
  passes_.clear();
  current_ = SIZE_MAX;
  layout_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  linear_ = point_ = VK_NULL_HANDLE;
  vertex_ = VK_NULL_HANDLE;
  device_ = nullptr;
  queue_ = nullptr;
  stats_ = Stats();
}

VkRenderPass Blitter::render_pass(VkFormat format, VkSampleCountFlagBits samples, bool depth) {
  const auto key = std::make_tuple(format, samples, depth);
  auto found = passes_.find(key);
  if (found != passes_.end()) return found->second;
  // The one color attachment, loaded and stored: the copy changes only its rectangle. Its load waits for the color
  // writes before it (an earlier copy into the same texture). The caller's barriers order the rest: the source's
  // writes before, and the reads of the target after. A depth target (the MSAA copies of depth) the same way, its
  // depth and its stencil loaded and stored: the copy writes the depth alone.
  const VkImageLayout layout =
      depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentDescription attachment{};
  attachment.format = format;
  attachment.samples = samples;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = depth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = depth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = layout;
  attachment.finalLayout = layout;
  const VkAttachmentReference reference{0, layout};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = depth ? 0 : 1;
  subpass.pColorAttachments = depth ? nullptr : &reference;
  subpass.pDepthStencilAttachment = depth ? &reference : nullptr;
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = 1;
  info.pAttachments = &attachment;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  VkSubpassDependency before{};
  before.srcSubpass = VK_SUBPASS_EXTERNAL;
  before.dstSubpass = 0;
  if (depth) {
    before.srcStageMask = before.dstStageMask =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    before.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  } else {
    before.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    before.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    before.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  }
  info.dependencyCount = 1;
  info.pDependencies = &before;
  VkRenderPass pass = VK_NULL_HANDLE;
  if (device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &pass) != VK_SUCCESS) pass = VK_NULL_HANDLE;
  if (pass) passes_[key] = pass;
  return pass;
}

VkPipeline Blitter::pipeline(BlitSource kind, VkFormat format, VkSampleCountFlagBits samples) {
  const auto key = std::make_tuple(kind, format, samples);
  auto found = pipelines_.find(key);
  if (found != pipelines_.end()) return found->second;
  VkPipeline& made = pipelines_[key];
  const bool depth_target = blit_writes_depth(kind);
  const VkRenderPass pass = render_pass(format, samples, depth_target);
  if (!pass) return VK_NULL_HANDLE;

  // As NativeXRenderer's GetPipeline: the target's samples, a triangle list, no culling, the scissor on. A color
  // target: no depth or stencil, every channel written, no blending except kColorDelta's (one and one, added). A
  // depth target (kDepthToDepth, kDepthMsaaToDepth): no color, the depth tested always and written, no stencil.
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = pixel_[size_t(kind)];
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
  multisample.rasterizationSamples = samples;
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = depth_target ? VK_TRUE : VK_FALSE;
  depth.depthWriteEnable = depth_target ? VK_TRUE : VK_FALSE;
  depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
  if (kind == BlitSource::kColorDelta) {
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.srcAlphaBlendFactor = blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.colorBlendOp = blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = depth_target ? 0 : 1;
  blend.pAttachments = depth_target ? nullptr : &blend_attachment;
  const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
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
  info.subpass = 0;
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) !=
      VK_SUCCESS) {
    made = VK_NULL_HANDLE;
    backend::log(2, "blit: no pipeline for source %d, target format %d and %d samples", int(kind), int(format),
                 int(samples));
  } else {
    char name[64];
    std::snprintf(name, sizeof(name), "blit %d to format %d, samples %d", int(kind), int(format), int(samples));
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), name);
    ++stats_.pipelines;
  }
  return made;
}

bool Blitter::next_pool() {
  if (current_ != SIZE_MAX) pools_[current_].full = true;
  current_ = SIZE_MAX;
  // A full pool whose sets the queue has read: reset, and used again.
  for (size_t i = 0; i < pools_.size(); ++i) {
    Pool& p = pools_[i];
    if (!p.full || p.open || !queue_->passed(p.point)) continue;
    if (device_->fn.vkResetDescriptorPool(device_->handle, p.pool, 0) != VK_SUCCESS) return false;
    p.full = false;
    p.used = 0;
    current_ = i;
    return true;
  }
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sets_per_pool_ * kBindings};
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = sets_per_pool_;
  info.poolSizeCount = 1;
  info.pPoolSizes = &size;
  Pool p;
  if (device_->fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &p.pool) != VK_SUCCESS) return false;
  pools_.push_back(p);
  ++stats_.pools;
  current_ = pools_.size() - 1;
  return true;
}

VkDescriptorSet Blitter::allocate_set() {
  if (current_ != SIZE_MAX && pools_[current_].used == sets_per_pool_ && !next_pool()) return VK_NULL_HANDLE;
  if (current_ == SIZE_MAX && !next_pool()) return VK_NULL_HANDLE;
  Pool& p = pools_[current_];
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = p.pool;
  info.descriptorSetCount = 1;
  info.pSetLayouts = &set_layout_;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (device_->fn.vkAllocateDescriptorSets(device_->handle, &info, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
  ++p.used;
  p.open = true;
  return set;
}

bool Blitter::copy(VkCommandBuffer cmd, BlitSource kind, VkImageView source, VkImageView stencil,
                   const BlitRect& from, const BlitTarget& target, const BlitRect& to, const BlitOptions& options) {
  // NativeXRenderer's Copy draws nothing without a source, a target or a rectangle to write.
  VkRect2D scissor;
  if (!device_ || size_t(kind) >= size_t(BlitSource::kCount) || !source || !target.view ||
      (kind == BlitSource::kDepthStencilPacked && !stencil) || (kind == BlitSource::kColorDelta && !options.before) ||
      !to.width || !to.height || !blit_scissor(to, target.width, target.height, scissor)) {
    ++stats_.skipped;
    return false;
  }
  const VkPipeline pipe = pipeline(kind, target.format, target.samples);
  const VkDescriptorSet set = pipe ? allocate_set() : VK_NULL_HANDLE;
  if (!set) {
    ++stats_.skipped;
    return false;
  }
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;

  // The source through its kind's binding (source_binding); the stencil through binding 2, kColorDelta's `before`
  // through binding 5.
  VkDescriptorImageInfo images[2] = {};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  const bool second = kind == BlitSource::kDepthStencilPacked || kind == BlitSource::kColorDelta;
  const uint32_t write_count = second ? 2 : 1;
  for (uint32_t w = 0; w < write_count; ++w) {
    images[w].imageView = w == 0 ? source : kind == BlitSource::kColorDelta ? options.before : stencil;
    images[w].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    writes[w].dstSet = set;
    writes[w].dstBinding =
        w == 0 ? source_binding(kind) : kind == BlitSource::kColorDelta ? kBindingBefore : kBindingStencil;
    writes[w].descriptorCount = 1;
    writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[w].pImageInfo = &images[w];
  }
  fn.vkUpdateDescriptorSets(d, write_count, writes, 0, nullptr);

  VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fb.renderPass = render_pass(target.format, target.samples, blit_writes_depth(kind));
  fb.attachmentCount = 1;
  fb.pAttachments = &target.view;
  fb.width = target.width;
  fb.height = target.height;
  fb.layers = 1;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  if (fn.vkCreateFramebuffer(d, &fb, nullptr, &framebuffer) != VK_SUCCESS) {
    ++stats_.skipped;
    return false;
  }
  open_framebuffers_.push_back(framebuffer);

  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = fb.renderPass;
  begin.framebuffer = framebuffer;
  begin.renderArea = scissor;
  fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
  const BlitConstants constants = blit_constants(from, to, options);
  fn.vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
  // The destination rectangle, flipped in y as DiligentCore flips it.
  VkViewport viewport{};
  viewport.x = float(to.x);
  viewport.y = float(to.y) + float(to.height);
  viewport.width = float(to.width);
  viewport.height = -float(to.height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);
  ++stats_.copies;
  return true;
}

void Blitter::close(uint64_t point) {
  if (!device_) return;
  for (Pool& p : pools_) {
    if (!p.open) continue;
    p.point = point;
    p.open = false;
  }
  for (VkFramebuffer f : open_framebuffers_) closed_framebuffers_.push_back({f, point});
  open_framebuffers_.clear();
  retire();
}

void Blitter::retire() {
  size_t kept = 0;
  for (const Closed& c : closed_framebuffers_) {
    if (queue_->passed(c.point)) {
      device_->fn.vkDestroyFramebuffer(device_->handle, c.framebuffer, nullptr);
    } else {
      closed_framebuffers_[kept++] = c;
    }
  }
  closed_framebuffers_.resize(kept);
}

}  // namespace bf::render::draw
