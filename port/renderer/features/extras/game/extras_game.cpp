// The features of task T-0214 in the game. extras_game.h says what it does.
#include "extras_game.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>

#include "../../../backend/pool.h"
#include "../../../draw/src/session.h"
#include "../../../resources/src/fetch.h"
#include "../../api/api.h"
#include "../../api/gpu_parts.h"
#include "../../game/frame.h"
#include "../../motion/game/moves_game.h"
#include "../mesh.h"
#include "../overlay.h"
#include "../patcher.h"
#include "../scope.h"
#include "../skin.h"

// In the program Reborn's settings are the layer's own; beside NativeXRenderer they are its variables of the same names.
REXCVAR_DECLARE(bool, native_x_renderer_hd_textures);
REXCVAR_DECLARE(bool, native_x_renderer_upscale_when_shown);
REXCVAR_DECLARE(bool, native_x_renderer_upscale_async);

namespace {

namespace api = bf::render::api;
namespace backend = bf::render::backend;
namespace extras = bf::render::features::extras;
namespace features = bf::render::features;
using bf::render::draw::DrawEdit;
using bf::render::draw::DrawHook;
using bf::render::draw::DrawHookInfo;
using bf::render::draw::DrawResult;
using bf::render::draw::GuestSurface;
using bf::render::draw::HostSession;
using bf::render::draw::HostTextures;
using bf::render::draw::Target;
using bf::render::draw::Targets;
using bf::render::draw::TargetUse;

// Whether a part of the feature is on: BF_FEATURES_EXTRAS names the parts, separated by commas (0 or off: none).
// Unset, every part is on in the program and none in a check build beside NativeXRenderer.
bool wanted(const char* name) {
  const char* v = std::getenv("BF_FEATURES_EXTRAS");
  if (!v || !*v) {
#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
    return false;
#else
    return true;
#endif
  }
  const size_t n = std::strlen(name);
  for (const char* p = v; *p;) {
    const char* end = std::strchr(p, ',');
    const size_t len = end ? size_t(end - p) : std::strlen(p);
    if (len == n && std::strncmp(p, name, n) == 0) return true;
    if (!end) break;
    p = end + 1;
  }
  return false;
}

void line(FILE* out, const char* name, unsigned long long value) {
  std::fprintf(out, "feature extras\t%s\t%llu\n", name, value);
}

float env_float(const char* name, float otherwise) {
  const char* v = std::getenv(name);
  return v && *v ? float(std::atof(v)) : otherwise;
}

// NativeXRenderer's Micros(): the steady clock in microseconds since its epoch.
double steady_micros() {
  return double(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
}
// A host target as the scope's passes take it, and its last use given back to the session's targets after them.
extras::Image image_of(const bf::render::draw::Target& t) {
  extras::Image i;
  i.image = t.image.handle;
  i.attachment = t.depth ? VK_NULL_HANDLE : t.attachment;
  i.sampled = t.sampled;
  i.format = t.format;
  i.aspects = t.aspects();
  i.width = t.width, i.height = t.height;
  i.layout = t.layout, i.stages = t.stages, i.access = t.access;
  return i;
}
void give_back(bf::render::draw::Target& t, const extras::Image& i) {
  t.layout = i.layout, t.stages = i.stages, t.access = i.access;
}

// The formats of the pictures that the passes draw over: the scene's half floats, and the finished picture's.
constexpr VkFormat kPictures[] = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM};

// What the sky's features say of the frame (bf_features_extras_set_sky).
float g_dark = 0.0f, g_wet = 0.0f;

// ---- The textures: the patcher, the upscalers and the HD pack (rows 23, 42 and 43) ----

// The HD pack (D149): the pack of native_x_renderer_hd_pack, opened once, when native_x_renderer_hd_textures is first
// on (HdPackOpen), and kept for the session. The prepare worker reads it too.
std::atomic<extras::HdPack*> g_hd_pack{nullptr};
bool g_hd_pack_tried = false, g_hd_pack_failed = false;
extras::HdPack* hd_pack() { return g_hd_pack.load(std::memory_order_acquire); }
void open_hd_pack() {
  if (g_hd_pack_tried) return;
  g_hd_pack_tried = true;
  const std::string path = rex::cvar::GetFlagByName("native_x_renderer_hd_pack");
  if (path.empty()) return;
  auto* pack = new extras::HdPack;
  if (pack->open(path)) {
    g_hd_pack.store(pack, std::memory_order_release);
  } else {
    delete pack;
    g_hd_pack_failed = true;
  }
}

// Row 42: PrepareTexturePictures's list as the API keeps it (N13). The count is read with no lock.
uint32_t api_variants(std::vector<uint32_t>* out) {
  if (!out) return api::set_versions().texture_pictures;
  api::TexturePictureVariants v = api::texture_picture_variants();
  *out = std::move(v.variants);
  return v.generation;
}

// What Reborn set, for the patcher.
extras::TextureInputs api_inputs() {
  const api::Textures t = api::textures();
  extras::TextureInputs in;
  in.patcher = t.patcher;
  in.upscaler = t.upscaler;
  in.upscaler_rgba = t.upscaler_rgba;
  in.upscaler_image = t.upscaler_image;
  in.upscaled_on = t.upscaled_on;
  in.repatch_count = t.repatch_count;
  in.upscale_when_shown = REXCVAR_GET(native_x_renderer_upscale_when_shown);
  in.upscale_async = REXCVAR_GET(native_x_renderer_upscale_async);
  in.variants = &api_variants;
  in.set_variant = &api::set_texture_patch_variant;
  in.hd_textures = REXCVAR_GET(native_x_renderer_hd_textures);
  in.hd_pack = &hd_pack;
  return in;
}

// The session as the patcher needs it: the reload of a texture, and images of its own. A few are made in a match, each
// once for its data, with a command buffer of their own.
class SessionTextures final : public extras::TextureHost {
 public:
  explicit SessionTextures(HostSession* session) : session_(session) {}

  bool create() { return pool_.create(session_->device(), session_->device().graphics); }

