// The game's own pictures over a texture's at its load, and the larger pictures drawn in its place (D142, D160, D200).
// patcher.h says what it does. From NativeXRenderer (Reborn 0.4.8.12, 11530c90; MIT, Copyright (c) 2026 Gustavo Garcia):
// guest_textures.cpp, GuestTextures::Patch, PatchHd, HdView, Upscaled, UpscaledImage, View and RequestTextures; (win-0486)
// UpscaleNow, GetView's retry, TakeUpscale, QueueUpscale, UpscaleWorker and
// ServeUpscales; (N13) HdCacheKey, KeepHd, PatchHd's cache, ServePrepared and MakePrepared; (D149) the HD pack in
// HdView, PatchHd, ServePrepared and MakePrepared.
#include "patcher.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstring>
#include <utility>

#include "../../sync/src/thread_name.h"

namespace bf::render::features::extras {

namespace {

constexpr uint32_t kFormat8 = 2;       // k_8: the upscaler's (Upscaled)
constexpr uint32_t kFormat8888 = 6;    // k_8_8_8_8: the patcher's, and the image upscaler's
constexpr uint32_t kFormatDxt45 = 20;  // k_DXT4_5: the image upscaler's
constexpr uint32_t kFormatDxt1 = 18;   // k_DXT1: the HD pack's, with k_DXT2_3, k_DXT4_5 and k_8_8_8_8
constexpr uint32_t kFormatDxt23 = 19;

// A hash of a texture's data, to keep a copy made for it (NativeXRenderer uses XXH3; any good hash keys the same
// copies). Eight bytes a step, then the rest.
uint64_t data_hash(const uint8_t* data, size_t size) {
  uint64_t h = 0x9E3779B97F4A7C15ull ^ size;
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t w;
    std::memcpy(&w, data + i, 8);
    h ^= w;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 32;
  }
  for (; i < size; ++i) h = (h ^ data[i]) * 0x100000001B3ull;
  h ^= h >> 29;
  h *= 0xC4CEB9FE1A85EC53ull;
  return h ^ (h >> 32);
}

bool one_2d(const resources::TextureKey& key) {
  return key.dimension == resources::Dimension::k2DOrStacked && key.depth_or_array_size == 1 &&
         key.mip_max_level == 0;
}

// The time in seconds: the inputs' clock, or the steady clock.
double now_of(const TextureInputs& in) {
  if (in.clock) return in.clock();
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// HdContentKey: a patched texture's content, its guest data's first 64 KB, its format, width and height: the HD pack's
// key (XXH3, hd_pack.h).
uint64_t hd_content(const uint8_t* guest, uint64_t size, uint32_t w, uint32_t h) {
  return hd_pack_key(guest, size_t(std::min<uint64_t>(size, 65536)), kFormat8888, w, h);
}
// HdCacheKey: the patcher's picture at the game's size (0: none, not kept), the content, the source (the pack's picture
// or the upscaler's).
uint64_t hd_cache_key(uint64_t picture, uint64_t content, bool pack) {
  return picture ? (picture * 0x9E3779B97F4A7C15ull) ^ content ^ (pack ? 0x5041434Bull /* "PACK" */ : 0x55505343ull)
                 : 0;
}
// The pack, when the setting is on and it was read (HdPackOpen).
HdPack* pack_of(const TextureInputs& in) { return in.hd_textures && in.hd_pack ? in.hd_pack() : nullptr; }

// MakeHdLevels: the smaller levels of an HD picture, colour weighted by alpha (a transparent surround does not darken
// an edge).
void make_levels(std::vector<std::vector<uint8_t>>& chain, uint32_t hw, uint32_t hh) {
  uint32_t sw = hw, sh = hh;
  while (sw > 1 || sh > 1) {
    const uint32_t dw = std::max(1u, sw / 2), dh = std::max(1u, sh / 2);
    const std::vector<uint8_t>& s = chain.back();
    std::vector<uint8_t> d(size_t(dw) * dh * 4);
    for (uint32_t y = 0; y < dh; ++y) {
      for (uint32_t x = 0; x < dw; ++x) {
        uint32_t sum[4] = {0, 0, 0, 0}, plain[3] = {0, 0, 0};
        for (uint32_t j = 0; j < 2; ++j) {
          for (uint32_t i = 0; i < 2; ++i) {
            const uint8_t* p = &s[(size_t(std::min(sh - 1, y * 2 + j)) * sw + std::min(sw - 1, x * 2 + i)) * 4];
            for (int c = 0; c < 3; ++c) sum[c] += uint32_t(p[c]) * p[3], plain[c] += p[c];
            sum[3] += p[3];
          }
        }
        uint8_t* o = &d[(size_t(y) * dw + x) * 4];
        for (int c = 0; c < 3; ++c) o[c] = uint8_t(sum[3] ? (sum[c] + sum[3] / 2) / sum[3] : (plain[c] + 2) / 4);
        o[3] = uint8_t((sum[3] + 2) / 4);
      }
    }
    chain.push_back(std::move(d));
    sw = dw, sh = dh;
  }
}

// UpscaleNow (win-0486): the upscaler's copies are made while they are drawn, or always with the setting off.
bool upscale_now(const TextureInputs& in) { return in.upscaled_on || !in.upscale_when_shown; }

// Whether Upscaled or UpscaledImage could make a copy of the texture: HdView's put off texture, tried again, finds a
// copy only then. NativeXRenderer puts off every texture loaded while the copies are not drawn (when an upscaler is
// set) and finds nothing for the others when it tries again; here only these are put off, as each try costs a load.
bool could_upscale(const draw::GuestTextureLoad& load, const TextureInputs& in) {
  const resources::TextureKey& key = load.texture->key;
  const uint32_t w = key.width, h = key.height, format = uint32_t(key.format);
  if (!one_2d(key) || !load.guest_base) return false;
  if (in.upscaler && format == kFormat8 && load.guest_base_size >= uint64_t(w) * h) return true;
  if (in.upscaler_image && (format == kFormat8888 || format == kFormatDxt45)) {
    const size_t bytes = format == kFormat8888 ? size_t(w) * h * 4 : size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
    return load.guest_base_size >= bytes;
  }
  return false;
}

}  // namespace

TexturePatcher::KeyId TexturePatcher::KeyId::of(const resources::TextureKey& key) {
  KeyId id{};
  id.base_page = key.base_page;
  id.mip_page = key.mip_page;
  id.width = key.width;
  id.height = key.height;
  id.depth = key.depth_or_array_size;
  id.pitch = key.pitch_div_32;
  id.mips = key.mip_max_level;
  id.flags = uint32_t(key.format) | (uint32_t(key.endian) << 8) | (uint32_t(key.dimension) << 12) |
             (uint32_t(key.tiled) << 16) | (uint32_t(key.packed_mips) << 17);
  return id;
}

bool TexturePatcher::KeyId::operator==(const KeyId& o) const {
  return base_page == o.base_page && mip_page == o.mip_page && width == o.width && height == o.height &&
         depth == o.depth && pitch == o.pitch && mips == o.mips && flags == o.flags;
}

size_t TexturePatcher::KeyHash::operator()(const KeyId& k) const {
  uint64_t h = 1469598103934665603ull;
  const uint32_t words[8] = {k.base_page, k.mip_page, k.width, k.height, k.depth, k.pitch, k.mips, k.flags};
  for (uint32_t w : words) h = (h ^ w) * 1099511628211ull;
  return size_t(h);
}

TexturePatcher::~TexturePatcher() {
  {
    std::lock_guard lock(mutex_);  // the worker stops (GuestTextures's destructor)
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  if (prepare_thread_.joinable()) prepare_thread_.join();  // PrepareTexturePictures' worker
  if (!host_) return;
  const uint64_t point = host_->mark();
  for (auto& [view, owned] : owned_) host_->free(view, point);
  for (auto& [hash, view] : kept_) {
    if (view) host_->free(view, point);
  }
}

size_t TexturePatcher::patched() const {
  size_t n = 0;
  for (const auto& [id, e] : entries_) n += e.in_set;
  return n;
}

bool TexturePatcher::is_patched(const resources::TextureKey& key) const {
  auto it = entries_.find(KeyId::of(key));
  return it != entries_.end() && it->second.in_set;
}

VkImageView TexturePatcher::hd_view(const resources::TextureKey& key) const {
  auto it = entries_.find(KeyId::of(key));
  return it == entries_.end() ? VK_NULL_HANDLE : it->second.hd_view;
}

bool TexturePatcher::hd_own(const resources::TextureKey& key) const {
  auto it = entries_.find(KeyId::of(key));
  return it != entries_.end() && it->second.hd_own;
}

bool TexturePatcher::deferred(const resources::TextureKey& key) const {
  auto it = entries_.find(KeyId::of(key));
  return it != entries_.end() && it->second.hd_deferred;
}

bool TexturePatcher::is_cached(VkImageView view) const {
  for (const auto& [key, cached] : hd_cache_)
    if (cached.view == view) return true;
  return false;
}

void TexturePatcher::wait_prepared() {
  if (prepare_thread_.joinable()) prepare_thread_.join();
}

void TexturePatcher::wait_idle() {
  std::unique_lock lock(mutex_);
  idle_.wait(lock, [this] { return jobs_.empty() && !working_; });
}

// GuestTextures::TakeUpscale: the worker's answer for the key, once.
bool TexturePatcher::take(uint64_t key, Result& out) {
  std::lock_guard lock(mutex_);
  auto it = done_.find(key);
  if (it == done_.end()) return false;
  out = std::move(it->second);
  done_.erase(it);
  queued_.erase(key);
  ++stats_.jobs_taken;
  return true;
}

// GuestTextures::QueueUpscale: asked for once until taken; the worker starts at the first.
void TexturePatcher::queue(Job job) {
  if (!queued_.insert(job.key).second) return;  // asked for already
  ++stats_.jobs;
  {
    std::lock_guard lock(mutex_);
    jobs_.push_back(std::move(job));
    if (!thread_.joinable()) thread_ = std::thread([this] { worker(); });
  }
  wake_.notify_one();
}

// GuestTextures::UpscaleWorker: the upscaler Reborn set now does each enlargement, in the order asked.
void TexturePatcher::worker() {
  name_this_thread("BF Upscale textures");
  for (;;) {
    Job job;
    {
      std::unique_lock lock(mutex_);
      working_ = false;
      if (jobs_.empty()) idle_.notify_all();
      wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
      if (stop_) {
        idle_.notify_all();
        return;
      }
      job = std::move(jobs_.front());
      jobs_.pop_front();
      working_ = true;
    }
    const TextureInputs in = inputs_ ? inputs_() : TextureInputs{};
    Result result;
    const uint8_t* guest = job.guest.data();
    switch (job.kind) {
      case Job::kFont:
        if (in.upscaler) result.ok = in.upscaler(job.width, job.height, guest, result.pixels, result.scale);
        break;
      case Job::kImage:
        if (in.upscaler_image)
          result.ok = in.upscaler_image(job.width, job.height, job.format, job.tiled, guest, result.pixels,
                                        result.scale);
        break;
      case Job::kRgba:
        if (in.upscaler_rgba) result.ok = in.upscaler_rgba(job.width, job.height, guest, result.pixels, result.scale);
        break;
    }
    {
      std::lock_guard lock(mutex_);
      done_[job.key] = std::move(result);
    }
    generation_.fetch_add(1, std::memory_order_acq_rel);
  }
}

// A texture's larger picture put off: tried again by GetView's rule (request).
void TexturePatcher::defer(Entry& e, uint32_t generation, uint64_t job) {
  e.hd_deferred = true;
  e.hd_retry_gen = generation;
  e.hd_job = job;
  deferred_.insert(KeyId::of(e.key));
  deferred_added_ = true;
}

// GuestTextures::ServeUpscales, at each draw's request: the answers never taken are dropped past 32 while the worker
// has nothing left; once every enlargement asked for is done, the patcher's atlases left without theirs are offered
// again (RepatchTextures, served at the next request as NativeXRenderer's count is read at the next draw).
void TexturePatcher::serve_upscales() {
  {
    std::lock_guard lock(mutex_);
    if (done_.size() > 32 && !working_ && jobs_.empty()) {
      stats_.done_cleared += done_.size();
      done_.clear();
      queued_.clear();
    }
  }
  if (!patched_waiting_) return;
  {
    std::lock_guard lock(mutex_);
    if (working_ || !jobs_.empty()) return;
  }
  patched_waiting_ = 0;
  own_repatch_ = true;
  ++stats_.worker_repatches;
}

void TexturePatcher::load(draw::GuestTextureLoad& load) {
  ++stats_.loads;
  // NativeXRenderer patches and looks for a larger picture after a load that read the base level only.
  if (!load.base || !load.texture) return;
  ++stats_.base_loads;
  if (load.again) ++stats_.again_loads;
  const TextureInputs in = inputs_ ? inputs_() : TextureInputs{};
  const KeyId id = KeyId::of(load.texture->key);
  Entry& e = entries_[id];
  e.key = load.texture->key;
  if (e.retry && load.again && !e.in_set && !e.hd_patched) {
    // GetView's retry (win-0486), its data unchanged since: only the larger picture looked for, not offered to the
    // patcher (NativeXRenderer offers a texture again only at a load or a RepatchTextures).
    ++stats_.view_only;
    e.hd_view = hd_view_for(e, load, in);
  } else if (e.gate && !e.full && load.again) {
    // native_x_renderer_hd_textures changed (request), the data unchanged since: NativeXRenderer only reads the
    // setting at the binding, so the pictures are kept and only the view drawn changes below. The load copies the
    // guest's texels, so the patcher's pictures are written over them again (its HD picture kept).
    ++stats_.gate_only;
    if (e.in_set) {
      gate_load_ = true;
      patch(e, load, in);
      gate_load_ = false;
    }
  } else {
    patch(e, load, in);
    // GuestTextures::LoadTextureData: `if (load_base && !hd_patched) hd_view = HdView(...)`.
    if (!e.hd_patched) e.hd_view = hd_view_for(e, load, in);
  }
  e.retry = false;
  e.gate = false;
  e.full = false;
  // GuestTextures::View: the larger picture for an unsigned binding, the upscaler's while SetUpscaledTextures is on, a
  // pack's while native_x_renderer_hd_textures is.
  const VkImageView drawn =
      e.hd_view && (e.hd_own ? in.upscaled_on : in.hd_textures) ? e.hd_view : VK_NULL_HANDLE;
  if (drawn != load.view) {
    if (drawn) {
      auto owned = owned_.find(drawn);
      if (owned != owned_.end()) ++owned->second.drawn;
    }
    load.view = drawn;
  }
  if (drawn) ++stats_.views_given;
  if (!e.in_set && !e.hd_patched && !e.hd_view && !e.hd_deferred) entries_.erase(id);
}

// GuestTextures::Patch (D142, D160).
void TexturePatcher::patch(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in) {
  const resources::TextureKey& key = load.texture->key;
  const PatchFn patch = in.patcher;
  if (!patch) {
    ++stats_.no_patcher;
    e.in_set = false;
    drop_hd(e, load, in);
    return;
  }
  if (uint32_t(key.format) != kFormat8888 || key.mip_max_level != 0 || key.depth_or_array_size != 1) {
    ++stats_.not_taken_kind;
    e.in_set = false;
    drop_hd(e, load, in);
    return;
  }
  const uint32_t w = key.width, h = key.height;
  if (!load.guest_base || load.guest_base_size < uint64_t(w) * h * 4) {
    ++stats_.too_small;
    e.in_set = false;
    drop_hd(e, load, in);
    return;
  }
  ++stats_.offered;
  rgba_.clear();
  if (!patch(w, h, load.guest_base, rgba_, load.again, 1, nullptr)) {
    ++stats_.declined;
    e.in_set = false;
    drop_hd(e, load, in);
    return;
  }
  ++stats_.taken;
  e.in_set = true;
  e.guest = load.guest_base;
  e.guest_size = load.guest_base_size;
  e.content = hd_content(load.guest_base, load.guest_base_size, w, h);
  if (!load.again) {  // PrepareTexturePictures (row 42): its other states' pictures, once the loads are over
    prepare_new_.insert(KeyId::of(key));
    patched_at_ = now_of(in);
  }
  if (rgba_.size() != size_t(w) * h * 4) {
    // Left as it is at the game's size: its larger picture all the same, the patcher's at that size. No picture to
    // key on: not kept.
    ++stats_.other_size;
    if (gate_load_) return;  // its HD picture kept (load)
    if (in.upscaler_rgba) patch_hd(e, load, in, load.again, 0);
    else drop_hd(e, load, in);
    return;
  }
  // The pictures are kept before PatchHd, which calls the patcher again. They name its HD picture (with the texture's
  // content): the cache's key (row 42).
  std::vector<uint8_t> pictures;
  pictures.swap(rgba_);
  if (!gate_load_) patch_hd(e, load, in, load.again, data_hash(pictures.data(), pictures.size()) | 1);
  // NativeXRenderer writes the pictures over level 0 of its RGBA8 texture (UpdateTexture of the whole level). Our host
  // format of k_8_8_8_8 is the same (R8G8B8A8, texture_formats.cpp, checked against NativeXRenderer's table), and
  // level 0 of the load is tight rows of w texels.
  if (!load.levels || load.levels->empty()) {
    ++stats_.texels_unlike;
    return;
  }
  resources::LoadedLevel& base = load.levels->front();
  if (base.level != 0 || base.width_blocks != w || base.height_blocks != h || base.depth != 1 || base.slices != 1 ||
      base.row_bytes != w * 4 || base.data.size() != pictures.size()) {
    ++stats_.texels_unlike;
    return;
  }
  std::memcpy(base.data.data(), pictures.data(), pictures.size());
  ++stats_.written;
}

// PatchHd's `none`: the texture's own HD picture goes, and the larger picture is looked for again.
void TexturePatcher::drop_hd(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in) {
  if (!e.hd_patched) return;
  drop_owned(e.hd_patched);
  e.hd_patched = VK_NULL_HANDLE;
  e.hd_view = hd_view_for(e, load, in);
}

// GuestTextures::PatchHd: the HD pack's picture of the texture (D149), else the RGBA upscaler's; the patcher's
// pictures drawn into it at its size, its levels made by alpha weight.
void TexturePatcher::patch_hd(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in, bool again,
                              uint64_t picture) {
  const PatchFn patch = in.patcher;
  const UpscaleRgbaFn upscale = in.upscaler_rgba;
  if (!patch) return drop_hd(e, load, in);
  const uint32_t w = load.texture->key.width, h = load.texture->key.height;
  HdPack* pack = pack_of(in);
  const HdEntry* pe = hd_entry_for(pack, e.content, w, h);  // patch() made e.content of this load
  // Row 42: a picture made before (the prompts switching back, or made ahead: PrepareTexturePictures) put back at once,
  // while its source (the pack's picture, or the upscaler) is there.
  const uint64_t cache_key = hd_cache_key(picture, e.content, pe != nullptr);
  if (cache_key && (pe || upscale)) {
    if (auto it = hd_cache_.find(cache_key); it != hd_cache_.end()) {
      it->second.used = ++hd_clock_;
      const VkImageView view = it->second.view;
      ++owned_[view].holds;
      if (e.hd_patched) drop_owned(e.hd_patched);
      e.hd_patched = view;
      e.hd_view = view;
      e.hd_own = it->second.own;
      ++stats_.hd_reused;
      return;
    }
  }
  uint32_t scale = 0;
  std::vector<uint8_t> base;
  bool enlarged = false;
  if (pe) {
    scale = pe->hd_width / w;
    if (!pack->read(*pe, base) || base.size() < size_t(pe->hd_width) * pe->hd_height * 4) {
      ++stats_.pack_unfit;
      return drop_hd(e, load, in);
    }
    enlarged = true;
  } else if (!upscale) {
    return drop_hd(e, load, in);
  } else if (!upscale_now(in)) {
    // win-0486: only while it is drawn (offered again, RepatchTextures, when the option turns it on).
    ++stats_.hd_not_shown;
    return drop_hd(e, load, in);
  } else if (in.upscale_async) {
    // win-0486: enlarged on the worker; until then the game's own atlas (with the patcher's pictures at its size) is
    // drawn, and the atlas is offered again once the worker is done (serve_upscales). patch() checked the guest base
    // is at least w x h x 4 bytes.
    const size_t bytes = std::max<size_t>(size_t(w) * h * 4, size_t(load.guest_base_size));
    const uint64_t base_key =
        data_hash(load.guest_base, bytes) ^ (uint64_t(w) << 32) ^ (uint64_t(h) << 16) ^ 0x52474241ull;
    Result r;
    if (!take(base_key, r)) {
      Job job;
      job.kind = Job::kRgba, job.key = base_key, job.width = w, job.height = h;
      job.guest.assign(load.guest_base, load.guest_base + bytes);
      queue(std::move(job));
      ++patched_waiting_;
      ++stats_.hd_deferred;
      return drop_hd(e, load, in);
    }
    enlarged = r.ok, base = std::move(r.pixels), scale = r.scale;
  } else {
    enlarged = upscale(w, h, load.guest_base, base, scale);
  }
  // A pack's picture is read whole (HdEntryFor checked its scale; its data may be longer, with its own levels).
  if (!pe && (!enlarged || scale < 2 || scale > 8 || base.size() != size_t(w) * scale * h * scale * 4)) {
    ++stats_.hd_patch_failed;
    return drop_hd(e, load, in);
  }
  const uint32_t hw = w * scale, hh = h * scale;
  std::vector<std::vector<uint8_t>> chain(1);
  if (!patch(w, h, load.guest_base, chain[0], again, scale, base.data()) || chain[0].size() != size_t(hw) * hh * 4) {
    ++stats_.hd_patch_failed;
    return drop_hd(e, load, in);
  }
  make_levels(chain, hw, hh);
  const VkImageView view = host_ ? host_->make(VK_FORMAT_R8G8B8A8_UNORM, hw, hh, chain) : VK_NULL_HANDLE;
  if (!view) {
    ++stats_.make_failed;
    return drop_hd(e, load, in);
  }
  // Made again at each patch: the last one goes (NativeXRenderer releases its reference; the GPU's use ends it).
  if (e.hd_patched) drop_owned(e.hd_patched);
  owned_[view] = Owned{0, 1};
  e.hd_patched = view;
  e.hd_view = view;
  e.hd_own = !pe;  // the upscaler's: drawn while SetUpscaledTextures is on; a pack's while the pack is
  ++stats_.hd_patched;
  if (pe) ++stats_.pack_patched;
  if (cache_key) keep_hd(cache_key, view, !pe);
}

// GuestTextures::HdView: the upscalers' copies, then the HD pack's picture.
VkImageView TexturePatcher::hd_view_for(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in) {
  e.hd_own = false;
  e.hd_deferred = false;
  if (!upscale_now(in)) {
    // win-0486: not drawn now: the copy is made at a draw once it is (request, GetView's retry), whatever the worker
    // did meanwhile.
    if (could_upscale(load, in)) {
      ++stats_.not_shown;
      defer(e, UINT32_MAX, 0);
    }
  } else {
    if (in.upscaler) {
      if (VkImageView view = upscaled(e, load, in)) {
        e.hd_own = true;
        return view;
      }
    }
    if (in.upscaler_image) {
      if (VkImageView view = upscaled_image(e, load, in)) {
        e.hd_own = true;
        return view;
      }
    }
  }
  return pack_view(load, in);
}

// HdView's last step (D149): the HD pack's picture for the texture's data as it is now, made the first time and kept
// for the session by its key, or null. k_DXT1, k_DXT2_3, k_DXT4_5 and k_8_8_8_8 2D textures of one slice whose guest
// base is 4096 bytes or more; the key reads its first 64 KB.
VkImageView TexturePatcher::pack_view(const draw::GuestTextureLoad& load, const TextureInputs& in) {
  if (!in.hd_textures) return VK_NULL_HANDLE;
  const resources::TextureKey& key = load.texture->key;
  const uint32_t format = uint32_t(key.format), w = key.width, h = key.height;
  if ((format != kFormatDxt1 && format != kFormatDxt23 && format != kFormatDxt45 && format != kFormat8888) ||
      key.dimension != resources::Dimension::k2DOrStacked || key.depth_or_array_size != 1 || !load.guest_base ||
      load.guest_base_size < 4096)
    return VK_NULL_HANDLE;
  HdPack* pack = pack_of(in);
  if (!pack) return VK_NULL_HANDLE;
  const uint64_t content = hd_pack_key(load.guest_base, size_t(std::min<uint64_t>(load.guest_base_size, 65536)),
                                       format, w, h);
  if (auto it = kept_.find(content); it != kept_.end()) return it->second;
  const HdEntry* pe = pack->find(content);
  if (!pe) ++stats_.pack_misses;
  VkImageView view = VK_NULL_HANDLE;
  const bool bc = host_ && host_->block_compression();
  if (pe && pe->width == w && pe->height == h && pe->mips > 0 && pe->mips <= 14 &&
      (pe->bc == 0 || ((pe->bc == 1 || pe->bc == 3) && bc))) {
    std::vector<uint8_t> data;
    bool fits = pack->read(*pe, data);
    const uint32_t block = pe->bc == 1 ? 8 : 16;
    const bool plain = pe->bc == 0;  // RGBA8, a row after a row
    // The host holds a guest k_8_8_8_8 texture's words byte swapped (B, G, R, A) and the draws' swizzle is for that.
    if (fits && plain) {
      for (size_t i = 0; i + 3 < data.size(); i += 4) std::swap(data[i], data[i + 2]);
    }
    std::vector<std::vector<uint8_t>> levels;
    uint64_t at = 0;
    for (uint32_t m = 0; fits && m < pe->mips; ++m) {
      const uint32_t mw = std::max(1u, pe->hd_width >> m), mh = std::max(1u, pe->hd_height >> m);
      const uint64_t stride = plain ? uint64_t(mw) * 4 : uint64_t((mw + 3) / 4) * block;
      const uint64_t bytes = plain ? stride * mh : stride * ((mh + 3) / 4);
      if (at + bytes > data.size()) {
        fits = false;
        break;
      }
      levels.emplace_back(data.begin() + ptrdiff_t(at), data.begin() + ptrdiff_t(at + bytes));
      at += bytes;
    }
    if (fits) {
      const VkFormat vk = plain ? VK_FORMAT_R8G8B8A8_UNORM
                                : pe->bc == 1 ? VK_FORMAT_BC1_RGBA_UNORM_BLOCK : VK_FORMAT_BC3_UNORM_BLOCK;
      view = host_ ? host_->make(vk, pe->hd_width, pe->hd_height, levels) : VK_NULL_HANDLE;
      if (view) ++stats_.pack_views;
      else ++stats_.make_failed;
    } else {
      ++stats_.pack_unfit;
    }
  } else if (pe) {
    ++stats_.pack_unfit;
  }
  kept_[content] = view;  // null too: looked for once
  return view;
}

// GuestTextures::Upscaled: the upscaler's copy of a k_8 2D texture of one level and slice, made once for its data.
VkImageView TexturePatcher::upscaled(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in) {
  const resources::TextureKey& key = load.texture->key;
  const uint32_t w = key.width, h = key.height;
  if (uint32_t(key.format) != kFormat8 || !one_2d(key) || !load.guest_base ||
      load.guest_base_size < uint64_t(w) * h)
    return VK_NULL_HANDLE;
  const uint64_t content = data_hash(load.guest_base, size_t(w) * h) ^ (uint64_t(kFormat8) << 56) ^
                           (uint64_t(w) << 32) ^ (uint64_t(h) << 16) ^ 0x5348415250ull;
  auto it = kept_.find(content);
  if (it == kept_.end()) {
    VkImageView view = VK_NULL_HANDLE;
    std::vector<std::vector<uint8_t>> out(1);
    uint32_t scale = 0;
    bool enlarged = false;
    if (in.upscale_async) {  // win-0486: enlarged on the worker; drawn as the game's until it is done
      Result r;
      if (!take(content, r)) {
        Job job;
        job.kind = Job::kFont, job.key = content, job.width = w, job.height = h;
        job.guest.assign(load.guest_base, load.guest_base + load.guest_base_size);
        defer(e, generation_.load(std::memory_order_acquire), content);
        ++stats_.deferred;
        queue(std::move(job));
        return VK_NULL_HANDLE;
      }
      enlarged = r.ok, out[0] = std::move(r.pixels), scale = r.scale;
    } else {
      enlarged = in.upscaler(w, h, load.guest_base, out[0], scale);
    }
    if (enlarged && scale >= 2 && scale <= 8 && out[0].size() == size_t(w) * scale * size_t(h) * scale) {
      view = host_ ? host_->make(VK_FORMAT_R8_UNORM, w * scale, h * scale, out) : VK_NULL_HANDLE;
      if (view) ++stats_.upscaled;
      else ++stats_.make_failed;
    } else {
      ++stats_.upscale_declined;
    }
    it = kept_.emplace(content, view).first;  // null too: asked once
  }
  return it->second;
}

// GuestTextures::UpscaledImage: the image upscaler's RGBA8 copy of a k_8_8_8_8 or DXT4_5 2D texture of one level and
// slice, made once for its data.
VkImageView TexturePatcher::upscaled_image(Entry& e, const draw::GuestTextureLoad& load, const TextureInputs& in) {
  const resources::TextureKey& key = load.texture->key;
  const uint32_t w = key.width, h = key.height, format = uint32_t(key.format);
  if ((format != kFormat8888 && format != kFormatDxt45) || !one_2d(key) || !load.guest_base) return VK_NULL_HANDLE;
  const size_t bytes = format == kFormat8888 ? size_t(w) * h * 4 : size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
  if (load.guest_base_size < bytes) return VK_NULL_HANDLE;
  const uint64_t content = data_hash(load.guest_base, bytes) ^ (uint64_t(format) << 56) ^ (uint64_t(w) << 32) ^
                           (uint64_t(h) << 16) ^ 0x5348415250494Dull;
  auto it = kept_.find(content);
  if (it == kept_.end()) {
    VkImageView view = VK_NULL_HANDLE;
    std::vector<std::vector<uint8_t>> rgba(1);
    uint32_t scale = 0;
    bool enlarged = false;
    if (in.upscale_async) {  // win-0486: enlarged on the worker; drawn as the game's until it is done
      Result r;
      if (!take(content, r)) {
        Job job;
        job.kind = Job::kImage, job.key = content, job.width = w, job.height = h, job.format = format;
        job.tiled = key.tiled;
        job.guest.assign(load.guest_base, load.guest_base + std::max<uint64_t>(bytes, load.guest_base_size));
        defer(e, generation_.load(std::memory_order_acquire), content);
        ++stats_.deferred;
        queue(std::move(job));
        return VK_NULL_HANDLE;
      }
      enlarged = r.ok, rgba[0] = std::move(r.pixels), scale = r.scale;
    } else {
      enlarged = in.upscaler_image(w, h, format, key.tiled, load.guest_base, rgba[0], scale);
    }
    if (enlarged && scale >= 2 && scale <= 8 && rgba[0].size() == size_t(w) * scale * size_t(h) * scale * 4) {
      // The host holds a guest k_8_8_8_8 texture's words byte swapped (B, G, R, A) and the draws' swizzle is for that;
      // a DXT texture's as R, G, B, A.
      if (format == kFormat8888) {
        for (size_t i = 0; i + 3 < rgba[0].size(); i += 4) std::swap(rgba[0][i], rgba[0][i + 2]);
      }
      view = host_ ? host_->make(VK_FORMAT_R8G8B8A8_UNORM, w * scale, h * scale, rgba) : VK_NULL_HANDLE;
      if (view) ++stats_.upscaled_images;
      else ++stats_.make_failed;
    } else {
      ++stats_.upscale_declined;
    }
    it = kept_.emplace(content, view).first;  // null too: asked once
  }
  return it->second;
}

// One holder of an HD picture of the hook's own lets go (a texture, or the cache): freed when none holds it and no draw
// has it, else once released.
void TexturePatcher::drop_owned(VkImageView view) {
  auto it = owned_.find(view);
  if (it == owned_.end()) return;
  if (it->second.holds != 0) --it->second.holds;
  if (it->second.holds != 0 || it->second.drawn != 0) return;
  owned_.erase(it);
  ++stats_.freed;
  if (host_) host_->free(view, host_->mark());
}

void TexturePatcher::released(const resources::TextureKey& key, VkImageView view, uint64_t point) {
  (void)key;
  auto it = owned_.find(view);
  if (it == owned_.end()) return;  // a copy kept for its data: it lives on
  if (it->second.drawn != 0) --it->second.drawn;
  if (it->second.drawn != 0 || it->second.holds != 0) return;
  owned_.erase(it);
  ++stats_.freed;
  if (host_) host_->free(view, point);
}

// GuestTextures::KeepHd: at most 32 pictures, the least recently used out.
void TexturePatcher::keep_hd(uint64_t key, VkImageView view, bool own) {
  if (hd_cache_.size() >= kHdCacheEntries && !hd_cache_.count(key)) {
    auto oldest = hd_cache_.begin();
    for (auto it = hd_cache_.begin(); it != hd_cache_.end(); ++it)
      if (it->second.used < oldest->second.used) oldest = it;
    const VkImageView out = oldest->second.view;
    hd_cache_.erase(oldest);
    ++stats_.hd_evicted;
    drop_owned(out);
  }
  ++owned_[view].holds;
  ++stats_.hd_kept;
  auto it = hd_cache_.find(key);
  if (it == hd_cache_.end()) {
    hd_cache_[key] = CachedHd{view, own, ++hd_clock_};
    return;
  }
  const VkImageView old = it->second.view;
  it->second = CachedHd{view, own, ++hd_clock_};
  drop_owned(old);
}

// GuestTextures::ServePrepared, at each draw's request: a picture the worker made goes into the cache (one at a time,
// 8 ms apart), and when the worker is idle it is started for a new list (every texture the patcher took) or for the
// textures taken at a load since it last started, once none was taken for 750 ms.
void TexturePatcher::serve_prepared(const TextureInputs& in) {
  if (prepared_waiting_.load(std::memory_order_acquire)) {
    const double now = now_of(in);
    if (now - prepared_upload_at_ >= 0.008) {
      PreparedHd made;
      {
        std::lock_guard lock(prepared_mutex_);
        if (!prepared_.empty()) made = std::move(prepared_.front()), prepared_.pop_front();
        if (prepared_.empty()) prepared_waiting_.store(false, std::memory_order_release);
      }
      if (made.key && !hd_cache_.count(made.key)) {
        prepared_upload_at_ = now;
        const VkImageView view =
            host_ ? host_->make(VK_FORMAT_R8G8B8A8_UNORM, made.hd_width, made.hd_height, made.chain) : VK_NULL_HANDLE;
        if (view) {
          owned_[view] = Owned{};
          keep_hd(made.key, view, made.own);
          ++stats_.prepared_uploads;
        } else {
          ++stats_.make_failed;
        }
      }
    }
  }
  if (prepare_busy_.load(std::memory_order_acquire)) return;
  const uint32_t generation = in.variants ? in.variants(nullptr) : 0;
  const bool all = generation != prepare_generation_;
  if (!all && prepare_new_.empty()) return;
  // Not while the patcher's textures are still loading: 750 ms after the last.
  if (now_of(in) - patched_at_ < 0.75) return;
  prepare_generation_ = generation;
  std::vector<KeyId> ids;
  if (all) {
    for (const auto& [id, e] : entries_)
      if (e.in_set) ids.push_back(id);
  } else {
    ids.assign(prepare_new_.begin(), prepare_new_.end());
  }
  prepare_new_.clear();
  std::vector<uint32_t> variants;
  if (in.variants) in.variants(&variants);
  if (variants.empty() || !in.patcher) return;
  // Only where an HD picture is made: the upscaler's only while its copies are drawn, or the pack's.
  if (!(in.upscaler_rgba && upscale_now(in)) && !pack_of(in)) return;
  std::vector<PrepareJob> jobs;
  for (const KeyId& id : ids) {
    auto found = entries_.find(id);
    if (found == entries_.end() || !found->second.in_set || !found->second.guest) continue;
    const Entry& e = found->second;
    const uint32_t w = e.key.width, h = e.key.height;
    // A texture whose data the game is changing (offered again at its load).
    if (hd_content(e.guest, e.guest_size, w, h) != e.content) {
      ++stats_.prepare_changed;
      continue;
    }
    PrepareJob job;
    job.width = w, job.height = h;
    job.hashed = size_t(std::min<uint64_t>(e.guest_size, 65536));
    const size_t bytes = std::max(size_t(w) * h * 4, job.hashed);
    if (e.guest_size < bytes) continue;
    job.guest.assign(e.guest, e.guest + bytes);
    jobs.push_back(std::move(job));
  }
  if (jobs.empty()) return;
  std::unordered_set<uint64_t> known;  // the pictures kept already, or made and not uploaded yet
  for (const auto& [key, cached] : hd_cache_) known.insert(key);
  {
    std::lock_guard lock(prepared_mutex_);
    for (const PreparedHd& made : prepared_) known.insert(made.key);
  }
  ++stats_.prepare_starts;
  stats_.prepare_jobs += jobs.size();
  if (prepare_thread_.joinable()) prepare_thread_.join();  // finished (not busy)
  prepare_busy_.store(true, std::memory_order_release);
  prepare_thread_ = std::thread([this, jobs = std::move(jobs), variants = std::move(variants),
                                 known = std::move(known)]() mutable {
    make_prepared(std::move(jobs), std::move(variants), std::move(known));
  });
}

// GuestTextures::MakePrepared, the worker: each texture offered to the patcher in each variant at the game's size; a
// picture not kept yet is drawn at the HD size into the pack's or the upscaler's picture (made once a texture), with
// its levels.
void TexturePatcher::make_prepared(std::vector<PrepareJob> jobs, std::vector<uint32_t> variants,
                                   std::unordered_set<uint64_t> known) {
  name_this_thread("BF Prepare textures");
  const TextureInputs in = inputs_ ? inputs_() : TextureInputs{};
  const PatchFn patch = in.patcher;
  const UpscaleRgbaFn upscale = upscale_now(in) ? in.upscaler_rgba : nullptr;
  HdPack* pack = pack_of(in);
  auto variant_is = [&](uint32_t v) {
    if (in.set_variant) in.set_variant(v);
  };
  for (const PrepareJob& job : jobs) {
    if (!patch) break;
    const uint32_t w = job.width, h = job.height;
    const uint8_t* guest = job.guest.data();
    const uint64_t content = hd_content(guest, job.hashed, w, h);
    const HdEntry* pe = hd_entry_for(pack, content, w, h);
    if (!pe && !upscale) continue;
    std::vector<uint8_t> base;
    uint32_t scale = 0;
    bool based = false;
    for (const uint32_t variant : variants) {
      prepared_offered_.fetch_add(1, std::memory_order_relaxed);
      std::vector<uint8_t> rgba;
      variant_is(variant);
      const bool took = patch(w, h, guest, rgba, true, 1, nullptr);
      variant_is(0);
      if (!took || rgba.size() != size_t(w) * h * 4) continue;
      const uint64_t key = hd_cache_key(data_hash(rgba.data(), rgba.size()) | 1, content, pe != nullptr);
      if (!known.insert(key).second) continue;  // kept already, or the same picture as another variant's
      if (!based) {
        based = true;
        if (pe) {
          scale = pe->hd_width / w;
          if (!pack->read(*pe, base) || base.size() < size_t(pe->hd_width) * pe->hd_height * 4) base.clear();
        } else if (!upscale(w, h, guest, base, scale) || scale < 2 || scale > 8 ||
                   base.size() != size_t(w) * scale * h * scale * 4) {
          base.clear();
        }
      }
      if (base.empty()) break;
      const uint32_t hw = w * scale, hh = h * scale;
      PreparedHd out;
      out.chain.resize(1);
      variant_is(variant);
      const bool drew = patch(w, h, guest, out.chain[0], true, scale, base.data());
      variant_is(0);
      if (!drew || out.chain[0].size() != size_t(hw) * hh * 4) continue;
      make_levels(out.chain, hw, hh);
      out.key = key, out.width = w, out.height = h, out.hd_width = hw, out.hd_height = hh;
      out.variant = variant, out.own = !pe;
      prepared_made_.fetch_add(1, std::memory_order_relaxed);
      std::lock_guard lock(prepared_mutex_);
      prepared_.push_back(std::move(out));
      prepared_waiting_.store(true, std::memory_order_release);
    }
  }
  prepare_busy_.store(false, std::memory_order_release);
}

void TexturePatcher::request() {
  const TextureInputs in = inputs_ ? inputs_() : TextureInputs{};
  if (in.repatch_count != repatched_ || own_repatch_) {
    // RequestTextures (D160): every texture of the set offered again before the draw binds anything. Here it loads
    // again at its next binding, and this hook is told that load. ServeUpscales's RepatchTextures too (win-0486).
    repatched_ = in.repatch_count;
    own_repatch_ = false;
    ++stats_.repatch_asks;
    for (auto& [id, e] : entries_) {
      if (!e.in_set) continue;
      ++stats_.repatch_reloads;
      e.full = true;  // a whole load, even when the setting's change asks for a load too (Entry::gate)
      if (host_) host_->reload(e.key);
    }
  }
  serve_prepared(in);
  serve_upscales();
  if (!upscaled_seen_ || in.upscaled_on != upscaled_on_) {
    // GuestTextures::View reads SetUpscaledTextures at each binding. Here the view is given at a load, so a texture
    // with an upscaled view loads again when it changes.
    const bool changed = upscaled_seen_;
    upscaled_seen_ = true;
    upscaled_on_ = in.upscaled_on;
    if (changed) {
      for (auto& [id, e] : entries_) {
        if (!e.hd_view || !e.hd_own) continue;
        ++stats_.view_reloads;
        e.full = true;
        if (host_) host_->reload(e.key);
      }
    }
  }
  if (!hd_textures_seen_ || in.hd_textures != hd_textures_) {
    // GuestTextures::View reads native_x_renderer_hd_textures at each binding. Here the view is given at a load, so a
    // texture with a pack's picture loads again when it changes, keeping its pictures (load).
    const bool changed = hd_textures_seen_;
    hd_textures_seen_ = true;
    hd_textures_ = in.hd_textures;
    if (changed) {
      for (auto& [id, e] : entries_) {
        if (!e.hd_view || e.hd_own) continue;
        e.gate = true;
        ++stats_.pack_reloads;
        if (host_) host_->reload(e.key);
      }
    }
  }
  // GetView's retry (win-0486): a texture whose larger picture was put off, now drawn, tried again once the worker
  // finished another enlargement since (at once for one put off as not drawn). NativeXRenderer tries at the texture's
  // next binding; here it loads again at its next binding, and only once its own enlargement is done or no longer
  // asked for (patcher.h). Looked at only when the generation moved or one was added.
  if (in.upscaled_on && !deferred_.empty()) {
    const uint32_t generation = generation_.load(std::memory_order_acquire);
    if (generation != deferred_gen_ || deferred_added_) {
      deferred_gen_ = generation;
      deferred_added_ = false;
      std::lock_guard lock(mutex_);  // done_
      for (auto it = deferred_.begin(); it != deferred_.end();) {
        auto found = entries_.find(*it);
        if (found == entries_.end() || !found->second.hd_deferred) {
          it = deferred_.erase(it);
          continue;
        }
        Entry& e = found->second;
        if (e.hd_retry_gen == generation || (e.hd_job && !done_.count(e.hd_job) && queued_.count(e.hd_job))) {
          ++it;
          continue;
        }
        it = deferred_.erase(it);
        e.hd_deferred = false;
        if (!e.hd_patched && !e.in_set) {
          e.retry = true;
          ++stats_.retries;
          if (host_) host_->reload(e.key);
        }
      }
    }
  }
}

}  // namespace bf::render::features::extras
