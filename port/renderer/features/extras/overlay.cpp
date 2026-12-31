// The overlay of Reborn's electric weapon skin on our layer (task T-0214). overlay.h says what is done and
// where the rules come from; each step below names the place of NativeXRenderer's weapon_skin.cpp it follows.
#include "overlay.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace bf::render::features::extras {

namespace {

// The SPIR-V of shaders.py: NativeXRenderer's shader text (notice in the file).
#include "overlay_spirv.inc"

constexpr VkFormat kHalf4 = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkShaderStageFlags kVF = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkPipelineStageFlags kShaders = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

void fail(std::string* error, const std::string& what) {
  if (error && error->empty()) *error = what;
}

void barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, uint32_t first, uint32_t count,
             VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags src_access,
             VkPipelineStageFlags dst, VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void buffer_barrier(const backend::Device& device, VkCommandBuffer cmd, VkBuffer buffer, VkPipelineStageFlags src,
                    VkAccessFlags src_access, VkPipelineStageFlags dst, VkAccessFlags dst_access) {
  VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.buffer = buffer;
  b.size = VK_WHOLE_SIZE;
  device.fn.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 1, &b, 0, nullptr);
}

// One binding of a pass's set: its number, its type, the stages that read it and, for a texture, its sampler.
struct Slot {
  uint32_t binding;
  VkDescriptorType type;
  VkShaderStageFlags stages;
  VkSampler* sampler;
};

}  // namespace

// ---- Host rules ----

float overlay_aim(float ads) {
  // AimNow.
  const float aim = std::clamp((ads - 0.05f) / 0.45f, 0.0f, 1.0f);
  return aim * aim * (3.0f - 2.0f * aim);
}

float overlay_step(double last, double now) {
  return last < 0.0 ? 1.0f / 60.0f : float(std::clamp(now - last, 0.001, 0.05));
}

bool overlay_constants(float (&k)[kOverlayConstants], const OverlayInputs& in, const SkinStorm& storm, double clock,
                       double micros, float dt, uint32_t frame, const OverlaySettings& s) {
  // WeaponSkinBloom's constants, in its order (a later line may overwrite an earlier one, as there).
  for (float& v : k) v = 0.0f;
  const uint32_t qw = (in.width + 3) / 4, qh = (in.height + 3) / 4;
  k[0] = float(in.width), k[1] = float(in.height), k[2] = float(in.depth_width), k[3] = float(in.depth_height);
  k[4] = float(qw), k[5] = float(qh), k[6] = s.strength * 1.0f /* AimDim */, k[7] = s.show;
  k[8] = float(std::fmod(clock, 3600.0)), k[9] = 1.0f;
  k[10] = 1.0f - std::exp(-dt * 14.0f), k[11] = std::clamp(in.dark, 0.0f, 1.0f) * (in.after_night ? -1.0f : 1.0f);
  float age[8], seed[8];
  skin_strikes(clock, s.held, age, seed);
  for (int i = 0; i < 8; ++i) k[20 + i] = age[i], k[28 + i] = seed[i];
  k[26] = storm.charge_age(clock);  // (the bolts' seventh age: a new magazine's charge)
  float flash = k[26] >= 0.0f ? std::exp(-k[26] * 3.0f) : 0.0f;
  for (uint32_t i = 0; i < kOverlayBolts; ++i) {
    const float a = k[20 + i];
    if (a >= 0.0f) flash = std::max(flash, a < 0.3f ? 1.0f : std::exp(-(a - 0.3f) * 9.0f));
  }
  k[12] = flash, k[13] = dt, k[14] = float((frame * 2654435761u) & 0xFFFFFFu) / 16777216.0f;
  k[15] = s.glow * (in.after_night ? 0.8f : 1.0f - 0.8f * k[11]);
  k[16] = in.px, k[17] = in.py, k[18] = float(kOverlaySmoke), k[19] = float(kOverlayParticles);
  k[36] = float(storm.magazine()), k[37] = s.mag_along, k[38] = s.mag_length;
  k[34] = s.smoke_from, k[35] = s.smoke_to;
  for (int i = 0; i < 4; ++i) k[56 + i] = k[36 + i];  // (mg follows the gun's five vectors)
  k[59] = s.bolts;
  for (int i = 36; i < 56; ++i) k[i] = 0.0f;
  float points[20] = {};
  const bool known = storm.gun_points(micros, points);
  // (GunPoints writes the points before it turns down a muzzle behind the eye; they stay, as in NativeXRenderer.)
  for (int i = 0; i < 20; ++i) k[36 + i] = points[i];
  if (known) k[34] = -1.0f, k[35] = 1.0f;  // the stretch is the barrel's line itself, end to end
  k[47] = overlay_aim(in.ads);
  return known;
}