  bool reload(const bf::resources::TextureKey& key) override {
    HostTextures* textures = session_->draws().textures();
    return textures && textures->reload(key);
  }

  VkImageView make(VkFormat format, uint32_t width, uint32_t height,
                   const std::vector<std::vector<uint8_t>>& levels) override {
    collect();
    backend::Device& device = session_->device();
    backend::Allocator& allocator = session_->allocator();
    if (levels.empty() || !width || !height) return VK_NULL_HANDLE;
    // R8 and RGBA8 in texels; the HD pack's BC1 and BC3 in 4 x 4 blocks of 8 and 16 bytes.
    const bool bc1 = format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK, bc3 = format == VK_FORMAT_BC3_UNORM_BLOCK;
    const uint32_t texel = format == VK_FORMAT_R8_UNORM ? 1 : 4;
    auto level_size = [&](uint32_t lw, uint32_t lh) {
      if (bc1 || bc3) return size_t((lw + 3) / 4) * ((lh + 3) / 4) * (bc1 ? 8 : 16);
      return size_t(lw) * lh * texel;
    };
    VkDeviceSize total = 0;
    std::vector<VkDeviceSize> offsets;
    uint32_t w = width, h = height;
    for (const std::vector<uint8_t>& level : levels) {
      if (level.size() != level_size(w, h)) return VK_NULL_HANDLE;
      offsets.push_back(total);
      total += (VkDeviceSize(level.size()) + 15) & ~VkDeviceSize(15);
      w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    backend::Buffer staging;
    if (!allocator.make_buffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, staging)) {
      return VK_NULL_HANDLE;
    }
    for (size_t i = 0; i < levels.size(); ++i) std::memcpy(staging.data() + offsets[i], levels[i].data(), levels[i].size());
    allocator.flush(staging.memory);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = uint32_t(levels.size());
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Own own;
    if (!allocator.make_image(info, backend::MemoryUse::kDevice, own.image)) {
      allocator.destroy(staging);
      return VK_NULL_HANDLE;
    }
    VkCommandBuffer cmd = pool_.begin();
    if (cmd == VK_NULL_HANDLE) {
      allocator.destroy(staging);
      allocator.destroy(own.image);
      return VK_NULL_HANDLE;
    }
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(levels.size()), 0, 1};
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = own.image.handle;
    b.subresourceRange = range;
    device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &b);
    std::vector<VkBufferImageCopy> regions(levels.size());
    w = width, h = height;
    for (size_t i = 0; i < levels.size(); ++i) {
      VkBufferImageCopy& r = regions[i];
      r = {};
      r.bufferOffset = offsets[i];
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(i), 0, 1};
      r.imageExtent = {w, h, 1};
      w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    device.fn.vkCmdCopyBufferToImage(cmd, staging.handle, own.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     uint32_t(regions.size()), regions.data());
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                   nullptr, 0, nullptr, 1, &b);
    // No wait: the draws that read the image are submitted later on the same queue, and the barrier above orders them
    // after the copy. The staging buffer goes when the queue passed the copy.
    const uint64_t point = pool_.submit(cmd);
    if (!point) {
      allocator.destroy(staging);
      allocator.destroy(own.image);
      return VK_NULL_HANDLE;
    }
    staging_.push_back({staging, point});
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = own.image.handle;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    view.format = format;
    view.subresourceRange = range;
    if (device.fn.vkCreateImageView(device.handle, &view, nullptr, &own.view) != VK_SUCCESS) {
      retired_.push_back({own, point});
      return VK_NULL_HANDLE;
    }
    ++made_;
    bytes_ += total;
    own.picture = {own.image.handle, format, width, height, uint32_t(levels.size()), made_, false};
    images_[own.view] = own;
    return own.view;
  }

  void free(VkImageView view, uint64_t point) override {
    auto it = images_.find(view);
    if (it == images_.end()) return;
    retired_.push_back({it->second, point});
    images_.erase(it);
    collect();
  }

  bool picture(VkImageView view, BfExtrasPicture& out) const {
    const auto it = images_.find(view);
    if (it == images_.end()) return false;
    out = it->second.picture;
    return true;
  }

  uint64_t mark() override { return session_->device().graphics.mark(); }

  bool block_compression() const override { return session_->device().features.texture_compression_bc; }

  // The images and the staging buffers whose point the queue passed are destroyed.
  void collect() {
    backend::Device& device = session_->device();
    std::erase_if(staging_, [&](Staging& s) {
      if (!device.graphics.passed(s.point)) return false;
      session_->allocator().destroy(s.buffer);
      return true;
    });
    std::erase_if(retired_, [&](Retired& r) {
      if (!device.graphics.passed(r.point)) return false;
      if (r.own.view) device.fn.vkDestroyImageView(device.handle, r.own.view, nullptr);
      session_->allocator().destroy(r.own.image);
      ++freed_;
      return true;
    });
  }

  void report(FILE* out) const {
    line(out, "images made", made_);
    line(out, "images freed", freed_);
    line(out, "images live", images_.size());
    line(out, "image bytes", bytes_);
  }

 private:
  struct Own {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;
    BfExtrasPicture picture;
  };
  struct Retired {
    Own own;
    uint64_t point = 0;
  };
  struct Staging {
    backend::Buffer buffer;
    uint64_t point = 0;
  };
  HostSession* session_;
  backend::CommandPool pool_;
  std::unordered_map<VkImageView, Own> images_;
  std::vector<Retired> retired_;
  std::vector<Staging> staging_;
  uint64_t made_ = 0, freed_ = 0, bytes_ = 0;
};

class Textures {
 public:
  explicit Textures(HostSession* session) : host_(session), session_(session) {}

  bool create() {
    HostTextures* textures = session_->draws().textures();
    if (!textures || !host_.create()) return false;
    if (REXCVAR_GET(native_x_renderer_hd_textures)) open_hd_pack();
    patcher_ = new extras::TexturePatcher(&api_inputs, &host_);
    textures->add_load_hook(patcher_);
    return true;
  }

