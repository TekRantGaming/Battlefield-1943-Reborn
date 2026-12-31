// The mesh pass of the weapon skin on our layer (task T-0214). mesh.h says what is done and where the rules
// come from; each step below names the place of NativeXRenderer's draw.cpp or weapon_skin.cpp it follows.
#include "mesh.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

#include "../motion/game/moves_game.h"

namespace bf::render::features::extras {

namespace {

// The SPIR-V of shaders.py: NativeXRenderer's shader text (notice in the file).
#include "mesh_spirv.inc"

void fail(std::string* error, const std::string& what) {
  if (error && error->empty()) *error = what;
}

void image_barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from,
                   VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags src_access, VkPipelineStageFlags dst,
                   VkAccessFlags dst_access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// DrawOver::constants of a draw that was moved in the view.
void put_moved_constants(void* context, draw::DrawConstants& c) {
  motion::put_moved(*static_cast<const motion::MovedDraw*>(context), c);
}

}  // namespace

// ---- Host rules ----

bool skin_mesh_takes(const SkinMeshGate& g) {
  // draw.cpp: skin_tex_now_ && output_sized && state.depth_enable && state.samples <= 1 && !vertex_registers_.empty().
  return g.skinned && g.output_sized && g.depth_test && g.samples <= 1 && g.vertex_constants;
}

bool skin_mesh_rows(const float* c, int body_bone, int mag_bone, const float*& body, const float*& magazine,
                    const float*& view_projection) {
  // KeepSkinDraw: the vertex shader 574AF3705A349158 has a bone's rows at c[17 + step * bone] and the two after.
  const float step = c[255 * 4];
  const int first = 17 + int(std::lround(step * float(body_bone)));
  const int mag = 17 + int(std::lround(step * float(mag_bone)));
  if (!(step > 0.5f && step < 8.5f && first + 2 < 255 && mag + 2 < 255)) return false;
  body = c + first * 4;
  magazine = c + mag * 4;
  view_projection = c + 12 * 4;
  return true;
}

void skin_mesh_constants(float (&k)[16], const SkinStorm& storm, float width, float height, double clock,
                         double micros, float light, float held) {
  // DrawSkinOver: k[0..3] (ndc_to_pixels, the motion pass's) zero, k[4..15] WeaponSkinOverConstants.
  std::fill(std::begin(k), std::end(k), 0.0f);
  float over[12];
  storm.over_constants(over, width, height, clock, micros, light, held);
  std::copy(std::begin(over), std::end(over), k + 4);
}

// ---- Creation ----

bool SkinMesh::create(backend::Device& device, backend::Allocator& allocator, std::string* error) {
  destroy(nullptr, nullptr);
  device_ = &device;
  allocator_ = &allocator;
  const auto& fn = device.fn;
  const VkDevice d = device.handle;
  // CreateWeaponSkinOverShader (kOverPSHead, kStorm, kOverPS at set 3).
  VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  mi.codeSize = sizeof(kSpv_mesh_over_ps);
  mi.pCode = kSpv_mesh_over_ps;
  bool ok = fn.vkCreateShaderModule(d, &mi, nullptr, &fragment_) == VK_SUCCESS;
  // KeepSkinDraw's skin_sampler_: linear in every filter, wrapped (DiligentCore's SamplerDesc otherwise: every level).
  VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  si.magFilter = si.minFilter = VK_FILTER_LINEAR;
  si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  si.maxLod = FLT_MAX;
  ok = ok && fn.vkCreateSampler(d, &si, nullptr, &sampler_) == VK_SUCCESS;
  // kOverPSHead's bindings: the uniform block at 0, skinTex (a combined image sampler) at 1.
  VkDescriptorSetLayoutBinding b[2] = {};
  b[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  li.bindingCount = 2;
  li.pBindings = b;
  ok = ok && fn.vkCreateDescriptorSetLayout(d, &li, nullptr, &set_layout_) == VK_SUCCESS;
  // One slot of 64 bytes for each kept draw, each at the device's alignment of uniform buffer offsets.
  const VkDeviceSize align = std::max<VkDeviceSize>(device.properties.limits.minUniformBufferOffsetAlignment, 64);
  slot_ = (64 + align - 1) / align * align;
  ok = ok && allocator.make_buffer(slot_ * kMeshMostDraws,
                                   VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   backend::MemoryUse::kDevice, constants_);
  if (!ok) {
    fail(error, "the weapon skin mesh pass's module, sampler, set layout or constants");
    destroy(nullptr, nullptr);
    return false;
  }
  return true;
}

void SkinMesh::destroy(draw::HostDraws* draws, draw::Pipelines* pipelines) {
  if (!device_) return;
  const auto& fn = device_->fn;
  const VkDevice d = device_->handle;
  if (draws) {
    draws->drop_over(last_target_);
    draws->drop_over(last_depth_);
    for (const Retired& r : retired_) draws->drop_over(r.view);
  }
  if (pipelines) pipelines->drop_over(fragment_, set_layout_);
  for (const Retired& r : retired_) {
    if (r.pool) fn.vkDestroyDescriptorPool(d, r.pool, nullptr);
  }
  retired_.clear();
  kept_.clear();
  if (pool_) fn.vkDestroyDescriptorPool(d, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  if (constants_.handle) allocator_->destroy(constants_);
  constants_ = backend::Buffer{};
  if (set_layout_) fn.vkDestroyDescriptorSetLayout(d, set_layout_, nullptr);
  if (sampler_) fn.vkDestroySampler(d, sampler_, nullptr);
  if (fragment_) fn.vkDestroyShaderModule(d, fragment_, nullptr);
  set_layout_ = VK_NULL_HANDLE;
  sampler_ = VK_NULL_HANDLE;
  fragment_ = VK_NULL_HANDLE;
  last_target_ = last_depth_ = VK_NULL_HANDLE;
  device_ = nullptr;
  allocator_ = nullptr;
}

// ---- The keep ----

SkinMesh::Keep SkinMesh::keep(const draw::DrawCall& call, VkImageView plain, uint32_t width, uint32_t height,
                              SkinStorm& storm, float px, float py, const double* view_move, double clock,
                              double micros, const motion::MovedDraw* moved) {
  // KeepSkinDraw, in its order: the limit, the plain view, the gun's frame, then the draw kept.
  if (!device_) return Keep::kNotMade;
  if (kept_.size() >= kMeshMostDraws) {
    ++stats_.full;
    return Keep::kFull;
  }
  if (!plain || !call.state) {
    ++stats_.no_plain;
    return Keep::kNoPlain;
  }
  const float* c = reinterpret_cast<const float*>(call.state->sent.constants.data());
  const float *body = nullptr, *magazine = nullptr, *view_projection = nullptr;
  if (skin_mesh_rows(c, storm.body_bone(), storm.magazine_bone(), body, magazine, view_projection)) {
    float b[12], m[12], vp[16];
    std::memcpy(b, body, sizeof(b));
    std::memcpy(m, magazine, sizeof(m));
    std::memcpy(vp, view_projection, sizeof(vp));
    storm.gun_frame(b, m, vp, px, py, view_move, clock, micros);
    ++stats_.frames_told;
  }
  auto k = std::make_unique<Kept>();
  k->draw.state = *call.state;
  k->draw.call = call;
  k->draw.call.state = &k->draw.state;
  k->plain = plain;
  k->width = float(width), k->height = float(height);
  if (moved) k->moved = *moved;
  kept_.push_back(std::move(k));
  ++stats_.kept;
  return Keep::kKept;
}

// ---- The pass ----

VkDescriptorSet SkinMesh::descriptor_set() {
  const auto& fn = device_->fn;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!pool_) {
      const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMeshMostDraws},
                                             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMeshMostDraws}};
      VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      info.maxSets = kMeshMostDraws;
      info.poolSizeCount = 2;
      info.pPoolSizes = sizes;
      if (fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &pool_) != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
      }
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

