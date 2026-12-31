// The host images of the guest textures (task T-0041, item 4 of docs/renderer-draw.md "What is left", the texture
// half): what NativeXRenderer's GuestTextures makes for a texture key (CreateTexture in guest_textures.cpp, through
// DiligentCore's TextureVkImpl), loaded from guest memory by T-0042's CPU load and copied into the image on our
// backend, with its views and the placeholders of Textures (textures.cpp).
//
// The image of a key:
// - 1D and 2D (and stacked) textures are 2D arrays, 3D textures 3D images, cubes 2D images of 6 layers that may be
//   viewed as a cube. The translated shaders sample them through a 2D array, 3D or cube view.
// - The size and the mip levels of the key (mip_max_level + 1).
// - The host format of texture_formats.h. When that format has a signed reading (D85) and is one of the six
//   NativeXRenderer makes typeless (R8, RG8, RGBA8, R16, RG16, RGBA16 UNORM), the image has a mutable format and
//   DiligentCore's format of the typeless one; its unsigned view has the host format and its signed view the signed
//   format. Else one view of the host format.
// - Views are RGBA identity: the swizzles reach the shaders through the system constants.
//
// The data: T-0042's load_texture gives each host level as tight rows of blocks. Only the plain copies (the 8 to 128
// bit loads, and R5G6B5ToRGBA8, which T-0042 converts) are written; a texture whose load is another conversion is
// not made, and its binding gets the placeholder. A texture is loaded again when an announcement of T-0042's
// DirtyRanges overlaps the guest bytes its load read (no page watching), or when a feature asks for it
// (HostTextures::reload, task T-0232).
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../backend/backend.h"
#include "../../resources/src/load.h"
#include "../../resources/src/ranges.h"
#include "load_workers.h"
#include "texture_image.h"

namespace bf::render::draw {

class TextureLoadHook;

// A texture on the host.
struct HostTexture {
  resources::TextureKey key{};
  TextureImageDesc desc;
  backend::Image image;
  // The views a binding samples: `view` for an unsigned binding (and a signed one when there is no signed view),
  // `signed_view` for a signed binding. They are the image's own (own_view, own_signed_view) unless a load hook gave
  // an image of its own (`replacement`, task T-0226): `view` is then the hook's, and `signed_view` stays the texture's
  // own (its own unsigned view when it has no signed one), as NativeXRenderer draws its HD view for unsigned bindings
  // only (guest_textures.cpp, GuestTextures::View).
  VkImageView view = VK_NULL_HANDLE;
  VkImageView signed_view = VK_NULL_HANDLE;
  VkImageView own_view = VK_NULL_HANDLE;
  VkImageView own_signed_view = VK_NULL_HANDLE;
  VkImageView replacement = VK_NULL_HANDLE;
  TextureLoadHook* replaced_by = nullptr;  // the hook that gave `replacement`
  resources::GuestRanges ranges{};  // the guest bytes the load reads
  bool loaded = false;              // a load succeeded
  bool failed = false;              // the last load failed; tried again only after a change
  bool reload_asked = false;        // HostTextures::reload: loaded again at the next update (task T-0232)
  uint64_t loaded_at = 0;           // DirtyRanges::now() at the last load
  uint64_t used_frame = 0;          // the frame of the last binding
  uint64_t base_hash = 0;           // with HostTextures::hash_loads: the guest base data's hash at the last load
  uint64_t bytes = 0;               // host bytes of every level and layer
  // The number of its views as they are now, never used twice: whoever kept a view for a number still has the right
  // one while the texture's number is that (a new texture may get an old one's address, and the driver may give a new
  // view an old one's handle).
  uint64_t serial = 0;
};

// A load of a guest texture as a load hook is told it (task T-0226), after T-0042's load read the guest data and
// before its texels are copied into the image. NativeXRenderer's GuestTextures does the same with its texture patcher
// (D142, D160: the game's own pictures written over a texture's), its upscalers (D200) and its HD pack (D149: a
// larger picture drawn in place of the texture).
// The host texels of a load for the hooks, read from guest memory when one of them first looks (`levels->`,
// `*levels`): a load that no hook looks into goes from guest memory straight into the upload memory.
class LoadTexels {
 public:
  LoadTexels() = default;
  LoadTexels(std::vector<resources::LoadedLevel>* levels) : levels_(levels) {}  // there already
  LoadTexels(const resources::LoadPlan& plan, const resources::PhysicalMemory& memory,
             std::vector<resources::LoadedLevel>* levels)
      : levels_(levels), plan_(&plan), memory_(&memory) {}
  explicit operator bool() const { return levels_ != nullptr; }
  std::vector<resources::LoadedLevel>* operator->() const { return get(); }
  std::vector<resources::LoadedLevel>& operator*() const { return *get(); }

