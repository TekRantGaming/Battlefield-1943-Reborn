// The weapon skins on our layer (task T-0214). skin.h says what is done and where the rules come from; each step
// below names the place of NativeXRenderer's weapon_skin.cpp, draw.cpp or renderer.cpp it follows.
#include "skin.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace bf::render::features::extras {

namespace {

// The SPIR-V of shaders.py: NativeXRenderer's shader text (notice in the file).
#include "skin_spirv.inc"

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

uint32_t full_chain(uint32_t width, uint32_t height) {
  uint32_t levels = 1;
  while ((std::max(width, height) >> levels) > 0) ++levels;
  return levels;
}

}  // namespace

// ---- Host rules ----

SkinBinding skin_binding(uint32_t fetch_constant, const uint32_t (&words)[6]) {
  SkinBinding b;
  b.fetch_constant = fetch_constant;
  b.format = words[1] & 0x3F;
  b.width_minus_1 = words[2] & 0x1FFF;
  b.height_minus_1 = (words[2] >> 13) & 0x1FFF;
  return b;
}

SkinChoice choose_skin_texture(const SkinBinding* bindings, size_t count) {
  // DrawPath::SkinView.
  SkinChoice out;
  uint32_t squares = 0, colour_width = 0;
  for (size_t i = 0; i < count; ++i) {
    const SkinBinding& f = bindings[i];
    const uint32_t w = f.width_minus_1 + 1, h = f.height_minus_1 + 1;
    if (w == 512 && h == 256) out.hands = true;
    if (f.format == kSkinFormatDxt1 && w == 512 && h == 512) ++squares;
    if (f.format == kSkinFormatDxt1 && w >= 256 &&
        (w > colour_width || (w == colour_width && int(f.fetch_constant) > out.colour))) {
      out.colour = int(f.fetch_constant), colour_width = w;
    }
  }
  if (squares >= 3) out.hands = true;
  return out;
}

bool skin_takes(const SkinTexture& t) {
  // WeaponSkinView's look at the texture.
  return t.view && t.two_d && t.layers == 1 && t.width >= 256 && t.height >= 256 &&
         (t.format == kSkinFormatDxt1 || t.format == kSkinFormatDxt45);
}

float skin_most(float wet) {
  // WeaponSkinMake: 2.5 less 1.5 times a smoothstep of the wetness over 0 to 0.08.
  const float w = std::clamp(wet / 0.08f, 0.0f, 1.0f);
  return 2.5f - 1.5f * w * w * (3.0f - 2.0f * w);
}

// ---- Creation ----

// The shaders' uniform block. Its arrays are read by skin_cells.frag and skin_copy.frag alone.
struct WeaponSkin::Constants {
  float k[8];
  SkinCells cells;
};

bool WeaponSkin::create(backend::Device& device, backend::Allocator& allocator, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  const auto& fn = device.fn;
  if (!device.features.dynamic_rendering) {
    fail(error, "the device has no dynamic rendering");
    destroy();
    return false;
  }
  // The immutable sampler of srcTex: linear in every filter, clamped, every level (DiligentCore's SamplerDesc).
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
  sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.maxLod = FLT_MAX;
  auto module = [&](const uint32_t* words, size_t bytes, VkShaderModule& out) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes;
    info.pCode = words;
    return fn.vkCreateShaderModule(device.handle, &info, nullptr, &out) == VK_SUCCESS;
  };
  // Binding 0 the constants, 1 srcTex, 2 the table, as the shaders' layout qualifiers number them.
  auto layout = [&] {
    VkDescriptorSetLayoutBinding b[3] = {};
    b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    for (uint32_t i = 1; i < 3; ++i) {
      b[i].binding = i;
      b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      b[i].pImmutableSamplers = &linear_;
    }
    for (VkDescriptorSetLayoutBinding& each : b) each.descriptorCount = 1, each.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 3;
    li.pBindings = b;
    if (fn.vkCreateDescriptorSetLayout(device.handle, &li, nullptr, &set_layout_) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1;
    pi.pSetLayouts = &set_layout_;
    return fn.vkCreatePipelineLayout(device.handle, &pi, nullptr, &layout_) == VK_SUCCESS;
  };
  const bool ok = fn.vkCreateSampler(device.handle, &sampler, nullptr, &linear_) == VK_SUCCESS &&
                  module(kSpv_skin_vs, sizeof(kSpv_skin_vs), vs_) &&
                  module(kSpv_skin_ps, sizeof(kSpv_skin_ps), ps_[kWhole]) &&
                  module(kSpv_skin_cells, sizeof(kSpv_skin_cells), ps_[kCells]) &&
                  module(kSpv_skin_copy, sizeof(kSpv_skin_copy), ps_[kCopy]) && layout() &&
                  allocator.make_buffer(sizeof(Constants),
                                        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        backend::MemoryUse::kDevice, constants_);
  if (!ok) {
    fail(error, "the weapon skin's samplers, shaders, layouts or constants");
    destroy();
    return false;
  }
  return true;
}

