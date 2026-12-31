// The test of the HD texture pack on our layer (task T-0214, ../hd_pack.h and the pack's parts of ../patcher.h), case
// by case against NativeXRenderer's lines (guest_textures.cpp of Reborn 4b5b8a0f: HdPack::Open, Find, Read,
// HdContentKey, HdEntryFor, HdView's pack step, View's gate by native_x_renderer_hd_textures, PatchHd with the pack's
// picture, the cache's PACK key, ServePrepared's gate and MakePrepared with the pack). Each case writes a pack file of
// its own with Reborn's layout (tools/hdpack/make_pack.py) into the folder given as the first argument.
// A made up layer stands for the session, as in test_patcher.cpp. No GPU.
//
// Usage: bf_render_hdpack_test <scratch folder>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#define XXH_INLINE_ALL
#include <xxhash.h>

#include "../hd_pack.h"
#include "../patcher.h"

namespace {

using bf::render::features::extras::hd_entry_for;
using bf::render::features::extras::hd_pack_key;
using bf::render::features::extras::HdEntry;
using bf::render::features::extras::HdPack;
using bf::render::features::extras::TextureHost;
using bf::render::features::extras::TextureInputs;
using bf::render::features::extras::TexturePatcher;

int failures = 0, checks = 0;
void check(bool ok, const char* what) {
  ++checks;
  if (!ok && ++failures <= 40) std::printf("FAIL: %s\n", what);
}

std::string g_dir;

// ---- a pack file, as make_pack.py writes it ----

struct PackEntry {
  uint64_t key = 0;
  uint32_t format = 0, width = 0, height = 0, hd_width = 0, hd_height = 0, mips = 0, bc = 0;
  std::vector<uint8_t> data;
  uint64_t size_field = UINT64_MAX;  // the size written: the data's own unless set
};

void put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
void put64(std::vector<uint8_t>& out, uint64_t v) {
  for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i)));
}

// The file's bytes: "BFHD", version, count, 0; the index of 56 bytes an entry; the data in order.
std::vector<uint8_t> pack_bytes(const std::vector<PackEntry>& entries, uint32_t version = 1, const char* magic = "BFHD",
                                uint32_t count_field = UINT32_MAX) {
  std::vector<uint8_t> out(magic, magic + 4);
  put32(out, version);
  put32(out, count_field == UINT32_MAX ? uint32_t(entries.size()) : count_field);
  put32(out, 0);
  uint64_t at = 16 + uint64_t(entries.size()) * 56;
  for (const PackEntry& e : entries) {
    put64(out, e.key);
    for (uint32_t v : {e.format, e.width, e.height, e.hd_width, e.hd_height, e.mips, e.bc, 0u}) put32(out, v);
    put64(out, at);
    put64(out, e.size_field == UINT64_MAX ? e.data.size() : e.size_field);
    at += e.data.size();
  }
  for (const PackEntry& e : entries) out.insert(out.end(), e.data.begin(), e.data.end());
  return out;
}

std::string write_pack(const std::string& name, const std::vector<uint8_t>& bytes) {
  const std::string path = g_dir + "/" + name;
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  return path;
}

// The bytes of a level chain as the pack holds it: RGBA8 rows (bc 0) or rows of blocks of 8 (bc 1) or 16 (bc 3).
size_t level_bytes(uint32_t bc, uint32_t w, uint32_t h) {
  if (bc == 0) return size_t(w) * h * 4;
  return size_t((w + 3) / 4) * ((h + 3) / 4) * (bc == 1 ? 8 : 16);
}
std::vector<uint8_t> chain_data(uint32_t bc, uint32_t hw, uint32_t hh, uint32_t mips, uint8_t seed) {
  std::vector<uint8_t> out;
  for (uint32_t m = 0; m < mips; ++m) {
    const size_t n = level_bytes(bc, std::max(1u, hw >> m), std::max(1u, hh >> m));
    for (size_t i = 0; i < n; ++i) out.push_back(uint8_t(seed + m * 17 + i * 13));
  }
  return out;
}

