// The picture of a frame composed into the window's image (task T-0210). chain.h says what is done and where the rules
// come from.
#include "chain.h"

#include <cstdlib>
#include <cstring>

namespace bf::render::present {
namespace {

constexpr VkFormat kChainFormat = VK_FORMAT_R16G16B16A16_SFLOAT;  // the ramp's 10 bits (or more) survive
constexpr VkFormat kTenBits = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
constexpr VkDeviceSize kSmallCard = VkDeviceSize(4608) << 20;  // a card of 4 GB says a little more or less
constexpr VkImageUsageFlags kChainUsage =
    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
// An image that no compute pass writes: only then older cards of AMD and Intel's compress it.
constexpr VkImageUsageFlags kDrawnUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr uint64_t kIdleFrames = 240;  // after so many frames without use an image of the chain is let go
constexpr float kBlackColor[4] = {0.0f, 0.0f, 0.0f, 1.0f};

// The stages and accesses of a layout as the chain uses it.
void use_of(VkImageLayout layout, VkPipelineStageFlags& stages, VkAccessFlags& access) {
  switch (layout) {
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      return;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
      stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access = VK_ACCESS_SHADER_READ_BIT;
      return;
    case VK_IMAGE_LAYOUT_GENERAL:
      stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access = VK_ACCESS_SHADER_WRITE_BIT;
      return;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
      stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access = VK_ACCESS_TRANSFER_WRITE_BIT;
      return;
    default:
      stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
      access = 0;
      return;
  }
}

draw::BlitTarget blit_target(const PassTarget& t) { return {t.view, t.format, t.width, t.height}; }

bool covers(const Rect& to, const PassTarget& t) {
  return to.x <= 0 && to.y <= 0 && int64_t(to.x) + to.width >= t.width && int64_t(to.y) + to.height >= t.height;
}

void move_image(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageLayout from,
                VkImageLayout to, bool dropped) {
  VkPipelineStageFlags src_stages, dst_stages;
  VkAccessFlags src_access, dst_access;
  use_of(from, src_stages, src_access);
  use_of(to, dst_stages, dst_access);
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = src_access;
  barrier.dstAccessMask = dst_access;
  barrier.oldLayout = dropped ? VK_IMAGE_LAYOUT_UNDEFINED : from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  device.fn.vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

}  // namespace

bool small_card(const backend::Device& device) {
  // What the device was told when it was made: Device::card_memory asks the driver, which may let the start wait for it.
  VkDeviceSize heap = 0;
  for (uint32_t i = 0; i < device.memory.memoryHeapCount; ++i) {
    if (device.memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) heap += device.memory.memoryHeaps[i].size;
  }
  return device.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU || heap <= kSmallCard;
}

bool Chain::create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& upload,
                   const ChainConfig& config, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  config_ = config;
  const char* const way = std::getenv("BF_RENDER_CHAIN");
  const auto says = [way](const char* what) { return way && std::strcmp(way, what) == 0; };
  original_ = config.as_original || says("original");
  ten_ = Ten::kNever;
  if (!original_ && !says("floats")) {
    VkFormatProperties can{};
    device.fn.vkGetPhysicalDeviceFormatProperties(device.physical, kTenBits, &can);
    constexpr VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((can.optimalTilingFeatures & kNeeded) == kNeeded) ten_ = says("ten") ? Ten::kAlways : Ten::kAsked;
  }
  if (!passes_.create(device, allocator, upload, config.nis_arch, error) ||
      !blitter_.create(device, device.graphics, error)) {
    destroy();
    return false;
  }
  choose_scaling();
  for (backend::Buffer& b : ramp_staging_) {
    if (!allocator.make_buffer(sizeof(uint32_t) * 4 * 256, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               backend::MemoryUse::kUpload, b)) {
      if (error) *error = "the gamma ramp's staging buffer";
      destroy();
      return false;
    }
  }
  return true;
}

void Chain::choose_scaling() {
  used_ = config_.filter == Filter::kNis && !passes_.nis_runs() ? Filter::kFsr : config_.filter;
  sharpening_ = sharpening_for(used_, config_.sharpness);
}

bool Chain::set_scaling(Filter filter, float sharpness) {
  if (filter == config_.filter && sharpness == config_.sharpness) return false;
  config_.filter = filter;
  config_.sharpness = sharpness;
  choose_scaling();
  return true;
}

void Chain::destroy() {
  if (device_ && filter_) filter_->destroy();
  if (allocator_) {
    for (Retired& r : retired_) {
      device_->fn.vkDestroyImageView(device_->handle, r.view, nullptr);
      allocator_->destroy(r.image);
    }
    for (Owned& o : released_) {
      if (o.view) device_->fn.vkDestroyImageView(device_->handle, o.view, nullptr);
      if (o.image.handle) allocator_->destroy(o.image);
    }
    for (Owned* o : {&ramp_image_, &gamma_, &intermediates_[0], &intermediates_[1], &intermediates_[2]}) {
      if (o->view) device_->fn.vkDestroyImageView(device_->handle, o->view, nullptr);
      if (o->image.handle) allocator_->destroy(o->image);
      *o = Owned();
    }
    for (backend::Buffer& b : ramp_staging_) {
      if (b.handle) allocator_->destroy(b);
      b = backend::Buffer();
    }
  }
  retired_.clear();
  released_.clear();
  passes_.destroy();
  blitter_.destroy();
  reported_.reset();
  uploaded_version_.reset();
  ramp_valid_ = false;
  device_ = nullptr;
  allocator_ = nullptr;
  stats_ = Stats();
}

bool Chain::ensure(Owned& owned, Size size, VkFormat format, VkImageUsageFlags usage) {
  owned.used = stats_.frames;
  if (owned.image.handle && owned.size == size && owned.format == format && owned.usage == usage) return true;
  release(owned);
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {size.width, size.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, owned.image)) return false;
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = owned.image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &owned.view) != VK_SUCCESS) {
    allocator_->destroy(owned.image);
    owned = Owned();
    return false;
  }
  owned.size = size;
  owned.format = format;
  owned.usage = usage;
  owned.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  owned.used = stats_.frames;
  return true;
}