void SkinMesh::note_view(VkImageView& last, VkImageView now) {
  // A view no longer drawn into: draw_over's framebuffers with it go once the GPU is past them (end_frame).
  if (last == now) return;
  if (last) {
    Retired r;
    r.view = last;
    retired_.push_back(r);
  }
  last = now;
}

uint32_t SkinMesh::draw(VkCommandBuffer cmd, draw::HostDraws& draws, uint64_t frame, const SkinMeshTarget& target,
                        const SkinStorm& storm, double clock, double micros, float light, float held) {
  uint32_t drawn = 0;
  if (!device_ || cmd == VK_NULL_HANDLE || !target.image || !target.view || !target.width || !target.height) {
    kept_.clear();
    return 0;
  }
  const auto& fn = device_->fn;
  ++stats_.passes;
  draws.end_pass(cmd);
  // DrawSkinOver: the target cleared to 0 (its old texels are not read: the overlay read them a frame ago).
  image_barrier(*device_, cmd, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue none{};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &range);
  image_barrier(*device_, cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  note_view(last_target_, target.view);
  // (A depth of another size cannot be bound with the target: none drawn then, the target only cleared. Ours has one
  // sample always.)
  const bool tested = target.depth && target.depth_width == target.width && target.depth_height == target.height;
  if (!tested) ++stats_.untested;
  if (tested && !kept_.empty()) {
    note_view(last_depth_, target.depth);
    // Each kept draw's constants in its slot, written in the command buffer after the last pass's reads of them.
    const size_t n = kept_.size();
    std::vector<uint8_t> data(size_t(slot_) * n, 0);
    for (size_t i = 0; i < n; ++i) {
      float k[16];
      skin_mesh_constants(k, storm, kept_[i]->width, kept_[i]->height, clock, micros, light, held);
      std::memcpy(data.data() + size_t(slot_) * i, k, sizeof(k));
    }
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                            nullptr, 0, nullptr);
    fn.vkCmdUpdateBuffer(cmd, constants_.handle, 0, VkDeviceSize(data.size()), data.data());
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0,
                            nullptr, 0, nullptr);
    draw::DrawOver over;
    over.who = "the moving skins";
    over.fragment = fragment_;
    over.color = target.view;
    over.color_format = kMeshFormat;
    over.depth = target.depth;
    over.depth_format = target.depth_format;
    over.width = target.width;
    over.height = target.height;
    over.write_mask = 0xF;
    over.set_layout = set_layout_;
    over.keep_open = true;
    for (size_t i = 0; i < n; ++i) {
      Kept& k = *kept_[i];
      over.constants = k.moved.moved() ? &put_moved_constants : nullptr;
      over.context = &k.moved;
      over.set = descriptor_set();
      if (!over.set) {
        ++stats_.failed;
        break;
      }
      const VkDescriptorBufferInfo buffer{constants_.handle, slot_ * i, 64};
      const VkDescriptorImageInfo image{sampler_, k.plain, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
      w[0].dstSet = w[1].dstSet = over.set;
      w[0].dstBinding = 0, w[1].dstBinding = 1;
      w[0].descriptorCount = w[1].descriptorCount = 1;
      w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
      w[0].pBufferInfo = &buffer;
      w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      w[1].pImageInfo = &image;
      fn.vkUpdateDescriptorSets(device_->handle, 2, w, 0, nullptr);
      const draw::DrawResult result = KeptDraws::draw_over(draws, cmd, k.draw, frame, over);
      ++stats_.results[uint32_t(result)];
      if (result == draw::DrawResult::kDrawn || result == draw::DrawResult::kUploads) {
        ++drawn;
      } else if (result == draw::DrawResult::kCompiling) {
        ++stats_.compiling;  // KeepSkinDraw's pipeline not Ready: skipped this frame
      } else {
        ++stats_.failed;
      }
    }
    draws.end_pass(cmd);
  }
  stats_.drawn += drawn;
  // For the overlay (SkinOverlay::draw reads it in its fragment shaders).
  image_barrier(*device_, cmd, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  kept_.clear();
  return drawn;
}

void SkinMesh::end_frame(draw::HostDraws& draws) {
  if (!device_) return;
  if (pool_) {
    Retired r;
    r.pool = pool_;
    retired_.push_back(r);
    pool_ = VK_NULL_HANDLE;
  }
  // Two frame ends on, every command buffer that could use it has been submitted: the mark then is a point past it
  // (as WeaponSkin::end_frame and SkinOverlay::end_frame, so a view is let go here no later than the overlay frees it).
  backend::Queue& queue = device_->graphics;
  for (size_t i = 0; i < retired_.size();) {
    Retired& r = retired_[i];
    ++r.frames;
    if (r.frames == 2) r.point = queue.mark();
    if (r.frames > 2 && queue.passed(r.point)) {
      if (r.pool) device_->fn.vkDestroyDescriptorPool(device_->handle, r.pool, nullptr);
      // (A view drawn into again since keeps its framebuffers.)
      if (r.view && r.view != last_target_ && r.view != last_depth_) draws.drop_over(r.view);
      retired_.erase(retired_.begin() + ptrdiff_t(i));
      continue;
    }
    ++i;
  }
}

}  // namespace bf::render::features::extras
