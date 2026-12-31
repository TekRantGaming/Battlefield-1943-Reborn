// The GPU passes of our present (task T-0210). passes.h says what is done and where the rules come from.
#include "passes.h"

#include <algorithm>
#include <cfloat>
#include <cstring>

namespace bf::render::present {
namespace {

// The SPIR-V of ../shaders, written by test/run.py.
#include "present_spirv.inc"

struct Code {
  const uint32_t* words;
  size_t bytes;
};

Code pixel_code(PixelPass pass) {
  switch (pass) {
    case PixelPass::kGamma: return {kGammaPixel, sizeof(kGammaPixel)};
    case PixelPass::kEasu: return {kEasuPixel, sizeof(kEasuPixel)};
    case PixelPass::kRcas: return {kRcasPixel, sizeof(kRcasPixel)};
    case PixelPass::kCas: return {kCasPixel, sizeof(kCasPixel)};
    case PixelPass::kOverlay: return {kOverlayPixel, sizeof(kOverlayPixel)};
    case PixelPass::kLayer: return {kLayerPixel, sizeof(kLayerPixel)};
    case PixelPass::kCount: break;
  }
  return {nullptr, 0};
}

const char* pass_name(PixelPass pass) {
  constexpr const char* kNames[] = {"present ramp", "present FSR EASU", "present FSR RCAS", "present CAS", "present overlay", "present layer"};
  static_assert(sizeof(kNames) / sizeof(kNames[0]) == size_t(PixelPass::kCount));
  return kNames[size_t(pass)];
}

// NIS's modules for its block sizes: NVIDIA's 128 threads, AMD's and Intel's 256 (rules.h nis_blocks).
Code nis_code(bool scaler, uint32_t threads) {
  if (scaler) {
    return threads == 128 ? Code{kNisScaler128, sizeof(kNisScaler128)} : Code{kNisScaler256, sizeof(kNisScaler256)};
  }
  return threads == 128 ? Code{kNisSharpen128, sizeof(kNisSharpen128)} : Code{kNisSharpen256, sizeof(kNisSharpen256)};
}

// The same module for a storage image of the window's format: the one word of it that names the format.
std::vector<uint32_t> for_window(const Code& code) {
  constexpr uint32_t kOpTypeImage = 25, kStorage = 2, kRgba16f = 2, kRgba8 = 4;
  std::vector<uint32_t> words(code.words, code.words + code.bytes / sizeof(uint32_t));
  for (size_t i = 5; i < words.size() && words[i] >> 16; i += words[i] >> 16) {
    if ((words[i] & 0xFFFF) != kOpTypeImage) continue;
    if (words[i + 7] == kStorage && words[i + 8] == kRgba16f) words[i + 8] = kRgba8;
  }
  return words;
}

constexpr uint32_t kSetsPerPool = 256;
constexpr uint32_t kPushBytes = 48;  // the largest push constants of the pixel passes

void fail(std::string* error, const char* what, VkResult result) {
  if (error) *error = std::string(what) + ": " + backend::result_name(result);
}

VkRect2D whole(const PassTarget& target) { return {{0, 0}, {target.width, target.height}}; }

// The pixels of `to` within the target, as DiligentCore's scissor of the rectangle leaves them. False when none.
bool clip(const Rect& to, uint32_t width, uint32_t height, VkRect2D& out) {
  const int64_t x1 = std::max<int64_t>(to.x, 0), y1 = std::max<int64_t>(to.y, 0);
  const int64_t x2 = std::min<int64_t>(int64_t(to.x) + to.width, width);
  const int64_t y2 = std::min<int64_t>(int64_t(to.y) + to.height, height);
  if (x2 <= x1 || y2 <= y1) return false;
  out.offset = {int32_t(x1), int32_t(y1)};
  out.extent = {uint32_t(x2 - x1), uint32_t(y2 - y1)};
  return true;
}

}  // namespace

bool Passes::create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& upload, NisArch arch,
                    std::string* error) {
  destroy();
  device_ = &device;
  queue_ = &device.graphics;
  allocator_ = &allocator;
  nis_scaler_ = present::nis_blocks(arch, true);
  nis_sharpen_ = present::nis_blocks(arch, false);
  const auto& fn = device.fn;
  const VkDevice d = device.handle;
  // NIS may fail alone: on a GPU that cannot run it the rest is made, and nis_runs says so (D158).
  std::string nis_error;
  auto module = [&](const Code& code, VkShaderModule& out, std::string* why) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.bytes;
    info.pCode = code.words;
    const VkResult result = fn.vkCreateShaderModule(d, &info, nullptr, &out);
    if (result != VK_SUCCESS) fail(why, "vkCreateShaderModule", result);
    return result == VK_SUCCESS;
  };
  bool ok = module({kPresentVertex, sizeof(kPresentVertex)}, vertex_, error) &&
            module({kOverlayVertex, sizeof(kOverlayVertex)}, overlay_vertex_, error);
  for (size_t p = 0; ok && p < size_t(PixelPass::kCount); ++p) ok = module(pixel_code(PixelPass(p)), pixel_[p], error);
  const Code nis_codes[2] = {nis_code(false, nis_sharpen_.threads), nis_code(true, nis_scaler_.threads)};
  bool nis = ok && module(nis_codes[0], nis_modules_[0], &nis_error) &&
             module(nis_codes[1], nis_modules_[1], &nis_error);
  // Without these two NIS writes an image of ours, which a pass copies into the window (nis_writes).
  for (int s = 0; nis && s < 2; ++s) {
    const std::vector<uint32_t> words = for_window(nis_codes[s]);
    module({words.data(), words.size() * sizeof(uint32_t)}, nis_modules_[2 + s], nullptr);
  }

  // NativeXRenderer's immutable samplers as DiligentCore makes them from its SamplerDesc: linear or point in every
  // filter, clamped to the edge, every level.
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
  ok = ok && sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_) &&
       sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_);

  // The pixel passes and the overlay: binding 0 the source (linear), binding 1 the ramp (point).
  if (ok) {
    const VkSampler immutable[2] = {linear_, point_};
    VkDescriptorSetLayoutBinding bindings[2] = {};
    for (uint32_t b = 0; b < 2; ++b) {
      bindings[b].binding = b;
      bindings[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      bindings[b].descriptorCount = 1;
      bindings[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
      bindings[b].pImmutableSamplers = &immutable[b];
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 2;
    info.pBindings = bindings;
    const VkResult result = fn.vkCreateDescriptorSetLayout(d, &info, nullptr, &pixel_layout_);
    if (result != VK_SUCCESS) fail(error, "vkCreateDescriptorSetLayout", result);
    ok = result == VK_SUCCESS;
  }
  // NIS: the sampler, the input, the output, the two coefficient textures.
  if (ok && nis) {
    VkDescriptorSetLayoutBinding bindings[5] = {};
    const VkDescriptorType types[5] = {VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                       VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
    for (uint32_t b = 0; b < 5; ++b) {
      bindings[b].binding = b;
      bindings[b].descriptorType = types[b];
      bindings[b].descriptorCount = 1;
      bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    bindings[0].pImmutableSamplers = &linear_;
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = 5;
    info.pBindings = bindings;
    const VkResult result = fn.vkCreateDescriptorSetLayout(d, &info, nullptr, &nis_layout_);
    if (result != VK_SUCCESS) fail(&nis_error, "vkCreateDescriptorSetLayout", result);
    nis = result == VK_SUCCESS;
  }
  auto pipeline_layout = [&](VkDescriptorSetLayout set, VkShaderStageFlags stages, uint32_t bytes,
                             VkPipelineLayout& out, std::string* why) {
    const VkPushConstantRange range{stages, 0, bytes};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &set;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    const VkResult result = fn.vkCreatePipelineLayout(d, &info, nullptr, &out);
    if (result != VK_SUCCESS) fail(why, "vkCreatePipelineLayout", result);
    return result == VK_SUCCESS;
  };
  ok = ok && pipeline_layout(pixel_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, kPushBytes,
                             pixel_pipeline_layout_, error);
  nis = ok && nis &&
        pipeline_layout(nis_layout_, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(NisConfig), nis_pipeline_layout_, &nis_error);

  // NIS's compute pipelines do not depend on a target: made now, so a GPU that cannot run them shows at once (D158).
  const VkBool32 window = VK_TRUE;
  const VkSpecializationMapEntry window_entry{0, 0, sizeof(window)};
  const VkSpecializationInfo window_constants{1, &window_entry, sizeof(window), &window};
  for (int s = 0; nis && s < 4; ++s) {
    if (!nis_modules_[s]) continue;
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = nis_modules_[s];
    info.stage.pName = "main";
    if (s >= 2) info.stage.pSpecializationInfo = &window_constants;
    info.layout = nis_pipeline_layout_;
    const VkResult result = fn.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &info, nullptr, &nis_pipelines_[s]);
    if (result != VK_SUCCESS) {
      nis_pipelines_[s] = VK_NULL_HANDLE;
      if (s < 2) fail(&nis_error, "vkCreateComputePipelines", result);
      nis = s >= 2;
      continue;
    }
    ++stats_.pipelines;
    constexpr const char* kNames[4] = {"present NIS sharpen", "present NIS scale", "present NIS sharpen window",
                                       "present NIS scale window"};
    device.name(VK_OBJECT_TYPE_PIPELINE, uint64_t(nis_pipelines_[s]), kNames[s]);
  }

  // NIS's filter coefficients: 64 rows of 8 floats, as RGBA32F textures 2 texels wide (NativeXRenderer's).
  auto coefficients = [&](const float (*data)[kNisFilterSize], backend::Image& image, VkImageView& view) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    info.extent = {kNisFilterSize / 4, kNisPhases, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!allocator.make_image(info, backend::MemoryUse::kDevice, image)) {
      nis_error = "the NIS coefficient image";
      return false;
    }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image.handle;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = info.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (fn.vkCreateImageView(d, &vi, nullptr, &view) != VK_SUCCESS) return false;
    backend::Buffer staging;
    const VkDeviceSize bytes = sizeof(float) * kNisPhases * kNisFilterSize;
    if (!allocator.make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, staging)) {
      return false;
    }
    std::memcpy(staging.data(), data, bytes);
    allocator.flush(staging.memory);
    VkCommandBuffer cmd = upload.begin();
    if (!cmd) {
      allocator.destroy(staging);
      return false;
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.handle;
    barrier.subresourceRange = vi.subresourceRange;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = info.extent;
    fn.vkCmdCopyBufferToImage(cmd, staging.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                            nullptr, 1, &barrier);
    const uint64_t point = upload.submit(cmd);
    const bool done = point && upload.queue().wait(point);
    allocator.destroy(staging);
    return done;
  };
  nis_runs_ = ok && nis && coefficients(kNisCoefScale, coef_scaler_, coef_scaler_view_) &&
              coefficients(kNisCoefUsm, coef_usm_, coef_usm_view_);
  nis_error_ = nis_runs_ ? std::string() : nis_error.empty() ? "its coefficients could not be made" : nis_error;
  if (ok && !next_pool()) {
    if (error) *error = "vkCreateDescriptorPool failed";
    ok = false;
  }
  if (!ok) destroy();
  return ok;
}

void Passes::destroy() {
  if (device_) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    for (VkFramebuffer f : open_framebuffers_) fn.vkDestroyFramebuffer(d, f, nullptr);
    for (const Closed& c : closed_framebuffers_) fn.vkDestroyFramebuffer(d, c.framebuffer, nullptr);
    for (Pool& p : pools_) fn.vkDestroyDescriptorPool(d, p.pool, nullptr);
    for (auto& [key, pipeline] : pipelines_) {
      if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    }
    for (VkPipeline& p : nis_pipelines_) {
      if (p) fn.vkDestroyPipeline(d, p, nullptr);
      p = VK_NULL_HANDLE;
    }
    for (auto& [key, pass] : passes_) fn.vkDestroyRenderPass(d, pass, nullptr);
    if (pixel_pipeline_layout_) fn.vkDestroyPipelineLayout(d, pixel_pipeline_layout_, nullptr);
    if (nis_pipeline_layout_) fn.vkDestroyPipelineLayout(d, nis_pipeline_layout_, nullptr);
    if (pixel_layout_) fn.vkDestroyDescriptorSetLayout(d, pixel_layout_, nullptr);
    if (nis_layout_) fn.vkDestroyDescriptorSetLayout(d, nis_layout_, nullptr);
    if (linear_) fn.vkDestroySampler(d, linear_, nullptr);
    if (point_) fn.vkDestroySampler(d, point_, nullptr);
    if (coef_scaler_view_) fn.vkDestroyImageView(d, coef_scaler_view_, nullptr);
    if (coef_usm_view_) fn.vkDestroyImageView(d, coef_usm_view_, nullptr);
    if (allocator_) {
      if (coef_scaler_.handle) allocator_->destroy(coef_scaler_);
      if (coef_usm_.handle) allocator_->destroy(coef_usm_);
    }
    for (VkShaderModule* m : {&vertex_, &overlay_vertex_, &nis_modules_[0], &nis_modules_[1], &nis_modules_[2],
                              &nis_modules_[3]}) {
      if (*m) fn.vkDestroyShaderModule(d, *m, nullptr);
      *m = VK_NULL_HANDLE;
    }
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
  pixel_pipeline_layout_ = nis_pipeline_layout_ = VK_NULL_HANDLE;
  pixel_layout_ = nis_layout_ = VK_NULL_HANDLE;
  linear_ = point_ = VK_NULL_HANDLE;
  coef_scaler_view_ = coef_usm_view_ = VK_NULL_HANDLE;
  coef_scaler_ = backend::Image();
  coef_usm_ = backend::Image();
  nis_runs_ = false;
  nis_error_.clear();
  device_ = nullptr;
  queue_ = nullptr;
  allocator_ = nullptr;
  stats_ = Stats();
}

VkRenderPass Passes::render_pass(VkFormat format, Before before) {
  const auto key = std::make_pair(format, before);
  auto found = passes_.find(key);
  if (found != passes_.end()) return found->second;
  // The one colour attachment, stored: a pass changes only its rectangle. Its load waits for the colour writes before
  // it. The caller's barriers order the rest. The kinds differ only in the load, so a pipeline fits them all.
  VkAttachmentDescription attachment{};
  attachment.format = format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = before == Before::kKept      ? VK_ATTACHMENT_LOAD_OP_LOAD
                      : before == Before::kDropped ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                                   : VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &reference;
  VkSubpassDependency earlier{};
  earlier.srcSubpass = VK_SUBPASS_EXTERNAL;
  earlier.dstSubpass = 0;
  earlier.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  earlier.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  earlier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  earlier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = 1;
  info.pAttachments = &attachment;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  info.dependencyCount = 1;
  info.pDependencies = &earlier;
  VkRenderPass pass = VK_NULL_HANDLE;
  if (device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &pass) != VK_SUCCESS) pass = VK_NULL_HANDLE;
  if (pass) passes_[key] = pass;
  return pass;
}

VkPipeline Passes::pipeline(PixelPass pass, VkFormat format) {
  const auto key = std::make_pair(pass, format);
  auto found = pipelines_.find(key);
  if (found != pipelines_.end()) return found->second;
  VkPipeline& made = pipelines_[key];
  const VkRenderPass rp = render_pass(format);
  if (!rp) return VK_NULL_HANDLE;
  const bool overlay = pass == PixelPass::kOverlay;
  // As NativeXRenderer's pipelines: one sample, a triangle list, no culling, the scissor on, no depth. The overlay
  // reads Dear ImGui's vertices and blends by the source's alpha (overlay.cpp); the rest write every channel.
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = overlay ? overlay_vertex_ : vertex_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = pixel_[size_t(pass)];
  stages[1].pName = "main";
  const VkVertexInputBindingDescription binding{0, sizeof(OverlayVertex), VK_VERTEX_INPUT_RATE_VERTEX};
  const VkVertexInputAttributeDescription attributes[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
                                                           {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
                                                           {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16}};
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if (overlay) {
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &binding;
    vertex_input.vertexAttributeDescriptionCount = 3;
    vertex_input.pVertexAttributeDescriptions = attributes;
  }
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
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
  if (overlay || pass == PixelPass::kLayer) {
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = overlay ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
    blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;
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
  info.layout = pixel_pipeline_layout_;
  info.renderPass = rp;
  info.subpass = 0;
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) !=
      VK_SUCCESS) {
    made = VK_NULL_HANDLE;
    backend::log(2, "present: no pipeline for pass %d and target format %d", int(pass), int(format));
  } else {
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), pass_name(pass));
    ++stats_.pipelines;
  }
  return made;
}

