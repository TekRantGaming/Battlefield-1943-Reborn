// The picture in picture sniper scope on our layer (task T-0214). scope.h says what is done and where the rules come
// from; each step below names the place of NativeXRenderer's scope.h, renderer.cpp or draw.cpp it follows.
#include "scope.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace bf::render::features::extras {

namespace {

// The SPIR-V of shaders.py: NativeXRenderer's shader text (notice in the file).
#include "scope_spirv.inc"

constexpr VkDeviceSize kScopeSlot = 0, kRememberSlot = 256;

// scope.h Constants.
struct Constants {
  float lens[4];  // radius (share of the height), aspect, rim width, 1 with a remembered view
  float now_right[4], now_up[4], now_back[4];
  float then_right[4], then_up[4], then_back[4];
  float fov[4];  // tan(half vertical fov) now (unzoomed) and remembered, the softening's mip, the darkening
};

void fail(std::string* error, const std::string& what) {
  if (error && error->empty()) *error = what;
}

void barrier(const backend::Device& device, VkCommandBuffer cmd, Image& image, VkImageLayout to,
             VkPipelineStageFlags stages, VkAccessFlags access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = image.access;
  b.dstAccessMask = access;
  b.oldLayout = image.layout;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image.image;
  b.subresourceRange = {image.aspects, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, image.stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  image.layout = to, image.stages = stages, image.access = access;
}

void mip_barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, uint32_t first, uint32_t count,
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

}  // namespace

// ---- Host rules ----

void lens_square(uint32_t width, uint32_t height, int& left, int& top, int& right, int& bottom) {
  // Scope::LensSquare.
  const float r = Scope::kLensRadius * float(height), cx = float(width) * 0.5f, cy = float(height) * 0.5f;
  left = int(std::floor(cx - r)), right = int(std::ceil(cx + r));
  top = int(std::floor(cy - r)), bottom = int(std::ceil(cy + r));
}

bool is_reticle_piece(uint64_t vertex_hash, uint64_t pixel_hash, bool output_sized, bool placed, const double (&e)[4]) {
  // DrawPath (draw.cpp, D168): a quarter of the screen or more one way, in clip space (2 is the screen's width).
  return output_sized && vertex_hash == kReticleVertex && pixel_hash == kReticlePixel && placed &&
         std::max(e[1] - e[0], e[3] - e[2]) >= 0.5;
}

void reticle_clip(Rect& r, const Rect& clip) {
  if (clip.right <= clip.left) return;
  r.left = std::max(r.left, clip.left), r.top = std::max(r.top, clip.top);
  r.right = std::max(r.left, std::min(r.right, clip.right));
  r.bottom = std::max(r.top, std::min(r.bottom, clip.bottom));
}

bool inline_extent(const uint8_t* vertices, uint32_t size, uint32_t count, float out[4]) {
  // InlineExtent (draw.cpp).
  if (!count || !vertices || size < count * 8) return false;
  const uint32_t stride = size / count;
  out[0] = out[2] = 1e30f, out[1] = out[3] = -1e30f;
  for (uint32_t v = 0; v < count; ++v) {
    float xy[2];
    for (int i = 0; i < 2; ++i) {
      const uint8_t* p = vertices + size_t(v) * stride + i * 4;
      const uint32_t word = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
      std::memcpy(&xy[i], &word, 4);
    }
    out[0] = std::min(out[0], xy[0]), out[1] = std::max(out[1], xy[0]);
    out[2] = std::min(out[2], xy[1]), out[3] = std::max(out[3], xy[1]);
  }
  return out[0] <= out[1];
}

bool hud_clip_extent(const HudDraw& d, double out[4]) {
  // DrawPath::HudClipExtent. Its registers are the ones DrawInternal kept, in order of their number (the float bitmap's
  // runs), each with its value; Battlefield 1943's profile names no texture size constant (D93), so none is replaced.
  float e[4];
  if (!inline_extent(d.vertices, d.size, d.count, e)) return false;
  if (!d.kept || !d.registers) return false;
  uint32_t used[256];
  size_t n = 0;
  for (uint32_t r = 0; r < 256; ++r) {
    if (d.float_bitmap[r >> 6] & (uint64_t(1) << (r & 63))) used[n++] = r;
  }
  const float cx[4] = {e[0], e[1], e[0], e[1]}, cy[4] = {e[2], e[2], e[3], e[3]};
  auto reg = [&](size_t i) { return d.registers + size_t(used[i]) * 4; };
  auto place = [&](auto&& fx, auto&& fy) {
    double l = 1e30, h = -1e30, yl = 1e30, yh = -1e30;
    for (int k = 0; k < 4; ++k) {
      const double x = fx(cx[k], cy[k]), y = fy(cx[k], cy[k]);
      if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 6.0 || std::fabs(y) > 6.0) return false;
      l = std::min(l, x), h = std::max(h, x), yl = std::min(yl, y), yh = std::max(yh, y);
    }
    if (h - l < 1e-4 || yh - yl < 1e-4) return false;
    out[0] = l, out[1] = h, out[2] = yl, out[3] = yh;
    return true;
  };
  // Each two consecutive registers as rows, then each four as a column major matrix. The sums are NativeXRenderer's:
  // a double times a float, plus a float times a float (in float), plus a float.
  for (size_t i = 0; i + 1 < n; ++i) {
    if (used[i + 1] != used[i] + 1) continue;
    const float *a = reg(i), *b = reg(i + 1);
    if (place([&](float x, float y) { return double(a[0]) * x + a[1] * y + a[3]; },
              [&](float x, float y) { return double(b[0]) * x + b[1] * y + b[3]; }))
      return true;
  }
  for (size_t i = 0; i + 3 < n; ++i) {
    if (used[i + 3] != used[i] + 3) continue;
    const float *a = reg(i), *b = reg(i + 1), *c = reg(i + 3);
    if (place([&](float x, float y) { return double(a[0]) * x + b[0] * y + c[0]; },
              [&](float x, float y) { return double(a[1]) * x + b[1] * y + c[1]; }))
      return true;
  }
  return false;
}

