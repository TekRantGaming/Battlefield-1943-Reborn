// The game's own pictures written over a texture's, and the larger pictures drawn in place of a texture (row 23 of
// docs/renderer-parity.md: NativeXRenderer's D142, D160 and D200), on our layer: a load hook of the draw path (task
// T-0226, host_textures.h) that offers each base load of a texture to the patcher Reborn set (the API's
// SetTexturePatcher, Reborn's hud_glyphs.cpp) and to its upscalers (SetTextureUpscaler, SetTextureUpscalerRgba,
// SetTextureUpscalerImage, Reborn's sharp_text.cpp), writes the patcher's pictures into the texels before they are
// copied into the image, and gives the larger picture as the view drawn in its place.
//
// From NativeXRenderer (Reborn 0.4.8.12, 11530c90; MIT, Copyright (c) 2026 Gustavo Garcia): guest_textures.cpp, GuestTextures::
// Patch, PatchHd, HdView, Upscaled, UpscaledImage, View, and RequestTextures's offer again. Its rules, kept:
// - Patch, after a load that read the base level: only a texture of format k_8_8_8_8 (6) with one level and one slice,
//   whose guest base is at least width x height x 4 bytes; any other is dropped from the patched set. The patcher gets
//   the width, the height, the guest bytes of the base as they are (tiled when the key is), `again`, scale 1 and no HD
//   base. When it declines, the texture leaves the set; when it takes it, it joins the set, and its pictures are
//   written only when they are exactly width x height x 4 bytes. Then PatchHd: with the RGBA upscaler set, the
//   upscaler's picture of the texture (scale 2 to 8), the patcher's pictures drawn into it at that size (`hd_base`),
//   and its smaller levels made by alpha weight: the texture's own HD picture, drawn while SetUpscaledTextures is on.
// - HdView, after a base load of a texture with no HD picture of its own: the upscaler's R8 copy of a k_8 2D texture
//   of one level and slice (Upscaled), else the image upscaler's RGBA8 copy of a k_8_8_8_8 or DXT4_5 one
//   (UpscaledImage, its bytes swapped for k_8_8_8_8 as NativeXRenderer swaps them). Each made once for its data and
//   kept (an answer of no too). Drawn while SetUpscaledTextures is on.
// - D160: after RepatchTextures, every texture in the set is offered again before the draw binds anything. Here the
//   texture is loaded again (HostTextures::reload, task T-0232) at its next binding, and this hook is told that load
//   with `again` when no announcement overlapped its base since its last load, as NativeXRenderer passes `again` to a
//   texture whose data it knows unchanged.
//
// - win-0486 (row 43): native_x_renderer_upscale_when_shown, the upscaler's copies made only while
//   they are drawn (UpscaleNow: SetUpscaledTextures on, or the setting off); a texture loaded meanwhile gets its copy
//   at its first draw once they are (GetView's hd_deferred), and the patcher's atlases theirs when RepatchTextures
//   offers them again. native_x_renderer_upscale_async, the enlarging done on a worker (UpscaleWorker, QueueUpscale,
//   TakeUpscale): the texture is drawn as the game's until its copy is done; a texture whose copy was put off is tried
//   again at a draw once the worker finished another enlargement (hd_retry_gen), and the patcher's atlases are offered
//   again once the worker has nothing left (ServeUpscales). Here a texture is tried again by loading it again at its
//   next binding (HostTextures::reload); when its data is unchanged that load only looks for the larger picture, as
//   GetView does, and is not offered to the patcher. As a load costs more than GetView's look, a texture waiting for
//   the worker is tried again only once its own enlargement is done (or no longer asked for): NativeXRenderer's tries
//   before that find nothing and put it off again, so its copy is first drawn at the same draw.
//
// - Row 42 (N13): the HD pictures with the patcher's pictures are kept by the patcher's picture at the
//   game's size and the texture's content (HdCacheKey), at most 32, the least recently used out (KeepHd), so a picture
//   seen before is put back at once (the prompts switching back). PrepareTexturePictures: once no texture was taken at
//   a load for 750 ms, a worker offers every texture the patcher took (all of them after a new list, else those taken
//   since) to the patcher in each variant of the list (TexturePatchVariant on that thread), and draws each picture not
//   kept yet at the HD size; each is uploaded into the cache at a request, one at least 8 ms after the last
//   (ServePrepared, MakePrepared). Only with the RGBA upscaler while its copies are drawn, or with the pack.
//   NativeXRenderer leaves out a texture whose data the game is changing (its memory watch fired); here one whose
//   first 64 KB no longer hash as at its load, the part its content key reads.
//
// - The HD pack (D149, hd_pack.h): with native_x_renderer_hd_textures on and a pack read (native_x_renderer_hd_pack),
//   HdView's last step after the upscalers: a 2D texture of one slice, k_DXT1, k_DXT2_3, k_DXT4_5 or k_8_8_8_8, whose
//   guest base is 4096 bytes or more, is looked for by its key; the pack's picture of the texture's own size, of 1 to
//   14 levels, RGBA8 (bytes 0 and 2 swapped, as for UpscaledImage) or BC1 or BC3 when the device has the BC formats, is
//   made once for that key and kept (an answer of no too). PatchHd draws the patcher's pictures into the pack's picture
//   when HdEntryFor finds one (before the upscaler's), and MakePrepared too. A pack's picture is drawn while the setting
//   is on, read at each request (NativeXRenderer reads it at each binding): a texture with one loads again when it
//   changes, and that load, with its data unchanged, keeps its pictures and only changes the view drawn.
//
// docs/renderer-feature-extras.md lists the differences.
//
// Host C++20. Told on the draw's thread only (host_textures.h).
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../../draw/src/host_textures.h"
#include "hd_pack.h"

