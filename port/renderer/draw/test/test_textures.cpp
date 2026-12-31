// The test of the host textures and the texture bindings (task T-0041): src/host_textures.cpp and
// src/texture_bindings.cpp on the GPU through the Vulkan backend core.
//
// 1. Loads: random textures (every format whose load is written, every dimension, tiled or not, packed mips or not,
//    every endian mode, sizes up to 256) in random guest memory. Each texture is made, loaded through
//    HostTextures::update, and every level and layer read back from the image with vkCmdCopyImageToBuffer. The bytes
//    must equal T-0042's load_texture of the same key, which T-0042 proved against NativeXRenderer's loads. Then
//    random bytes of guest memory change and are announced: the texture must be loaded again exactly when the change
//    overlaps the bytes its load reads, and read back equal to the load of the new memory.
// 2. Bindings: random fetch constants through TextureBindings::request against a model of the SDK's rules written in
//    this file (the change mask, the keys, signs and host swizzles of each binding), and the views GetView gives.
//
// Usage: test_textures [--seed N] [--rounds N] [--device N]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "other_card.h"
#include "../../backend/backend.h"
#include "../../resources/src/fetch.h"
#include "../../resources/src/load.h"
#include "../src/host_textures.h"
#include "../src/texture_bindings.h"
#include "../src/texture_formats.h"

using namespace bf::render;
using namespace bf::render::draw;
using bf::resources::Dimension;
using bf::resources::FetchWords;
using bf::resources::TextureKey;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const char* what, uint64_t n = 0) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 30) std::printf("FAIL %s (case %llu)\n", what, (unsigned long long)n);
  }
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
  bool coin() { return next() & 1; }
};

uint32_t log2_floor(uint32_t v) {
  uint32_t r = 0;
  while (v >>= 1) ++r;
  return r;
}

// Random fetch words of a texture, as T-0042's test makes them.
FetchWords random_fetch(Rng& rng, uint32_t format, uint32_t max_side, uint32_t max_page) {
  const Dimension dimension = Dimension(rng.below(4));
  auto side = [&](uint32_t m) { return rng.coin() ? 1u << rng.below(log2_floor(m) + 1) : 1 + rng.below(m); };
  uint32_t width = 1, height = 1, depth = 1;
  switch (dimension) {
    case Dimension::k1D: width = side(max_side * 4); break;
    case Dimension::k2DOrStacked:
      width = side(max_side);
      height = side(max_side);
      depth = rng.coin() ? 1 : 1 + rng.below(6);
      break;
    case Dimension::k3D:
      width = side(max_side / 4);
      height = side(max_side / 4);
      depth = 1 + rng.below(16);
      break;
    case Dimension::kCube:
      width = height = side(max_side / 2);
      depth = 6;
      break;
  }
  const bool tiled = dimension != Dimension::k1D && rng.coin();
  const bool packed = dimension != Dimension::k1D && rng.coin();
  FetchWords w{};
  const uint32_t pitch = ((width + 31) >> 5) + (rng.coin() ? 0 : rng.below(2));
  w.dword[0] = 2u | (rng.below(256) << 2) | (pitch << 22) | (uint32_t(tiled) << 31);
  const uint32_t base_page = rng.below(8) == 0 ? 0 : 1 + rng.below(max_page);
  const uint32_t mip_page = rng.coin() ? 0 : 1 + rng.below(max_page);
  const bool stacked = dimension == Dimension::k2DOrStacked && depth > 1;
  w.dword[1] = format | (rng.below(4) << 6) | (uint32_t(stacked) << 10) | (base_page << 12);
  switch (dimension) {
    case Dimension::k1D: w.dword[2] = width - 1; break;
    case Dimension::k2DOrStacked:
    case Dimension::kCube: w.dword[2] = (width - 1) | ((height - 1) << 13) | ((depth - 1) << 26); break;
    case Dimension::k3D: w.dword[2] = (width - 1) | ((height - 1) << 11) | ((depth - 1) << 22); break;
  }
  w.dword[3] = rng.below(4096) << 1;
  w.dword[4] = (rng.below(3) << 2) | (rng.below(16) << 6);
  w.dword[5] = (uint32_t(dimension) << 9) | (uint32_t(packed) << 11) | (mip_page << 12);
  return w;
}

struct Gpu {
  backend::Device* device;
  backend::Allocator* allocator;
  backend::CommandPool* pool;
};

