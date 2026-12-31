// The host render targets of the native draw (task T-0041). See targets.h.
#include "targets.h"

#include "blit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>
#include <utility>

namespace bf::render::draw {

namespace {

// Of the other images of targets (pass_beside), in frames: from one look at the card's memory to the next, how long one
// stays that nobody asks for, and how long none is made after the card had no room.
constexpr uint64_t kBesideLook = 120, kBesideIdle = 600, kBesideWait = 600;

}  // namespace

GuestSurface read_surface(uint32_t object, bool depth, uint32_t surface_info, uint32_t info, uint32_t size) {
  GuestSurface s;
  if (!object) return s;
  s.object = object;
  s.depth = depth;
  s.surface_info = surface_info;
  s.info = info;
  s.width = ((size >> 18) & 0x3FFF) + 1;
  s.height = ((size >> 3) & 0x7FFF) + 1;
  return s;
}

uint32_t storage_color_format(uint32_t format) {
  switch (ColorFormat(format)) {
    case ColorFormat::k2101010As10101010: return uint32_t(ColorFormat::k2101010);
    case ColorFormat::k2101010FloatAs16161616: return uint32_t(ColorFormat::k2101010Float);
    default: return format;
  }
}

VkFormat host_color_format(uint32_t format) {
  switch (ColorFormat(format)) {
    case ColorFormat::k8888:
    case ColorFormat::k8888Gamma:
    case ColorFormat::k2101010:
    case ColorFormat::k2101010As10101010:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case ColorFormat::k2101010Float:
    case ColorFormat::k2101010FloatAs16161616:
    case ColorFormat::k16161616Float:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    // The 16 bit fixed point formats (-32 to 32 on the console) are half floats, as NativeXRenderer's D130.
    case ColorFormat::k1616:
      return VK_FORMAT_R16G16_SFLOAT;
    case ColorFormat::k16161616:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case ColorFormat::k1616Float:
      return VK_FORMAT_R16G16_SFLOAT;
    case ColorFormat::k32Float:
      return VK_FORMAT_R32_SFLOAT;
    case ColorFormat::k3232Float:
      return VK_FORMAT_R32G32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

VkFormat host_depth_format(uint32_t format, bool unorm24) {
  // Format 1 is D24FS8 (20e4 floats): 32 bit floats hold it. D24S8 is 24 bit unorm where the device has it.
  return format == 1 || !unorm24 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
}

int32_t RenderScale::host_x(int64_t guest) const { return int32_t(std::floor(double(guest) * x + 0.5)); }
int32_t RenderScale::host_y(int64_t guest) const { return int32_t(std::floor(double(guest) * y + 0.5)); }
uint32_t RenderScale::host_width(uint32_t guest) const {
  const int32_t v = host_x(guest);
  return uint32_t(v > 1 ? v : 1);
}
uint32_t RenderScale::host_height(uint32_t guest) const {
  const int32_t v = host_y(guest);
  return uint32_t(v > 1 ? v : 1);
}

bool Targets::Key::operator<(const Key& o) const {
  return std::tie(depth, base, pitch, msaa, format, width, height, kind) <
         std::tie(o.depth, o.base, o.pitch, o.msaa, o.format, o.width, o.height, o.kind);
}
bool Targets::Key::operator==(const Key& o) const { return !(*this < o) && !(o < *this); }

bool Targets::PassKey::operator<(const PassKey& o) const {
  const int c = std::memcmp(formats, o.formats, sizeof(formats));
  return c ? c < 0 : std::tie(samples, in_place, clears) < std::tie(o.samples, o.in_place, o.clears);
}
bool Targets::FramebufferKey::operator<(const FramebufferKey& o) const {
  if (pass != o.pass) return pass < o.pass;
  const int c = std::memcmp(views, o.views, sizeof(views));
  if (c) return c < 0;
  return std::tie(width, height) < std::tie(o.width, o.height);
}

Targets::Key Targets::key(const GuestSurface& s, TargetKind kind) {
  // Keyed by the EDRAM's storage format, as the SDK and NativeXRenderer do: the XDK rewrites a surface's format
  // between its draws and its resolve.
  const uint32_t format = s.depth ? s.format() : storage_color_format(s.format());
  return {s.depth, s.edram_base(), s.pitch(), s.msaa(), format, s.width, s.height, kind};
}

bool Targets::create(backend::Device& device, backend::Allocator& allocator, const RenderScale& render,
                     std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  room_.set(&device, &allocator);
  render_ = full_scale_ = shadow_ = render;
  full_ = false;
  shadow_scaled_ = false;
  output_width_ = output_height_ = 0;
  shadow_marks_.clear();
  frame_ = 0;
  // D24_UNORM_S8_UINT as a depth attachment that shaders sample (NativeXRenderer's DepthUnorm24Supported).
  VkFormatProperties p{};
  device.instance->fn.vkGetPhysicalDeviceFormatProperties(device.physical, VK_FORMAT_D24_UNORM_S8_UINT, &p);
  const VkFormatFeatureFlags needed =
      VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
  unorm24_ = (p.optimalTilingFeatures & needed) == needed;
  device.instance->fn.vkGetPhysicalDeviceFormatProperties(device.physical, VK_FORMAT_D32_SFLOAT_S8_UINT, &p);
  if (!unorm24_ && (p.optimalTilingFeatures & needed) != needed) {
    if (error) *error = "the device has neither D24_UNORM_S8_UINT nor D32_SFLOAT_S8_UINT depth targets";
    destroy();
    return false;
  }
  return true;
}

void Targets::free_image(TargetImage& image) {
  const auto& fn = device_->fn;
  if (image.attachment) fn.vkDestroyImageView(device_->handle, image.attachment, nullptr);
  if (image.sampled) fn.vkDestroyImageView(device_->handle, image.sampled, nullptr);
  image.attachment = image.sampled = VK_NULL_HANDLE;
  if (image.image.handle) allocator_->destroy(image.image);
}

namespace {

// The target goes out of the layer it is in, which keeps where its last use left it. Its own image is its image again.
void leave(Target& t) {
  if (!t.away) return;
  TargetPicture::Layer& l = t.away->layers[t.layer];
  l.use = {t.layout, t.stages, t.access};
  l.target = nullptr;
  t.away.reset();
  t.layer = 0;
  t.image = std::exchange(t.home.image, backend::Image());
  t.attachment = std::exchange(t.home.attachment, VK_NULL_HANDLE);
  t.sampled = std::exchange(t.home.sampled, VK_NULL_HANDLE);
  t.stencil = std::exchange(t.home.stencil, VK_NULL_HANDLE);
  t.layout = t.home.use.layout, t.stages = t.home.use.stages, t.access = t.home.use.access;
}

}  // namespace

void Targets::free_target(Target& t) {
  leave(t);
  const auto& fn = device_->fn;
  for (VkImageView* v : {&t.attachment, &t.sampled, &t.stencil, &t.other.attachment, &t.other.sampled}) {
    if (!*v) continue;
    if (view_gone_) view_gone_(*v);
    fn.vkDestroyImageView(device_->handle, *v, nullptr);
    *v = VK_NULL_HANDLE;
  }
  if (t.image.handle) allocator_->destroy(t.image);
  free_image(t.msaa);
  free_image(t.before);
  free_image(t.other);
}

void Targets::retire(bool wait_all) {
  size_t kept = 0;
  for (size_t i = 0; i < gone_.size(); ++i) {
    Gone& g = gone_[i];
    const bool done = g.queue->passed(g.point) || (wait_all && g.queue->wait(g.point));
    if (done || wait_all) {
      for (VkFramebuffer f : g.framebuffers) device_->fn.vkDestroyFramebuffer(device_->handle, f, nullptr);
      if (g.target) free_target(*g.target);
    } else {
      if (kept != i) gone_[kept] = std::move(g);
      ++kept;
    }
  }
  gone_.resize(kept);
}

void Targets::destroy() {
  ++generation_;
  if (!device_) return;
  retire(true);
  const auto& fn = device_->fn;
  for (auto& [k, f] : framebuffers_) fn.vkDestroyFramebuffer(device_->handle, f, nullptr);
  framebuffers_.clear();
  last_pass_ = LastPass();
  for (auto& [k, p] : passes_) fn.vkDestroyRenderPass(device_->handle, p, nullptr);
  passes_.clear();
  for (auto& [k, t] : targets_) {
    if (t) free_target(*t);
  }
  targets_.clear();
  device_ = nullptr;
  allocator_ = nullptr;
}

bool shadow_map_scale(double asked, uint32_t max_image_dimension, float render_scale, float& scale) {
  const double highest = max_image_dimension ? double(max_image_dimension) / 2048.0 : 1.0;
  const double shadow = std::min(asked, highest);
  if (!(shadow > double(render_scale))) return false;
  scale = float(shadow);
  return true;
}

void Targets::set_shadow_maps(bool scaled, uint32_t output_width, uint32_t output_height) {
  ++generation_;
  shadow_scaled_ = scaled;
  output_width_ = output_width;
  output_height_ = output_height;
}

bool Targets::is_shadow(const GuestSurface& s) const {
  return !shadow_marks_.empty() && shadow_marks_.count(key(s, TargetKind::kRender)) != 0;
}

bool data_surface(const GuestSurface& s) {
  return s && !s.depth && s.width == 256 && s.height == 32 && s.format() == uint32_t(ColorFormat::k16161616Float);
}

TargetKind Targets::kind_of(const GuestSurface& s, Binding binding) const {
  // NativeXRenderer's TargetFor (renderer.cpp, D92): the output's size is the profile's, the surface as bound (a tiled
  // pass's surface has the pass's size).
  const bool output_size = s && s.width == output_width_ && s.height == output_height_;
  if (!shadow_scaled_ || !s || !s.depth || output_size || binding == Binding::kWithColor) return TargetKind::kRender;
  return binding == Binding::kDepthOnly || is_shadow(s) ? TargetKind::kShadow : TargetKind::kRender;
}

TargetKind Targets::kind_for(const GuestSurface& s, Binding binding) {
  const TargetKind kind = kind_of(s, binding);
  if (kind == TargetKind::kShadow && binding == Binding::kDepthOnly) shadow_marks_.insert(key(s, TargetKind::kRender));
  return kind;
}

bool Targets::make(const GuestSurface& s, TargetKind kind, const Key& key, Target& t) {
  const VkFormat format = s.depth ? host_depth_format(key.format, unorm24_) : host_color_format(key.format);
  if (format == VK_FORMAT_UNDEFINED) return false;
  const RenderScale scale = kind == TargetKind::kFull     ? full_scale_
                            : kind == TargetKind::kShadow ? shadow_
                            : kind == TargetKind::kData   ? RenderScale()
                                                          : render_;
  t.width = scale.host_width(s.width);
  t.height = scale.host_height(s.height);
  t.guest_width = s.width;
  t.guest_height = s.height;
  t.guest_format = key.format;
  t.format = format;
  t.depth = s.depth;
  t.depth_float24 = s.depth && key.format == 1;
  t.kind = kind;
  t.scale = scale;
  t.created = frame_;
  Target::Home made;
  if (!make_image(t, made)) return false;
  t.image = made.image;
  t.attachment = made.attachment, t.sampled = made.sampled, t.stencil = made.stencil;
  char name[96];
  std::snprintf(name, sizeof(name), "bf %s %ux%u base %u format %u%s", s.depth ? "depth" : "color", s.width, s.height,
                key.base, key.format,
                kind == TargetKind::kFull     ? " full"
                : kind == TargetKind::kShadow ? " shadow"
                : kind == TargetKind::kData   ? " data"
                                              : "");
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(t.image.handle), name);
  return true;
}

bool Targets::make_image(const Target& t, Target::Home& out) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = t.format;
  info.extent = {t.width, t.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;  // one sample, whatever the surface has
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               (t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                        : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, out.image)) return false;
  const auto& fn = device_->fn;
  auto view = [&](VkImageAspectFlags aspects, VkImageView& made) {
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = out.image.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = t.format;
    v.subresourceRange = {aspects, 0, 1, 0, 1};
    return fn.vkCreateImageView(device_->handle, &v, nullptr, &made) == VK_SUCCESS;
  };
  bool ok = view(t.aspects(), out.attachment);
  if (t.depth) {
    ok = ok && view(VK_IMAGE_ASPECT_DEPTH_BIT, out.sampled) && view(VK_IMAGE_ASPECT_STENCIL_BIT, out.stencil);
  } else {
    ok = ok && view(VK_IMAGE_ASPECT_COLOR_BIT, out.sampled);
  }
  if (ok) return true;
  for (VkImageView v : {out.attachment, out.sampled, out.stencil}) {
    if (v) fn.vkDestroyImageView(device_->handle, v, nullptr);
  }
  allocator_->destroy(out.image);
  out = Target::Home();
  return false;
}

void Targets::enter(Target& t, const std::shared_ptr<TargetPicture>& picture, uint32_t layer) {
  if (!t.away) t.home.used = frame_;
  leave(t);
  t.home.image = t.image;
  t.home.attachment = t.attachment, t.home.sampled = t.sampled, t.home.stencil = t.stencil;
  t.home.use = {t.layout, t.stages, t.access};
  TargetPicture::Layer& l = picture->layers[layer];
  l.target = &t;
  t.away = picture;
  t.layer = layer;
  t.image = picture->image;
  t.attachment = l.attachment, t.sampled = l.sampled, t.stencil = l.stencil;
  t.layout = l.use.layout, t.stages = l.use.stages, t.access = l.use.access;
  ++t.moves;
  ++moves_;
}

bool Targets::come_home(Target& t) {
  if (!t.away) return true;
  if (!t.home.image.handle) {
    if (!make_image(t, t.home)) return false;
    device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(t.home.image.handle),
                  t.depth ? "bf depth, its own again" : "bf color, its own again");
  }
  leave(t);
  ++t.moves;
  ++moves_;
  return true;
}