 private:
  friend class HostTextures;
  std::vector<resources::LoadedLevel>* get() const {
    if (plan_) {
      *levels_ = resources::load_levels(*plan_, *memory_).levels;
      plan_ = nullptr;
      note();
    }
    return levels_;
  }
  void note() const {
    for (const resources::LoadedLevel& level : *levels_) {
      before_.push_back({level.data.size(), resources::hash_bytes(level.data.data(), level.data.size())});
    }
  }
  std::vector<resources::LoadedLevel>* levels_ = nullptr;
  mutable const resources::LoadPlan* plan_ = nullptr;  // null: the levels are read
  const resources::PhysicalMemory* memory_ = nullptr;
  mutable std::vector<std::pair<size_t, uint64_t>> before_;  // the size and hash of each level before a hook's change
};

struct GuestTextureLoad {
  const HostTexture* texture = nullptr;  // its key, image, guest ranges
  bool base = false, mips = false;       // the parts loaded now: level 0, levels 1 and up
  // Task T-0232: a load HostTextures::reload asked for, of a texture loaded before, with no announcement over its base
  // since that load: as far as the announcements tell, its guest base data is the same. NativeXRenderer's Patch with
  // `again` true (D160), which it knows by its hash of the data.
  bool again = false;
  // The guest bytes of the base level as they are now (guest physical memory, in the guest's own layout: tiled when
  // the key is, big endian words). Null with size 0 when the base is not loaded now.
  const uint8_t* guest_base = nullptr;
  uint64_t guest_base_size = 0;
  // The host texels about to be copied, as T-0042's load made them (tight rows of blocks of the host format, per
  // level, [slice][z][y][row]). A patch writes into their bytes; it must not change a size. Looking at them costs the
  // drawing thread their reading and two copies: a hook asks for the key first.
  LoadTexels levels;
  // The view drawn in place of the texture's own for unsigned bindings (an upscale or an HD picture). The hook is
  // given the one in use now (null: the texture's own) and may set another or null. A view set must be of the view
  // type of the texture's own (desc.view_type), in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL whenever a draw samples
  // it, and live until the hook is told it was released (TextureLoadHook::released).
  VkImageView view = VK_NULL_HANDLE;
};

// A feature's hook at each load of a guest texture (task T-0226). HostTextures::add_load_hook.
class TextureLoadHook {
 public:
  virtual ~TextureLoadHook() = default;
  // At each load that read its data (a load T-0042 refused is not told), on the draw's thread, while a draw records:
  // nothing may be recorded here. The hooks are told in the order they were added; each sees what the ones before it
  // changed.
  virtual void load(GuestTextureLoad& load) = 0;
  // A view this hook gave is no longer drawn by the texture of `key` (a later load set another, or the texture was
  // freed). The GPU is done with it once the queue passed `point` (0: now). Told at the next submit, or when the
  // textures are destroyed.
  virtual void released(const resources::TextureKey& key, VkImageView view, uint64_t point) {
    (void)key, (void)view, (void)point;
  }
};

struct HostTexturesConfig {
  VkDeviceSize staging_bytes = VkDeviceSize(32) << 20;
  // Threads that read the texels out of guest memory while the calling thread goes on. With any, finish_loads must be
  // called before the submit of what `update` recorded, and before the guest may write its memory again. 0: `update`
  // reads them itself.
  uint32_t load_workers = 0;
};

class HostTextures {
 public:
  HostTextures() = default;
  HostTextures(const HostTextures&) = delete;
  HostTextures& operator=(const HostTextures&) = delete;
  ~HostTextures() { destroy(); }

