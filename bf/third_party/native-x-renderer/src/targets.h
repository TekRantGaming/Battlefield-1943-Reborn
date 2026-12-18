// NativeXRenderer - host render targets and the textures that hold resolve results (internal).
//
// There is no EDRAM. A guest surface (render target or depth) becomes a host texture of its own size at
// the render scale (scale.h), keyed by what the surface object says: EDRAM base, pitch, MSAA, format and
// size; in a tiled pass the renderer gives it the size of all the tiles (D60). Host targets have one
// sample: the game's MSAA is not brought over (D31, D60). A resolve copies a host render target into a host
// texture registered for the destination guest texture (address, format, size), also at the render scale,
// which later draws sample and Present shows; guest memory is not written. The resolve of a multisampled surface
// whose EDRAM was last written through a single-sampled one reads that one's target, its pixels averaged as the
// samples are (D95).
//
// With an upscaler (D49), the main 3D view's targets of the game's output size have a second host texture
// at a lower scale, the reduced scale: the view draws into those, and the upscaler brings the result to the
// render scale for what follows. Resolved textures stay at the render scale.
//
// Shadow maps (D92) can have a scale of their own, the shadow scale: a depth surface drawn or cleared with no
// color surface bound, which is not of the game's output size, is marked a shadow map, and its host target, and the
// textures resolved from it, are at the shadow scale.
//
// Both kinds are freed after a while unused (D52): each new area brings surfaces and resolve destinations
// of its own (the journal's pages are at a new address in each level), and nothing else would free them.
//
// A resolved texture stands for guest memory that the resolve did not write. When the CPU writes that memory,
// the resolved texture is invalidated, and fetches read the guest's data there again (D70). Allocating or
// releasing the memory does not change its data, on the console or in the SDK: a resolved texture outlives
// that (D74). The memory's invalidation callbacks report both, the CPU's writes with a range around the
// written page and the others with their exact range; for those, the guest's data is compared with what it
// was at the resolve.

#pragma once

#include <native_x_renderer/native_x_renderer.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Texture.h"
#include "TextureView.h"
#include "scale.h"

namespace native_x_renderer {

class GuestMemory;

// A guest surface as its D3D surface object describes it (XGSetSurfaceHeader).
struct GuestSurface {
  uint32_t object = 0;
  uint32_t surface_info = 0;  // RB_SURFACE_INFO: pitch, MSAA
  uint32_t info = 0;          // RB_COLOR_INFO or RB_DEPTH_INFO: EDRAM base, format
  uint32_t width = 0, height = 0;
  bool depth = false;

