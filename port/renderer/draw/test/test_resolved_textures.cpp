// The test of the resolve registry (task T-0041, src/resolved_textures.cpp).
//
// Ours runs without a device next to NativeXRenderer's own ResolvedTextures (reference_resolved_textures.h, built by
// run.py from local/ with stand ins for DiligentCore and the SDK's memory). Both get the same random calls: textures
// made and found by key, the newest of an address (of any kind, cubes only, others only), resolves into them with
// the guest bytes of random fetch words, uses, the memory's reports (CPU writes and exact changes) over their bytes or
// anywhere, changes of the guest's data that are not reported, allocations and releases, frames with the freeing of
// every 600th under random limits, the vertex source of random ranges, packed copies, shadow scales, and the watch
// set again. (A vertex source that NativeXRenderer does not find behind four others is found here, by a count of all.)
// The light of the particles is found among a map's old textures (test_light_after_a_map). After every call: what it returned (each field of the texture), the generation, the
// count, the bytes and the frame; every 64 calls every texture of the keys.
// Also: the host format of every guest format against HostTextureFormat through DiligentCore's TexFormatToVkFormat,
// ResolvableFormat, and ResolveGuestBytes on random fetch words.
// Then, unless --no-gpu, the images on the GPU: made for random keys at a render scale of two axes, with their views
// and packed copies, freed by the frames and the queue, and every byte of the allocator given back.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "other_card.h"
#include "../../backend/backend.h"
#include "../src/resolved_textures.h"
#include "reference_resolved_textures.h"

using namespace bf::render;
using namespace bf::render::draw;

namespace {

uint64_t g_checks = 0;
int g_failures = 0;

bool expect(bool ok, const char* what, uint64_t n = 0) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s (%llu)\n", what, (unsigned long long)n);
  }
  return ok;
}

constexpr uint64_t kMemory = uint64_t(48) << 20;
constexpr uint32_t kGranule = 64 << 10;
std::vector<uint8_t> g_memory;
std::vector<uint8_t> g_allocated;  // by granule

bool allocated(uint32_t first, uint32_t last) {
  if (last < first || uint64_t(last) >= kMemory) return false;
  for (uint32_t g = first / kGranule; g <= last / kGranule; ++g) {
    if (!g_allocated[g]) return false;
  }
  return true;
}

void compare(const ref_resolved::State& r, const ResolvedTexture* t, const char* what, uint64_t n) {
  if (!expect(r.found == (t != nullptr), what, n) || !t) return;
  bool same = r.width == t->width && r.height == t->height && r.slices == t->slices &&
              r.guest_width == t->guest_width && r.guest_height == t->guest_height &&
              r.guest_format == t->guest_format && r.address == t->address && r.guest_bytes == t->guest_bytes &&
              r.scale_x == t->scale.x && r.scale_y == t->scale.y && r.cube == t->cube && r.shadow == t->shadow &&
              r.invalidated == t->invalidated && r.watched == t->watched && r.last_resolve == t->last_resolve &&
              r.last_used == t->last_used && r.last_resolve_frame == t->last_resolve_frame &&
              r.recheck_frame == t->recheck_frame;
  if (!same && g_failures < 40) {
    std::printf("  ref %08X f%u %ux%u s%u bytes %u inv %d w %d lr %llu lu %llu lrf %llu rc %llu\n", r.address,
                r.guest_format, r.width, r.height, r.slices, r.guest_bytes, r.invalidated, r.watched,
                (unsigned long long)r.last_resolve, (unsigned long long)r.last_used,
                (unsigned long long)r.last_resolve_frame, (unsigned long long)r.recheck_frame);
    std::printf("  our %08X f%u %ux%u s%u bytes %u inv %d w %d lr %llu lu %llu lrf %llu rc %llu\n", t->address,
                t->guest_format, t->width, t->height, t->slices, t->guest_bytes, t->invalidated, t->watched,
                (unsigned long long)t->last_resolve, (unsigned long long)t->last_used,
                (unsigned long long)t->last_resolve_frame, (unsigned long long)t->recheck_frame);
  }
  expect(same, what, n);
}

