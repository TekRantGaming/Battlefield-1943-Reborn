// The test of the texture hook (task T-0214, ../patcher.h): random loads told to the hook, against a model of
// NativeXRenderer's GuestTextures written from its lines (guest_textures.cpp of Reborn 96ff0b1f): Patch after a load of
// the base level (the format, level, slice and size tests, the patcher's arguments, the set of textures it took, the
// pictures written only at width x height x 4 bytes), PatchHd with the RGBA upscaler (the patcher's second call at the
// larger size, the levels made by alpha weight), HdView's Upscaled and UpscaledImage (made once for their data, the
// bytes of a k_8_8_8_8 copy swapped), View (the larger picture drawn while SetUpscaledTextures is on) and
// RequestTextures's offer again (D160). A made up layer stands for the session: it makes no image, it counts them, and
// it checks that no image is freed while a texture still draws it, and that every image is freed in the end.
// No GPU: the hook only reads and writes the load's bytes.
//
// Reborn 0.4.8.7 (win-0486, guest_textures.cpp of 4b5b8a0f): a third argument `shown` runs the random loads with
// native_x_renderer_upscale_when_shown on (UpscaleNow, HdView's put off texture and GetView's retry in the model), and
// test_async checks the worker of native_x_renderer_upscale_async case by case (TakeUpscale, QueueUpscale,
// UpscaleWorker, ServeUpscales and GetView's retry by the worker's generation), its upscalers held by a gate.
// Row 42 (N13): the random loads keep the model's cache of HD pictures (HdCacheKey, KeepHd: 32, the least recently used
// out), and test_prepare checks PrepareTexturePictures (ServePrepared, MakePrepared) case by case on a made up clock.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <vector>

#include "../patcher.h"

namespace {

using bf::render::features::extras::TextureHost;
using bf::render::features::extras::TextureInputs;
using bf::render::features::extras::TexturePatcher;

int failures = 0, checks = 0;
uint32_t g_round = 0;
void check(bool ok, const char* what) {
  ++checks;
  if (!ok && ++failures <= 30) std::printf("FAIL round %u: %s\n", g_round, what);
}

// What the made up patcher and upscalers answer next, and what they were given.
struct State {
  TextureInputs in;
  int answer = 0;     // the patcher at scale 1: 0 no, 1 yes with w x h x 4 bytes, 2 yes with another size, 3 yes empty
  int hd_answer = 0;  // the patcher at a larger scale: 0 no, 1 yes with the right size, 2 yes with another size
  int up_answer = 0;  // the upscalers: 0 no, 1 yes, 2 yes with a scale out of 2 to 8, 3 yes with a wrong size
  uint32_t up_scale = 2;
  uint8_t fill = 0;
  struct Call {
    uint32_t w, h, scale;
    const uint8_t* guest;
    bool again;
    const uint8_t* hd;
  };
  std::vector<Call> patch_calls;
  uint32_t up8_calls = 0, uprgba_calls = 0, upimg_calls = 0;
  const uint8_t* last_rgba_base = nullptr;  // the data the RGBA upscaler gave
} g;

uint8_t content_byte(const uint8_t* guest, size_t i) { return uint8_t(guest[i % 16] * 3 + i); }

bool made_up_patch(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, bool again, uint32_t scale,
                   const uint8_t* hd) {
  g.patch_calls.push_back({w, h, scale, guest, again, hd});
  const int answer = scale == 1 ? g.answer : g.hd_answer;
  if (answer == 0) return false;
  const size_t size = size_t(w) * scale * h * scale * 4;
  if (answer == 1) {
    rgba.resize(size);
    for (size_t i = 0; i < size; ++i) rgba[i] = uint8_t(g.fill + i * 7 + (i % 4 == 3 ? i / 5 : 0));
  } else if (answer == 2) {
    rgba.assign(size + 4, 0xEE);
  }
  return true;
}

// The upscalers answer from the guest data's first 16 bytes, so the same data gives the same copy.
bool up_size(uint32_t& scale, size_t& size, size_t one) {
  if (g.up_answer == 0) return false;
  scale = g.up_answer == 2 ? 9 : g.up_scale;
  size = one * scale * scale + (g.up_answer == 3 ? 1 : 0);
  return true;
}
bool made_up_upscale(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& out, uint32_t& scale) {
  ++g.up8_calls;
  size_t size;
  if (!up_size(scale, size, size_t(w) * h)) return false;
  out.resize(size);
  for (size_t i = 0; i < size; ++i) out[i] = content_byte(guest, i);
  return true;
}
bool made_up_upscale_rgba(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, uint32_t& scale) {
  ++g.uprgba_calls;
  size_t size;
  if (!up_size(scale, size, size_t(w) * h * 4)) return false;
  rgba.resize(size);
  for (size_t i = 0; i < size; ++i) rgba[i] = content_byte(guest, i + 1);
  g.last_rgba_base = rgba.data();
  return true;
}
bool made_up_upscale_image(uint32_t w, uint32_t h, uint32_t format, bool tiled, const uint8_t* guest,
                           std::vector<uint8_t>& rgba, uint32_t& scale) {
  ++g.upimg_calls;
  (void)format, (void)tiled;
  size_t size;
  if (!up_size(scale, size, size_t(w) * h * 4)) return false;
  rgba.resize(size);
  for (size_t i = 0; i < size; ++i) rgba[i] = content_byte(guest, i + 2);
  return true;
}

TextureInputs inputs() { return g.in; }

// The made up layer.
struct Made {
  VkFormat format;
  uint32_t width, height;
  std::vector<std::vector<uint8_t>> levels;
};
class FakeHost final : public TextureHost {
 public:
  bool reload(const bf::resources::TextureKey& key) override {
    reloads.push_back(key.base_page);
    return true;
  }
  VkImageView make(VkFormat format, uint32_t width, uint32_t height,
                   const std::vector<std::vector<uint8_t>>& levels) override {
    if (fail_next) {
      fail_next = false;
      return VK_NULL_HANDLE;
    }
    const VkImageView view = reinterpret_cast<VkImageView>(uintptr_t(next++) * 16);
    made[view] = Made{format, width, height, levels};
    last = view;
    return view;
  }
  void free(VkImageView view, uint64_t point) override {
    check(made.count(view) == 1, "a view freed that was made and not freed");
    check(drawn_by(view) == 0, "a view freed while a texture draws it");
    check(point <= point_, "freed after a point already given");
    made.erase(view);
    ++frees;
  }
  uint64_t mark() override { return point_; }
  size_t drawn_by(VkImageView view) const {
    size_t n = 0;
    for (const auto& [page, v] : replacement) n += v == view;
    return n;
  }