void WeaponSkin::destroy() {
  if (!device_) return;
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  for (Copy& c : copies_) {
    if (c.view) fn.vkDestroyImageView(d, c.view, nullptr);
    if (c.level0) fn.vkDestroyImageView(d, c.level0, nullptr);
    if (c.plain) fn.vkDestroyImageView(d, c.plain, nullptr);
    if (c.image.handle) allocator_->destroy(c.image);
  }
  copies_.clear();
  for (Retired& r : retired_) {
    for (VkImageView v : r.views) {
      if (v) fn.vkDestroyImageView(d, v, nullptr);
    }
    if (r.image.handle) allocator_->destroy(r.image);
    if (r.pool) fn.vkDestroyDescriptorPool(d, r.pool, nullptr);
  }
  retired_.clear();
  for (int i = 0; i < kPasses; ++i) {
    if (pipelines_[i]) fn.vkDestroyPipeline(d, pipelines_[i], nullptr);
    if (ps_[i]) fn.vkDestroyShaderModule(d, ps_[i], nullptr);
    pipelines_[i] = VK_NULL_HANDLE;
    pipeline_failed_[i] = false;
    ps_[i] = VK_NULL_HANDLE;
  }
  if (layout_) fn.vkDestroyPipelineLayout(d, layout_, nullptr);
  if (set_layout_) fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
  if (vs_) fn.vkDestroyShaderModule(d, vs_, nullptr);
  if (linear_) fn.vkDestroySampler(d, linear_, nullptr);
  layout_ = VK_NULL_HANDLE;
  set_layout_ = VK_NULL_HANDLE;
  vs_ = VK_NULL_HANDLE;
  linear_ = VK_NULL_HANDLE;
  if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  if (constants_.handle) allocator_->destroy(constants_);
  constants_ = backend::Buffer{};
  if (cells_view_) fn.vkDestroyImageView(d, cells_view_, nullptr);
  if (cells_.handle) allocator_->destroy(cells_);
  cells_view_ = VK_NULL_HANDLE;
  cells_ = backend::Image{};
  made_frame_ = ~0ull;
  device_ = nullptr;
  allocator_ = nullptr;
}

void WeaponSkin::rehearse(backend::Device& device, backend::Allocator& allocator) {
  WeaponSkin trial;
  if (!trial.create(device, allocator, nullptr)) return;
  for (const Pass pass : {kCells, kCopy}) trial.pipeline(pass);
}

VkPipeline WeaponSkin::pipeline(Pass pass) {
  // Ready: no depth, no culling, no blend.
  VkPipeline& made = pipelines_[pass];
  if (made || pipeline_failed_[pass]) return made;
  const VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;  // the copy's and the table's
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = ps_[pass];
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
  info.layout = layout_;
  if (device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &info, nullptr, &made) != VK_SUCCESS) {
    made = VK_NULL_HANDLE;
    pipeline_failed_[pass] = true;
    backend::log(2, "weapon skin: no pipeline %d", int(pass));
  } else {
    device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(made), "weapon skin");
  }
  return made;
}