bool keeps_vertex_constants(const KeepState& s) {
  // DrawInternal's `keep` for the vertex stage.
  return s.object_motion || s.camera_vote || s.tick_interpolation || s.model_lamps || (s.hud_classify && s.aspect_box) ||
         s.planar;
}

// ---- Creation ----

bool Scope::create(backend::Device& device, backend::Allocator& allocator, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  const auto& fn = device.fn;
  if (!device.features.dynamic_rendering) {
    fail(error, "the device has no dynamic rendering");
    destroy();
    return false;
  }
  // PassFor's samplers: point and linear in every filter, clamped (DiligentCore's SamplerDesc: every level).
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
  // Binding 0 the constants, 1 and 2 the two textures (the scope's: zoomTex point, aroundTex linear; the remembered
  // view's: colorTex and depthTex point).
  auto layout = [&](VkSampler second, VkDescriptorSetLayout& set, VkPipelineLayout& pipeline_layout) {
    VkDescriptorSetLayoutBinding b[3] = {};
    for (uint32_t i = 0; i < 3; ++i) {
      b[i].binding = i;
      b[i].descriptorCount = 1;
      b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
      b[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    }
    b[1].pImmutableSamplers = &point_;
    b[2].pImmutableSamplers = second == linear_ ? &linear_ : &point_;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 3;
    li.pBindings = b;
    if (fn.vkCreateDescriptorSetLayout(device.handle, &li, nullptr, &set) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1;
    pi.pSetLayouts = &set;
    return fn.vkCreatePipelineLayout(device.handle, &pi, nullptr, &pipeline_layout) == VK_SUCCESS;
  };
  bool ok = sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, point_) &&
            sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, linear_) &&
            module(kSpv_scope_vs, sizeof(kSpv_scope_vs), vs_) && module(kSpv_scope_ps, sizeof(kSpv_scope_ps), ps_) &&
            module(kSpv_remember_ps, sizeof(kSpv_remember_ps), remember_ps_) &&
            layout(linear_, set_layout_, layout_) && layout(point_, remember_set_layout_, remember_layout_) &&
            allocator.make_buffer(512, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  backend::MemoryUse::kDevice, constants_);
  if (!ok) {
    fail(error, "the scope's samplers, shaders, layouts or constants");
    destroy();
    return false;
  }
  return true;
}