namespace bf::render::features::extras {

// The patcher's and the upscalers' signatures, as the API keeps them (api.h).
using PatchFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& rgba,
                         bool again, uint32_t scale, const uint8_t* hd_base);
using UpscaleFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& out,
                           uint32_t& scale);
using UpscaleRgbaFn = bool (*)(uint32_t width, uint32_t height, const uint8_t* guest_data, std::vector<uint8_t>& rgba,
                               uint32_t& scale);
using UpscaleImageFn = bool (*)(uint32_t width, uint32_t height, uint32_t format, bool tiled, const uint8_t* guest_data,
                                std::vector<uint8_t>& rgba, uint32_t& scale);

// What Reborn set, read at each load and at each draw (NativeXRenderer loads its atomics there). The game build reads
// the API's (api.h textures()); a test gives its own.
struct TextureInputs {
  PatchFn patcher = nullptr;
  UpscaleFn upscaler = nullptr;
  UpscaleRgbaFn upscaler_rgba = nullptr;
  UpscaleImageFn upscaler_image = nullptr;
  bool upscaled_on = true;  // SetUpscaledTextures, true before any call as NativeXRenderer's
  uint32_t repatch_count = 0;  // RepatchTextures calls so far
  // win-0486's settings, both true by default in Reborn; false: made at every load, on the draw's thread.
  bool upscale_when_shown = false;  // native_x_renderer_upscale_when_shown
  bool upscale_async = false;       // native_x_renderer_upscale_async
  // Row 42 (N13): PrepareTexturePictures's list and how many lists were given (`out` null: the count only), the
  // setter of this thread's TexturePatchVariant, and the time in seconds (null: the steady clock). Null: none.
  uint32_t (*variants)(std::vector<uint32_t>* out) = nullptr;
  void (*set_variant)(uint32_t variant) = nullptr;
  double (*clock)() = nullptr;
  // The HD pack (D149): native_x_renderer_hd_textures, and the pack (NativeXRenderer's HdPackOpen: read once, at the
  // first call while the setting is on; null: none or not readable). Null function: no pack.
  bool hd_textures = false;
  HdPack* (*hd_pack)() = nullptr;
};

// What the hook needs of the layer: the reload of a texture (D160), and images of its own on the GPU. The game build's
// is the session's (game/extras_game.cpp); a test gives its own.
class TextureHost {
 public:
  virtual ~TextureHost() = default;
  // HostTextures::reload: the texture is loaded again at its next binding, and the hook told. False: no such texture.
  virtual bool reload(const resources::TextureKey& key) = 0;
  // An image of one slice in `format` (VK_FORMAT_R8_UNORM or VK_FORMAT_R8G8B8A8_UNORM; for the HD pack also
  // VK_FORMAT_BC1_RGBA_UNORM_BLOCK and VK_FORMAT_BC3_UNORM_BLOCK, rows of 4 x 4 blocks of 8 or 16 bytes) with the
  // levels given (tight rows, level 0 `width` x `height`, each next level half as large, at least 1), viewed as a 2D
  // array, in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL when this returns. Null on failure.
  virtual VkImageView make(VkFormat format, uint32_t width, uint32_t height,
                           const std::vector<std::vector<uint8_t>>& levels) = 0;
  // Frees an image `make` gave once the GPU passed `point` (0: whenever, nothing drew with it).
  virtual void free(VkImageView view, uint64_t point) = 0;
  // The point of the layer's last submit: a view drawn by a draw recorded before now is done with after it.
  virtual uint64_t mark() = 0;
  // Whether the device has the BC formats (NativeXRenderer's block_compression_): a pack's BC1 or BC3 picture needs it.
  virtual bool block_compression() const { return true; }
};

