// The post antialiasing of the finished scene on our layer (task T-0211). aa.h says what is done and where the rules
// come from; each step below names the place of NativeXRenderer's aa.cpp it follows.
#include "aa.h"

#include <algorithm>
#include <cfloat>
#include <cstring>
#include <utility>

namespace bf::render::features::aa {

namespace {

// The SPIR-V of shaders.py: NativeXRenderer's shader text, with SMAA's and CMAA 2's (notices in the file).
#include "aa_spirv.inc"
// SMAA's area and search textures.
#include "smaa_lookup.inc"

struct Code {
  const uint32_t* words;
  size_t bytes;
};
template <size_t N>
constexpr Code code(const uint32_t (&words)[N]) {
  return {words, sizeof(words)};
}

// By SMAA preset (LOW, MEDIUM, HIGH, ULTRA): the edges, weights and blending passes' vertex and pixel shaders.
struct SmaaCode {
  Code edges_vs, edges_ps, weights_vs, weights_ps, blend_vs, blend_ps;
};
const SmaaCode kSmaa[4] = {
    {code(kSpv_smaa_low_edges_vs), code(kSpv_smaa_low_edges_ps), code(kSpv_smaa_low_weights_vs),
     code(kSpv_smaa_low_weights_ps), code(kSpv_smaa_low_blend_vs), code(kSpv_smaa_low_blend_ps)},
    {code(kSpv_smaa_medium_edges_vs), code(kSpv_smaa_medium_edges_ps), code(kSpv_smaa_medium_weights_vs),
     code(kSpv_smaa_medium_weights_ps), code(kSpv_smaa_medium_blend_vs), code(kSpv_smaa_medium_blend_ps)},
    {code(kSpv_smaa_high_edges_vs), code(kSpv_smaa_high_edges_ps), code(kSpv_smaa_high_weights_vs),
     code(kSpv_smaa_high_weights_ps), code(kSpv_smaa_high_blend_vs), code(kSpv_smaa_high_blend_ps)},
    {code(kSpv_smaa_ultra_edges_vs), code(kSpv_smaa_ultra_edges_ps), code(kSpv_smaa_ultra_weights_vs),
     code(kSpv_smaa_ultra_weights_ps), code(kSpv_smaa_ultra_blend_vs), code(kSpv_smaa_ultra_blend_ps)},
};

// The descriptor layouts. Binding numbers are the shaders' own (NativeXRenderer's DiligentCore finds them by name).
enum LayoutIndex : uint32_t {
  kLayoutLinear2,  // 0 the constants, 1 and 2 textures with the linear sampler: SMAA edges and blending, FXAA
  kLayoutWeights,  // 0, 1 and 2 linear, 3 the point sampler: SMAA weights (areaTex linear, searchTex point)
  kLayoutPoint2,   // 0, 1 and 2 with the point sampler: CMAA 2's output
  kLayoutCmaaEdges,
  kLayoutCmaaArgs,
  kLayoutCmaaProcess,
  kLayoutCmaaApply,
  kLayoutCount,
};

constexpr VkDescriptorType kUbo = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr VkDescriptorType kSampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr VkDescriptorType kStorageImage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr VkDescriptorType kSsbo = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;

void fail(std::string* error, const std::string& what) {
  if (error && error->empty()) *error = what;
}

}  // namespace

// ---- Settings ----

Setting parse_setting(std::string_view name) {
  // Antialiasing::ParseMode.
  Setting s;
  if (name == "off") {
    s.mode = Mode::kOff;
    return s;
  }
  if (name == "fxaa") {
    s.mode = Mode::kFxaa;
    return s;
  }
  if (name.substr(0, 4) == "cmaa") {
    s.mode = Mode::kCmaa;
    s.cmaa_threshold = name == "cmaa_low" ? 0.15f : name == "cmaa_medium" ? 0.10f : name == "cmaa_ultra" ? 0.05f : 0.07f;
    return s;
  }
  s.mode = Mode::kSmaa;
  s.smaa_preset = name == "smaa_low" ? 0 : name == "smaa_medium" ? 1 : name == "smaa_ultra" ? 3 : 2;
  s.known = name == "smaa" || name == "smaa_low" || name == "smaa_medium" || name == "smaa_high" || name == "smaa_ultra";
  return s;
}

const char* mode_name(Mode mode) {
  switch (mode) {
    case Mode::kFxaa: return "FXAA";
    case Mode::kSmaa: return "SMAA";
    case Mode::kCmaa: return "CMAA 2";
    default: return "off";
  }
}

// ---- Creation ----

bool Antialiasing::create(backend::Device& device, backend::Allocator& allocator, const Setting& setting,
                          std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  setting_ = setting;
  if (setting_.mode == Mode::kOff) return true;
  if (!device.features.dynamic_rendering) {
    fail(error, "the device has no dynamic rendering");
    destroy();
    return false;
  }
  const auto& fn = device.fn;
  // NativeXRenderer's two samplers (CreatePass): linear or point in every filter, clamped, as DiligentCore makes a
  // SamplerDesc (every level).
  auto sampler = [&](VkFilter filter, VkSamplerMipmapMode mip, VkSampler& out) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = mip;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.minLod = 0.0f;
    info.maxLod = FLT_MAX;
    return fn.vkCreateSampler(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  bool ok = sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_) &&
            sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_);
  if (!ok) fail(error, "vkCreateSampler failed");
  ok = ok && make_layouts(error) && make_modules(error);
  if (ok && setting_.mode == Mode::kCmaa) {
    // Initialize: the counters (64 bytes) and the indirect arguments (16), zero at the start.
    ok = allocator.make_buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               backend::MemoryUse::kDevice, cmaa_control_) &&
         allocator.make_buffer(16,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               backend::MemoryUse::kDevice, cmaa_indirect_) &&
         make_compute(cmaa_edges_, error) && make_compute(cmaa_args_, error) && make_compute(cmaa_process_, error) &&
         make_compute(cmaa_apply_, error);
    if (!ok) fail(error, "CMAA 2's buffers or pipelines");
  }
  if (ok && setting_.mode == Mode::kSmaa) {
    // The lookup textures (CreateLookupTexture): RG8 and R8, uploaded at the first application.
    ok = make_image(area_, kSmaaAreaWidth, kSmaaAreaHeight, VK_FORMAT_R8G8_UNORM,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
         make_image(search_, kSmaaSearchWidth, kSmaaSearchHeight, VK_FORMAT_R8_UNORM,
                    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
         allocator.make_buffer(sizeof(kSmaaArea), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload,
                               area_upload_) &&
         allocator.make_buffer(sizeof(kSmaaSearch), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload,
                               search_upload_);
    if (ok) {
      std::memcpy(area_upload_.data(), kSmaaArea, sizeof(kSmaaArea));
      std::memcpy(search_upload_.data(), kSmaaSearch, sizeof(kSmaaSearch));
      allocator.flush(area_upload_.memory);
      allocator.flush(search_upload_.memory);
    } else {
      fail(error, "SMAA's lookup textures");
    }
  }
  if (!ok) {
    destroy();
    return false;
  }
  return true;
}

bool Antialiasing::make_layouts(std::string* error) {
  const auto& fn = device_->fn;
  struct B {
    uint32_t binding;
    VkDescriptorType type;
    int sampler;  // 0 none, 1 linear, 2 point
  };
  const VkShaderStageFlags graphics = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  const std::vector<std::vector<B>> table = {
      {{0, kUbo, 0}, {1, kSampled, 1}, {2, kSampled, 1}},
      {{0, kUbo, 0}, {1, kSampled, 1}, {2, kSampled, 1}, {3, kSampled, 2}},
      {{0, kUbo, 0}, {1, kSampled, 2}, {2, kSampled, 2}},
      // CMAA 2 (cmaa_shaders.h): EdgesColor2x2CS, ComputeDispatchArgsCS, ProcessCandidatesCS, DeferredColorApply2x2CS.
      {{0, kUbo, 0}, {1, kSsbo, 0}, {2, kSampled, 2}, {3, kStorageImage, 0}, {4, kStorageImage, 0}, {5, kSsbo, 0}},
      {{0, kUbo, 0}, {1, kSsbo, 0}, {2, kSsbo, 0}},
      {{0, kUbo, 0}, {1, kSsbo, 0}, {2, kSampled, 2}, {3, kStorageImage, 0}, {4, kStorageImage, 0}, {5, kSsbo, 0},
       {6, kSsbo, 0}, {7, kSsbo, 0}},
      {{0, kUbo, 0}, {1, kSsbo, 0}, {2, kStorageImage, 0}, {3, kSsbo, 0}, {4, kSsbo, 0}, {5, kStorageImage, 0}},
  };
  layouts_.assign(kLayoutCount, Layout{});
  for (uint32_t i = 0; i < kLayoutCount; ++i) {
    const VkShaderStageFlags stages = i < kLayoutCmaaEdges ? graphics : VK_SHADER_STAGE_COMPUTE_BIT;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (const B& b : table[i]) {
      VkDescriptorSetLayoutBinding d{};
      d.binding = b.binding;
      d.descriptorType = b.type;
      d.descriptorCount = 1;
      d.stageFlags = stages;
      d.pImmutableSamplers = b.sampler == 1 ? &linear_ : b.sampler == 2 ? &point_ : nullptr;
      bindings.push_back(d);
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    if (fn.vkCreateDescriptorSetLayout(device_->handle, &info, nullptr, &layouts_[i].set) != VK_SUCCESS) {
      fail(error, "vkCreateDescriptorSetLayout failed");
      return false;
    }
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &layouts_[i].set;
    if (fn.vkCreatePipelineLayout(device_->handle, &pl, nullptr, &layouts_[i].pipeline) != VK_SUCCESS) {
      fail(error, "vkCreatePipelineLayout failed");
      return false;
    }
  }
  return true;
}

bool Antialiasing::make_modules(std::string* error) {
  const auto& fn = device_->fn;
  auto module = [&](const Code& c, VkShaderModule& out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = c.bytes;
    info.pCode = c.words;
    if (fn.vkCreateShaderModule(device_->handle, &info, nullptr, &out) == VK_SUCCESS) return true;
    out = VK_NULL_HANDLE;
    fail(error, "vkCreateShaderModule failed");
    return false;
  };
  switch (setting_.mode) {
    case Mode::kSmaa: {
      const SmaaCode& s = kSmaa[std::min<uint32_t>(setting_.smaa_preset, 3)];
      smaa_edges_.layout_index = kLayoutLinear2;
      smaa_weights_.layout_index = kLayoutWeights;
      output_.layout_index = kLayoutLinear2;
      smaa_edges_.name = "aa SMAA edges", smaa_weights_.name = "aa SMAA weights", output_.name = "aa SMAA blending";
      return module(s.edges_vs, smaa_edges_.vertex) && module(s.edges_ps, smaa_edges_.pixel) &&
             module(s.weights_vs, smaa_weights_.vertex) && module(s.weights_ps, smaa_weights_.pixel) &&
             module(s.blend_vs, output_.vertex) && module(s.blend_ps, output_.pixel);
    }
    case Mode::kFxaa:
      output_.layout_index = kLayoutLinear2;
      output_.name = "aa FXAA";
      return module(code(kSpv_fxaa_vs), output_.vertex) && module(code(kSpv_fxaa_ps), output_.pixel);
    case Mode::kCmaa:
      // OutputPass: FXAA's vertex shader and the output pixel shader.
      output_.layout_index = kLayoutPoint2;
      cmaa_edges_.layout_index = kLayoutCmaaEdges;
      cmaa_args_.layout_index = kLayoutCmaaArgs;
      cmaa_process_.layout_index = kLayoutCmaaProcess;
      cmaa_apply_.layout_index = kLayoutCmaaApply;
      output_.name = "aa CMAA output", cmaa_edges_.name = "aa CMAA edges", cmaa_args_.name = "aa CMAA arguments";
      cmaa_process_.name = "aa CMAA candidates", cmaa_apply_.name = "aa CMAA apply";
      return module(code(kSpv_fxaa_vs), output_.vertex) && module(code(kSpv_cmaa_output_ps), output_.pixel) &&
             module(code(kSpv_cmaa_edges_cs), cmaa_edges_.module) && module(code(kSpv_cmaa_args_cs), cmaa_args_.module) &&
             module(code(kSpv_cmaa_process_cs), cmaa_process_.module) &&
             module(code(kSpv_cmaa_apply_cs), cmaa_apply_.module);
    default:
      return true;
  }
}

VkPipeline Antialiasing::graphics(Pass& pass, VkFormat format) {
  auto found = pass.pipelines.find(format);
  if (found != pass.pipelines.end()) return found->second;
  VkPipeline& made = pass.pipelines[format];
  // CreatePass: one render target of the format, no depth, a triangle list, no culling, no blending.
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = pass.vertex;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = pass.pixel;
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
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &blend_attachment;
  const VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &format;

  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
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
  info.layout = layouts_[pass.layout_index].pipeline;
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) !=
      VK_SUCCESS) {
    made = VK_NULL_HANDLE;
    ++stats_.failed_pipelines;
    backend::log(2, "antialiasing: no pipeline for target format %d", int(format));
  } else {
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), pass.name);
    ++stats_.pipelines;
  }
  return made;
}

