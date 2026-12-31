// The test of the shader registers from the shader objects (task T-0206, ../src/programs.h): ours against the
// decompiled update before a draw, fn_82179DE8 (src/d3d/c1093/update_state.cpp, which passed Level 1), built here as a
// 32 bit program so that its views keep 32 bit pointers in their words.
//
// Each round lays out a vertex shader object, often a pixel shader object, and a device on random words, runs
// fn_82179DE8 with the shaders dirty, and checks that SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC and SQ_INTERPOLATOR_CNTL as it
// leaves them at +10528, +10532 and +10536 are ours, and that the vertex block it hands its callees is ours.
//
// The callees are stand ins. fn_82179A08 is not decompiled; its stand in does what its instructions and those of
// fn_82179698 do to the load state's first word (the link's export count), read in their listings (82179AF0 to
// 82179B10, 821796A4 to 821796CC and 821797C4 to 821797CC): so the link's arithmetic is checked against that reading,
// not against an independent reference. Everything else, the choice of the block, the link test, which words are or'ed
// and kept, is fn_82179DE8's own.
//
// Usage: test_programs --seed N --rounds N
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "d3d/c1093/update_callees.h"
#include "d3d/c1093/views.h"

#include "../src/programs.h"

u64 fn_82179DE8(D3DDevice_view_c1093 *device, u64 dirty) BF_AT(0x82179DE8);

namespace {

std::mt19937 g_random;
uint64_t g_checks = 0, g_failures = 0, g_round = 0;
uint64_t g_linked = 0, g_block1 = 0, g_pixel = 0, g_kept_interpolator = 0, g_stub_blocks = 0;
int32_t g_stub_block = -1;  // the block the last callee was handed

uint32_t next() { return uint32_t(g_random()); }
uint32_t below(uint32_t n) { return next() % n; }
bool chance(uint32_t percent) { return below(100) < percent; }

uint32_t word(const void *base, uint32_t offset) {
  uint32_t v;
  std::memcpy(&v, static_cast<const uint8_t *>(base) + offset, 4);
  return v;
}
void put(void *base, uint32_t offset, uint32_t v) { std::memcpy(static_cast<uint8_t *>(base) + offset, &v, 4); }

void same(const char *name, uint64_t ours, uint64_t original) {
  ++g_checks;
  if (ours == original) return;
  if (++g_failures <= 40) {
    std::printf("FAIL round %llu: %s ours %llX, the original %llX\n", (unsigned long long)g_round, name,
                (unsigned long long)ours, (unsigned long long)original);
  }
}

// An export word: random, with the bits the link reads often set or clear.
uint32_t export_word() {
  uint32_t v = next();
  if (chance(50)) v &= ~0x000603FFu;
  if (chance(25)) v &= ~0x000003FFu;  // the bits 0x60000 alone may then make the link
  if (chance(50)) v &= ~0x00040000u;
  if (chance(50)) v &= ~0x00020000u;
  if (chance(30)) v &= ~0x1Fu;
  return v;
}

}  // namespace

// The callees of fn_82179DE8.
u64 fn_82178470(D3DDevice_view_c1093 *, u64 dirty) { return dirty; }
void fn_82179B68(D3DDevice_view_c1093 *, u8 *, u32) {}
s32 fn_82179CA8(D3DDevice_view_c1093 *, VertexShader_view_c1093 *, VertexDeclaration_view_c1093 *, u32 block) {
  g_stub_block = int32_t(block);
  return s32(below(2));
}
// The new command block: the cursor stays in the test's scratch.
u32 *fn_821658B0(D3DDevice_view_c1093 *device) { return device->cursor; }
void fn_829FAA7C(u32) {
  std::fprintf(stderr, "round %llu: a bug check was called\n", (unsigned long long)g_round);
  std::exit(2);
}
// fn_82179A08: its call of fn_82179698 when linked and the vertex program's byte +8 (the top byte of the big endian
// word) has its low three bits other than 7; fn_82179698 then writes the export count into the load state's first word
// unless the vertex export word has 0x40000 or the pixel one 0x20000.
void fn_82179A08(D3DDevice_view_c1093 *, u32 link, VertexShader_view_c1093 *, LoadState_view_c1093 *state,
                 VertexDeclaration_view_c1093 *, u8 *vertex_program, u8 *pixel_program, u32 block) {
  g_stub_block = int32_t(block);
  if (!link || ((word(vertex_program, 8) >> 24) & 7) == 7) return;
  if (word(vertex_program, 20) & 0x00040000u) return;
  if (pixel_program && (word(pixel_program, 20) & 0x00020000u)) return;
  uint32_t count = pixel_program ? (word(pixel_program, 20) & 0x1F) : 0;
  if (count) --count;
  uint32_t *low = reinterpret_cast<uint32_t *>(state);
  *low = (*low & ~0x00F00000u) | ((count << 20) & 0x00F00000u);
}

u32 g_82D1E268 = 0;
u32 g_82D1E26C = 0;