void Targets::let_home_go(Target& t, backend::Queue& queue, uint64_t point) {
  if (!t.away || !t.home.image.handle) return;
  Gone g;
  g.target = std::make_unique<Target>();
  g.target->image = std::exchange(t.home.image, backend::Image());
  g.target->attachment = std::exchange(t.home.attachment, VK_NULL_HANDLE);
  g.target->sampled = std::exchange(t.home.sampled, VK_NULL_HANDLE);
  g.target->stencil = std::exchange(t.home.stencil, VK_NULL_HANDLE);
  t.home.use = ImageUse();
  take_framebuffers(*g.target, g.framebuffers);
  g.queue = &queue;
  g.point = point;
  gone_.push_back(std::move(g));
}

namespace {
constexpr uint64_t kRegularFrames = 60;  // a target that is older, and was drawn into just now, is one of every frame
constexpr uint64_t kAgainFrames = 30;    // so long after a change a new target may be one of these
}  // namespace

Target* Targets::get(const GuestSurface& s, TargetKind kind) {
  if (!s || !device_) return nullptr;
  if (s.width > 8192 || s.height > 8192) return nullptr;
  if (full_ && kind == TargetKind::kRender) kind = TargetKind::kFull;
  if (data_surface(s)) kind = TargetKind::kData;
  const Key k = key(s, kind);
  auto it = targets_.find(k);
  if (it != targets_.end()) {
    if (!it->second) return nullptr;  // a format with no host format, or no memory: as NativeXRenderer, not again
    it->second->last_used = frame_;
    return it->second.get();
  }
  std::unique_ptr<Target> t = std::make_unique<Target>();
  if (!make(s, kind, k, *t)) {
    targets_.emplace(k, nullptr);
    return nullptr;
  }
  ensure_msaa(*t);
  t->last_used = frame_;
  if (!regular_.empty()) {
    if (frame_ - regular_at_ > kAgainFrames) regular_.clear();
    t->again = regular_.contains(key(s, TargetKind::kRender));  // the full one of a surface stands for the same draws
  }
  Target* out = t.get();
  targets_.emplace(k, std::move(t));
  return out;
}