bool Antialiasing::make_compute(Compute& compute, std::string* error) {
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = compute.module;
  info.stage.pName = "main";
  info.layout = layouts_[compute.layout_index].pipeline;
  if (device_->fn.vkCreateComputePipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &compute.pipeline) !=
      VK_SUCCESS) {
    compute.pipeline = VK_NULL_HANDLE;
    fail(error, "vkCreateComputePipelines failed");
    return false;
  }
  device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(compute.pipeline), compute.name);
  ++stats_.pipelines;
  return true;
}

void Antialiasing::destroy() {
  if (device_) {
    const auto& fn = device_->fn;
    const VkDevice d = device_->handle;
    for (TextureSet& s : sets_) free_set(s);
    for (Retired& r : retired_) free_set(r.set);
    retired_.clear();
    for (Pass* p : {&smaa_edges_, &smaa_weights_, &output_}) {
      for (auto& [format, pipeline] : p->pipelines) {
        if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
      }
      if (p->vertex) fn.vkDestroyShaderModule(d, p->vertex, nullptr);
      if (p->pixel) fn.vkDestroyShaderModule(d, p->pixel, nullptr);
      *p = Pass{};
    }
    for (Compute* c : {&cmaa_edges_, &cmaa_args_, &cmaa_process_, &cmaa_apply_}) {
      if (c->pipeline) fn.vkDestroyPipeline(d, c->pipeline, nullptr);
      if (c->module) fn.vkDestroyShaderModule(d, c->module, nullptr);
      *c = Compute{};
    }
    for (Layout& l : layouts_) {
      if (l.pipeline) fn.vkDestroyPipelineLayout(d, l.pipeline, nullptr);
      if (l.set) fn.vkDestroyDescriptorSetLayout(d, l.set, nullptr);
    }
    for (ImageSet* i : {&area_, &search_}) {
      if (i->view) fn.vkDestroyImageView(d, i->view, nullptr);
      if (i->image.handle) allocator_->destroy(i->image);
      *i = ImageSet{};
    }
    for (backend::Buffer* b : {&area_upload_, &search_upload_, &cmaa_control_, &cmaa_indirect_}) {
      if (b->handle) allocator_->destroy(*b);
      *b = backend::Buffer{};
    }
    if (linear_) fn.vkDestroySampler(d, linear_, nullptr);
    if (point_) fn.vkDestroySampler(d, point_, nullptr);
  }
  layouts_.clear();
  linear_ = point_ = VK_NULL_HANDLE;
  lookups_uploaded_ = cmaa_zeroed_ = false;
  uses_ = 0;
  waiting_ = nullptr;
  device_ = nullptr;
  allocator_ = nullptr;
  setting_ = Setting{};
  stats_ = Stats{};
}