  bool fail_next = false;
  uint64_t next = 1, point_ = 0;
  uint64_t frees = 0;
  VkImageView last = VK_NULL_HANDLE;
  std::map<VkImageView, Made> made;
  std::vector<uint32_t> reloads;
  std::map<uint32_t, VkImageView> replacement;  // by base page: the view each texture draws (HostTexture::replacement)
};

// The model's state of a texture (NativeXRenderer's HostTexture fields for these features).
struct ModelTexture {
  bool in_set = false;
  VkImageView hd_patched = VK_NULL_HANDLE;
  VkImageView hd_view = VK_NULL_HANDLE;
  bool hd_own = false;
  bool hd_deferred = false;  // win-0486
  bool retry = false;        // asked to load again by GetView's retry
};

// ---- test_async: the worker (win-0486), case by case. ----

// The gate the worker's upscalers wait at, and what they were asked.
std::mutex gate_mutex;
std::condition_variable gate_cv;
int gate_permits = -1;  // enlargements let through: -1 all, else that many more
int async_answer = 1;  // 1: an enlargement at scale 2, 0: no
uint32_t async_up8 = 0, async_img = 0, async_rgba = 0;
void gate_wait() {
  std::unique_lock lock(gate_mutex);
  gate_cv.wait(lock, [] { return gate_permits != 0; });
  if (gate_permits > 0) --gate_permits;
}
void set_gate(bool open) {
  {
    std::lock_guard lock(gate_mutex);
    gate_permits = open ? -1 : 0;
  }
  gate_cv.notify_all();
}
void let_one() {
  {
    std::lock_guard lock(gate_mutex);
    ++gate_permits;
  }
  gate_cv.notify_all();
}
bool async_upscale(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& out, uint32_t& scale) {
  gate_wait();
  ++async_up8;
  if (!async_answer) return false;
  scale = 2;
  out.resize(size_t(w) * h * 4);
  for (size_t i = 0; i < out.size(); ++i) out[i] = content_byte(guest, i);
  return true;
}
bool async_upscale_image(uint32_t w, uint32_t h, uint32_t, bool, const uint8_t* guest, std::vector<uint8_t>& rgba,
                         uint32_t& scale) {
  gate_wait();
  ++async_img;
  if (!async_answer) return false;
  scale = 2;
  rgba.resize(size_t(w) * h * 16);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = content_byte(guest, i + 2);
  return true;
}
bool async_upscale_rgba(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, uint32_t& scale) {
  gate_wait();
  ++async_rgba;
  if (!async_answer) return false;
  scale = 2;
  rgba.resize(size_t(w) * h * 16);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = content_byte(guest, i + 1);
  return true;
}

// One texture of the cases: its key, its guest data, and a load of its base.
struct Tex {
  bf::resources::TextureKey key{};
  std::vector<uint8_t> guest;
  bf::render::draw::HostTexture texture;
  std::vector<bf::resources::LoadedLevel> levels;
  Tex(uint32_t page, uint32_t format, uint32_t w, uint32_t h, uint8_t seed) {
    key.valid = true;
    key.base_page = page;
    key.dimension = bf::resources::Dimension::k2DOrStacked;
    key.width = w;
    key.height = h;
    key.depth_or_array_size = 1;
    key.format = bf::resources::Format(format);
    guest.resize(size_t(w) * h * 4);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = uint8_t(seed * 31 + i * 5);
    texture.key = key;
  }
  // The hook told a load of the base; the view it leaves.
  VkImageView load(TexturePatcher& hook, bool again) {
    levels.assign(1, {});
    levels[0].level = 0;
    levels[0].width_blocks = key.width;
    levels[0].height_blocks = key.height;
    levels[0].depth = 1;
    levels[0].slices = 1;
    levels[0].row_bytes = key.width * 4;
    levels[0].data.assign(size_t(key.width) * key.height * 4, 0);
    bf::render::draw::GuestTextureLoad l;
    l.texture = &texture;
    l.base = true;
    l.mips = true;
    l.again = again;
    l.guest_base = guest.data();
    l.guest_base_size = guest.size();
    l.levels = &levels;
    hook.load(l);
    return l.view;
  }
};

void reset_inputs() {
  g = State{};
  g.in.upscaled_on = true;
  g.in.upscale_when_shown = true;
  g.in.upscale_async = true;
  async_answer = 1;
  async_up8 = async_img = async_rgba = 0;
  set_gate(true);
}

void test_async() {
  // A: the upscaler's copy on the worker; tried again only once the worker finished another enlargement.
  {
    reset_inputs();
    g.in.upscaler = &async_upscale;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      Tex a(0x500, 2, 16, 8, 1);
      set_gate(false);
      check(a.load(hook, false) == VK_NULL_HANDLE, "async: drawn as the game's until its copy is done");
      check(hook.deferred(a.key) && hook.stats().jobs == 1 && hook.stats().deferred == 1, "async: put off, one job");
      hook.request();
      check(host.reloads.empty(), "async: not tried again before the worker finished an enlargement");
      check(a.load(hook, true) == VK_NULL_HANDLE && hook.stats().jobs == 1,
            "async: a load meanwhile asks no second enlargement (QueueUpscale's queued set)");
      set_gate(true);
      hook.wait_idle();
      hook.request();
      check(host.reloads == std::vector<uint32_t>{0x500} && hook.stats().retries == 1,
            "async: tried again once the worker's generation moved (GetView's retry)");
      host.reloads.clear();
      const VkImageView v = a.load(hook, true);
      check(v != VK_NULL_HANDLE && host.made.count(v) && host.made[v].format == VK_FORMAT_R8_UNORM &&
                host.made[v].width == 32 && host.made[v].height == 16,
            "async: the copy made from the worker's enlargement (R8 at scale 2)");
      check(host.made.count(v) && host.made[v].levels[0][0] == content_byte(a.guest.data(), 0),
            "async: the copy's data is the worker's");
      check(async_up8 == 1 && hook.stats().jobs_taken == 1 && !hook.deferred(a.key), "async: enlarged once, taken");
      Tex b(0x501, 2, 16, 8, 1);
      check(b.load(hook, false) == v && hook.stats().jobs == 1, "async: the same data finds the copy kept");
      hook.request();
      check(host.reloads.empty(), "async: nothing more to try");
    }
    check(host.made.empty(), "async: every image freed");
  }
  // B: the image upscaler's copy; the load that tries again with the data unchanged is not offered to the patcher.
  {
    reset_inputs();
    g.in.upscaler_image = &async_upscale_image;
    g.in.patcher = &made_up_patch;
    g.answer = 0;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      Tex a(0x510, 6, 8, 8, 2);
      set_gate(false);
      check(a.load(hook, false) == VK_NULL_HANDLE && g.patch_calls.size() == 1, "async image: offered, put off");
      set_gate(true);
      hook.wait_idle();
      hook.request();
      check(host.reloads == std::vector<uint32_t>{0x510}, "async image: tried again");
      const VkImageView v = a.load(hook, true);
      check(v != VK_NULL_HANDLE && g.patch_calls.size() == 1 && hook.stats().view_only == 1,
            "async image: the retry only looks for the copy (not offered to the patcher again)");
      check(host.made.count(v) && host.made[v].format == VK_FORMAT_R8G8B8A8_UNORM &&
                host.made[v].levels[0][0] == content_byte(a.guest.data(), 4),
            "async image: RGBA8, bytes 0 and 2 swapped for k_8_8_8_8");
      a.load(hook, false);
      check(g.patch_calls.size() == 2, "async image: a load of changed data is offered again");
    }
    check(host.made.empty(), "async image: every image freed");
  }
  // C: PatchHd on the worker; the atlas offered again once the worker has nothing left (ServeUpscales).
  {
    reset_inputs();
    g.in.upscaler_rgba = &async_upscale_rgba;
    g.in.patcher = &made_up_patch;
    g.answer = 1;
    g.hd_answer = 1;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      Tex a(0x520, 6, 8, 4, 3);
      set_gate(false);
      check(a.load(hook, false) == VK_NULL_HANDLE && g.patch_calls.size() == 1 && hook.stats().written == 1,
            "async HD: the patcher's pictures at the game's size, the HD picture put off");
      check(hook.stats().hd_deferred == 1 && hook.stats().jobs == 1 && hook.is_patched(a.key), "async HD: one job");
      hook.request();
      check(host.reloads.empty() && hook.stats().worker_repatches == 0, "async HD: not offered while the worker works");
      set_gate(true);
      hook.wait_idle();
      hook.request();
      check(host.reloads.empty() && hook.stats().worker_repatches == 1,
            "async HD: RepatchTextures once the worker is done, read at the next draw");
      hook.request();
      check(host.reloads == std::vector<uint32_t>{0x520}, "async HD: the patched atlas offered again");
      host.reloads.clear();
      g.patch_calls.clear();
      const VkImageView v = a.load(hook, true);
      check(g.patch_calls.size() == 2 && g.patch_calls[1].scale == 2, "async HD: PatchHd over the worker's picture");
      check(v != VK_NULL_HANDLE && v == hook.hd_view(a.key) && host.made.count(v) && host.made[v].width == 16,
            "async HD: the HD picture drawn");
      check(async_rgba == 1, "async HD: enlarged once");
      hook.request();
      check(host.reloads.empty(), "async HD: offered once");
    }
    check(host.made.empty(), "async HD: every image freed");
  }
  // D: not drawn now (upscale_when_shown), on the draw's thread: made at a draw once drawn.
  {
    reset_inputs();
    g.in.upscale_async = false;
    g.in.upscaled_on = false;
    g.in.upscaler = &async_upscale;
    g.in.upscaler_rgba = &async_upscale_rgba;
    g.in.patcher = &made_up_patch;
    g.answer = 1;
    g.hd_answer = 1;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      Tex a(0x530, 2, 8, 8, 4), atlas(0x531, 6, 8, 8, 5), other(0x532, 7, 8, 8, 6);
      check(a.load(hook, false) == VK_NULL_HANDLE && async_up8 == 0 && hook.deferred(a.key),
            "shown: not made while not drawn, put off");
      check(atlas.load(hook, false) == VK_NULL_HANDLE && async_rgba == 0 && hook.stats().hd_not_shown == 1,
            "shown: PatchHd not made while not drawn");
      other.load(hook, false);
      check(!hook.deferred(other.key), "shown: a texture no upscaler takes is not put off");
      hook.request();
      check(host.reloads.empty(), "shown: not tried while not drawn");
      g.in.upscaled_on = true;
      hook.request();
      check(host.reloads == std::vector<uint32_t>{0x530}, "shown: tried at a draw once drawn (GetView)");
      const VkImageView v = a.load(hook, true);
      check(v != VK_NULL_HANDLE && async_up8 == 1, "shown: made and drawn");
      // The setting off: made at every load, as NativeXRenderer 0.4.8 does, drawn only while on.
      g.in.upscale_when_shown = false;
      g.in.upscaled_on = false;
      Tex c(0x533, 2, 8, 8, 7);
      check(c.load(hook, false) == VK_NULL_HANDLE && async_up8 == 2 && !hook.deferred(c.key),
            "shown off: made at the load, not drawn while off");
    }
    check(host.made.empty(), "shown: every image freed");
  }
  // E: more than 32 answers waiting are dropped while the worker is idle (ServeUpscales), and asked for again when
  // their textures try again. Here the textures are not drawn while the answers wait (SetUpscaledTextures off).
  {
    reset_inputs();
    g.in.upscaler = &async_upscale;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      std::vector<Tex*> texs;
      for (uint32_t i = 0; i < 33; ++i) texs.push_back(new Tex(0x600 + i, 2, 4, 4, uint8_t(10 + i)));
      for (Tex* t : texs) t->load(hook, false);
      hook.wait_idle();
      g.in.upscaled_on = false;
      hook.request();
      check(hook.stats().done_cleared == 33 && host.reloads.empty(), "clear: 33 dropped, none tried while not drawn");
      g.in.upscaled_on = true;
      hook.request();
      check(host.reloads.size() == 33, "clear: all tried again once drawn");
      host.reloads.clear();
      set_gate(false);
      uint32_t again = 0;
      for (Tex* t : texs) again += t->load(hook, true) == VK_NULL_HANDLE && hook.deferred(t->key);
      check(again == 33 && hook.stats().jobs == 66, "clear: each put off and asked again");
      // Taken as they are done, one enlargement let through at a time: each drawn at the first draw after its own.
      uint32_t given = 0, wrong = 0;
      for (uint32_t one = 0; one < 33; ++one) {
        let_one();
        std::vector<uint32_t> pages;
        for (int spin = 0; spin < 2000000 && pages.empty(); ++spin) {
          hook.request();
          pages.swap(host.reloads);
          if (pages.empty()) std::this_thread::yield();
        }
        wrong += pages.size() != 1;
        for (uint32_t page : pages) given += texs[page - 0x600]->load(hook, true) != VK_NULL_HANDLE;
      }
      set_gate(true);
      check(wrong == 0, "clear: one texture tried for each enlargement done");
      check(given == 33 && async_up8 == 66 && hook.stats().done_cleared == 33,
            "clear: then made, each once more, none dropped again");
      check(hook.stats().retries == 66, "clear: each texture tried only once its own enlargement was done");
      for (Tex* t : texs) delete t;
    }
    check(host.made.empty(), "clear: every image freed");
  }
  // F: the worker's answer of no is kept as no for that data.
  {
    reset_inputs();
    g.in.upscaler = &async_upscale;
    async_answer = 0;
    FakeHost host;
    {
      TexturePatcher hook(&inputs, &host);
      Tex a(0x700, 2, 8, 8, 9);
      a.load(hook, false);
      hook.wait_idle();
      hook.request();
      check(a.load(hook, true) == VK_NULL_HANDLE && !hook.deferred(a.key) && hook.stats().upscale_declined == 1,
            "no: kept as no");
      a.load(hook, false);
      hook.request();
      check(hook.stats().jobs == 1 && async_up8 == 1, "no: not asked again");
    }
  }
}