// ---- Creation ----

bool SkinOverlay::create(backend::Device& device, backend::Allocator& allocator, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  const auto& fn = device.fn;
  if (!device.features.dynamic_rendering) {
    fail(error, "the device has no dynamic rendering");
    destroy();
    return false;
  }
  // BloomPipeline's samplers: point or linear in every filter, clamped, every level.
  auto sampler = [&](VkFilter filter, VkSamplerMipmapMode mip, VkSampler& out) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = filter;
    info.mipmapMode = mip;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.maxLod = FLT_MAX;
    return fn.vkCreateSampler(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  auto module = [&](const uint32_t* words, size_t bytes, VkShaderModule& out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = words;
    return fn.vkCreateShaderModule(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  auto layout = [&](std::initializer_list<Slot> slots, VkDescriptorSetLayout& set, VkPipelineLayout& pipeline_layout) {
    VkDescriptorSetLayoutBinding b[8] = {};
    uint32_t n = 0;
    for (const Slot& s : slots) {
      b[n].binding = s.binding;
      b[n].descriptorType = s.type;
      b[n].descriptorCount = 1;
      b[n].stageFlags = s.stages;
      b[n].pImmutableSamplers = s.sampler;
      ++n;
    }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = n;
    li.pBindings = b;
    if (fn.vkCreateDescriptorSetLayout(device.handle, &li, nullptr, &set) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1;
    pi.pSetLayouts = &set;
    return fn.vkCreatePipelineLayout(device.handle, &pi, nullptr, &pipeline_layout) == VK_SUCCESS;
  };
  constexpr VkDescriptorType U = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, T = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                             B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  constexpr VkShaderStageFlags V = VK_SHADER_STAGE_VERTEX_BIT, F = VK_SHADER_STAGE_FRAGMENT_BIT,
                               C = VK_SHADER_STAGE_COMPUTE_BIT;
  bool ok = sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_) &&
            sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_);
  const struct {
    const uint32_t* words;
    size_t bytes;
    VkShaderModule* out;
  } modules[] = {
      {kSpv_overlay_vs, sizeof(kSpv_overlay_vs), &vs_},
      {kSpv_overlay_extract_ps, sizeof(kSpv_overlay_extract_ps), &extract_ps_},
      {kSpv_overlay_anchor_ps, sizeof(kSpv_overlay_anchor_ps), &anchor_ps_},
      {kSpv_overlay_area_vs, sizeof(kSpv_overlay_area_vs), &area_vs_},
      {kSpv_overlay_apply_ps, sizeof(kSpv_overlay_apply_ps), &apply_ps_},
      {kSpv_overlay_fx_cs, sizeof(kSpv_overlay_fx_cs), &fx_cs_},
      {kSpv_overlay_particle_vs, sizeof(kSpv_overlay_particle_vs), &particle_vs_},
      {kSpv_overlay_particle_ps, sizeof(kSpv_overlay_particle_ps), &particle_ps_},
      {kSpv_overlay_bolt_vs, sizeof(kSpv_overlay_bolt_vs), &bolt_vs_},
      {kSpv_overlay_bolt_ps, sizeof(kSpv_overlay_bolt_ps), &bolt_ps_},
  };
  for (const auto& m : modules) ok = ok && module(m.words, m.bytes, *m.out);
  // The bindings as the shaders' layout qualifiers number them, each texture with the sampler BloomPipeline or MakeFx
  // gives its name (bloomTex and the apply's fxTex linear, the rest point).
  ok = ok && layout({{0, U, kVF, nullptr}, {1, T, F, &point_}}, sets_[kExtract], layouts_[kExtract]) &&
       layout({{0, U, kVF, nullptr}, {1, T, F, &linear_}, {2, T, F, &point_}}, sets_[kAnchor], layouts_[kAnchor]) &&
       layout({{0, U, kVF, nullptr},
               {1, T, F, &linear_},
               {2, T, F, &point_},
               {3, T, V, &point_},
               {4, T, F, &point_},
               {5, T, F, &linear_}},
              sets_[kApply], layouts_[kApply]) &&
       layout({{0, U, kVF, nullptr}, {2, T, V, &point_}, {3, T, F, &point_}, {4, B, V, nullptr}}, sets_[kParticles],
              layouts_[kParticles]) &&
       layout({{0, U, kVF, nullptr}, {2, T, V, &point_}, {3, T, F, &point_}}, sets_[kBolts], layouts_[kBolts]) &&
       layout({{0, U, C, nullptr}, {2, T, C, &point_}, {4, B, C, nullptr}}, fx_set_, fx_layout_) &&
       allocator.make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                             backend::MemoryUse::kDevice, constants_);
  if (!ok) {
    fail(error, "the weapon skin overlay's samplers, shaders, layouts or constants");
    destroy();
    return false;
  }
  return true;
}

void SkinOverlay::destroy() {
  if (!device_) return;
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  for (Retired& r : retired_) {
    for (VkImageView v : r.views) {
      if (v) fn.vkDestroyImageView(d, v, nullptr);
    }
    if (r.image.handle) allocator_->destroy(r.image);
    if (r.pool) fn.vkDestroyDescriptorPool(d, r.pool, nullptr);
  }
  retired_.clear();
  for (Pipeline* p : pipelines_) {
    if (p->pipeline) fn.vkDestroyPipeline(d, p->pipeline, nullptr);
    delete p;
  }
  pipelines_.clear();
  if (fx_pipeline_) fn.vkDestroyPipeline(d, fx_pipeline_, nullptr);
  fx_pipeline_ = VK_NULL_HANDLE;
  fx_tried_ = fx_ready_ = false;
  for (int i = 0; i <= kKinds; ++i) {
    VkPipelineLayout& l = i < kKinds ? layouts_[i] : fx_layout_;
    VkDescriptorSetLayout& s = i < kKinds ? sets_[i] : fx_set_;
    if (l) fn.vkDestroyPipelineLayout(d, l, nullptr);
    if (s) fn.vkDestroyDescriptorSetLayout(d, s, nullptr);
    l = VK_NULL_HANDLE, s = VK_NULL_HANDLE;
  }
  for (VkShaderModule* m : {&vs_, &extract_ps_, &anchor_ps_, &area_vs_, &apply_ps_, &fx_cs_, &particle_vs_,
                            &particle_ps_, &bolt_vs_, &bolt_ps_}) {
    if (*m) fn.vkDestroyShaderModule(d, *m, nullptr);
    *m = VK_NULL_HANDLE;
  }
  for (VkSampler* s : {&point_, &linear_}) {
    if (*s) fn.vkDestroySampler(d, *s, nullptr);
    *s = VK_NULL_HANDLE;
  }
  if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  for (VkImageView* v : {&quarter_view_, &quarter_level0_, &anchor_view_, &over_view_}) {
    if (*v) fn.vkDestroyImageView(d, *v, nullptr);
    *v = VK_NULL_HANDLE;
  }
  for (backend::Image* i : {&quarter_, &anchor_, &over_}) {
    if (i->handle) allocator_->destroy(*i);
    *i = backend::Image{};
  }
  for (backend::Buffer* b : {&constants_, &particles_}) {
    if (b->handle) allocator_->destroy(*b);
    *b = backend::Buffer{};
  }
  particles_cleared_ = false;
  quarter_w_ = quarter_h_ = over_w_ = over_h_ = 0;
  last_ = -1.0;
  frame_ = 0;
  device_ = nullptr;
  allocator_ = nullptr;
}

void SkinOverlay::rehearse(backend::Device& device, backend::Allocator& allocator, VkFormat format) {
  SkinOverlay trial;
  if (!trial.create(device, allocator, nullptr)) return;
  for (const Kind kind : {kExtract, kAnchor}) trial.pipeline(kHalf4, kind);
  for (const Kind kind : {kApply, kParticles, kBolts}) trial.pipeline(format, kind);
  trial.make_fx();
}

const SkinOverlay::Pipeline* SkinOverlay::pipeline(VkFormat format, Kind kind) {
  // BloomPipeline: one target, no depth, no culling, a triangle list; the blend of each pass.
  for (const Pipeline* p : pipelines_) {
    if (p->format == format && p->kind == kind) return p->pipeline ? p : nullptr;
  }
  Pipeline* p = new Pipeline{format, kind, VK_NULL_HANDLE};
  pipelines_.push_back(p);
  VkShaderModule vs = vs_, ps = extract_ps_;
  if (kind == kAnchor) ps = anchor_ps_;
  if (kind == kApply) vs = area_vs_, ps = apply_ps_;
  if (kind == kParticles) vs = particle_vs_, ps = particle_ps_;
  if (kind == kBolts) vs = bolt_vs_, ps = bolt_ps_;
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = ps;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = 0xF;
  if (kind != kExtract) {
    // kEase (the anchor): toward the shader's colour by its alpha. kOver (the rest): the shader's colour added, the
    // picture kept by one less its alpha. In each the target's alpha kept: alpha zero plus one, only red, green and
    // blue written.
    const bool ease = kind == kAnchor;
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = ease ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
  }
  VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blending.attachmentCount = 1;
  blending.pAttachments = &blend;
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
  info.pVertexInputState = &vertex;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &ds;
  info.pColorBlendState = &blending;
  info.pDynamicState = &dynamic;
  info.layout = layouts_[kind];
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &p->pipeline) !=
      VK_SUCCESS) {
    p->pipeline = VK_NULL_HANDLE;
    backend::log(2, "weapon skin overlay: no pipeline %d for format %d", int(kind), int(format));
    return nullptr;
  }
  device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(p->pipeline), "weapon skin overlay");
  return p;
}