// Reads every level of the texture back and compares it with `levels` (the full load).
void compare_image(Gpu& g, HostTexture& t, const std::vector<bf::resources::LoadedLevel>& levels, uint64_t n) {
  backend::Device& d = *g.device;
  uint64_t total = 0;
  for (const auto& level : levels) total += level.data.size();
  backend::Buffer readback;
  if (!expect(g.allocator->make_buffer(total, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                       readback), "readback buffer", n)) {
    return;
  }
  VkCommandBuffer cmd = g.pool->begin();
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
  b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.image.handle;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, t.desc.mips, 0, t.desc.layers};
  d.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
  const bool bc = t.desc.host.format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && t.desc.host.format <= VK_FORMAT_BC7_SRGB_BLOCK;
  const uint32_t block = bc ? 4 : 1;
  VkDeviceSize offset = 0;
  for (const auto& level : levels) {
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.bufferRowLength = level.width_blocks * block;
    region.bufferImageHeight = level.height_blocks * block;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level.level, 0, level.slices};
    region.imageExtent = {t.desc.extent.width >> level.level ? t.desc.extent.width >> level.level : 1,
                          t.desc.extent.height >> level.level ? t.desc.extent.height >> level.level : 1, level.depth};
    d.fn.vkCmdCopyImageToBuffer(cmd, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle, 1, &region);
    offset += level.data.size();
  }
  std::swap(b.oldLayout, b.newLayout);
  b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  d.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 0, nullptr,
                            0, nullptr, 1, &b);
  VkBufferMemoryBarrier hb{};
  hb.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  hb.srcQueueFamilyIndex = hb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  hb.buffer = readback.handle;
  hb.size = VK_WHOLE_SIZE;
  d.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hb, 0,
                            nullptr);
  g.pool->queue().wait(g.pool->submit(cmd));
  g.allocator->invalidate(readback.memory);
  offset = 0;
  for (const auto& level : levels) {
    expect(!std::memcmp(readback.data() + offset, level.data.data(), level.data.size()), "level read back", n);
    offset += level.data.size();
  }
  g.allocator->destroy(readback);
}

void test_loads(Gpu& g, uint32_t seed, uint32_t rounds) {
  Rng rng(seed);
  backend::Device& d = *g.device;
  HostTextures textures;
  std::string error;
  HostTexturesConfig config;
  config.staging_bytes = seed % 2 ? VkDeviceSize(32) << 20 : VkDeviceSize(256) << 10;  // even seeds: own buffers too
  if (!expect(textures.create(d, *g.allocator, d.graphics, config, &error), "HostTextures::create")) {
    std::printf("  %s\n", error.c_str());
    return;
  }
  const bool bc = d.features.texture_compression_bc;
  std::vector<uint32_t> formats;
  for (uint32_t f = 0; f < 64; ++f) {
    TextureKey probe{};
    probe.valid = true;
    probe.format = bf::resources::Format(f);
    probe.width = probe.height = probe.depth_or_array_size = 64;
    if (bf::resources::base_format(probe.format) == probe.format && texture_image_desc(probe, bc).ok) formats.push_back(f);
  }
  std::vector<uint8_t> memory(48u << 20);
  for (size_t i = 0; i < memory.size(); i += 8) {
    const uint64_t v = rng.next();
    std::memcpy(&memory[i], &v, 8);
  }
  const bf::resources::PhysicalMemory physical{memory.data(), memory.size()};
  bf::resources::DirtyRanges dirty;
  uint64_t made = 0, reloads = 0, kept = 0, refused = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    const FetchWords w = random_fetch(rng, formats[rng.below(uint32_t(formats.size()))], 256, 8192);
    const TextureKey key = bf::resources::texture_key(w, false);
    if (!key.valid) continue;
    const auto ranges = bf::resources::guest_ranges(key, bf::resources::guest_layout(key));
    if (uint64_t(ranges.base_address) + ranges.base_size > memory.size() ||
        uint64_t(ranges.mip_address) + ranges.mip_size > memory.size()) {
      continue;
    }
    HostTexture* t = textures.find_or_create(key);
    const TextureImageDesc desc = texture_image_desc(key, bc);
    if (!t) {
      ++refused;
      expect(!desc.ok || textures.stats().failed_creates, "a texture made for every key with a desc", i);
      continue;
    }
    expect(t == textures.find_or_create(key), "the same texture for the same key", i);
    const bool fresh = !t->loaded && !t->failed;
    const uint64_t loads_before = textures.stats().loads;
    VkCommandBuffer cmd = g.pool->begin();
    const bool ok = textures.update(cmd, *t, dirty, physical);
    textures.submitted(g.pool->submit(cmd));
    const auto full = bf::resources::load_texture(key, physical, true, true);
    if (!full.ok) {
      expect(!ok, "update fails where the load fails", i);
      continue;
    }
    expect(ok, "update", i);
    expect(textures.stats().loads == loads_before + (fresh ? 1 : 0), "a load only for a new texture", i);
    made += fresh;
    compare_image(g, *t, full.levels, i);

    // A change of guest memory, announced: near the texture's bytes or anywhere.
    uint32_t begin;
    if (rng.coin() && (ranges.base_size || ranges.mip_size)) {
      const bool base = ranges.base_size && (!ranges.mip_size || rng.coin());
      const uint32_t a = base ? ranges.base_address : ranges.mip_address;
      const uint32_t s = base ? ranges.base_size : ranges.mip_size;
      begin = a + rng.below(s + 64) - (rng.coin() ? 0 : std::min<uint32_t>(a, 32));
    } else {
      begin = rng.below(uint32_t(memory.size()) - 4096);
    }
    const uint32_t size = 1 + rng.below(rng.coin() ? 16 : 4096);
    if (uint64_t(begin) + size > memory.size()) continue;
    for (uint32_t k = 0; k < size; ++k) memory[begin + k] = uint8_t(rng.next());
    dirty.announce(begin, size, bf::resources::Source::kOther);
    auto overlaps = [&](uint32_t a, uint32_t s) { return s && begin < a + s && a < begin + size; };
    const bool expect_load = overlaps(ranges.base_address, ranges.base_size) || overlaps(ranges.mip_address, ranges.mip_size);
    const uint64_t loads_mid = textures.stats().loads;
    cmd = g.pool->begin();
    expect(textures.update(cmd, *t, dirty, physical), "update after a change", i);
    textures.submitted(g.pool->submit(cmd));
    expect(textures.stats().loads == loads_mid + (expect_load ? 1 : 0), "a load exactly when the change overlaps", i);
    reloads += expect_load;
    kept += !expect_load;
    const auto again = bf::resources::load_texture(key, physical, true, true);
    if (expect(again.ok, "load of the new memory", i)) compare_image(g, *t, again.levels, i);
  }
  const auto stats = textures.stats();
  std::printf("seed %u: %llu textures made (%llu alive, %llu MiB), %llu loaded again, %llu kept, %llu keys refused, "
              "%llu own buffers, staging %llu MiB\n",
              seed, (unsigned long long)made, (unsigned long long)stats.textures,
              (unsigned long long)(stats.host_bytes >> 20), (unsigned long long)reloads, (unsigned long long)kept,
              (unsigned long long)refused, (unsigned long long)stats.own_buffers,
              (unsigned long long)(config.staging_bytes >> 20));
  textures.evict(10, 2);
  expect(textures.stats().textures == 0 && textures.stats().host_bytes == 0, "every texture evicted");
  textures.destroy();
}