VkDescriptorSet WeaponSkin::descriptor_set() {
  const auto& fn = device_->fn;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!pool_) {
      const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16},
                                             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32}};
      VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      info.maxSets = 16;
      info.poolSizeCount = 2;
      info.pPoolSizes = sizes;
      if (fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &pool_) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (fn.vkAllocateDescriptorSets(device_->handle, &ai, &set) == VK_SUCCESS) return set;
    Retired r;
    r.pool = pool_;
    retired_.push_back(r);
    pool_ = VK_NULL_HANDLE;
  }
  return VK_NULL_HANDLE;
}

void WeaponSkin::draw(VkCommandBuffer cmd, VkPipeline pipeline, VkDescriptorSet set, VkImageView target,
                      uint32_t width, uint32_t height) {
  // One triangle over the target, the viewport flipped as DiligentCore's CommitViewports flips it (D19).
  const auto& fn = device_->fn;
  VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  ca.imageView = target;
  ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // drawn over whole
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
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRendering(cmd);
}

void WeaponSkin::update_constants(VkCommandBuffer cmd, const Constants& k) {
  // Written in the command buffer, after every earlier read of them (NativeXRenderer maps a dynamic buffer: the same
  // values for the pass).
  const auto& fn = device_->fn;
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
  fn.vkCmdUpdateBuffer(cmd, constants_.handle, 0, sizeof(k), &k);
  mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0,
                          nullptr, 0, nullptr);
}

void WeaponSkin::generate_mips(VkCommandBuffer cmd, VkImage image, uint32_t width, uint32_t height, uint32_t mips) {
  // GenerateMips: each level a linear blit of the one above; every level ends readable by the shaders. Level 0 was
  // just drawn (it is in the colour attachment's layout); the others are overwritten.
  const auto& fn = device_->fn;
  const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  barrier(*device_, cmd, image, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, all,
          VK_ACCESS_MEMORY_WRITE_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  for (uint32_t m = 1; m < mips; ++m) {
    barrier(*device_, cmd, image, m, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, all,
            VK_ACCESS_MEMORY_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
    blit.srcOffsets[1] = {int32_t(std::max(1u, width >> (m - 1))), int32_t(std::max(1u, height >> (m - 1))), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
    blit.dstOffsets[1] = {int32_t(std::max(1u, width >> m)), int32_t(std::max(1u, height >> m)), 1};
    fn.vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                      &blit, VK_FILTER_LINEAR);
    barrier(*device_, cmd, image, m, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
  }
  barrier(*device_, cmd, image, 0, mips, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

// ---- The copies ----

VkImageView WeaponSkin::view(const SkinTexture& t, bool hands, int skin, uint64_t frame) {
  // WeaponSkinView.
  if (!device_ || !t.view || hands || !skin) return VK_NULL_HANDLE;
  if (!skin_takes(t)) {
    ++stats_.refused;
    return VK_NULL_HANDLE;
  }
  for (Copy& c : copies_) {
    if (c.original != t.view) continue;
    c.used = frame;
    // (A copy whose pass failed after its image was made is not given: its image was never drawn into.)
    if (c.view && c.skin == skin && c.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      ++stats_.given;
      return c.view;
    }
    return VK_NULL_HANDLE;
  }
  if (copies_.size() >= 8) {  // (a gun's few textures; a kit change lets the last ones go)
    ++stats_.full;
    return VK_NULL_HANDLE;
  }
  Copy c;
  c.original = t.view;
  c.width = t.width, c.height = t.height, c.layers = t.layers;
  c.used = frame;
  copies_.push_back(c);
  ++stats_.asked;
  return VK_NULL_HANDLE;
}

VkImage WeaponSkin::image_of(VkImageView copy, uint32_t& mips) const {
  for (const Copy& c : copies_) {
    if (c.view && c.view == copy) {
      mips = c.mips;
      return c.image.handle;
    }
  }
  mips = 0;
  return VK_NULL_HANDLE;
}

VkImageView WeaponSkin::plain_view(VkImageView copy, uint32_t& width, uint32_t& height) const {
  // WeaponSkinPlainView.
  for (const Copy& c : copies_) {
    if (c.view && c.view == copy && c.plain) {
      width = c.width, height = c.height;
      return c.plain;
    }
  }
  width = height = 0;
  return VK_NULL_HANDLE;
}

bool WeaponSkin::create_copy(Copy& c) {
  // MakeOne's texture: the original's size and type, RGBA16F, every level, drawn into and read.
  c.mips = full_chain(c.width, c.height);
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  info.extent = {c.width, c.height, 1};
  info.mipLevels = c.mips;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, c.image)) {
    backend::log(2, "weapon skin: no copy of %ux%u", c.width, c.height);
    return false;
  }
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = c.image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  vi.format = info.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, c.mips, 0, 1};
  bool ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &c.view) == VK_SUCCESS;
  // The plain view: as_2d of MakeOne, a 2D view of every level (the mesh pass reads it).
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  ok = ok && device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &c.plain) == VK_SUCCESS;
  vi.subresourceRange.levelCount = 1;
  ok = ok && device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &c.level0) == VK_SUCCESS;
  if (!ok) {
    retire_copy(c);
    return false;
  }
  c.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  ++stats_.created;
  return true;
}