bool Passes::next_pool() {
  if (current_ != SIZE_MAX) pools_[current_].full = true;
  current_ = SIZE_MAX;
  for (size_t i = 0; i < pools_.size(); ++i) {
    Pool& p = pools_[i];
    if (!p.full || p.open || !queue_->passed(p.point)) continue;
    if (device_->fn.vkResetDescriptorPool(device_->handle, p.pool, 0) != VK_SUCCESS) return false;
    p.full = false;
    p.used = 0;
    current_ = i;
    return true;
  }
  const VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * 2},
                                         {VK_DESCRIPTOR_TYPE_SAMPLER, kSetsPerPool},
                                         {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSetsPerPool * 3},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSetsPerPool}};
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = kSetsPerPool;
  info.poolSizeCount = 4;
  info.pPoolSizes = sizes;
  Pool p;
  if (device_->fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &p.pool) != VK_SUCCESS) return false;
  pools_.push_back(p);
  ++stats_.pools;
  current_ = pools_.size() - 1;
  return true;
}

VkDescriptorSet Passes::allocate_set(bool compute) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (current_ == SIZE_MAX || pools_[current_].used == kSetsPerPool) {
      if (!next_pool()) return VK_NULL_HANDLE;
    }
    Pool& p = pools_[current_];
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = p.pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = compute ? &nis_layout_ : &pixel_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (device_->fn.vkAllocateDescriptorSets(device_->handle, &info, &set) == VK_SUCCESS) {
      ++p.used;
      p.open = true;
      return set;
    }
    // A pool out of one kind of descriptor before its sets: the next one.
    p.used = kSetsPerPool;
  }
  return VK_NULL_HANDLE;
}