  uint32_t pitch() const { return surface_info & 0x3FFF; }
  uint32_t msaa() const { return (surface_info >> 16) & 3; }  // 0: 1x, 1: 2x, 2: 4x
  uint32_t samples() const { return 1u << msaa(); }
  uint32_t edram_base() const { return info & 0xFFF; }
  uint32_t format() const { return (info >> 16) & 0xF; }
  explicit operator bool() const { return object != 0; }
};

// Reads a surface object where the profile's object layout says (POTCAWE, XDK 5426: +24 RB_SURFACE_INFO, +28
// RB_COLOR_INFO / RB_DEPTH_INFO, +36 the size; GRAW, 2417: +48, +52, +24).
GuestSurface ReadSurface(const uint8_t* base, uint32_t object, bool depth, const ObjectLayout& layout);

struct HostTarget {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView* view = nullptr;  // render target or depth-stencil view
  Diligent::ITextureView* srv = nullptr;
  // Depth targets: the stencil, as an integer texture (D64).
  Diligent::RefCntAutoPtr<Diligent::ITextureView> stencil_srv;
  uint32_t width = 0, height = 0, samples = 1;  // on the host
  uint32_t guest_width = 0, guest_height = 0;
  Diligent::TEXTURE_FORMAT format = Diligent::TEX_FORMAT_UNKNOWN;
  bool depth = false;
  bool depth_float24 = false;  // a depth target of the guest's D24FS8 format, whatever its host format (D103)
  bool reduced = false;  // at the reduced scale (D49)
  bool shadow = false;   // a shadow map, at the shadow scale (D92)
  RenderScale scale;     // host pixels per guest pixel of this target
  uint64_t last_used = 0;  // the frame it was last drawn to, cleared or resolved from (D52)
  uint64_t created_frame = 0;  // the frame it was created in (D128: its first frames' draws wait for their pipelines)
  uint64_t written = 0;    // when it was last drawn to or cleared, in the renderer's order of writes (D95)
  // Color targets: the last draw into it read a depth resolve's words (D64): that texture's address and resolve
  // counter, else 0 (D113).
  uint32_t words_from = 0;
  uint64_t words_from_resolve = 0;
  // Color targets: whether the last draw into it blended (D163: Battlefield 1943's half size layer of its emissive
  // particles is told from its sky's, drawn without blending).
  bool last_draw_blended = false;
  // Host MSAA (13 Nov 2026, "Let's build MSAA 2x and 4x"; renderer.cpp): a target of the output's size has a
  // multisampled twin the draws go into, while everything else (resolves, the effects on the view, clears of a part)
  // keeps reading and writing the one-sample texture above, `samples` still 1. Each is brought up to date from the
  // other only when it is needed and stale: the twin's colour averaged into the texture, one sample of its depth
  // taken; the texture copied into every sample of the twin. The stencil is not carried either way.
  Diligent::RefCntAutoPtr<Diligent::ITexture> msaa_texture;
  Diligent::ITextureView* msaa_view = nullptr;  // render target or depth-stencil view
  Diligent::ITextureView* msaa_srv = nullptr;
  uint32_t msaa_samples = 0;   // what the twin was last made for: 0 never, 1 none wanted, else its samples
  bool msaa_stale = false;     // the one-sample texture was written since the twin was
  bool single_stale = false;   // the twin was drawn into since the one-sample texture was
  // A colour target of a float format: the one-sample texture as it was when it was last made from the twin, kept
  // while something writes it (an effect on the view). The twin then takes the change, added to each of its samples,
  // not the texture: the samples of an edge's pixel stay apart for what the game draws after the effect, and their
  // average is what the effect wrote.
  Diligent::RefCntAutoPtr<Diligent::ITexture> msaa_before;
  bool msaa_delta = false;
};

// A draw's view of a target (renderer.cpp): its multisampled twin, brought up to date, when `multisampled` (every
// target the draw binds has a twin of the same sample count), else its one-sample view, brought up to date.
// `writes`: the draw writes it (a depth target only tested is not made stale).
Diligent::ITextureView* HostMsaaDrawView(HostTarget* target, bool multisampled, bool writes);

// The memory of a texture: its mips, slices and samples, compressed blocks included.
uint64_t TextureBytes(const Diligent::TextureDesc& desc);

// What a pass freeing unused textures freed (D52).
struct Freed {
  uint32_t count = 0;
  uint64_t bytes = 0;
};

class RenderTargets {
 public:
  // The scale a host target is at: the render scale, the reduced one (D49) or the shadow maps' (D92).
  enum class Kind : uint8_t { kRender, kReduced, kShadow };

