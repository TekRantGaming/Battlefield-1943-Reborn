// The resolve registry of the native draw (task T-0041, item 5 of docs/renderer-draw.md "What is left", the
// registry half): the host textures that hold what resolves wrote, keyed by address, format, size, slices, cube and
// shadow, as NativeXRenderer's ResolvedTextures keeps them (targets.h and targets.cpp of its tree), on our backend.
//
// A resolve copies a host target into the texture registered for its destination; guest memory is not written.
// Fetches then sample the newest texture resolved to their address instead of the guest's data there. The rules:
//
// - get_or_create: a texture of the key, made on first use: a 2D array of the slices, or a cube of 6, at the render
//   scale, or with `shadow` at the shadow scale (D92). A cube takes the smaller axis of its scale for both (its faces
//   are square). A format with no host format, or an image that could not be made, keeps its entry without an image
//   and is never tried again.
// - touch, after each resolve into a texture: the newest at its address (a resolve counter), valid again, its
//   guest bytes noted, and the guest's data there hashed when the texture was not watched or its bytes changed.
// - find_newest(address): the texture of any key at the address with the newest resolve; with `cube` only among
//   the cubes, or only among the others. None when that newest one was invalidated.
// - Invalidation (D70, D74): the ranges announced to note_range (a CPU write, or an allocation, release,
//   protection change or file read, which keeps the data) are applied by the next call. A CPU write overlapping a
//   texture's guest bytes invalidates it; any other change invalidates it only when its guest data no longer hashes
//   as at the resolve, and otherwise the texture is hashed again two frames on (D127): invalidated then if its data
//   changed or its memory is no longer allocated for writes, else watched again.
// - end_frame: every 600 frames, the textures not used for `unused_frames` frames are freed when invalidated, and the
//   others, least recently used first, while all the resolved textures take more than `keep_bytes` (D52, D96).
// - vertex_source (D140): the texture still valid and resolved this frame or the last whose guest bytes overlap a
//   range a draw reads as vertices, from an index rebuilt when a texture's bytes change or one is freed. NativeXRenderer
//   gives up after the four nearest, ours does not (resolved_textures.cpp).
// - A texture whose resolves copy a whole target may show a picture which that target drew itself, in place of its own
//   image (given.h, class Given, which does all of that). Whoever binds a texture takes view() and the use of what it
//   shows, not `array_view` and `use`.
//
// NativeXRenderer is told of the changes by the SDK's page watch, which reports a CPU write with the page around it.
// Ours is told by note_range, with the ranges the caller gives: the glue rounds a CPU write to its pages
// (resolve_page_range) to keep NativeXRenderer's rule. Left out: the log, and the count of reads of an address whose
// texture is gone (NoteGuestRead), which only feeds the log.
//
// Without a device (create with nullptr: the CPU test) no image is made and every other rule runs; the host size and
// bytes are still those an image would have.
//
// Threads: note_range may be called from any thread. Everything else from one thread at a time.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

#include "../../backend/backend.h"
#include "targets.h"

namespace bf::render::draw {

// The host format of a resolve destination's guest texture format (NativeXRenderer's HostTextureFormat), in
// Vulkan's values (DiligentCore's mapping). VK_FORMAT_UNDEFINED for a format a resolve cannot go to.
VkFormat resolve_host_format(uint32_t texture_format);
// Bytes of one texel of such a host format; 0 for VK_FORMAT_UNDEFINED.
uint32_t resolve_texel_bytes(VkFormat format);
// Whether a fetch of this guest format can read what a resolve wrote: a format of one texel row per block (not DXT,
// DXN, CTX1 and the like).
bool resolvable_format(uint32_t texture_format);
// The bytes a resolve destination covers in guest memory from its address: the base level with every slice or face,
// laid out as its fetch constant says (dword 0 the pitch and tiling, dword 5 the packed mips flag).
uint32_t resolve_guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                             uint32_t slices, bool cube);