void Scope::free_texture(Texture& t) {
  if (!device_) return;
  if (t.view) device_->fn.vkDestroyImageView(device_->handle, t.view, nullptr);
  if (t.level0) device_->fn.vkDestroyImageView(device_->handle, t.level0, nullptr);
  if (t.image.handle) allocator_->destroy(t.image);
  t = Texture{};
}

void Scope::destroy() {
  if (!device_) return;
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  for (Pipeline& p : pipelines_) {
    if (p.pipeline) fn.vkDestroyPipeline(d, p.pipeline, nullptr);
  }
  pipelines_.clear();
  for (VkPipelineLayout* l : {&layout_, &remember_layout_}) {
    if (*l) fn.vkDestroyPipelineLayout(d, *l, nullptr);
    *l = VK_NULL_HANDLE;
  }
  for (VkDescriptorSetLayout* l : {&set_layout_, &remember_set_layout_}) {
    if (*l) fn.vkDestroyDescriptorSetLayout(d, *l, nullptr);
    *l = VK_NULL_HANDLE;
  }
  for (VkShaderModule* m : {&vs_, &ps_, &remember_ps_}) {
    if (*m) fn.vkDestroyShaderModule(d, *m, nullptr);
    *m = VK_NULL_HANDLE;
  }
  for (VkSampler* s : {&point_, &linear_}) {
    if (*s) fn.vkDestroySampler(d, *s, nullptr);
    *s = VK_NULL_HANDLE;
  }
  if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  for (Retired& r : retired_) {
    free_texture(r.texture);
    if (r.pool) fn.vkDestroyDescriptorPool(d, r.pool, nullptr);
  }
  retired_.clear();
  free_texture(zoomed_);
  free_texture(around_);
  if (constants_.handle) allocator_->destroy(constants_);
  constants_ = backend::Buffer{};
  have_around_ = mips_stale_ = false;
  frame_ = remembered_at_ = applied_ = 0;
  device_ = nullptr;
  allocator_ = nullptr;
}

void Scope::rehearse(backend::Device& device, backend::Allocator& allocator, VkFormat format) {
  Scope trial;
  if (!trial.create(device, allocator, nullptr)) return;
  trial.pipeline(VK_FORMAT_R16G16B16A16_SFLOAT, true);
  trial.pipeline(format, false);
}

const Scope::Pipeline* Scope::pipeline(VkFormat format, bool remember) {
  // PassFor and RememberPassFor: one a format; no depth, no blending, no culling.
  for (const Pipeline& p : pipelines_) {
    if (p.format == format && p.remember == remember) return p.pipeline ? &p : nullptr;
  }
  pipelines_.push_back(Pipeline{format, remember, VK_NULL_HANDLE});
  Pipeline& p = pipelines_.back();
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = remember ? remember_ps_ : ps_;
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
  info.layout = remember ? remember_layout_ : layout_;
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &p.pipeline) !=
      VK_SUCCESS) {
    p.pipeline = VK_NULL_HANDLE;
    backend::log(2, "scope: no %s pipeline for format %d", remember ? "remembered view" : "scope", int(format));
    return nullptr;
  }
  device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(p.pipeline), remember ? "scope, the remembered view" : "scope");
  return &p;
}

bool Scope::ensure(Texture& t, const Image& like, bool mips) {
  // EnsureTexture: the remembered view in half floats with its whole mip chain; the zoomed copy as its picture.
  const VkFormat format = mips ? VK_FORMAT_R16G16B16A16_SFLOAT : like.format;
  if (t.image.handle && t.image.extent.width == like.width && t.image.extent.height == like.height &&
      t.image.format == format) {
    return true;
  }
  if (t.image.handle) {
    Retired r;
    r.texture = t;
    retired_.push_back(r);
    t = Texture{};
  }
  if (mips) have_around_ = false;
  uint32_t levels = 1;
  if (mips) {
    while ((std::max(like.width, like.height) >> levels) > 0) ++levels;
  }
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {like.width, like.height, 1};
  info.mipLevels = levels;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               (mips ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, t.image)) {
    backend::log(2, "scope: its %s texture could not be made (%ux%u format %d)", mips ? "remembered view's" : "input",
                 like.width, like.height, int(format));
    return false;
  }
  t.mips = levels;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = t.image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
  bool ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &t.view) == VK_SUCCESS;
  if (ok && mips) {
    vi.subresourceRange.levelCount = 1;
    ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &t.level0) == VK_SUCCESS;
  }
  if (!ok) {
    free_texture(t);
    return false;
  }
  return true;
}