  void Initialize(Diligent::IRenderDevice* device, const RenderScale& scale);
  // The scale of the reduced targets (D49).
  void SetReducedScale(const RenderScale& scale) { reduced_scale_ = scale; }
  // A live switch of the upscaler or its mode (D804), with the GPU idle: every reduced target is let go (the next view
  // makes them at the new scale). Pointers to them become invalid.
  Freed DropReduced() { return DropKind(Kind::kReduced); }
  // Every target of `kind` let go, with the GPU idle (D804 the reduced ones, D953 the shadow maps' at a new shadow
  // scale): the next draw makes them again. Pointers to them become invalid, the look-ups' caches forget them.
  Freed DropKind(Kind kind);
  // The scale of the shadow maps (D92).
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
  // The host target of a guest surface, created on first use, at the scale of its kind. nullptr for an unknown
  // format.
  HostTarget* Get(const GuestSurface& surface, Kind kind = Kind::kRender);
  // For a multisampled color or depth surface: the single-sampled target of its kind at the render scale or the
  // reduced one whose EDRAM holds the same samples, the most recently written if several (D95, D112, D121). A 4x MSAA pixel is 2x2
  // samples, a 2x one 1x2 (one above the other), stored as that many pixels of a 1x surface with the pitch and the
  // height multiplied by them; `samples_x`, `samples_y` get those factors. nullptr if there is none.
  HostTarget* FindMsaaAlias(const GuestSurface& surface, uint32_t& samples_x, uint32_t& samples_y);
  // For a single-sampled depth surface: the k_8_8_8_8 color target of `kind` at its EDRAM base, with its pitch and one
  // sample, written after `written` (the depth target's last write), the most recently written if several. A draw
  // into it wrote 32-bit words where the depth surface's are: the depth those words hold (D113). nullptr if none.
  HostTarget* FindColorOverDepth(const GuestSurface& depth, Kind kind, uint64_t written);
  // A depth surface found to be a shadow map (D92), and whether one is: the uses that do not show it (a resolve
  // from it) then find its target too.
  void MarkShadow(const GuestSurface& surface) { shadow_surfaces_.insert(SurfaceKey(surface)); }
  bool IsShadow(const GuestSurface& surface) const {
    return !shadow_surfaces_.empty() && shadow_surfaces_.count(SurfaceKey(surface)) != 0;
  }
  size_t count() const { return targets_.size(); }
  uint64_t frame() const { return frame_; }
  uint64_t bytes() const;  // of the host textures, for the log
  // After a frame: every 600 frames, the targets not used for `unused_frames` are freed. Pointers to them
  // become invalid.
  Freed EndFrame(uint64_t unused_frames);

 private:
  // A surface as targets are keyed: depth, EDRAM base, pitch, MSAA, storage format, size.
  using SurfaceTuple = std::tuple<bool, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>;
  using Key = std::tuple<SurfaceTuple, Kind>;
  static SurfaceTuple SurfaceKey(const GuestSurface& surface);
  Diligent::IRenderDevice* device_ = nullptr;
  bool depth_unorm24_ = true;  // the device has D24_UNORM_S8_UINT depth targets (D103)
  RenderScale scale_, reduced_scale_, shadow_scale_;
  std::map<Key, HostTarget> targets_;
  std::array<std::pair<Key, HostTarget*>, 8> recent_{};
  uint32_t recent_next_ = 0;
  struct ColorRun {
    uint32_t base = 0, pitch = 0;
    Kind kind{};
    uint64_t generation = 0;
    std::vector<HostTarget*> targets;
  };
  std::array<ColorRun, 4> color_runs_{};
  uint32_t color_run_next_ = 0;
  uint64_t targets_generation_ = 1;
  std::set<SurfaceTuple> shadow_surfaces_;
  uint64_t frame_ = 0;
};

// A host texture holding what resolves wrote to a guest texture: a 2D array, one slice per slice of a
// stacked guest texture, or a cube, one slice per face (resolves write one slice or face each, D51).
struct ResolvedTexture {
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
  Diligent::ITextureView* srv = nullptr;  // slice 0 as a 2D texture (presenting); none for a cube
  uint32_t width = 0, height = 0, slices = 1;  // on the host
  uint32_t guest_width = 0, guest_height = 0;
  uint32_t guest_format = 0;
  RenderScale scale;    // host pixels per guest pixel: the render scale, or the shadow scale (D92)
  bool shadow = false;  // resolved from shadow maps, at the shadow scale (D92)
  Diligent::TEXTURE_FORMAT format = Diligent::TEX_FORMAT_UNKNOWN;
  bool cube = false;
  uint32_t address = 0;       // the guest texture's GPU address
  uint32_t guest_bytes = 0;   // what it covers in guest memory from there, as of its last resolve
  // The guest memory it covers was allocated again or written by the CPU since its last resolve (D70).
  bool invalidated = false;
  // That memory is marked written by the GPU and watched in the mirror, as of its last resolve (D70). It stays so
  // until a watch reports it, which invalidates the texture.
  bool watched = false;
  uint64_t last_resolve = 0;  // resolve counter, to find the newest at an address
  uint64_t last_used = 0;     // the frame it was last resolved to, sampled or presented (D52)
  uint64_t last_resolve_frame = 0;  // the frame of its last resolve, for the log
  // The guest's data in the memory it covers, as of the resolve that started watching it (D74).
  uint64_t guest_hash = 0;
  // Its memory was allocated, released, reprotected or read into with its data unchanged when the renderer saw it:
  // the frame at which it is hashed again before its memory is marked a resolve's again (0: none). A file read
  // reports its range before it writes it.
  uint64_t recheck_frame = 0;
  // D606: the guest allocation its memory was part of when that hash was taken (its base and size; 0: none found).
  // Allocated again as another allocation, the memory holds what the game put there since, not the resolve.
  uint32_t allocation_base = 0, allocation_size = 0;