  // Makes the staging ring and the placeholders (one recorded submit on `queue`, waited for).
  bool create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
              const HostTexturesConfig& config, std::string* error);
  // The GPU must be done with every texture.
  void destroy();

  // The texture of a key, made the first time (not loaded). nullptr when the key has no image (texture_image_desc)
  // or making it failed; such a key is not tried again.
  HostTexture* find_or_create(const resources::TextureKey& key);

  // A diagnosis of the glue: with hash_loads on, each load of a base level hashes its guest data, and
  // changed_since_load gives the base addresses (up to `limit`) of the textures bound in `frame` whose guest base
  // data no longer hashes as at their last load: data the CPU wrote after the load that the frame drew with.
  bool hash_loads = false;
  uint32_t changed_since_load(uint64_t frame, const resources::PhysicalMemory& memory,
                              std::vector<uint32_t>& addresses, uint32_t limit) const;
  // Loads the texture when it was never loaded or when an announcement since its load overlaps its guest bytes, and
  // records the copies into `cmd` (outside a render pass) with the barriers that make the image readable by the
  // shaders of the draws after it. Returns false when the load failed; the texture then keeps its old data.
  bool update(VkCommandBuffer cmd, HostTexture& texture, const resources::DirtyRanges& dirty,
              const resources::PhysicalMemory& memory);
  // Returns when the texels of every update so far were read from guest memory (HostTexturesConfig::load_workers).
  void finish_loads() { workers_.finish(); }
  // Whether update would record anything for the texture now: it was never tried, a reload was asked for, or an
  // announcement since its last try overlaps the bytes its load reads. A draw ends its render pass before the update
  // only then.
  static bool needs_update(const HostTexture& texture, const resources::DirtyRanges& dirty);
  // Task T-0232 (NativeXRenderer's D160, after Reborn's RepatchTextures): the texture is loaded again at its next
  // update, as if an announcement overlapped every guest byte its load reads, so the load hooks are told the load with
  // `base` true (and GuestTextureLoad::again) and may write their texels again. Nothing is recorded here: the copies
  // go into the command buffer of the next update, the next draw that binds the texture. On the draw's thread, at any
  // time: between draws, or from a hook's `load` of another texture or of this one (asked during its own load, it is
  // loaded once more at its next update). By key: false when the key has no texture with an image (never bound,
  // refused, or evicted); such a texture is loaded from its guest data at its next binding anyway.
  bool reload(const resources::TextureKey& key);
  void reload(HostTexture& texture);
  // The view a binding samples when it has no texture (opaque white), by dimension; `packed`: the zero words of a
  // depth resolve read as k_8_8_8_8 before they are written (D64).
  VkImageView placeholder(ViewDimension dimension) const { return placeholder_views_[uint32_t(dimension)]; }
  VkImageView placeholder_packed() const { return packed_view_; }

  // After the submit that holds the recorded copies (and every submit of the draws).
  void submitted(uint64_t point);