struct ResolvedTexture {
  backend::Image image;
  VkImageView array_view = VK_NULL_HANDLE;  // every slice as a 2D array, or the six faces as a cube
  VkImageView slice0 = VK_NULL_HANDLE;      // slice 0 as a 2D image (presenting); none for a cube
  bool made = false;                        // it has an image (always without a device, when the format has one)
  uint32_t width = 0, height = 0, slices = 1;  // on the host
  uint32_t guest_width = 0, guest_height = 0;
  uint32_t guest_format = 0;
  RenderScale scale;
  bool shadow = false;
  bool full = false;  // resolved from a TargetKind::kFull: at the full scale
  VkFormat format = VK_FORMAT_UNDEFINED;
  bool cube = false;
  uint32_t address = 0;      // the guest texture's GPU address
  uint32_t guest_bytes = 0;  // what it covers in guest memory from there, as of its last resolve
  bool invalidated = false;  // that memory holds newer data (D70)
  bool watched = false;      // its memory counts as the resolve's, as of its last resolve (D70)
  uint64_t last_resolve = 0;        // the resolve counter at its last resolve
  uint64_t last_used = 0;           // the frame it was last resolved to, sampled or presented (D52)
  uint64_t last_resolve_frame = 0;  // the frame of its last resolve
  uint64_t guest_hash = 0;          // the guest's data in its memory when it started to be watched (D74)
  uint64_t recheck_frame = 0;       // the frame it is hashed again at (0: none, D127)
  uint64_t serial = 0;              // its number, never used twice: a later texture may get this one's place in memory

  // D64: a depth resolve that a fetch reads as k_8_8_8_8 also writes its depth and stencil words into an RGBA8 copy
  // of the texture's size, once `read_packed` is set.
  bool read_packed = false;
  bool packed_written = false;
  bool vertex_data = false;  // D140: a draw read its memory as vertices in the frame of a resolve into it
  struct GuestLayout {       // D155: the newest resolve's place in guest memory
    uint32_t address = 0, width = 0, height = 0, pitch = 0, guest_format = 0, endian = 0, slice = 0;
    bool tiled = false, valid = false;
    float scale_x = 1.0f, scale_y = 1.0f;
  } last_layout;

  backend::Image packed;
  VkImageView packed_array_view = VK_NULL_HANDLE;
  bool packed_made = false;
  // Where the last use left the image, and its packed copy: every slice alike (host_resolve.h, resolved_use).
  using Use = ImageUse;
  Use use, packed_use;
  std::vector<VkImageView> slice_views, packed_slice_views;  // made on first use

  // The pictures a target draws for it (given.h). `shown`: the one that readers take in place of `image`, or null.
  // `mixed`: the newest slices lie in several images, so that no draw may read it before Given::settle.
  std::shared_ptr<TargetPicture> pictures[2];
  TargetPicture* shown = nullptr;
  bool mixed = false;
  bool image_gone = false;  // `image` was let go meanwhile
  uint64_t image_used = 0;  // the frame a resolve last wrote it in, with pictures
  VkImageView view() const { return shown ? shown->array_view : array_view; }
  VkImage view_image() const { return shown ? shown->image.handle : image.handle; }
  VkFormat view_format() const { return shown ? shown->format : format; }
  Use& view_use() { return shown ? shown->use : use; }
  uint64_t view_serial() const { return shown ? shown->serial : serial; }

  // Numbers, one for each guest texel, and no picture (TargetKind::kData): at the guest's size, whatever the scale.
  bool data = false;
  // Its texels in the order of their bytes, for a fetch that reads what a tiled resolve wrote as if it lay in rows
  // (as_read). Made and written with the vertices (HostSession::write_vertex_texture), of the resolve that its
  // last_resolve says. Null: nothing needed it.
  std::unique_ptr<ResolvedTexture> rows;

  uint64_t bytes() const;  // host bytes of the texture, its packed copy, its rows and its pictures
};

// What a fetch of these words reads of `texture`, the newest at its address: its rows, when the resolve was tiled and the
// fetch is not, over the same pitch and size; else the texture itself. So the game steps the light of its particles on
// from the frame before (vertex_resolves.h, "The light of the frame before").
ResolvedTexture& as_read(ResolvedTexture& texture, const uint32_t (&words)[6]);

struct ResolvedFreed {
  uint32_t count = 0;
  uint64_t bytes = 0;
};

class ResolvedTextures {
 public:
  ResolvedTextures() = default;
  ResolvedTextures(const ResolvedTextures&) = delete;
  ResolvedTextures& operator=(const ResolvedTextures&) = delete;
  ~ResolvedTextures() { destroy(); }

  // `device` and `allocator` nullptr: no images (the CPU test). The shadow scale starts equal to `scale`.
  void create(backend::Device* device, backend::Allocator* allocator, const RenderScale& scale);
  // The GPU must be done with every texture.
  void destroy();
  void set_shadow_scale(const RenderScale& scale) { shadow_scale_ = scale; }
  void set_full_scale(const RenderScale& scale) { full_scale_ = scale; }