// ---- test_prepare: PrepareTexturePictures (row 42), case by case. ----

thread_local uint32_t tl_variant = 0;  // TexturePatchVariant of this thread
uint32_t game_variant = 0;             // the game's state the patcher draws on other threads
std::thread::id main_thread;
std::atomic<uint32_t> variant_on_main{0}, patch_on_worker{0}, prep_up_calls{0};
std::vector<uint32_t> list_variants;
uint32_t list_generation = 0;
double test_time = 0;
void set_variant_fn(uint32_t v) { tl_variant = v; }
uint32_t variants_fn(std::vector<uint32_t>* out) {
  if (out) *out = list_variants;
  return list_generation;
}
double clock_fn() { return test_time; }
bool variant_patch(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, bool, uint32_t scale,
                   const uint8_t*) {
  const bool on_main = std::this_thread::get_id() == main_thread;
  if (on_main && tl_variant) ++variant_on_main;
  if (!on_main) ++patch_on_worker;
  const uint32_t v = tl_variant ? tl_variant : game_variant;
  rgba.resize(size_t(w) * scale * h * scale * 4);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(v * 16 + 1 + i * 3 + guest[i % 16]);
  return true;
}
bool prep_upscale_rgba(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, uint32_t& scale) {
  ++prep_up_calls;
  scale = 2;
  rgba.resize(size_t(w) * h * 16);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = content_byte(guest, i);
  return true;
}

