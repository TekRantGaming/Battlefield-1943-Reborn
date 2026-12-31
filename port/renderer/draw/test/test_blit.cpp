// The test of the resolve copies (task T-0041, item 5, the copy half): our Blitter (src/blit.cpp) against
// NativeXRenderer's own Blitter shaders on the real Vulkan backend.
//
// run.py takes NativeXRenderer's GLSL from its blit.cpp in local/reborn (never committed) and compiles it with the
// same glslang as ours, as its CompileGlsl does (Vulkan 1.1, SPIR-V 1.3), into the build folder. The one change:
// its constant block is read as push constants (the block's members are all 16 bytes, so its layout is the same).
// The test draws those shaders as DiligentCore does for NativeXRenderer's Copy: its immutable samplers (linear for
// the source, point for the stencil), the viewport flipped in y, the scissor as the rectangle is, the whole target as
// the render area.
//
// Each round makes a random source (a host target of every color format of targets.h, or of both depth formats,
// filled with random bits, or with values around the guest ranges' edges) and a destination of a random host format
// of a resolve (resolved_textures.h), filled with random bits. Both destinations start equal. Then random copies of
// every kind our Blitter has, with random rectangles (partly outside the destination; scaled copies to another size),
// swaps, exponent biases, 7e3 and 16 bit fixed point ranges, swizzles and depth formats, go into one destination
// through ours and into the other through NativeXRenderer's shaders. Both are read back: every byte must be equal
// (a NaN equal to a NaN).
//
// Usage: test_blit --nxr DIR [--rounds N] [--seed N] [--device N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/blit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace bf::render;
using namespace bf::render::draw;
using backend::Allocator;
using backend::Buffer;
using backend::CommandPool;
using backend::Device;
using backend::Image;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what);
  }
}

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }
int32_t rnd_range(int32_t lo, int32_t hi) { return lo + int32_t(rnd(uint32_t(hi - lo + 1))); }

std::vector<uint32_t> read_spirv(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<uint32_t> words(bytes.size() / 4);
  if (!words.empty()) std::memcpy(words.data(), bytes.data(), words.size() * 4);
  return words;
}

// NativeXRenderer's Constants of blit.cpp.
struct NxrConstants {
  int32_t source_origin[4];
  int32_t target_origin[4];
  int32_t options[4];
  float scale[4];
  int32_t gamma[4];
  int32_t depth[4];
  float fill[4];
};

// The formats of the host targets (targets.h: host_color_format, host_depth_format).
const VkFormat kColorSources[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
                                  VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT};
const VkFormat kDepthSources[] = {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT};
uint32_t g_no_d24 = 0;  // 1 on a card without the first one, as all of AMD's are
// The host formats of a resolve's destination (resolved_textures.h: resolve_host_format).
const VkFormat kTargets[] = {VK_FORMAT_R8_UNORM,           VK_FORMAT_R8G8_UNORM,
                             VK_FORMAT_R8G8B8A8_UNORM,     VK_FORMAT_A2R10G10B10_UNORM_PACK32,
                             VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R16_UNORM,
                             VK_FORMAT_R16G16_UNORM,       VK_FORMAT_R16G16B16A16_UNORM,
                             VK_FORMAT_R16_SFLOAT,         VK_FORMAT_R16G16_SFLOAT,
                             VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT,
                             VK_FORMAT_R32G32_SFLOAT,      VK_FORMAT_R32G32B32A32_SFLOAT};

uint32_t texel_bytes(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SFLOAT: return 2;
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT: return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
    default: return 4;
  }
}

// The size of a component that may hold a NaN: 2 for half floats, 4 for floats, 0 otherwise.
uint32_t float_bytes(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 2;
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT: return 4;
    default: return 0;
  }
}

bool is_nan(const uint8_t* p, uint32_t bytes) {
  if (bytes == 2) {
    uint16_t h;
    std::memcpy(&h, p, 2);
    return (h & 0x7C00) == 0x7C00 && (h & 0x3FF);
  }
  uint32_t u;
  std::memcpy(&u, p, 4);
  return (u & 0x7F800000u) == 0x7F800000u && (u & 0x7FFFFF);
}

uint16_t to_half(float v) {
  // Exact for the values the test makes (a few bits of mantissa).
  if (v == 0.0f) return std::signbit(v) ? 0x8000 : 0;
  if (std::isinf(v)) return v < 0 ? 0xFC00 : 0x7C00;
  const uint16_t sign = v < 0 ? 0x8000 : 0;
  int e;
  const float m = std::frexp(std::fabs(v), &e);  // v = m 2^e, m in [0.5, 1)
  const int exponent = e - 1 + 15;
  if (exponent <= 0) return sign;
  if (exponent >= 31) return sign | 0x7C00;
  const uint16_t mantissa = uint16_t(std::lround((m * 2.0f - 1.0f) * 1024.0f)) & 0x3FF;
  return uint16_t(sign | exponent << 10 | mantissa);
}

// A value near the edges of the guest ranges: 0, 1, 31.875, 32, their neighbours, negatives, infinities, NaN.
float edge_value() {
  static const float values[] = {0.0f, -0.0f, 0.25f, 0.5f, 1.0f, 1.25f, 2.0f, 31.75f, 31.875f, 32.0f, 33.0f,
                                 -1.0f, -31.875f, -32.0f, -40.0f, 100.0f, 0.125f, 0.375f, 0.625f, 0.875f};
  const uint32_t pick = rnd(24);
  if (pick == 20) return INFINITY;
  if (pick == 21) return -INFINITY;
  if (pick == 22) return NAN;
  if (pick == 23) return float(rnd_range(-512, 512)) * 0.125f;
  return values[pick];
}

void fill_color(VkFormat f, uint8_t* p, size_t texels, bool edges) {
  const uint32_t bytes = texel_bytes(f);
  for (size_t i = 0; i < texels; ++i) {
    uint8_t* t = p + i * bytes;
    if (!edges || f == VK_FORMAT_R8G8B8A8_UNORM) {
      for (uint32_t b = 0; b < bytes; ++b) t[b] = uint8_t(rnd(256));
      continue;
    }
    const uint32_t fb = float_bytes(f);
    for (uint32_t k = 0; k < bytes / fb; ++k) {
      const float v = edge_value();
      if (fb == 2) {
        const uint16_t h = std::isnan(v) ? uint16_t(0x7E00 | rnd(0x200)) : to_half(v);
        std::memcpy(t + 2 * k, &h, 2);
      } else {
        std::memcpy(t + 4 * k, &v, 4);
      }
    }
  }
}

struct Source {
  Image image;
  VkImageView view = VK_NULL_HANDLE;     // color, or depth
  VkImageView stencil = VK_NULL_HANDLE;  // depth targets
  VkFormat format = VK_FORMAT_UNDEFINED;
  bool depth = false;
  uint32_t width = 0, height = 0;
};