// The model of the SDK's bindings, written from cache.cpp (RequestTextures, BindingInfoFromFetchConstant, Reset) and
// guest_textures.cpp (RequestTextures's seen words).
struct ModelBinding {
  TextureKey key{};
  uint8_t signs = 0;
  uint32_t host_swizzle = kSwizzle0000;
};

bool keys_equal(const TextureKey& a, const TextureKey& b) {
  if (a.valid != b.valid) return false;
  if (!a.valid) return true;
  return !std::memcmp(&a.base_page, &b.base_page, sizeof(uint32_t) * 2) && a.dimension == b.dimension &&
         a.width == b.width && a.height == b.height && a.depth_or_array_size == b.depth_or_array_size &&
         a.pitch_div_32 == b.pitch_div_32 && a.mip_max_level == b.mip_max_level && a.tiled == b.tiled &&
         a.packed_mips == b.packed_mips && a.format == b.format && a.endian == b.endian;
}

void test_bindings(Gpu& g, uint32_t seed, uint32_t rounds) {
  Rng rng(seed + 1000);
  backend::Device& d = *g.device;
  HostTextures textures;
  std::string error;
  expect(textures.create(d, *g.allocator, d.graphics, HostTexturesConfig(), &error), "HostTextures::create (bindings)");
  const bool bc = d.features.texture_compression_bc;
  TextureBindings bindings;
  bindings.init(&textures, bc);
  ModelBinding model[32];
  uint32_t fetch[32][6] = {};
  uint64_t changes = 0, views = 0, placeholders = 0, other = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    // Change a few constants: a new texture, its swizzle, its signs, an invalid type, no pages, or the same words.
    for (uint32_t c = rng.below(4); c; --c) {
      uint32_t* f = fetch[rng.below(32)];
      switch (rng.below(6)) {
        case 0: {
          const FetchWords w = random_fetch(rng, rng.below(64), 64, 8192);
          std::memcpy(f, w.dword, sizeof(w.dword));
          break;
        }
        case 1: f[3] = (f[3] & ~0x1FFEu) | (rng.below(4096) << 1); break;
        case 2: f[0] = (f[0] & ~0x3FCu) | (rng.below(256) << 2); break;
        case 3: f[0] = (f[0] & ~3u) | rng.below(4); break;
        case 4: f[1] &= 0xFFFu; f[5] &= 0xFFFu; break;
        default: break;
      }
    }
    if (rng.below(50) == 0) {
      const uint32_t reset = bindings.reset();
      uint32_t expected = 0;
      for (uint32_t k = 0; k < 32; ++k) {
        if (model[k].key.valid) expected |= 1u << k;
      }
      expect(reset == expected, "reset mask", i);
      // The model: reset bindings are computed again at their next request, as if never seen.
      for (uint32_t k = 0; k < 32; ++k) {
        if (expected & (1u << k)) model[k] = ModelBinding();
      }
    }
    const uint32_t used = uint32_t(rng.next()) & uint32_t(rng.next());
    const uint32_t changed = bindings.request(used, fetch);
    uint32_t expected = 0;
    for (uint32_t k = 0; k < 32; ++k) {
      if (!(used & (1u << k))) continue;
      FetchWords w;
      std::memcpy(w.dword, fetch[k], sizeof(w.dword));
      const TextureKey key = bf::resources::texture_key(w, false);
      ModelBinding& m = model[k];
      if (!key.valid) {
        if (m.key.valid) expected |= 1u << k;
        m = ModelBinding();
        continue;
      }
      const uint8_t signs = swizzle_signs(fetch[k]);
      const uint32_t hs = guest_to_host_swizzle((fetch[k][3] >> 1) & 0xFFF,
                                                texture_host_format(uint32_t(key.format), key.width, key.height, bc).swizzle);
      if (!keys_equal(key, m.key) || hs != m.host_swizzle || any_sign_signed(signs) != any_sign_signed(m.signs) ||
          any_sign_not_signed(signs) != any_sign_not_signed(m.signs)) {
        expected |= 1u << k;
      }
      m.key = key;
      m.signs = signs;
      m.host_swizzle = hs;
    }
    expect(changed == expected, "changed mask", i);
    changes += __builtin_popcount(changed);
    for (uint32_t k = 0; k < 32; ++k) {
      if (!(used & (1u << k))) continue;
      const ModelBinding& m = model[k];
      expect(bindings.host_swizzle(k) == (m.key.valid ? m.host_swizzle : kSwizzle0000), "host swizzle", i);
      expect(bindings.swizzled_signs(k) == (m.key.valid ? m.signs : 0), "swizzled signs", i);
      expect(keys_equal(bindings.binding(k).key, m.key), "key", i);
      HostTexture* t = m.key.valid ? textures.find_or_create(m.key) : nullptr;
      expect(bindings.binding(k).texture == t, "texture of the binding", i);
      const ViewDimension dim = ViewDimension(rng.below(3));
      const bool is_signed = rng.coin();
      ViewKind kind;
      const VkImageView v = bindings.view(k, dim, is_signed, i, &kind);
      if (t && t->desc.dimension == dim) {
        expect(kind == ViewKind::kGuest && v == (is_signed && t->signed_view ? t->signed_view : t->view), "guest view", i);
        expect(t->used_frame == i, "marked used", i);
        ++views;
      } else {
        expect(kind == (t ? ViewKind::kOtherDimension : ViewKind::kPlaceholder) && v == textures.placeholder(dim),
               "placeholder", i);
        if (t) ++other; else ++placeholders;
      }
    }
  }
  std::printf("seed %u: bindings: %llu changes, %llu guest views, %llu placeholders, %llu of another dimension, "
              "%llu textures made\n",
              seed, (unsigned long long)changes, (unsigned long long)views, (unsigned long long)placeholders,
              (unsigned long long)other, (unsigned long long)textures.stats().made);
  textures.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<uint32_t> seeds;
  uint32_t rounds = 2000;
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
  ic.application = "bf textures test";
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
  std::printf("device: %s, BC formats %s\n", device.properties.deviceName,
              device.features.texture_compression_bc ? "on" : "off");
  backend::Allocator allocator;
  expect(allocator.create(device), "allocator");
  backend::CommandPool pool;
  expect(pool.create(device, device.graphics), "command pool");
  Gpu g{&device, &allocator, &pool};
  for (uint32_t seed : seeds) {
    test_loads(g, seed, rounds);
    test_bindings(g, seed, rounds * 5);
  }
  pool.destroy();
  allocator.destroy();
  device.destroy();
  instance.destroy();
  std::printf("test_textures: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