  // At each Resolve. NativeXRenderer's RequestTextures looks before every draw binds its textures; here the patcher
  // looks only when Reborn changed something since (one atomic read), and once a frame for its workers. A frame has its
  // Resolves before its HUD, whose atlases are what Reborn patches.
  void look() {
    if (!patcher_ || api::set_versions().textures == seen_) return;
    request();
    ++asked_in_frame_;
  }

  void present() {
    if (!patcher_) return;
    if (REXCVAR_GET(native_x_renderer_hd_textures)) open_hd_pack();
    request();
    host_.collect();
  }

  bool picture(VkImageView view, BfExtrasPicture& out) const { return host_.picture(view, out); }

  uint64_t pictures_made() const {
    if (!patcher_) return 0;
    const extras::PatchStats& s = patcher_->stats();
    return s.hd_patched + s.upscaled + s.upscaled_images;
  }
  void report(FILE* out) const {
    line(out, "textures", patcher_ != nullptr);
    if (!patcher_) return;
    line(out, "asked between presents", asked_in_frame_);
    const extras::PatchStats& s = patcher_->stats();
    line(out, "loads", s.loads);
    line(out, "base loads", s.base_loads);
    line(out, "again loads", s.again_loads);
    line(out, "no patcher", s.no_patcher);
    line(out, "not taken kind", s.not_taken_kind);
    line(out, "too small", s.too_small);
    line(out, "offered", s.offered);
    line(out, "declined", s.declined);
    line(out, "taken", s.taken);
    line(out, "written", s.written);
    line(out, "other size", s.other_size);
    line(out, "texels unlike", s.texels_unlike);
    line(out, "repatch asks", s.repatch_asks);
    line(out, "repatch reloads", s.repatch_reloads);
    line(out, "view reloads", s.view_reloads);
    line(out, "hd patched", s.hd_patched);
    line(out, "hd patch failed", s.hd_patch_failed);
    line(out, "upscaled", s.upscaled);
    line(out, "upscaled images", s.upscaled_images);
    line(out, "upscale declined", s.upscale_declined);
    line(out, "views given", s.views_given);
    line(out, "make failed", s.make_failed);
    line(out, "hd freed", s.freed);
    line(out, "upscale when shown", REXCVAR_GET(native_x_renderer_upscale_when_shown));
    line(out, "upscale async", REXCVAR_GET(native_x_renderer_upscale_async));
    line(out, "not shown", s.not_shown);
    line(out, "hd not shown", s.hd_not_shown);
    line(out, "deferred", s.deferred);
    line(out, "hd deferred", s.hd_deferred);
    line(out, "worker jobs", s.jobs);
    line(out, "worker taken", s.jobs_taken);
    line(out, "worker repatches", s.worker_repatches);
    line(out, "worker dropped", s.done_cleared);
    line(out, "retries", s.retries);
    line(out, "view only", s.view_only);
    line(out, "hd reused", s.hd_reused);
    line(out, "hd kept", s.hd_kept);
    line(out, "hd evicted", s.hd_evicted);
    line(out, "hd cached", patcher_->cached());
    line(out, "prepare starts", s.prepare_starts);
    line(out, "prepare jobs", s.prepare_jobs);
    line(out, "prepare changed", s.prepare_changed);
    line(out, "prepared made", patcher_->prepared_made());
    line(out, "prepared uploads", s.prepared_uploads);
    line(out, "hd textures", REXCVAR_GET(native_x_renderer_hd_textures));
    line(out, "hd pack entries", hd_pack() ? hd_pack()->count() : 0);
    line(out, "hd pack not read", g_hd_pack_failed);
    line(out, "pack views", s.pack_views);
    line(out, "pack misses", s.pack_misses);
    line(out, "pack unfit", s.pack_unfit);
    line(out, "pack patched", s.pack_patched);
    line(out, "pack reloads", s.pack_reloads);
    line(out, "gate only", s.gate_only);
    line(out, "patched now", patcher_->patched());
    host_.report(out);
    const api::Textures t = api::textures();
    line(out, "api patcher", t.patcher != nullptr);
    line(out, "api upscaler", t.upscaler != nullptr);
    line(out, "api upscaler rgba", t.upscaler_rgba != nullptr);
    line(out, "api upscaler image", t.upscaler_image != nullptr);
    line(out, "api upscaled on", t.upscaled_on);
    line(out, "api repatch count", t.repatch_count);
  }

 private:
  void request() {
    seen_ = api::set_versions().textures;
    patcher_->request();
  }

  SessionTextures host_;
  HostSession* session_;
  extras::TexturePatcher* patcher_ = nullptr;
  uint32_t seen_ = 0;
  uint64_t asked_in_frame_ = 0;
};

// ---- The scene's targets ----

// ExecuteDraw's g_scene_color and g_scene_depth: the surfaces of the main view's draws into the output's size.
struct SceneSurfaces {
  GuestSurface color, depth;
  bool have_color = false, have_depth = false;

  void drawn(const features::DrawInfo& draw, const features::DrawPoints& points) {
    if (points.view_start) have_color = have_depth = false;
    if (!draw.surfaces) return;
    if (points.scene_color) color = draw.surfaces[0], have_color = true;
    if (points.scene_depth) depth = draw.surfaces[4], have_depth = true;
  }
  void forget() { have_color = have_depth = false; }
};

// ---- The weapon skin (rows 22 and 33) ----

// WeaponSkinBloom's developer's checks (OverlaySettings), read once by their names as NativeXRenderer reads them.
extras::OverlaySettings overlay_settings() {
  extras::OverlaySettings s;
  s.show = env_float("NXR_SKIN_BLOOM_SHOW", s.show);
  s.strength = env_float("NXR_SKIN_BLOOM", s.strength);
  s.glow = env_float("NXR_SKIN_GLOW", s.glow);
  s.fx = env_float("NXR_SKIN_FX", s.fx);
  s.mag_along = env_float("NXR_SKIN_MAG_ALONG", s.mag_along);
  s.mag_length = env_float("NXR_SKIN_MAG_LENGTH", s.mag_length);
  s.smoke_from = env_float("NXR_SKIN_SMOKE_FROM", s.smoke_from);
  s.smoke_to = env_float("NXR_SKIN_SMOKE_TO", s.smoke_to);
  s.bolts = env_float("NXR_SKIN_BOLTS", s.bolts);
  s.held = env_float("NXR_SKIN_STRIKE_AGE", s.held);
  return s;
}