// ---- Texture sets (EnsureTextures) ----

bool Antialiasing::make_image(ImageSet& out, uint32_t width, uint32_t height, VkFormat format,
                              VkImageUsageFlags usage) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, out.image)) return false;
  VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  v.image = out.image.handle;
  v.viewType = VK_IMAGE_VIEW_TYPE_2D;
  v.format = format;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &v, nullptr, &out.view) != VK_SUCCESS) {
    out.view = VK_NULL_HANDLE;
    allocator_->destroy(out.image);
    out.image = backend::Image{};
    return false;
  }
  out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  return true;
}

void Antialiasing::free_set(TextureSet& set) {
  if (!device_) return;
  const auto& fn = device_->fn;
  for (ImageSet* i : {&set.color, &set.edges, &set.weights, &set.heads, &set.resolved}) {
    if (i->view) fn.vkDestroyImageView(device_->handle, i->view, nullptr);
    if (i->image.handle) allocator_->destroy(i->image);
  }
  for (backend::Buffer* b : {&set.candidates, &set.items, &set.locations, &set.constants, &set.cmaa_constants}) {
    if (b->handle) allocator_->destroy(*b);
  }
  if (set.pool) fn.vkDestroyDescriptorPool(device_->handle, set.pool, nullptr);
  set = TextureSet{};
}