bool Targets::expect(const GuestSurface& s, TargetKind kind, VkFormat& format, uint32_t& samples) const {
  if (!s || !device_ || s.width > 8192 || s.height > 8192) return false;
  if (full_ && kind == TargetKind::kRender) kind = TargetKind::kFull;
  if (data_surface(s)) kind = TargetKind::kData;
  const Key k = key(s, kind);
  const auto it = targets_.find(k);
  if (it != targets_.end()) {
    if (!it->second) return false;
    format = it->second->format;
    samples = it->second->msaa ? it->second->msaa_samples : 1;
    return true;
  }
  format = s.depth ? host_depth_format(k.format, unorm24_) : host_color_format(k.format);
  samples = twin_samples(kind, s.width, s.height);
  return format != VK_FORMAT_UNDEFINED;
}

namespace {

// The layout, stages and access of a use of a target's image (depth: a depth target's).
void use_state(TargetUse use, bool depth, VkImageLayout& layout, VkPipelineStageFlags& stages,
               VkAccessFlags& access) {
  switch (use) {
    case TargetUse::kAttachment:
      if (depth) {
        layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
      } else {
        layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      }
      break;
    case TargetUse::kSampled:
      layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      access = VK_ACCESS_SHADER_READ_BIT;
      break;
    case TargetUse::kTransferSource:
      layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access = VK_ACCESS_TRANSFER_READ_BIT;
      break;
    case TargetUse::kInPlace:
      layout = VK_IMAGE_LAYOUT_GENERAL;
      stages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      access = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      break;
    default:
      layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      access = VK_ACCESS_TRANSFER_WRITE_BIT;
      break;
  }
}

// Records the barrier from an image's last use to the next, when one is needed, and keeps the new use.
void barrier(const backend::Device& device, VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspects,
             uint32_t layer, VkImageLayout& last_layout, VkPipelineStageFlags& last_stages, VkAccessFlags& last_access,
             VkImageLayout layout, VkPipelineStageFlags stages, VkAccessFlags access, Barriers* together) {
  constexpr VkAccessFlags kWrites = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                    VK_ACCESS_SHADER_WRITE_BIT;
  // Two reads in the same layout need nothing between them. Anything else does: a new layout, a write after a
  // read, or anything after a write.
  if (last_layout == layout && !(last_access & kWrites) && !(access & kWrites)) {
    last_stages |= stages;
    last_access |= access;
    return;
  }
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = last_access & kWrites;
  b.dstAccessMask = access;
  b.oldLayout = last_layout;  // UNDEFINED the first time: the contents are not kept
  b.newLayout = layout;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, 1, layer, 1};
  if (together) {
    together->add(b, last_stages, stages);
  } else {
    device.fn.vkCmdPipelineBarrier(cmd, last_stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  }
  last_layout = layout;
  last_stages = stages;
  last_access = access;
}

// NativeXRenderer's float colour targets (DiligentCore's COMPONENT_TYPE_FLOAT among targets.h's host formats).
bool float_format(VkFormat f) {
  return f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_R16G16_SFLOAT || f == VK_FORMAT_R32_SFLOAT ||
         f == VK_FORMAT_R32G32_SFLOAT;
}

}  // namespace