// ---- the made up layer ----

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
    const VkImageView view = reinterpret_cast<VkImageView>(uintptr_t(next++) * 16);
    made[view] = Made{format, width, height, levels};
    ++makes;
    return view;
  }
  void free(VkImageView view, uint64_t) override {
    check(made.count(view) == 1, "a view freed that was made and not freed");
    made.erase(view);
  }
  uint64_t mark() override { return 0; }
  bool block_compression() const override { return bc; }

  bool bc = true;
  uint64_t next = 1, makes = 0;
  std::map<VkImageView, Made> made;
  std::vector<uint32_t> reloads;
};

// ---- what the made up patcher and upscalers answer, and the inputs ----

struct State {
  TextureInputs in;
  HdPack* pack = nullptr;
  uint32_t pack_calls = 0;
  int answer = 1;  // the patcher at scale 1: 0 no, 1 yes with w x h x 4 bytes
  struct Call {
    uint32_t scale;
    bool again;
    std::vector<uint8_t> hd;  // the first 16 bytes of the HD base it was given
  };
  std::vector<Call> calls;
  uint32_t rgba_calls = 0, image_calls = 0;
  uint32_t variant = 0;
  std::vector<uint32_t> variants;
  uint32_t generation = 0;
  double time = 0;
} g;

TextureInputs inputs() { return g.in; }
HdPack* pack_fn() {
  ++g.pack_calls;
  return g.pack;
}
bool patch_fn(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, bool again, uint32_t scale,
              const uint8_t* hd) {
  State::Call c{scale, again, {}};
  if (hd) c.hd.assign(hd, hd + 16);
  g.calls.push_back(c);
  if (!g.answer) return false;
  rgba.resize(size_t(w) * scale * h * scale * 4);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(guest[i % 64] + i * 3 + scale + g.variant * 41);
  return true;
}
bool rgba_fn(uint32_t w, uint32_t h, const uint8_t* guest, std::vector<uint8_t>& rgba, uint32_t& scale) {
  ++g.rgba_calls;
  scale = 2;
  rgba.resize(size_t(w) * h * 16);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(guest[i % 32] + i);
  return true;
}
bool image_fn(uint32_t w, uint32_t h, uint32_t, bool, const uint8_t* guest, std::vector<uint8_t>& rgba,
              uint32_t& scale) {
  ++g.image_calls;
  scale = 2;
  rgba.resize(size_t(w) * h * 16);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(guest[i % 32] + 7 * i);
  return true;
}
uint32_t variants_fn(std::vector<uint32_t>* out) {
  if (out) *out = g.variants;
  return g.generation;
}
void set_variant_fn(uint32_t v) { g.variant = v; }
double clock_fn() { return g.time; }

void reset(HdPack* pack) {
  g = State{};
  g.pack = pack;
  g.in.hd_textures = true;
  g.in.hd_pack = &pack_fn;
}

// One texture: its key, its guest data, and a load of its base.
struct Tex {
  bf::resources::TextureKey key{};
  std::vector<uint8_t> guest;
  bf::render::draw::HostTexture texture;
  std::vector<bf::resources::LoadedLevel> levels;
  Tex(uint32_t page, uint32_t format, uint32_t w, uint32_t h, size_t guest_bytes, uint8_t seed) {
    key.valid = true;
    key.base_page = page;
    key.dimension = bf::resources::Dimension::k2DOrStacked;
    key.width = w;
    key.height = h;
    key.depth_or_array_size = 1;
    key.format = bf::resources::Format(format);
    guest.resize(guest_bytes);
    for (size_t i = 0; i < guest.size(); ++i) guest[i] = uint8_t(seed * 29 + i * 7 + (i >> 9));
    texture.key = key;
  }
  // The pack's key of this texture as NativeXRenderer makes it (HdView, HdContentKey), with the SDK's XXH3.
  uint64_t pack_key() const {
    const size_t hashed = std::min<size_t>(guest.size(), 65536);
    return XXH3_64bits(guest.data(), hashed) ^ (uint64_t(uint32_t(key.format)) << 56) ^ (uint64_t(key.width) << 32) ^
           (uint64_t(key.height) << 16);
  }
  VkImageView view = VK_NULL_HANDLE;  // the view the last load left (HostTexture's replacement)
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
    l.view = view;
    hook.load(l);
    view = l.view;
    return l.view;
  }
};