struct PatchStats {
  uint64_t loads = 0;           // loads told
  uint64_t base_loads = 0;      // of those, loads of the base level (the only ones offered)
  uint64_t again_loads = 0;     // base loads told with `again` (D160, the data known unchanged)
  uint64_t no_patcher = 0;      // base loads with no patcher set
  uint64_t not_taken_kind = 0;  // not format 6, more than one level or slice
  uint64_t too_small = 0;       // the guest base smaller than width x height x 4
  uint64_t offered = 0;         // given to the patcher
  uint64_t declined = 0;        // the patcher said no
  uint64_t taken = 0;           // the patcher said yes
  uint64_t written = 0;         // its pictures written over the texels
  uint64_t other_size = 0;      // taken, but its pictures not width x height x 4 (texels kept)
  uint64_t texels_unlike = 0;   // taken with the right size, but our level 0 is not width x height x 4 bytes
  uint64_t repatch_asks = 0;    // RepatchTextures calls seen (a draw saw the count change)
  uint64_t repatch_reloads = 0; // textures of the set asked to load again for them (D160)
  uint64_t view_reloads = 0;    // textures with an upscaled view asked to load again as SetUpscaledTextures changed
  uint64_t hd_patched = 0;      // HD pictures with the patcher's pictures made (PatchHd)
  uint64_t hd_patch_failed = 0; // PatchHd tried with the RGBA upscaler set, but nothing made
  uint64_t upscaled = 0;        // the upscaler's R8 copies made (Upscaled)
  uint64_t upscaled_images = 0; // the image upscaler's RGBA8 copies made (UpscaledImage)
  uint64_t upscale_declined = 0;// upscaler answers of no (or a wrong size), kept as no for that data
  uint64_t views_given = 0;     // loads that left a larger picture as the view drawn
  uint64_t make_failed = 0;     // images the layer could not make
  uint64_t freed = 0;           // HD pictures of a texture handed back to be freed
  // win-0486.
  uint64_t not_shown = 0;       // larger pictures put off as not drawn now (upscale_when_shown)
  uint64_t hd_not_shown = 0;    // PatchHd put off as not drawn now
  uint64_t deferred = 0;        // copies put off for the worker (Upscaled, UpscaledImage)
  uint64_t hd_deferred = 0;     // PatchHd put off for the worker
  uint64_t jobs = 0;            // enlargements given to the worker
  uint64_t jobs_taken = 0;      // the worker's enlargements taken
  uint64_t retries = 0;         // textures asked to load again to look for their larger picture (GetView)
  uint64_t view_only = 0;       // loads that only looked for the larger picture (the data unchanged)
  uint64_t worker_repatches = 0;// RepatchTextures of ServeUpscales (the atlases offered again)
  uint64_t done_cleared = 0;    // the worker's enlargements dropped, never taken (more than 32 waiting)
  // Row 42 (N13).
  uint64_t hd_reused = 0;       // HD pictures put back from the cache
  uint64_t hd_kept = 0;         // HD pictures put into the cache (made at a patch, or made ahead and uploaded)
  uint64_t hd_evicted = 0;      // the least recently used out of the cache
  uint64_t prepare_starts = 0;  // the prepare worker started
  uint64_t prepare_jobs = 0;    // textures given to it
  uint64_t prepare_changed = 0; // textures left out: their data changed since their load
  uint64_t prepared_uploads = 0;// pictures made ahead and uploaded into the cache
  // The HD pack (D149).
  uint64_t pack_views = 0;      // the pack's pictures made (HdView)
  uint64_t pack_misses = 0;     // textures looked for and not in the pack
  uint64_t pack_unfit = 0;      // in the pack, but its entry not usable or its data not read
  uint64_t pack_patched = 0;    // HD pictures with the patcher's pictures drawn into the pack's (PatchHd)
  uint64_t pack_reloads = 0;    // textures with a pack's picture asked to load again as the setting changed
  uint64_t gate_only = 0;       // such loads that kept their pictures and only changed the view drawn
};