  // Whether guest physical memory [first, last] is allocated, readable and writable (for D127's recheck).
  using Allocated = std::function<bool(uint32_t first, uint32_t last)>;
  // The guest memory the hashes read; `memory.data` nullptr stops watching (no hashes, nothing counts as watched).
  void watch(const uint8_t* memory, uint64_t size, Allocated allocated);
  // A change of guest physical memory [first, first + size): `cpu_write` a write by the CPU, else an allocation, a
  // release, a protection change or a file read. Applied by the next call below. Any thread.
  void note_range(uint32_t first, uint32_t size, bool cpu_write);

  ResolvedTexture* get_or_create(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                                 uint32_t slices, bool cube = false, bool shadow = false, bool data = false,
                                 bool full = false);
  ResolvedTexture* find(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height, uint32_t slices,
                        bool cube = false, bool shadow = false);
  ResolvedTexture* find_newest(uint32_t address) { return newest(address, 2); }
  // Whether any texture is kept at the address, made or not, valid or not (a diagnosis of the glue).
  bool any_at(uint32_t address) const {
    if (!addresses_.has(address, address)) return false;
    const auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, 0});
    return it != textures_.end() && std::get<0>(it->first) == address;
  }
  ResolvedTexture* find_newest(uint32_t address, bool cube) { return newest(address, cube ? 1 : 0); }
  // Both at once: find_newest(address, false) and find_newest(address, true).
  void find_newest(uint32_t address, ResolvedTexture*& flat, ResolvedTexture*& cube);
  void touch(ResolvedTexture* texture, uint32_t guest_bytes);
  void mark_used(ResolvedTexture* texture) { texture->last_used = frame_; }
  void apply_invalidations() {
    if (has_pending_.load(std::memory_order_acquire)) apply_pending();
  }
  // Changes whenever what find_newest returns may have changed: a texture made, resolved to, invalidated or freed.
  uint64_t generation() const { return generation_; }
  ResolvedTexture* vertex_source(uint32_t begin, uint32_t size);

  // A render target view of one slice of a texture, or of its packed copy (made with it on first use; not for a
  // cube). VK_NULL_HANDLE without an image.
  VkImageView slice_view(ResolvedTexture& texture, uint32_t slice);
  VkImageView packed_slice_view(ResolvedTexture& texture, uint32_t slice);
  // The texture's rows (ResolvedTexture::rows), made now if they were not: of the size of its newest resolve, as a
  // storage image (slice0). Null for a layout that needs none, or without the memory.
  ResolvedTexture* rows_of(ResolvedTexture& texture);

  // For the pictures of a texture (given.h): a number for one, the word that readers of a texture bind another image
  // now, and the texture's own image, let go while nobody needs it and made again (true when it is there).
  uint64_t next_serial() { return ++serials_; }
  void shows_another() { ++generation_; }
  void let_image_go(ResolvedTexture& texture, backend::Queue& queue, uint64_t point);
  bool have_image(ResolvedTexture& texture);

  // After a frame whose last submit has `point` on `queue` (nullptr without a device): D127's recheck, then every
  // 600 frames the freeing. Freed images are destroyed once the queue passed the point. Pointers to freed textures
  // become invalid.
  ResolvedFreed end_frame(uint64_t unused_frames, uint64_t keep_bytes, backend::Queue* queue = nullptr,
                          uint64_t point = 0);
  // The freeing alone, now: what was not used for `unused_frames` frames. With UINT64_MAX bytes to keep, the textures
  // alone whose memory holds newer data.
  ResolvedFreed let_go(uint64_t unused_frames, uint64_t keep_bytes, backend::Queue* queue, uint64_t point);
  // Every texture resolved from a shadow map let go at once, its images destroyed once the queue passed the point
  // (NativeXRenderer's DropShadow, D953). Nothing recorded after the point may use them.
  ResolvedFreed drop_shadow(backend::Queue* queue, uint64_t point);
  // Other scales while playing. Each texture of the old ones gets another image, and `carry` takes its picture over;
  // the images of before go into `left`, for let_go once what `carry` recorded has its point. Without a full scale
  // those that were resolved from a full target become the others, the newer of two. One without a picture, whose
  // memory holds newer data, or without memory for the new image goes, and the next resolve makes it. Returns how many
  // were carried.
  uint32_t rescale(const RenderScale& scale, const RenderScale& full, bool has_full, std::vector<ResolvedTexture>& left,
                   const std::function<bool(ResolvedTexture& from, ResolvedTexture& to)>& carry);
  void let_go(ResolvedTexture& texture, backend::Queue* queue, uint64_t point) { free_images(texture, queue, point); }
  uint64_t frame() const { return frame_; }
  size_t count() const { return textures_.size(); }
  uint64_t bytes() const;

  struct Stats {
    uint64_t made = 0, refused = 0, invalidated = 0, kept = 0, freed = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  // The last: 1 from a shadow map, 2 from a full target.
  using Key = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, bool, uint8_t>;
  struct Range {
    uint32_t first, last;
    bool cpu_write;
  };
  ResolvedTexture* newest(uint32_t address, uint32_t cube);
  void size(ResolvedTexture& texture) const;  // by its scale
  bool make(ResolvedTexture& texture, bool storage = false);
  bool make_packed(ResolvedTexture& texture);
  void free_images(ResolvedTexture& texture, backend::Queue* queue, uint64_t point);
  void retire(bool wait_all);
  void apply_pending();
  void recheck_kept();
  void invalidate(ResolvedTexture& texture);
  uint64_t hash_guest(const ResolvedTexture& texture) const;

  // Pages of 4 KiB of the 32 bit address space, a bit each, that are only ever added: a certain no, or a maybe. Set on
  // the registry's thread, asked on any.
  class Pages {
   public:
    void add(uint32_t first, uint32_t last) {  // the pages of [first, last]
      const uint32_t begin = first >> 12, end = last >> 12;
      for (uint32_t w = begin >> 6; w <= end >> 6; ++w) {
        const uint64_t bits = part(w, begin, end);
        // The same resolves come in every frame: their pages are there already, and the others only read the word.
        if ((words_[w].load(std::memory_order_relaxed) & bits) != bits) {
          words_[w].fetch_or(bits, std::memory_order_relaxed);
        }
      }
    }
    bool has(uint32_t first, uint32_t last) const {
      const uint32_t begin = first >> 12, end = last >> 12;
      for (uint32_t w = begin >> 6; w <= end >> 6; ++w) {
        if (words_[w].load(std::memory_order_relaxed) & part(w, begin, end)) return true;
      }
      return false;
    }

   private:
    // The bits of word `w` that the pages [begin, end] have.
    static uint64_t part(uint32_t w, uint32_t begin, uint32_t end) {
      uint64_t bits = ~uint64_t(0);
      if (w == begin >> 6) bits &= ~uint64_t(0) << (begin & 63);
      if (w == end >> 6) bits &= ~uint64_t(0) >> (63 - (end & 63));
      return bits;
    }
    std::unique_ptr<std::atomic<uint64_t>[]> words_{new std::atomic<uint64_t>[1u << 14]()};
  };
  Pages addresses_;  // of the textures' addresses
  Pages covered_;    // of the guest bytes of every resolve so far

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  RenderScale scale_, shadow_scale_, full_scale_;
  std::map<Key, ResolvedTexture> textures_;
  struct Span {
    uint32_t address;
    uint64_t end;
    ResolvedTexture* texture;
  };
  std::vector<Span> index_;
  uint32_t longest_ = 0;  // the most bytes that a span of it has
  bool index_dirty_ = true;
  uint64_t counter_ = 0;
  uint64_t serials_ = 0;
  uint64_t generation_ = 1;
  uint64_t frame_ = 0;
  const uint8_t* memory_ = nullptr;
  uint64_t memory_size_ = 0;
  Allocated allocated_;
  std::mutex pending_mutex_;
  std::vector<Range> pending_;  // guarded by pending_mutex_
  std::vector<Range> applying_;
  std::atomic<bool> has_pending_{false};
  bool recheck_pending_ = false;
  struct Dead {
    backend::Image image, packed;
    std::vector<VkImageView> views;
    backend::Queue* queue;
    uint64_t point;
  };
  std::vector<Dead> dead_;
  Stats stats_;
};

// A CPU write's range as the SDK's page watch reports it: rounded out to the 4 KiB pages around it.
inline void resolve_page_range(uint32_t first, uint32_t size, uint32_t& page_first, uint32_t& page_size) {
  if (!size) {
    page_first = first, page_size = 0;
    return;
  }
  const uint64_t begin = first & ~uint32_t(0xFFF), end = (uint64_t(first) + size + 0xFFF) & ~uint64_t(0xFFF);
  page_first = uint32_t(begin);
  page_size = uint32_t(end - begin > 0xFFFFFFFFull ? 0xFFFFFFFFull : end - begin);
}

}  // namespace bf::render::draw
