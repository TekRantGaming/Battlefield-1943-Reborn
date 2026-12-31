// The test of the texture host formats and swizzles (task T-0041, item 4): ours (src/texture_formats.cpp) against
// NativeXRenderer's own kHostFormats and GetHostFormat through DiligentCore's own TexFormatToVkFormat, and the SDK's
// own GuestToHostSwizzle and SwizzleSigns (nxr_texture_formats.cc, taken from local/ by run.py).
//
// - Every format at sizes that are and are not whole 4x4 blocks, with and without the device's BC formats: the host
//   format, the load (by the SDK's name), the kept blocks, the swizzle and the signed format.
// - Every guest swizzle (4096) through every host format swizzle of the table, and random ones.
// - SwizzleSigns of random fetch words, biased to all signed, all constant and mixed swizzles.
//
// Usage: test_texture_formats [--seed N] [--rounds N]. Exit code 0 when every check passed.
#include "../src/texture_formats.h"
#include "../src/texture_image.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "reference_texture_formats.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s (%u %u %u)\n", what, a, b, c);
  }
}

struct Random {
  uint64_t state;
  explicit Random(uint64_t seed) : state(seed) { state = next(); }
  uint64_t next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t u32() { return uint32_t(next()); }
  uint32_t below(uint32_t n) { return uint32_t(next() % n); }
};

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 100000;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::strtoul(argv[++i], nullptr, 10));
  }
  Random r(seed);

  // The table.
  const uint32_t sizes[][2] = {{4, 4}, {8, 16}, {1, 1}, {5, 4}, {4, 6}, {8192, 8192}, {4096, 3}, {2, 8}, {12, 12}};
  std::set<uint32_t> host_swizzles;
  uint32_t made = 0, decompressed = 0, signed_views = 0;
  for (uint32_t format = 0; format < 64; ++format) {
    for (const auto& size : sizes) {
      for (bool bc : {true, false}) {
        const TextureHostFormat& ours = texture_host_format(format, size[0], size[1], bc);
        const ref::HostFormat theirs = ref::host_format(format, size[0], size[1], bc);
        expect(uint32_t(ours.format) == theirs.format, "host format", format, size[0], size[1]);
        const int32_t load = ref::load_index(texture_load_name(ours.load));
        expect(load >= 0 && load == theirs.load, "load", format, size[0], size[1]);
        expect(ours.block_compressed == theirs.block_compressed, "blocks kept", format, size[0], size[1]);
        expect(ours.swizzle == theirs.swizzle, "host format swizzle", format, ours.swizzle, theirs.swizzle);
        expect(uint32_t(ours.signed_format) == theirs.signed_format, "signed format", format, size[0], size[1]);
        host_swizzles.insert(ours.swizzle);
        made += ours.format != VK_FORMAT_UNDEFINED;
        decompressed += ours.format != texture_host_format(format, 4, 4, true).format;
        signed_views += ours.signed_format != VK_FORMAT_UNDEFINED;
      }
    }
  }

  // The swizzles.
  for (uint32_t host : host_swizzles) {
    for (uint32_t guest = 0; guest < 4096; ++guest) {
      expect(guest_to_host_swizzle(guest, host) == ref::guest_to_host_swizzle(guest, host), "swizzle", guest, host);
    }
  }
  for (uint32_t i = 0; i < rounds; ++i) {
    const uint32_t guest = r.below(4096), host = r.below(4096);
    expect(guest_to_host_swizzle(guest, host) == ref::guest_to_host_swizzle(guest, host), "random swizzle", guest,
           host);
  }

  // The signs.
  uint32_t all_constant = 0, all_signed = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    uint32_t fetch[6];
    for (uint32_t& w : fetch) w = r.u32();
    switch (r.below(4)) {
      case 0: {
        // Only constants.
        uint32_t s = 0;
        for (uint32_t c = 0; c < 4; ++c) s |= (4 + r.below(4)) << (3 * c);
        fetch[3] = (fetch[3] & ~(0xFFFu << 1)) | s << 1;
        break;
      }
      case 1: {
        // Every data component signed (1), or every one the same random sign.
        const uint32_t sign = r.below(2) ? 1 : r.below(4);
        fetch[0] = (fetch[0] & ~(0xFFu << 2)) | (sign * 0b01010101) << 2;
        break;
      }
      default:
        break;
    }
    const uint8_t ours = swizzle_signs(fetch), theirs = ref::swizzle_signs(fetch);
    expect(ours == theirs, "swizzled signs", fetch[0], fetch[3], uint32_t(ours) << 8 | theirs);
    all_constant += (((fetch[3] >> 1) & 0xFFF) & 04444) == 04444;
    all_signed += ((fetch[0] >> 2) & 0xFF) == 0b01010101;
  }

  // The image of each texture key: our texture_image_desc against NativeXRenderer's CreateTexture through
  // DiligentCore's image create info, for every format, dimension and size class, with and without BC formats.
  uint32_t images = 0, typeless = 0, refused = 0;
  for (uint32_t round = 0; round < rounds / 10 + 64 * 4 * 2; ++round) {
    const uint32_t format = round < 512 ? round % 64 : r.below(64);
    const uint32_t dimension = round < 512 ? (round / 64) % 4 : r.below(4);
    const bool bc = round < 512 ? round >= 256 : r.below(2);
    uint32_t width = 1 + r.below(r.below(2) ? 16 : 2048), height = dimension == 0 ? 1 : 1 + r.below(r.below(2) ? 16 : 2048);
    uint32_t depth = 1;
    if (dimension == 1) depth = r.below(2) ? 1 : 1 + r.below(64);
    if (dimension == 2) {
      width = 1 + r.below(256);
      height = 1 + r.below(256);
      depth = 1 + r.below(64);
    }
    if (dimension == 3) {
      height = width;
      depth = 6;
    }
    uint32_t largest = width > height ? width : height;
    if (dimension == 2 && depth > largest) largest = depth;
    uint32_t levels = 0;
    while (largest >> levels > 1) ++levels;
    const uint32_t mip_max = r.below(levels + 1);
    bf::resources::TextureKey key{};
    key.valid = true;
    key.format = bf::resources::Format(format);
    key.dimension = bf::resources::Dimension(dimension);
    key.width = width;
    key.height = height;
    key.depth_or_array_size = depth;
    key.mip_max_level = mip_max;
    const TextureImageDesc ours = texture_image_desc(key, bc, false);
    const ref::ImageDesc theirs = ref::image_desc(format, dimension, width, height, depth, mip_max, bc);
    const uint32_t what = format | dimension << 8 | uint32_t(bc) << 12;
    expect(ours.ok == theirs.ok, "image made", what, ours.ok, theirs.ok);
    if (!ours.ok || !theirs.ok) {
      ++refused;
      continue;
    }
    ++images;
    typeless += ours.signed_view_format != VK_FORMAT_UNDEFINED;
    expect(uint32_t(ours.type) == theirs.type, "image type", what, ours.type, theirs.type);
    expect(ours.flags == theirs.flags, "image flags", what, ours.flags, theirs.flags);
    expect(uint32_t(ours.format) == theirs.format, "image format", what, ours.format, theirs.format);
    expect(ours.extent.width == theirs.width && ours.extent.height == theirs.height &&
               ours.extent.depth == theirs.depth, "image size", what, width, height);
    expect(ours.mips == theirs.mips, "image levels", what, ours.mips, theirs.mips);
    expect(ours.layers == theirs.layers, "image layers", what, ours.layers, theirs.layers);
    expect(uint32_t(ours.view_type) == theirs.view_type, "view type", what, ours.view_type, theirs.view_type);
    expect(uint32_t(ours.view_format) == theirs.view_format, "view format", what, ours.view_format, theirs.view_format);
    expect(uint32_t(ours.signed_view_format) == theirs.signed_view_format, "signed view format", what,
           ours.signed_view_format, theirs.signed_view_format);
  }
  std::printf("test_texture_formats seed %llu: %u images compared (%u with a signed view), %u keys without an image\n",
              (unsigned long long)seed, images, typeless, refused);

  std::printf("test_texture_formats seed %llu: %u host formats made, %u decompressed, %u signed views; %zu host "
              "swizzles; %u signs all constant, %u all signed; %llu checks, %d failures\n",
              (unsigned long long)seed, made, decompressed, signed_views, host_swizzles.size(), all_constant,
              all_signed, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