class TexturePatcher final : public draw::TextureLoadHook {
 public:
  using InputsFn = TextureInputs (*)();
  TexturePatcher(InputsFn inputs, TextureHost* host) : inputs_(inputs), host_(host) {}
  // Every image it made is handed back (TextureHost::free), at the layer's last point.
  ~TexturePatcher() override;
  TexturePatcher(const TexturePatcher&) = delete;
  TexturePatcher& operator=(const TexturePatcher&) = delete;

  void load(draw::GuestTextureLoad& load) override;
  void released(const resources::TextureKey& key, VkImageView view, uint64_t point) override;

  // Before each draw (NativeXRenderer's RequestTextures): when RepatchTextures was called since the last look, every
  // texture in the set is asked to load again (D160); when SetUpscaledTextures changed, every texture with an upscaled
  // view is, so that its next load gives the view or takes it away.
  void request();

  const PatchStats& stats() const { return stats_; }
  size_t patched() const;
  bool is_patched(const resources::TextureKey& key) const;
  // The view the texture's last load left to be drawn (null: its own), and its HD picture whatever is drawn.
  VkImageView hd_view(const resources::TextureKey& key) const;
  bool hd_own(const resources::TextureKey& key) const;
  // Views of the textures' own HD pictures not yet handed back (for the tests).
  size_t owned_views() const { return owned_.size(); }
  // Whether the texture's larger picture is put off (hd_deferred), and for the tests: waits until the worker has
  // nothing left to enlarge.
  bool deferred(const resources::TextureKey& key) const;
  void wait_idle();
  // The cache of HD pictures (row 42), and for the tests: waits until the prepare worker is done; how many pictures it
  // made ahead and offered to the patcher.
  size_t cached() const { return hd_cache_.size(); }
  bool is_cached(VkImageView view) const;
  void wait_prepared();
  uint64_t prepared_made() const { return prepared_made_.load(); }
  uint64_t prepared_offered() const { return prepared_offered_.load(); }

 private:
  // A texture, by the parts of its key that make it (NativeXRenderer keys its set by the texture).
  struct KeyId {
    uint32_t base_page, mip_page, width, height, depth, pitch, mips, flags;
    static KeyId of(const resources::TextureKey& key);
    bool operator==(const KeyId& o) const;
  };
  struct KeyHash {
    size_t operator()(const KeyId& k) const;
  };
  // What NativeXRenderer's HostTexture keeps for these features.
  struct Entry {
    resources::TextureKey key{};
    bool in_set = false;                     // patched_ (D160)
    VkImageView hd_patched = VK_NULL_HANDLE; // its own HD picture (PatchHd)
    VkImageView hd_view = VK_NULL_HANDLE;    // the larger picture (its own, or one kept for its data)
    bool hd_own = false;                     // the upscaler's: drawn while SetUpscaledTextures is on
    bool hd_deferred = false;                // its larger picture put off (win-0486)
    uint32_t hd_retry_gen = 0;               // the worker's generation it was put off at (UINT32_MAX: not drawn)
    uint64_t hd_job = 0;                     // the enlargement it waits for (0: none, put off as not drawn)
    bool retry = false;                      // asked to load again to look for it (GetView's retry)
    bool gate = false;                       // asked to load again as native_x_renderer_hd_textures changed
    bool full = false;                       // asked to load again for another reason (D160, SetUpscaledTextures)
    // Row 42: the guest base of its last load (guest memory stays where it is) and its content key then.
    const uint8_t* guest = nullptr;
    uint64_t guest_size = 0, content = 0;
  };
  // Row 42: a picture of the cache, a texture given to the prepare worker, and a picture it made.
  struct CachedHd {
    VkImageView view = VK_NULL_HANDLE;
    bool own = true;
    uint64_t used = 0;
  };
  struct PrepareJob {
    uint32_t width = 0, height = 0;
    size_t hashed = 0;
    std::vector<uint8_t> guest;
  };
  struct PreparedHd {
    uint64_t key = 0;
    uint32_t width = 0, height = 0, hd_width = 0, hd_height = 0, variant = 0;
    bool own = true;
    std::vector<std::vector<uint8_t>> chain;
  };
  // The worker's (win-0486): an enlargement asked for, and its answer.
  struct Job {
    enum Kind { kFont, kImage, kRgba } kind = kFont;
    uint64_t key = 0;
    uint32_t width = 0, height = 0, format = 0;
    bool tiled = false;
    std::vector<uint8_t> guest;
  };
  struct Result {
    bool ok = false;
    std::vector<uint8_t> pixels;
    uint32_t scale = 0;
  };
  // A view of an HD picture of the hook's own: how often a load gave it as the view drawn less how often the layer said
  // it was released (HostTextures tells one release for each change away from a view, so a view given, taken away and
  // given again before the next submit is still drawn after the first release), and how many hold it (textures whose
  // own HD picture it is, and the cache). Freed once neither.
  struct Owned {
    uint32_t drawn = 0;
    uint32_t holds = 0;
  };