// Whether a draw that reads these bytes as vertices reads what was resolved into `t`.
bool serves_vertices(const ResolvedTexture* t, uint32_t begin, uint32_t size, uint64_t frame) {
  return t && size && !t->invalidated && t->last_resolve_frame && t->guest_bytes && frame - t->last_resolve_frame <= 1 &&
         t->address < uint64_t(begin) + size && uint64_t(t->address) + t->guest_bytes > begin;
}

// The light of the particles after a change of the map, in memory where the map before had small textures. They are not
// used any more and still there. The draw's vertices must be the light, whatever lies in front of it.
void test_light_after_a_map() {
  constexpr uint32_t kLight = 0x0D720000, kBytes = 256 * 32 * 16;
  for (uint32_t before = 0; before < 24; ++before) {
    ResolvedTextures ours;
    ours.create(nullptr, nullptr, RenderScale{1, 1});
    ours.end_frame(3600, 0);
    for (uint32_t i = 0; i < before; ++i) {  // the map before
      ResolvedTexture* const t = ours.get_or_create(kLight + (i + 1) * 0x1000, 6, 32, 32, 1, false, false);
      if (expect(t, "a texture of the map before", before)) ours.touch(t, 4096);
    }
    for (int i = 0; i < 3; ++i) ours.end_frame(3600, 0);
    ResolvedTexture* const light = ours.get_or_create(kLight, 38, 256, 32, 1, false, false);
    if (!expect(light, "the light", before)) return;
    ours.touch(light, kBytes);
    expect(ours.vertex_source(kLight, kBytes) == light, "the sprites read the light of this map", before);
    expect(ours.vertex_source(kLight + kBytes - 64, 64) == light, "and at its end", before);
    expect(!ours.vertex_source(kLight + kBytes, 4096), "nothing behind it", before);
    expect(!ours.vertex_source(kLight - 4096, 4096), "nothing in front of it", before);
    ours.end_frame(3600, 0);
    expect(ours.vertex_source(kLight, kBytes) == light, "a frame later still", before);
    ours.end_frame(3600, 0);
    expect(!ours.vertex_source(kLight, kBytes), "and two frames later no more", before);
  }
}

struct Counts {
  uint64_t made = 0, touches = 0, newest_found = 0, newest_invalid = 0, events = 0, invalidated = 0, kept = 0;
  uint64_t freeings = 0, freed = 0, vertex_found = 0, vertex_behind = 0, packed = 0;
};