uint32_t msaa_samples_of(int32_t value) { return value >= 4 ? 4 : value >= 2 ? 2 : 1; }

void Targets::use(VkCommandBuffer cmd, Target& t, TargetUse use, Barriers* together) {
  if (t.waiting) clear_now(cmd, t);
  if (t.away && use != TargetUse::kSampled && t.away->layers[t.layer].given && !shown_written_++) {
    backend::log(1, "a target of %ux%u is taken for something else while a texture shows its picture", t.width,
                 t.height);
  }
  VkImageLayout layout;
  VkPipelineStageFlags stages;
  VkAccessFlags access;
  use_state(use, t.depth, layout, stages, access);
  barrier(*device_, cmd, t.image.handle, t.aspects(), t.layer, t.layout, t.stages, t.access, layout, stages, access,
          together);
}

void Targets::use(VkCommandBuffer cmd, const Target& t, TargetImage& image, TargetUse use, Barriers* together) {
  if (!image) return;
  VkImageLayout layout;
  VkPipelineStageFlags stages;
  VkAccessFlags access;
  use_state(use, t.depth && &image == &t.msaa, layout, stages, access);
  const VkImageAspectFlags aspects = &image == &t.msaa ? t.aspects() : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT);
  barrier(*device_, cmd, image.image.handle, aspects, 0, image.layout, image.stages, image.access, layout, stages,
          access, together);
}

void Targets::set_msaa(const MsaaConfig& config, Blitter* blitter) {
  ++generation_;
  msaa_ = config;
  msaa_.samples = msaa_samples_of(int32_t(config.samples));
  blitter_ = blitter;
  if (!blitter_) msaa_.samples = 1;
}

uint32_t Targets::twin_samples(TargetKind kind, uint32_t guest_width, uint32_t guest_height) const {
  const bool eligible =
      kind == TargetKind::kRender && guest_width == msaa_.output_width && guest_height == msaa_.output_height;
  return eligible ? msaa_.samples : 1;
}