// ---- the cases ----

void test_reader() {
  // XXH3 of nothing (the xxHash project's value): the SDK's copy is the function the pack's keys need.
  check(XXH3_64bits("", 0) == 0x2D06800538D394C2ull, "xxh3: the value of no bytes");
  std::vector<uint8_t> data(70000);
  for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 11 + (i >> 8));
  check(hd_pack_key(data.data(), 65536, 18, 256, 128) ==
            (XXH3_64bits(data.data(), 65536) ^ (uint64_t(18) << 56) ^ (uint64_t(256) << 32) ^ (uint64_t(128) << 16)),
        "key: XXH3 xor format << 56, width << 32, height << 16");

  HdPack none;
  check(!none.open(g_dir + "/no_such_pack.bin"), "open: no file");
  const std::vector<PackEntry> one = {{1, 6, 4, 4, 8, 8, 1, 0, std::vector<uint8_t>(256, 1)}};
  HdPack magic, version, many, shortf;
  check(!magic.open(write_pack("magic.bin", pack_bytes(one, 1, "BFHE"))), "open: another magic");
  check(!version.open(write_pack("version.bin", pack_bytes(one, 2))), "open: version 2");
  check(!many.open(write_pack("many.bin", pack_bytes(one, 1, "BFHD", 1000001))), "open: a count over 1,000,000");
  std::vector<uint8_t> cut = pack_bytes(one);
  cut.resize(16 + 40);
  check(!shortf.open(write_pack("short.bin", cut)), "open: the index cut short");

  // Entries left out by their sizes; the others found and read.
  std::vector<PackEntry> es;
  auto add = [&](uint64_t key, uint32_t hw, uint32_t hh, uint32_t mips, uint64_t size_field) {
    PackEntry e{key, 6, 4, 4, hw, hh, mips, 0, std::vector<uint8_t>(64, uint8_t(key)), size_field};
    es.push_back(e);
  };
  add(10, 8, 8, 1, UINT64_MAX);          // kept
  add(11, 0, 8, 1, UINT64_MAX);          // HD width 0
  add(12, 8, 0, 1, UINT64_MAX);          // HD height 0
  add(13, 16385, 8, 1, UINT64_MAX);      // too wide
  add(14, 8, 16385, 1, UINT64_MAX);      // too high
  add(15, 8, 8, 0, UINT64_MAX);          // no levels
  add(16, 8, 8, 17, UINT64_MAX);         // 17 levels
  add(17, 16384, 16384, 16, UINT64_MAX); // the largest kept
  add(18, 8, 8, 1, (uint64_t(1) << 30) + 1);  // over 1 GB
  add(19, 8, 8, 1, 1 << 30);             // 1 GB, kept
  add(30, 8, 8, 1, 100000);              // kept; its read fails: the file is shorter
  HdPack p;
  check(p.open(write_pack("sizes.bin", pack_bytes(es))), "open: a pack");
  check(p.count() == 4, "open: only the entries of sizes a pack can hold");
  check(p.find(10) && !p.find(11) && !p.find(12) && !p.find(13) && !p.find(14) && !p.find(15) && !p.find(16) &&
            p.find(17) && !p.find(18) && p.find(19) && p.find(30) && !p.find(99),
        "find: by the key");
  std::vector<uint8_t> out;
  check((p.find(10) && p.read(*p.find(10), out)) && out == es[0].data, "read: the entry's bytes");
  check((p.find(17) && p.read(*p.find(17), out)) && out == es[7].data, "read: after another read");
  check(!(p.find(30) && p.read(*p.find(30), out)), "read: past the end of the file fails");
  check((p.find(10) && p.read(*p.find(10), out)) && out == es[0].data, "read: works again after a failed read");

  // HdEntryFor.
  std::vector<PackEntry> fs = {
      {20, 6, 16, 8, 32, 16, 1, 0, {}}, {21, 6, 16, 8, 32, 16, 1, 1, {}}, {22, 6, 16, 8, 16, 8, 1, 0, {}},
      {23, 6, 16, 8, 144, 72, 1, 0, {}}, {24, 6, 16, 8, 40, 20, 1, 0, {}}, {25, 6, 16, 8, 32, 24, 1, 0, {}},
      {26, 6, 16, 8, 128, 64, 1, 0, {}}, {27, 6, 8, 8, 32, 16, 1, 0, {}}};
  HdPack q;
  check(q.open(write_pack("for.bin", pack_bytes(fs))), "open: the HdEntryFor pack");
  check(hd_entry_for(&q, 20, 16, 8) == q.find(20), "for: RGBA8 at 2 times");
  check(!hd_entry_for(&q, 21, 16, 8), "for: not a BC entry");
  check(!hd_entry_for(&q, 22, 16, 8), "for: not at 1 time");
  check(!hd_entry_for(&q, 23, 16, 8), "for: not at 9 times");
  check(!hd_entry_for(&q, 24, 16, 8), "for: not at 2.5 times");
  check(!hd_entry_for(&q, 25, 16, 8), "for: the height at the same scale");
  check(hd_entry_for(&q, 26, 16, 8) == q.find(26), "for: at 8 times");
  check(!hd_entry_for(&q, 27, 16, 8), "for: the texture's own size");
  check(!hd_entry_for(nullptr, 20, 16, 8) && !hd_entry_for(&q, 99, 16, 8), "for: no pack, no entry");
}

