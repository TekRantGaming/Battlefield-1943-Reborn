// The test of the texture views (task T-0041, src/texture_views.cpp).
//
// Ours runs on the GPU next to NativeXRenderer's own Textures look ups and ResolvedTextures (reference_texture_views.h
// and reference_resolved_textures.h, built by run.py from local/). The guest textures of both are our TextureBindings
// with our HostTextures (images made, not loaded): the reference's GuestTextures is a stand in that asks them, so that
// the test checks the order of the look ups and the resolved half, not the guest bindings (test_textures.cpp checks
// those). Both get the same random calls:
// - resolves into textures of random keys at a few addresses (made by get_or_create, then touched with their guest
//   bytes), with the packed words of D64 written when a fetch asked for them, as ExecuteResolve writes them;
// - CPU writes over pages (invalidating) and exact changes, through the registry's reports;
// - new fetch words in random slots (textures, other types, formats a resolve writes or not, depth formats read as
//   k_8_8_8_8, every dimension, random swizzles and signs) and resets of the bindings;
// - frames: the registry's end of frame with the freeing under random limits, and the new frame of the look ups;
// - draws: the bindings requested for a random mask, then for each used constant in random order View (a random
//   binding dimension and sign), HostSwizzle, IsResolved, Resolved and ReadsPacked.
// Compared: every answer (the view as which texture, packed copy, guest view or placeholder it is, and its kind),
// TakePackedRead, and every 64 rounds each texture's read_packed and last used frame, which the look ups set.
// NativeXRenderer keeps its look ups (D83); ours looks up every time. The comparison shows whether that changes an
// answer.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "other_card.h"
#include "../../backend/backend.h"
#include "../src/texture_views.h"
#include "reference_texture_views.h"

using namespace bf::render;
using namespace bf::render::draw;

namespace {

uint64_t g_checks = 0;
int g_failures = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
  return ok;
}

constexpr uint64_t kMemory = uint64_t(16) << 20;
std::vector<uint8_t> g_memory;
bool allocated(uint32_t first, uint32_t last) { return first <= last && uint64_t(last) < kMemory; }

// Which object a view is, the same way for ours and the reference's: 0 none, 1 a resolved texture's view, 2 its
// packed copy, 3 a guest view (`value` the guest handle), 4 a placeholder (`value` 0 to 3 as ref_views::placeholder).
struct What {
  int cat = 0;
  uint64_t value = 0;
  bool operator==(const What& o) const { return cat == o.cat && value == o.value; }
};

struct Guest {
  TextureBindings* bindings;
};

uint64_t guest_view(void* context, uint32_t fetch_constant, uint32_t dimension, bool is_signed, bool* other) {
  auto* g = static_cast<Guest*>(context);
  const ViewDimension d = dimension == 2 ? ViewDimension::k3D : dimension == 3 ? ViewDimension::kCube
                                                                                : ViewDimension::k2DArray;
  bool o = false;
  const VkImageView v = g->bindings->guest_view(fetch_constant, d, is_signed, 0, o);
  *other = o;
  return uint64_t(v);
}
uint32_t guest_swizzle(void* context, uint32_t fetch_constant) {
  return static_cast<Guest*>(context)->bindings->host_swizzle(fetch_constant);
}
uint8_t guest_signs(void* context, uint32_t fetch_constant) {
  return static_cast<Guest*>(context)->bindings->swizzled_signs(fetch_constant);
}

struct Counts {
  uint64_t views = 0, kinds[4] = {}, packed_views = 0, packed_placeholders = 0, resolves = 0, packed_writes = 0;
  uint64_t events = 0, frames = 0, freed = 0, resolved_true = 0, packed_true = 0, scaled_constants = 0;
};