VkDescriptorSet Scope::descriptor_set(VkDescriptorSetLayout layout) {
  const auto& fn = device_->fn;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!pool_) {
      const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8},
                                             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}};
      VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      info.maxSets = 8;
      info.poolSizeCount = 2;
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

void Scope::draw(VkCommandBuffer cmd, const Pipeline& p, VkPipelineLayout layout, VkDescriptorSet set,
                 VkImageView target, uint32_t width, uint32_t height) {
  // One triangle over the target, the viewport flipped as DiligentCore's CommitViewports flips it (D19).
  const auto& fn = device_->fn;
  VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  ca.imageView = target;
  ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
  ri.renderArea = {{0, 0}, {width, height}};
  ri.layerCount = 1;
  ri.colorAttachmentCount = 1;
  ri.pColorAttachments = &ca;
  fn.vkCmdBeginRendering(cmd, &ri);
  const VkViewport vp{0.0f, float(height), float(width), -float(height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, {width, height}};
  fn.vkCmdSetViewport(cmd, 0, 1, &vp);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRendering(cmd);
}

namespace {

void write_set(const backend::Device& device, VkDescriptorSet set, VkBuffer constants, VkDeviceSize offset,
               VkDeviceSize range, VkImageView a, VkImageLayout a_layout, VkImageView b, VkImageLayout b_layout) {
  VkDescriptorBufferInfo buffer{constants, offset, range};
  VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, a, a_layout}, {VK_NULL_HANDLE, b, b_layout}};
  VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                               {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                               {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 3; ++i) {
    w[i].dstSet = set;
    w[i].dstBinding = i;
    w[i].descriptorCount = 1;
    w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    if (i) w[i].pImageInfo = &images[i - 1];
    else w[i].pBufferInfo = &buffer;
  }
  device.fn.vkUpdateDescriptorSets(device.handle, 3, w, 0, nullptr);
}

}  // namespace

// ---- The passes ----