bool SkinOverlay::make_fx() {
  // MakeFx: the particles' buffer (zeros) and the pass that moves them, tried once.
  if (fx_tried_) return fx_ready_;
  fx_tried_ = true;
  const auto& fn = device_->fn;
  if (!allocator_->make_buffer(VkDeviceSize(kOverlayParticles) * kOverlayParticleBytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               backend::MemoryUse::kDevice, particles_)) {
    backend::log(2, "weapon skin overlay: no particles buffer; no smoke");
    return false;
  }
  VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  ci.stage.module = fx_cs_;
  ci.stage.pName = "main";
  ci.layout = fx_layout_;
  if (fn.vkCreateComputePipelines(device_->handle, VK_NULL_HANDLE, 1, &ci, nullptr, &fx_pipeline_) != VK_SUCCESS) {
    fx_pipeline_ = VK_NULL_HANDLE;
    backend::log(2, "weapon skin overlay: no particles pass; no smoke");
    return false;
  }
  device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(fx_pipeline_), "weapon skin particles");
  fx_ready_ = true;
  return true;
}

VkDescriptorSet SkinOverlay::descriptor_set(VkDescriptorSetLayout layout) {
  const auto& fn = device_->fn;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!pool_) {
      const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 24},
                                             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64},
                                             {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8}};
      VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      info.maxSets = 24;
      info.poolSizeCount = 3;
      info.pPoolSizes = sizes;
      if (fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &pool_) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (fn.vkAllocateDescriptorSets(device_->handle, &ai, &set) == VK_SUCCESS) return set;
    Retired r;
    r.pool = pool_;
    retired_.push_back(r);
    pool_ = VK_NULL_HANDLE;
  }
  return VK_NULL_HANDLE;
}