bool Passes::begin(VkCommandBuffer cmd, const PassTarget& target, const VkRect2D& area) {
  const auto& fn = device_->fn;
  VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fb.renderPass = render_pass(target.format, target.before);
  fb.attachmentCount = 1;
  fb.pAttachments = &target.view;
  fb.width = target.width;
  fb.height = target.height;
  fb.layers = 1;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  if (!fb.renderPass || fn.vkCreateFramebuffer(device_->handle, &fb, nullptr, &framebuffer) != VK_SUCCESS) {
    return false;
  }
  open_framebuffers_.push_back(framebuffer);
  VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  info.renderPass = fb.renderPass;
  info.framebuffer = framebuffer;
  info.renderArea = area;
  VkClearValue black{};
  black.color.float32[3] = 1.0f;
  if (target.before == Before::kBlack) {
    info.renderArea = whole(target);
    info.clearValueCount = 1;
    info.pClearValues = &black;
  }
  fn.vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
  return true;
}

void Passes::flipped_viewport(VkCommandBuffer cmd, const Rect& to) {
  // The rectangle, flipped in y as DiligentCore flips every viewport.
  VkViewport viewport{};
  viewport.x = float(to.x);
  viewport.y = float(to.y) + float(to.height);
  viewport.width = float(to.width);
  viewport.height = -float(to.height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  device_->fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
}

bool Passes::gamma(VkCommandBuffer cmd, VkImageView source, VkImageView ramp, Size size, uint32_t swizzle, bool pwl,
                   const PassTarget& target, int32_t x, int32_t y, bool cut) {
  const Rect to{x, y, size.width, size.height};
  VkRect2D scissor;
  if (!device_ || !source || !ramp || !target.view || !size.width || !size.height ||
      !clip(to, target.width, target.height, scissor)) {
    ++stats_.skipped;
    return false;
  }
  const VkPipeline pipe = pipeline(PixelPass::kGamma, target.format);
  const VkDescriptorSet set = pipe ? allocate_set(false) : VK_NULL_HANDLE;
  if (!set) {
    ++stats_.skipped;
    return false;
  }
  const auto& fn = device_->fn;
  VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                     {VK_NULL_HANDLE, ramp, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t w = 0; w < 2; ++w) {
    writes[w].dstSet = set;
    writes[w].dstBinding = w;
    writes[w].descriptorCount = 1;
    writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[w].pImageInfo = &images[w];
  }
  fn.vkUpdateDescriptorSets(device_->handle, 2, writes, 0, nullptr);
  if (!begin(cmd, target, scissor)) {
    ++stats_.skipped;
    return false;
  }
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pixel_pipeline_layout_, 0, 1, &set, 0, nullptr);
  GammaConstants c{};
  c.target[0] = x;
  c.target[1] = y;
  c.target[3] = int32_t(swizzle);
  c.ramp[0] = pwl ? 1 : 0;
  c.ramp[1] = cut ? 1 : 0;
  fn.vkCmdPushConstants(cmd, pixel_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(c), &c);
  flipped_viewport(cmd, to);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);
  ++stats_.passes;
  return true;
}