  // A feature's hook at each load (task T-0226). The hook must live until it is removed or the textures destroyed.
  void add_load_hook(TextureLoadHook* hook);
  void remove_load_hook(TextureLoadHook* hook);
  size_t load_hooks() const { return hooks_.size(); }
  // Once a frame, after the frame's last submit: textures not bound in the last `keep_frames` frames are destroyed
  // once the GPU is past that submit. `keep_frames` must be at least the frames in flight. Returns how many were
  // destroyed: a TextureBindings that holds pointers to them must then be reset (TextureBindings::reset), else a
  // binding whose key did not change keeps a destroyed texture.
  uint32_t evict(uint64_t frame, uint64_t keep_frames);
  // Marks a texture bound in `frame` (TextureBindings does it).
  static void use(HostTexture& texture, uint64_t frame) { texture.used_frame = frame; }
  // Raised whenever a texture went, its views changed or a reload was asked for: what somebody found by a key or kept
  // about a texture before that has to be looked at again (draw_textures.h). Never the same again.
  uint64_t generation() const { return generation_; }
  bool block_compression() const { return device_ && device_->features.texture_compression_bc; }

  struct Stats {
    uint64_t textures = 0, host_bytes = 0;  // alive now
    uint64_t made = 0, refused = 0, failed_creates = 0;
    uint64_t loads = 0, loaded_bytes = 0, failed_loads = 0, own_buffers = 0;
    double load_ms = 0.0;  // the time spent in loads, those that failed among them
    uint64_t evicted = 0;
    uint64_t refused_formats[64] = {};  // the keys refused, by their guest format
    // Task T-0226: loads told to the load hooks, those whose texels a hook changed, views given and released.
    uint64_t hooked_loads = 0, patched_loads = 0, replaced = 0, released = 0;
    // Task T-0232: reloads asked for (reload calls that found a texture), and loads made while one was asked.
    uint64_t reloads_asked = 0, reloads = 0;
  };
  const Stats& stats() const { return stats_; }
  backend::Device* device() const { return device_; }

 private:
  static uint64_t base_hash(const HostTexture& t, const resources::PhysicalMemory& memory);
  bool make(HostTexture& texture);
  void free(HostTexture& texture);
  bool make_placeholder(VkCommandBuffer cmd, ViewDimension dimension, uint32_t texel, backend::Image& image,
                        VkImageView& view);
  void retire(bool wait_all);
  // The load hooks at a load (update), and the view a texture draws after it. `levels` holds the texels afterwards
  // when a hook looked at them (or when it held them before), else it is empty.
  bool tell_hooks(HostTexture& t, const resources::LoadPlan& plan, std::vector<resources::LoadedLevel>& levels,
                  bool base, bool mips, bool again, const resources::PhysicalMemory& memory);
  void set_replacement(HostTexture& t, VkImageView view, TextureLoadHook* by);
  void release(const HostTexture& t);
  struct KeyHash {
    size_t operator()(const resources::TextureKey& k) const;
  };
  struct KeyEqual {
    bool operator()(const resources::TextureKey& a, const resources::TextureKey& b) const;
  };
  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  backend::Queue* queue_ = nullptr;
  backend::Staging staging_;
  LoadWorkers workers_;
  std::vector<VkBufferImageCopy> regions_;  // of the last load, kept for its memory
  std::unordered_map<resources::TextureKey, std::unique_ptr<HostTexture>, KeyHash, KeyEqual> textures_;
  backend::Image placeholders_[4];  // 2D array, 3D, cube, packed
  VkImageView placeholder_views_[3] = {};
  VkImageView packed_view_ = VK_NULL_HANDLE;
  struct Own {
    backend::Buffer buffer;
    uint64_t point;
  };
  std::vector<Own> own_;
  struct Dead {
    backend::Image image;
    VkImageView views[2];
    uint64_t point;
  };
  std::vector<Dead> dead_;
  std::vector<TextureLoadHook*> hooks_;
  // Views a hook gave that are no longer drawn: told to the hook at the next submit, whose point is past every draw
  // recorded with them.
  struct Released {
    TextureLoadHook* hook;
    resources::TextureKey key;
    VkImageView view;
  };
  std::vector<Released> released_;
  uint64_t last_point_ = 0;
  uint64_t serials_ = 0, generation_ = 1;
  Stats stats_;
};

}  // namespace bf::render::draw
