// The recording half of the GPU layer (gfx.h): barriers, passes, the sets of bound things, copies, mips, readbacks.
#include "gfx.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace bf::render::gfx {
namespace {

constexpr VkAccessFlags kWrites = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                  VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
constexpr VkPipelineStageFlags kDepthStages =
    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
constexpr uint32_t kStagingCopies = 5;

VkPipelineStageFlags pipeline_stages(VkShaderStageFlags stages) {
  return (stages & VK_SHADER_STAGE_VERTEX_BIT ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0) |
         (stages & VK_SHADER_STAGE_FRAGMENT_BIT ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : 0) |
         (stages & VK_SHADER_STAGE_COMPUTE_BIT ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The frame.

void IDeviceContext::begin(VkCommandBuffer cmd) {
  cmd_ = cmd;
  pass_open_ = false;
  bound_pipeline_ = VK_NULL_HANDLE;
  bound_layout_ = VK_NULL_HANDLE;
  bound_set_ = VK_NULL_HANDLE;
  sets_dirty_ = dynamic_dirty_ = true;
}

void IDeviceContext::end() {
  if (!cmd_) return;
  end_pass();
  flush_barriers();
  for (uint32_t i = 0; i < color_count_; ++i) colors_[i].Release();
  color_count_ = 0;
  depth_.Release();
  pipeline_.Release();
  committed_.Release();
  cmd_ = VK_NULL_HANDLE;
}

void IDeviceContext::Flush() {
  if (flush_) flush_();
}
void IDeviceContext::WaitForIdle() {
  if (flush_) flush_();
}

// ---------------------------------------------------------------------------------------------------------------
// Barriers. A use that follows a write, or writes, or wants another layout adds one; a read after a read adds one only
// for a stage the last write was not made visible to. They are recorded together before the next work.

void IDeviceContext::use(ITexture* t, VkImageLayout layout, VkPipelineStageFlags stages, VkAccessFlags access) {
  if (!t || !t->image_ || t->by_levels_) return;
  Usage& u = t->usage_;
  const bool writes = (access & kWrites) != 0;
  if (t->batch_ == batch_ && t->batch_index_ < image_barriers_.size() && image_barriers_[t->batch_index_].image == t->image_) {
    // One waits already, with no work between: it goes to this use too, or to this use instead.
    VkImageMemoryBarrier& b = image_barriers_[t->batch_index_];
    if (b.newLayout == layout && !writes && !(b.dstAccessMask & kWrites)) {
      b.dstAccessMask |= access;
      u.stages |= stages;
      u.access |= access;
    } else {
      b.newLayout = layout;
      b.dstAccessMask = access;
      u = {layout, stages, access};
    }
    to_stages_ |= stages;
    return;
  }
  const bool wrote = (u.access & kWrites) != 0;
  const bool read_again = u.layout == layout && !wrote && !writes;
  if (read_again && (u.stages & stages) == stages) return;
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = u.access & kWrites;
  b.dstAccessMask = access;
  b.oldLayout = u.layout;
  b.newLayout = layout;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t->image_;
  b.subresourceRange = {t->aspects_, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  from_stages_ |= u.stages ? u.stages : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  to_stages_ |= stages;
  t->batch_ = batch_;
  t->batch_index_ = uint32_t(image_barriers_.size());
  image_barriers_.push_back(b);
  if (read_again) {
    u.stages |= stages;
    u.access |= access;
  } else {
    u = {layout, stages, access};
  }
}

void IDeviceContext::use_buffer(IBuffer* buffer, VkPipelineStageFlags stages, VkAccessFlags access) {
  // What the CPU writes needs none: a submit makes it visible.
  if (!buffer || buffer->desc_.Usage == USAGE_DYNAMIC) return;
  Usage& u = buffer->usage_;
  if (!u.access) {  // its first use
    u = {VK_IMAGE_LAYOUT_UNDEFINED, stages, access};
    return;
  }
  const bool read_again = !(u.access & kWrites) && !(access & kWrites);
  if (read_again && (u.stages & stages) == stages) {
    u.access |= access;
    return;
  }
  memory_barrier(u.stages, u.access & kWrites, stages, access);
  if (read_again) {
    u.stages |= stages;
    u.access |= access;
  } else {
    u = {VK_IMAGE_LAYOUT_UNDEFINED, stages, access};
  }
}

// The buffers wait as one: a card's caches do not tell one buffer from another, and a step of the storm, which names all
// its 21 buffers after each of its passes, gave the driver about a thousand barriers.
void IDeviceContext::memory_barrier(VkPipelineStageFlags from, VkAccessFlags wrote, VkPipelineStageFlags to, VkAccessFlags access) {
  from_stages_ |= from;
  to_stages_ |= to;
  memory_barrier_.srcAccessMask |= wrote;
  memory_barrier_.dstAccessMask |= access;
}

void IDeviceContext::game_textures_for_compute() {
  if (!cmd_) return;
  end_pass();
  flush_barriers();
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  device_.device_->fn.vkCmdPipelineBarrier(
      cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}

void IDeviceContext::flush_barriers() {
  if (!barriers_wait()) return;
  const backend::Device& device = *device_.device_;
  const uint32_t memory = memory_barrier_.dstAccessMask ? 1 : 0;
  device.fn.vkCmdPipelineBarrier(cmd_, from_stages_ ? from_stages_ : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
                                 to_stages_ ? to_stages_ : VkPipelineStageFlags(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT), 0,
                                 memory, &memory_barrier_, 0, nullptr, uint32_t(image_barriers_.size()), image_barriers_.data());
  device_.stats.barriers += image_barriers_.size() + memory;
  ++device_.stats.barrier_calls;
  image_barriers_.clear();
  memory_barrier_.srcAccessMask = memory_barrier_.dstAccessMask = 0;
  from_stages_ = to_stages_ = 0;
  ++batch_;
}

void IDeviceContext::TransitionResourceStates(Uint32 count, const StateTransitionDesc* transitions) {
  for (Uint32 i = 0; i < count; ++i) {
    IDeviceObject* object = transitions[i].pResource;
    if (!object) continue;
    const bool texture = object->kind() == IDeviceObject::Kind::kTexture;
    ITexture* t = texture ? static_cast<ITexture*>(object) : nullptr;
    IBuffer* b = object->kind() == IDeviceObject::Kind::kBuffer ? static_cast<IBuffer*>(object) : nullptr;
    constexpr VkPipelineStageFlags kCompute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    switch (transitions[i].NewState) {
      case RESOURCE_STATE_UNORDERED_ACCESS:
        if (t) use(t, VK_IMAGE_LAYOUT_GENERAL, kCompute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        if (b) use_buffer(b, kCompute, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        break;
      case RESOURCE_STATE_SHADER_RESOURCE:
        if (t) use(t, t->read_layout_, kCompute | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        if (b) use_buffer(b, kCompute | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        break;
      default:
        break;  // the other states come with their use
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// First contents.

void IDeviceContext::uploads() {
  std::vector<IRenderDevice::Upload> now;
  {
    std::lock_guard lock(device_.uploads_lock_);
    now.swap(device_.uploads_);
    device_.uploads_waiting_.store(false, std::memory_order_release);
  }
  if (now.empty()) return;
  end_pass();
  for (IRenderDevice::Upload& upload : now) {
    if (upload.texture)
      use(upload.texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    if (upload.buffer) use_buffer(upload.buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  }
  flush_barriers();
  const backend::Device& device = *device_.device_;
  for (IRenderDevice::Upload& upload : now) {
    if (upload.texture)
      device.fn.vkCmdCopyBufferToImage(cmd_, upload.staging.handle, upload.texture->image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       uint32_t(upload.regions.size()), upload.regions.data());
    if (upload.buffer) {
      const VkBufferCopy region{0, upload.buffer->now().offset, upload.size};
      device.fn.vkCmdCopyBuffer(cmd_, upload.staging.handle, upload.buffer->handle(), 1, &region);
    }
    device_.let_go([allocator = device_.allocator_, staging = upload.staging]() mutable { allocator->destroy(staging); });
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Targets and passes.

void IDeviceContext::SetRenderTargets(Uint32 count, ITextureView* const* targets, ITextureView* depth,
                                      RESOURCE_STATE_TRANSITION_MODE) {
  count = std::min(count, kMaxRenderTargets);
  bool same = count == color_count_ && depth_.RawPtr() == depth;
  for (uint32_t i = 0; same && i < count; ++i) same = colors_[i].RawPtr() == targets[i];
  if (!same) {
    end_pass();
    for (uint32_t i = 0; i < kMaxRenderTargets; ++i) colors_[i] = i < count ? targets[i] : nullptr;
    color_count_ = count;
    depth_ = depth;
  }
  if (const ITextureView* first = count ? targets[0] : depth) {
    const TextureDesc& d = first->GetTexture()->GetDesc();
    const uint32_t mip = first->GetDesc().MostDetailedMip;
    width_ = std::max(d.Width >> mip, 1u);
    height_ = std::max(d.Height >> mip, 1u);
    // The whole target until a viewport is given, y up as the ported code expects.
    viewport_ = {0.0f, float(height_), float(width_), -float(height_), 0.0f, 1.0f};
    scissor_ = {{0, 0}, {width_, height_}};
    dynamic_dirty_ = true;
  }
}

void IDeviceContext::SetViewports(Uint32 count, const Viewport* viewports, Uint32, Uint32) {
  if (!count || !viewports) return;
  const Viewport& v = viewports[0];
  viewport_ = {v.TopLeftX, v.TopLeftY + v.Height, v.Width, -v.Height, v.MinDepth, v.MaxDepth};
  dynamic_dirty_ = true;
}

void IDeviceContext::SetScissorRects(Uint32 count, const Rect* rects, Uint32, Uint32) {
  if (!count || !rects) return;
  const Rect& r = rects[0];
  scissor_ = {{std::max(r.left, 0), std::max(r.top, 0)},
              {uint32_t(std::max(r.right - std::max(r.left, 0), 0)), uint32_t(std::max(r.bottom - std::max(r.top, 0), 0))}};
  dynamic_dirty_ = true;
}

bool IDeviceContext::begin_pass() {
  if (!color_count_ && !depth_) return false;
  uint32_t loads = 0;
  TEXTURE_FORMAT formats[kMaxRenderTargets] = {};
  VkClearValue values[kMaxRenderTargets + 1] = {};
  uint32_t total = 0;
  for (uint32_t i = 0; i < color_count_; ++i) {
    ITexture* t = colors_[i]->texture_;
    formats[i] = colors_[i]->desc_.Format;
    const bool clear = (clear_mask_ >> i) & 1u;
    loads |= (clear ? 1u : t->usage_.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 2u : 0u) << (i * 2);
    values[total++] = clears_[i];
    use(t, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  }
  if (depth_) {
    ITexture* t = depth_->texture_;
    const bool clear = (clear_mask_ >> kMaxRenderTargets) & 1u;
    loads |= (clear ? 1u : t->usage_.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 2u : 0u) << (kMaxRenderTargets * 2);
    values[total++] = clears_[kMaxRenderTargets];
    use(t, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepthStages,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  }
  flush_barriers();
  ITextureView* views[kMaxRenderTargets] = {};
  for (uint32_t i = 0; i < color_count_; ++i) views[i] = colors_[i];
  VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  const ITextureView* const any = color_count_ ? colors_[0] : depth_;
  info.renderPass = device_.render_pass(formats, color_count_, depth_ ? depth_->desc_.Format : TEX_FORMAT_UNKNOWN, loads,
                                        any->texture_->GetDesc().SampleCount);
  info.framebuffer = device_.framebuffer(views, color_count_, depth_, width_, height_);
  if (!info.renderPass || !info.framebuffer) return false;
  info.renderArea = {{0, 0}, {width_, height_}};
  info.clearValueCount = total;
  info.pClearValues = values;
  device_.device_->fn.vkCmdBeginRenderPass(cmd_, &info, VK_SUBPASS_CONTENTS_INLINE);
  clear_mask_ = 0;
  pass_open_ = true;
  dynamic_dirty_ = true;
  ++device_.stats.passes;
  return true;
}

void IDeviceContext::end_pass() {
  // A clear with no draw after it still happens.
  if (!pass_open_ && clear_mask_ && cmd_) begin_pass();
  clear_mask_ = 0;
  if (!pass_open_) return;
  device_.device_->fn.vkCmdEndRenderPass(cmd_);
  pass_open_ = false;
}

void IDeviceContext::ClearRenderTarget(ITextureView* view, const float* rgba, RESOURCE_STATE_TRANSITION_MODE) {
  if (!cmd_ || !view) return;
  VkClearValue value{};
  if (rgba) std::memcpy(value.color.float32, rgba, 16);
  for (uint32_t i = 0; i < color_count_; ++i) {
    if (colors_[i].RawPtr() != view) continue;
    if (pass_open_) {
      const VkClearAttachment clear{VK_IMAGE_ASPECT_COLOR_BIT, i, value};
      const VkClearRect rect{{{0, 0}, {width_, height_}}, 0, 1};
      device_.device_->fn.vkCmdClearAttachments(cmd_, 1, &clear, 1, &rect);
    } else {
      clears_[i] = value;
      clear_mask_ |= 1u << i;
    }
    return;
  }
  end_pass();
  ITexture* t = view->texture_;
  use(t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  flush_barriers();
  const TextureViewDesc& d = view->desc_;
  const bool volume = t->desc_.Type == RESOURCE_DIM_TEX_3D;
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, d.MostDetailedMip, std::max(d.NumMipLevels, 1u),
                                      volume ? 0u : d.FirstArraySlice, volume ? 1u : d.NumArraySlices};
  device_.device_->fn.vkCmdClearColorImage(cmd_, t->image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value.color, 1, &range);
}

void IDeviceContext::ClearDepthStencil(ITextureView* view, CLEAR_DEPTH_STENCIL_FLAGS, float depth, Uint8 stencil,
                                       RESOURCE_STATE_TRANSITION_MODE) {
  if (!cmd_ || !view) return;
  VkClearValue value{};
  value.depthStencil = {depth, stencil};
  if (depth_.RawPtr() == view) {
    if (pass_open_) {
      const VkClearAttachment clear{view->texture_->aspects_, 0, value};
      const VkClearRect rect{{{0, 0}, {width_, height_}}, 0, 1};
      device_.device_->fn.vkCmdClearAttachments(cmd_, 1, &clear, 1, &rect);
    } else {
      clears_[kMaxRenderTargets] = value;
      clear_mask_ |= 1u << kMaxRenderTargets;
    }
    return;
  }
  end_pass();
  ITexture* t = view->texture_;
  use(t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  flush_barriers();
  const VkImageSubresourceRange range{t->aspects_, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  device_.device_->fn.vkCmdClearDepthStencilImage(cmd_, t->image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value.depthStencil, 1, &range);
}

// ---------------------------------------------------------------------------------------------------------------
// Programs and what they read.

void IDeviceContext::SetPipelineState(IPipelineState* pipeline) { pipeline_ = pipeline; }

void IDeviceContext::CommitShaderResources(IShaderResourceBinding* binding, RESOURCE_STATE_TRANSITION_MODE) {
  if (!cmd_ || !binding) return;
  if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  IPipelineState* pipeline = binding->pipeline_;
  committed_ = pipeline;
  if (bound_.size() < pipeline->slot_count_) bound_.resize(pipeline->slot_count_);
  for (const IPipelineState::Binding& b : pipeline->bindings_) {
    const VkPipelineStageFlags stages = pipeline_stages(b.stages);
    for (uint32_t i = 0; i < b.count; ++i) {
      IDeviceObject* object = binding->slots_[b.first_slot + i];
      Bound& bound = bound_[b.first_slot + i];
      switch (b.type) {
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: {
          const bool storage = b.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
          auto* view = object && object->kind() == IDeviceObject::Kind::kTextureView ? static_cast<ITextureView*>(object) : nullptr;
          if (!view && !storage) {
            view = device_.nothing(b.view);
            if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
          }
          bound.buffer.Release();
          bound.sampler = 0;
          if (!view) {
            bound.view = 0;
            bound.image = {};
            break;
          }
          ITexture* t = view->texture_;
          const VkImageLayout layout = storage ? VK_IMAGE_LAYOUT_GENERAL : t->read_layout_;
          use(t, layout, stages,
              storage ? VK_ACCESS_SHADER_READ_BIT | (b.writes ? VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT) : 0)
                      : VkAccessFlags(VK_ACCESS_SHADER_READ_BIT));
          bound.view = view->id_;
          bound.image = {VK_NULL_HANDLE, view->handle_, layout};
          if (b.own_sampler) {
            const ISampler* sampler = view->sampler_;
            bound.image.sampler = sampler ? sampler->handle() : device_.device_->fallback_sampler(b.name.c_str());
            bound.sampler = sampler ? sampler->id() : 1;
          }
          break;
        }
        default: {
          IBuffer* buffer = nullptr;
          if (object && object->kind() == IDeviceObject::Kind::kBuffer) buffer = static_cast<IBuffer*>(object);
          if (object && object->kind() == IDeviceObject::Kind::kBufferView) buffer = static_cast<IBufferView*>(object)->GetBuffer();
          bound.view = bound.sampler = 0;
          bound.buffer = buffer;
          if (!buffer) break;
          const bool uniform = b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
          use_buffer(buffer, stages,
                     uniform ? VkAccessFlags(VK_ACCESS_UNIFORM_READ_BIT)
                             : VK_ACCESS_SHADER_READ_BIT | (b.writes ? VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT) : 0));
          break;
        }
      }
    }
  }
  sets_dirty_ = true;
}

// A set with the things bound, written now.
VkDescriptorSet IDeviceContext::write_set(IPipelineState& pipeline, uint64_t epoch) {
  writes_.clear();
  image_infos_.resize(pipeline.slot_count_);
  buffer_infos_.resize(pipeline.slot_count_);
  for (size_t n = 0; n < pipeline.bindings_.size(); ++n) {
    const IPipelineState::Binding& b = pipeline.bindings_[n];
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstBinding = uint32_t(n);
    write.descriptorCount = b.count;
    write.descriptorType = b.type;
    bool whole = true;
    for (uint32_t i = 0; i < b.count; ++i) {
      const Bound& bound = bound_[b.first_slot + i];
      if (const IBuffer* buffer = bound.buffer) {
        const VkDeviceSize most = device_.device_->properties.limits.maxUniformBufferRange;
        const bool uniform = b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        buffer_infos_[b.first_slot + i] = {buffer->handle(), uniform ? 0 : buffer->now().offset,
                                           uniform ? std::min<VkDeviceSize>(buffer->desc_.Size, most)
                                                   : std::max<VkDeviceSize>(buffer->desc_.Size, 4)};
      } else {
        image_infos_[b.first_slot + i] = bound.image;
        whole = whole && bound.view && bound.image.imageView && (!b.own_sampler || bound.image.sampler);
      }
    }
    if (!whole) {  // a thing that could not be made: nothing is drawn without it
      static std::atomic<int> said{0};
      if (said.fetch_add(1) < 8) backend::log(2, "weather: %s has nothing for %s and is left out", pipeline.name_.c_str(), b.name.c_str());
      return VK_NULL_HANDLE;
    }
    write.pImageInfo = &image_infos_[b.first_slot];
    write.pBufferInfo = &buffer_infos_[b.first_slot];
    writes_.push_back(write);
  }
  return pipeline.new_set(key_, writes_.data(), uint32_t(writes_.size()), epoch);
}

// The pipeline, the set of its things and the state. False when the set is not to be had, for the driver has no memory left
// or refused one of the things: what is drawn then would read the set before it or nothing at all, and a card may stop at
// that.
bool IDeviceContext::bind(VkPipelineBindPoint point) {
  const backend::Device& device = *device_.device_;
  if (bound_pipeline_ != pipeline_->handle_) {
    device.fn.vkCmdBindPipeline(cmd_, point, pipeline_->handle_);
    bound_pipeline_ = pipeline_->handle_;
  }
  IPipelineState& pipeline = pipeline_->things_ ? *pipeline_->things_ : *pipeline_;
  if (bound_layout_ != pipeline.layout_) {
    bound_layout_ = pipeline.layout_;
    sets_dirty_ = true;
  }
  if (!pipeline.bindings_.empty() && committed_.RawPtr() != &pipeline) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 8)
      backend::log(2, "weather: %s has the things of %s and is left out", pipeline.name_.c_str(), committed_ ? committed_->name_.c_str() : "nothing");
    return false;
  }
  if (!pipeline.bindings_.empty()) {
    // The things bound, as their numbers: the same numbers, the same set.
    key_.clear();
    offsets_.clear();
    const uint64_t epoch = device_.open_epoch();
    for (const IPipelineState::Binding& b : pipeline.bindings_)
      for (uint32_t i = 0; i < b.count; ++i) {
        const Bound& bound = bound_[b.first_slot + i];
        IBuffer* buffer = bound.buffer;
        if (buffer) {
          IBuffer::Piece& piece = buffer->pieces_[size_t(buffer->current_)];
          piece.epoch = std::max(piece.epoch, epoch);
          key_.push_back(buffer->block_id());
          if (b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) {
            offsets_.push_back(uint32_t(piece.offset));
          } else {
            key_.push_back(piece.offset);
          }
        } else {
          key_.push_back(bound.view);
          key_.push_back(bound.sampler);
          if (b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) offsets_.push_back(0);
        }
      }
    VkDescriptorSet set = pipeline.known_set(key_, epoch);
    if (!set) set = write_set(pipeline, epoch);
    if (!set) return false;
    if (sets_dirty_ || set != bound_set_ || offsets_ != bound_offsets_) {
      device.fn.vkCmdBindDescriptorSets(cmd_, point, pipeline.layout_, 0, 1, &set, uint32_t(offsets_.size()), offsets_.data());
      bound_set_ = set;
      bound_offsets_ = offsets_;
      sets_dirty_ = false;
      ++device_.stats.sets_bound;
    }
  }
  if (point == VK_PIPELINE_BIND_POINT_GRAPHICS && dynamic_dirty_) {
    device.fn.vkCmdSetViewport(cmd_, 0, 1, &viewport_);
    VkRect2D scissor = scissor_;
    scissor.extent.width = std::min(scissor.extent.width, width_ - std::min(uint32_t(scissor.offset.x), width_));
    scissor.extent.height = std::min(scissor.extent.height, height_ - std::min(uint32_t(scissor.offset.y), height_));
    device.fn.vkCmdSetScissor(cmd_, 0, 1, &scissor);
    dynamic_dirty_ = false;
  }
  return true;
}

void IDeviceContext::Draw(const DrawAttribs& attribs) {
  if (!cmd_ || !pipeline_ || pipeline_->compute_ || !attribs.NumVertices || !attribs.NumInstances) return;
  const Watched watched(watch_, pipeline_->name_, viewport_);
  if (barriers_wait()) end_pass();
  if (!pass_open_ && !begin_pass()) return;
  if (!bind(VK_PIPELINE_BIND_POINT_GRAPHICS)) return;
  device_.device_->fn.vkCmdDraw(cmd_, attribs.NumVertices, attribs.NumInstances, attribs.StartVertexLocation, 0);
  ++device_.stats.draws;
}

void IDeviceContext::DispatchCompute(const DispatchComputeAttribs& attribs) {
  if (!cmd_ || !pipeline_ || !pipeline_->compute_) return;
  if (!attribs.ThreadGroupCountX || !attribs.ThreadGroupCountY || !attribs.ThreadGroupCountZ) return;
  const Watched watched(watch_, pipeline_->name_);
  end_pass();
  flush_barriers();
  if (!bind(VK_PIPELINE_BIND_POINT_COMPUTE)) return;
  const backend::Functions& fn = device_.device_->fn;
  if (attribs.FirstGroupX)
    fn.vkCmdDispatchBase(cmd_, attribs.FirstGroupX, 0, 0, attribs.ThreadGroupCountX, attribs.ThreadGroupCountY,
                         attribs.ThreadGroupCountZ);
  else
    fn.vkCmdDispatch(cmd_, attribs.ThreadGroupCountX, attribs.ThreadGroupCountY, attribs.ThreadGroupCountZ);
  ++device_.stats.dispatches;
}

// ---------------------------------------------------------------------------------------------------------------
// Copies.

void IDeviceContext::CopyTexture(const CopyTextureAttribs& a) {
  if (!cmd_ || !a.pSrcTexture || !a.pDstTexture || !a.pSrcTexture->image_) return;
  const Watched watched(watch_, a.pDstTexture->name_);
  if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  end_pass();
  ITexture* from = a.pSrcTexture;
  ITexture* to = a.pDstTexture;
  const TextureDesc& d = from->desc_;
  const bool volume = d.Type == RESOURCE_DIM_TEX_3D;
  Box box(0, std::max(d.Width >> a.SrcMipLevel, 1u), 0, std::max(d.Height >> a.SrcMipLevel, 1u), 0,
          volume ? std::max(d.Depth >> a.SrcMipLevel, 1u) : 1u);
  if (a.pSrcBox) box = *a.pSrcBox;
  const VkExtent3D extent{box.MaxX - box.MinX, box.MaxY - box.MinY, std::max(box.MaxZ - box.MinZ, 1u)};
  const VkOffset3D source{int32_t(box.MinX), int32_t(box.MinY), int32_t(box.MinZ)};
  const backend::Device& device = *device_.device_;
  const VkImageAspectFlags aspect = from->aspects_ & VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
  use(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  if (to->desc_.Usage != USAGE_STAGING) {
    if (!to->image_) return;
    use(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    flush_barriers();
    VkImageCopy region{};
    region.srcSubresource = {from->aspects_ == to->aspects_ ? from->aspects_ : aspect, a.SrcMipLevel, volume ? 0 : a.SrcSlice, 1};
    region.srcOffset = source;
    region.dstSubresource = {from->aspects_ == to->aspects_ ? to->aspects_ : aspect, a.DstMipLevel,
                             to->desc_.Type == RESOURCE_DIM_TEX_3D ? 0 : a.DstSlice, 1};
    region.dstOffset = {int32_t(a.DstX), int32_t(a.DstY), int32_t(a.DstZ)};
    region.extent = extent;
    device.fn.vkCmdCopyImage(cmd_, from->image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to->image_,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return;
  }
  // For the CPU: into the copy of this epoch, or into the oldest one the GPU is done with.
  const uint64_t epoch = device_.open_epoch();
  int32_t at = to->newest_ >= 0 && to->copies_[size_t(to->newest_)].epoch == epoch ? to->newest_ : -1;
  const bool again = at >= 0;
  if (at < 0) {
    int32_t finished = -1;  // the newest finished one: a map may still want it
    for (size_t i = 0; i < to->copies_.size(); ++i)
      if (device_.passed(to->copies_[i].epoch) && (finished < 0 || to->copies_[i].epoch > to->copies_[size_t(finished)].epoch))
        finished = int32_t(i);
    for (size_t i = 0; i < to->copies_.size(); ++i)
      if (int32_t(i) != finished && int32_t(i) != to->mapped_ && device_.passed(to->copies_[i].epoch) &&
          (at < 0 || to->copies_[i].epoch < to->copies_[size_t(at)].epoch))
        at = int32_t(i);
    if (at < 0 && to->copies_.size() < kStagingCopies) {
      ITexture::Copy copy;
      const TextureDesc& t = to->desc_;
      const uint32_t slices = t.Type == RESOURCE_DIM_TEX_3D ? std::max(t.Depth, 1u) : std::max(t.ArraySize, 1u);
      if (!device_.allocator_->make_buffer(to->slice_stride_ * slices, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           backend::MemoryUse::kReadback, copy.buffer))
        return;
      at = int32_t(to->copies_.size());
      to->copies_.push_back(copy);
    }
    if (at < 0) return;  // every copy is in flight: this one is left out
  }
  ITexture::Copy& copy = to->copies_[size_t(at)];
  if (again) memory_barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  flush_barriers();
  const uint64_t bytes = to->stride_ / std::max(to->desc_.Width, 1u);
  const uint32_t to_slice = to->desc_.Type == RESOURCE_DIM_TEX_3D ? a.DstZ : a.DstSlice;
  VkBufferImageCopy region{};
  region.bufferOffset = to->slice_stride_ * to_slice + to->stride_ * a.DstY + bytes * a.DstX;
  region.bufferRowLength = to->desc_.Width;
  region.bufferImageHeight = to->desc_.Height;
  region.imageSubresource = {aspect, a.SrcMipLevel, volume ? 0 : a.SrcSlice, 1};
  region.imageOffset = source;
  region.imageExtent = extent;
  device.fn.vkCmdCopyImageToBuffer(cmd_, from->image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copy.buffer.handle, 1, &region);
  memory_barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  copy.epoch = epoch;
  to->newest_ = at;
}

void IDeviceContext::MapTextureSubresource(ITexture* texture, Uint32, Uint32 slice, MAP_TYPE type, MAP_FLAGS flags, const Box* region,
                                           MappedTextureSubresource& out) {
  out = {};
  if (!texture || type != MAP_READ || texture->desc_.Usage != USAGE_STAGING) return;
  if (!(flags & MAP_FLAG_DO_NOT_WAIT)) Flush();
  int32_t best = -1;
  for (size_t i = 0; i < texture->copies_.size(); ++i)
    if (texture->copies_[i].epoch && device_.passed(texture->copies_[i].epoch) &&
        (best < 0 || texture->copies_[i].epoch > texture->copies_[size_t(best)].epoch))
      best = int32_t(i);
  if (best < 0) return;
  const ITexture::Copy& copy = texture->copies_[size_t(best)];
  device_.allocator_->invalidate(copy.buffer.memory);
  uint8_t* data = copy.buffer.data() + texture->slice_stride_ * slice;
  if (region) data += texture->stride_ * region->MinY + texture->stride_ / std::max(texture->desc_.Width, 1u) * region->MinX;
  out.pData = data;
  out.Stride = texture->stride_;
  out.DepthStride = texture->slice_stride_;
  texture->mapped_ = best;
}

void IDeviceContext::UnmapTextureSubresource(ITexture* texture, Uint32, Uint32) {
  if (texture) texture->mapped_ = -1;
}

void IDeviceContext::CopyBuffer(IBuffer* from, Uint64 from_offset, RESOURCE_STATE_TRANSITION_MODE, IBuffer* to, Uint64 to_offset,
                                Uint64 size, RESOURCE_STATE_TRANSITION_MODE) {
  if (!cmd_ || !from || !to || !size) return;
  if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  end_pass();
  const uint64_t epoch = device_.open_epoch();
  const bool readback = to->desc_.Usage == USAGE_STAGING;
  // A staging buffer takes a piece for each epoch it is copied to in.
  if (readback && (to->current_ < 0 || to->now().epoch != epoch)) to->take(epoch);
  const bool from_cpu = from->desc_.Usage == USAGE_STAGING || from->desc_.Usage == USAGE_DYNAMIC;
  from->pieces_[size_t(std::max(from->current_, 0))].epoch = epoch;
  to->pieces_[size_t(std::max(to->current_, 0))].epoch = epoch;
  if (!from_cpu) use_buffer(from, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
  if (!readback) use_buffer(to, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  flush_barriers();
  const VkBufferCopy region{from->now().offset + from_offset, to->now().offset + to_offset, size};
  device_.device_->fn.vkCmdCopyBuffer(cmd_, from->handle(), to->handle(), 1, &region);
  if (readback) {
    memory_barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  }
}

void IDeviceContext::UpdateBuffer(IBuffer* buffer, Uint64 offset, Uint64 size, const void* data, RESOURCE_STATE_TRANSITION_MODE) {
  if (!cmd_ || !buffer || !data || !size || buffer->desc_.Usage != USAGE_DEFAULT) return;
  if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  end_pass();
  use_buffer(buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  flush_barriers();
  const backend::Device& device = *device_.device_;
  buffer->pieces_[0].epoch = device_.open_epoch();
  const VkDeviceSize to = buffer->now().offset + offset;
  if (size <= 65536 && size % 4 == 0 && to % 4 == 0) {
    device.fn.vkCmdUpdateBuffer(cmd_, buffer->handle(), to, size, data);
    return;
  }
  backend::Buffer staging;
  if (!device_.allocator_->make_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, staging)) return;
  std::memcpy(staging.data(), data, size);
  device_.allocator_->flush(staging.memory);
  const VkBufferCopy region{0, to, size};
  device.fn.vkCmdCopyBuffer(cmd_, staging.handle, buffer->handle(), 1, &region);
  device_.let_go([allocator = device_.allocator_, staging]() mutable { allocator->destroy(staging); });
}

void IDeviceContext::MapBuffer(IBuffer* buffer, MAP_TYPE type, MAP_FLAGS flags, PVoid& data) {
  data = nullptr;
  if (!buffer) return;
  if (type == MAP_WRITE) {
    // Every map with DISCARD, and every map of a staging buffer, writes a piece the GPU is done with.
    if (flags & MAP_FLAG_DISCARD || buffer->desc_.Usage == USAGE_STAGING || buffer->current_ < 0) buffer->take(device_.open_epoch());
    data = buffer->data(buffer->now());
    buffer->mapped_ = buffer->current_;
    sets_dirty_ = true;
    return;
  }
  if (buffer->desc_.Usage != USAGE_STAGING) return;
  if (!(flags & MAP_FLAG_DO_NOT_WAIT)) Flush();
  int32_t best = -1;
  for (size_t i = 0; i < buffer->pieces_.size(); ++i)
    if (buffer->pieces_[i].epoch && device_.passed(buffer->pieces_[i].epoch) &&
        (best < 0 || buffer->pieces_[i].epoch > buffer->pieces_[size_t(best)].epoch))
      best = int32_t(i);
  if (best < 0) return;
  const IBuffer::Piece& piece = buffer->pieces_[size_t(best)];
  device_.allocator_->invalidate(buffer->blocks_[piece.block].buffer.memory, piece.offset, buffer->step_);
  data = buffer->data(piece);
  buffer->mapped_ = best;
}

void IDeviceContext::UnmapBuffer(IBuffer* buffer, MAP_TYPE type) {
  if (!buffer) return;
  if (type == MAP_WRITE && buffer->mapped_ >= 0) {
    const IBuffer::Piece& piece = buffer->pieces_[size_t(buffer->mapped_)];
    device_.allocator_->flush(buffer->blocks_[piece.block].buffer.memory, piece.offset, buffer->step_);
  }
  buffer->mapped_ = -1;
}

// ---------------------------------------------------------------------------------------------------------------
// Mips: each level from the one above it, a linear blit.

void IDeviceContext::GenerateMips(ITextureView* view) { GenerateMips(&view, 1); }

// Of several images, the levels are made side by side, so that all of them wait for the card as often as one does.
void IDeviceContext::GenerateMips(ITextureView* const* views, size_t views_count) {
  struct One {
    ITexture* t;
    uint32_t first, count, layer, layers;
    bool volume;
  };
  std::vector<One> all;
  uint32_t most = 0;
  for (size_t i = 0; cmd_ && i < views_count; ++i) {
    if (!views[i]) continue;
    const TextureViewDesc& of = views[i]->desc_;
    if (of.NumMipLevels < 2) continue;
    const bool volume = views[i]->texture_->desc_.Type == RESOURCE_DIM_TEX_3D;
    all.push_back({views[i]->texture_, of.MostDetailedMip, of.NumMipLevels, volume ? 0 : of.FirstArraySlice, volume ? 1 : of.NumArraySlices, volume});
    most = std::max(most, of.NumMipLevels);
  }
  if (all.empty()) return;
  const Watched watched(watch_, all[0].t->name_);
  if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  end_pass();
  flush_barriers();
  const backend::Device& device = *device_.device_;
  VkPipelineStageFlags before = 0;
  std::vector<VkImageMemoryBarrier> barriers;
  const auto barrier = [&](const One& o, uint32_t mip, uint32_t mips) -> VkImageMemoryBarrier& {
    VkImageMemoryBarrier& b = barriers.emplace_back(VkImageMemoryBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER});
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = o.t->image_;
    b.subresourceRange = {o.t->aspects_, mip, mips, o.layer, o.layers};
    return b;
  };
  for (const One& o : all) {
    const Usage from = o.t->usage_;
    before |= from.stages ? from.stages : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    VkImageMemoryBarrier& top = barrier(o, o.first, 1);
    top.srcAccessMask = from.access & kWrites, top.oldLayout = from.layout;
    top.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, top.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    if (o.first) {  // (those above it stay as they are, but one layout stands for all of the image)
      VkImageMemoryBarrier& above = barrier(o, 0, o.first);
      above.srcAccessMask = from.access & kWrites, above.oldLayout = from.layout;
      above.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, above.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    // The levels below are written whole: what they held does not matter.
    VkImageMemoryBarrier& below = barrier(o, o.first + 1, o.count - 1);
    below.srcAccessMask = from.access & kWrites, below.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    below.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, below.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  }
  device.fn.vkCmdPipelineBarrier(cmd_, before, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, uint32_t(barriers.size()), barriers.data());
  const auto size = [](uint32_t whole, uint32_t mip) { return int32_t(std::max(whole >> mip, 1u)); };
  for (uint32_t level = 1; level < most; ++level) {
    barriers.clear();
    for (const One& o : all) {
      if (level >= o.count) continue;
      const TextureDesc& d = o.t->desc_;
      const uint32_t mip = o.first + level;
      VkImageBlit blit{};
      blit.srcSubresource = {o.t->aspects_, mip - 1, o.layer, o.layers};
      blit.srcOffsets[1] = {size(d.Width, mip - 1), size(d.Height, mip - 1), o.volume ? size(d.Depth, mip - 1) : 1};
      blit.dstSubresource = {o.t->aspects_, mip, o.layer, o.layers};
      blit.dstOffsets[1] = {size(d.Width, mip), size(d.Height, mip), o.volume ? size(d.Depth, mip) : 1};
      device.fn.vkCmdBlitImage(cmd_, o.t->image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, o.t->image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &blit, VK_FILTER_LINEAR);
      VkImageMemoryBarrier& done = barrier(o, mip, 1);
      done.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, done.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      done.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, done.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    device.fn.vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                                   uint32_t(barriers.size()), barriers.data());
  }
  // (The view covers the whole image in every use here, so one layout stands for all of it.)
  for (const One& o : all) o.t->usage_ = {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT};
}

void IDeviceContext::level_barrier(ITexture* t, uint32_t level, uint32_t levels, const Usage& from, const Usage& to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = from.access & kWrites, b.dstAccessMask = to.access;
  b.oldLayout = from.layout, b.newLayout = to.layout;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t->image_;
  b.subresourceRange = {t->aspects_, level, levels, 0, VK_REMAINING_ARRAY_LAYERS};
  from_stages_ |= from.stages ? from.stages : VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  to_stages_ |= to.stages;
  image_barriers_.push_back(b);
}
constexpr Usage kDrawnInto{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
constexpr Usage kReadByPixels{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
void IDeviceContext::begin_levels(ITexture* t) {
  end_pass();
  flush_barriers();
  level_barrier(t, 0, 1, t->usage_, kReadByPixels);
  level_barrier(t, 1, VK_REMAINING_MIP_LEVELS, t->usage_, kDrawnInto);
  t->by_levels_ = true;
}
void IDeviceContext::level_drawn(ITexture* t, uint32_t level) {
  end_pass();
  level_barrier(t, level, 1, kDrawnInto, kReadByPixels);
}
void IDeviceContext::end_levels(ITexture* t, uint32_t drawn) {
  level_barrier(t, drawn + 1, VK_REMAINING_MIP_LEVELS, kDrawnInto, kReadByPixels);
  flush_barriers();
  t->by_levels_ = false;
  t->usage_ = kReadByPixels;
}

// ---------------------------------------------------------------------------------------------------------------
// Timers.

void IDeviceContext::BeginQuery(IQuery* query) {
  if (!cmd_ || !query || !query->pool_ || query->open_ >= 0) return;
  uint32_t pair = IQuery::kPairs;
  for (uint32_t i = 0; i < IQuery::kPairs && pair == IQuery::kPairs; ++i) {
    const uint32_t at = (query->next_ + i) % IQuery::kPairs;
    if (!query->epochs_[at] || device_.passed(query->epochs_[at])) pair = at;
  }
  if (pair == IQuery::kPairs) return;
  end_pass();
  flush_barriers();
  const backend::Device& device = *device_.device_;
  device.fn.vkCmdResetQueryPool(cmd_, query->pool_, pair * 2, 2);
  device.fn.vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query->pool_, pair * 2);
  query->epochs_[pair] = 0;
  query->open_ = int32_t(pair);
  query->next_ = (pair + 1) % IQuery::kPairs;
}

void IDeviceContext::EndQuery(IQuery* query) {
  if (!cmd_ || !query || query->open_ < 0) return;
  end_pass();
  device_.device_->fn.vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query->pool_, uint32_t(query->open_) * 2 + 1);
  query->epochs_[query->open_] = device_.open_epoch();
  query->open_ = -1;
}

}  // namespace bf::render::gfx