void test_prepare() {
  main_thread = std::this_thread::get_id();
  g = State{};
  g.in.patcher = &variant_patch;
  g.in.upscaler_rgba = &prep_upscale_rgba;
  g.in.upscale_when_shown = true;
  g.in.variants = &variants_fn;
  g.in.set_variant = &set_variant_fn;
  g.in.clock = &clock_fn;
  list_variants = {3, 5};
  list_generation = 1;
  test_time = 0;
  FakeHost host;
  {
    TexturePatcher hook(&inputs, &host);
    Tex a(0x800, 6, 8, 8, 1);
    const VkImageView v0 = a.load(hook, false);
    check(v0 != VK_NULL_HANDLE && hook.cached() == 1 && hook.is_cached(v0) && prep_up_calls == 1,
          "prepare: the HD picture made at the load and kept (KeepHd)");
    test_time = 0.5;
    hook.request();
    check(hook.stats().prepare_starts == 0, "prepare: not within 750 ms of the last texture taken at a load");
    test_time = 1.0;
    hook.request();
    check(hook.stats().prepare_starts == 1 && hook.stats().prepare_jobs == 1, "prepare: started for the new list");
    hook.wait_prepared();
    check(hook.prepared_made() == 2 && hook.prepared_offered() == 2 && prep_up_calls == 2,
          "prepare: each variant offered, the upscaler's picture made once for the texture");
    check(variant_on_main == 0 && patch_on_worker == 4, "prepare: the variants on the worker only, twice each");
    hook.request();
    check(hook.stats().prepared_uploads == 1 && hook.cached() == 2, "prepare: one picture uploaded at a request");
    test_time = 1.004;
    hook.request();
    check(hook.stats().prepared_uploads == 1, "prepare: the next not within 8 ms");
    test_time = 1.009;
    hook.request();
    check(hook.stats().prepared_uploads == 2 && hook.cached() == 3, "prepare: the next 8 ms later");
    // The game moves to state 3 and offers its atlases again: the picture made ahead is put back at once.
    game_variant = 3;
    ++g.in.repatch_count;
    hook.request();
    check(host.reloads == std::vector<uint32_t>{0x800}, "prepare: offered again (D160)");
    host.reloads.clear();
    const size_t made_before = host.made.size();
    const VkImageView v3 = a.load(hook, true);
    check(v3 != VK_NULL_HANDLE && v3 != v0 && hook.is_cached(v3) && hook.stats().hd_reused == 1 &&
              host.made.size() == made_before && prep_up_calls == 2,
          "prepare: state 3's picture from the cache, nothing made");
    // Back to state 0: the first picture is put back too.
    game_variant = 0;
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    check(a.load(hook, true) == v0 && hook.stats().hd_reused == 2, "prepare: state 0's picture put back");
    // A new list of the same variants: every texture again, nothing new.
    list_generation = 2;
    test_time = 2.0;
    hook.request();
    hook.wait_prepared();
    check(hook.stats().prepare_starts == 2 && hook.prepared_made() == 2, "prepare: a new list, the pictures known");
    // A variant twice: made once.
    list_variants = {7, 7};
    list_generation = 3;
    test_time = 2.5;
    hook.request();
    hook.wait_prepared();
    check(hook.prepared_made() == 3, "prepare: the same picture of two variants made once");
    test_time = 2.6;
    hook.request();
    check(hook.stats().prepared_uploads == 3 && hook.cached() == 4, "prepare: uploaded");
    // A texture taken at a load since: only it, 750 ms later.
    Tex b(0x801, 6, 8, 8, 2);
    test_time = 3.0;
    b.load(hook, false);
    test_time = 3.5;
    hook.request();
    check(hook.stats().prepare_starts == 3, "prepare: not within 750 ms of the new texture");
    test_time = 3.8;
    hook.request();
    hook.wait_prepared();
    check(hook.stats().prepare_starts == 4 && hook.stats().prepare_jobs == 4, "prepare: only the new texture");
    // Not drawn now (upscale_when_shown): not started.
    g.in.upscaled_on = false;
    list_generation = 4;
    test_time = 5.0;
    hook.request();
    check(hook.stats().prepare_starts == 4, "prepare: not while the upscaler's copies are not drawn");
    // A texture whose data changed since its load is left out.
    g.in.upscaled_on = true;
    a.guest[0] ^= 0xFF;
    list_generation = 5;
    test_time = 6.0;
    hook.request();
    hook.wait_prepared();
    check(hook.stats().prepare_changed == 1 && hook.stats().prepare_jobs == 5, "prepare: a changed texture left out");
    for (int i = 0; i < 20; ++i) {
      test_time += 0.01;
      hook.request();
    }
  }
  check(host.made.empty(), "prepare: every image freed");
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t seed = argc > 1 ? uint32_t(std::strtoul(argv[1], nullptr, 10)) : 1;
  const uint32_t rounds = argc > 2 ? uint32_t(std::strtoul(argv[2], nullptr, 10)) : 20000;
  const bool shown = argc > 3 && std::strcmp(argv[3], "shown") == 0;
  test_async();
  const int async_failures = failures, async_checks = checks;
  std::printf("async: %d checks, %d failures\n", async_checks, async_failures);
  test_prepare();
  std::printf("prepare: %d checks, %d failures\n", checks - async_checks, failures - async_failures);
  g = State{};
  g.in.upscale_when_shown = shown;
  std::mt19937 rng(seed);
  auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };

  FakeHost host;
  auto* hook = new TexturePatcher(&inputs, &host);
  // Every texture's key is fixed by its base page, so that a page always means the same texture.
  std::map<uint32_t, bf::resources::TextureKey> keys;
  std::map<uint32_t, ModelTexture> model;
  std::map<uint64_t, VkImageView> kept;  // the model's copies kept for their data (by guest content and kind)
  std::vector<std::vector<uint8_t>> contents(5);
  for (auto& c : contents) {
    c.resize(16);
    for (auto& b : c) b = uint8_t(rng());
  }
  uint32_t served = 0;
  bool seen_on = false, last_on = true;
  // The model's cache of HD pictures (row 42): by the patcher's picture (its fill and size), the content (which
  // content, the bytes hashed) and the texture's size; the least recently used out past 32.
  struct Cached {
    VkImageView view;
    uint64_t used;
  };
  std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t, uint64_t>, Cached> mcache;
  uint64_t mclock = 0, reused = 0;
  std::vector<std::pair<uint32_t, VkImageView>> to_release;  // views a texture stopped drawing, told at the "submit"
  uint64_t offered = 0, hd_made = 0, up_made = 0, img_made = 0, written = 0, given = 0, again_told = 0;

  for (g_round = 0; g_round < rounds; ++g_round) {
    const uint32_t page = 0x100 + pick(12);
    if (!keys.count(page)) {
      bf::resources::TextureKey key{};
      key.valid = true;
      key.base_page = page;
      key.mip_page = pick(4) ? 0 : 0x200;
      key.dimension = pick(10) ? bf::resources::Dimension::k2DOrStacked : bf::resources::Dimension::k3D;
      key.width = 1 + pick(24);
      key.height = 1 + pick(24);
      key.depth_or_array_size = pick(6) ? 1 : 2;
      key.mip_max_level = pick(5) ? 0 : 1 + pick(3);
      const uint32_t kinds[5] = {6, 6, 2, 20, pick(64)};
      key.format = bf::resources::Format(kinds[pick(5)]);
      key.tiled = pick(2);
      keys[page] = key;
    }
    const bf::resources::TextureKey& key = keys[page];
    const uint32_t w = key.width, h = key.height, format = uint32_t(key.format);
    bf::render::draw::HostTexture texture;
    texture.key = key;

    // The guest data: one of a few contents, so that the copies kept for their data are found again.
    const std::vector<uint8_t>& content = contents[pick(uint32_t(contents.size()))];
    std::vector<uint8_t> guest(size_t(w) * h * 4 + 64);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = content[i % 16];
    bf::render::draw::GuestTextureLoad load;
    load.texture = &texture;
    load.base = pick(6) != 0;
    load.mips = !load.base || pick(2);
    load.again = load.base && pick(4) == 0;
    load.guest_base = load.base ? guest.data() : nullptr;
    const uint32_t size_case = pick(10);
    load.guest_base_size = !load.base ? 0 : size_case == 0 ? uint64_t(w) * h - 1 : size_case == 1 ? uint64_t(w) * h * 4 - 1
                                                                                                 : uint64_t(w) * h * 4 + pick(4) * 16;
    std::vector<bf::resources::LoadedLevel> levels(1);
    levels[0].level = 0;
    levels[0].width_blocks = w;
    levels[0].height_blocks = h;
    levels[0].depth = 1;
    levels[0].slices = 1;
    levels[0].row_bytes = w * 4;
    levels[0].data.resize(size_t(w) * h * 4);
    for (auto& b : levels[0].data) b = uint8_t(rng());
    const bool unlike = pick(20) == 0;  // texels of another shape than NativeXRenderer's RGBA8 level
    if (unlike) levels[0].row_bytes += 4, levels[0].data.resize(levels[0].data.size() + 4 * h);
    load.levels = &levels;
    const std::vector<uint8_t> before = levels[0].data;
    const VkImageView view_before = host.replacement.count(page) ? host.replacement[page] : VK_NULL_HANDLE;
    load.view = view_before;

    g.in.patcher = pick(8) ? &made_up_patch : nullptr;
    g.in.upscaler = pick(2) ? &made_up_upscale : nullptr;
    g.in.upscaler_rgba = pick(2) ? &made_up_upscale_rgba : nullptr;
    g.in.upscaler_image = pick(2) ? &made_up_upscale_image : nullptr;
    if (pick(30) == 0) g.in.upscaled_on = !g.in.upscaled_on;
    g.answer = int(pick(4));
    g.hd_answer = pick(4) ? 1 : int(pick(3));
    g.up_answer = pick(3) ? 1 : int(pick(4));
    g.up_scale = 2 + pick(3);
    g.fill = uint8_t(pick(3) * 85);  // few pictures, so the cache finds them again
    g.patch_calls.clear();
    g.up8_calls = g.uprgba_calls = g.upimg_calls = 0;
    host.fail_next = pick(40) == 0;
    const uint64_t made_before = host.next;

    // ---- The model, from NativeXRenderer's lines. ----
    ModelTexture& m = model[page];
    // The made up layer's next handles: the first make of a round fails when fail_next is set.
    bool fail_pending = host.fail_next;
    uint64_t next = host.next;
    auto make = [&]() -> VkImageView {
      if (fail_pending) {
        fail_pending = false;
        return VK_NULL_HANDLE;
      }
      return reinterpret_cast<VkImageView>(uintptr_t(next++) * 16);
    };
    const uint64_t content_index = uint64_t(&content - contents.data());
    bool expect_written = false;
    uint32_t expect_patch_calls = 0, expect_up8 = 0, expect_uprgba = 0, expect_upimg = 0;
    VkImageView expect_hd_made = VK_NULL_HANDLE;
    uint32_t expect_hd_scale = 0;
    // A copy kept for its data: the same guest content, kind, format and size give the same copy.
    auto kept_copy = [&](uint64_t kind, uint32_t& calls) -> VkImageView {
      const uint64_t k = (kind << 60) ^ (uint64_t(format) << 52) ^ (uint64_t(w) << 32) ^ (uint64_t(h) << 16) ^
                         content_index;
      auto it = kept.find(k);
      if (it == kept.end()) {
        ++calls;
        it = kept.emplace(k, g.up_answer == 1 ? make() : VK_NULL_HANDLE).first;
      }
      return it->second;
    };
    // HdView with no pack.
    const bool now = g.in.upscaled_on || !g.in.upscale_when_shown;  // UpscaleNow (win-0486)
    auto hd_view = [&]() -> VkImageView {
      m.hd_own = false;
      m.hd_deferred = false;
      const bool one = key.dimension == bf::resources::Dimension::k2DOrStacked && key.depth_or_array_size == 1 &&
                       key.mip_max_level == 0;
      if (!now) {
        // Put off; tried again at a draw once drawn. Only a texture an upscaler could take (patcher.cpp could_upscale:
        // NativeXRenderer's try finds nothing for the others).
        const size_t img = format == 6 ? size_t(w) * h * 4 : size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
        m.hd_deferred = one && load.guest_base &&
                        ((g.in.upscaler && format == 2 && load.guest_base_size >= uint64_t(w) * h) ||
                         (g.in.upscaler_image && (format == 6 || format == 20) && load.guest_base_size >= img));
        return VK_NULL_HANDLE;
      }
      if (g.in.upscaler && format == 2 && one && load.guest_base_size >= uint64_t(w) * h) {
        if (VkImageView v = kept_copy(1, expect_up8)) {
          m.hd_own = true;
          return v;
        }
      }
      if (g.in.upscaler_image && (format == 6 || format == 20) && one) {
        const size_t bytes = format == 6 ? size_t(w) * h * 4 : size_t((w + 3) / 4) * ((h + 3) / 4) * 16;
        if (load.guest_base_size >= bytes) {
          if (VkImageView v = kept_copy(2, expect_upimg)) {
            m.hd_own = true;
            return v;
          }
        }
      }
      return VK_NULL_HANDLE;
    };
    auto none = [&] {
      if (!m.hd_patched) return;
      m.hd_patched = VK_NULL_HANDLE;
      m.hd_view = hd_view();
    };
    const auto ckey = std::make_tuple(uint32_t(g.fill), w, h, content_index, load.guest_base_size);
    auto patch_hd = [&](bool keyed) {
      if (!g.in.patcher || !g.in.upscaler_rgba) return none();
      if (keyed) {
        auto it = mcache.find(ckey);
        if (it != mcache.end()) {
          it->second.used = ++mclock;
          m.hd_patched = it->second.view;
          m.hd_view = it->second.view;
          m.hd_own = true;
          ++reused;
          return;
        }
      }
      if (!now) return none();
      ++expect_uprgba;
      if (g.up_answer != 1) return none();
      ++expect_patch_calls;
      if (g.hd_answer != 1) return none();
      const VkImageView v = make();
      if (!v) return none();
      m.hd_patched = v;
      m.hd_view = v;
      m.hd_own = true;
      expect_hd_made = v;
      expect_hd_scale = g.up_scale;
      if (keyed) {
        if (mcache.size() >= 32 && !mcache.count(ckey)) {
          auto oldest = mcache.begin();
          for (auto it = mcache.begin(); it != mcache.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
          mcache.erase(oldest);
        }
        mcache[ckey] = Cached{v, ++mclock};
      }
    };
    if (load.base && m.retry && load.again && !m.in_set && !m.hd_patched) {
      m.hd_view = hd_view();  // GetView's retry: the larger picture only
    } else if (load.base) {
      if (!g.in.patcher || format != 6 || key.mip_max_level != 0 || key.depth_or_array_size != 1 ||
          load.guest_base_size < uint64_t(w) * h * 4) {
        m.in_set = false;
        none();
      } else {
        ++expect_patch_calls;
        ++offered;
        if (g.answer == 0) {
          m.in_set = false;
          none();
        } else {
          m.in_set = true;
          if (g.answer != 1) {
            if (g.in.upscaler_rgba) patch_hd(false);
            else none();
          } else {
            patch_hd(true);
            expect_written = !unlike;
          }
        }
      }
      if (!m.hd_patched) m.hd_view = hd_view();
    }
    if (load.base) m.retry = false;
    const VkImageView expect_view =
        !load.base ? view_before : (m.hd_view && m.hd_own && g.in.upscaled_on ? m.hd_view : VK_NULL_HANDLE);

    // ---- The hook. ----
    hook->load(load);

    check(g.patch_calls.size() == expect_patch_calls, "the patcher called as NativeXRenderer calls it");
    if (!g.patch_calls.empty()) {
      const State::Call& c = g.patch_calls[0];
      check(c.w == w && c.h == h, "the patcher's size");
      check(c.guest == guest.data(), "the patcher gets the guest base bytes");
      check(c.again == load.again, "again as the load says (D160)");
      check(c.scale == 1 && c.hd == nullptr, "scale 1 and no HD base at the first call");
    }
    if (g.patch_calls.size() > 1) {
      const State::Call& c = g.patch_calls[1];
      check(c.scale == g.up_scale && c.hd == g.last_rgba_base && c.again == load.again,
            "PatchHd: the patcher at the upscaler's scale, over its picture");
    }
    check(g.up8_calls == expect_up8 && g.uprgba_calls == expect_uprgba && g.upimg_calls == expect_upimg,
          "the upscalers asked as NativeXRenderer asks them (each data once)");
    if (expect_written) {
      bool same = true;
      for (size_t i = 0; i < levels[0].data.size(); ++i)
        same &= levels[0].data[i] == uint8_t(g.fill + i * 7 + (i % 4 == 3 ? i / 5 : 0));
      check(same, "the pictures written over level 0");
      ++written;
    } else {
      check(levels[0].data == before, "the texels kept");
    }
    check(load.view == expect_view, "the view drawn (View: the upscaler's while SetUpscaledTextures is on)");
    if (load.base && load.view) ++given;
    if (load.again) ++again_told;
    if (expect_hd_made) {
      ++hd_made;
      check(host.made.count(expect_hd_made) == 1, "PatchHd's picture made");
      if (host.made.count(expect_hd_made)) {
        const Made& made = host.made[expect_hd_made];
        const uint32_t hw = w * expect_hd_scale, hh = h * expect_hd_scale;
        uint32_t levels_wanted = 1, lw = hw, lh = hh;
        while (lw > 1 || lh > 1) lw = lw > 1 ? lw / 2 : 1, lh = lh > 1 ? lh / 2 : 1, ++levels_wanted;
        check(made.format == VK_FORMAT_R8G8B8A8_UNORM && made.width == hw && made.height == hh &&
                  made.levels.size() == levels_wanted && made.levels[0].size() == size_t(hw) * hh * 4,
              "PatchHd's picture: RGBA8 at the scale, with every level");
        // Level 1's first texel by alpha weight, from level 0's four.
        if (made.levels.size() > 1) {
          const std::vector<uint8_t>& s = made.levels[0];
          const uint32_t x1 = hw > 1 ? 1 : 0;
          const uint32_t y1 = hh > 1 ? 1 : 0;
          const uint8_t* p[4] = {&s[0], &s[size_t(x1) * 4], &s[size_t(y1) * hw * 4], &s[(size_t(y1) * hw + x1) * 4]};
          uint32_t a = 0, sum[3] = {0, 0, 0}, plain[3] = {0, 0, 0};
          for (const uint8_t* q : p) {
            a += q[3];
            for (int c = 0; c < 3; ++c) sum[c] += uint32_t(q[c]) * q[3], plain[c] += q[c];
          }
          bool ok = made.levels[1][3] == uint8_t((a + 2) / 4);
          for (int c = 0; c < 3; ++c)
            ok &= made.levels[1][c] == uint8_t(a ? (sum[c] + a / 2) / a : (plain[c] + 2) / 4);
          check(ok, "PatchHd's level 1 by alpha weight");
        }
      }
    }
    for (const auto& [v, made] : host.made) {
      if (uintptr_t(v) / 16 < made_before || v == expect_hd_made) continue;
      // A copy kept for its data: the upscaler's R8 or the image upscaler's RGBA8, at its scale.
      if (made.format == VK_FORMAT_R8_UNORM) {
        ++up_made;
        check(format == 2 && made.width == w * g.up_scale && made.height == h * g.up_scale && made.levels.size() == 1,
              "Upscaled: R8 at the scale, one level");
        if (made.levels.size() == 1) check(made.levels[0][0] == content_byte(guest.data(), 0), "Upscaled's data");
      } else {
        ++img_made;
        check((format == 6 || format == 20) && made.width == w * g.up_scale && made.height == h * g.up_scale &&
                  made.levels.size() == 1,
              "UpscaledImage: RGBA8 at the scale, one level");
        if (made.levels.size() == 1 && made.levels[0].size() >= 4) {
          // k_8_8_8_8's bytes 0 and 2 swapped, a DXT's as given.
          const uint8_t b0 = content_byte(guest.data(), format == 6 ? 2 + 2 : 2 + 0);
          check(made.levels[0][0] == b0, "UpscaledImage's bytes (swapped for k_8_8_8_8)");
        }
      }
    }
    check(hook->patched() == size_t(std::count_if(model.begin(), model.end(),
                                                 [](const auto& kv) { return kv.second.in_set; })),
          "the set of patched textures");
    check(hook->is_patched(key) == m.in_set, "this texture in the set or not");
    check(hook->hd_view(key) == m.hd_view && hook->hd_own(key) == (m.hd_view && m.hd_own), "the larger picture kept");
    check(hook->deferred(key) == m.hd_deferred, "the larger picture put off or not (win-0486)");
    check(hook->cached() == mcache.size(), "the cache's size (row 42)");
    {
      bool kept_all = true;
      for (const auto& [k, c] : mcache) kept_all &= hook->is_cached(c.view) && host.made.count(c.view) == 1;
      for (const auto& [p, t] : model) kept_all &= !t.hd_patched || host.made.count(t.hd_patched) == 1;
      check(kept_all, "every picture the cache or a texture holds is still there");
    }

    // The layer: a view replaced is released at the next submit (HostTextures::submitted).
    if (load.view != view_before) {
      if (view_before) to_release.push_back({page, view_before});
      if (load.view) host.replacement[page] = load.view;
      else host.replacement.erase(page);
    }
    if (pick(4) == 0) {
      ++host.point_;
      for (const auto& [p, v] : to_release) hook->released(keys[p], v, host.point_);
      to_release.clear();
    }

    // D160 and SetUpscaledTextures, now and then, then a draw's request.
    if (pick(60) == 0) ++g.in.repatch_count;
    if (pick(3) == 0) {
      host.reloads.clear();
      std::vector<uint32_t> want;
      if (g.in.repatch_count != served) {
        served = g.in.repatch_count;
        for (const auto& [p, t] : model)
          if (t.in_set) want.push_back(p);
      }
      if (seen_on && g.in.upscaled_on != last_on) {
        for (const auto& [p, t] : model)
          if (t.hd_view && t.hd_own) want.push_back(p);
      }
      seen_on = true;
      last_on = g.in.upscaled_on;
      if (g.in.upscaled_on) {
        // GetView's retry (win-0486): every texture put off, now drawn.
        for (auto& [p, t] : model) {
          if (!t.hd_deferred) continue;
          t.hd_deferred = false;
          if (!t.hd_patched && !t.in_set) {
            t.retry = true;
            want.push_back(p);
          }
        }
      }
      hook->request();
      std::sort(want.begin(), want.end());
      std::sort(host.reloads.begin(), host.reloads.end());
      check(host.reloads == want, "the textures asked to load again (D160, and the upscaled views' setting)");
    }
  }
  // The end: the layer tells what it released, then the hook goes; every image is freed.
  ++host.point_;
  for (const auto& [p, v] : to_release) hook->released(keys[p], v, host.point_);
  host.replacement.clear();
  const auto s = hook->stats();
  delete hook;
  check(host.made.empty(), "every image freed in the end");
  std::printf("%s", shown ? "upscale_when_shown on; " : "");
  std::printf("not shown %llu, HD not shown %llu, retries %llu, view only %llu; ", (unsigned long long)s.not_shown,
              (unsigned long long)s.hd_not_shown, (unsigned long long)s.retries, (unsigned long long)s.view_only);
  std::printf("cache: reused %llu (model %llu) kept %llu evicted %llu; ", (unsigned long long)s.hd_reused,
              (unsigned long long)reused, (unsigned long long)s.hd_kept, (unsigned long long)s.hd_evicted);
  std::printf("seed %u: %u rounds, %d checks, %d failures; offered %llu (model %llu) taken %llu written %llu (model "
              "%llu) other size %llu declined %llu no patcher %llu kind %llu small %llu; again loads %llu (model %llu); "
              "HD patched %llu (model %llu) failed %llu; upscaled %llu (model %llu) images %llu (model %llu) declined "
              "%llu; views given %llu (model %llu); make failed %llu; freed %llu; repatch asks %llu reloads %llu, view "
              "reloads %llu\n",
              seed, rounds, checks, failures, (unsigned long long)s.offered, (unsigned long long)offered,
              (unsigned long long)s.taken, (unsigned long long)s.written, (unsigned long long)written,
              (unsigned long long)s.other_size, (unsigned long long)s.declined, (unsigned long long)s.no_patcher,
              (unsigned long long)s.not_taken_kind, (unsigned long long)s.too_small, (unsigned long long)s.again_loads,
              (unsigned long long)again_told, (unsigned long long)s.hd_patched, (unsigned long long)hd_made,
              (unsigned long long)s.hd_patch_failed, (unsigned long long)s.upscaled, (unsigned long long)up_made,
              (unsigned long long)s.upscaled_images, (unsigned long long)img_made, (unsigned long long)s.upscale_declined,
              (unsigned long long)s.views_given, (unsigned long long)given, (unsigned long long)s.make_failed,
              (unsigned long long)s.freed, (unsigned long long)s.repatch_asks, (unsigned long long)s.repatch_reloads,
              (unsigned long long)s.view_reloads);
  return failures ? 1 : 0;
}