bool Scope::remember(VkCommandBuffer cmd, Image& texture, const ScopeCamera& camera, Image* weapon_depth,
                     const float (&depth_uv)[2]) {
  // Scope::Remember.
  if (!device_ || !texture.image || !texture.sampled) return false;
  if (!ensure(around_, texture, true)) return false;
  const Pipeline* pass = pipeline(around_.image.format, true);
  if (!pass) return false;
  VkDescriptorSet set = descriptor_set(remember_set_layout_);
  if (!set) return false;
  const auto& fn = device_->fn;
  const float k[4] = {depth_uv[0], depth_uv[1], weapon_depth ? 1.0f : 0.0f, 0.0f};
  // The constants written in the command buffer, after every earlier read of them.
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
  fn.vkCmdUpdateBuffer(cmd, constants_.handle, kRememberSlot, sizeof(k), k);
  mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
  barrier(*device_, cmd, texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
          VK_ACCESS_SHADER_READ_BIT);
  if (weapon_depth) {
    barrier(*device_, cmd, *weapon_depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  }
  // Its mips are made again when the scope comes up: every level goes to the attachment's layout here.
  mip_barrier(*device_, cmd, around_.image.handle, 0, around_.mips, around_.layout,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT,
              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  around_.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  write_set(*device_, set, constants_.handle, kRememberSlot, 16, texture.sampled, texture.layout,
            weapon_depth ? weapon_depth->sampled : texture.sampled,
            weapon_depth ? weapon_depth->layout : texture.layout);
  draw(cmd, *pass, remember_layout_, set, around_.level0, around_.image.extent.width, around_.image.extent.height);
  mips_stale_ = true;
  remembered_ = camera;
  have_around_ = true;
  remembered_at_ = frame_;
  return true;
}

bool Scope::apply(VkCommandBuffer cmd, Image& target, const ScopeCamera& camera) {
  // Scope::Apply.
  if (!device_ || !target.image || !target.attachment) return false;
  if (!ensure(zoomed_, target, false)) return false;
  const auto& fn = device_->fn;
  const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  if (mips_stale_ && have_around_ && around_.image.handle) {
    // GenerateMips: each level a linear blit of the one above.
    const VkImage image = around_.image.handle;
    mip_barrier(*device_, cmd, image, 0, 1, around_.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, all,
                VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (uint32_t m = 1; m < around_.mips; ++m) {
      mip_barrier(*device_, cmd, image, m, 1, around_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, all,
                  VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      VkImageBlit blit{};
      blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
      blit.srcOffsets[1] = {int32_t(std::max(1u, around_.image.extent.width >> (m - 1))),
                            int32_t(std::max(1u, around_.image.extent.height >> (m - 1))), 1};
      blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
      blit.dstOffsets[1] = {int32_t(std::max(1u, around_.image.extent.width >> m)),
                            int32_t(std::max(1u, around_.image.extent.height >> m)), 1};
      fn.vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                        &blit, VK_FILTER_LINEAR);
      mip_barrier(*device_, cmd, image, m, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    }
    mip_barrier(*device_, cmd, image, 0, around_.mips, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    around_.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    mips_stale_ = false;
  }
  const Pipeline* pass = pipeline(target.format, false);
  if (!pass) return false;
  VkDescriptorSet set = descriptor_set(set_layout_);
  if (!set) return false;
  const float aspect = float(target.width) / float(std::max(1u, target.height));
  Constants k = {};
  k.lens[0] = kLensRadius, k.lens[1] = aspect, k.lens[2] = kRimWidth, k.lens[3] = have_around_ ? 1.0f : 0.0f;
  for (int i = 0; i < 3; ++i) {
    k.now_right[i] = camera.right[i], k.now_up[i] = camera.up[i], k.now_back[i] = camera.back[i];
    k.then_right[i] = remembered_.right[i], k.then_up[i] = remembered_.up[i], k.then_back[i] = remembered_.back[i];
  }
  // The softening: a mip about 4 x 4 texels to one at 1080 lines.
  const float mip = std::max(0.0f, std::log2(float(target.height) / 1080.0f) + 2.0f);
  k.fov[0] = std::max(camera.tan_half_v, 0.01f), k.fov[1] = std::max(remembered_.tan_half_v, 0.01f);
  k.fov[2] = mip, k.fov[3] = kAround;
  if (debug_) k.lens[3] = 2.0f;
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
  fn.vkCmdUpdateBuffer(cmd, constants_.handle, kScopeSlot, sizeof(k), &k);
  mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
  // The pass's picture copied (CopyTexture), the copy read, the picture drawn over.
  barrier(*device_, cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_ACCESS_TRANSFER_READ_BIT);
  mip_barrier(*device_, cmd, zoomed_.image.handle, 0, 1, zoomed_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.extent = {target.width, target.height, 1};
  fn.vkCmdCopyImage(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, zoomed_.image.handle,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  mip_barrier(*device_, cmd, zoomed_.image.handle, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  zoomed_.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  // Without a remembered view yet, the zoomed view stands in (lens.w says it is not used).
  const bool around = have_around_ && around_.view && around_.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  write_set(*device_, set, constants_.handle, kScopeSlot, sizeof(Constants), zoomed_.view, zoomed_.layout,
            around ? around_.view : zoomed_.view, around ? around_.layout : zoomed_.layout);
  barrier(*device_, cmd, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(cmd, *pass, layout_, set, target.attachment, target.width, target.height);
  ++applied_;
  return true;
}

void Scope::end_frame() {
  ++frame_;
  if (!device_) return;
  if (pool_) {
    Retired r;
    r.pool = pool_;
    retired_.push_back(r);
    pool_ = VK_NULL_HANDLE;
  }
  // Two frame ends on, every command buffer that could use it has been submitted: the mark then is a point past it.
  backend::Queue& queue = device_->graphics;
  for (size_t i = 0; i < retired_.size();) {
    Retired& r = retired_[i];
    ++r.frames;
    if (r.frames == 2) r.point = queue.mark();
    if (r.frames > 2 && queue.passed(r.point)) {
      free_texture(r.texture);
      if (r.pool) device_->fn.vkDestroyDescriptorPool(device_->handle, r.pool, nullptr);
      retired_.erase(retired_.begin() + ptrdiff_t(i));
      continue;
    }
    ++i;
  }
}

}  // namespace bf::render::features::extras
