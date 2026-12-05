// Ground paint (ground_paint.h): the Dirt and Grass brushes on a made up terrain laid out as the game's files are
// (patch mix names, 128 x 128 patch records of four u16 mask tiles, the patches' mix map, the mask atlas), and trails
// laid as road decals.
// Build (no game, no SDK):
//   clang++ -std=c++20 -O1 -I bf/src bf/tests/ground_paint_tests.cpp bf/src/ground_paint.cpp -o ground_paint_tests
#include "ground_paint.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace bf1943;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) std::printf("FAIL %s\n", what), ++failures;
}
void Be32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  b[at] = uint8_t(v >> 24), b[at + 1] = uint8_t(v >> 16), b[at + 2] = uint8_t(v >> 8), b[at + 3] = uint8_t(v);
}
constexpr int kRecords = 21845, kSide = 128;

// An atlas `height` pixels high, every pixel `value` (every DXT5 block alike, so the tiling does not matter).
std::vector<uint8_t> Atlas(int height, int value) {
  std::vector<uint8_t> a(0x5C + size_t(1024) * height / 2, 0);
  Be32(a, 16, 1024), Be32(a, 20, uint32_t(height)), Be32(a, 32, uint32_t(1024 * height / 2));
  for (size_t at = 0x5C; at + 8 <= a.size(); at += 8) a[at] = 0, a[at + 1] = uint8_t(value);  // a1 0, a0 value
  return a;
}

// A terrain's Visual.res: the mixes' names, the records' head and records, the mix map (every patch mix 0).
struct Terrain {
  std::vector<uint8_t> v;
  size_t rec = 0, map = 0;
  void Mix(int px, int pz, int mix) { v[map + size_t(pz) * kSide + px] = uint8_t(mix); }
  void Tile(int px, int pz, int slot, int tile) {
    const size_t at = rec + size_t(pz * kSide + px) * 8 + size_t(slot) * 2;
    v[at] = uint8_t(tile >> 8), v[at + 1] = uint8_t(tile);
  }
  void Block(int bx, int bz, int mix, int slot0) {
    for (int q = 0; q < 16; ++q) Mix(bx * 4 + q % 4, bz * 4 + q / 4, mix), Tile(bx * 4 + q % 4, bz * 4 + q / 4, 0, slot0);
  }
};
Terrain MakeTerrain(int rows, const std::vector<std::string>& mixes) {
  Terrain t;
  for (const std::string& m : mixes) {
    const std::string s = "Terrains/T/T/PatchMaskShaders/" + m;
    t.v.insert(t.v.end(), s.begin(), s.end()), t.v.push_back(0);
  }
  while (t.v.size() % 4) t.v.push_back(0);
  const size_t head = t.v.size();
  t.v.resize(head + 20 + size_t(kRecords) * 8 + 21848 + 4 + 16384 + 64, 0);
  Be32(t.v, head, 66), Be32(t.v, head + 4, 1), Be32(t.v, head + 8, 15), Be32(t.v, head + 12, uint32_t(rows));
  Be32(t.v, head + 16, 128);
  t.rec = head + 20;
  const size_t tail = t.rec + size_t(kRecords) * 8;
  Be32(t.v, tail + 21848, 128);
  t.map = tail + 21852;
  return t;
}
maps::GroundPaint Dab(const char* layer, double x, double z, double r, double hard) {
  maps::GroundPaint p;
  p.layer = layer, p.pos = {x, z}, p.radius = r, p.hardness = hard;
  return p;
}
// The mask of `layer` under world point (x, z) on the box -1024..1024 (16 m patches, a metre a pixel); -1: no tile.
int MaskAt(std::vector<uint8_t>& atlas, const Terrain& t, const char* layer, double x, double z, int* mix = nullptr) {
  const int px = int(std::floor((x + 1024) / 16)), pz = int(std::floor((z + 1024) / 16));
  int tile = 0, m = 0;
  if (!ground_paint::PatchTile(t.v, px, pz, layer, tile, m)) return -2;
  if (mix) *mix = m;
  if (!tile) return -1;
  const int bx = px / 4, bz = pz / 4;
  return ground_paint::MaskPixel(atlas, (tile % 15) * 66 + 1 + int(std::floor(x + 1024 - bx * 64)),
                                 (tile / 15) * 66 + 1 + int(std::floor(z + 1024 - bz * 64)));
}
// Wake like: dirt yard and sand masked, grass not. Mixes 2 and 3 hold dirt yard tiles somewhere (so the slots are
// known); everything else grey.
Terrain WakeLike(int rows) {
  Terrain t = MakeTerrain(rows, {"T_Grey", "T_Grey_T_Grass_T_Destr", "T_Grey_T_Grass_T_DirtYard_T_Destr", "T_Grey_T_DirtYard",
                                 "T_Grey_T_Grass_T_Sand_T_Destr"});
  t.Block(2, 2, 2, 2), t.Block(3, 2, 3, 3), t.Block(4, 2, 4, 4), t.Block(5, 2, 1, 0);
  return t;
}
}  // namespace