void SkinOverlay::retire(backend::Image& image, VkImageView& a, VkImageView& b) {
  if (!image.handle && !a && !b) return;
  Retired r;
  r.image = image;
  r.views[0] = a, r.views[1] = b;
  retired_.push_back(r);
  image = backend::Image{};
  a = b = VK_NULL_HANDLE;
}

VkImageView SkinOverlay::over_target(uint32_t width, uint32_t height) {
  // WeaponSkinOverTarget.
  if (!device_ || !width || !height) return VK_NULL_HANDLE;
  if (over_.handle && over_w_ == width && over_h_ == height) return over_view_;
  retire(over_, over_view_, unused_view_);
  over_w_ = over_h_ = 0;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = kHalf4;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, over_)) return VK_NULL_HANDLE;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = over_.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = kHalf4;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &over_view_) != VK_SUCCESS) {
    over_view_ = VK_NULL_HANDLE;
    allocator_->destroy(over_);
    over_ = backend::Image{};
    return VK_NULL_HANDLE;
  }
  over_w_ = width, over_h_ = height;
  return over_view_;
}

bool SkinOverlay::make_quarter(uint32_t qw, uint32_t qh) {
  // The quarter: the view a quarter its size (rounded up), 4 levels, RGBA16F.
  if (quarter_.handle && quarter_w_ == qw && quarter_h_ == qh) return true;
  retire(quarter_, quarter_view_, quarter_level0_);
  quarter_w_ = quarter_h_ = 0;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = kHalf4;
  info.extent = {qw, qh, 1};
  info.mipLevels = 4;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, quarter_)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = quarter_.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = kHalf4;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  bool ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &quarter_view_) == VK_SUCCESS;
  vi.subresourceRange.levelCount = 1;
  ok = ok && device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &quarter_level0_) == VK_SUCCESS;
  if (!ok) {
    retire(quarter_, quarter_view_, quarter_level0_);
    return false;
  }
  quarter_w_ = qw, quarter_h_ = qh;
  return true;
}