struct Dest {
  Image image;
  VkImageView view = VK_NULL_HANDLE;
};

class Reference {
 public:
  bool create(Device& device, const std::string& dir) {
    device_ = &device;
    const auto& fn = device.fn;
    const VkDevice d = device.handle;
    auto module = [&](const char* name, VkShaderModule& out) {
      const std::vector<uint32_t> words = read_spirv(dir + "/" + name);
      if (words.empty()) {
        std::printf("FAIL no SPIR-V at %s/%s\n", dir.c_str(), name);
        return false;
      }
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = words.size() * 4;
      info.pCode = words.data();
      return fn.vkCreateShaderModule(d, &info, nullptr, &out) == VK_SUCCESS;
    };
    static const char* const kNames[] = {"nxr_color.spv",          "nxr_depth.spv",
                                         "nxr_color_scaled.spv",   "nxr_depth_scaled.spv",
                                         "nxr_depth_stencil_packed.spv", "nxr_color_msaa.spv",
                                         "nxr_depth_msaa_to_depth.spv",  "nxr_depth_to_depth.spv",
                                         "nxr_color_delta.spv"};
    static_assert(sizeof(kNames) / sizeof(kNames[0]) == size_t(BlitSource::kCount), "a shader for every kind");
    bool ok = module("nxr_vertex.spv", vertex_);
    for (size_t k = 0; ok && k < size_t(BlitSource::kCount); ++k) ok = module(kNames[k], pixel_[k]);
    if (!ok) return false;
    // DiligentCore's immutable samplers of NativeXRenderer's GetPipeline: "source" linear, the second point.
    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.magFilter = s.minFilter = VK_FILTER_LINEAR;
    s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.maxLod = 3.402823466e+38f;
    ok = fn.vkCreateSampler(d, &s, nullptr, &linear_) == VK_SUCCESS;
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ok = ok && fn.vkCreateSampler(d, &s, nullptr, &point_) == VK_SUCCESS;
    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &linear_};
    bindings[1] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &point_};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 2;
    li.pBindings = bindings;
    ok = ok && fn.vkCreateDescriptorSetLayout(d, &li, nullptr, &set_layout_) == VK_SUCCESS;
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(NxrConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    ok = ok && fn.vkCreatePipelineLayout(d, &pl, nullptr, &layout_) == VK_SUCCESS;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 2048;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    ok = ok && fn.vkCreateDescriptorPool(d, &pi, nullptr, &pool_) == VK_SUCCESS;
    return ok;
  }

  void destroy() {
    if (!device_) return;
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    end_round();
    for (auto& [key, p] : pipelines_) fn.vkDestroyPipeline(d, p, nullptr);
    for (auto& [key, p] : passes_) fn.vkDestroyRenderPass(d, p, nullptr);
    fn.vkDestroyDescriptorPool(d, pool_, nullptr);
    fn.vkDestroyPipelineLayout(d, layout_, nullptr);
    fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
    fn.vkDestroySampler(d, linear_, nullptr);
    fn.vkDestroySampler(d, point_, nullptr);
    fn.vkDestroyShaderModule(d, vertex_, nullptr);
    for (VkShaderModule m : pixel_) fn.vkDestroyShaderModule(d, m, nullptr);
    device_ = nullptr;
  }

  // NativeXRenderer's Copy and Draw, as DiligentCore records them. Its "source" is binding 0, its second texture
  // ("stencil", or kColorDelta's "before") binding 2.
  void copy(VkCommandBuffer cmd, BlitSource kind, VkImageView source, VkImageView stencil, const BlitRect& from,
            const BlitTarget& target, const BlitRect& to, const BlitOptions& options) {
    if (!source || !target.view || !to.width || !to.height) return;
    if (kind == BlitSource::kColorDelta) stencil = options.before;
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    expect(fn.vkAllocateDescriptorSets(d, &ai, &set) == VK_SUCCESS, "reference set");
    VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {VK_NULL_HANDLE, stencil, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                      {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t w = 0; w < 2; ++w) {
      writes[w].dstSet = set;
      writes[w].dstBinding = w ? 2 : 0;
      writes[w].descriptorCount = 1;
      writes[w].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      writes[w].pImageInfo = &images[w];
    }
    const bool second = kind == BlitSource::kDepthStencilPacked || kind == BlitSource::kColorDelta;
    fn.vkUpdateDescriptorSets(d, second ? 2 : 1, writes, 0, nullptr);
    const bool depth = blit_writes_depth(kind);
    VkRenderPass pass = render_pass(target.format, target.samples, depth);
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass;
    fb.attachmentCount = 1;
    fb.pAttachments = &target.view;
    fb.width = target.width;
    fb.height = target.height;
    fb.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    expect(fn.vkCreateFramebuffer(d, &fb, nullptr, &framebuffer) == VK_SUCCESS, "reference framebuffer");
    framebuffers_.push_back(framebuffer);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass;
    begin.framebuffer = framebuffer;
    begin.renderArea.extent = {target.width, target.height};
    fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(kind, target.format, target.samples, pass));
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    NxrConstants c{};
    c.source_origin[0] = from.x;
    c.source_origin[1] = from.y;
    c.source_origin[2] = int32_t(from.width);
    c.source_origin[3] = int32_t(from.height);
    c.target_origin[0] = to.x;
    c.target_origin[1] = to.y;
    c.options[0] = options.swap_red_blue ? 1 : 0;
    c.options[1] = int32_t(options.samples);
    c.options[2] = options.sample;
    c.options[3] = int32_t(options.swizzle);
    c.scale[0] = options.scale;
    c.scale[1] = options.float_7e3 ? 1.0f : 0.0f;
    c.scale[2] = 1.0f;
    c.scale[3] = options.fixed16 ? 1.0f : 0.0f;
    c.depth[0] = options.depth_float24 ? 1 : 0;
    fn.vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(c), &c);
    // DiligentCore's CommitViewports flips y; its scissor is the rectangle as it is.
    VkViewport viewport{float(to.x), float(to.y), float(to.width), float(to.height), 0.0f, 1.0f};
    viewport.y = viewport.y + viewport.height;
    viewport.height = -viewport.height;
    fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D scissor{{to.x, to.y}, {to.width, to.height}};
    fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
    fn.vkCmdDraw(cmd, 3, 1, 0, 0);
    fn.vkCmdEndRenderPass(cmd);
  }

  // After the round's submit passed.
  void end_round() {
    for (VkFramebuffer f : framebuffers_) device_->fn.vkDestroyFramebuffer(device_->handle, f, nullptr);
    framebuffers_.clear();
    device_->fn.vkResetDescriptorPool(device_->handle, pool_, 0);
  }

 private:
  VkRenderPass render_pass(VkFormat format, VkSampleCountFlagBits samples, bool depth) {
    const uint64_t key = uint64_t(format) | uint64_t(samples) << 32 | uint64_t(depth) << 40;
    auto found = passes_.find(key);
    if (found != passes_.end()) return found->second;
    // DiligentCore's render pass of a draw into one target: a color one, or (NativeXRenderer's depth copies) a depth
    // and stencil one with both kept.
    const VkImageLayout layout =
        depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = samples;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = depth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = depth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = layout;
    const VkAttachmentReference ref{0, layout};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = depth ? 0 : 1;
    sub.pColorAttachments = depth ? nullptr : &ref;
    sub.pDepthStencilAttachment = depth ? &ref : nullptr;
    const VkPipelineStageFlags stage = depth ? VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
                                             : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkAccessFlags write =
        depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    const VkAccessFlags read =
        depth ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, stage, stage, write, read | write, 0};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    expect(device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &pass) == VK_SUCCESS, "reference pass");
    passes_[key] = pass;
    return pass;
  }

  VkPipeline pipeline(BlitSource kind, VkFormat format, VkSampleCountFlagBits samples, VkRenderPass pass) {
    const uint64_t key = uint64_t(kind) << 48 | uint64_t(samples) << 32 | uint32_t(format);
    const bool depth = blit_writes_depth(kind);
    auto found = pipelines_.find(key);
    if (found != pipelines_.end()) return found->second;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = pixel_[size_t(kind)];
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = samples;
    // NativeXRenderer's GetPipeline: a depth target's copies test always and write depth; kColorDelta adds.
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = ds.depthWriteEnable = depth ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = 0xF;
    if (kind == BlitSource::kColorDelta) {
      ba.blendEnable = VK_TRUE;
      ba.srcColorBlendFactor = ba.dstColorBlendFactor = ba.srcAlphaBlendFactor = ba.dstAlphaBlendFactor =
          VK_BLEND_FACTOR_ONE;
      ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = depth ? 0 : 1;
    cb.pAttachments = depth ? nullptr : &ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vi;
    info.pInputAssemblyState = &ia;
    info.pViewportState = &vp;
    info.pRasterizationState = &rs;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &ds;
    info.pColorBlendState = &cb;
    info.pDynamicState = &dy;
    info.layout = layout_;
    info.renderPass = pass;
    VkPipeline p = VK_NULL_HANDLE;
    expect(device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &p) ==
               VK_SUCCESS,
           "reference pipeline");
    pipelines_[key] = p;
    return p;
  }

  Device* device_ = nullptr;
  VkShaderModule vertex_ = VK_NULL_HANDLE;
  VkShaderModule pixel_[size_t(BlitSource::kCount)] = {};
  VkSampler linear_ = VK_NULL_HANDLE, point_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::map<uint64_t, VkRenderPass> passes_;
  std::map<uint64_t, VkPipeline> pipelines_;
  std::vector<VkFramebuffer> framebuffers_;
};