bool Passes::layer(VkCommandBuffer cmd, VkImageView source, Size size, const PassTarget& target) {
  return scaling(cmd, PixelPass::kLayer, source, size, target, Rect{0, 0, size.width, size.height}, 0.0f);
}

bool Passes::scaling(VkCommandBuffer cmd, PixelPass pass, VkImageView source, Size in, const PassTarget& target,
                     const Rect& to, float param) {
  VkRect2D scissor;
  if (!device_ || pass == PixelPass::kGamma || pass == PixelPass::kOverlay || pass >= PixelPass::kCount || !source ||
      !target.view || !to.width || !to.height || !clip(to, target.width, target.height, scissor)) {
    ++stats_.skipped;
    return false;
  }
  const VkPipeline pipe = pipeline(pass, target.format);
  const VkDescriptorSet set = pipe ? allocate_set(false) : VK_NULL_HANDLE;
  if (!set) {
    ++stats_.skipped;
    return false;
  }
  const auto& fn = device_->fn;
  VkDescriptorImageInfo image{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  fn.vkUpdateDescriptorSets(device_->handle, 1, &write, 0, nullptr);
  if (!begin(cmd, target, scissor)) {
    ++stats_.skipped;
    return false;
  }
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pixel_pipeline_layout_, 0, 1, &set, 0, nullptr);
  const ScalingConstants c{{to.x, to.y, 0, 0},
                           {float(in.width), float(in.height), float(to.width), float(to.height)},
                           {param, 0.0f, 0.0f, 0.0f}};
  fn.vkCmdPushConstants(cmd, pixel_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(c), &c);
  flipped_viewport(cmd, to);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);
  ++stats_.passes;
  return true;
}