  // Every slice as a 2D array, as the translated shaders sample 2D and stacked textures (not a cube).
  Diligent::ITextureView* ArrayView() const { return cube ? nullptr : array_view_; }
  // The six faces as a cube, for a cube texture.
  Diligent::ITextureView* CubeView() const { return cube ? array_view_ : nullptr; }
  // A render target view of one slice. Created on first use.
  Diligent::ITextureView* SliceView(uint32_t slice);

  // A depth resolve into a k_24_8 or k_24_8_FLOAT texture writes depth and stencil as 32-bit words, which a
  // fetch may read as k_8_8_8_8 to get the stencil (GRAW's objective outline). The host texture holds the
  // depth; once a fetch reads it as k_8_8_8_8 (`read_packed`), the depth resolves into it also write the
  // words, as RGBA8, here (D64).
  bool read_packed = false;
  bool packed_written = false;  // by the newest resolve into this texture
  // D140: a draw read its guest memory as vertices in the frame of a resolve into it: its resolves are also written
  // into the guest memory mirror (Blitter::WriteToMirror), as the guest's resolves write memory.
  bool vertex_data = false;
  // D155: the newest resolve's place in guest memory (the mirror write's fields), so that the first draw found reading
  // it as vertices gets its texels written into the mirror right away rather than from its next resolve on.
  struct GuestLayout {
    uint32_t address = 0, width = 0, height = 0, pitch = 0, guest_format = 0, endian = 0, slice = 0;
    bool tiled = false, valid = false;
    float scale_x = 1.0f, scale_y = 1.0f;
  } last_layout;
  Diligent::ITextureView* PackedArrayView() const { return packed_array_view_; }
  // A render target view of one slice of the packed texture, which is created on first use.
  Diligent::ITextureView* PackedSliceView(Diligent::IRenderDevice* device, uint32_t slice);