void test_registry(uint32_t seed, uint32_t rounds) {
  std::mt19937 rng(seed * 2654435761u + 17);
  auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
  g_memory.assign(kMemory, 0);
  for (auto& b : g_memory) b = uint8_t(rng());
  g_allocated.assign(kMemory / kGranule, 1);

  static const float kScales[][2] = {{1, 1}, {1.5f, 1.5f}, {2, 1.25f}, {0.75f, 1}, {1.3333f, 1.3333f}};
  const float* scale = kScales[seed % 5];
  ref_resolved::reset(scale[0], scale[1]);
  ResolvedTextures ours;
  ours.create(nullptr, nullptr, RenderScale{scale[0], scale[1]});
  const bool watching = seed % 4 != 3;  // one seed in four never watches
  const bool watched = watching;
  auto start_watch = [&]() {
    ref_resolved::watch(g_memory.data(), kMemory, allocated);
    ours.watch(g_memory.data(), kMemory, allocated);
  };
  if (watching) start_watch();

  std::vector<uint32_t> addresses;
  for (int i = 0; i < 20; ++i) addresses.push_back(pick(24 << 8) << 12);
  static const uint32_t kFormats[] = {6, 6, 6, 2, 10, 7, 17, 22, 23, 24, 25, 26, 30, 31, 32, 36, 37, 38, 50, 54,
                                      3, 4, 15, 16, 27, 28, 29, 18, 49, 0, 19, 20};
  static const uint32_t kSizes[] = {1, 16, 64, 100, 128, 256, 320, 512, 720, 1024};
  std::vector<ref_resolved::Key> keys;
  for (int i = 0; i < 48; ++i) {
    ref_resolved::Key k;
    k.address = addresses[pick(uint32_t(addresses.size()))];
    k.format = kFormats[pick(sizeof(kFormats) / 4)];
    k.width = kSizes[pick(10)];
    k.height = kSizes[pick(10)];
    k.cube = pick(8) == 0;
    if (k.cube) k.height = k.width = std::min(k.width, 512u);
    k.slices = k.cube ? 1 + pick(6) : 1 + pick(3);  // a cube has 6 whatever is given
    k.shadow = pick(6) == 0;
    keys.push_back(k);
  }
  auto ours_find = [&](const ref_resolved::Key& k) {
    return ours.find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
  };

  Counts c;
  for (uint32_t n = 0; n < rounds; ++n) {
    const uint32_t op = pick(100);
    const ref_resolved::Key& k = keys[pick(uint32_t(keys.size()))];
    if (op < 15) {
      const ref_resolved::State r = ref_resolved::get_or_create(k);
      ResolvedTexture* t = ours.get_or_create(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
      compare(r, t, "get_or_create", n);
      c.made += t != nullptr;
    } else if (op < 23) {
      compare(ref_resolved::find(k), ours_find(k), "find", n);
    } else if (op < 35) {
      const uint32_t address = pick(8) ? addresses[pick(uint32_t(addresses.size()))] : pick(1u << 26) & ~0xFFFu;
      const int cube = int(pick(3));
      const ref_resolved::State r = ref_resolved::find_newest(address, cube);
      ResolvedTexture* t = cube == 2 ? ours.find_newest(address) : ours.find_newest(address, cube == 1);
      compare(r, t, "find_newest", n);
      c.newest_found += t != nullptr;
    } else if (op < 50) {
      ResolvedTexture* t = ours_find(k);
      uint32_t bytes;
      const uint32_t how = pick(10);
      if (how < 5) {
        const uint32_t pitch = pick(4) ? (k.width + 31) / 32 : pick(512);
        const uint32_t fetch0 = (pick(2) << 31) | (pitch << 22) | (rng() & 0x3FFFFF);
        const uint32_t fetch5 = rng();
        bytes = resolve_guest_bytes(fetch0, fetch5, k.format, k.width, k.height, k.slices, k.cube);
        if (resolve_host_format(k.format) != VK_FORMAT_UNDEFINED) {
          expect(bytes == ref_resolved::guest_bytes(fetch0, fetch5, k.format, k.width, k.height, k.slices, k.cube),
                 "resolve_guest_bytes", n);
        }
        if (bytes > (12u << 20)) bytes = 12u << 20;  // inside the test's memory
      } else if (how < 7) {
        bytes = t ? t->guest_bytes : 4096;
      } else if (how < 9) {
        bytes = pick(1 << 20);
      } else {
        bytes = 0;
      }
      const bool found = ref_resolved::touch(k, bytes);
      if (expect(found == (t != nullptr), "touch finds", n) && t) {
        ours.touch(t, bytes);
        compare(ref_resolved::find(k), t, "touch", n);
        ++c.touches;
      }
    } else if (op < 55) {
      ResolvedTexture* t = ours_find(k);
      if (expect(ref_resolved::mark_used(k) == (t != nullptr), "mark_used finds", n) && t) ours.mark_used(t);
    } else if (op < 67) {
      uint32_t start, length;
      if (pick(10) < 6) {
        // Both look it up: a look up applies the reports before it.
        compare(ref_resolved::find(k), ours_find(k), "find before a report", n);
        const ResolvedTexture* t = ours_find(k);
        const uint32_t span = t && t->guest_bytes ? t->guest_bytes : 0x10000;
        start = k.address + pick(span + 0x2000) - 0x1000;
        length = 1 + pick(pick(2) ? 64 : 0x8000);
      } else {
        start = pick(uint32_t(kMemory));
        length = 1 + pick(0x20000);
      }
      if (pick(16) == 0) length = 0;
      const bool exact = pick(2) != 0;
      if (watched) {
        ref_resolved::event(start, length, exact);
        ours.note_range(start, length, !exact);
        ++c.events;
      }
    } else if (op < 73) {
      // The guest's data changes, unreported.
      const uint32_t start = pick(3) ? k.address + pick(0x40000) : pick(uint32_t(kMemory) - 0x1000);
      const uint32_t length = 1 + pick(256);
      for (uint32_t i = 0; i < length && start + i < kMemory; ++i) g_memory[start + i] = uint8_t(rng());
    } else if (op < 77) {
      const uint32_t g = pick(3) ? k.address / kGranule + pick(4) : pick(uint32_t(g_allocated.size()));
      if (g < g_allocated.size()) g_allocated[g] ^= 1;
    } else if (op < 87) {
      static const uint64_t kUnused[] = {0, 1, 2, 30, 600, 1200};
      static const uint64_t kKeep[] = {0, 1 << 20, 16 << 20, 64 << 20, ~0ull};
      const uint64_t unused = kUnused[pick(6)], keep = kKeep[pick(5)];
      const uint32_t frames = pick(12) == 0 ? 1 + pick(700) : 1;
      for (uint32_t f = 0; f < frames; ++f) {
        uint32_t count;
        uint64_t bytes;
        ref_resolved::end_frame(unused, keep, count, bytes);
        const ResolvedFreed freed = ours.end_frame(unused, keep);
        if (!expect(freed.count == count && freed.bytes == bytes, "end_frame frees", n)) break;
        if (ours.frame() % 600 == 0) ++c.freeings;
        c.freed += count;
      }
    } else if (op < 93) {
      uint32_t begin = pick(3) ? k.address + pick(0x200000) - 0x1000 : pick(uint32_t(kMemory));
      const uint32_t size = pick(8) ? pick(0x10000) : pick(1u << 24);
      // Every texture is looked up in both, which applies the reports before it. One of them that is right is there or not.
      bool any = false;
      for (const ref_resolved::Key& key : keys) {
        compare(ref_resolved::find(key), ours_find(key), "find before a vertex source", n);
        any |= serves_vertices(ours_find(key), begin, size, ours.frame());
      }
      const ref_resolved::State r = ref_resolved::vertex_source(begin, size);
      ResolvedTexture* t = ours.vertex_source(begin, size);
      if (r.found) {
        compare(r, t, "vertex_source", n);
      } else if (t) {  // behind more than four others: NativeXRenderer gave up
        ++c.vertex_behind;
        expect(serves_vertices(t, begin, size, ours.frame()), "vertex_source gives a right one", n);
      }
      expect(any == (t != nullptr), "vertex_source finds one whenever there is one", n);
      c.vertex_found += t != nullptr;
    } else if (op < 96) {
      const uint32_t slice = pick(8);
      ResolvedTexture* t = ours_find(k);
      const bool r = ref_resolved::packed_view(k, slice);
      if (t) {
        t->read_packed = true;
        ours.packed_slice_view(*t, slice);
      }
      expect(r == (t && !t->cube && slice < t->slices), "packed view", n);
      c.packed += r;
    } else if (op < 98) {
      const uint32_t slice = pick(8);
      ResolvedTexture* t = ours_find(k);
      expect(ref_resolved::slice_view(k, slice) == (t && slice < t->slices), "slice view", n);
    } else if (op < 99) {
      const float* s = kScales[pick(5)];
      ref_resolved::set_shadow_scale(s[1], s[0]);
      ours.set_shadow_scale(RenderScale{s[1], s[0]});
    } else {
      // The watch is never stopped in play: NativeXRenderer stops it only at its end, and its recheck would read
      // through the null memory then. The memory is set again, which changes nothing.
      if (watched) start_watch();
    }
    if (!expect(ref_resolved::generation() == ours.generation(), "generation", n) && g_failures <= 6) {
      std::printf("  op %u: NativeXRenderer %llu, ours %llu\n", op, (unsigned long long)ref_resolved::generation(),
                  (unsigned long long)ours.generation());
    }
    expect(ref_resolved::count() == ours.count(), "count", n);
    expect(ref_resolved::bytes() == ours.bytes(), "bytes", n);
    expect(ref_resolved::frame() == ours.frame(), "frame", n);
    if (n % 64 == 63) {
      for (const ref_resolved::Key& key : keys) compare(ref_resolved::find(key), ours_find(key), "every key", n);
    }
  }
  c.invalidated = ours.stats().invalidated;
  c.kept = ours.stats().kept;
  std::printf("seed %u: scale %gx%g%s, %llu made, %llu touches, %llu newest found, %llu reports, %llu invalidated, "
              "%llu kept, %llu freeings, %llu freed, %llu vertex sources (%llu behind more than four others), %llu packed\n",
              seed, scale[0], scale[1], watching ? "" : ", never watched", (unsigned long long)c.made,
              (unsigned long long)c.touches, (unsigned long long)c.newest_found, (unsigned long long)c.events,
              (unsigned long long)c.invalidated, (unsigned long long)c.kept, (unsigned long long)c.freeings,
              (unsigned long long)c.freed, (unsigned long long)c.vertex_found, (unsigned long long)c.vertex_behind,
              (unsigned long long)c.packed);
  ref_resolved::watch(nullptr, 0, nullptr);
}

void test_formats(uint32_t seed) {
  std::mt19937 rng(seed + 99);
  for (uint32_t f = 0; f < 64; ++f) {
    expect(uint32_t(resolve_host_format(f)) == ref_resolved::host_vk_format(f), "host format", f);
    expect(resolvable_format(f) == ref_resolved::resolvable(f), "resolvable", f);
    const VkFormat v = resolve_host_format(f);
    expect((v == VK_FORMAT_UNDEFINED) == (resolve_texel_bytes(v) == 0), "texel bytes", f);
  }
  uint64_t differ = 0;
  for (int i = 0; i < 100000; ++i) {
    const uint32_t fetch0 = rng(), fetch5 = rng(), format = rng() % 64;
    const uint32_t width = 1 + rng() % (rng() % 4 ? 2048 : 8192), height = 1 + rng() % (rng() % 4 ? 2048 : 8192);
    const uint32_t slices = 1 + rng() % (rng() % 4 ? 3 : 64);
    const bool cube = rng() % 6 == 0;
    const uint32_t ours = resolve_guest_bytes(fetch0, fetch5, format, width, height, slices, cube);
    const uint32_t ref = ref_resolved::guest_bytes(fetch0, fetch5, format, width, height, slices, cube);
    // Only a destination with a host format is ever touched. The others are counted by format, for the report.
    if (resolve_host_format(format) == VK_FORMAT_UNDEFINED) {
      if (ours != ref) differ |= uint64_t(1) << format;
      continue;
    }
    if (!expect(ours == ref, "resolve_guest_bytes", uint64_t(i)) && g_failures <= 8) {
      std::printf("  fetch0 %08X fetch5 %08X format %u %ux%u slices %u cube %d: ours %u, NativeXRenderer %u\n", fetch0,
                  fetch5, format, width, height, slices, cube, ours, ref);
    }
  }
  if (differ) {
    std::printf("formats without a host format whose guest bytes differ from the SDK's layout:");
    for (uint32_t f = 0; f < 64; ++f) {
      if (differ >> f & 1) std::printf(" %u", f);
    }
    std::printf("\n");
  }
}

void test_gpu(uint32_t seed, int32_t index) {
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf resolved textures test";
  ic.surfaces = false;
  std::string error;
  if (!expect(instance.create(ic, &error), "instance")) return;
  backend::Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!expect(device.create(instance, dc, &error), "device")) return;
  std::printf("device: %s\n", device.properties.deviceName);
  backend::Allocator allocator;
  expect(allocator.create(device), "allocator");
  std::mt19937 rng(seed);
  uint64_t made = 0, views = 0;
  {
    ResolvedTextures textures;
    textures.create(&device, &allocator, RenderScale{1.5f, 1.25f});
    textures.set_shadow_scale(RenderScale{2.0f, 2.0f});
    for (int i = 0; i < 300; ++i) {
      const uint32_t format = rng() % 64, width = 1 + rng() % 1280, height = 1 + rng() % 720;
      const bool cube = rng() % 6 == 0, shadow = rng() % 5 == 0;
      const uint32_t slices = cube ? 6 : 1 + rng() % 3;
      const uint32_t w = cube ? std::min(width, height) : width;
      ResolvedTexture* t = textures.get_or_create(uint32_t(i) << 16, format, w, cube ? w : height, slices, cube, shadow);
      const VkFormat v = resolve_host_format(format);
      if (!expect((t != nullptr) == (v != VK_FORMAT_UNDEFINED), "an image for every host format", uint64_t(i)) || !t) {
        continue;
      }
      ++made;
      const RenderScale s = shadow ? RenderScale{2.0f, 2.0f} : RenderScale{1.5f, 1.25f};
      const float sx = cube ? std::min(s.x, s.y) : s.x, sy = cube ? std::min(s.x, s.y) : s.y;
      expect(t->image.handle && t->image.format == v && t->image.layers == slices && t->image.mips == 1 &&
                 t->image.extent.width == RenderScale{sx, sy}.host_width(w) &&
                 t->image.extent.height == RenderScale{sx, sy}.host_height(cube ? w : height) &&
                 t->width == t->image.extent.width && t->height == t->image.extent.height,
             "the image", uint64_t(i));
      expect(t->array_view && (t->slice0 != VK_NULL_HANDLE) == !cube, "the views", uint64_t(i));
      if (cube) expect(t->width == t->height, "a square cube", uint64_t(i));
      for (uint32_t sl = 0; sl < slices; ++sl) {
        expect(textures.slice_view(*t, sl) != VK_NULL_HANDLE, "a slice view", uint64_t(i));
        ++views;
      }
      expect(textures.slice_view(*t, slices) == VK_NULL_HANDLE, "no slice view past the slices", uint64_t(i));
      if (!cube && rng() % 2) {
        expect(textures.packed_slice_view(*t, rng() % slices) != VK_NULL_HANDLE && t->packed_array_view,
               "a packed view", uint64_t(i));
      }
      if (cube) expect(textures.packed_slice_view(*t, 0) == VK_NULL_HANDLE, "no packed view of a cube", uint64_t(i));
      textures.touch(t, 4096);
    }
    expect(textures.bytes() > 0 && allocator.stats().used_bytes >= textures.bytes(), "the bytes are allocated");
    // 600 frames with every texture unused and nothing kept: all freed at the 600th, destroyed once the queue
    // passed its point.
    backend::Queue& queue = device.graphics;
    uint32_t freed = 0;
    for (int f = 0; f < 600; ++f) freed += textures.end_frame(0, 0, &queue, queue.mark()).count;
    expect(freed == made && textures.bytes() == 0, "every texture freed", freed);
    queue.wait_idle();
    textures.end_frame(0, 0, &queue, queue.mark());
    expect(allocator.stats().used_bytes == 0, "every byte given back", allocator.stats().used_bytes);
    textures.destroy();
  }
  std::printf("gpu: %llu images made, %llu slice views\n", (unsigned long long)made, (unsigned long long)views);
  allocator.destroy();
  device.destroy();
  instance.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> seeds;
  uint32_t rounds = 100000;
  int32_t index = -1;
  bool gpu = true;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seeds.push_back(uint32_t(std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--no-gpu")) gpu = false;
  }
  if (seeds.empty()) seeds = {1};
  test_light_after_a_map();
  for (uint32_t seed : seeds) {
    test_formats(seed);
    test_registry(seed, rounds);
  }
  if (gpu) test_gpu(seeds[0], index);
  std::printf("test_resolved_textures: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