bool Antialiasing::make_set(TextureSet& set) {
  const uint32_t w = set.width, h = set.height;
  constexpr VkImageUsageFlags kTarget = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  // The input: the image's format, sampled (EnsureTextures' "antialiasing input"). It is a copy of the image, or what a
  // caller of `input` draws into it.
  bool ok = make_image(set.color, w, h, set.format, kTarget | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
  set.input = {set.color.image.handle, set.color.view, set.format, w, h};
  if (ok && setting_.mode == Mode::kSmaa) {
    ok = make_image(set.edges, w, h, VK_FORMAT_R8G8_UNORM, kTarget) &&
         make_image(set.weights, w, h, VK_FORMAT_R8G8B8A8_UNORM, kTarget);
  }
  if (ok && setting_.mode == Mode::kCmaa) {
    // Intel's sizes (vaCMAA2DX11.cpp), as EnsureTextures takes them.
    set.candidates_max = std::max(1u, w * h / 4);
    set.items_max = std::max(1u, w * h / 2);
    set.locations_max = (w * h + 3) / 6;
    constexpr VkImageUsageFlags kStorage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto list = [&](backend::Buffer& b, uint64_t count) {
      return allocator_->make_buffer(std::max<uint64_t>(count, 1) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                     backend::MemoryUse::kDevice, b);
    };
    ok = make_image(set.edges, (w + 1) / 2, h, VK_FORMAT_R8_UINT, kStorage) &&
         make_image(set.heads, (w + 1) / 2, (h + 1) / 2, VK_FORMAT_R32_UINT, kStorage) &&
         make_image(set.resolved, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, kStorage | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
         list(set.candidates, set.candidates_max) && list(set.items, uint64_t(set.items_max) * 3) &&
         list(set.locations, set.locations_max);
  }
  // The constants: rt_metrics (Apply), and CmaaConstants (ApplyCmaa). Both stay as they are for the set's life.
  ok = ok && allocator_->make_buffer(16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, backend::MemoryUse::kUpload, set.constants);
  if (ok) {
    const float metrics[4] = {1.0f / float(w), 1.0f / float(h), float(w), float(h)};
    std::memcpy(set.constants.data(), metrics, sizeof(metrics));
    allocator_->flush(set.constants.memory);
  }
  if (ok && setting_.mode == Mode::kCmaa) {
    ok = allocator_->make_buffer(32, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, backend::MemoryUse::kUpload,
                                 set.cmaa_constants);
    if (ok) {
      struct Constants {
        int32_t size[2];
        uint32_t candidates_max, items_max, locations_max;
        float threshold;
        uint32_t pad[2];
      } k{{int32_t(w), int32_t(h)}, set.candidates_max, set.items_max, set.locations_max, setting_.cmaa_threshold,
          {0, 0}};
      std::memcpy(set.cmaa_constants.data(), &k, sizeof(k));
      allocator_->flush(set.cmaa_constants.memory);
    }
  }
  ok = ok && write_sets(set);
  return ok;
}

bool Antialiasing::write_sets(TextureSet& set) {
  const auto& fn = device_->fn;
  const VkDescriptorPoolSize sizes[4] = {{kUbo, 8}, {kSampled, 12}, {kSsbo, 16}, {kStorageImage, 8}};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 8;
  pool.poolSizeCount = 4;
  pool.pPoolSizes = sizes;
  if (fn.vkCreateDescriptorPool(device_->handle, &pool, nullptr, &set.pool) != VK_SUCCESS) {
    set.pool = VK_NULL_HANDLE;
    return false;
  }
  auto allocate = [&](SetIndex index, uint32_t layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = set.pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layouts_[layout].set;
    return fn.vkAllocateDescriptorSets(device_->handle, &info, &set.sets[index]) == VK_SUCCESS;
  };
  // The writes: buffers and images kept alive in these vectors until vkUpdateDescriptorSets.
  std::vector<VkWriteDescriptorSet> writes;
  std::vector<VkDescriptorBufferInfo> buffers;
  std::vector<VkDescriptorImageInfo> images;
  buffers.reserve(64);
  images.reserve(64);
  auto buffer = [&](SetIndex index, uint32_t binding, VkDescriptorType type, const backend::Buffer& b) {
    buffers.push_back({b.handle, 0, VK_WHOLE_SIZE});
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set.sets[index];
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pBufferInfo = &buffers.back();
    writes.push_back(w);
  };
  auto image = [&](SetIndex index, uint32_t binding, VkDescriptorType type, VkImageView view, VkImageLayout layout) {
    images.push_back({VK_NULL_HANDLE, view, layout});
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set.sets[index];
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pImageInfo = &images.back();
    writes.push_back(w);
  };
  constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  constexpr VkImageLayout kGeneral = VK_IMAGE_LAYOUT_GENERAL;
  switch (setting_.mode) {
    case Mode::kSmaa:
      if (!allocate(kSmaaEdges, kLayoutLinear2) || !allocate(kSmaaWeights, kLayoutWeights) ||
          !allocate(kOutput, kLayoutLinear2)) {
        return false;
      }
      buffer(kSmaaEdges, 0, kUbo, set.constants);
      image(kSmaaEdges, 1, kSampled, set.color.view, kRead);
      image(kSmaaEdges, 2, kSampled, set.color.view, kRead);
      buffer(kSmaaWeights, 0, kUbo, set.constants);
      image(kSmaaWeights, 1, kSampled, set.edges.view, kRead);
      image(kSmaaWeights, 2, kSampled, area_.view, kRead);
      image(kSmaaWeights, 3, kSampled, search_.view, kRead);
      buffer(kOutput, 0, kUbo, set.constants);
      image(kOutput, 1, kSampled, set.color.view, kRead);
      image(kOutput, 2, kSampled, set.weights.view, kRead);
      break;
    case Mode::kFxaa:
      if (!allocate(kOutput, kLayoutLinear2)) return false;
      buffer(kOutput, 0, kUbo, set.constants);
      image(kOutput, 1, kSampled, set.color.view, kRead);
      image(kOutput, 2, kSampled, set.color.view, kRead);  // not read by FXAA; a valid view all the same
      break;
    case Mode::kCmaa:
      if (!allocate(kOutput, kLayoutPoint2) || !allocate(kCmaaEdges, kLayoutCmaaEdges) ||
          !allocate(kCmaaArgs, kLayoutCmaaArgs) || !allocate(kCmaaProcess, kLayoutCmaaProcess) ||
          !allocate(kCmaaApply, kLayoutCmaaApply)) {
        return false;
      }
      buffer(kOutput, 0, kUbo, set.constants);
      image(kOutput, 1, kSampled, set.color.view, kRead);
      image(kOutput, 2, kSampled, set.resolved.view, kGeneral);
      for (SetIndex i : {kCmaaEdges, kCmaaArgs, kCmaaProcess, kCmaaApply}) {
        buffer(i, 0, kUbo, set.cmaa_constants);
        buffer(i, 1, kSsbo, cmaa_control_);
      }
      image(kCmaaEdges, 2, kSampled, set.color.view, kRead);
      image(kCmaaEdges, 3, kStorageImage, set.edges.view, kGeneral);
      image(kCmaaEdges, 4, kStorageImage, set.heads.view, kGeneral);
      buffer(kCmaaEdges, 5, kSsbo, set.candidates);
      buffer(kCmaaArgs, 2, kSsbo, cmaa_indirect_);
      image(kCmaaProcess, 2, kSampled, set.color.view, kRead);
      image(kCmaaProcess, 3, kStorageImage, set.edges.view, kGeneral);
      image(kCmaaProcess, 4, kStorageImage, set.heads.view, kGeneral);
      buffer(kCmaaProcess, 5, kSsbo, set.candidates);
      buffer(kCmaaProcess, 6, kSsbo, set.items);
      buffer(kCmaaProcess, 7, kSsbo, set.locations);
      image(kCmaaApply, 2, kStorageImage, set.heads.view, kGeneral);
      buffer(kCmaaApply, 3, kSsbo, set.items);
      buffer(kCmaaApply, 4, kSsbo, set.locations);
      image(kCmaaApply, 5, kStorageImage, set.resolved.view, kGeneral);
      break;
    default:
      return false;
  }
  fn.vkUpdateDescriptorSets(device_->handle, uint32_t(writes.size()), writes.data(), 0, nullptr);
  return true;
}

Antialiasing::TextureSet* Antialiasing::ensure_set(uint32_t width, uint32_t height, VkFormat format) {
  TextureSet* set = nullptr;
  for (TextureSet& t : sets_) {
    if (t.made && t.width == width && t.height == height && t.format == format) set = &t;
  }
  if (!set) {
    // D141: the set used longest ago (or never) is made again for this size; the other one stays.
    set = &sets_[0];
    for (TextureSet& t : sets_) {
      if (t.used < set->used) set = &t;
    }
    if (set->made) {
      retired_.push_back(Retired{*set, 0, 0});
      *set = TextureSet{};
    }
    set->width = width;
    set->height = height;
    set->format = format;
    if (!make_set(*set)) {
      free_set(*set);
      return nullptr;
    }
    set->made = true;
    ++stats_.sets_made;
  }
  set->used = ++uses_;
  // A set not used in the last 1,200 applications (a loading screen's second image, long gone) is freed.
  for (TextureSet& t : sets_) {
    if (&t != set && t.made && uses_ - t.used > 1200) {
      retired_.push_back(Retired{t, 0, 0});
      t = TextureSet{};
    }
  }
  return set;
}

void Antialiasing::frame_end() {
  if (!device_) return;
  backend::Queue& queue = device_->graphics;
  for (size_t i = 0; i < retired_.size();) {
    Retired& r = retired_[i];
    ++r.frames;
    // Two frames on, every command buffer that could use it has been submitted (each frame's end submits): the mark
    // then is a point past its last use.
    if (r.frames == 2) r.point = queue.mark();
    if (r.frames > 2 && queue.passed(r.point)) {
      free_set(r.set);
      retired_.erase(retired_.begin() + ptrdiff_t(i));
      continue;
    }
    ++i;
  }
}

// ---- Recording ----

namespace {

void image_barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags src_stages, VkAccessFlags src_access,
                   VkPipelineStageFlags dst_stages, VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

constexpr VkPipelineStageFlags kShaders = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr VkAccessFlags kWrites =
    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;

}  // namespace

void Antialiasing::upload_lookups(VkCommandBuffer cmd) {
  if (lookups_uploaded_ || setting_.mode != Mode::kSmaa) return;
  lookups_uploaded_ = true;
  for (auto [image, buffer] : {std::make_pair(&area_, &area_upload_), std::make_pair(&search_, &search_upload_)}) {
    image_barrier(*device_, cmd, image->image.handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = image->image.extent;
    device_->fn.vkCmdCopyBufferToImage(cmd, buffer->handle, image->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       1, &region);
    image_barrier(*device_, cmd, image->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    image->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  }
}

void Antialiasing::draw(VkCommandBuffer cmd, Pass& pass, VkPipeline pipeline, VkDescriptorSet set, VkImageView target,
                        uint32_t width, uint32_t height, bool clear) {
  // Antialiasing::Draw: the target (cleared to zero when asked), a viewport of its size, three vertices. DiligentCore
  // flips the viewport in y (D19); the vertex shaders flip their coordinate back, so the same is done here.
  const auto& fn = device_->fn;
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = target;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {width, height}};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  fn.vkCmdBeginRendering(cmd, &rendering);
  VkViewport viewport{};
  viewport.x = 0.0f;
  viewport.y = float(height);
  viewport.width = float(width);
  viewport.height = -float(height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  const VkRect2D scissor{{0, 0}, {width, height}};
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layouts_[pass.layout_index].pipeline, 0, 1, &set, 0,
                             nullptr);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRendering(cmd);
}

void Antialiasing::apply_cmaa(VkCommandBuffer cmd, TextureSet& set) {
  // ApplyCmaa: the changed pixels cleared, then edges, arguments, candidates (indirect), arguments, apply (indirect).
  // What a pass wrote is made visible to the next (a barrier on every write).
  const auto& fn = device_->fn;
  if (!cmaa_zeroed_) {
    cmaa_zeroed_ = true;
    fn.vkCmdFillBuffer(cmd, cmaa_control_.handle, 0, VK_WHOLE_SIZE, 0);
    fn.vkCmdFillBuffer(cmd, cmaa_indirect_.handle, 0, VK_WHOLE_SIZE, 0);
  }
  // The working images stay in the general layout; the first time they come from nothing.
  for (ImageSet* i : {&set.edges, &set.heads, &set.resolved}) {
    image_barrier(*device_, cmd, i->image.handle, i->layout, VK_IMAGE_LAYOUT_GENERAL,
                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    i->layout = VK_IMAGE_LAYOUT_GENERAL;
  }
  const VkClearColorValue zero{{0.0f, 0.0f, 0.0f, 0.0f}};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, set.resolved.image.handle, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);

  auto written = [&]() {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &b, 0,
                            nullptr, 0, nullptr);
  };
  auto run = [&](Compute& c, SetIndex index) {
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipeline);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layouts_[c.layout_index].pipeline, 0, 1,
                               &set.sets[index], 0, nullptr);
  };
  written();
  run(cmaa_edges_, kCmaaEdges);
  fn.vkCmdDispatch(cmd, (set.width + 27) / 28, (set.height + 27) / 28, 1);
  written();
  run(cmaa_args_, kCmaaArgs);
  fn.vkCmdDispatch(cmd, 2, 1, 1);
  written();
  run(cmaa_process_, kCmaaProcess);
  fn.vkCmdDispatchIndirect(cmd, cmaa_indirect_.handle, 0);
  written();
  run(cmaa_args_, kCmaaArgs);
  fn.vkCmdDispatch(cmd, 1, 2, 1);
  written();
  run(cmaa_apply_, kCmaaApply);
  fn.vkCmdDispatchIndirect(cmd, cmaa_indirect_.handle, 0);
  // The changed pixels are read by the output pass next; the counters by the next application's passes.
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                              VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                          0, 1, &b, 0, nullptr, 0, nullptr);
}