bool skin_cells(float clock, uint32_t width, uint32_t height, SkinCells& out) {
  // The places that skin_copy.frag asks for, in the coordinates of each noise's first octave: a sum of four octaves is
  // 0 to 0.9375, so what bends the storm is -0.5 to 0.4375.
  const float px = float(width) / 1024.0f * 3.2f, py = float(height) / 1024.0f * 3.2f, t = clock;
  struct Range { float x0, y0, x1, y1; };
  Range r[4];
  r[0] = {t * 0.020f, 3.1f, t * 0.020f + px * 0.7f, 3.1f + py * 0.7f};
  r[1] = {8.7f, -t * 0.017f, 8.7f + px * 0.7f, -t * 0.017f + py * 0.7f};
  const float dx = t * 0.012f, dy = -t * 0.008f, bx = -t * 0.022f + 11.0f, by = t * 0.015f + 11.0f;
  r[2] = {dx - 0.8f, dy - 0.8f, dx + px + 0.7f + 0.07f, dy + py + 0.7f + 0.05f};
  r[3] = {bx - 1.2f, by - 1.2f, bx + px * 2.1f + 1.05f + 0.147f, by + py * 2.1f + 1.05f + 0.105f};
  struct Window { int32_t x, y, w, h, index; };
  std::array<Window, SkinCells::kWindows> windows;
  for (int32_t i = 0; i < 16; ++i) {
    Range& a = r[i / 4];
    // A cell more on every side, for what the card rounds otherwise.
    const int32_t x = int32_t(std::floor(a.x0)) - 1, y = int32_t(std::floor(a.y0)) - 1;
    windows[size_t(i)] = {x, y, int32_t(std::floor(a.x1)) + 2 - x, int32_t(std::floor(a.y1)) + 2 - y, i};
    a = {a.x0 * 2.03f + 17.1f, a.y0 * 2.03f + 9.2f, a.x1 * 2.03f + 17.1f, a.y1 * 2.03f + 9.2f};
  }
  windows[SkinCells::kFlashes] = {0, 0, (int32_t(std::floor(px * 0.85f)) + 2) * 9, int32_t(std::floor(py * 0.85f)) + 2,
                                  int32_t(SkinCells::kFlashes)};
  // On shelves, the highest first.
  std::sort(windows.begin(), windows.end(), [](const Window& a, const Window& b) {
    return a.h != b.h ? a.h > b.h : a.index < b.index;
  });
  const int32_t size = int32_t(SkinCells::kSize);
  int32_t x = 0, y = 0, shelf = 0, right = 0;
  for (const Window& w : windows) {
    if (x + w.w > size) x = 0, y += shelf, shelf = 0;
    shelf = std::max(shelf, w.h);
    if (w.w > size || y + shelf > size) return false;
    out.at[w.index][0] = x - w.x, out.at[w.index][1] = y - w.y;
    out.rect[w.index][0] = x, out.rect[w.index][1] = y;
    out.rect[w.index][2] = x + w.w, out.rect[w.index][3] = y + w.h;
    x += w.w;
    right = std::max(right, x);
  }
  out.width = uint32_t(right), out.height = uint32_t(y + shelf);
  return true;
}