int main(int argc, char **argv) {
  uint32_t seed = 1, rounds = 20000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
    if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
  }
  g_random.seed(seed);
  std::vector<uint8_t> device_bytes(sizeof(D3DDevice_view_c1093) + 64);
  std::vector<uint8_t> vertex_bytes(4096), pixel_bytes(4096), blend(64), declaration(256), scratch(1 << 16);
  auto *device = reinterpret_cast<D3DDevice_view_c1093 *>(device_bytes.data());
  auto *vs = reinterpret_cast<VertexShader_view_c1093 *>(vertex_bytes.data());
  auto *ps = reinterpret_cast<PixelShader_view_c1093 *>(pixel_bytes.data());
  auto read32 = [](uint32_t address) { return word(reinterpret_cast<const void *>(uintptr_t(address)), 0); };

  for (g_round = 0; g_round < rounds; ++g_round) {
    for (auto *bytes : {&device_bytes, &vertex_bytes, &pixel_bytes, &blend, &declaration}) {
      for (size_t i = 0; i + 4 <= bytes->size(); i += 4) put(bytes->data(), uint32_t(i), next());
    }
    // The vertex shader: the header copy at +872 (0x10 clear: no bug check), the two blocks' tables at +896 and
    // +904, each program within the object.
    uint32_t header = next() & ~0x10u;
    if (chance(50)) header &= ~0x20u;
    put(vs, 872, header);
    put(vs, 896, 64 + 4 * below(200));
    put(vs, 904, 64 + 4 * below(200));
    for (uint32_t b = 0; b < 2; ++b) {
      const uint32_t vp = 872 + word(vs, 896 + 8 * b);
      if (chance(20)) put(vs, vp + 8, word(vs, vp + 8) | 0x07000000u);  // the link writes no count
      put(vs, vp + 20, export_word());
    }
    // The pixel shader: the table at +64, its program at +40 + table (0x10 of +40 clear: no bug check).
    const bool with_pixel = chance(70);
    put(ps, 64, 32 + 4 * below(190));  // the program after the table word, so that writing it leaves the word
    put(ps, 40, word(ps, 40) & ~0x10u);
    const uint32_t pp = 40 + word(ps, 64);
    put(ps, pp + 20, chance(50) ? export_word() : word(vs, 872 + word(vs, 896) + 20));
    // The device: no second pass (bit 0x40 of +10940 is outside programs.h), no bug check (+13504 not 0).
    device->cursor = reinterpret_cast<u32 *>(scratch.data());
    device->limit = reinterpret_cast<u32 *>(scratch.data() + scratch.size() - 4096);
    device->cursor2 = device->cursor;
    device->limit2 = device->limit;
    device->state10940 = u8(next() & ~0x40u);
    device->state13504 = 1;
    device->state12448 = blend.data();
    device->vertexDeclaration =
        chance(80) ? reinterpret_cast<VertexDeclaration_view_c1093 *>(declaration.data()) : nullptr;
    device->vertexShader = vs;
    device->pixelShader = with_pixel ? ps : nullptr;
    g_82D1E26C = chance(50) ? 1u : 0u;
    g_82D1E268 = 0x000603FFu;
    // The shaders dirty, so that the registers are made again; never the resolve bit.
    uint64_t dirty = (uint64_t(next()) << 32 | next()) & ~0x20000ull;
    dirty |= chance(50) ? 0x80000ull : 0x100000ull;
    if (chance(30)) dirty |= 0x180000ull;
    // +10536 is stored only when a pixel shader is loaded (pixel shader dirty). A pixel shader bound and not dirty was
    // loaded before with the same object, so +10536 holds its word then: the device is given that history.
    if (with_pixel && !(dirty & 0x100000ull)) device->state10536 = word(ps, pp + 24);
    const uint32_t interpolator_before = device->state10536;
    g_stub_block = -1;

    fn_82179DE8(device, dirty);

    const bf::render::draw::ProgramRegisters ours = bf::render::draw::program_registers(
        uint32_t(uintptr_t(vs)), with_pixel ? uint32_t(uintptr_t(ps)) : 0u, interpolator_before, read32);
    same("SQ_PROGRAM_CNTL", ours.program_control, device->state10528);
    same("SQ_CONTEXT_MISC", ours.context_misc, device->state10532);
    same("SQ_INTERPOLATOR_CNTL", ours.interpolator_control, device->state10536);
    if (g_stub_block >= 0) {
      ++g_stub_blocks;
      same("block", ours.block, uint32_t(g_stub_block));
    }
    const uint32_t vp = uint32_t(uintptr_t(vs)) + 872 + word(vs, 896 + 8 * ours.block);
    same("vertex range", ours.vertex_range.address, word(vs, 32) + read32(vp));
    same("vertex bytes", ours.vertex_range.bytes, read32(vp + 4));
    if (with_pixel) {
      same("pixel range", ours.pixel_range.address, word(ps, 24) + word(ps, pp));
      same("pixel bytes", ours.pixel_range.bytes, word(ps, pp + 4));
    }
    g_linked += ours.linked;
    g_block1 += ours.block;
    g_pixel += with_pixel;
    g_kept_interpolator += !with_pixel;
  }
  std::printf("test_programs seed %u: %llu rounds, %llu checks, %llu failures (linked %llu, block 1 %llu, pixel shader "
              "%llu, interpolator kept %llu, blocks seen by the callees %llu)\n",
              seed, (unsigned long long)rounds, (unsigned long long)g_checks, (unsigned long long)g_failures,
              (unsigned long long)g_linked, (unsigned long long)g_block1, (unsigned long long)g_pixel,
              (unsigned long long)g_kept_interpolator, (unsigned long long)g_stub_blocks);
  return g_failures ? 1 : 0;
}