// The player's own weapon skin. Nothing is made and no draw is hooked until Reborn says that one is worn.
class Skin final : public DrawHook {
 public:
  explicit Skin(HostSession* session) : session_(session) {}

  // The copy given to a first person weapon's draw in place of the gun's colour texture (DrawPath::SkinView).
  bool edits(const DrawHookInfo& draw) override {
    copy_ = VK_NULL_HANDLE;
    if (!draw.classified) ++unclassed_;
    return draw.classes & features::kClassWeapon;
  }
  void before(const DrawHookInfo& draw, DrawEdit& edit) override { give_copy(draw, edit); }

  void after(VkCommandBuffer, const DrawHookInfo& draw, DrawResult result) override {
    if (copy_ && draw.call && (result == DrawResult::kDrawn || result == DrawResult::kUploads)) keep(draw);
  }

  void drawn(const features::DrawInfo& draw, const features::DrawPoints& points) {
    if (!worn_) return;
    // ClassifyWeapon's projection of the weapon's draw (weapon_px_ and weapon_py_).
    if ((points.classes & features::kClassWeapon) && points.have_projection) {
      px_ = std::abs(points.projection.px), py_ = std::abs(points.projection.py);
    }
    scene_.drawn(draw, points);
  }

  bool worn() const { return worn_ != 0; }

  bool picture(VkImageView view, BfExtrasPicture& out) const {
    uint32_t levels = 0;
    BfExtrasPicture p;
    p.image = skin_.image_of(view, levels);
    if (!p.image || !skin_.plain_view(view, p.width, p.height)) return false;
    p.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    p.levels = levels;
    p.number = uint64_t(1) << 63 | skin_.stats().created;
    p.skin = true;
    out = p;
    return true;
  }