int main() {
  // Strength: full in the core, none at the radius, half way between smooth.
  {
    const auto d = Dab("dirt", 0, 0, 10, 0.5);
    Check(ground_paint::Strength(d, 0) == 1 && ground_paint::Strength(d, 5) == 1, "strength: the core");
    Check(ground_paint::Strength(d, 10) == 0 && ground_paint::Strength(d, 20) == 0, "strength: the edge");
    Check(std::abs(ground_paint::Strength(d, 7.5) - 0.5) < 1e-9, "strength: half way");
  }
  // Not a terrain: left alone.
  {
    std::vector<uint8_t> a = Atlas(1024, 0), v(1000, 0);
    const auto r = ground_paint::Paint(a, v, {Dab("dirt", 0, 0, 5, 0.5)}, -1024, -1024, 1024, 1024);
    Check(!r.ok, "no patch records: refused");
  }
  for (int rows : {15, 7}) {
    const int height = rows == 15 ? 1024 : 512;
    // Grass patches without a dirt slot (mix 1): left as they are (no mix switching), counted.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 1, 0);
      const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      int mix = -1;
      Check(r.ok && r.blocks == 0 && r.patches_without >= 1, "dirt on grass without a dirt slot: left, counted");
      Check(r.layers == "dirt yard", "Wake like: dirt works the dirt yard");
      Check(MaskAt(a, t, "dirtyard", 32.5, 32.5, &mix) == -1 && mix == 1, "dirt on grass: the patch keeps its mix");
    }
    // Patches with a dirt slot but none of it yet (mix 2, tile 0): dirt laid, grass takes it away again.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 2, 0);
      const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      int mix = -1;
      Check(r.ok && r.blocks == 1 && r.patches_without == 0, "dirt on a dirt slot: painted");
      Check(MaskAt(a, t, "dirtyard", 32.5, 32.5, &mix) >= 247 && mix == 2, "dirt on a dirt slot: dirt yard laid");
      Check(MaskAt(a, t, "dirtyard", 45.5, 45.5) <= 8, "dirt on a dirt slot: none beyond the radius");
      ground_paint::Paint(a, t.v, {Dab("grass", 32, 32, 3, 0.8)}, -1024, -1024, 1024, 1024);
      Check(MaskAt(a, t, "dirtyard", 32.5, 32.5) <= 8, "grass brush: the dirt taken away at the centre");
      Check(MaskAt(a, t, "dirtyard", 36.5, 32.5) >= 247, "grass brush: dirt left round it");
    }
    // A block already all dirt yard (mix 3) with a tile of its own: painted in place.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 3, 7);
      const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      int tile = 0, mix = 0;
      ground_paint::PatchTile(t.v, 66, 66, "dirtyard", tile, mix);
      Check(r.ok && r.blocks == 1 && tile == 7, "own tile: painted in place");
      Check(MaskAt(a, t, "dirtyard", 32.5, 32.5) >= 247, "own tile: dirt at the centre");
    }
    // Two blocks share a tile: the painted one gets a copy; the other keeps it, unpainted.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 3, 7), t.Block(20, 20, 3, 7);
      ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      int t1 = 0, t2 = 0, mix = 0;
      ground_paint::PatchTile(t.v, 66, 66, "dirtyard", t1, mix), ground_paint::PatchTile(t.v, 82, 82, "dirtyard", t2, mix);
      Check(t1 != 7 && t1 > 1 && t1 < 15 * rows && t2 == 7, "shared tile: a copy of its own");
      Check(MaskAt(a, t, "dirtyard", 288.5, 288.5) <= 8, "shared tile: the other block unpainted");
    }
    // Sand patches (mix 4: grass, sand) keep their sand tile when they take the mix with dirt yard added? The level has
    // no grey grass sand dirt yard destr mix: they are left without the paint.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 4, 9);
      const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      int tile = 0, mix = 0;
      ground_paint::PatchTile(t.v, 66, 66, "sand", tile, mix);
      Check(r.ok && r.patches_without >= 1 && mix == 4 && tile == 9, "no such mix: the patch left as it was");
    }
    // A named layer: sand painted on a sand patch (mix 4), at half strength; erased again; concrete (no mix masks it on
    // the sand patches' level? Wake like masks no concrete) counted as left out.
    {
      std::vector<uint8_t> a = Atlas(height, 0);
      Terrain t = WakeLike(rows);
      t.Block(16, 16, 4, 9);
      maps::GroundPaint d = Dab("sand", 32, 32, 6, 0.9);
      d.strength = 0.5;
      auto r = ground_paint::Paint(a, t.v, {d}, -1024, -1024, 1024, 1024);
      const int half = MaskAt(a, t, "sand", 32.5, 32.5);
      Check(r.ok && r.blocks == 1 && half >= 110 && half <= 145, "named layer: sand at half strength");
      Check(MaskAt(a, t, "dirtyard", 32.5, 32.5) == -1, "named layer: dirt yard untouched");
      d.strength = 1, d.erase = true;
      ground_paint::Paint(a, t.v, {d}, -1024, -1024, 1024, 1024);
      Check(MaskAt(a, t, "sand", 32.5, 32.5) <= 8, "named layer: erased");
      r = ground_paint::Paint(a, t.v, {Dab("concrete", 32, 32, 6, 0.9)}, -1024, -1024, 1024, 1024);
      Check(r.ok && r.dabs_without_layer == 1 && r.blocks == 0, "named layer the level lacks: left out");
    }
    // Coral like: grass masked, no dirt yard: dirt takes the grass away.
    {
      std::vector<uint8_t> a = Atlas(height, 255);
      Terrain t = MakeTerrain(rows, {"C_Grey", "C_Grey_C_Seafloor", "C_Grey_C_Grass_C_Seafloor", "C_Grey_C_Grass"});
      t.Block(2, 2, 2, 3), t.Block(4, 2, 3, 4), t.Block(16, 16, 2, 5);
      const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
      Check(r.ok && r.blocks == 1 && r.layers == "grass", "Coral like: dirt works the grass");
      Check(MaskAt(a, t, "grass", 32.5, 32.5) <= 8 && MaskAt(a, t, "grass", 45.5, 45.5) >= 247, "Coral like: grass taken away");
    }
  }
  // A half height atlas with every tile in use (and no two alike) grows full height for room.
  {
    std::vector<uint8_t> a = Atlas(512, 0);
    Terrain t = WakeLike(7);
    for (int k = 5; k < 105; ++k) t.Block(k % 30, 6 + k / 30, 3, k);  // dirt yard blocks, each its own tile
    t.Block(29, 12, 3, 1);
    t.Block(16, 16, 2, 0);
    const auto r = ground_paint::Paint(a, t.v, {Dab("dirt", 32, 32, 6, 0.8)}, -1024, -1024, 1024, 1024);
    int tile = 0, mix = 0;
    ground_paint::PatchTile(t.v, 66, 66, "dirtyard", tile, mix);
    Check(r.ok && r.blocks == 1 && (r.grown == 1 || r.merged > 0), "full atlas: room made");
    Check(MaskAt(a, t, "dirtyard", 32.5, 32.5) >= 247, "full atlas: painted");
    if (r.grown) Check(a.size() == 0x5C + 1024 * 1024 / 2 && tile >= 105, "full atlas: grown full height, a new tile");
  }
  // Trail decals: a made up decal list (one road record, one triangle) gets a trail record, its vertices and triangles.
  {
    std::vector<uint8_t> v;
    auto put = [&](uint32_t x) { v.push_back(uint8_t(x >> 24)), v.push_back(uint8_t(x >> 16)), v.push_back(uint8_t(x >> 8)), v.push_back(uint8_t(x)); };
    auto putf = [&](float f) { uint32_t u; std::memcpy(&u, &f, 4); put(u); };
    auto str = [&](const char* s) { v.insert(v.end(), s, s + std::strlen(s) + 1); };
    put(1), put(1);
    str("Terrains/T/Shaders/T_DirtRoad"), str("Terrains/T/Shaders/T_DirtRoad_Zonly"), str("Systems/Terrain/Surface/NullUgMask");
    put(0), put(1), putf(0), putf(0), putf(0), putf(10), putf(1000), putf(10), put(6);
    put(3), put(84), put(3);
    const float tri[3][2] = {{0, 0}, {0, 4}, {4, 0}};
    for (auto& p : tri) putf(p[0]), putf(5), putf(p[1]), putf(0), putf(0), put(0x3c003c00), put(0x3c003c00);
    put(0), put(1), put(2);
    put(0xABCDEF01);  // what follows the decals
    std::vector<maps::GroundPaint> dabs = {Dab("dirt", 0, 0, 2, 0.5), Dab("dirt", 2, 0, 2, 0.5), Dab("dirt", 4, 0, 2, 0.5),
                                           Dab("grass", 50, 50, 2, 0.5)};
    int added = 0;
    std::string why;
    const bool ok = ground_paint::AddTrailDecals(v, dabs, [](double, double) { return 7.0; }, added, why);
    auto get = [&](size_t at) { return uint32_t(v[at]) << 24 | uint32_t(v[at + 1]) << 16 | uint32_t(v[at + 2]) << 8 | v[at + 3]; };
    Check(ok && added > 0 && get(4) == 2, "trail decals: a record more");
    size_t at = 8;
    for (int r = 0; r < 2; ++r) {
      for (int k = 0; k < 3; ++k) at = size_t(std::find(v.begin() + long(at), v.end(), uint8_t(0)) - v.begin()) + 1;
      if (r == 1) Check(get(at) == 3 && get(at + 4) == uint32_t(added), "trail decals: the record's first index and count");
      at += 36;
    }
    const uint32_t nv = get(at), ni = get(at + 8);
    Check(get(at + 4) == nv * 28 && ni == 3 + uint32_t(added) * 3 && nv > 3, "trail decals: buffer counts");
    Check(get(v.size() - 4) == 0xABCDEF01, "trail decals: what follows kept");
    float y;
    const uint32_t yu = get(at + 12 + 3 * 28 + 4);
    std::memcpy(&y, &yu, 4);
    Check(std::abs(y - 7.05f) < 1e-4, "trail decals: laid on the ground");
    // A dab on its own: a disc of 16 triangles.
    std::vector<uint8_t> v2 = v;
    int disc = 0;
    Check(ground_paint::AddTrailDecals(v2, {Dab("dirt", 100, 100, 6, 0.5)}, [](double, double) { return 1.0; }, disc, why) &&
              disc == 16,
          "trail decals: a lone dab is a disc");
    std::vector<uint8_t> none = {0, 0, 0, 1, 0, 0, 0, 0};
    Check(!ground_paint::AddTrailDecals(none, dabs, [](double, double) { return 0.0; }, added, why), "no decals: refused");
  }
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