bool Antialiasing::make_passes(VkFormat format) {
  return graphics(output_, format) &&
         (setting_.mode != Mode::kSmaa || (graphics(smaa_edges_, VK_FORMAT_R8G8_UNORM) &&
                                           graphics(smaa_weights_, VK_FORMAT_R8G8B8A8_UNORM)));
}

void Antialiasing::rehearse(backend::Device& device, backend::Allocator& allocator, const Setting& setting,
                            VkFormat format) {
  Antialiasing trial;
  if (setting.mode != Mode::kOff && trial.create(device, allocator, setting, nullptr)) trial.make_passes(format);
}

Antialiasing::TextureSet* Antialiasing::prepare(uint32_t width, uint32_t height, VkFormat format) {
  waiting_ = nullptr;
  if (!device_ || setting_.mode == Mode::kOff || !width || !height || !make_passes(format)) return nullptr;
  return ensure_set(width, height, format);
}

bool Antialiasing::apply(VkCommandBuffer cmd, Image& image) {
  TextureSet* const set = cmd != VK_NULL_HANDLE && image.image && image.view
                              ? prepare(image.width, image.height, image.format)
                              : nullptr;
  if (!set) {
    ++stats_.skipped;
    return false;
  }
  // The input: a copy of the image, since the last pass writes over it (Apply's CopyTexture).
  Image& input = set->input;
  image_barrier(*device_, cmd, image.image, image.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.stages,
                image.access & kWrites, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  image_barrier(*device_, cmd, input.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                input.stages, input.access & kWrites, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {image.width, image.height, 1};
  device_->fn.vkCmdCopyImage(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, input.image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  image.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  input.layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  image.stages = input.stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
  image.access = VK_ACCESS_TRANSFER_READ_BIT;
  input.access = VK_ACCESS_TRANSFER_WRITE_BIT;
  passes(cmd, *set, image);
  return true;
}

Image* Antialiasing::input(uint32_t width, uint32_t height, VkFormat format) {
  waiting_ = prepare(width, height, format);
  return waiting_ ? &waiting_->input : nullptr;
}

bool Antialiasing::apply_input(VkCommandBuffer cmd, Image& image) {
  TextureSet* const set = std::exchange(waiting_, nullptr);
  if (!set || cmd == VK_NULL_HANDLE || !image.image || !image.view || image.width != set->width ||
      image.height != set->height || image.format != set->format) {
    ++stats_.skipped;
    return false;
  }
  passes(cmd, *set, image);
  ++stats_.without_copy;
  return true;
}

void Antialiasing::passes(VkCommandBuffer cmd, TextureSet& set, Image& image) {
  upload_lookups(cmd);
  Image& input = set.input;
  image_barrier(*device_, cmd, input.image, input.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, input.stages,
                input.access & kWrites, kShaders, VK_ACCESS_SHADER_READ_BIT);
  input.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  input.stages = kShaders;
  input.access = VK_ACCESS_SHADER_READ_BIT;

  auto to_target = [&](ImageSet& i) {
    image_barrier(*device_, cmd, i.image.handle, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  };
  auto to_read = [&](ImageSet& i) {
    image_barrier(*device_, cmd, i.image.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT);
    i.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  };
  if (setting_.mode == Mode::kSmaa) {
    // Edges into a cleared RG8 target, weights into a cleared RGBA8 one, then the blending into the image.
    to_target(set.edges);
    draw(cmd, smaa_edges_, graphics(smaa_edges_, VK_FORMAT_R8G8_UNORM), set.sets[kSmaaEdges], set.edges.view, set.width,
         set.height, true);
    to_read(set.edges);
    to_target(set.weights);
    draw(cmd, smaa_weights_, graphics(smaa_weights_, VK_FORMAT_R8G8B8A8_UNORM), set.sets[kSmaaWeights],
         set.weights.view, set.width, set.height, true);
    to_read(set.weights);
  } else if (setting_.mode == Mode::kCmaa) {
    apply_cmaa(cmd, set);
  }
  // The last pass writes the image (not cleared), which is then left as a colour attachment written.
  image_barrier(*device_, cmd, image.image, image.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, image.stages,
                image.access & kWrites, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(cmd, output_, graphics(output_, image.format), set.sets[kOutput], image.view, image.width, image.height, false);
  image.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  image.stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  image.access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  ++stats_.applied;
}

}  // namespace bf::render::features::aa