void barrier(const Device& device, VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects, VkImageLayout from,
             VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags src_access, VkPipelineStageFlags dst,
             VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

VkImageView make_view(Device& device, VkImage image, VkFormat format, VkImageAspectFlags aspect) {
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = image;
  info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  info.format = format;
  info.subresourceRange = {aspect, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  expect(device.fn.vkCreateImageView(device.handle, &info, nullptr, &view) == VK_SUCCESS, "image view");
  return view;
}

bool make_image(Allocator& allocator, VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage,
                Image& out) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  return allocator.make_image(info, backend::MemoryUse::kDevice, out);
}

struct Totals {
  uint64_t copies[size_t(BlitSource::kCount)] = {};
  uint64_t skipped = 0, bytes = 0, nan = 0, written = 0;
};

void run(Device& device, Allocator& allocator, Blitter& blitter, Reference& reference, uint32_t rounds,
         Totals& totals) {
  const auto& fn = device.fn;
  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  for (uint32_t round = 0; round < rounds; ++round) {
    // The source.
    Source src;
    src.depth = rnd(3) == 0;
    src.format = src.depth ? kDepthSources[rnd(2) | g_no_d24] : kColorSources[rnd(5)];
    src.width = 1 + rnd(48);
    src.height = 1 + rnd(48);
    if (!make_image(allocator, src.format, src.width, src.height,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, src.image)) {
      expect(false, "source image");
      continue;
    }
    const size_t src_texels = size_t(src.width) * src.height;
    // The destinations: ours, then NativeXRenderer's.
    // A depth source goes to RGBA8 half the time, the packed copy's destination.
    const VkFormat dest_format = src.depth && rnd(2) ? VK_FORMAT_R8G8B8A8_UNORM
                                                     : kTargets[rnd(sizeof(kTargets) / sizeof(kTargets[0]))];
    const uint32_t dw = 1 + rnd(48), dh = 1 + rnd(48);
    Dest dest[2];
    for (Dest& d : dest) {
      expect(make_image(allocator, dest_format, dw, dh,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                        d.image),
             "destination image");
      d.view = make_view(device, d.image.handle, dest_format, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    // The data: the source (color, or depth then stencil), then the destinations' first contents.
    const uint32_t dest_bytes = texel_bytes(dest_format);
    const VkDeviceSize src_size = src_texels * 16, dest_size = VkDeviceSize(dw) * dh * dest_bytes;
    Buffer upload, back[2];
    expect(allocator.make_buffer(src_size + dest_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload,
                                 upload),
           "upload buffer");
    for (Buffer& b : back) {
      expect(allocator.make_buffer(dest_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, b),
             "readback buffer");
    }
    uint8_t* up = upload.data();
    VkDeviceSize stencil_offset = 0;
    if (!src.depth) {
      fill_color(src.format, up, src_texels, rnd(2) == 0);
    } else {
      for (size_t i = 0; i < src_texels; ++i) {
        if (src.format == VK_FORMAT_D24_UNORM_S8_UINT) {
          const uint32_t edges[] = {0, 1, 0x7FFFFF, 0x800000, 0xFFFFFE, 0xFFFFFF};
          const uint32_t w = rnd(4) ? uint32_t(g_rng()) & 0xFFFFFF : edges[rnd(6)];
          std::memcpy(up + i * 4, &w, 4);
        } else {
          // Depth in 0 to 1, with values near float24's edges.
          const float edges[] = {0.0f, 1.0f, 6.103515625e-05f, 6.1e-05f, 0.999999f, 1e-30f, 0.5f};
          const float v = rnd(4) ? float(g_rng() >> 8) / 16777215.0f : edges[rnd(7)];
          std::memcpy(up + i * 4, &v, 4);
        }
      }
      stencil_offset = src_texels * 4;
      for (size_t i = 0; i < src_texels; ++i) up[stencil_offset + i] = uint8_t(rnd(256));
    }
    for (VkDeviceSize i = 0; i < dest_size; ++i) up[src_size + i] = uint8_t(rnd(256));
    // A float destination starts with no NaN, so that every NaN read back was written.
    if (const uint32_t fb = float_bytes(dest_format)) {
      for (VkDeviceSize i = 0; i + fb <= dest_size; i += fb) {
        if (is_nan(up + src_size + i, fb)) up[src_size + i + fb - 1] &= 0x80;
      }
    }
    allocator.flush(upload.memory);

    const VkImageAspectFlags src_aspects =
        src.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    src.view = make_view(device, src.image.handle, src.format,
                         src.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
    if (src.depth) src.stencil = make_view(device, src.image.handle, src.format, VK_IMAGE_ASPECT_STENCIL_BIT);

    VkCommandBuffer cmd = pool.begin();
    barrier(device, cmd, src.image.handle, src_aspects, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageExtent = {src.width, src.height, 1};
    if (!src.depth) {
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      fn.vkCmdCopyBufferToImage(cmd, upload.handle, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    } else {
      region.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
      fn.vkCmdCopyBufferToImage(cmd, upload.handle, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      region.bufferOffset = stencil_offset;
      region.imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1};
      fn.vkCmdCopyBufferToImage(cmd, upload.handle, src.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    barrier(device, cmd, src.image.handle, src_aspects, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    for (Dest& d : dest) {
      barrier(device, cmd, d.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      VkBufferImageCopy r{};
      r.bufferOffset = src_size;
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      r.imageExtent = {dw, dh, 1};
      fn.vkCmdCopyBufferToImage(cmd, upload.handle, d.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
      barrier(device, cmd, d.image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    }

    // The copies.
    const uint32_t count = 1 + rnd(6);
    for (uint32_t n = 0; n < count; ++n) {
      BlitSource kind;
      if (!src.depth) {
        kind = rnd(2) ? BlitSource::kColor : BlitSource::kColorScaled;
      } else {
        const uint32_t k = rnd(dest_format == VK_FORMAT_R8G8B8A8_UNORM ? 4 : 2);
        kind = k == 0 ? BlitSource::kDepth : k == 1 ? BlitSource::kDepthScaled : BlitSource::kDepthStencilPacked;
      }
      const bool scaled = kind == BlitSource::kColorScaled || kind == BlitSource::kDepthScaled;
      // The source rectangle inside the source; the destination's may reach past the destination.
      BlitRect from, to;
      from.x = rnd_range(0, int32_t(src.width) - 1);
      from.y = rnd_range(0, int32_t(src.height) - 1);
      from.width = 1 + rnd(src.width - uint32_t(from.x));
      from.height = 1 + rnd(src.height - uint32_t(from.y));
      to.x = rnd(8) ? rnd_range(0, int32_t(dw) - 1) : rnd_range(0, int32_t(dw) + 2);
      to.y = rnd(8) ? rnd_range(0, int32_t(dh) - 1) : rnd_range(0, int32_t(dh) + 2);
      if (scaled) {
        to.width = 1 + rnd(64);
        to.height = 1 + rnd(64);
      } else {
        to.width = from.width;
        to.height = from.height;
      }
      if (!rnd(20)) to.width = 0;  // nothing to write
      BlitOptions options;
      options.swap_red_blue = rnd(2);
      options.scale = std::ldexp(1.0f, rnd(3) ? 0 : rnd_range(-37, 31));
      options.float_7e3 = !rnd(3);
      options.fixed16 = !rnd(3);
      if (!rnd(3)) {
        options.swizzle = 0;
        for (uint32_t i = 0; i < 4; ++i) options.swizzle |= rnd(8) << (3 * i);
      }
      options.depth_float24 = rnd(2);
      const BlitTarget targets[2] = {{dest[0].view, dest_format, dw, dh}, {dest[1].view, dest_format, dw, dh}};
      const bool ours = blitter.copy(cmd, kind, src.view, src.stencil, from, targets[0], to, options);
      reference.copy(cmd, kind, src.view, src.stencil, from, targets[1], to, options);
      VkRect2D scissor;
      const bool writes = to.width && to.height && blit_scissor(to, dw, dh, scissor);
      expect(ours == writes, "a copy is recorded exactly when it writes a pixel");
      if (ours) {
        ++totals.copies[size_t(kind)];
      } else {
        ++totals.skipped;
      }
    }

    for (uint32_t i = 0; i < 2; ++i) {
      barrier(device, cmd, dest[i].image.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      VkBufferImageCopy r{};
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      r.imageExtent = {dw, dh, 1};
      fn.vkCmdCopyImageToBuffer(cmd, dest[i].image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back[i].handle, 1,
                                &r);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                            0, nullptr);
    const uint64_t point = pool.submit(cmd);
    blitter.close(point);
    expect(point && device.graphics.wait(point), "submit and wait");
    reference.end_round();

    // Every byte equal; a NaN equal to a NaN.
    allocator.invalidate(back[0].memory);
    allocator.invalidate(back[1].memory);
    const uint8_t* a = back[0].data();
    const uint8_t* b = back[1].data();
    const uint8_t* start = up + src_size;
    const uint32_t fb = float_bytes(dest_format);
    uint32_t bad = 0;
    for (VkDeviceSize i = 0; i < dest_size;) {
      const uint32_t step = fb ? fb : 1;
      const bool nan = fb && is_nan(a + i, fb) && is_nan(b + i, fb);
      if (nan) ++totals.nan;
      if (!nan && std::memcmp(a + i, b + i, step) != 0) {
        if (g_failures + bad < 12) {
          const VkDeviceSize texel = i / dest_bytes;
          std::printf("   round %u format %d texel %llu,%llu byte %llu: ours", round, int(dest_format),
                      (unsigned long long)(texel % dw), (unsigned long long)(texel / dw),
                      (unsigned long long)(i % dest_bytes));
          for (uint32_t k = 0; k < step; ++k) std::printf(" %02X", a[i + k]);
          std::printf(", NativeXRenderer's");
          for (uint32_t k = 0; k < step; ++k) std::printf(" %02X", b[i + k]);
          std::printf("\n");
        }
        ++bad;
      }
      if (std::memcmp(b + i, start + i, step) != 0) ++totals.written;
      totals.bytes += step;
      i += step;
    }
    char what[96];
    std::snprintf(what, sizeof(what), "round %u: every byte equal to NativeXRenderer's", round);
    expect(!bad, what);

    for (Dest& d : dest) {
      fn.vkDestroyImageView(device.handle, d.view, nullptr);
      allocator.destroy(d.image);
    }
    fn.vkDestroyImageView(device.handle, src.view, nullptr);
    if (src.stencil) fn.vkDestroyImageView(device.handle, src.stencil, nullptr);
    allocator.destroy(src.image);
    allocator.destroy(upload);
    for (Buffer& buffer : back) allocator.destroy(buffer);
  }
  pool.destroy();
}

// ---------------------------------------------------------------------------------------------------------------
// The copies of host MSAA (task T-0222): ours (kColorMsaa, kDepthMsaaToDepth, kColor and kDepthToDepth into a
// multisampled target, kColorDelta) against NativeXRenderer's shaders of the same kinds (its kColorMsaaBody,
// kDepthMsaaToDepthBody, kColorBody, kDepthToDepthBody, kColorDeltaBody), each drawn as DiligentCore draws it.
//
// Each round makes a multisampled image of a host target's format (2 or 4 samples) whose samples differ: one draw for
// each sample, its pipeline's sample mask choosing it, writes a texture of random values (the test's shaders
// msaa_fill.frag and msaa_fill_depth.frag). A copy out of it (down) goes into two images of one sample that start
// equal, one through ours and one through NativeXRenderer's, and both are read back. A copy into it (up, or the delta)
// goes into two such images filled alike; each sample of both is then taken out by our kColorMsaa or
// kDepthMsaaToDepth with that sample (checked against NativeXRenderer's by the down rounds) and read back. Every byte
// must be equal (a NaN equal to a NaN; the 8 unused bits of a D24 texel not compared; a down copy of depth must keep
// the stencil).

// The fill of a multisampled image's samples, one pipeline for each.
class Filler {
 public:
  bool create(Device& device, const std::string& dir) {
    device_ = &device;
    const auto& fn = device.fn;
    const VkDevice d = device.handle;
    auto module = [&](const char* name, VkShaderModule& out) {
      const std::vector<uint32_t> words = read_spirv(dir + "/" + name);
      if (words.empty()) {
        std::printf("FAIL no SPIR-V at %s/%s\n", dir.c_str(), name);
        return false;
      }
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = words.size() * 4;
      info.pCode = words.data();
      return fn.vkCreateShaderModule(d, &info, nullptr, &out) == VK_SUCCESS;
    };
    bool ok = module("nxr_vertex.spv", vertex_) && module("msaa_fill.spv", color_) &&
              module("msaa_fill_depth.spv", depth_);
    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ok = ok && fn.vkCreateSampler(d, &s, nullptr, &point_) == VK_SUCCESS;
    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                               VK_SHADER_STAGE_FRAGMENT_BIT, &point_};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 1;
    li.pBindings = &binding;
    ok = ok && fn.vkCreateDescriptorSetLayout(d, &li, nullptr, &set_layout_) == VK_SUCCESS;
    const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    ok = ok && fn.vkCreatePipelineLayout(d, &pl, nullptr, &layout_) == VK_SUCCESS;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 64;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    ok = ok && fn.vkCreateDescriptorPool(d, &pi, nullptr, &pool_) == VK_SUCCESS;
    return ok;
  }

  void destroy() {
    if (!device_) return;
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    end_round();
    for (auto& [key, p] : pipelines_) fn.vkDestroyPipeline(d, p, nullptr);
    for (auto& [key, p] : passes_) fn.vkDestroyRenderPass(d, p, nullptr);
    fn.vkDestroyDescriptorPool(d, pool_, nullptr);
    fn.vkDestroyPipelineLayout(d, layout_, nullptr);
    fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
    fn.vkDestroySampler(d, point_, nullptr);
    for (VkShaderModule m : {vertex_, color_, depth_}) fn.vkDestroyShaderModule(d, m, nullptr);
    device_ = nullptr;
  }

  // Every sample s of `target` (its attachment view, in its attachment layout) from rows s * height of `values`
  // (sampled, in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL).
  void fill(VkCommandBuffer cmd, VkImageView target, VkFormat format, VkSampleCountFlagBits samples, bool depth,
            VkImageView values, uint32_t width, uint32_t height) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    expect(fn.vkAllocateDescriptorSets(d, &ai, &set) == VK_SUCCESS, "fill set");
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, values, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    fn.vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
    const VkRenderPass pass = render_pass(format, samples, depth);
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass;
    fb.attachmentCount = 1;
    fb.pAttachments = &target;
    fb.width = width;
    fb.height = height;
    fb.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    expect(fn.vkCreateFramebuffer(d, &fb, nullptr, &framebuffer) == VK_SUCCESS, "fill framebuffer");
    framebuffers_.push_back(framebuffer);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass;
    begin.framebuffer = framebuffer;
    begin.renderArea.extent = {width, height};
    fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    const VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {width, height}};
    fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
    fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
    for (uint32_t s = 0; s < uint32_t(samples); ++s) {
      fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline(format, samples, depth, s, pass));
      const int32_t info[4] = {int32_t(s * height), 0, 0, 0};
      fn.vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(info), info);
      fn.vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    fn.vkCmdEndRenderPass(cmd);
  }

  void end_round() {
    for (VkFramebuffer f : framebuffers_) device_->fn.vkDestroyFramebuffer(device_->handle, f, nullptr);
    framebuffers_.clear();
    device_->fn.vkResetDescriptorPool(device_->handle, pool_, 0);
  }

 private:
  VkRenderPass render_pass(VkFormat format, VkSampleCountFlagBits samples, bool depth) {
    const uint64_t key = uint64_t(format) | uint64_t(samples) << 32 | uint64_t(depth) << 40;
    auto found = passes_.find(key);
    if (found != passes_.end()) return found->second;
    const VkImageLayout layout =
        depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentDescription a{};
    a.format = format;
    a.samples = samples;
    a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.initialLayout = a.finalLayout = layout;
    const VkAttachmentReference ref{0, layout};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = depth ? 0 : 1;
    sub.pColorAttachments = depth ? nullptr : &ref;
    sub.pDepthStencilAttachment = depth ? &ref : nullptr;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    VkRenderPass pass = VK_NULL_HANDLE;
    expect(device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &pass) == VK_SUCCESS, "fill pass");
    passes_[key] = pass;
    return pass;
  }

  VkPipeline pipeline(VkFormat format, VkSampleCountFlagBits samples, bool depth, uint32_t sample,
                      VkRenderPass pass) {
    const uint64_t key = uint64_t(format) | uint64_t(samples) << 32 | uint64_t(depth) << 40 | uint64_t(sample) << 48;
    auto found = pipelines_.find(key);
    if (found != pipelines_.end()) return found->second;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = depth ? depth_ : color_;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    const VkSampleMask mask = 1u << sample;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = samples;
    ms.pSampleMask = &mask;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = ds.depthWriteEnable = depth ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = depth ? 0 : 1;
    cb.pAttachments = depth ? nullptr : &ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vi;
    info.pInputAssemblyState = &ia;
    info.pViewportState = &vp;
    info.pRasterizationState = &rs;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &ds;
    info.pColorBlendState = &cb;
    info.pDynamicState = &dy;
    info.layout = layout_;
    info.renderPass = pass;
    VkPipeline p = VK_NULL_HANDLE;
    expect(device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &p) ==
               VK_SUCCESS,
           "fill pipeline");
    pipelines_[key] = p;
    return p;
  }

  Device* device_ = nullptr;
  VkShaderModule vertex_ = VK_NULL_HANDLE, color_ = VK_NULL_HANDLE, depth_ = VK_NULL_HANDLE;
  VkSampler point_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::map<uint64_t, VkRenderPass> passes_;
  std::map<uint64_t, VkPipeline> pipelines_;
  std::vector<VkFramebuffer> framebuffers_;
};

// Takes an image from any layout to another, waiting for everything before.
void to_layout(const Device& device, VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects,
               VkImageLayout from, VkImageLayout to) {
  barrier(device, cmd, image, aspects, from, to, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
}

bool make_ms_image(Allocator& allocator, VkFormat format, uint32_t width, uint32_t height,
                   VkSampleCountFlagBits samples, bool depth, Image& out) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = samples;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT |
               (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  return allocator.make_image(info, backend::MemoryUse::kDevice, out);
}

struct MsaaTotals {
  uint64_t rounds[5] = {};  // color down, color up, color delta, depth down, depth up
  uint64_t copies = 0, skipped = 0, unsupported = 0, bytes = 0, nan = 0;
};

// A random depth in 0 to 1, with values near the ends.
float random_depth() {
  const float edges[] = {0.0f, 1.0f, 6.103515625e-05f, 0.999999f, 1e-30f, 0.5f};
  return rnd(4) ? float(g_rng() >> 8) / 16777215.0f : edges[rnd(6)];
}

void run_msaa(Device& device, Allocator& allocator, Blitter& blitter, Reference& reference, Filler& filler,
              uint32_t rounds, MsaaTotals& totals) {
  const auto& fn = device.fn;
  CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  for (uint32_t round = 0; round < rounds; ++round) {
    const bool depth = rnd(3) == 0;
    const VkFormat format = depth ? kDepthSources[rnd(2) | g_no_d24] : kColorSources[rnd(5)];
    const VkSampleCountFlagBits samples = rnd(2) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_2_BIT;
    const uint32_t n = uint32_t(samples);
    const uint32_t w = 1 + rnd(40), h = 1 + rnd(40);
    // 0 down, 1 up, 2 the delta (color only).
    const uint32_t mode = rnd(depth ? 2 : 3);
    const uint32_t mode_index = depth ? 3 + mode : mode;
    const VkImageUsageFlags ms_usage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkImageFormatProperties properties{};
    if (device.instance->fn.vkGetPhysicalDeviceImageFormatProperties(device.physical, format, VK_IMAGE_TYPE_2D,
                                                                     VK_IMAGE_TILING_OPTIMAL, ms_usage, 0,
                                                                     &properties) != VK_SUCCESS ||
        !(properties.sampleCounts & samples)) {
      ++totals.unsupported;
      continue;
    }
    const VkImageAspectFlags aspects =
        depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageAspectFlags view_aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageLayout attachment =
        depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkFormat values_format = depth ? VK_FORMAT_R32_SFLOAT : format;
    const VkImageUsageFlags attach_usage =
        depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    // The images: the values of the samples, two multisampled images, two of one sample (down: the destinations;
    // up: the samples taken out, n rows of them), the source of an up copy and kColorDelta's `before`.
    Image values, ms[2], single[2], source, before;
    bool ok = make_image(allocator, values_format, w, h * n,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, values);
    for (Image& m : ms) ok = ok && make_ms_image(allocator, format, w, h, samples, depth, m);
    const uint32_t single_height = mode == 0 ? h : h * n;
    for (Image& s : single) {
      ok = ok && make_image(allocator, format, w, single_height,
                            attach_usage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            s);
    }
    ok = ok && make_image(allocator, format, w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                          source);
    if (mode == 2) {
      ok = ok && make_image(allocator, format, w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            before);
    }
    expect(ok, "the images of an MSAA round");
    if (!ok) break;
    const VkImageView values_view = make_view(device, values.handle, values_format, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageView ms_attach[2], ms_sampled[2], single_attach[2];
    for (uint32_t i = 0; i < 2; ++i) {
      ms_attach[i] = make_view(device, ms[i].handle, format, aspects);
      ms_sampled[i] = make_view(device, ms[i].handle, format, view_aspect);
      single_attach[i] = make_view(device, single[i].handle, format, aspects);
    }
    const VkImageView source_view = make_view(device, source.handle, format, view_aspect);
    const VkImageView before_view =
        mode == 2 ? make_view(device, before.handle, format, VK_IMAGE_ASPECT_COLOR_BIT) : VK_NULL_HANDLE;

    // The data: the values, then the destinations' first contents (down only; depth then stencil), the source,
    // `before`.
    const uint32_t texel = depth ? 4 : texel_bytes(format);
    const VkDeviceSize values_size = VkDeviceSize(w) * h * n * (depth ? 4 : texel);
    const VkDeviceSize image_size = VkDeviceSize(w) * h * texel, stencil_size = VkDeviceSize(w) * h;
    // Each part starts at 16 bytes: a copy to a picture starts at whole texels, to depth and stencil at 4 bytes.
    const auto next = [](VkDeviceSize at) { return (at + 15) & ~VkDeviceSize(15); };
    const VkDeviceSize at_single = next(values_size), at_stencil = next(at_single + image_size),
                       at_source = next(at_stencil + stencil_size), at_before = next(at_source + image_size),
                       upload_size = at_before + image_size;
    Buffer upload;
    expect(allocator.make_buffer(upload_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, upload),
           "upload buffer");
    uint8_t* up = upload.data();
    auto fill_depth = [&](uint8_t* p, size_t texels) {
      for (size_t i = 0; i < texels; ++i) {
        if (format == VK_FORMAT_D24_UNORM_S8_UINT) {
          const uint32_t word = uint32_t(g_rng()) & 0xFFFFFF;
          std::memcpy(p + 4 * i, &word, 4);
        } else {
          const float v = random_depth();
          std::memcpy(p + 4 * i, &v, 4);
        }
      }
    };
    if (depth) {
      for (size_t i = 0; i < size_t(w) * h * n; ++i) {
        const float v = random_depth();
        std::memcpy(up + 4 * i, &v, 4);
      }
      fill_depth(up + at_single, size_t(w) * h);
      for (VkDeviceSize i = 0; i < stencil_size; ++i) up[at_stencil + i] = uint8_t(rnd(256));
      fill_depth(up + at_source, size_t(w) * h);
    } else {
      fill_color(format, up, size_t(w) * h * n, rnd(2) == 0);
      fill_color(format, up + at_single, size_t(w) * h, rnd(2) == 0);
      fill_color(format, up + at_source, size_t(w) * h, rnd(2) == 0);
      fill_color(format, up + at_before, size_t(w) * h, rnd(2) == 0);
    }
    allocator.flush(upload.memory);

    VkCommandBuffer cmd = pool.begin();
    auto upload_to = [&](const Image& image, VkImageAspectFlags image_aspects, VkDeviceSize offset,
                         VkDeviceSize stencil_offset, uint32_t height) {
      to_layout(device, cmd, image.handle, image_aspects, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      VkBufferImageCopy r{};
      r.bufferOffset = offset;
      r.imageExtent = {w, height, 1};
      r.imageSubresource = {(image_aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                                        : image_aspects,
                            0, 0, 1};
      fn.vkCmdCopyBufferToImage(cmd, upload.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
      if (image_aspects & VK_IMAGE_ASPECT_STENCIL_BIT) {
        r.bufferOffset = stencil_offset;
        r.imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1};
        fn.vkCmdCopyBufferToImage(cmd, upload.handle, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
      }
    };
    upload_to(values, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, h * n);
    to_layout(device, cmd, values.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    upload_to(source, aspects, at_source, at_stencil, h);
    to_layout(device, cmd, source.handle, aspects, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (mode == 2) {
      upload_to(before, VK_IMAGE_ASPECT_COLOR_BIT, at_before, 0, h);
      to_layout(device, cmd, before.handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    for (uint32_t i = 0; i < 2; ++i) {
      if (mode == 0) {
        upload_to(single[i], aspects, at_single, at_stencil, h);
        to_layout(device, cmd, single[i].handle, aspects, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, attachment);
      } else {
        to_layout(device, cmd, single[i].handle, aspects, VK_IMAGE_LAYOUT_UNDEFINED, attachment);
      }
      // Down reads the first multisampled image only; up and the delta write both, filled alike.
      if (mode != 0 || i == 0) {
        to_layout(device, cmd, ms[i].handle, aspects, VK_IMAGE_LAYOUT_UNDEFINED, attachment);
        filler.fill(cmd, ms_attach[i], format, samples, depth, values_view, w, h);
      }
    }

    // The copies.
    const uint32_t count = 1 + rnd(3);
    for (uint32_t c = 0; c < count; ++c) {
      BlitOptions options;
      BlitRect from, to;
      from.x = rnd_range(0, int32_t(w) - 1);
      from.y = rnd_range(0, int32_t(h) - 1);
      from.width = 1 + rnd(w - uint32_t(from.x));
      from.height = 1 + rnd(h - uint32_t(from.y));
      to.x = rnd(8) ? rnd_range(0, int32_t(w) - 1) : rnd_range(0, int32_t(w) + 2);
      to.y = rnd(8) ? rnd_range(0, int32_t(h) - 1) : rnd_range(0, int32_t(h) + 2);
      to.width = from.width;
      to.height = from.height;
      if (!rnd(6)) from = to = {0, 0, w, h};  // the whole image, as MsaaDown and MsaaUp copy
      if (!depth && mode != 2) {
        options.swap_red_blue = rnd(2);
        options.scale = std::ldexp(1.0f, rnd(3) ? 0 : rnd_range(-37, 31));
        options.float_7e3 = !rnd(3);
        options.fixed16 = !rnd(3);
      }
      BlitSource kind;
      if (mode == 0) {
        kind = depth ? BlitSource::kDepthMsaaToDepth : BlitSource::kColorMsaa;
        options.samples = n;
        options.sample = rnd_range(-1, int32_t(n) - 1);
        for (uint32_t i = 0; i < 2; ++i) {
          const BlitTarget target{single_attach[i], format, w, h, VK_SAMPLE_COUNT_1_BIT};
          if (i == 0) {
            const VkImageLayout last = c == 0 ? attachment : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            to_layout(device, cmd, ms[0].handle, aspects, last, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            const bool ours = blitter.copy(cmd, kind, ms_sampled[0], VK_NULL_HANDLE, from, target, to, options);
            VkRect2D scissor;
            expect(ours == blit_scissor(to, w, h, scissor), "an MSAA copy is recorded exactly when it writes a pixel");
            if (ours) {
              ++totals.copies;
            } else {
              ++totals.skipped;
            }
          } else {
            reference.copy(cmd, kind, ms_sampled[0], VK_NULL_HANDLE, from, target, to, options);
          }
        }
      } else {
        kind = mode == 2 ? BlitSource::kColorDelta : depth ? BlitSource::kDepthToDepth : BlitSource::kColor;
        if (mode == 2) options.before = before_view;
        if (kind == BlitSource::kDepthToDepth && rnd(2)) {  // scaled, the nearest texel
          to.width = 1 + rnd(48);
          to.height = 1 + rnd(48);
        }
        for (uint32_t i = 0; i < 2; ++i) {
          const BlitTarget target{ms_attach[i], format, w, h, samples};
          if (i == 0) {
            const bool ours = blitter.copy(cmd, kind, source_view, VK_NULL_HANDLE, from, target, to, options);
            VkRect2D scissor;
            expect(ours == blit_scissor(to, w, h, scissor), "an MSAA copy is recorded exactly when it writes a pixel");
            if (ours) {
              ++totals.copies;
            } else {
              ++totals.skipped;
            }
          } else {
            reference.copy(cmd, kind, source_view, VK_NULL_HANDLE, from, target, to, options);
          }
        }
      }
    }
    // Up and the delta: every sample of both taken out by our copy of one sample, into row s * h.
    if (mode != 0) {
      for (uint32_t i = 0; i < 2; ++i) {
        to_layout(device, cmd, ms[i].handle, aspects, attachment, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        for (uint32_t s = 0; s < n; ++s) {
          BlitOptions options;
          options.samples = n;
          options.sample = int32_t(s);
          const BlitTarget target{single_attach[i], format, w, h * n, VK_SAMPLE_COUNT_1_BIT};
          expect(blitter.copy(cmd, depth ? BlitSource::kDepthMsaaToDepth : BlitSource::kColorMsaa, ms_sampled[i],
                              VK_NULL_HANDLE, {0, 0, w, h}, target, {0, int32_t(s * h), w, h}, options),
                 "a sample taken out");
        }
      }
    }

    // Read back: color, or depth then stencil.
    const VkDeviceSize back_size = VkDeviceSize(w) * single_height * (texel + (depth ? 1 : 0));
    Buffer back[2];
    for (uint32_t i = 0; i < 2; ++i) {
      expect(allocator.make_buffer(back_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                   back[i]),
             "readback buffer");
      to_layout(device, cmd, single[i].handle, aspects, attachment, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkBufferImageCopy r{};
      r.imageExtent = {w, single_height, 1};
      r.imageSubresource = {view_aspect, 0, 0, 1};
      fn.vkCmdCopyImageToBuffer(cmd, single[i].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back[i].handle, 1, &r);
      if (depth) {
        r.bufferOffset = VkDeviceSize(w) * single_height * 4;
        r.imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1};
        fn.vkCmdCopyImageToBuffer(cmd, single[i].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back[i].handle, 1,
                                  &r);
      }
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                            0, nullptr);
    const uint64_t point = pool.submit(cmd);
    blitter.close(point);
    expect(point && device.graphics.wait(point), "submit and wait");
    reference.end_round();
    filler.end_round();

    allocator.invalidate(back[0].memory);
    allocator.invalidate(back[1].memory);
    const uint8_t* a = back[0].data();
    const uint8_t* b = back[1].data();
    const uint32_t fb = depth ? 0 : float_bytes(format);
    const size_t texels = size_t(w) * single_height;
    uint32_t bad = 0;
    for (size_t i = 0; i < texels * texel;) {
      const uint32_t step = depth ? 4 : fb ? fb : 1;
      bool same;
      if (depth) {
        uint32_t x, y;
        std::memcpy(&x, a + i, 4);
        std::memcpy(&y, b + i, 4);
        const uint32_t mask = format == VK_FORMAT_D24_UNORM_S8_UINT ? 0xFFFFFFu : 0xFFFFFFFFu;
        same = (x & mask) == (y & mask);
      } else {
        const bool nan = fb && is_nan(a + i, fb) && is_nan(b + i, fb);
        if (nan) ++totals.nan;
        same = nan || std::memcmp(a + i, b + i, step) == 0;
      }
      if (!same && g_failures + bad < 12) {
        std::printf("   MSAA round %u mode %u format %d samples %u texel %llu,%llu: ours", round, mode_index,
                    int(format), n, (unsigned long long)(i / texel % w), (unsigned long long)(i / texel / w));
        for (uint32_t k = 0; k < step; ++k) std::printf(" %02X", a[i + k]);
        std::printf(", NativeXRenderer's");
        for (uint32_t k = 0; k < step; ++k) std::printf(" %02X", b[i + k]);
        std::printf("\n");
      }
      bad += !same;
      totals.bytes += step;
      i += step;
    }
    if (depth) {
      // The stencil: kept by the depth copies, so both are as uploaded (down), or both as the copies left them.
      const uint8_t* sa = a + texels * 4;
      const uint8_t* sb = b + texels * 4;
      if (mode == 0) {
        bool kept = std::memcmp(sa, up + at_stencil, texels) == 0 && std::memcmp(sb, up + at_stencil, texels) == 0;
        expect(kept, "a down copy of depth keeps the stencil");
      }
    }
    char what[128];
    std::snprintf(what, sizeof(what), "MSAA round %u (mode %u, format %d, %u samples): every byte equal to "
                  "NativeXRenderer's", round, mode_index, int(format), n);
    expect(!bad, what);
    ++totals.rounds[mode_index];

    fn.vkDestroyImageView(device.handle, values_view, nullptr);
    for (uint32_t i = 0; i < 2; ++i) {
      fn.vkDestroyImageView(device.handle, ms_attach[i], nullptr);
      fn.vkDestroyImageView(device.handle, ms_sampled[i], nullptr);
      fn.vkDestroyImageView(device.handle, single_attach[i], nullptr);
    }
    fn.vkDestroyImageView(device.handle, source_view, nullptr);
    if (before_view) fn.vkDestroyImageView(device.handle, before_view, nullptr);
    for (Image* image : {&values, &ms[0], &ms[1], &single[0], &single[1], &source, &before}) {
      if (image->handle) allocator.destroy(*image);
    }
    allocator.destroy(upload);
    for (Buffer& buffer : back) allocator.destroy(buffer);
  }
  pool.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t rounds = 1000, seed = 1, msaa_rounds = 200;
  std::string nxr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--nxr") && i + 1 < argc) nxr = argv[++i];
    else if (!std::strcmp(argv[i], "--msaa-rounds") && i + 1 < argc) msaa_rounds = uint32_t(std::atoi(argv[++i]));
  }
  if (nxr.empty()) {
    std::printf("FAIL give --nxr with the folder of NativeXRenderer's compiled shaders\n");
    return 2;
  }
  g_rng.seed(seed);
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf blit test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  {
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    VkFormatProperties d24{};
    device.instance->fn.vkGetPhysicalDeviceFormatProperties(device.physical, kDepthSources[0], &d24);
    g_no_d24 = !(d24.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    Blitter blitter;
    // Small pools, so that pools fill, are set aside and are reset once the queue passed them.
    expect(blitter.create(device, device.graphics, &error, 4), "blitter");
    Reference reference;
    if (!reference.create(device, nxr)) {
      std::printf("FAIL NativeXRenderer's shaders\n");
      return 2;
    }
    Totals totals;
    run(device, allocator, blitter, reference, rounds, totals);
    std::printf("seed %u: %u rounds, copies: %llu color, %llu depth, %llu color scaled, %llu depth scaled, %llu "
                "packed, %llu with nothing to write; %llu bytes compared, %llu written, %llu NaN, %u pipelines, %u "
                "pools\n",
                seed, rounds, (unsigned long long)totals.copies[0], (unsigned long long)totals.copies[1],
                (unsigned long long)totals.copies[2], (unsigned long long)totals.copies[3],
                (unsigned long long)totals.copies[4], (unsigned long long)totals.skipped,
                (unsigned long long)totals.bytes, (unsigned long long)totals.written,
                (unsigned long long)totals.nan, blitter.stats().pipelines, blitter.stats().pools);
    Filler filler;
    if (!filler.create(device, nxr)) {
      std::printf("FAIL the MSAA fill shaders\n");
      return 2;
    }
    MsaaTotals msaa;
    run_msaa(device, allocator, blitter, reference, filler, msaa_rounds, msaa);
    std::printf("seed %u: %u MSAA rounds: %llu color down, %llu color up, %llu color delta, %llu depth down, %llu "
                "depth up; %llu copies, %llu with nothing to write, %llu not supported here; %llu bytes compared, "
                "%llu NaN\n",
                seed, msaa_rounds, (unsigned long long)msaa.rounds[0], (unsigned long long)msaa.rounds[1],
                (unsigned long long)msaa.rounds[2], (unsigned long long)msaa.rounds[3],
                (unsigned long long)msaa.rounds[4], (unsigned long long)msaa.copies, (unsigned long long)msaa.skipped,
                (unsigned long long)msaa.unsupported, (unsigned long long)msaa.bytes, (unsigned long long)msaa.nan);
    device.graphics.wait_idle();
    filler.destroy();
    blitter.destroy();
    reference.destroy();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("%s: %llu checks, %d failures\n", g_failures ? "FAIL" : "PASS", (unsigned long long)g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