void test_view() {
  // The textures and the pack's pictures of them.
  Tex rgba(0x100, 6, 64, 32, 64 * 32 * 4, 1);          // 8 KB: looked for
  Tex rgba_same(0x101, 6, 64, 32, 64 * 32 * 4, 1);     // the same data at another address
  Tex dxt1(0x102, 18, 128, 128, 128 * 128 / 2, 2);     // 8 KB
  Tex dxt5(0x103, 20, 64, 64, 64 * 64, 3);             // 4 KB
  Tex big(0x104, 6, 256, 256, 256 * 256 * 4, 4);       // 256 KB: the key reads 64 KB
  Tex big_tail(0x105, 6, 256, 256, 256 * 256 * 4, 4);  // the same first 64 KB, another tail
  big_tail.guest[100000] ^= 0x5A;
  Tex small(0x106, 6, 16, 16, 16 * 16 * 4, 5);         // 1 KB: not looked for
  Tex font(0x107, 2, 128, 64, 128 * 64, 6);            // k_8: not a pack format
  Tex stack(0x108, 6, 64, 32, 64 * 32 * 4, 7);         // two slices
  stack.key.depth_or_array_size = 2;
  stack.texture.key = stack.key;
  Tex missing(0x109, 6, 64, 32, 64 * 32 * 4, 8);       // not in the pack
  Tex wrong(0x10A, 6, 64, 32, 64 * 32 * 4, 9);         // its entry of another size
  Tex levels15(0x10B, 6, 64, 32, 64 * 32 * 4, 10);     // its entry of 15 levels
  Tex cut(0x10C, 6, 64, 32, 64 * 32 * 4, 11);          // its entry's data too short for its levels
  Tex dxt23(0x10D, 19, 64, 64, 64 * 64, 12);           // k_DXT2_3 with a BC3 entry

  std::vector<PackEntry> es;
  es.push_back({rgba.pack_key(), 6, 64, 32, 128, 64, 2, 0, chain_data(0, 128, 64, 2, 1)});
  es.push_back({dxt1.pack_key(), 18, 128, 128, 256, 256, 3, 1, chain_data(1, 256, 256, 3, 2)});
  es.push_back({dxt5.pack_key(), 20, 64, 64, 128, 128, 8, 3, chain_data(3, 128, 128, 8, 3)});
  es.push_back({big.pack_key(), 6, 256, 256, 512, 512, 1, 0, chain_data(0, 512, 512, 1, 4)});
  es.push_back({small.pack_key(), 6, 16, 16, 32, 32, 1, 0, chain_data(0, 32, 32, 1, 5)});
  es.push_back({font.pack_key(), 2, 128, 64, 256, 128, 1, 0, chain_data(0, 256, 128, 1, 6)});
  es.push_back({stack.pack_key(), 6, 64, 32, 128, 64, 1, 0, chain_data(0, 128, 64, 1, 7)});
  es.push_back({wrong.pack_key(), 6, 64, 64, 128, 128, 1, 0, chain_data(0, 128, 128, 1, 9)});
  es.push_back({levels15.pack_key(), 6, 64, 32, 128, 64, 15, 0, chain_data(0, 128, 64, 15, 10)});
  std::vector<uint8_t> short_data = chain_data(0, 128, 64, 2, 11);
  short_data.resize(short_data.size() - 1);
  es.push_back({cut.pack_key(), 6, 64, 32, 128, 64, 2, 0, short_data});
  es.push_back({dxt23.pack_key(), 19, 64, 64, 128, 128, 1, 3, chain_data(3, 128, 128, 1, 13)});
  HdPack pack;
  check(pack.open(write_pack("view.bin", pack_bytes(es))), "view: the pack");

  // The setting off: no picture, the pack never asked for (HdView returns before HdPackOpen).
  {
    reset(&pack);
    g.in.hd_textures = false;
    FakeHost host;
    TexturePatcher hook(&inputs, &host);
    check(rgba.load(hook, false) == VK_NULL_HANDLE && g.pack_calls == 0 && host.makes == 0,
          "view: nothing with native_x_renderer_hd_textures off");
  }
  // No pack read: nothing.
  {
    reset(nullptr);
    FakeHost host;
    TexturePatcher hook(&inputs, &host);
    check(rgba.load(hook, false) == VK_NULL_HANDLE && host.makes == 0, "view: nothing without a pack");
  }
  reset(&pack);
  FakeHost host;
  {
    TexturePatcher hook(&inputs, &host);
    // RGBA8: the levels as the pack holds them, bytes 0 and 2 swapped; drawn (not the upscaler's: the setting's).
    g.in.upscaled_on = false;
    const VkImageView v = rgba.load(hook, false);
    check(v != VK_NULL_HANDLE && hook.stats().pack_views == 1 && !hook.hd_own(rgba.key), "view: the RGBA8 picture");
    if (v) {
      const Made& m = host.made[v];
      std::vector<uint8_t> want = es[0].data;
      for (size_t i = 0; i + 3 < want.size(); i += 4) std::swap(want[i], want[i + 2]);
      check(m.format == VK_FORMAT_R8G8B8A8_UNORM && m.width == 128 && m.height == 64 && m.levels.size() == 2 &&
                m.levels[0].size() == 128 * 64 * 4 && m.levels[1].size() == 64 * 32 * 4,
            "view: RGBA8, its two levels");
      std::vector<uint8_t> got;
      for (const auto& l : m.levels) got.insert(got.end(), l.begin(), l.end());
      check(got == want, "view: the bytes swapped (B, G, R, A)");
    }
    g.in.upscaled_on = true;
    // The same data elsewhere: the same picture, kept by its key.
    check(rgba_same.load(hook, false) == v && hook.stats().pack_views == 1, "view: kept for its data");
    // BC1 and BC3: blocks as they are.
    const VkImageView d1 = dxt1.load(hook, false);
    check(d1 != VK_NULL_HANDLE && host.made[d1].format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK && host.made[d1].width == 256 &&
              host.made[d1].levels.size() == 3 && host.made[d1].levels[0].size() == 64 * 64 * 8 &&
              host.made[d1].levels[1].size() == 32 * 32 * 8 && host.made[d1].levels[2].size() == 16 * 16 * 8,
          "view: BC1, its levels in blocks of 8 bytes");
    if (d1) {
      std::vector<uint8_t> got;
      for (const auto& l : host.made[d1].levels) got.insert(got.end(), l.begin(), l.end());
      check(got == es[1].data, "view: BC1's bytes unchanged");
    }
    const VkImageView d5 = dxt5.load(hook, false);
    check(d5 != VK_NULL_HANDLE && host.made[d5].format == VK_FORMAT_BC3_UNORM_BLOCK &&
              host.made[d5].levels.size() == 8 && host.made[d5].levels[0].size() == 32 * 32 * 16 &&
              host.made[d5].levels[5].size() == 16 && host.made[d5].levels[7].size() == 16,
          "view: BC3, eight levels, the small ones one block");
    const VkImageView d23 = dxt23.load(hook, false);
    check(d23 != VK_NULL_HANDLE && host.made[d23].format == VK_FORMAT_BC3_UNORM_BLOCK, "view: k_DXT2_3 with BC3");
    // The key reads the first 64 KB only.
    const VkImageView b = big.load(hook, false);
    check(b != VK_NULL_HANDLE && big_tail.load(hook, false) == b, "view: the key reads the first 64 KB");
    // Not looked for: under 4096 bytes, k_8, two slices.
    const uint64_t misses = hook.stats().pack_misses, made = host.makes;
    check(small.load(hook, false) == VK_NULL_HANDLE && font.load(hook, false) == VK_NULL_HANDLE &&
              stack.load(hook, false) == VK_NULL_HANDLE && hook.stats().pack_misses == misses && host.makes == made,
          "view: not looked for (size, format, slices)");
    // Not in the pack: one miss, kept as no.
    check(missing.load(hook, false) == VK_NULL_HANDLE && hook.stats().pack_misses == misses + 1, "view: a miss");
    check(missing.load(hook, false) == VK_NULL_HANDLE && hook.stats().pack_misses == misses + 1,
          "view: a miss looked for once");
    // Entries not usable: another size, 15 levels, data too short.
    check(wrong.load(hook, false) == VK_NULL_HANDLE && levels15.load(hook, false) == VK_NULL_HANDLE &&
              cut.load(hook, false) == VK_NULL_HANDLE && hook.stats().pack_unfit == 3 && host.makes == made,
          "view: entries not usable (size, levels, data)");
  }
  check(host.made.empty(), "view: every picture freed with the hook");

  // A device without the BC formats: no BC picture, RGBA8 still.
  {
    reset(&pack);
    FakeHost nobc;
    nobc.bc = false;
    TexturePatcher hook(&inputs, &nobc);
    check(dxt1.load(hook, false) == VK_NULL_HANDLE && hook.stats().pack_unfit == 1, "view: no BC on the device");
    check(rgba.load(hook, false) != VK_NULL_HANDLE, "view: RGBA8 without BC");
  }

  // The upscalers first (HdView): the image upscaler's copy, its own; the pack not asked.
  {
    reset(&pack);
    g.in.upscaler_image = &image_fn;
    FakeHost h2;
    TexturePatcher hook(&inputs, &h2);
    const VkImageView v = rgba.load(hook, false);
    check(v != VK_NULL_HANDLE && hook.hd_own(rgba.key) && g.image_calls == 1 && hook.stats().pack_views == 0 &&
              hook.stats().pack_misses == 0,
          "view: the upscaler's copy before the pack's");
    // Not drawn now (native_x_renderer_upscale_when_shown): put off, and the pack's picture meanwhile.
    g.in.upscale_when_shown = true;
    g.in.upscaled_on = false;
    const VkImageView p = dxt5.load(hook, false);
    check(p != VK_NULL_HANDLE && hook.deferred(dxt5.key) && !hook.hd_own(dxt5.key) && hook.stats().pack_views == 1,
          "view: put off for the upscaler, the pack's drawn meanwhile");
  }

  // The setting read at each request: a texture with a pack's picture loads again when it changes, and keeps it.
  {
    reset(&pack);
    FakeHost h3;
    TexturePatcher hook(&inputs, &h3);
    hook.request();
    const VkImageView v = rgba.load(hook, false);
    check(v != VK_NULL_HANDLE, "gate: drawn");
    g.in.hd_textures = false;
    hook.request();
    check(h3.reloads == std::vector<uint32_t>{0x100} && hook.stats().pack_reloads == 1, "gate: off, loads again");
    h3.reloads.clear();
    check(rgba.load(hook, true) == VK_NULL_HANDLE && hook.stats().gate_only == 1 && hook.hd_view(rgba.key) == v,
          "gate: off, not drawn, the picture kept");
    hook.request();
    check(h3.reloads.empty(), "gate: no change, no load");
    g.in.hd_textures = true;
    hook.request();
    check(h3.reloads == std::vector<uint32_t>{0x100}, "gate: on, loads again");
    h3.reloads.clear();
    const uint64_t made = h3.makes;
    check(rgba.load(hook, true) == v && h3.makes == made && hook.stats().gate_only == 2, "gate: on, drawn again");
    // Its data changed meanwhile (a load not `again`): a load as any other.
    g.in.hd_textures = false;
    hook.request();
    h3.reloads.clear();
    check(rgba.load(hook, false) == VK_NULL_HANDLE && hook.stats().gate_only == 2 && !hook.hd_view(rgba.key),
          "gate: data changed, looked for again with the setting off");
    // A texture loaded while off has none (HdView returns null), and gets none at the change.
    g.in.hd_textures = true;
    hook.request();
    check(h3.reloads.empty(), "gate: a texture without a picture is not loaded again");
  }
}