void Targets::ensure_msaa(Target& t) {
  // EnsureMsaa: a target of the output's size, not a full one and not a shadow map. Decided when the target is made and
  // when the setting changes (change_msaa).
  const uint32_t want = twin_samples(t.kind, t.guest_width, t.guest_height);
  t.msaa_samples = want;
  t.msaa_stale = t.single_stale = t.msaa_delta = false;
  if (want <= 1) return;
  const VkSampleCountFlagBits samples = want == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_2_BIT;
  const VkImageUsageFlags usage =
      VK_IMAGE_USAGE_SAMPLED_BIT |
      (t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  VkImageFormatProperties properties{};
  const VkResult supported = device_->instance->fn.vkGetPhysicalDeviceImageFormatProperties(
      device_->physical, t.format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties);
  if (supported != VK_SUCCESS || !(properties.sampleCounts & samples)) {
    ++msaa_stats_.unsupported;
    backend::log(1, "MSAA: %u samples are not supported for a %s target's format (%d); drawn without", want,
                 t.depth ? "depth" : "color", int(t.format));
    return;
  }
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = t.format;
  info.extent = {t.width, t.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = samples;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, t.msaa.image)) {
    backend::log(2, "MSAA: could not make the twin of a %ux%u %s target", t.guest_width, t.guest_height,
                 t.depth ? "depth" : "color");
    return;
  }
  const auto& fn = device_->fn;
  auto view = [&](VkImageAspectFlags aspects, VkImageView& out) {
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = t.msaa.image.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = t.format;
    v.subresourceRange = {aspects, 0, 1, 0, 1};
    return fn.vkCreateImageView(device_->handle, &v, nullptr, &out) == VK_SUCCESS;
  };
  if (!view(t.aspects(), t.msaa.attachment) ||
      !view(t.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, t.msaa.sampled)) {
    free_image(t.msaa);
    return;
  }
  t.msaa_stale = true;  // what the target holds is in its image
  ++msaa_stats_.twins;
  char name[96];
  std::snprintf(name, sizeof(name), "bf %s %ux%u format %u MSAA %u", t.depth ? "depth" : "color", t.guest_width,
                t.guest_height, t.guest_format, want);
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(t.msaa.image.handle), name);
  backend::log(0, "MSAA: %s (%ux%u, %u samples)", name, t.width, t.height, want);
}

void Targets::msaa_settle(VkCommandBuffer cmd) {
  for (auto& [k, t] : targets_) msaa_down(cmd, t.get());
}

void Targets::change_msaa(uint32_t samples, backend::Queue& queue, uint64_t point) {
  ++generation_;
  msaa_.samples = blitter_ ? msaa_samples_of(int32_t(samples)) : 1;
  for (auto& [k, t] : targets_) {
    if (!t || t->msaa_samples == twin_samples(t->kind, t->guest_width, t->guest_height)) continue;
    if (t->msaa || t->before) {
      Gone g;
      g.target = std::make_unique<Target>();
      g.target->msaa = std::exchange(t->msaa, TargetImage());
      g.target->before = std::exchange(t->before, TargetImage());
      take_framebuffers(*g.target, g.framebuffers);
      g.queue = &queue;
      g.point = point;
      gone_.push_back(std::move(g));
    }
    ensure_msaa(*t);
  }
}

void Targets::msaa_down(VkCommandBuffer cmd, Target* t) {
  // MsaaDown: the image brought up to date from the twin, the colour's samples averaged, the depth's first taken.
  if (!t || !t->msaa || !t->single_stale) return;
  t->single_stale = false;
  use(cmd, *t, t->msaa, TargetUse::kSampled);
  use(cmd, *t, TargetUse::kAttachment);
  const BlitRect all{0, 0, t->width, t->height};
  BlitOptions options;
  options.samples = t->msaa_samples;
  const BlitTarget image{t->attachment, t->format, t->width, t->height, VK_SAMPLE_COUNT_1_BIT};
  blitter_->copy(cmd, t->depth ? BlitSource::kDepthMsaaToDepth : BlitSource::kColorMsaa, t->msaa.sampled,
                 VK_NULL_HANDLE, all, image, all, options);
  ++msaa_stats_.downs;
}

void Targets::msaa_up(VkCommandBuffer cmd, Target* t) {
  // MsaaUp: the twin brought up to date from the image, every sample of a pixel alike; or, after a write kept
  // `before`, the image's change added to each sample.
  if (!t || !t->msaa || !t->msaa_stale) return;
  t->msaa_stale = false;
  const BlitRect all{0, 0, t->width, t->height};
  const BlitTarget twin{t->msaa.attachment, t->format, t->width, t->height,
                        t->msaa_samples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_2_BIT};
  use(cmd, *t, TargetUse::kSampled);
  if (t->msaa_delta && t->before) {
    use(cmd, *t, t->before, TargetUse::kSampled);
    use(cmd, *t, t->msaa, TargetUse::kAttachment);
    BlitOptions options;
    options.before = t->before.sampled;
    blitter_->copy(cmd, BlitSource::kColorDelta, t->sampled, VK_NULL_HANDLE, all, twin, all, options);
    ++msaa_stats_.deltas;
  } else {
    use(cmd, *t, t->msaa, TargetUse::kAttachment);
    blitter_->copy(cmd, t->depth ? BlitSource::kDepthToDepth : BlitSource::kColor, t->sampled, VK_NULL_HANDLE, all,
                   twin, all);
  }
  t->msaa_delta = false;
  ++msaa_stats_.ups;
}

void Targets::msaa_read(VkCommandBuffer cmd, Target* t) { msaa_down(cmd, t); }