  // UpscaleScene, after the depth of field: the storm's light on the gun's own mesh, and the overlay over the scene. By
  // night the overlay waits for the composite, over the night's picture.
  void scene_end() {
    after_night_ = false;
    if (!worn_) return;
    Targets& targets = session_->targets();
    Target* color = scene_.have_color ? targets.get(scene_.color) : nullptr;
    Target* depth = scene_.have_depth ? targets.get_world(scene_.depth) : nullptr;
    if (!color || !depth || !color->attachment || !depth->depth || !depth->sampled || !depth->attachment) {
      ++no_targets_;
      mesh_.clear();
      return;
    }
    session_->target_read(depth);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) {
      mesh_.clear();
      return;
    }
    const double at = clock(), micros = steady_micros();
    over_ = overlay_.over_target(depth->width, depth->height);
    if (over_) {
      targets.use(cmd, *depth, TargetUse::kAttachment);
      extras::SkinMeshTarget t;
      t.image = overlay_.over_image();
      t.view = over_;
      t.width = depth->width, t.height = depth->height;
      t.depth = depth->attachment;
      t.depth_format = depth->format;
      t.depth_width = depth->width, t.depth_height = depth->height;
      // In no part's time but the whole frame's, as in NativeXRenderer (its kSkinBloom is the glow alone).
      mesh_.draw(cmd, session_->draws(), draw_frame_, t, storm_, at, micros, light_, overlay_.settings().held);
    } else {
      mesh_.clear();
    }
    const features::FrameProfile& profile = features::bf1943_profile();
    in_ = {};
    in_.width = color->scale.host_width(profile.output_width);
    in_.height = color->scale.host_height(profile.output_height);
    in_.depth_width = depth->scale.host_width(profile.output_width);
    in_.depth_height = depth->scale.host_height(profile.output_height);
    in_.ads = api::ads_blend();
    in_.dark = g_dark;
    in_.px = px_, in_.py = py_;
    if (g_dark > 0.01f) {  // NightPassOn
      in_.after_night = after_night_ = true;
      return;
    }
    draw_overlay(*color, *depth);
  }

  // After the night, over the composite's picture.
  void set_parts(features::PartTimer* parts) { parts_ = parts; }

  void composite(const features::DrawInfo* draw) {
    if (!after_night_) return;
    after_night_ = false;
    Targets& targets = session_->targets();
    Target* color = draw && draw->surfaces ? targets.get(draw->surfaces[0]) : nullptr;
    Target* depth = targets.get_world(scene_.depth);
    if (!color || color->depth || !color->attachment || !depth || !depth->sampled) {
      ++no_targets_;
      return;
    }
    const features::FrameProfile& profile = features::bf1943_profile();
    in_.width = color->scale.host_width(profile.output_width);
    in_.height = color->scale.host_height(profile.output_height);
    draw_overlay(*color, *depth);
  }

  // The frame's end. The copies are made here, into the next frame's commands before its draws (NativeXRenderer makes
  // them at the frame's first draw).
  void present() {
    const int skin = api::weapon_skin();
    if (skin && !tried_ && prepared()) create();
    set_worn(ready_ ? skin : 0);
    if (!ready_) return;
    after_night_ = false;
    scene_.forget();
    if (worn_) {
      ++frames_;
      shots();
      storm_.set_magazine(api::weapon_skin_magazine());
      if (skin_.copies()) {
        const double at = clock();
        // StormHeat: the shots' heat by the steady clock, the strike and the charge by the skin's.
        const float heat = storm_.heat(at, steady_micros(), overlay_.settings().held);
        const VkCommandBuffer cmd = session_->frame_commands();
        if (cmd != VK_NULL_HANDLE) {
          const features::TimedPart part(parts_, cmd, features::GpuPart::kSkin);
          skin_.make(cmd, frames_, worn_, at, g_wet, heat);
        }
      }
    }
    mesh_.clear();
    mesh_.end_frame(session_->draws());
    overlay_.end_frame();
    skin_.end_frame();
  }

  void report(FILE* out) const {
    line(out, "skin worn", uint64_t(worn_));
    line(out, "skin ready", ready_);
    if (!error_.empty()) std::fprintf(out, "feature extras\tskin error\t%s\n", error_.c_str());
    if (!ready_) return;
    const extras::WeaponSkin::Stats& s = skin_.stats();
    line(out, "skin frames", frames_);
    line(out, "skin weapon draws", weapon_draws_);
    line(out, "skin draws not classed", unclassed_);
    line(out, "skin hands draws", hands_);
    line(out, "skin bindings taken", bindings_taken_);
    line(out, "skin copies asked", s.asked);
    line(out, "skin views given", s.given);
    line(out, "skin list full", s.full);
    line(out, "skin refused", s.refused);
    line(out, "skin copies made", s.made);
    line(out, "skin copies whole", s.whole);
    line(out, "skin copies created", s.created);
    line(out, "skin copies let go", s.released);
    line(out, "skin make failed", s.failed);
    line(out, "skin no targets", no_targets_);
    line(out, "skin mesh kept", keeps_[uint32_t(extras::SkinMesh::Keep::kKept)]);
    line(out, "skin mesh full", keeps_[uint32_t(extras::SkinMesh::Keep::kFull)]);
    line(out, "skin mesh no plain", keeps_[uint32_t(extras::SkinMesh::Keep::kNoPlain)]);
    line(out, "skin mesh not made", keeps_[uint32_t(extras::SkinMesh::Keep::kNotMade)]);
    const extras::SkinMesh::Stats& m = mesh_.stats();
    line(out, "skin mesh gun frames told", m.frames_told);
    line(out, "skin mesh passes", m.passes);
    line(out, "skin mesh passes untested", m.untested);
    line(out, "skin mesh drawn", m.drawn);
    line(out, "skin mesh compiling", m.compiling);
    line(out, "skin mesh failed", m.failed);
    const extras::SkinOverlay::Stats& o = overlay_.stats();
    line(out, "skin overlay draws", o.draws);
    line(out, "skin overlay fx draws", o.fx_draws);
    line(out, "skin overlay failed", o.failed);
    line(out, "skin shots", shots_seen_);
  }

 private:
  // Whether the workers have made the passes' pipelines. The gun looks as the game made it until then.
  bool prepared() {
    backend::Device& device = session_->device();
    backend::Allocator& allocator = session_->allocator();
    return ahead_.ready(device, "weapon skin", [&device, &allocator] {
      extras::WeaponSkin::rehearse(device, allocator);
      for (const VkFormat format : kPictures) extras::SkinOverlay::rehearse(device, allocator, format);
    });
  }

  void create() {
    tried_ = true;
    backend::Device& device = session_->device();
    backend::Allocator& allocator = session_->allocator();
    ready_ = skin_.create(device, allocator, &error_) && mesh_.create(device, allocator, &error_) &&
             overlay_.create(device, allocator, &error_);
    if (!ready_) {
      std::fprintf(stderr, "[bf extras] the weapon skin could not be made: %s\n", error_.c_str());
      return;
    }
    // NativeXRenderer's developer's checks by their names: the lightning's brightness (0: the surface alone, the same at
    // every time) and the light on the mesh.
    skin_.set_bright(env_float("NXR_SKIN_BRIGHT", extras::kSkinBright));
    skin_.set_whole(env_float("NXR_SKIN_WHOLE", 0.0f) > 0.0f);  // ours: the copy drawn as NativeXRenderer draws it
    light_ = env_float("NXR_SKIN_LIGHT", 1.0f);
    overlay_.set_settings(overlay_settings());
    start_ = std::chrono::steady_clock::now();
  }

  // The draws are hooked only while a skin is worn: with a hook the glue classes every draw before it is recorded.
  void set_worn(int skin) {
    if ((skin != 0) != (worn_ != 0)) {
      if (skin) session_->draws().add_hook(this);
      else session_->draws().remove_hook(this);
    }
    worn_ = skin;
  }

  // The skin's clock (NativeXRenderer's Clock(): the seconds from its first use).
  double clock() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count(); }

  // WeaponSkinShot's calls since the last look, each told to the storm. The API keeps their count and the age of the
  // last; shots between two looks are told at the last one's time (each adds 0.06 to the heat as it is then).
  void shots() {
    const api::WeaponSkinShots shots = api::weapon_skin_shots();
    if (shots.count == shots_seen_) return;
    const double at = steady_micros() - shots.age * 1e6;
    for (uint32_t n = shots.count - shots_seen_; n > 0 && n <= 64; --n) storm_.shot(at);
    shots_seen_ = shots.count;
  }

  void give_copy(const DrawHookInfo& draw, DrawEdit& edit) {
    const bf::render::draw::ShaderInfo* stage = draw.stages[1];
    bf::render::draw::StageObjects* objects = edit.objects[1];
    if (!stage || !objects || !draw.fetch) return;
    ++weapon_draws_;
    bindings_.clear();
    for (const bf::render::draw::TextureBinding& b : stage->textures) {
      bindings_.push_back(extras::skin_binding(b.fetch_constant, draw.fetch[b.fetch_constant & 31]));
    }
    const extras::SkinChoice choice = extras::choose_skin_texture(bindings_.data(), bindings_.size());
    if (choice.hands) ++hands_;
    if (choice.colour < 0) return;
    for (size_t i = 0; i < stage->textures.size() && i < objects->views.size(); ++i) {
      if (int(stage->textures[i].fetch_constant) != choice.colour) continue;
      if (i < objects->kinds.size() && objects->kinds[i] != bf::render::draw::ViewKind::kGuest) continue;
      bf::resources::FetchWords words;
      std::memcpy(words.dword, draw.fetch[uint32_t(choice.colour) & 31], sizeof(words.dword));
      const bf::resources::TextureKey key = bf::resources::texture_key(words, false);
      extras::SkinTexture t;
      t.view = objects->views[i];
      t.width = key.width, t.height = key.height;
      t.layers = key.depth_or_array_size;
      t.two_d = key.valid && key.dimension == bf::resources::Dimension::k2DOrStacked &&
                stage->textures[i].dimension == bf::render::draw::TextureDimension::k2D;
      t.format = uint32_t(key.format);
      const VkImageView copy = skin_.view(t, choice.hands, worn_, frames_);
      if (copy) {
        objects->views[i] = copy;
        copy_ = copy;  // the last binding given a copy
        ++bindings_taken_;
      }
    }
  }

  // DrawPath::KeepSkinDraw: a draw that took a copy, of the output's size, depth tested, with one sample, reading vertex
  // constants.
  void keep(const DrawHookInfo& draw) {
    extras::SkinMeshGate gate;
    gate.skinned = true;
    gate.output_sized = draw.classes & features::kClassOutputSized;
    gate.depth_test = draw.last && draw.last->fixed.state.depth_test;
    gate.samples = draw.last ? draw.last->samples : 1;
    gate.vertex_constants = draw.last && draw.last->vertex_floats > 0;
    if (!extras::skin_mesh_takes(gate) || !draw.call->state) return;
    uint32_t w = 0, h = 0;
    const VkImageView plain = skin_.plain_view(copy_, w, h);
    const api::WeaponMove move = api::weapon_layer_move();
    ++keeps_[uint32_t(mesh_.keep(*draw.call, plain, w, h, storm_, px_, py_, move.on ? move.move : nullptr, clock(),
                                 steady_micros(), bf_features_moves_last()))];
    draw_frame_ = draw.call->frame;
  }

  void draw_overlay(Target& color, Target& depth) {
    session_->target_write(&color);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) return;
    Targets& targets = session_->targets();
    targets.use(cmd, depth, TargetUse::kSampled);
    targets.use(cmd, color, TargetUse::kAttachment);
    const features::TimedPart part(parts_, cmd, features::GpuPart::kSkinBloom);
    overlay_.draw(cmd, color.attachment, color.format, depth.sampled, over_, in_, storm_, clock(), steady_micros());
  }

  HostSession* session_;
  features::PartTimer* parts_ = nullptr;
  backend::Ahead ahead_;
  bool tried_ = false, ready_ = false;
  int worn_ = 0;
  std::string error_;
  extras::WeaponSkin skin_;
  extras::SkinStorm storm_;
  extras::SkinMesh mesh_;
  extras::SkinOverlay overlay_;
  SceneSurfaces scene_;
  std::vector<extras::SkinBinding> bindings_;
  std::chrono::steady_clock::time_point start_;
  float light_ = 1.0f, px_ = 0.0f, py_ = 0.0f;
  VkImageView copy_ = VK_NULL_HANDLE;  // this draw's skinned copy (before to after)
  VkImageView over_ = VK_NULL_HANDLE;  // the frame's mesh pass's target
  extras::OverlayInputs in_;
  bool after_night_ = false;
  uint32_t shots_seen_ = 0;
  uint64_t frames_ = 0, draw_frame_ = 0;
  uint64_t weapon_draws_ = 0, unclassed_ = 0, hands_ = 0, bindings_taken_ = 0, no_targets_ = 0;
  uint64_t keeps_[4] = {};
};