  void patch(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in);
  void patch_hd(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in, bool again, uint64_t picture);
  void drop_hd(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in);
  VkImageView hd_view_for(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in);
  VkImageView upscaled(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in);
  VkImageView upscaled_image(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in);
  VkImageView pack_view(const draw::GuestTextureLoad& load, const TextureInputs& in);
  void drop_owned(VkImageView view);
  void defer(Entry& e, uint32_t generation, uint64_t job);
  bool take(uint64_t key, Result& out);
  void queue(Job job);
  void worker();
  void serve_upscales();
  void keep_hd(uint64_t key, VkImageView view, bool own);
  void serve_prepared(const TextureInputs& in);
  void make_prepared(std::vector<PrepareJob> jobs, std::vector<uint32_t> variants, std::unordered_set<uint64_t> known);

  InputsFn inputs_;
  TextureHost* host_;
  PatchStats stats_;
  std::unordered_map<KeyId, Entry, KeyHash> entries_;
  // The copies kept for the session by their data (NativeXRenderer's hd_textures_; null kept too: asked once).
  std::unordered_map<uint64_t, VkImageView> kept_;
  std::unordered_map<VkImageView, Owned> owned_;
  uint32_t repatched_ = 0;  // the RepatchTextures count last served, 0 at the start as NativeXRenderer's
  bool upscaled_on_ = true, upscaled_seen_ = false;
  bool hd_textures_ = false, hd_textures_seen_ = false;  // native_x_renderer_hd_textures at the last request
  bool gate_load_ = false;  // the load told now only changes the view drawn (Entry::gate)
  std::vector<uint8_t> rgba_;
  // GetView's retry: the textures put off, looked at when the worker's generation moved or one was added.
  std::unordered_set<KeyId, KeyHash> deferred_;
  bool deferred_added_ = false;
  uint32_t deferred_gen_ = 0;
  // The worker (win-0486). jobs_, done_, working_ and stop_ under mutex_; queued_ and the rest on the draw's thread.
  std::mutex mutex_;
  std::condition_variable wake_, idle_;
  std::thread thread_;
  std::deque<Job> jobs_;
  std::unordered_map<uint64_t, Result> done_;
  std::unordered_set<uint64_t> queued_;
  bool working_ = false, stop_ = false;
  std::atomic<uint32_t> generation_{0};
  uint32_t patched_waiting_ = 0;  // PatchHd's put off since the last ServeUpscales repatch
  bool own_repatch_ = false;      // ServeUpscales's RepatchTextures, served at the next request
  // Row 42: the cache (KeepHd), and PrepareTexturePictures's worker. prepared_ and prepared_waiting_ under
  // prepared_mutex_; the rest on the draw's thread.
  static constexpr size_t kHdCacheEntries = 32;
  std::unordered_map<uint64_t, CachedHd> hd_cache_;
  uint64_t hd_clock_ = 0;
  std::thread prepare_thread_;
  std::atomic<bool> prepare_busy_{false};
  std::mutex prepared_mutex_;
  std::deque<PreparedHd> prepared_;
  std::atomic<bool> prepared_waiting_{false};
  std::atomic<uint64_t> prepared_made_{0}, prepared_offered_{0};
  std::unordered_set<KeyId, KeyHash> prepare_new_;  // taken at a load since the worker last started
  uint32_t prepare_generation_ = 0;
  double patched_at_ = -1e9, prepared_upload_at_ = -1e9;
};

}  // namespace bf::render::features::extras