void Targets::msaa_write(VkCommandBuffer cmd, Target* t) {
  if (!t || !t->msaa) return;
  msaa_down(cmd, t);
  // The first write since the twin and the image were alike, of a float colour target: the image kept as it is, for
  // the twin to take the change alone.
  if (!t->msaa_stale && !t->depth && float_format(t->format)) {
    if (!t->before) {
      VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = t->format;
      info.extent = {t->width, t->height, 1};
      info.mipLevels = 1;
      info.arrayLayers = 1;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (allocator_->make_image(info, backend::MemoryUse::kDevice, t->before.image)) {
        VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        v.image = t->before.image.handle;
        v.viewType = VK_IMAGE_VIEW_TYPE_2D;
        v.format = t->format;
        v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (device_->fn.vkCreateImageView(device_->handle, &v, nullptr, &t->before.sampled) != VK_SUCCESS) {
          free_image(t->before);
        }
      }
    }
    if (t->before) {
      use(cmd, *t, TargetUse::kTransferSource);
      use(cmd, *t, t->before, TargetUse::kTransferDestination);
      VkImageCopy region{};
      region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.extent = {t->width, t->height, 1};
      device_->fn.vkCmdCopyImage(cmd, t->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->before.image.handle,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      t->msaa_delta = true;
      ++msaa_stats_.befores;
    }
  }
  t->msaa_stale = true;
}

bool Targets::msaa_draw_needs_copy(const Target* t, bool multisampled) {
  if (!t || !t->msaa) return false;
  return multisampled ? t->msaa_stale : t->single_stale;
}

bool Targets::msaa_draw_view(VkCommandBuffer cmd, Target* t, bool multisampled, bool writes) {
  if (!t || !t->msaa) return false;
  const bool copy = msaa_draw_needs_copy(t, multisampled);
  if (multisampled) {
    msaa_up(cmd, t);
    if (writes) t->single_stale = true;
  } else {
    msaa_down(cmd, t);
    if (writes) t->msaa_stale = true;
  }
  return copy;
}

void Targets::msaa_cleared(Target& t, bool whole, bool depth_cleared) {
  // ClearColorRect and ClearDepthStencilRect: a whole target cleared makes both alike (a depth target's only when its
  // depth was cleared: the stencil is not carried); a part leaves the flags as they were.
  if (!t.msaa || !whole) return;
  if (!t.depth) {
    t.msaa_stale = t.single_stale = t.msaa_delta = false;
  } else if (depth_cleared) {
    t.msaa_stale = t.single_stale = false;
  }
}

bool Targets::pass_size(Target* const colors[4], Target* depth, uint32_t& width, uint32_t& height) {
  width = height = 0;
  bool any = false;
  auto take = [&](const Target* t) {
    if (!t) return;
    width = any ? (t->width < width ? t->width : width) : t->width;
    height = any ? (t->height < height ? t->height : height) : t->height;
    any = true;
  };
  for (int i = 0; i < 4; ++i) take(colors[i]);
  take(depth);
  return any;
}

VkRenderPass Targets::render_pass(const VkFormat formats[5], uint32_t samples, bool in_place, uint32_t clears) {
  const VkSampleCountFlagBits sample_bits =
      samples == 4 ? VK_SAMPLE_COUNT_4_BIT : samples == 2 ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
  PassKey pk{};
  for (int i = 0; i < 5; ++i) pk.formats[i] = formats[i];
  pk.samples = uint32_t(sample_bits);
  pk.in_place = in_place;
  pk.clears = clears;
  const auto found = passes_.find(pk);
  if (found != passes_.end()) return found->second;

  const VkImageLayout color_layout = in_place ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentDescription attachments[5];
  VkAttachmentReference color_refs[4];
  VkAttachmentReference depth_ref{};
  uint32_t count = 0;
  uint32_t color_count = 0;  // the last bound color slot ends the list, so that fragment output n reaches slot n
  for (uint32_t i = 0; i < 4; ++i) {
    color_refs[i] = {VK_ATTACHMENT_UNUSED, color_layout};
    if (formats[i] == VK_FORMAT_UNDEFINED) continue;
    VkAttachmentDescription& a = attachments[count];
    a = {};
    a.format = formats[i];
    a.samples = sample_bits;
    a.loadOp = clears >> i & 1        ? VK_ATTACHMENT_LOAD_OP_CLEAR
               : clears & kDropColors ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                      : VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = color_layout;
    color_refs[i].attachment = count++;
    color_count = i + 1;
  }
  const bool depth = formats[4] != VK_FORMAT_UNDEFINED;
  if (depth) {
    VkAttachmentDescription& a = attachments[count];
    a = {};
    a.format = formats[4];
    a.samples = sample_bits;
    a.loadOp = clears & kClearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    a.stencilLoadOp = clears & kClearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_ref = {count++, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  }
  if (!count) return VK_NULL_HANDLE;
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = color_count;
  subpass.pColorAttachments = color_count ? color_refs : nullptr;
  subpass.inputAttachmentCount = in_place ? 1 : 0;  // no barrier within the pass: each pixel is read before it is written
  subpass.pInputAttachments = in_place ? color_refs : nullptr;
  subpass.pDepthStencilAttachment = depth ? &depth_ref : nullptr;
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = count;
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  VkRenderPass made = VK_NULL_HANDLE;
  if (device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
  passes_.emplace(pk, made);
  return made;
}

Targets::Pass Targets::pass(Target* const colors[4], Target* depth, uint32_t samples) {
  LastPass& last = last_pass_;
  if (last.generation == generation_ && last.moves == moves_ && last.samples == samples && last.targets[4] == depth &&
      !std::memcmp(last.targets, colors, 4 * sizeof(Target*))) {
    return last.pass;
  }
  Pass out;
  if (!pass_size(colors, depth, out.width, out.height)) return out;
  const bool twins = samples > 1;
  VkFormat formats[5];
  for (int i = 0; i < 5; ++i) {
    const Target* t = i < 4 ? colors[i] : depth;
    if (t && twins && (!t->msaa || t->msaa_samples != samples)) return out;
    formats[i] = t ? t->format : VK_FORMAT_UNDEFINED;
  }
  out.pass = render_pass(formats, samples);
  if (!out.pass) return Pass{};
  FramebufferKey fk{};
  fk.pass = out.pass;
  uint32_t count = 0;
  for (int i = 0; i < 4; ++i) {
    if (colors[i]) fk.views[count++] = twins ? colors[i]->msaa.attachment : colors[i]->attachment;
  }
  if (depth) fk.views[count++] = twins ? depth->msaa.attachment : depth->attachment;
  fk.width = out.width;
  fk.height = out.height;
  out.framebuffer = framebuffer(fk, count);
  if (!out.framebuffer) return Pass{};
  std::memcpy(last.targets, colors, 4 * sizeof(Target*));
  last.targets[4] = depth;
  last.samples = samples;
  last.generation = generation_;
  last.moves = moves_;
  last.pass = out;
  return out;
}

bool Targets::clear_later(Target& t, VkImageAspectFlags parts, const VkClearValue& value) {
  if (!clear_later_ || t.msaa) return false;
  if (!t.depth) {
    t.cleared_to = value;
  } else {
    if (parts & VK_IMAGE_ASPECT_DEPTH_BIT) t.cleared_to.depthStencil.depth = value.depthStencil.depth;
    if (parts & VK_IMAGE_ASPECT_STENCIL_BIT) t.cleared_to.depthStencil.stencil = value.depthStencil.stencil;
  }
  t.waiting |= parts;
  waiting_ = true;
  return true;
}

bool Targets::take_clears(Target* const targets[5], const Pass& pass, PassClears& out) {
  uint32_t parts = 0;
  VkFormat formats[5];
  for (uint32_t i = 0; i < 5; ++i) {
    const Target* const t = targets[i];
    formats[i] = t ? t->format : VK_FORMAT_UNDEFINED;
    // Beside a smaller target the pass would leave a part of it.
    if (!t || !t->waiting || t->width != pass.width || t->height != pass.height) continue;
    if (i < 4) parts |= 1u << i;
    if (t->waiting & VK_IMAGE_ASPECT_DEPTH_BIT) parts |= kClearDepth;
    if (t->waiting & VK_IMAGE_ASPECT_STENCIL_BIT) parts |= kClearStencil;
  }
  if (!parts) return false;
  out.pass = render_pass(formats, 1, false, parts);
  if (!out.pass) return false;
  out.count = 0;
  for (uint32_t i = 0; i < 5; ++i) {
    Target* const t = targets[i];
    if (!t) continue;
    out.values[out.count++] = t->cleared_to;
    if (!(parts & (i < 4 ? 1u << i : kClearDepth | kClearStencil))) continue;
    t->waiting = 0;
    ++clear_stats_.with_draws;
  }
  return true;
}

void Targets::clear_now(VkCommandBuffer cmd, Target& t) {
  Target* of[5] = {};
  of[t.depth ? 4 : 0] = &t;
  const Pass alone = pass(of, of[4]);
  PassClears clears;
  if (!alone.framebuffer || !take_clears(of, alone, clears)) {
    t.waiting = 0;  // no memory for a pass
    return;
  }
  --clear_stats_.with_draws;
  ++clear_stats_.alone;
  use(cmd, t, TargetUse::kAttachment);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = clears.pass;
  begin.framebuffer = alone.framebuffer;
  begin.renderArea.extent = {alone.width, alone.height};
  begin.clearValueCount = clears.count;
  begin.pClearValues = clears.values;
  device_->fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  device_->fn.vkCmdEndRenderPass(cmd);
}

void Targets::clear_waiting(VkCommandBuffer cmd) {
  if (!waiting_) return;
  waiting_ = false;
  for (const auto& [k, t] : targets_) {
    if (t && t->waiting) clear_now(cmd, *t);
  }
}

Targets::Pass Targets::pass_in_place(Target& color) {
  Pass out;
  const VkFormat formats[5] = {color.format};
  out.pass = render_pass(formats, 1, true);
  if (!out.pass) return Pass{};
  out.width = color.width;
  out.height = color.height;
  FramebufferKey fk{};
  fk.pass = out.pass;
  fk.views[0] = color.attachment;
  fk.width = out.width;
  fk.height = out.height;
  out.framebuffer = framebuffer(fk, 1);
  return out.framebuffer ? out : Pass{};
}

void Targets::change_places(Target& t) {
  if (!t.other) return;
  std::swap(t.image, t.other.image);
  std::swap(t.attachment, t.other.attachment);
  std::swap(t.sampled, t.other.sampled);
  std::swap(t.layout, t.other.layout);
  std::swap(t.stages, t.other.stages);
  std::swap(t.access, t.other.access);
  ++t.moves;
  ++moves_;
}

bool Targets::other_image(Target& t) {
  if (!other_images_ || t.depth || t.msaa || t.away || t.waiting) return false;
  if (!t.other) {
    if (frame_ < beside_wait_) return false;
    // It only saves time, so the card must have room for it and some more, as for a texture's pictures (Given::make).
    const uint64_t bytes = uint64_t(t.width) * t.height * (float_format(t.format) ? 8 : 4);
    const CardRoom::Word word = room_.room(bytes, beside_spare_);
    if (word == CardRoom::Word::kLater) return false;  // the next pass asks again
    Target::Home made;
    if (word == CardRoom::Word::kNone || !make_image(t, made)) {
      beside_wait_ = frame_ + kBesideWait;
      return false;
    }
    t.other.image = made.image;
    t.other.attachment = made.attachment, t.other.sampled = made.sampled;
    t.other.layout = made.use.layout, t.other.stages = made.use.stages, t.other.access = made.use.access;
    device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(t.other.image.handle), "bf color, the other one of a target");
  }
  t.other_used = frame_;
  return true;
}

bool Targets::pass_beside(VkCommandBuffer cmd, Target& t, VkImageView& before, Pass& out) {
  if (!beside_ || !other_image(t)) return false;
  const VkFormat formats[5] = {t.format};
  out = Pass{};
  out.pass = render_pass(formats, 1, false, kDropColors);
  out.width = t.width;
  out.height = t.height;
  FramebufferKey fk{};
  fk.pass = out.pass;
  fk.views[0] = t.other.attachment;
  fk.width = t.width;
  fk.height = t.height;
  out.framebuffer = out.pass ? framebuffer(fk, 1) : VK_NULL_HANDLE;
  if (!out.framebuffer) return false;
  Barriers together(*device_, cmd);
  use(cmd, t, TargetUse::kSampled, &together);
  change_places(t);
  use(cmd, t, TargetUse::kAttachment, &together);
  before = t.other.sampled;
  return true;
}

void Targets::let_other_go(Target& t, backend::Queue& queue, uint64_t point) {
  if (!t.other) return;
  Gone g;
  g.target = std::make_unique<Target>();
  g.target->other = std::exchange(t.other, TargetImage());
  take_framebuffers(*g.target, g.framebuffers);
  g.queue = &queue;
  g.point = point;
  gone_.push_back(std::move(g));
}

VkFramebuffer Targets::framebuffer(const FramebufferKey& key, uint32_t views) {
  const auto found = framebuffers_.find(key);
  if (found != framebuffers_.end()) return found->second;
  VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  info.renderPass = key.pass;
  info.attachmentCount = views;
  info.pAttachments = key.views;
  info.width = key.width;
  info.height = key.height;
  info.layers = 1;
  VkFramebuffer made = VK_NULL_HANDLE;
  if (device_->fn.vkCreateFramebuffer(device_->handle, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
  framebuffers_.emplace(key, made);
  return made;
}

uint32_t Targets::end_frame(uint64_t unused_frames, backend::Queue& queue, uint64_t point) {
  retire(false);
  // The other images of targets go when no pass asked for them lately, or when the card has no more room.
  ++frame_;
  const bool over = beside_ && room_.over(frame_, kBesideLook);
  if (over) beside_wait_ = frame_ + kBesideWait;
  if (over || frame_ % kBesideLook == 0) {
    uint32_t gone = 0;
    for (auto& [k, t] : targets_) {
      if (t && t->other && (over || t->other_used + kBesideIdle < frame_)) let_other_go(*t, queue, point), ++gone;
    }
    if (over && gone)
      backend::log(0, "the card is full, %llu MB in use of the %llu the system lets us have: %u second images of targets go back (frame %llu)",
                   (unsigned long long)(room_.said().used >> 20), (unsigned long long)(room_.said().budget >> 20), gone, (unsigned long long)frame_);
  }
  if (frame_ % 600 != 0) return 0;
  uint32_t count = 0;
  for (auto it = targets_.begin(); it != targets_.end();) {
    Target* t = it->second.get();
    if (!t || t->last_used + unused_frames >= frame_) {
      ++it;
      continue;
    }
    it = let_go(it, queue, point);
    ++count;
  }
  return count;
}

void Targets::expect_again() {
  regular_.clear();
  regular_at_ = frame_;
  for (const auto& [k, t] : targets_) {
    if (!t || (k.kind != TargetKind::kRender && k.kind != TargetKind::kFull)) continue;
    if (t->last_used + 2 < frame_ || !(t->again || t->created + kRegularFrames < frame_)) continue;
    Key as = k;
    as.kind = TargetKind::kRender;
    regular_.insert(as);
  }
}

uint32_t Targets::drop(TargetKind kind, backend::Queue& queue, uint64_t point) {
  uint32_t count = 0;
  for (auto it = targets_.begin(); it != targets_.end();) {
    if (it->first.kind != kind || !it->second) {
      ++it;
      continue;
    }
    it = let_go(it, queue, point);
    ++count;
  }
  return count;
}

void Targets::take_framebuffers(const Target& t, std::vector<VkFramebuffer>& out) {
  take_framebuffers(std::vector<VkImageView>{t.attachment, t.msaa.attachment, t.other.attachment}, out);
}

void Targets::take_framebuffers(const std::vector<VkImageView>& views, std::vector<VkFramebuffer>& out) {
  last_pass_ = LastPass();
  for (auto f = framebuffers_.begin(); f != framebuffers_.end();) {
    bool holds = false;
    for (VkImageView v : f->first.views) {
      holds |= v != VK_NULL_HANDLE && std::find(views.begin(), views.end(), v) != views.end();
    }
    if (holds) {
      out.push_back(f->second);
      f = framebuffers_.erase(f);
    } else {
      ++f;
    }
  }
}

std::map<Targets::Key, std::unique_ptr<Target>>::iterator Targets::let_go(
    std::map<Key, std::unique_ptr<Target>>::iterator it, backend::Queue& queue, uint64_t point) {
  ++generation_;
  Gone g;
  g.queue = &queue;
  g.point = point;
  leave(*it->second);
  take_framebuffers(*it->second, g.framebuffers);  // they go with it
  g.target = std::move(it->second);
  gone_.push_back(std::move(g));
  return targets_.erase(it);
}

}  // namespace bf::render::draw