// ---- The picture in picture scope (row 21, D168) ----

// What DrawPath::HudClipExtent reads of a draw (scope.h HudDraw). NativeXRenderer's copies of an inline draw (its
// vertices sent with the call: DrawVerticesUP, BeginVertices) are the stream of vertex fetch constant 95 (slot 31, words
// 4 and 5) when its type is kVertex, at most 1 MiB, and the indices of an indexed draw: so a draw is placed only when it
// is not indexed (one copy). The library's packets of such a draw mark the streams 1 and 2 as not there with the words
// 1, 0, 1, 0, which a draw from vertex buffers does not have (features/hud/game/hud_game.cpp). The constants are the vertex stage's
// as last sent, with the vertex shader's float bitmap. NativeXRenderer places it only while it keeps the constants for
// something else (its `keep`: tick interpolation, object motion and others); ours always has them.
extras::HudDraw hud_draw(const DrawHookInfo& draw) {
  extras::HudDraw h;
  if (!draw.call || !draw.fetch || !draw.memory.data) return h;
  const uint32_t initiator = draw.call->part.draw.initiator;
  if (((initiator >> 6) & 3) == 0) return h;
  const uint32_t* others = draw.fetch[31];
  if (others[0] != 1 || others[1] != 0 || others[2] != 1 || others[3] != 0) return h;
  const uint32_t f0 = draw.fetch[31][4], f1 = draw.fetch[31][5];
  if ((f0 & 3) != 3) return h;
  const uint32_t size = ((f1 >> 2) & 0xFFFFFF) * 4;
  const uint64_t at = (f0 & ~3u) & 0x1FFFFFFFu;  // CaptureInlineData's 0xA0000000 view: guest physical memory
  if (!size || size > (1u << 20) || at + size > draw.memory.size) return h;
  h.vertices = draw.memory.data + at;
  h.size = size;
  h.count = initiator >> 16;
  if (draw.vertex_analysis && draw.call->state) {
    h.registers = reinterpret_cast<const float*>(draw.call->state->sent.constants.data());
    std::memcpy(h.float_bitmap, draw.vertex_analysis->float_bitmap, sizeof(h.float_bitmap));
  }
  h.kept = true;
  return h;
}

// Armed at the scene copy while the game notes its view; at the composite, while the view is not zoomed, the composite
// remembered with the view's depth (kept at the end of the main view); right after the game's scope mask pass, while
// zoomed as a sniper scope, the lens and the world around drawn over that pass's target; then the reticle's pieces cut to
// the lens's square until the present. Reborn notes its view only with bf_scope_pip on, in a build with BF_SCOPE_PIP. No
// player has one: this scope was taken out of 0.4.1, and the game's own, over the whole screen, is the game's own draws.
class ScopeLens final : public DrawHook {
 public:
  explicit ScopeLens(HostSession* session) : session_(session) {}