void Chain::release(Owned& owned) {
  if (owned.image.handle) released_.push_back(owned);
  owned = Owned();
}

void Chain::let_go() {
  for (Owned* o : {&gamma_, &intermediates_[0], &intermediates_[1], &intermediates_[2]}) {
    if (o->image.handle && stats_.frames - o->used > kIdleFrames) release(*o);
  }
}

void Chain::transition(VkCommandBuffer cmd, Owned& owned, VkImageLayout layout) {
  // Never from UNDEFINED once it was used: a driver may then write its data on the compression anew. That a pass needs
  // nothing of what the image holds is said by the pass (Before::kDropped).
  move_image(*device_, cmd, owned.image.handle, owned.layout, layout, false);
  owned.layout = layout;
}

void Chain::clear_window(VkCommandBuffer cmd, const PassTarget& target) {
  PassTarget kept = target;
  kept.before = Before::kKept;
  passes_.clear(cmd, kept, kBlackColor);
}

void Chain::set_ramp(const GammaRamp& ramp) { reported_ = ramp; }

bool Chain::update_ramp(VkCommandBuffer cmd) {
  // A copy each frame; the texture only when the guest wrote the ramp and its content differs.
  if (!reported_) return false;
  const GammaRamp& ramp = *reported_;
  if (uploaded_version_ && *uploaded_version_ == ramp.version) return ramp_valid_;
  const bool changed = !uploaded_version_ || std::memcmp(ramp.table, ramp_.table, sizeof(ramp.table)) != 0 ||
                       std::memcmp(ramp.pwl, ramp_.pwl, sizeof(ramp.pwl)) != 0;
  ramp_ = ramp;
  uploaded_version_ = ramp.version;
  if (!changed) return ramp_valid_;
  if (!ensure(ramp_image_, {256, 4}, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
    return false;
  }
  const uint32_t slot = ramp_staging_next_;
  ramp_staging_next_ = (ramp_staging_next_ + 1) % 3;
  device_->graphics.wait(ramp_staging_point_[slot]);
  ramp_staging_point_[slot] = UINT64_MAX;  // set at the close
  backend::Buffer& staging = ramp_staging_[slot];
  uint32_t texels[4][256];
  ramp_texels(ramp_, texels);
  std::memcpy(staging.data(), texels, sizeof(texels));
  allocator_->flush(staging.memory);
  transition(cmd, ramp_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {256, 4, 1};
  device_->fn.vkCmdCopyBufferToImage(cmd, staging.handle, ramp_image_.image.handle,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  transition(cmd, ramp_image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ramp_valid_ = true;
  ++stats_.ramp_uploads;
  return true;
}

bool Chain::scales(Size in, Size out) const {
  if (!sharpening_.active || !in.width || !in.height || !out.width || !out.height) return false;
  const bool same = in == out;
  const bool shrinks = out.width < in.width || out.height < in.height;
  switch (used_) {
    case Filter::kFsr: return !shrinks && !(same && sharpening_.rcas_stops < 0.0f);
    case Filter::kNis: return !shrinks && !(same && sharpening_.nis <= 0.0f);
    default: return true;
  }
}

bool Chain::scale(VkCommandBuffer cmd, VkImageView source, Size in, const PassTarget& target, const Rect& to) {
  const Size out{to.width, to.height};
  if (!source || !target.view || !scales(in, out)) return false;
  const Before fresh = original_ ? Before::kKept : Before::kDropped;
  const VkImageUsageFlags drawn_usage = original_ ? kChainUsage : kDrawnUsage;
  bool drawn = false;  // into the target
  switch (used_) {
    case Filter::kFsr: {
      const std::vector<Size> steps = scaling_steps(in, out);
      VkImageView image = source;
      Size size = in;
      for (size_t i = 0; i < steps.size(); ++i) {
        if (i + 1 == steps.size() && sharpening_.rcas_stops < 0.0f) {
          drawn = passes_.scaling(cmd, PixelPass::kEasu, image, size, target, to, 0.0f);
          image = VK_NULL_HANDLE;
          break;
        }
        Owned& next = intermediates_[i % 3];
        if (!ensure(next, steps[i], kChainFormat, drawn_usage)) return false;
        transition(cmd, next, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        passes_.scaling(cmd, PixelPass::kEasu, image, size,
                        {next.view, kChainFormat, next.size.width, next.size.height, fresh},
                        {0, 0, steps[i].width, steps[i].height}, 0.0f);
        transition(cmd, next, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image = next.view;
        size = steps[i];
      }
      if (image) drawn = passes_.scaling(cmd, PixelPass::kRcas, image, size, target, to, sharpening_.rcas_stops);
      break;
    }
    case Filter::kNis: {
      const std::vector<Size> steps = in == out ? std::vector<Size>{in} : scaling_steps(in, out);
      const bool window = !original_ && target.storage && passes_.nis_writes(target.format) && to.x >= 0 && to.y >= 0;
      VkImageView image = source;
      Size size = in;
      for (size_t i = 0; i < steps.size(); ++i) {
        // Sharpened in the last pass only. The source's texture is exactly its size here (the gamma image or an
        // intermediate), as NativeXRenderer reads it from the texture's description.
        const bool last = i + 1 == steps.size();
        const float sharpness = last ? sharpening_.nis : 0.0f;
        const bool scaler = !(size == steps[i]);
        NisConfig config{};
        if (scaler) {
          nis_scaler_config(config, sharpness, size, size, steps[i]);
        } else {
          nis_sharpen_config(config, sharpness, size, size);
        }
        if (last && window) {
          // The window's image itself: the bars first, then the picture where it belongs.
          if (target.before == Before::kBlack) clear_window(cmd, target);
          config.kOutputViewportOriginX = uint32_t(to.x);
          config.kOutputViewportOriginY = uint32_t(to.y);
          move_image(*device_, cmd, target.storage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                     target.before == Before::kDropped);
          drawn = passes_.nis(cmd, scaler, image, config, target.view, steps[i], true);
          move_image(*device_, cmd, target.storage, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     false);
          stats_.stored += drawn;
          image = VK_NULL_HANDLE;
          break;
        }
        Owned& next = intermediates_[i % 3];
        if (!ensure(next, steps[i], kChainFormat, kChainUsage)) return false;
        transition(cmd, next, VK_IMAGE_LAYOUT_GENERAL);
        passes_.nis(cmd, scaler, image, config, next.view, steps[i]);
        transition(cmd, next, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image = next.view;
        size = steps[i];
      }
      if (image) {
        if (target.before == Before::kBlack) clear_window(cmd, target);
        drawn = blitter_.copy(cmd, draw::BlitSource::kColor, image, VK_NULL_HANDLE, {0, 0, size.width, size.height},
                              blit_target(target), {to.x, to.y, to.width, to.height});
      }
      break;
    }
    default: {
      // CAS scales by itself up to 4x the pixels (CAS_AREA_LIMIT); beyond that the image is stretched first.
      if (double(out.width) * out.height <= 4.0 * double(in.width) * in.height) {
        drawn = passes_.scaling(cmd, PixelPass::kCas, source, in, target, to, sharpening_.cas);
      } else {
        Owned& next = intermediates_[0];
        if (!ensure(next, out, kChainFormat, drawn_usage)) return false;
        transition(cmd, next, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        blitter_.copy(cmd, draw::BlitSource::kColorScaled, source, VK_NULL_HANDLE, {0, 0, in.width, in.height},
                      {next.view, kChainFormat, out.width, out.height}, {0, 0, out.width, out.height});
        transition(cmd, next, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        drawn = passes_.scaling(cmd, PixelPass::kCas, next.view, out, target, to, sharpening_.cas);
      }
      break;
    }
  }
  // Nothing was loaded and nothing was drawn (the driver gave no memory for a set): black, as it was before.
  if (!drawn && target.before != Before::kKept) clear_window(cmd, target);
  ++stats_.scaled;
  return true;
}

void Chain::compose(VkCommandBuffer cmd, const FrontBuffer* front, const PassTarget& target) {
  ++stats_.frames;
  present_area_ = {0, 0, target.width, target.height};
  let_go();
  if (!front || !front->view || !front->width || !front->height) {
    clear_window(cmd, target);
    ++stats_.black;
    return;
  }
  // Letterbox: the picture's aspect ratio kept in the window.
  const Size in{front->width, front->height};
  Rect to = area_ ? letterbox(area_->width, area_->height, front->width, front->height)
                  : letterbox(target.width, target.height, front->width, front->height);
  if (area_) to.x += area_->x, to.y += area_->y;
  present_area_ = to;
  PassTarget window = target;
  window.before = original_ ? Before::kKept : covers(to, target) ? Before::kDropped : Before::kBlack;
  VkImageView source = front->view;
  uint32_t swizzle = front->swizzle;
  bool gamma_applied = false;
  if (update_ramp(cmd)) {
    const bool pwl = gamma_uses_pwl(front->guest_format);
    const bool filter = filter_ && filter_->wanted();
    if (!original_ && !filter && in == Size{to.width, to.height} && !scales(in, in) &&
        passes_.gamma(cmd, front->view, ramp_image_.view, in, front->swizzle, pwl, window, to.x, to.y, true)) {
      ++stats_.gamma;
      ++stats_.straight;
      return;
    }
    // DisplayGamma::Apply: the front buffer through the ramp at its own size into an image that keeps all of its steps.
    const bool ten_bits = !pwl && (ten_ == Ten::kAlways || (ten_ == Ten::kAsked && config_.ten_bits));
    const VkFormat format = ten_bits ? kTenBits : kChainFormat;
    if (ensure(gamma_, in, format, original_ ? kChainUsage : kDrawnUsage)) {
      transition(cmd, gamma_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      passes_.gamma(cmd, front->view, ramp_image_.view, in, front->swizzle, pwl,
                    {gamma_.view, format, in.width, in.height, original_ ? Before::kKept : Before::kDropped});
      transition(cmd, gamma_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      source = gamma_.view;
      swizzle = draw::BlitOptions().swizzle;
      gamma_applied = true;
      ++stats_.gamma;
      if (filter) {
        const VkImageView filtered = filter_->apply(*device_, *allocator_, cmd, source, gamma_.image.serial, in);
        if (filtered) {
          source = filtered;
          ++stats_.filtered;
        }
      }
    }
  }
  if (original_) clear_window(cmd, target);
  // FSR 1, NIS or CAS take the image after the ramp, its swizzle applied; the stretch otherwise.
  if (gamma_applied && scale(cmd, source, in, window, to)) return;
  if (window.before == Before::kBlack) clear_window(cmd, target);
  draw::BlitOptions options;
  options.swizzle = swizzle;
  if (!blitter_.copy(cmd, draw::BlitSource::kColorScaled, source, VK_NULL_HANDLE, {0, 0, in.width, in.height},
                     blit_target(target), {to.x, to.y, to.width, to.height}, options) &&
      window.before == Before::kDropped) {
    clear_window(cmd, target);
  }
  ++stats_.stretched;
}

void Chain::close(uint64_t point) {
  if (!device_) return;
  passes_.close(point);
  blitter_.close(point);
  if (filter_) filter_->close(point);
  for (uint64_t& p : ramp_staging_point_) {
    if (p == UINT64_MAX) p = point;
  }
  for (Owned& o : released_) retired_.push_back({o.image, o.view, point});
  released_.clear();
  size_t kept = 0;
  for (Retired& r : retired_) {
    if (device_->graphics.passed(r.point)) {
      device_->fn.vkDestroyImageView(device_->handle, r.view, nullptr);
      allocator_->destroy(r.image);
    } else {
      retired_[kept++] = r;
    }
  }
  retired_.resize(kept);
}

}  // namespace bf::render::present