 private:
  friend class ResolvedTextures;
  Diligent::ITextureView* array_view_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::ITextureView> slice_0_;
  std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> slice_views_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> packed_;
  Diligent::ITextureView* packed_array_view_ = nullptr;
  std::vector<Diligent::RefCntAutoPtr<Diligent::ITextureView>> packed_slice_views_;
};

class ResolvedTextures {
 public:
  void Initialize(Diligent::IRenderDevice* device, const RenderScale& scale) {
    device_ = device;
    scale_ = scale;
    shadow_scale_ = scale;
  }
  // The scale of the textures resolved from shadow maps (D92).
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
  // Watches the guest memory the resolved textures cover, through the invalidation callbacks of the memory
  // `memory` mirrors (D70, D74); nullptr stops. The callbacks report on guest threads; the ranges are applied on
  // the renderer's thread, by the next call below.
  void Watch(GuestMemory* memory);
  // `address` is the GPU (physical) base address, as fetch constants hold it; the size is the guest
  // texture's, `slices` 6 for a cube. Created on first use, at the render scale, or with `shadow` at the shadow
  // scale (resolved from shadow maps, D92); nullptr for an unknown format.
  ResolvedTexture* GetOrCreate(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                               uint32_t slices, bool cube = false, bool shadow = false);
  ResolvedTexture* Find(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                        uint32_t slices, bool cube = false, bool shadow = false);
  // The texture most recently resolved to `address`, whatever its format and size; with `cube`, only
  // among the cube textures, or only among the others. nullptr if that one was invalidated (D70): the guest
  // memory holds newer data.
  ResolvedTexture* FindNewest(uint32_t address);
  ResolvedTexture* FindNewest(uint32_t address, bool cube);
  // After a resolve into `texture`, which covers `guest_bytes` of guest memory: the newest at its address,
  // valid again, and that memory watched (D70).
  void Touch(ResolvedTexture* texture, uint32_t guest_bytes);
  // Sampled or presented this frame (D52).
  void MarkUsed(ResolvedTexture* texture) { texture->last_used = frame_; }
  // Invalidates the textures the guest memory ranges queued by the watch overlap: always for a CPU write, else if the
  // guest's data there changed since the resolve (D74). The calls above apply them first; cheap when none is queued.
  void ApplyInvalidations() {
    if (has_pending_.load(std::memory_order_acquire)) ApplyPending();
  }
  // Once a frame (EndFrame): the textures kept with their data unchanged are hashed again, then watched again or
  // invalidated.
  void RecheckKept();
  // D607: a standing resolve whose guest memory is not the allocation it was resolved into any more (released, or
  // allocated again) is dropped, whether or not the change was reported.
  void SweepAllocations();
  // Changes whenever what FindNewest returns may have changed (D83): a texture created, resolved to, invalidated or
  // freed.
  uint64_t generation() const { return generation_; }
  // A fetch found no valid resolved texture at `address`: if a resolve wrote there and its texture was invalidated
  // (D70) or freed (D52) since, the draw reads the guest's memory, which no resolve wrote. Counted, and the first
  // such addresses logged: the diagnosis of a texture the game resolved once and still samples.
  void NoteGuestRead(uint32_t address);
  // D140: the resolved texture, still valid (not invalidated) and resolved this frame or the last, whose guest memory
  // overlaps [begin, begin + size), if any: a vertex fetch there reads memory only that resolve wrote. A binary search
  // in an index of the textures by address, rebuilt when generation() changes.
  ResolvedTexture* VertexSource(uint32_t begin, uint32_t size);
  uint64_t frame() const { return frame_; }
  GuestMemory* memory() const { return memory_; }
  uint32_t TakeGoneReads() {
    uint32_t reads = gone_reads_;
    gone_reads_ = 0;
    return reads;
  }
  size_t count() const { return textures_.size(); }
  // Textures invalidated since the last call, for the log.
  uint32_t TakeInvalidated() {
    uint32_t invalidated = invalidated_;
    invalidated_ = 0;
    return invalidated;
  }
  // Textures kept since the last call: their memory was allocated, released or reprotected, its data unchanged
  // (D74).
  uint32_t TakeKept() {
    uint32_t kept = kept_;
    kept_ = 0;
    return kept;
  }
  uint64_t bytes() const;  // of the host textures, for the log
  // After a frame: every 600 frames, the textures not used for `unused_frames` are freed if invalidated, or while
  // all the resolved textures take more than `keep_bytes`, the least recently used first (D96). Pointers to them
  // become invalid.
  Freed EndFrame(uint64_t unused_frames, uint64_t keep_bytes);
  // D953: every texture resolved from shadow maps let go, with the GPU idle, for a new shadow scale; the next
  // resolve makes them again at it. Pointers to them become invalid.
  Freed DropShadow();

 private:
  using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, bool, bool>;
  // The memory's invalidation callback: queues the range. `exact_range`: not a CPU write (an allocation, a
  // release, a protection change, a file read).
  static std::pair<uint32_t, uint32_t> OnMemoryInvalidated(void* context, uint32_t start, uint32_t length,
                                                           bool exact_range);
  uint64_t HashGuest(const ResolvedTexture& texture) const;
  ResolvedTexture* Newest(uint32_t address, uint32_t cube);