  // DrawPath's D168 at a draw: a piece of the reticle (the HUD sprite shaders' quad, placed a quarter of the screen or
  // more one way) gets its scissor cut to the lens's square.
  bool edits(const DrawHookInfo& draw) override {
    return draw.call && draw.call->vertex_hash == extras::kReticleVertex &&
           draw.call->pixel_hash == extras::kReticlePixel;
  }
  void before(const DrawHookInfo& draw, DrawEdit& edit) override {
    const features::FrameProfile& profile = features::bf1943_profile();
    const GuestSurface& color = draw.call->surfaces[0];
    const bool output_sized = color && color.width == profile.output_width && color.height == profile.output_height;
    ++sprites_;
    double e[4] = {};
    const bool placed = extras::hud_clip_extent(hud_draw(draw), e);
    if (placed) ++placed_;
    if (!extras::is_reticle_piece(draw.call->vertex_hash, draw.call->pixel_hash, output_sized, placed, e)) return;
    extras::Rect r{edit.scissor.offset.x, edit.scissor.offset.y,
                   edit.scissor.offset.x + int32_t(edit.scissor.extent.width),
                   edit.scissor.offset.y + int32_t(edit.scissor.extent.height)};
    extras::reticle_clip(r, clip_);
    edit.scissor.offset = {r.left, r.top};
    edit.scissor.extent = {uint32_t(r.right - r.left), uint32_t(r.bottom - r.top)};
    ++cut_;
  }

  uint32_t calls() const override { return bf::render::draw::kHookBefore; }

  void draw_start() {
    if (!hook_due_) return;
    hook_due_ = false;
    hooked_ = true;
    session_->draws().add_hook(this);
  }

  void drawn(const features::DrawInfo& draw, const features::DrawPoints& points) {
    if (!watch_) return;
    scene_.drawn(draw, points);
    // ExecuteDraw after the game's scope mask pass.
    if ((points.classes & features::kClassScopeMask) && draw.surfaces) apply(draw.surfaces[0]);
  }

  bool watches() const { return watch_; }

  // UpscaleScene: the view's depth, to leave the first person weapon out of the view that is remembered.
  void view_end() {
    if (!watch_ || !scene_.have_depth) return;
    depth_ = scene_.depth;
    have_depth_ = true;
  }

  // ExecuteResolve at the scene's copy.
  void scene_copy() {
    if (!ready_) return;
    extras::ScopeCamera camera;
    float zoom = 1.0f;
    pending_ = view(camera, zoom);
  }

  // After the composite's draw, and the night.
  void composite(const features::DrawInfo* draw) {
    if (!pending_) return;
    pending_ = false;
    extras::ScopeCamera camera;
    float zoom = 1.0f;
    if (!view(camera, zoom)) return;
    if (zoom > 0.97f && draw && draw->surfaces) remember(draw->surfaces[0], camera);
    watch_ = true;
  }

  void present() {
    // ExecutePresent: the next frame watched while the game notes its view; the reticle's cut ends.
    extras::ScopeCamera camera;
    float zoom = 1.0f;
    watch_ = view(camera, zoom);
    if (!tried_ && watch_ && prepared()) create();
    if (!ready_) {
      watch_ = false;
      return;
    }
    pending_ = have_depth_ = false;
    scene_.forget();
    if (hooked_) session_->draws().remove_hook(this);
    hooked_ = hook_due_ = false;
    scope_.end_frame();
    ++frames_;
  }

  void report(FILE* out) const {
    line(out, "scope ready", ready_);
    if (!ready_) return;
    line(out, "scope frames", frames_);
    line(out, "scope remembers", remembers_);
    line(out, "scope remembers with depth", remembers_depth_);
    line(out, "scope mask passes", masks_);
    line(out, "scope applies", applies_);
    line(out, "scope mask passes unzoomed", unzoomed_);
    line(out, "scope no target", no_target_);
    line(out, "scope reticle sprites", sprites_);
    line(out, "scope reticle sprites placed", placed_);
    line(out, "scope reticle pieces cut", cut_);
  }

 private:
  // Whether the workers have made the lens's pipelines. They are asked for when the game first notes its view. That is in
  // every frame on foot, zoomed or not, so the first look through a scope has them. And it is only in a build with this
  // scope and with its setting on: in every other one nobody makes them.
  bool prepared() {
    backend::Device& device = session_->device();
    backend::Allocator& allocator = session_->allocator();
    return ahead_.ready(device, "scope", [&device, &allocator] {
      for (const VkFormat format : kPictures) extras::Scope::rehearse(device, allocator, format);
    });
  }

  void create() {
    tried_ = true;
    std::string error;
    ready_ = scope_.create(session_->device(), session_->allocator(), &error);
    if (!ready_) std::fprintf(stderr, "[bf extras] the scope could not be made: %s\n", error.c_str());
    scope_.set_debug(std::getenv("NXR_SCOPE_DEBUG") != nullptr);
  }

  static bool view(extras::ScopeCamera& camera, float& zoom) {
    return api::ScopeView(camera.right, camera.up, camera.back, camera.tan_half_v, zoom);
  }