bool Passes::nis(VkCommandBuffer cmd, bool scaler, VkImageView source, const NisConfig& config, VkImageView storage,
                 Size out, bool window) {
  const VkPipeline pipe = device_ && nis_runs_ ? nis_pipelines_[(window ? 2 : 0) + (scaler ? 1 : 0)] : VK_NULL_HANDLE;
  if (!pipe || !source || !storage || !out.width || !out.height) {
    ++stats_.skipped;
    return false;
  }
  const VkDescriptorSet set = allocate_set(true);
  if (!set) {
    ++stats_.skipped;
    return false;
  }
  const auto& fn = device_->fn;
  VkDescriptorImageInfo images[4] = {{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                     {VK_NULL_HANDLE, storage, VK_IMAGE_LAYOUT_GENERAL},
                                     {VK_NULL_HANDLE, coef_scaler_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                     {VK_NULL_HANDLE, coef_usm_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  const uint32_t bindings[4] = {1, 2, 3, 4};
  const VkDescriptorType types[4] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                     VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
  VkWriteDescriptorSet writes[4];
  for (uint32_t w = 0; w < 4; ++w) {
    writes[w] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[w].dstSet = set;
    writes[w].dstBinding = bindings[w];
    writes[w].descriptorCount = 1;
    writes[w].descriptorType = types[w];
    writes[w].pImageInfo = &images[w];
  }
  fn.vkUpdateDescriptorSets(device_->handle, 4, writes, 0, nullptr);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, nis_pipeline_layout_, 0, 1, &set, 0, nullptr);
  fn.vkCmdPushConstants(cmd, nis_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(config), &config);
  const NisBlocks blocks = scaler ? nis_scaler_ : nis_sharpen_;
  fn.vkCmdDispatch(cmd, (out.width + blocks.block_width - 1) / blocks.block_width,
                   (out.height + blocks.block_height - 1) / blocks.block_height, 1);
  ++stats_.dispatches;
  return true;
}

bool Passes::clear(VkCommandBuffer cmd, const PassTarget& target, const float (&rgba)[4]) {
  if (!device_ || !target.view || !target.width || !target.height || !begin(cmd, target, whole(target))) {
    ++stats_.skipped;
    return false;
  }
  VkClearAttachment attachment{};
  attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  attachment.colorAttachment = 0;
  std::memcpy(attachment.clearValue.color.float32, rgba, sizeof(rgba));
  const VkClearRect rect{whole(target), 0, 1};
  device_->fn.vkCmdClearAttachments(cmd, 1, &attachment, 1, &rect);
  device_->fn.vkCmdEndRenderPass(cmd);
  ++stats_.passes;
  return true;
}

bool Passes::overlay(VkCommandBuffer cmd, const PassTarget& target, VkBuffer vertices, VkDeviceSize vertex_offset,
                     VkBuffer indices, VkDeviceSize index_offset, const float (&scale_offset)[4],
                     const std::vector<OverlayDraw>& draws) {
  if (!device_ || !target.view || !target.width || !target.height || !vertices || !indices || draws.empty()) {
    ++stats_.skipped;
    return false;
  }
  const VkPipeline pipe = pipeline(PixelPass::kOverlay, target.format);
  if (!pipe || !begin(cmd, target, whole(target))) {
    ++stats_.skipped;
    return false;
  }
  const auto& fn = device_->fn;
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
  fn.vkCmdBindVertexBuffers(cmd, 0, 1, &vertices, &vertex_offset);
  fn.vkCmdBindIndexBuffer(cmd, indices, index_offset, VK_INDEX_TYPE_UINT16);
  float constants[12] = {scale_offset[0], scale_offset[1], scale_offset[2], scale_offset[3]};
  fn.vkCmdPushConstants(cmd, pixel_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(constants), constants);
  // The whole target, flipped in y as DiligentCore flips it.
  flipped_viewport(cmd, Rect{0, 0, target.width, target.height});
  VkImageView bound = VK_NULL_HANDLE;
  for (const OverlayDraw& draw : draws) {
    if (!draw.index_count || !draw.texture || !draw.scissor.extent.width || !draw.scissor.extent.height) continue;
    if (draw.texture != bound) {
      const VkDescriptorSet set = allocate_set(false);
      if (!set) continue;
      VkDescriptorImageInfo image{VK_NULL_HANDLE, draw.texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      write.dstSet = set;
      write.dstBinding = 0;
      write.descriptorCount = 1;
      write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      write.pImageInfo = &image;
      fn.vkUpdateDescriptorSets(device_->handle, 1, &write, 0, nullptr);
      fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pixel_pipeline_layout_, 0, 1, &set, 0,
                                 nullptr);
      bound = draw.texture;
    }
    fn.vkCmdSetScissor(cmd, 0, 1, &draw.scissor);
    fn.vkCmdDrawIndexed(cmd, draw.index_count, 1, draw.first_index, draw.base_vertex, 0);
    ++stats_.overlay_draws;
  }
  fn.vkCmdEndRenderPass(cmd);
  ++stats_.passes;
  return true;
}

void Passes::close(uint64_t point) {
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

void Passes::retire() {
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

}  // namespace bf::render::present