  Diligent::IRenderDevice* device_ = nullptr;
  RenderScale scale_, shadow_scale_;
  std::map<Key, ResolvedTexture> textures_;
  // VertexSource's index: (address, end, texture), by address; rebuilt when index_dirty_.
  struct Span {
    uint32_t address;
    uint64_t end;
    ResolvedTexture* texture;
  };
  std::vector<Span> index_;
  bool index_dirty_ = true;
  // Newest's look-ups, valid while no texture at their address (by its slot in changed_) changed and none was freed.
  void Changed(uint32_t address) { changed_[(address >> 12) & 1023] = ++generation_; }
  std::array<uint64_t, 1024> changed_{};
  uint64_t freed_generation_ = 0;
  struct NewestFound {
    uint32_t address = 0;
    uint32_t cube = 0;
    uint64_t generation = 0;
    ResolvedTexture* texture = nullptr;
  };
  std::array<NewestFound, 256> newest_{};
  uint64_t counter_ = 0;
  uint64_t generation_ = 1;
  uint64_t frame_ = 0;
  GuestMemory* memory_ = nullptr;
  void* watch_ = nullptr;
  std::mutex pending_mutex_;
  struct Range {
    uint32_t first, last;
    bool cpu_write;
  };
  std::vector<Range> pending_;  // guarded by pending_mutex_
  std::vector<Range> applying_;
  std::atomic<bool> has_pending_{false};
  void ApplyPending();
  bool recheck_pending_ = false;
  void Invalidate(ResolvedTexture& texture, bool cpu_write, uint32_t range_first, uint32_t range_last);
  uint32_t invalidated_ = 0, logged_invalidations_ = 0, kept_ = 0, logged_kept_ = 0;
  uint32_t logged_reallocated_ = 0;  // D606
  uint32_t logged_swept_ = 0;  // D607
  // The addresses resolves wrote whose textures are gone (invalidated or freed), until a resolve writes there again.
  struct Gone {
    uint32_t width, height, format;
    uint64_t last_resolve_frame, gone_frame;
    bool freed;
    bool logged;
  };
  std::map<uint32_t, Gone> gone_;
  uint32_t gone_reads_ = 0, logged_gone_reads_ = 0;
  void NoteGone(const ResolvedTexture& texture, bool freed);
};

// Whether a fetch of this guest format can read what a resolve wrote: not a block-compressed one, as a resolve never
// writes blocks of 4x4 texels; such a fetch reads the guest's data even at a resolve destination's address (D70).
bool ResolvableFormat(uint32_t texture_format);

// Host formats for guest formats (as the SDK's Vulkan backend chooses them). D24S8 depth is D24_UNORM_S8_UINT where the
// device has it as a depth target it can sample (`unorm24`), D32_FLOAT_S8X24_UINT otherwise, as D24FS8 always is (D103).
Diligent::TEXTURE_FORMAT HostColorFormat(uint32_t color_render_target_format);
Diligent::TEXTURE_FORMAT HostDepthFormat(uint32_t depth_render_target_format, bool unorm24);
// Whether the device has D24_UNORM_S8_UINT as a depth target it can sample (AMD's drivers do not, D103).
bool DepthUnorm24Supported(Diligent::IRenderDevice* device);
Diligent::TEXTURE_FORMAT HostTextureFormat(uint32_t texture_format);

// D139: targets in a host format wider than the guest's (16-bit fixed point and 7e3 float as half floats, D130; the
// 16-bit float formats, which have no NaN on the Xenos) keep the guest format's range, NaN as 0: draws clamp their
// color (the blending source) as the Xenos does, and copies from a 16-bit fixed-point target clamp what they read.
// NXR_D139=0 turns it off (to compare).
bool Fixed16Range();
// A draw into a target of this guest color format: the range its color is kept within (low color, low alpha, high
// color, high alpha; the SDK's GetPSIColorFormatInfo values), or false for a format the host keeps as the guest does.
bool GuestColorRange(uint32_t color_render_target_format, float range[4]);

}  // namespace native_x_renderer