void test_patch_hd() {
  // The patcher's atlas (format 6, 64 x 32) with a pack picture at 2 times; another at 4 times for the cache's key.
  Tex atlas(0x200, 6, 64, 32, 64 * 32 * 4, 21);
  Tex other(0x201, 6, 64, 32, 64 * 32 * 4, 22);  // its entry BC1: not for the patcher
  Tex plain(0x202, 6, 64, 32, 64 * 32 * 4, 23);  // not in the pack
  std::vector<PackEntry> es;
  es.push_back({atlas.pack_key(), 6, 64, 32, 128, 64, 1, 0, chain_data(0, 128, 64, 1, 31)});
  es.push_back({other.pack_key(), 6, 64, 32, 128, 64, 1, 1, chain_data(1, 128, 64, 1, 32)});
  HdPack pack;
  check(pack.open(write_pack("patch.bin", pack_bytes(es))), "patch: the pack");

  reset(&pack);
  g.in.patcher = &patch_fn;
  g.in.upscaler_rgba = &rgba_fn;
  FakeHost host;
  {
    TexturePatcher hook(&inputs, &host);
    g.in.upscaled_on = false;  // a pack's is drawn whatever SetUpscaledTextures says
    const VkImageView v = atlas.load(hook, false);
    check(g.calls.size() == 2 && g.calls[0].scale == 1 && g.calls[1].scale == 2, "patch: the patcher at 1, then at 2");
    check(g.calls.size() == 2 && g.calls[1].hd == std::vector<uint8_t>(es[0].data.begin(), es[0].data.begin() + 16),
          "patch: its HD base the pack's bytes as read (not swapped)");
    check(g.rgba_calls == 0, "patch: the pack's picture before the upscaler's");
    check(v != VK_NULL_HANDLE && !hook.hd_own(atlas.key) && hook.stats().pack_patched == 1 && hook.cached() == 1,
          "patch: drawn, not its own, kept in the cache");
    if (v) {
      const Made& m = host.made[v];
      check(m.format == VK_FORMAT_R8G8B8A8_UNORM && m.width == 128 && m.height == 64 && m.levels.size() == 8,
            "patch: RGBA8 with every level (MakeHdLevels)");
    }
    // Offered again (D160) with the same pictures: put back from the cache.
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    g.calls.clear();
    check(atlas.load(hook, true) == v && hook.stats().hd_reused == 1 && g.calls.size() == 1,
          "patch: the same picture put back (the PACK key)");
    // The setting off: the gate load writes the texels again and keeps the HD picture.
    g.in.hd_textures = false;
    hook.request();
    check(host.reloads == std::vector<uint32_t>{0x200}, "patch: off, loads again");
    host.reloads.clear();
    g.calls.clear();
    check(atlas.load(hook, true) == VK_NULL_HANDLE && g.calls.size() == 1 && g.calls[0].scale == 1 &&
              hook.hd_view(atlas.key) == v && hook.stats().written >= 3,
          "patch: off, the patcher's pictures written again, its HD picture kept, not drawn");
    // Offered again while off: no pack, so the upscaler's (its own, drawn while SetUpscaledTextures is on).
    g.in.upscaled_on = true;
    hook.request();  // SetUpscaledTextures changed: textures with an upscaled view load again (none)
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    g.calls.clear();
    const VkImageView u = atlas.load(hook, true);
    check(u != VK_NULL_HANDLE && u != v && hook.hd_own(atlas.key) && g.rgba_calls == 1, "patch: off, the upscaler's");
    // A BC entry is not for the patcher: the upscaler's.
    g.in.hd_textures = true;
    hook.request();
    const VkImageView o = other.load(hook, false);
    check(o != VK_NULL_HANDLE && hook.hd_own(other.key) && g.rgba_calls == 2, "patch: a BC entry, the upscaler's");
    // No upscaler and not in the pack: nothing.
    g.in.upscaler_rgba = nullptr;
    check(plain.load(hook, false) == VK_NULL_HANDLE && hook.hd_view(plain.key) == VK_NULL_HANDLE,
          "patch: no pack picture and no upscaler");
    // No upscaler, in the pack: the pack's.
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    check(atlas.load(hook, true) == v && hook.stats().hd_reused == 2, "patch: the pack's put back without an upscaler");
    // The setting changes (off, then on) and RepatchTextures is called with new pictures before the texture's next
    // load: that load is a whole one, so its HD picture is made for the new pictures.
    g.variant = 9;
    g.in.hd_textures = false;
    hook.request();
    g.in.hd_textures = true;
    hook.request();
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    g.calls.clear();
    const uint64_t pack_patched = hook.stats().pack_patched;
    const VkImageView n = atlas.load(hook, true);
    check(g.calls.size() == 2 && n != VK_NULL_HANDLE && n != v && hook.stats().pack_patched == pack_patched + 1,
          "patch: a RepatchTextures beside the setting's change makes the HD picture again");
    g.variant = 0;
  }
  check(host.made.empty(), "patch: every picture freed with the hook");
}