void test_views(backend::Device& device, backend::Allocator& allocator, uint32_t seed, uint32_t rounds) {
  std::mt19937 rng(seed * 2654435761u + 5);
  auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
  g_memory.assign(kMemory, 0);
  for (auto& b : g_memory) b = uint8_t(rng());

  static const float kScales[][2] = {{1, 1}, {1.5f, 1.5f}, {2, 1.25f}};
  const float* scale = kScales[seed % 3];
  std::string error;
  HostTextures textures;
  if (!expect(textures.create(device, allocator, device.graphics, HostTexturesConfig(), &error),
              "HostTextures::create " + error)) {
    return;
  }
  TextureBindings bindings;
  bindings.init(&textures, device.features.texture_compression_bc);
  ResolvedTextures ours;
  ours.create(&device, &allocator, RenderScale{scale[0], scale[1]});
  ours.watch(g_memory.data(), kMemory, allocated);
  ref_resolved::reset(scale[0], scale[1]);
  ref_resolved::watch(g_memory.data(), kMemory, allocated);
  Guest guest{&bindings};
  ref_views::Guest rg;
  rg.context = &guest;
  rg.view = guest_view;
  rg.host_swizzle = guest_swizzle;
  rg.signs = guest_signs;
  ref_views::init(rg);
  TextureViews views;
  views.init(&bindings, &ours);

  std::vector<uint32_t> pages;
  for (int i = 0; i < 6; ++i) pages.push_back(1 + pick(uint32_t(kMemory >> 12) - 64));
  // Formats a resolve writes (and the depth ones read as k_8_8_8_8), and some it cannot (DXT1, DXN, CTX1).
  static const uint32_t kResolveFormats[] = {6, 6, 22, 22, 23, 23, 2, 3, 10, 7, 24, 25, 26, 31, 32, 36, 37, 38, 18};
  static const uint32_t kFetchFormats[] = {6, 6, 6, 6, 22, 23, 2, 3, 10, 7, 24, 25, 26, 31, 32, 36, 37, 38, 18, 49, 1};
  std::vector<ref_resolved::Key> keys;
  for (int i = 0; i < 32; ++i) {
    ref_resolved::Key k;
    k.address = pages[pick(uint32_t(pages.size()))] << 12;
    k.format = kResolveFormats[pick(sizeof(kResolveFormats) / 4)];
    k.width = 1 + pick(48);
    k.height = 1 + pick(48);
    k.cube = pick(6) == 0;
    if (k.cube) k.height = k.width;
    k.slices = k.cube ? 6 : 1 + pick(3);
    k.shadow = pick(6) == 0;
    keys.push_back(k);
  }
  auto ours_find = [&](const ref_resolved::Key& k) {
    return ours.find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
  };

  // A pool of fetch words, drawn from for the slots.
  auto make_fetch = [&](uint32_t (&w)[6]) {
    for (uint32_t& x : w) x = uint32_t(rng());
    const uint32_t type = pick(12) ? 2 : pick(3);
    uint32_t dimension = pick(8) < 5 ? 1 : pick(4);
    uint32_t format = kFetchFormats[pick(sizeof(kFetchFormats) / 4)];
    uint32_t page = pick(10) ? pages[pick(uint32_t(pages.size()))] : pick(uint32_t(kMemory >> 12));
    if (pick(3) == 0) {
      // The address of a key, often as it was resolved, or its depth read as k_8_8_8_8 (D64).
      const ref_resolved::Key& k = keys[pick(uint32_t(keys.size()))];
      page = k.address >> 12;
      if (pick(2)) dimension = k.cube ? 3 : 1;
      if (pick(2)) format = (k.format == 22 || k.format == 23) && pick(3) ? 6 : k.format;
    }
    w[0] = (w[0] & ~3u & ~(1u << 31) & ~(0x1FFu << 22)) | type | (pick(4) << 22);
    if (pick(2)) w[0] |= 1u << 31;
    w[1] = (w[1] & 0x3C0u) | format | (page << 12);  // endian kept, not stacked
    if (dimension == 2) {
      w[2] = pick(16) | (pick(16) << 11) | (pick(4) << 22);
    } else {
      w[2] = pick(16) | (pick(16) << 13) | (dimension == 1 ? pick(3) << 26 : 0);
    }
    w[4] = (w[4] & ~(0xFFu << 2)) | (pick(2) << 2) | (pick(3) << 6);
    w[5] = (w[5] & 0x1FFu) | (dimension << 9) | (pick(4) == 0 ? 1u << 11 : 0) |
           ((pick(3) ? 0 : pages[pick(uint32_t(pages.size()))]) << 12);
    if (pick(5) == 0) w[3] = (w[3] & ~(0xFFFu << 1)) | (0x688u << 1);  // RGBA, so that the host swizzle is plain
  };
  std::vector<std::vector<uint32_t>> pool;
  for (int i = 0; i < 48; ++i) {
    uint32_t w[6];
    make_fetch(w);
    pool.emplace_back(w, w + 6);
  }
  uint32_t fetch[32][6] = {};
  for (uint32_t c = 0; c < 32; ++c) std::memcpy(fetch[c], pool[pick(48)].data(), 24);

  // Which object a view of ours is.
  auto ours_what = [&](VkImageView v, ViewKind kind, uint32_t address) {
    What w;
    if (!v) return w;
    if (kind == ViewKind::kResolved || kind == ViewKind::kPlaceholder) {
      for (size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].address != address) continue;
        ResolvedTexture* t = ours_find(keys[i]);
        if (!t) continue;
        if (t->array_view == v) return What{1, uint64_t(i)};
        if (t->packed_made && t->packed_array_view == v) return What{2, uint64_t(i)};
      }
    }
    for (uint32_t d = 0; d < 3; ++d) {
      if (textures.placeholder(ViewDimension(d)) == v) return What{4, d};
    }
    if (textures.placeholder_packed() == v) return What{4, 3};
    return What{3, uint64_t(v)};
  };
  auto ref_what = [&](uint64_t v, uint32_t address) {
    What w;
    if (!v) return w;
    for (size_t i = 0; i < keys.size(); ++i) {
      if (keys[i].address != address) continue;
      if (ref_views::texture_view(keys[i]) == v) return What{1, uint64_t(i)};
      if (ref_views::packed_view(keys[i]) == v) return What{2, uint64_t(i)};
    }
    for (uint32_t d = 0; d < 4; ++d) {
      if (ref_views::placeholder(d) == v) return What{4, d};
    }
    return What{3, v};
  };

  Counts c;
  uint64_t frame = 1;
  for (uint32_t n = 0; n < rounds; ++n) {
    const std::string at = "seed " + std::to_string(seed) + " round " + std::to_string(n);
    const uint32_t op = pick(100);
    if (op < 14) {
      // A resolve into a texture: the packed words first when a fetch asked for them, then the touch.
      const ref_resolved::Key& k = keys[pick(uint32_t(keys.size()))];
      const ref_resolved::State r = ref_resolved::get_or_create(k);
      ResolvedTexture* t = ours.get_or_create(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
      if (!expect(r.found == (t != nullptr), at + ": get_or_create") || !t) continue;
      const bool depth = k.format == 22 || k.format == 23;
      if (depth && pick(4)) {
        const uint32_t slice = pick(k.slices);
        const bool ref_wrote = ref_views::write_packed(k, slice);
        bool our_wrote = false;
        if (t->read_packed && !t->cube && ours.packed_slice_view(*t, slice)) {
          t->packed_written = true;
          our_wrote = true;
        }
        expect(ref_wrote == our_wrote, at + ": the packed words written");
        c.packed_writes += our_wrote;
      }
      const uint32_t fetch0 = (pick(8) << 22) | (pick(2) << 31);
      const uint32_t bytes = resolve_guest_bytes(fetch0, 0, k.format, k.width, k.height, k.slices, k.cube);
      expect(bytes == ref_resolved::guest_bytes(fetch0, 0, k.format, k.width, k.height, k.slices, k.cube),
             at + ": guest bytes");
      ref_resolved::touch(k, bytes);
      ours.touch(t, bytes);
      ++c.resolves;
    } else if (op < 22) {
      // A report of guest memory: a CPU write over whole pages, or an exact change; sometimes the data changes.
      const uint32_t page = pick(3) ? pages[pick(uint32_t(pages.size()))] + pick(8) - 2 : pick(uint32_t(kMemory >> 12));
      const uint32_t start = page << 12, length = (1 + pick(4)) << 12;
      const bool exact = pick(3) == 0;
      if (pick(2) && uint64_t(start) + length <= kMemory) {
        for (uint32_t i = 0; i < 16; ++i) g_memory[start + pick(length)] = uint8_t(rng());
      }
      ref_resolved::event(start, length, exact);
      ours.note_range(start, length, !exact);
      ++c.events;
    } else if (op < 32) {
      // New words in a slot: from the pool, or new ones into the pool.
      const uint32_t slot = pick(32);
      if (pick(4) == 0) make_fetch(fetch[slot]);
      else std::memcpy(fetch[slot], pool[pick(48)].data(), 24);
    } else if (op < 34) {
      ref_views::guest_changed(bindings.reset());
    } else if (op < 38) {
      static const uint64_t kUnused[] = {0, 1, 3, 600};
      static const uint64_t kKeep[] = {0, 1 << 16, ~0ull};
      const uint64_t unused = kUnused[pick(4)], keep = kKeep[pick(3)];
      const uint32_t frames = pick(16) == 0 ? 1 + pick(650) : 1;
      for (uint32_t f = 0; f < frames; ++f) {
        uint32_t count;
        uint64_t bytes;
        ref_resolved::end_frame(unused, keep, count, bytes);
        const ResolvedFreed freed = ours.end_frame(unused, keep, nullptr, 0);
        expect(freed.count == count, at + ": end_frame frees");
        c.freed += count;
        ref_views::begin_frame();
        ++frame;
        ++c.frames;
      }
    } else {
      // A draw.
      uint32_t used = 0;
      const uint32_t count = 1 + pick(6);
      for (uint32_t i = 0; i < count; ++i) used |= 1u << pick(32);
      ref_views::guest_changed(bindings.request(used, fetch));
      std::vector<uint32_t> order;
      for (uint32_t m = used; m; m &= m - 1) order.push_back(uint32_t(__builtin_ctz(m)));
      for (uint32_t step = 0; step < order.size() * 3; ++step) {
        const uint32_t fc = order[pick(uint32_t(order.size()))];
        const uint32_t(&w)[6] = fetch[fc];
        const FetchLookup f = fetch_lookup(w);
        const std::string what = at + " constant " + std::to_string(fc);
        switch (pick(5)) {
          case 0:
          case 1: {
            const uint32_t op_dimension = pick(4);  // the translator's FetchOpDimension
            const ViewDimension d = op_dimension == 2 ? ViewDimension::k3D
                                    : op_dimension == 3 ? ViewDimension::kCube
                                                        : ViewDimension::k2DArray;
            const bool is_signed = pick(2);
            const ref_views::View r = ref_views::view(fc, w, op_dimension, is_signed);
            ViewKind kind = ViewKind::kPlaceholder;
            const VkImageView v = views.view(fc, w, d, is_signed, frame, &kind);
            const What a = ours_what(v, kind, f.address), b = ref_what(r.view, f.address);
            if (!expect(uint32_t(kind) == r.kind && a == b, what + ": view") && g_failures <= 40) {
              std::printf("  dim %u signed %d words %08X %08X %08X %08X %08X %08X: ours kind %u (%d %llu), "
                          "NativeXRenderer kind %u (%d %llu)\n",
                          op_dimension, is_signed, w[0], w[1], w[2], w[3], w[4], w[5], uint32_t(kind), a.cat,
                          (unsigned long long)a.value, r.kind, b.cat, (unsigned long long)b.value);
            }
            ++c.views;
            if (uint32_t(kind) < 4) ++c.kinds[uint32_t(kind)];
            c.packed_views += a.cat == 2;
            c.packed_placeholders += a.cat == 4 && a.value == 3;
            break;
          }
          case 2: {
            uint32_t rs = 0, os = 0;
            uint8_t rsg = 0, osg = 0;
            ref_views::host_swizzle(fc, w, rs, rsg);
            views.host_swizzle(fc, w, os, osg);
            expect(rs == os && rsg == osg, what + ": host swizzle");
            break;
          }
          case 3: {
            const bool r = ref_views::is_resolved(fc, w), o = views.is_resolved(w);
            expect(r == o, what + ": is_resolved");
            ref_resolved::Key rk{};
            const bool rf = ref_views::resolved(w, rk);
            const ResolvedTexture* t = views.resolved(w);
            bool same = rf == (t != nullptr);
            if (same && t) {
              same = rk.address == t->address && rk.format == t->guest_format && rk.width == t->guest_width &&
                     rk.height == t->guest_height && rk.slices == t->slices && rk.cube == t->cube &&
                     rk.shadow == t->shadow;
            }
            expect(same, what + ": resolved");
            c.resolved_true += o;
            break;
          }
          default: {
            const bool r = ref_views::reads_packed(fc, w), o = views.reads_packed(w);
            expect(r == o, what + ": reads_packed");
            c.packed_true += o;
            break;
          }
        }
      }
      if (pick(4) == 0) expect(ref_views::take_packed_read() == views.take_packed_read(), at + ": take_packed_read");
      // The system constants' part, as FillSystemConstants' two loops take it.
      const bool scaled = pick(2);
      TextureConstants tc;
      texture_constants(views, used, fetch, scaled, tc);
      uint32_t want_scaled = 0;
      bool same = tc.used == used;
      for (uint32_t index : order) {
        uint32_t rs = 0;
        uint8_t rsg = 0;
        ref_views::host_swizzle(index, fetch[index], rs, rsg);
        same = same && tc.swizzle[index] == rs && tc.signs[index] == rsg;
        if (scaled && ref_views::is_resolved(index, fetch[index])) want_scaled |= 1u << index;
      }
      expect(same && tc.resolution_scaled == want_scaled, at + ": texture_constants");
      c.scaled_constants += tc.resolution_scaled != 0;
    }
    if (n % 64 == 63) {
      for (size_t i = 0; i < keys.size(); ++i) {
        const ref_resolved::State r = ref_resolved::find(keys[i]);
        ResolvedTexture* t = ours_find(keys[i]);
        if (!expect(r.found == (t != nullptr), at + ": find of key " + std::to_string(i)) || !t) continue;
        expect(r.last_used == t->last_used, at + ": last used of key " + std::to_string(i));
        expect(ref_views::read_packed(keys[i]) == t->read_packed, at + ": read_packed of key " + std::to_string(i));
      }
    }
  }
  const TextureViews::Stats s = views.take_stats();
  expect(s.resolved == c.kinds[0] && s.guest == c.kinds[1] && s.placeholders == c.kinds[2] &&
             s.other_dimension == c.kinds[3],
         "seed " + std::to_string(seed) + ": stats");
  std::printf("seed %u: %llu views (resolved %llu, guest %llu, placeholders %llu, other dimension %llu; packed %llu, "
              "packed placeholders %llu), %llu resolves, %llu packed writes, %llu reports, %llu frames, %llu freed, "
              "is_resolved true %llu, reads_packed true %llu, draws with resolution scaled constants %llu\n",
              seed, (unsigned long long)c.views, (unsigned long long)c.kinds[0], (unsigned long long)c.kinds[1],
              (unsigned long long)c.kinds[2], (unsigned long long)c.kinds[3], (unsigned long long)c.packed_views,
              (unsigned long long)c.packed_placeholders, (unsigned long long)c.resolves,
              (unsigned long long)c.packed_writes, (unsigned long long)c.events, (unsigned long long)c.frames,
              (unsigned long long)c.freed, (unsigned long long)c.resolved_true, (unsigned long long)c.packed_true,
              (unsigned long long)c.scaled_constants);
  device.graphics.wait_idle();
  ref_resolved::watch(nullptr, 0, nullptr);
  ours.destroy();
  textures.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> seeds;
  uint32_t rounds = 5000;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seeds.push_back(uint32_t(std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  if (seeds.empty()) seeds = {1};
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf texture views test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  backend::Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  std::printf("device: %s\n", device.properties.deviceName);
  backend::Allocator allocator;
  expect(allocator.create(device), "allocator");
  for (uint32_t seed : seeds) test_views(device, allocator, seed, rounds);
  allocator.destroy();
  device.destroy();
  instance.destroy();
  std::printf("test_texture_views: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