bool WeaponSkin::create_cells() {
  if (cells_view_) return true;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  info.extent = {SkinCells::kSize, SkinCells::kSize, 1};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if (!cells_.handle && !allocator_->make_image(info, backend::MemoryUse::kDevice, cells_)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = cells_.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = info.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &cells_view_) == VK_SUCCESS) return true;
  cells_view_ = VK_NULL_HANDLE;
  return false;
}

void WeaponSkin::retire_copy(Copy& c) {
  if (c.image.handle || c.view || c.level0 || c.plain) {
    Retired r;
    r.image = c.image;
    r.views[0] = c.view, r.views[1] = c.level0, r.views[2] = c.plain;
    retired_.push_back(r);
  }
  c.image = backend::Image{};
  c.view = c.level0 = c.plain = VK_NULL_HANDLE;
}

bool WeaponSkin::make_one(VkCommandBuffer cmd, Copy& c, double now, float bright, float most, float heat) {
  // MakeOne. Its constants: the clock, the size, the brightness (times AimDim, which is 1), the cap and how stirred up
  // the storm is.
  if (!c.view && !create_copy(c)) return false;
  Constants k = {{float(std::fmod(now, 3600.0)), float(c.width), float(c.height), bright, most, heat, 0, 0}, {}};
  // By the table. Where a card has no room or no pipeline for that, by one program as before.
  const bool table = !whole_ && skin_cells(k.k[0], c.width, c.height, k.cells) && pipeline(kCells) && pipeline(kCopy) &&
                     create_cells();
  const VkPipeline pass = pipeline(table ? kCopy : kWhole);
  if (!pass) return false;
  VkDescriptorSet set = descriptor_set();
  if (!set) return false;
  update_constants(cmd, k);
  VkDescriptorBufferInfo buffer{constants_.handle, 0, sizeof(Constants)};
  const VkDescriptorImageInfo images[2] = {{VK_NULL_HANDLE, c.original, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                           {VK_NULL_HANDLE, cells_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet w[3];
  for (uint32_t i = 0; i < 3; ++i) {
    w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[i].dstSet = set;
    w[i].dstBinding = i;
    w[i].descriptorCount = 1;
    w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    if (i) w[i].pImageInfo = &images[i - 1];
    else w[i].pBufferInfo = &buffer;
  }
  device_->fn.vkUpdateDescriptorSets(device_->handle, table ? 3 : 2, w, 0, nullptr);
  if (table) {
    // Drawn anew for each copy, which reads it. Nothing else does.
    barrier(*device_, cmd, cells_.handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    draw(cmd, pipeline(kCells), set, cells_view_, k.cells.width, k.cells.height);
    barrier(*device_, cmd, cells_.handle, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  }
  // Level 0 drawn over whole (its old texels are not read); the draws that read the copy before are done first.
  barrier(*device_, cmd, c.image.handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
          VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  draw(cmd, pass, set, c.level0, c.width, c.height);
  generate_mips(cmd, c.image.handle, c.width, c.height, c.mips);
  c.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  c.made = now;
  ++stats_.made;
  if (!table) ++stats_.whole;
  return true;
}

bool WeaponSkin::make(VkCommandBuffer cmd, uint64_t frame, int skin, double now, float wet, float heat) {
  // WeaponSkinMake (renderer.cpp calls it once a frame, at the frame's first draw, while a skin is worn).
  if (!device_ || copies_.empty() || made_frame_ == frame) return false;
  made_frame_ = frame;
  for (size_t i = 0; i < copies_.size();) {
    if (frame > copies_[i].used + 300) {
      retire_copy(copies_[i]);
      copies_.erase(copies_.begin() + ptrdiff_t(i));
      ++stats_.released;
      continue;
    }
    ++i;
  }
  if (!skin || cmd == VK_NULL_HANDLE) return false;
  const float most = skin_most(wet);
  const double period = 1.0 / 60.0;
  bool drew = false;
  for (Copy& c : copies_) {
    if (frame > c.used + 2) continue;  // not drawn with now: made anew when it is
    if (c.view && c.skin == skin && now - c.made < period - 0.001) continue;
    c.skin = skin;
    if (make_one(cmd, c, now, bright_, most, heat)) {
      drew = true;
    } else {
      ++stats_.failed;
    }
  }
  return drew;
}

// ---- The host rules of the storm ----

void skin_strikes(double now, float held, float (&age)[8], float (&seed)[8]) {
  // Strikes.
  auto hash = [](uint32_t x) {
    x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
    return float(x & 0xFFFFFF) / float(0x1000000);
  };
  // (Five in the storm; the sixth the strike down the magazine, about every five seconds.)
  static constexpr double kSlot[6] = {6.5, 8.3, 3.7, 4.9, 5.6, 6.0};
  for (int i = 0; i < 8; ++i) age[i] = -1.0f, seed[i] = 0.0f;
  if (held >= 0.0f) {
    const double in_second = now - std::floor(now);
    for (int i = 0; i < 6; ++i)
      age[i] = in_second < 0.02 ? 0.0f : held, seed[i] = float(std::fmod(std::floor(now), 97.0)) + 10.0f * float(i);
    return;
  }
  for (int i = 0; i < 6; ++i) {
    const int64_t slot = int64_t(std::floor(now / kSlot[i] + 0.37 * i));
    for (int64_t s = slot - 1; s <= slot; ++s) {
      const uint32_t key = uint32_t(s) * 2654435761u + uint32_t(i) * 40503u;
      if (hash(key) >= (i == 5 ? 0.9f : 0.75f)) continue;
      const double start = (double(s) - 0.37 * i + 0.1 + 0.6 * hash(key + 1)) * kSlot[i];
      if (now >= start) age[i] = float(now - start), seed[i] = hash(key + 2) * 100.0f;
    }
  }
}

// kGuns: from the weapon export's models (weapon.obj, info.txt and bones.txt of its folder runs/export_out3), as
// weapon_skin.cpp has them.
const SkinGunModel kSkinGuns[2] = {
    {0, 4, {0.0f, 1.226f, 0.146f}, {0.0f, 1.229f, 0.866f}, {0.0f, 1.200f, 0.445f}, {0.0f, 1.025f, 0.445f},
     {0.00003f, 0.03700f, 0.54099f}},  // the Thompson
    {3, 2, {0.005f, 1.212f, 0.194f}, {0.0f, 1.212f, 0.829f}, {0.026f, 1.201f, 0.597f}, {0.298f, 1.201f, 0.597f},
     {0.08267f, 0.10403f, 0.63573f}},  // the Type 100
};

void SkinStorm::shot(double micros) {
  // WeaponSkinShot.
  const float h = std::min(shot_heat(micros) + 0.06f, 1.0f);
  heat_ = h;
  heat_at_ = int64_t(micros);
}

float SkinStorm::shot_heat(double micros) const {
  // ShotHeat (given Micros() * 1e-6).
  const double since = micros * 1e-6 - double(heat_at_) * 1e-6;
  return heat_ * float(std::exp(-std::max(since, 0.0) / 2.5));
}

float SkinStorm::charge_age(double clock) const {
  // ChargeAge.
  return charge_at_ >= 0.0 && clock - charge_at_ < 2.0 ? float(clock - charge_at_) : -1.0f;
}

float SkinStorm::heat(double clock, double micros, float held) const {
  // StormHeat.
  float age[8], seed[8];
  skin_strikes(clock, held, age, seed);
  const float strike = age[5] >= 0.0f ? std::exp(-age[5] * 2.0f) : 0.0f;
  const float since = charge_age(clock);
  const float charge = since >= 0.0f ? std::exp(-since * 1.5f) : 0.0f;
  return std::clamp(shot_heat(micros) + 0.7f * strike + charge, 0.0f, 1.0f);
}

void SkinStorm::gun_frame(const float (&bone)[12], const float (&magazine)[12], const float (&view_projection)[16],
                          float px, float py, const double* view_move, double clock, double micros) {
  // WeaponSkinGunFrame.
  if (px < 0.01f || py < 0.01f) return;
  {
    // The magazine's bone against the body's (the body's rows are a turn and a place: its inverse is its transpose).
    const int which = gun();
    const SkinGunModel& model = kSkinGuns[which];
    const float d[3] = {magazine[3] - bone[3], magazine[7] - bone[7], magazine[11] - bone[11]};
    float off = 0.0f;
    for (int c = 0; c < 3; ++c) {
      const float rel = bone[c] * d[0] + bone[4 + c] * d[1] + bone[8 + c] * d[2];
      off += (rel - model.mag_rest[c]) * (rel - model.mag_rest[c]);
    }
    off = std::sqrt(off);
    if (frame_gun_ != which) frame_gun_ = which, mag_out_ = false;  // (another gun: nothing carried over)
    if (off > 0.04f && off < 2.0f) {
      mag_out_ = true;
    } else if (mag_out_ && off < 0.008f) {
      mag_out_ = false;
      charge_at_ = clock;
    }
    for (int c = 0; c < 3; ++c)
      well_world_[c] = bone[c * 4] * model.mag_top[0] + bone[c * 4 + 1] * model.mag_top[1] +
                       bone[c * 4 + 2] * model.mag_top[2] + bone[c * 4 + 3];
  }
  auto view_of = [&](float x, float y, float z, float out[3]) {
    const float world[3] = {bone[0] * x + bone[1] * y + bone[2] * z + bone[3],
                            bone[4] * x + bone[5] * y + bone[6] * z + bone[7],
                            bone[8] * x + bone[9] * y + bone[10] * z + bone[11]};
    float clip[4];
    for (int i = 0; i < 4; ++i)
      clip[i] = view_projection[i * 4] * world[0] + view_projection[i * 4 + 1] * world[1] +
                view_projection[i * 4 + 2] * world[2] + view_projection[i * 4 + 3];
    out[0] = clip[0] / px, out[1] = clip[1] / py, out[2] = clip[3];
    // (The weapon's picture moved in the view by the Iron Sight option's SetWeaponLayerMove: its cloud moves with it.)
    if (view_move) {
      const double v[4] = {out[0], out[1], out[2], 1.0};
      for (int i = 0; i < 3; ++i)
        out[i] = float(view_move[i * 4] * v[0] + view_move[i * 4 + 1] * v[1] + view_move[i * 4 + 2] * v[2] +
                       view_move[i * 4 + 3] * v[3]);
    }
  };
  float ex[3], ey[3], ez[3];
  view_of(0, 0, 0, at_), view_of(1, 0, 0, ex), view_of(0, 1, 0, ey), view_of(0, 0, 1, ez);
  for (int c = 0; c < 3; ++c) col_[0][c] = ex[c] - at_[c], col_[1][c] = ey[c] - at_[c], col_[2][c] = ez[c] - at_[c];
  when_ = int64_t(micros);
}

bool SkinStorm::drawn_lately(double micros) const {
  // GunDrawnLately.
  return when_ && int64_t(micros) - when_ <= 100000;
}

bool SkinStorm::gun_points(double micros, float (&out)[20]) const {
  // GunPoints.
  if (!drawn_lately(micros)) return false;
  const SkinGunModel& model = kSkinGuns[gun()];
  auto place = [&](const float q[3], float* to) {
    for (int c = 0; c < 3; ++c) to[c] = at_[c] + q[0] * col_[0][c] + q[1] * col_[1][c] + q[2] * col_[2][c];
  };
  place(model.back, out), place(model.muzzle, out + 4), place(model.mag_top, out + 12), place(model.mag_end, out + 16);
  out[3] = 1.0f;
  for (int c = 0; c < 3; ++c) out[8 + c] = col_[1][c];  // the model's up
  // (Only the muzzle must be in front of the eye: aiming down the sights brings the back of the receiver to it.)
  if (out[6] < 0.03f) return false;
  return true;
}

void SkinStorm::over_constants(float (&out)[12], float width, float height, double clock, double micros, float light,
                               float held) const {
  // WeaponSkinOverConstants (AimDim is 1).
  out[0] = float(std::fmod(clock, 3600.0)), out[1] = heat(clock, micros, held), out[2] = width, out[3] = height;
  out[4] = light, out[5] = out[6] = out[7] = 0.0f;
  out[8] = well_world_[0], out[9] = well_world_[1], out[10] = well_world_[2], out[11] = charge_age(clock);
}

void WeaponSkin::end_frame() {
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