void test_prepare() {
  // PrepareTexturePictures with the pack and no upscaler: started, the pictures drawn into the pack's.
  Tex atlas(0x300, 6, 64, 32, 64 * 32 * 4, 41);
  std::vector<PackEntry> es;
  es.push_back({atlas.pack_key(), 6, 64, 32, 192, 96, 1, 0, chain_data(0, 192, 96, 1, 51)});
  HdPack pack;
  check(pack.open(write_pack("prepare.bin", pack_bytes(es))), "prepare: the pack");
  reset(&pack);
  g.in.patcher = &patch_fn;
  g.in.variants = &variants_fn;
  g.in.set_variant = &set_variant_fn;
  g.in.clock = &clock_fn;
  g.variants = {3, 5};
  g.generation = 1;
  FakeHost host;
  {
    TexturePatcher hook(&inputs, &host);
    const VkImageView v = atlas.load(hook, false);
    check(v != VK_NULL_HANDLE && !hook.hd_own(atlas.key) && hook.cached() == 1, "prepare: the pack's at the load");
    g.time = 1.0;
    g.calls.clear();
    hook.request();
    check(hook.stats().prepare_starts == 1, "prepare: started with the pack alone");
    hook.wait_prepared();
    check(hook.prepared_made() == 2 && g.calls.size() == 4, "prepare: each variant at 1 and at 3");
    bool based = g.calls.size() == 4;
    for (const auto& c : g.calls)
      if (c.scale == 3 && c.hd != std::vector<uint8_t>(es[0].data.begin(), es[0].data.begin() + 16)) based = false;
    check(based, "prepare: drawn into the pack's picture");
    hook.request();
    g.time = 1.01;
    hook.request();
    check(hook.stats().prepared_uploads == 2 && hook.cached() == 3, "prepare: uploaded into the cache");
    // The game moves to state 3: its picture from the cache, not its own (drawn by the setting).
    g.variant = 3;
    ++g.in.repatch_count;
    hook.request();
    host.reloads.clear();
    const VkImageView v3 = atlas.load(hook, true);
    check(v3 != VK_NULL_HANDLE && v3 != v && !hook.hd_own(atlas.key) && hook.stats().hd_reused == 1,
          "prepare: state 3's picture made ahead, a pack's");
    g.variant = 0;
    // The setting off and no upscaler: not started.
    g.in.hd_textures = false;
    g.generation = 2;
    g.time = 3.0;
    hook.request();
    check(hook.stats().prepare_starts == 1, "prepare: not without the pack or the upscaler");
  }
  check(host.made.empty(), "prepare: every picture freed with the hook");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: bf_render_hdpack_test <scratch folder>\n");
    return 2;
  }
  g_dir = argv[1];
  test_reader();
  test_view();
  test_patch_hd();
  test_prepare();
  std::printf("hdpack: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
