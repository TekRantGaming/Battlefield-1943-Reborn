// The differential test of the primitives (task T-0041, point 2): our Primitives against the SDK's
// PrimitiveProcessor on random draws over random guest index data. Each frame fills guest memory, then runs draws
// over it; the SDK's cache of results is on, as in the game, and is cleared at each frame's end.
//
// Usage: test_primitives --seed N --rounds N [--caps nxr|all|none]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../src/primitives.h"
#include "reference.h"

namespace {

using namespace bf::render::draw;

struct Random {
  uint64_t s;
  uint32_t next() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return uint32_t(s >> 11);
  }
  uint32_t below(uint32_t n) { return n ? next() % n : 0; }
  bool one_in(uint32_t n) { return below(n) == 0; }
};

constexpr uint32_t kWindow = 1u << 20;  // guest physical memory the test fills

uint32_t g_compares = 0, g_failures = 0, g_refused = 0, g_converted = 0;
uint32_t g_by_source[5] = {};

void fail(const char* what, uint32_t round, const ref::Registers& r, uint64_t a, uint64_t b) {
  if (g_failures++ < 20) {
    std::printf("FAIL round %u %s: ours %llu sdk %llu (initiator %08X base %08X size %08X reset %08X mode %08X "
                "path %08X hos %08X)\n",
                round, what, (unsigned long long)a, (unsigned long long)b, r.initiator, r.dma_base, r.dma_size,
                r.reset_index, r.mode_control, r.output_path, r.hos_control);
  }
}

uint32_t pick_type(Random& rnd) {
  static const uint32_t common[] = {1, 2, 3, 4, 5, 6, 8, 12, 13};
  static const uint32_t rare[] = {0, 7, 14, 15, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x3F};
  if (rnd.one_in(8)) return rare[rnd.below(sizeof(rare) / 4)];
  return common[rnd.below(sizeof(common) / 4)];
}

uint32_t pick_count(Random& rnd) {
  switch (rnd.below(6)) {
    case 0: return rnd.below(8);
    case 1: return rnd.below(64);
    case 2: return rnd.below(600);
    case 3: return rnd.below(5000);
    case 4: return 0xFFFF - rnd.below(4);
    default: return rnd.below(0x10000);
  }
}

// Guest index data: small values, the reset values a draw may pick, 0xFFFF, and noise in the high byte.
void fill(Random& rnd, std::vector<uint8_t>& memory) {
  const uint32_t style = rnd.below(4);
  for (size_t i = 0; i + 1 < memory.size(); i += 2) {
    uint16_t v;
    switch (style == 3 ? rnd.below(3) : style) {
      case 0: v = uint16_t(rnd.below(64)); break;
      case 1: v = rnd.one_in(6) ? 0xFFFF : uint16_t(rnd.below(1000)); break;
      default: v = uint16_t(rnd.next()); break;
    }
    if (rnd.one_in(50)) v = rnd.one_in(2) ? 0xFFFF : 0xFF00;
    std::memcpy(&memory[i], &v, 2);
  }
}