bool SkinOverlay::make_anchor(VkCommandBuffer cmd) {
  // The anchor: 8 x 1, RGBA16F, cleared once to (0.5, 0.5, 0, 0) (the gun's middle in the middle, nothing seen).
  if (anchor_.handle) return true;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = kHalf4;
  info.extent = {8, 1, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, anchor_)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = anchor_.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = kHalf4;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &anchor_view_) != VK_SUCCESS) {
    anchor_view_ = VK_NULL_HANDLE;
    allocator_->destroy(anchor_);
    anchor_ = backend::Image{};
    return false;
  }
  barrier(*device_, cmd, anchor_.handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue none{{0.5f, 0.5f, 0.0f, 0.0f}};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device_->fn.vkCmdClearColorImage(cmd, anchor_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &range);
  barrier(*device_, cmd, anchor_.handle, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          kShaders, VK_ACCESS_SHADER_READ_BIT);
  return true;
}

// ---- The passes ----

bool SkinOverlay::draw(VkCommandBuffer cmd, VkImageView color, VkFormat format, VkImageView depth, VkImageView over,
                       const OverlayInputs& in, const SkinStorm& storm, double clock, double micros) {
  // WeaponSkinBloom: its early outs, the step, the constants, then the passes.
  if (!device_ || !color || !depth || !over || in.width < 64 || in.height < 64) return false;
  // (The particles only while the gun itself is drawn: its frame told within the last tenth of a second.)
  const bool fx = settings_.fx > 0.0f && in.px > 0.01f && in.py > 0.01f && storm.drawn_lately(micros);
  float k[kOverlayConstants];
  const float dt = overlay_step(last_, clock);
  overlay_constants(k, in, storm, clock, micros, dt, frame_ + 1, settings_);
  if (!draw_with(cmd, color, format, depth, over, k, fx)) return false;
  last_ = clock;
  ++frame_;
  std::memcpy(k_, k, sizeof(k_));
  return true;
}