  // Scope::Remember, of the composite.
  void remember(const GuestSurface& surface, const extras::ScopeCamera& camera) {
    Targets& targets = session_->targets();
    Target* t = targets.get(surface);
    if (!t || t->depth || !t->attachment || !t->sampled) {
      ++no_target_;
      return;
    }
    const features::FrameProfile& profile = features::bf1943_profile();
    Target* depth = have_depth_ ? targets.get_world(depth_) : nullptr;
    if (depth && (!depth->depth || !depth->sampled)) depth = nullptr;
    float uv[2] = {1.0f, 1.0f};
    if (depth) {
      // The depth's coordinates from the target's: either texture may be larger than its view.
      const float view_w = float(t->scale.host_width(profile.output_width));
      const float view_h = float(t->scale.host_height(profile.output_height));
      const float depth_u = float(depth->scale.host_width(profile.output_width)) / float(depth->width);
      const float depth_v = float(depth->scale.host_height(profile.output_height)) / float(depth->height);
      uv[0] = (view_w > 0 ? float(t->width) / view_w : 1.0f) * depth_u;
      uv[1] = (view_h > 0 ? float(t->height) / view_h : 1.0f) * depth_v;
      session_->target_read(depth);
    }
    session_->target_read(t);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) return;
    extras::Image image = image_of(*t), depth_image;
    if (depth) depth_image = image_of(*depth);
    if (scope_.remember(cmd, image, camera, depth ? &depth_image : nullptr, uv)) {
      ++remembers_;
      if (depth) ++remembers_depth_;
    }
    give_back(*t, image);
    if (depth) give_back(*depth, depth_image);
  }

  // Scope::Apply over the mask pass's target while zoomed as a sniper scope, then the reticle cut (SetScopeClip).
  void apply(const GuestSurface& surface) {
    ++masks_;
    Target* t = session_->targets().get(surface);
    if (!t || t->depth || !t->attachment || !t->sampled) {
      ++no_target_;
      return;
    }
    extras::ScopeCamera camera;
    float zoom = 1.0f;
    // Zoomed as a sniper scope zooms, too: the same pass blurs the view as the soldier spawns.
    if (!view(camera, zoom)) return;
    if (zoom >= extras::kScopeZoom) {
      ++unzoomed_;
      return;
    }
    session_->target_write(t);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) return;
    extras::Image image = image_of(*t);
    if (scope_.apply(cmd, image, camera)) ++applies_;
    give_back(*t, image);
    int l, tp, r, b;
    extras::lens_square(t->width, t->height, l, tp, r, b);
    clip_ = extras::Rect{l, tp, r, b};
    hook_due_ = !hooked_;  // this may be a draw's own call, where the list of hooks must stay as it is
  }

  HostSession* session_;
  backend::Ahead ahead_;
  bool tried_ = false, ready_ = false;
  extras::Scope scope_;
  SceneSurfaces scene_;
  bool pending_ = false;  // g_scope_pending: the scene copied while the view was noted
  bool watch_ = false;    // DrawPath's scope_watch_ (SetScopeFrame)
  bool hooked_ = false;   // the lens is drawn: the reticle's draws are cut to clip_
  bool hook_due_ = false;  // the hook is added before the next draw
  extras::Rect clip_{};
  GuestSurface depth_;    // g_night_depth: the view's depth at its end
  bool have_depth_ = false;
  uint64_t frames_ = 0, remembers_ = 0, remembers_depth_ = 0, applies_ = 0, masks_ = 0, unzoomed_ = 0;
  uint64_t no_target_ = 0, sprites_ = 0, placed_ = 0, cut_ = 0;
};

// ---- The parts at the frame's moments ----

class Extras final : public features::Listener {
 public:
  Extras(const features::FeatureHost& host, bool textures, bool skin, bool scope)
      : frame_(host.frame), textures_(host.session), skin_(host.session), scope_(host.session), skin_on_(skin),
        scope_on_(scope) {
    skin_.set_parts(host.timer);
    if (textures) textures_.create();
  }

  bool draw_start(const features::DrawStart&) override {
    scope_.draw_start();
    return true;
  }

  void before_resolve(const features::ResolveOutcome&) override { textures_.look(); }

  void drawn(const features::DrawInfo& draw, const features::DrawPoints& points) override {
    skin_.drawn(draw, points);
    scope_.drawn(draw, points);
  }

  void stage(features::Stage stage, const features::StageInfo& info) override {
    if (stage == features::Stage::kSkinBloom) skin_.scene_end();
    else if (stage == features::Stage::kViewEnd) scope_.view_end();
    else if (stage == features::Stage::kSkinOverlay) skin_.composite(info.drawn);
    else if (stage == features::Stage::kScope) scope_.composite(info.drawn);
  }

  void scene_copy(const features::ResolveOutcome&) override { scope_.scene_copy(); }

  void present() override {
    textures_.present();
    if (skin_on_) skin_.present();
    if (scope_on_) scope_.present();
    // Only a skin that is worn and a scope whose view the game notes need the draws.
    const bool draws = skin_.worn() || scope_.watches();
    frame_->want(this, draws ? features::kTellAll : features::kTellResolve | features::kTellPresent);
  }

  uint64_t pictures_made() const { return textures_.pictures_made(); }

  bool picture(VkImageView view, BfExtrasPicture& out) const {
    return view && (textures_.picture(view, out) || skin_.picture(view, out));
  }

  void report(FILE* out) const {
    textures_.report(out);
    skin_.report(out);
    scope_.report(out);
  }

 private:
  features::Frame* frame_;
  Textures textures_;
  Skin skin_;
  ScopeLens scope_;
  bool skin_on_, scope_on_;
};

// Made once and never freed: the session it draws with lives to the end of the process.
Extras* g_extras = nullptr;

bf::render::features::GameFeature g_feature{"extras", &bf_features_extras_attach, &bf_features_extras_report};
[[maybe_unused]] const bool g_added = bf::render::features::add_game_feature(g_feature);

}  // namespace

void bf_features_extras_attach(const bf::render::features::FeatureHost& host) {
  if (g_extras || !host.frame || !host.session || !host.session->created()) return;
  const bool textures = wanted("textures"), skin = wanted("skin"), scope = wanted("scope");
  if (!textures && !skin && !scope) return;
  g_extras = new Extras(host, textures, skin, scope);
  host.frame->add(g_extras);
}

void bf_features_extras_report(FILE* out) {
  if (g_extras) g_extras->report(out);
}

uint64_t bf_features_extras_pictures_made() { return g_extras ? g_extras->pictures_made() : 0; }

void bf_features_extras_set_sky(float dark, float wet) { g_dark = dark, g_wet = wet; }

bool bf_features_extras_picture(VkImageView view, BfExtrasPicture& out) { return g_extras && g_extras->picture(view, out); }