uint32_t pick_reset(Random& rnd, const std::vector<uint8_t>& memory) {
  switch (rnd.below(5)) {
    case 0: return 0xFFFF;
    case 1: return 0xFFFFFF;
    case 2: return rnd.next();
    default: {
      // A value that is in the data, as either byte order would read it.
      const uint32_t at = rnd.below(uint32_t(memory.size() / 4)) * 4;
      uint32_t v;
      std::memcpy(&v, &memory[at], 4);
      if (rnd.one_in(2)) v = __builtin_bswap32(v);
      if (rnd.one_in(2)) v &= 0xFFFF;
      return v;
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 20000;
  std::string caps_name = "nxr";
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
    if (!std::strcmp(argv[i], "--caps")) caps_name = argv[i + 1];
  }
  Capabilities caps;  // NativeXRenderer's
  if (caps_name == "all") caps = {true, true, true, true, true, true};
  if (caps_name == "none") caps = {false, false, false, false, false, false};
  const ref::Caps rcaps{caps.full_32bit_indices, caps.triangle_fans, caps.line_loops,
                        caps.quad_lists,         caps.point_sprites, caps.rectangle_lists};

  std::vector<uint8_t> memory(kWindow + 64);
  Random rnd{seed * 0x9E3779B97F4A7C15ull + 1};
  if (!ref::start(rcaps, memory.data())) {
    std::printf("FAIL the SDK's processor did not start\n");
    return 1;
  }
  Primitives ours(caps);
  if (ours.builtin() != ref::builtin()) {
    std::printf("FAIL built in buffer: ours %zu bytes, sdk %zu bytes\n", ours.builtin().size(), ref::builtin().size());
    return 1;
  }
  ++g_compares;

  uint32_t round = 0;
  while (round < rounds) {
    fill(rnd, memory);
    const uint32_t draws = 1 + rnd.below(40);
    for (uint32_t d = 0; d < draws && round < rounds; ++d, ++round) {
      ref::Registers r{};
      const uint32_t type = pick_type(rnd);
      const uint32_t source = rnd.one_in(12) ? rnd.below(4) : (rnd.one_in(3) ? 2 : 0);
      const uint32_t major = rnd.one_in(10) ? 1 + rnd.below(3) : 0;
      const uint32_t wide = rnd.one_in(3) ? 1 : 0;
      const uint32_t count = pick_count(rnd);
      r.initiator = type | (source << 6) | (major << 8) | (wide << 11) | (count << 16);
      if (rnd.one_in(10)) r.initiator |= rnd.next() & 0x0000F400;  // the bits nobody reads
      uint32_t words = count;
      if (rnd.one_in(10)) words = rnd.below(count + 1);
      if (rnd.one_in(20)) words = count + rnd.below(100);
      const uint32_t size = wide ? 4 : 2;
      const uint32_t room = kWindow / size > words ? kWindow / size - words : 0;
      r.dma_base = rnd.below(room) * size + (rnd.one_in(8) ? rnd.below(size) : 0);
      if (rnd.one_in(200)) r.dma_base = 0x20000000u - rnd.below(64) * size;  // past the end of physical memory
      if (rnd.one_in(200)) r.dma_base = 0xA0000000u + r.dma_base;
      r.dma_size = (words & 0x00FFFFFF) | (rnd.below(4) << 30) | (rnd.one_in(20) ? rnd.next() & 0x3F000000 : 0);
      r.reset_index = pick_reset(rnd, memory);
      r.mode_control = rnd.one_in(3) ? (1u << 21) : 0;
      if (rnd.one_in(5)) r.mode_control |= rnd.next() & ~(1u << 21);
      r.output_path = rnd.one_in(6) ? 1 : (rnd.one_in(10) ? rnd.below(4) : 0);
      r.hos_control = rnd.below(4);

      // Past the window both sides would read memory the test does not own, so such draws are not run.
      // A draw both sides refuse for its bounds is run.
      const uint64_t base = r.dma_base & ~(size - 1);
      const uint64_t needed = uint64_t(count < (words & 0x00FFFFFF) ? count : (words & 0x00FFFFFF)) * size;
      const bool in_bounds = base <= 0x20000000u && 0x20000000u - base >= needed;
      if (source == 0 && in_bounds && base + needed > kWindow) continue;

      ref::Result want;
      const bool sdk_ok = ref::process(r, want);
      HostDraw got;
      Refusal why;
      GuestDraw g{r.initiator, r.dma_base, r.dma_size, r.reset_index, r.mode_control, r.output_path, r.hos_control};
      const bool ours_ok = ours.process(g, memory.data(), got, &why);
      ++g_compares;
      // What a draw to come is drawn as, without its indices: the same, or no draw at all.
      Primitive kind;
      VertexShaderType kind_shader;
      const bool known = ours.host_kind(g, kind, kind_shader);
      if (ours_ok && (!known || kind != got.host_type || kind_shader != got.vertex_shader)) {
        fail("host kind", round, r, known ? uint32_t(kind) << 8 | uint32_t(kind_shader) : ~0u,
             uint32_t(got.host_type) << 8 | uint32_t(got.vertex_shader));
      }
      if (sdk_ok != ours_ok) {
        fail("drawn", round, r, ours_ok, sdk_ok);
        continue;
      }
      if (!sdk_ok) {
        ++g_refused;
        continue;
      }
      ++g_by_source[want.source];
      auto same = [&](const char* what, uint64_t a, uint64_t b) {
        if (a != b) fail(what, round, r, a, b);
      };
      same("guest type", uint32_t(got.guest_type), want.guest_type);
      same("host type", uint32_t(got.host_type), want.host_type);
      same("vertex shader", uint32_t(got.vertex_shader), want.vertex_shader);
      same("tessellation", uint32_t(got.tessellation), want.tessellation);
      same("guest count", got.guest_count, want.guest_count);
      same("host count", got.host_count, want.host_count);
      same("line loop closing index", got.line_loop_closing_index, want.line_loop_closing_index);
      same("source", uint32_t(got.source), want.source);
      same("guest base", got.guest_base, want.guest_base);
      same("format", uint32_t(got.format), want.format);
      same("shader endian", uint32_t(got.shader_endian), want.shader_endian);
      same("reset", got.reset, want.reset);
      if (got.source == IndexSource::kBuiltinForAuto || got.source == IndexSource::kBuiltinForGuest) {
        same("builtin offset", got.offset, want.handle);
      }
      if (got.source == IndexSource::kConverted) {
        ++g_converted;
        const uint32_t bytes = (got.format == IndexFormat::k16 ? 2 : 4) * got.host_count;
        same("converted bytes", bytes, want.indices.size());
        if (bytes == want.indices.size() && got.offset + uint64_t(bytes) <= ours.converted().size() &&
            std::memcmp(ours.converted().data() + got.offset, want.indices.data(), bytes) != 0) {
          uint32_t first = 0;
          while (ours.converted()[got.offset + first] == want.indices[first]) ++first;
          fail("converted data, first differing byte", round, r, first, bytes);
        }
      }
    }
    ours.end_frame();
    ref::end_frame();
  }
  ref::stop();
  std::printf("seed %llu caps %s: %u compares, %u refused by both, %u converted; sources none %u guest %u "
              "converted %u builtin auto %u builtin guest %u; %u failures\n",
              (unsigned long long)seed, caps_name.c_str(), g_compares, g_refused, g_converted, g_by_source[0],
              g_by_source[1], g_by_source[2], g_by_source[3], g_by_source[4], g_failures);
  return g_failures ? 1 : 0;
}