bool SkinOverlay::draw_with(VkCommandBuffer cmd, VkImageView color, VkFormat format, VkImageView depth,
                            VkImageView over, const float (&k)[kOverlayConstants], bool fx) {
  if (!device_ || !color || !depth || !over) return false;
  const uint32_t width = uint32_t(k[0]), height = uint32_t(k[1]);
  if (width < 64 || height < 64) return false;
  const uint32_t qw = (width + 3) / 4, qh = (height + 3) / 4;
  const Pipeline* extract = pipeline(kHalf4, kExtract);
  const Pipeline* anchor = pipeline(kHalf4, kAnchor);
  const Pipeline* apply = pipeline(format, kApply);
  if (!extract || !anchor || !apply || !make_quarter(qw, qh)) {
    ++stats_.failed;
    return false;
  }
  const Pipeline* particles = nullptr;
  const Pipeline* bolts = nullptr;
  if (fx && make_fx()) {
    particles = pipeline(format, kParticles);
    bolts = pipeline(format, kBolts);
  }
  fx = fx && fx_ready_ && particles && bolts;
  VkDescriptorSet extract_set = descriptor_set(sets_[kExtract]), anchor_set = descriptor_set(sets_[kAnchor]),
                  apply_set = descriptor_set(sets_[kApply]);
  VkDescriptorSet fx_set = VK_NULL_HANDLE, particles_set = VK_NULL_HANDLE, bolts_set = VK_NULL_HANDLE;
  if (fx) {
    fx_set = descriptor_set(fx_set_), particles_set = descriptor_set(sets_[kParticles]);
    bolts_set = descriptor_set(sets_[kBolts]);
  }
  if (!extract_set || !anchor_set || !apply_set || (fx && (!fx_set || !particles_set || !bolts_set)) ||
      !make_anchor(cmd)) {
    ++stats_.failed;
    return false;
  }
  const auto& fn = device_->fn;

  // The descriptors.
  const VkDescriptorBufferInfo constants{constants_.handle, 0, kOverlayConstants * 4};
  const VkDescriptorBufferInfo stored{particles_.handle, 0, VK_WHOLE_SIZE};
  auto image = [](VkImageView v) {
    return VkDescriptorImageInfo{VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  };
  const VkDescriptorImageInfo over_i = image(over), quarter_i = image(quarter_view_), depth_i = image(depth),
                              anchor_i = image(anchor_view_);
  std::vector<VkWriteDescriptorSet> writes;
  auto write = [&](VkDescriptorSet set, uint32_t binding, const VkDescriptorImageInfo* i) {
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = i;
    writes.push_back(w);
  };
  auto write_buffer = [&](VkDescriptorSet set, uint32_t binding, const VkDescriptorBufferInfo* b, bool storage) {
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = storage ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo = b;
    writes.push_back(w);
  };
  write_buffer(extract_set, 0, &constants, false), write(extract_set, 1, &over_i);
  write_buffer(anchor_set, 0, &constants, false), write(anchor_set, 1, &quarter_i), write(anchor_set, 2, &depth_i);
  write_buffer(apply_set, 0, &constants, false), write(apply_set, 1, &quarter_i), write(apply_set, 2, &anchor_i);
  write(apply_set, 3, &anchor_i), write(apply_set, 4, &depth_i), write(apply_set, 5, &over_i);
  if (fx) {
    write_buffer(fx_set, 0, &constants, false), write(fx_set, 2, &anchor_i), write_buffer(fx_set, 4, &stored, true);
    write_buffer(particles_set, 0, &constants, false), write(particles_set, 2, &anchor_i);
    write(particles_set, 3, &depth_i), write_buffer(particles_set, 4, &stored, true);
    write_buffer(bolts_set, 0, &constants, false), write(bolts_set, 2, &anchor_i), write(bolts_set, 3, &depth_i);
  }
  fn.vkUpdateDescriptorSets(device_->handle, uint32_t(writes.size()), writes.data(), 0, nullptr);

  // The constants, written in the command buffer after every earlier read of them (NativeXRenderer maps a dynamic
  // buffer: the same values for the frame's passes).
  {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(cmd, kShaders, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    fn.vkCmdUpdateBuffer(cmd, constants_.handle, 0, sizeof(k), k);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, kShaders, 0, 1, &mb, 0, nullptr, 0, nullptr);
  }
  if (fx && !particles_cleared_) {
    // (Made with zeros: no particle alive.)
    fn.vkCmdFillBuffer(cmd, particles_.handle, 0, VK_WHOLE_SIZE, 0);
    buffer_barrier(*device_, cmd, particles_.handle, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    particles_cleared_ = true;
  }

  // Each pass into its target as DiligentCore draws it: the viewport flipped (D19), the target loaded (unless a pass
  // draws over all of it) and stored.
  auto begin = [&](VkImageView target, uint32_t w, uint32_t h, VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD) {
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = target;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = load;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {w, h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    fn.vkCmdBeginRendering(cmd, &ri);
    const VkViewport vp{0.0f, float(h), float(w), -float(h), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {w, h}};
    fn.vkCmdSetViewport(cmd, 0, 1, &vp);
    fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  };
  auto pass = [&](const Pipeline* p, Kind kind, VkDescriptorSet set, uint32_t vertices, uint32_t instances) {
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layouts_[kind], 0, 1, &set, 0, nullptr);
    fn.vkCmdDraw(cmd, vertices, instances, 0, 0);
  };

  // The mesh pass's picture a quarter the view's size (kBloomExtractPS), with its mips (GenerateMips: linear blits).
  barrier(*device_, cmd, quarter_.handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          kShaders, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  begin(quarter_level0_, qw, qh, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
  pass(extract, kExtract, extract_set, 3, 1);
  fn.vkCmdEndRendering(cmd);
  barrier(*device_, cmd, quarter_.handle, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  for (uint32_t m = 1; m < 4; ++m) {
    barrier(*device_, cmd, quarter_.handle, m, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            kShaders, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
    blit.srcOffsets[1] = {int32_t(std::max(1u, qw >> (m - 1))), int32_t(std::max(1u, qh >> (m - 1))), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
    blit.dstOffsets[1] = {int32_t(std::max(1u, qw >> m)), int32_t(std::max(1u, qh >> m)), 1};
    fn.vkCmdBlitImage(cmd, quarter_.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, quarter_.handle,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    barrier(*device_, cmd, quarter_.handle, m, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  }
  barrier(*device_, cmd, quarter_.handle, 0, 4, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          kShaders, VK_ACCESS_SHADER_READ_BIT);

  // Where the gun is (kAnchorPS), eased into the anchor's 8 texels.
  barrier(*device_, cmd, anchor_.handle, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kShaders, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  begin(anchor_view_, 8, 1);
  pass(anchor, kAnchor, anchor_set, 3, 1);
  fn.vkCmdEndRendering(cmd);
  barrier(*device_, cmd, anchor_.handle, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, kShaders, VK_ACCESS_SHADER_READ_BIT);

  if (fx) {
    // The particles' step (kFxCS, 64 to a group), after the last frame's draw of them.
    buffer_barrier(*device_, cmd, particles_.handle, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fx_pipeline_);
    fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fx_layout_, 0, 1, &fx_set, 0, nullptr);
    fn.vkCmdDispatch(cmd, (kOverlayParticles + 63) / 64, 1, 1);
    buffer_barrier(*device_, cmd, particles_.handle, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  }
  // Over the picture, in NativeXRenderer's order: the particles (6 vertices each), the bolts (16 pieces of 6 each),
  // then the storm's light and its bloom over the gun's part of the picture (kAreaVS).
  begin(color, width, height);
  if (fx) {
    pass(particles, kParticles, particles_set, 6, kOverlayParticles);
    pass(bolts, kBolts, bolts_set, 6 * kOverlayBoltPieces, kOverlayBolts);
  }
  pass(apply, kApply, apply_set, 3, 1);
  fn.vkCmdEndRendering(cmd);
  ++stats_.draws;
  if (fx) ++stats_.fx_draws;
  return true;
}

void SkinOverlay::end_frame() {
  if (!device_) return;
  if (pool_) {
    Retired r;
    r.pool = pool_;
    retired_.push_back(r);
    pool_ = VK_NULL_HANDLE;
  }
  // Two frame ends on, every command buffer that could use it has been submitted: the mark then is a point past it.
  backend::Queue& queue = device_->graphics;
  const auto& fn = device_->fn;
  for (size_t i = 0; i < retired_.size();) {
    Retired& r = retired_[i];
    ++r.frames;
    if (r.frames == 2) r.point = queue.mark();
    if (r.frames > 2 && queue.passed(r.point)) {
      for (VkImageView v : r.views) {
        if (v) fn.vkDestroyImageView(device_->handle, v, nullptr);
      }
      if (r.image.handle) allocator_->destroy(r.image);
      if (r.pool) fn.vkDestroyDescriptorPool(device_->handle, r.pool, nullptr);
      retired_.erase(retired_.begin() + ptrdiff_t(i));
      continue;
    }
    ++i;
  }
}

}  // namespace bf::render::features::extras
