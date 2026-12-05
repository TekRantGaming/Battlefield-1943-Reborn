// Ground paint (ground_paint.h): the grass layer's mask tiles repainted by the map's dabs.
#include "ground_paint.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

namespace bf1943::ground_paint {
namespace {

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// A 2D texture's Xbox 360 tiled block order (Xenos), for `bytes` per block, `width` blocks across.
size_t XenosTiled(int x, int y, int width, int bytes) {
  const int aligned = (width + 31) & ~31;
  const int lb = (bytes >> 2) + ((bytes >> 1) >> (bytes >> 2));
  const int macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (lb + 7);
  const int micro = ((x & 7) + ((y & 6) << 2)) << lb;
  const int off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
  return size_t((((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
                 (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >>
                lb);
}

constexpr size_t kAtlasData = 0x5C;
constexpr int kTile = 66, kCols = 15, kSide = 128, kBlocks = 32, kRecords = 21845;

struct Atlas {
  std::vector<uint8_t>* file = nullptr;
  int w = 0, h = 0;
  std::vector<uint8_t> px;
  size_t BlockAt(int bx, int by) const { return kAtlasData + XenosTiled(bx, by, w / 4, 8) * 8; }
  bool Load(std::vector<uint8_t>& f) {
    if (f.size() < kAtlasData) return false;
    file = &f;
    w = int(Be32(f.data() + 16)), h = int(Be32(f.data() + 20));
    if (w != 1024 || (h != 2048 && h != 1024 && h != 512) || f.size() < kAtlasData + size_t(w) * h / 2) return false;
    for (int by = 0; by < h / 4; ++by)
      for (int bx = 0; bx < w / 4; ++bx)
        if (BlockAt(bx, by) + 8 > f.size()) return false;
    px.assign(size_t(w) * h, 0);
    for (int by = 0; by < h / 4; ++by)
      for (int bx = 0; bx < w / 4; ++bx) {
        uint8_t b[8];
        std::memcpy(b, f.data() + BlockAt(bx, by), 8);
        for (int i = 0; i < 8; i += 2) std::swap(b[i], b[i + 1]);
        const int a0 = b[0], a1 = b[1];
        int pal[8] = {a0, a1};
        if (a0 > a1) {
          for (int k = 1; k <= 6; ++k) pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
        } else {
          for (int k = 1; k <= 4; ++k) pal[k + 1] = ((5 - k) * a0 + k * a1) / 5;
          pal[6] = 0, pal[7] = 255;
        }
        uint64_t bits = 0;
        for (int i = 0; i < 6; ++i) bits |= uint64_t(b[2 + i]) << (8 * i);
        for (int i = 0; i < 16; ++i) px[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4] = uint8_t(pal[(bits >> (3 * i)) & 7]);
      }
    return true;
  }
  void StoreBlock(int bx, int by) {
    int hi = 0, lo = 255;
    for (int i = 0; i < 16; ++i) {
      const int v = px[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4];
      hi = std::max(hi, v), lo = std::min(lo, v);
    }
    int a0 = hi, a1 = lo;
    if (a0 == a1) a0 < 255 ? ++a0 : --a1;  // a0 > a1: the eight level palette
    int pal[8] = {a0, a1};
    for (int k = 1; k <= 6; ++k) pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
    uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) {
      const int v = px[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4];
      int best = 0;
      for (int k = 1; k < 8; ++k)
        if (std::abs(pal[k] - v) < std::abs(pal[best] - v)) best = k;
      bits |= uint64_t(best) << (3 * i);
    }
    uint8_t b[8] = {uint8_t(a0), uint8_t(a1)};
    for (int i = 0; i < 6; ++i) b[2 + i] = uint8_t(bits >> (8 * i));
    for (int i = 0; i < 8; i += 2) std::swap(b[i], b[i + 1]);
    std::memcpy(file->data() + BlockAt(bx, by), b, 8);
  }
  int TileX(int k) const { return (k % kCols) * kTile; }
  int TileY(int k) const { return (k / kCols) * kTile; }
  uint8_t& At(int k, int x, int y) { return px[size_t(TileY(k) + y) * w + TileX(k) + x]; }
  int Diff(int a, int b) {
    int most = 0;
    for (int y = 0; y < kTile && most <= 32; ++y)
      for (int x = 0; x < kTile; ++x) most = std::max(most, std::abs(int(At(a, x, y)) - At(b, x, y)));
    return most;
  }
  void StoreTile(int k) {
    for (int by = TileY(k) / 4; by <= (TileY(k) + kTile - 1) / 4; ++by)
      for (int bx = TileX(k) / 4; bx <= (TileX(k) + kTile - 1) / 4; ++bx) StoreBlock(bx, by);
  }
};

// The patch records' head (66, 1, 15, rows, 128): where the records start and the atlas's rows of tiles.
bool FindRecords(const std::vector<uint8_t>& visual, size_t& start, int& rows) {
  for (size_t at = 0; at + 20 <= visual.size(); ++at) {
    const uint8_t* p = visual.data() + at;
    if (Be32(p) == kTile && Be32(p + 4) == 1 && Be32(p + 8) == kCols && Be32(p + 16) == kSide) {
      const uint32_t rr = Be32(p + 12);
      if (rr >= 1 && rr <= 31 && visual.size() >= at + 20 + size_t(kRecords) * 8) {
        start = at + 20, rows = int(rr);
        return true;
      }
    }
  }
  return false;
}

}  // namespace

int MaskPixel(std::vector<uint8_t>& atlas, int x, int y) {
  Atlas at;
  if (!at.Load(atlas) || x < 0 || y < 0 || x >= at.w || y >= at.h) return -1;
  return at.px[size_t(y) * at.w + x];
}


double Strength(const maps::GroundPaint& p, double d) {
  const double core = p.radius * std::clamp(p.hardness, 0.0, 0.95);
  if (d <= core) return 1;
  if (d >= p.radius) return 0;
  const double t = (p.radius - d) / (p.radius - core);
  return t * t * (3 - 2 * t);
}

namespace {

// The surface layers, by the words in the patch mixes' shader names (Wake_Grey_Wake_Grass_Wake_Destr ...).
constexpr const char* kLayerWords[] = {"grey", "grass", "cliffs", "sand", "dirtyard", "conc", "destr", "seafloor"};
enum Layer { kGrey, kGrass, kCliffs, kSand, kDirtYard, kConc, kDestr, kSeaFloor, kLayers };
constexpr int kPatches = kSide * kSide;
constexpr size_t kMixMapInTail = 21852;  // after the records: (21848 bytes, the word 128) then 128 x 128 bytes

std::vector<int> LayersOf(const std::string& name) {
  std::string low;
  for (char c : name) low += char(std::tolower(static_cast<unsigned char>(c)));
  std::vector<std::pair<size_t, int>> hits;
  for (int k = 0; k < kLayers; ++k)
    if (const size_t at = low.find(kLayerWords[k]); at != std::string::npos) hits.push_back({at, k});
  std::sort(hits.begin(), hits.end());
  std::vector<int> out;
  for (const auto& h : hits) out.push_back(h.second);
  return out;
}

struct Mixes {
  std::vector<std::vector<int>> layers;  // each mix's layers in order
  std::vector<std::vector<int>> masked;  // the ones with a mask slot, in slot order (at most 4)
  size_t map = 0;                        // the patches' mix bytes (128 x 128, rows in z)
};

uint16_t Slot(const std::vector<uint8_t>& v, size_t start, int j, int q) {
  const size_t at = start + size_t(j) * 8 + size_t(q) * 2;
  return uint16_t(v[at] << 8 | v[at + 1]);
}
void SetSlot(std::vector<uint8_t>& v, size_t start, int j, int q, int t) {
  const size_t at = start + size_t(j) * 8 + size_t(q) * 2;
  v[at] = uint8_t(t >> 8), v[at + 1] = uint8_t(t);
}

// The mixes' names (PatchMaskShaders/<name>, in order), the patches' mix map, and which layers take a mask slot: the
// set that fits the patches best (for each mix used by 3 or more patches, its masked count against the most slots any
// of its patches fills). Wake and Guadalcanal: sand, dirt yard, concrete; Iwo Jima: grass, sand, dirt yard; Coral Sea:
// grass, sand.
bool ReadMixes(const std::vector<uint8_t>& visual, size_t start, Mixes& m, std::string& why) {
  static const std::string kKey = "PatchMaskShaders/";
  for (size_t at = 0; at < start;) {
    const auto hit = std::search(visual.begin() + long(at), visual.begin() + long(start), kKey.begin(), kKey.end());
    if (hit == visual.begin() + long(start)) break;
    const size_t name = size_t(hit - visual.begin()) + kKey.size();
    const auto end = std::find(visual.begin() + long(name), visual.begin() + long(start), uint8_t(0));
    m.layers.push_back(LayersOf(std::string(visual.begin() + long(name), end)));
    at = size_t(end - visual.begin());
  }
  if (m.layers.empty() || m.layers.size() > 255) return why = "the ground's patch mixes were not found", false;
  const size_t tail = start + size_t(kRecords) * 8;
  m.map = tail + kMixMapInTail;
  if (visual.size() < m.map + kPatches || Be32(visual.data() + m.map - 4) != uint32_t(kSide))
    return why = "the ground's patch mix map was not found", false;
  for (int j = 0; j < kPatches; ++j)
    if (visual[m.map + j] >= m.layers.size()) return why = "the ground's patch mix map is not as decoded", false;
  std::vector<int> count(m.layers.size()), most(m.layers.size());
  for (int j = 0; j < kPatches; ++j) {
    const int k = visual[m.map + j];
    int filled = 0;
    for (int q = 0; q < 4; ++q) filled += Slot(visual, start, j, q) != 0;
    ++count[k], most[k] = std::max(most[k], filled);
  }
  const int candidates[] = {kGrass, kCliffs, kDestr, kSeaFloor, kSand, kDirtYard};
  int best_bad = 1 << 30, best_n = 99, best = 0;
  for (int bits = 0; bits < 64; ++bits) {
    int bad = 0, n = 0;
    for (int c = 0; c < 6; ++c) n += bits >> c & 1;
    for (size_t k = 0; k < m.layers.size(); ++k) {
      if (count[k] < 3) continue;
      int masked = 0;
      for (size_t i = 1; i < m.layers[k].size(); ++i) {
        bool un = false;
        for (int c = 0; c < 6; ++c) un = un || ((bits >> c & 1) && candidates[c] == m.layers[k][i]);
        masked += !un;
      }
      bad += std::abs(std::min(masked, 4) - most[k]);
    }
    if (bad < best_bad || (bad == best_bad && n < best_n)) best_bad = bad, best_n = n, best = bits;
  }
  for (const auto& ls : m.layers) {
    std::vector<int> masked;
    for (size_t i = 1; i < ls.size(); ++i) {
      bool un = false;
      for (int c = 0; c < 6; ++c) un = un || ((best >> c & 1) && candidates[c] == ls[i]);
      if (!un && masked.size() < 4) masked.push_back(ls[i]);
    }
    m.masked.push_back(masked);
  }
  return true;
}

int SlotOf(const Mixes& m, int mix, int layer) {
  const auto& ms = m.masked[size_t(mix)];
  const auto it = std::find(ms.begin(), ms.end(), layer);
  return it == ms.end() ? -1 : int(it - ms.begin());
}

}  // namespace

Result Paint(std::vector<uint8_t>& atlas_file, std::vector<uint8_t>& visual, const std::vector<maps::GroundPaint>& paint,
             double x0, double z0, double x1, double z1) {
  Result r;
  if (paint.empty()) return r.ok = true, r;
  if (!(x1 > x0) || !(z1 > z0)) return r.why = "the ground's box is empty", r;
  size_t start = 0;
  int rows = 0;
  if (!FindRecords(visual, start, rows)) return r.why = "the ground's patch records were not found", r;
  Atlas at;
  if (!at.Load(atlas_file) || rows * kTile > at.h) return r.why = "the ground's mask atlas is not as decoded", r;
  Mixes mx;
  if (!ReadMixes(visual, start, mx, r.why)) return r;
  int tiles = kCols * rows;
  auto mix_of = [&](int j) -> uint8_t& { return visual[mx.map + size_t(j)]; };

  // The layers the brushes work: dirt lays the dirt yard (sand where a level has no dirt yard slot) and takes masked
  // grass away; grass the other way. Coral Sea (no dirt yard): dirt only takes its grass away.
  auto masked_anywhere = [&](int layer) {
    for (const auto& ms : mx.masked)
      if (std::find(ms.begin(), ms.end(), layer) != ms.end()) return true;
    return false;
  };
  const bool grass_masked = masked_anywhere(kGrass);
  int dirt = masked_anywhere(kDirtYard) ? kDirtYard : (!grass_masked && masked_anywhere(kSand) ? kSand : -1);
  // Iwo Jima (grass masked and a dirt yard): any new mask tile drew its whole 16 m patches wrong (green, larger than
  // the dab; iwo5 to iwo12, with and without mix switching, tile 1 either way): its masks are left alone; its trails
  // are decals only.
  if (grass_masked && dirt == kDirtYard) {
    r.ok = true, r.layers = "none (this level's surface masks are not understood yet: trails as decals only)";
    return r;
  }
  r.layers = std::string(dirt == kDirtYard ? "dirt yard" : dirt == kSand ? "sand" : "") +
             (grass_masked ? std::string(dirt >= 0 ? " and " : "") + "grass" : "");
  // What a dab does to a layer: lays it (true) or takes it away (false), by how much (its strength); none: false.
  // The Dirt and Grass brushes pick the level's own layers (above); a named layer is painted on, or with erase taken
  // away, when the level masks it.
  auto effect = [&](const maps::GroundPaint& p, int layer, bool& lays) {
    if (p.layer == "dirt" || p.layer == "grass") {
      const bool dirt_brush = (p.layer == "dirt") != p.erase;
      if (layer == dirt) return lays = dirt_brush, true;
      if (layer == kGrass && grass_masked) return lays = !dirt_brush, true;
      return false;
    }
    const std::vector<int> named = LayersOf(p.layer == "concrete" ? "conc" : p.layer);
    if (named.size() != 1 || named[0] != layer) return false;
    return lays = !p.erase, true;
  };
  std::vector<int> layers;
  for (int l = 0; l < kLayers; ++l) {
    if (!masked_anywhere(l)) continue;
    bool lays = false, any = false;
    for (const maps::GroundPaint& p : paint) any = any || effect(p, l, lays);
    if (any) layers.push_back(l);
  }
  for (const maps::GroundPaint& p : paint)
    if (p.layer != "dirt" && p.layer != "grass") {
      const std::vector<int> named = LayersOf(p.layer == "concrete" ? "conc" : p.layer);
      if (named.size() == 1 && !masked_anywhere(named[0])) ++r.dabs_without_layer;
    }

  // Free tiles: none of the fine patches' slots use them (0 and 1 never).
  std::vector<int> used(tiles, 0);
  auto count_used = [&] {
    std::fill(used.begin(), used.end(), 0);
    for (int j = 0; j < kPatches; ++j)
      for (int q = 0; q < 4; ++q)
        if (const int t = Slot(visual, start, j, q); t < tiles) ++used[t];
  };
  count_used();
  std::vector<int> freed;
  auto refree = [&] {
    freed.clear();
    for (int k = tiles - 1; k > 1; --k)
      if (!used[k]) freed.push_back(k);
  };
  refree();
  // Out of tiles on a half height atlas (Wake Island, Iwo Jima: 15 x 7): the atlas made full height (15 x 15), the
  // tiles where they were (the tiling goes by width), the records' head told.
  // Out of tiles: the atlas made twice as high (15 x 7 -> 15 x 15 -> 15 x 31 tiles), the tiles where they were (the
  // tiling goes by width), its size words and the records' head told. Wake Island and Iwo Jima start half height.
  auto grow = [&] {
    const int to_h = at.h * 2, to_rows = rows * 2 + 1;
    // (Not past 1024 high: Coral Sea with a 15 x 31 atlas drew none of its new tiles, cor3 to cor7.)
    if (to_h > 1024 || to_rows * kTile > to_h || Be32(atlas_file.data() + 32) != uint32_t(at.w * at.h / 2) ||
        atlas_file.size() != kAtlasData + size_t(at.w) * at.h / 2)  // a tail after the pixels would land in new tiles
      return false;
    atlas_file.resize(kAtlasData + size_t(at.w) * to_h / 2, 0);
    for (int k = 0; k < 4; ++k)
      atlas_file[20 + k] = uint8_t(uint32_t(to_h) >> (24 - 8 * k)), atlas_file[32 + k] = uint8_t(uint32_t(at.w * to_h / 2) >> (24 - 8 * k));
    const int was_tiles = tiles;
    at.h = to_h;
    at.px.resize(size_t(at.w) * at.h, 0);
    rows = to_rows;
    visual[start - 20 + 15] = uint8_t(rows);
    tiles = kCols * rows;
    used.resize(tiles, 0);
    for (int k = tiles - 1; k >= was_tiles; --k) {
      bool pointed = false;  // a patch holding this number before there was such a tile: not handed out
      for (int j = 0; j < kPatches && !pointed; ++j)
        for (int q = 0; q < 4 && !pointed; ++q) pointed = Slot(visual, start, j, q) == k;
      if (!pointed) freed.insert(freed.begin(), k);
    }
    ++r.grown;
    return true;
  };
  int merge_step = 0;
  auto merge = [&] {
    // Near identical tiles (every pixel within 16, then 32 of 255) merged into the first of them.
    const int within = ++merge_step * 16;
    std::vector<int> into(tiles), kept;
    for (int k = 0; k < tiles; ++k) {
      into[k] = k;
      if (!used[k]) continue;
      int same = -1;
      if (k > 1)
        for (int q : kept)
          if (q > 1 && at.Diff(k, q) <= within) {  // (never into 0 or 1: both draw as none)
            same = q;
            break;
          }
      if (same >= 0) into[k] = same, ++r.merged;
      else kept.push_back(k);
    }
    for (int j = 0; j < kPatches; ++j)
      for (int q = 0; q < 4; ++q)
        if (const int t = Slot(visual, start, j, q); t < tiles) SetSlot(visual, start, j, q, into[t]);
    count_used();
    refree();
  };


  const double bw = (x1 - x0) / kBlocks, bd = (z1 - z0) / kBlocks;
  std::set<std::pair<int, int>> blocks;
  for (const maps::GroundPaint& p : paint) {
    const int bx0 = int(std::floor((p.pos[0] - p.radius - x0) / bw)), bx1 = int(std::floor((p.pos[0] + p.radius - x0) / bw));
    const int bz0 = int(std::floor((p.pos[1] - p.radius - z0) / bd)), bz1 = int(std::floor((p.pos[1] + p.radius - z0) / bd));
    for (int bz = std::max(0, bz0); bz <= std::min(kBlocks - 1, bz1); ++bz)
      for (int bx = std::max(0, bx0); bx <= std::min(kBlocks - 1, bx1); ++bx) blocks.insert({bx, bz});
  }
  std::vector<uint8_t> tile(size_t(kTile) * kTile);
  std::set<std::pair<int, int>> painted_blocks;
  for (const int layer : layers) {
    for (const auto& [bx, bz] : blocks) {
      int pj[16], slot[16], main = 0, most = 0;
      for (int q = 0; q < 16; ++q) {
        pj[q] = (bz * 4 + q / 4) * kSide + bx * 4 + q % 4;
        slot[q] = SlotOf(mx, mix_of(pj[q]), layer);
      }
      int now[16];
      for (int q = 0; q < 16; ++q) now[q] = slot[q] >= 0 ? Slot(visual, start, pj[q], slot[q]) : 0;
      bool unknown = false;
      for (int q = 0; q < 16; ++q) unknown = unknown || now[q] >= tiles;
      if (unknown) continue;
      // Tiles 0 and 1 both draw as none of the layer (tile 1 is all 255 in the atlas, but Iwo Jima's grass slots on
      // tile 1 show bare earth and turned green once given a real all 255 tile, iwo5 to iwo11; Coral Sea's look tells
      // nothing, its base looks like grass).
      for (int q = 0; q < 16; ++q) {
        if (now[q] <= 1) continue;
        const int n = int(std::count(now, now + 16, now[q]));
        if (n > most) most = n, main = now[q];
      }
      // The block's tile for this layer as its patches draw it (a patch without the layer: none).
      for (int y = 0; y < kTile; ++y)
        for (int x = 0; x < kTile; ++x) tile[size_t(y) * kTile + x] = main ? at.At(main, x, y) : 0;
      for (int q = 0; q < 16; ++q)
        for (int y = 1 + (q / 4) * 16; y < 1 + (q / 4) * 16 + 16; ++y)
          for (int x = 1 + (q % 4) * 16; x < 1 + (q % 4) * 16 + 16; ++x)
            tile[size_t(y) * kTile + x] = now[q] > 1 ? at.At(now[q], x, y) : 0;
      const std::vector<uint8_t> before = tile;
      bool changed = false;
      const double cx0 = x0 + bx * bw, cz0 = z0 + bz * bd;
      for (const maps::GroundPaint& p : paint) {
        bool lays = false;
        if (!effect(p, layer, lays)) continue;
        const double amount = std::clamp(p.strength, 0.05, 1.0);
        for (int y = 0; y < kTile; ++y) {
          const double z = cz0 + (y - 1 + 0.5) * bd / 64;
          if (std::fabs(z - p.pos[1]) > p.radius) continue;
          for (int x = 0; x < kTile; ++x) {
            const double xx = cx0 + (x - 1 + 0.5) * bw / 64;
            const double s = Strength(p, std::hypot(xx - p.pos[0], z - p.pos[1])) * amount;
            if (s <= 0) continue;
            uint8_t& v = tile[size_t(y) * kTile + x];
            const int nv = lays ? int(std::lround(v + (255 - v) * s)) : int(std::lround(v * (1 - s)));
            if (nv != v) v = uint8_t(nv), changed = true;
          }
        }
      }
      if (!changed) continue;
      // Only the patches whose own quarter changed take the new tile; the rest keep exactly what they had.
      bool touched[16];
      for (int q = 0; q < 16; ++q) {
        touched[q] = false;
        for (int y = 1 + (q / 4) * 16; y < 1 + (q / 4) * 16 + 16 && !touched[q]; ++y)
          for (int x = 1 + (q % 4) * 16; x < 1 + (q % 4) * 16 + 16 && !touched[q]; ++x)
            touched[q] = tile[size_t(y) * kTile + x] != before[size_t(y) * kTile + x];
      }
      // A patch whose mix has no slot for the layer keeps its mix: one given a mix with the layer added drew that
      // layer over the whole patch at a distance (me265: straight edged sand on Wake; iwo5 to iwo8: green on Iwo Jima).
      bool any_slot = false;
      for (int q = 0; q < 16; ++q) {
        if (!touched[q]) continue;
        if (slot[q] >= 0) {
          any_slot = true;
          continue;
        }
        bool any = false;
        for (int y = 1 + (q / 4) * 16; y < 1 + (q / 4) * 16 + 16 && !any; ++y)
          for (int x = 1 + (q % 4) * 16; x < 1 + (q % 4) * 16 + 16 && !any; ++x) any = tile[size_t(y) * kTile + x] > 8;
        if (any) ++r.patches_without;
      }
      if (!any_slot) continue;
      // Its own tile: the one its patches share when nothing else uses it, else a free slot.
      int own = -1;
      if (main > 1 && most == 16) {
        int users = 0;
        for (int j = 0; j < kPatches && !users; ++j) {
          const bool ours = (j % kSide) / 4 == bx && (j / kSide) / 4 == bz;
          const int mine = ours ? slot[((j / kSide) % 4) * 4 + (j % kSide) % 4] : -1;  // this layer's slot there
          for (int q = 0; q < 4; ++q)
            if (!(ours && q == mine)) users += Slot(visual, start, j, q) == main;
        }
        if (!users) own = main;
      }
      if (own < 0) {
        if (freed.empty()) grow();
        while (freed.empty() && merge_step < 2) merge();
        if (freed.empty()) {
          ++r.skipped;
          continue;
        }
        own = freed.back();
        freed.pop_back();
      }
      for (int q = 0; q < 16; ++q)
        if (slot[q] >= 0 && touched[q]) SetSlot(visual, start, pj[q], slot[q], own);
      for (int y = 0; y < kTile; ++y)
        for (int x = 0; x < kTile; ++x) at.At(own, x, y) = tile[size_t(y) * kTile + x];
      at.StoreTile(own);
      painted_blocks.insert({bx, bz});
    }
  }
  r.blocks = int(painted_blocks.size());
  r.ok = true;
  return r;
}

bool PatchTile(const std::vector<uint8_t>& visual, int px, int pz, const std::string& layer, int& tile, int& mix) {
  size_t start = 0;
  int rows = 0;
  Mixes mx;
  std::string why;
  if (!FindRecords(visual, start, rows) || !ReadMixes(visual, start, mx, why) || px < 0 || pz < 0 || px >= kSide || pz >= kSide)
    return false;
  const std::vector<int> want = LayersOf(layer);
  if (want.size() != 1) return false;
  const int j = pz * kSide + px;
  mix = visual[mx.map + size_t(j)];
  const int q = SlotOf(mx, mix, want[0]);
  tile = q < 0 ? 0 : Slot(visual, start, j, q);
  return true;
}

namespace {
void PutBe32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(uint8_t(v >> 24)), out.push_back(uint8_t(v >> 16)), out.push_back(uint8_t(v >> 8)), out.push_back(uint8_t(v));
}
void PutF(std::vector<uint8_t>& out, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  PutBe32(out, u);
}
float GetF(const uint8_t* p) {
  const uint32_t u = Be32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
}  // namespace

bool SeedRoadDecal(std::vector<uint8_t>& visual, const std::vector<uint8_t>& from, int& flip, std::string& why) {
  flip = -1;
  if (visual.size() < 20 || Be32(visual.data() + 4) != 0) return why = "the level has decals of its own", false;
  if (Be32(visual.data() + 8) != 0 || Be32(visual.data() + 12) != 0 || Be32(visual.data() + 16) != 0)
    return why = "the empty decal list is not as decoded", false;
  if (from.size() < 8) return why = "no decal list to take the road from", false;
  const uint32_t count = Be32(from.data() + 4);
  size_t at = 8, road = 0, names_end_road = 0;
  bool have = false;
  for (uint32_t r = 0; r < count && r < 10000; ++r) {
    size_t names_end = at;
    for (int k = 0; k < 3; ++k) {
      const auto z = std::find(from.begin() + long(names_end), from.end(), uint8_t(0));
      if (z == from.end()) return why = "the other level's decal list is not as decoded", false;
      names_end = size_t(z - from.begin()) + 1;
    }
    if (names_end + 36 > from.size()) return why = "the other level's decal list is cut short", false;
    const std::string name(reinterpret_cast<const char*>(from.data() + at));
    if (!have && name.find("DirtRoad") != std::string::npos && name.find("Zonly") == std::string::npos)
      road = at, names_end_road = names_end, have = true;
    at = names_end + 36;
  }
  if (!have) return why = "the other level has no dirt road decal", false;
  // Its winding, from its first triangle.
  if (at + 12 > from.size()) return why = "the other level's decal buffers are cut short", false;
  const uint32_t nv = Be32(from.data() + at), ni = Be32(from.data() + at + 8);
  const size_t vstart = at + 12, istart = vstart + size_t(nv) * 28;
  const uint32_t first = Be32(from.data() + names_end_road);
  if (first <= ni && ni - first >= 3 && istart + size_t(ni) * 4 <= from.size()) {
    float q[3][3];
    for (int k = 0; k < 3; ++k) {
      const uint32_t i = Be32(from.data() + istart + size_t(first + k) * 4);
      if (i >= nv) return why = "the other level's road index is out of range", false;
      for (int c = 0; c < 3; ++c) q[k][c] = GetF(from.data() + vstart + size_t(i) * 28 + c * 4);
    }
    const double ax = q[1][0] - q[0][0], az = q[1][2] - q[0][2], bx = q[2][0] - q[0][0], bz = q[2][2] - q[0][2];
    flip = (az * bx - ax * bz) < 0 ? 1 : 0;
  } else {
    flip = 0;
  }
  // This level's list: the road's names and words (no triangles: first 0, count 0), then the empty buffers.
  std::vector<uint8_t> out(visual.begin(), visual.begin() + 4);
  PutBe32(out, 1);
  out.insert(out.end(), from.begin() + long(road), from.begin() + long(names_end_road));
  const uint8_t* w = from.data() + names_end_road;
  PutBe32(out, 0), PutBe32(out, 0);
  out.insert(out.end(), w + 8, w + 36);
  out.insert(out.end(), visual.begin() + 8, visual.end());  // nv 0, bytes 0, ni 0, and the rest as it was
  visual.swap(out);
  return true;
}

bool AddTrailDecals(std::vector<uint8_t>& visual, const std::vector<maps::GroundPaint>& paint,
                    const std::function<double(double, double)>& ground, int& added, std::string& why, int flip_given) {
  added = 0;
  if (visual.size() < 8) return why = "no decal list", false;
  const uint32_t count = Be32(visual.data() + 4);
  if (count == 0 || count > 10000) return why = "the level has no road decals", false;
  // The records: three names, then 36 bytes.
  size_t at = 8, road = 0, road_names_end = 0;
  bool have_road = false;
  for (uint32_t r = 0; r < count; ++r) {
    size_t names_end = at;
    for (int k = 0; k < 3; ++k) {
      const auto z = std::find(visual.begin() + long(names_end), visual.end(), uint8_t(0));
      if (z == visual.end() || size_t(z - visual.begin()) - names_end > 400) return why = "the decal list is not as decoded", false;
      names_end = size_t(z - visual.begin()) + 1;
    }
    if (names_end + 36 > visual.size()) return why = "the decal list is cut short", false;
    const std::string name(reinterpret_cast<const char*>(visual.data() + at));
    if (!have_road && name.find("DirtRoad") != std::string::npos && name.find("Zonly") == std::string::npos)
      road = at, road_names_end = names_end, have_road = true;
    at = names_end + 36;
  }
  if (!have_road) return why = "the level has no dirt road decal", false;
  if (at + 12 > visual.size()) return why = "the decal buffers are cut short", false;
  const uint32_t nv = Be32(visual.data() + at), vbytes = Be32(visual.data() + at + 4), ni = Be32(visual.data() + at + 8);
  const size_t vstart = at + 12, istart = vstart + vbytes, iend = istart + size_t(ni) * 4;
  if (size_t(vbytes) != size_t(nv) * 28 || ni % 3 || iend > visual.size())
    return why = "the decal buffers are not as decoded", false;
  // The road's own triangles face up or down (their winding): ours the same way.
  const uint32_t first = Be32(visual.data() + road_names_end);
  bool flip = false;
  if (first <= ni && ni - first >= 3) {
    float q[3][3];
    for (int k = 0; k < 3; ++k) {
      const uint32_t i = Be32(visual.data() + istart + size_t(first + k) * 4);
      if (i >= nv) return why = "a decal index is out of range", false;
      for (int c = 0; c < 3; ++c) q[k][c] = GetF(visual.data() + vstart + size_t(i) * 28 + c * 4);
    }
    const double ax = q[1][0] - q[0][0], az = q[1][2] - q[0][2], bx = q[2][0] - q[0][0], bz = q[2][2] - q[0][2];
    flip = (az * bx - ax * bz) < 0;  // the y of (b - a) x (c - a), as ours would be unflipped
  }
  if (flip_given >= 0) flip = flip_given != 0;
  // Chains of dirt dabs (each within 1.2 radii of the one before), as polylines with a half width.
  struct Pt {
    double x, z, half;
  };
  std::vector<std::vector<Pt>> chains;
  const maps::GroundPaint* prev = nullptr;
  for (const maps::GroundPaint& p : paint) {
    if (p.layer != "dirt" || p.erase) {
      prev = nullptr;
      continue;
    }
    const bool joins =
        prev && std::hypot(p.pos[0] - prev->pos[0], p.pos[1] - prev->pos[1]) <= 1.2 * std::max(p.radius, prev->radius);
    if (!joins) chains.emplace_back();
    chains.back().push_back({p.pos[0], p.pos[1], p.radius});
    prev = &p;
  }
  std::vector<uint8_t> verts, idx;
  uint32_t nv2 = nv;
  double bx0 = 1e30, bz0 = 1e30, bx1 = -1e30, bz1 = -1e30;
  double last_y = 0;  // a vertex with no ground under it (the edge of a strip at the water) takes the last one's height
  auto vertex = [&](double x, double z, double u, double v) {
    const double y = ground(x, z);
    if (!std::isnan(y)) last_y = y + 0.05;
    PutF(verts, float(x)), PutF(verts, float(last_y)), PutF(verts, float(z));
    PutF(verts, float(u)), PutF(verts, float(v));
    for (int k = 0; k < 4; ++k) verts.push_back(0x3c), verts.push_back(0x00);  // 1.0 (half)
    bx0 = std::min(bx0, x), bx1 = std::max(bx1, x), bz0 = std::min(bz0, z), bz1 = std::max(bz1, z);
    return nv2++;
  };
  auto tri = [&](uint32_t a, uint32_t b, uint32_t c) {
    if (flip) std::swap(b, c);
    PutBe32(idx, a), PutBe32(idx, b), PutBe32(idx, c);
    ++added;
  };
  for (std::vector<Pt>& c : chains) {
    if (c.size() == 1) {
      // A dab on its own (a yard): a disc, the road's texture laid flat across it (16 triangles round its centre, each
      // in the order the strips use, (b - a) x (c - a) upward before the road's own winding is matched).
      const Pt d = c[0];
      if (nv2 > 1000000) return why = "too much trail", false;
      if (std::isnan(ground(d.x, d.z))) continue;  // no ground there (the sea): no decal
      constexpr int kRing = 16;
      const uint32_t mid = vertex(d.x, d.z, 0.5, d.half);
      uint32_t ring[kRing];
      for (int i = 0; i < kRing; ++i) {
        const double a = -2 * 3.14159265358979 * i / kRing, ox = std::cos(a) * d.half, oz = std::sin(a) * d.half;
        ring[i] = vertex(d.x + ox, d.z + oz, 0.5 + ox / (2 * d.half), d.half + oz);
      }
      for (int i = 0; i < kRing; ++i) tri(mid, ring[i], ring[(i + 1) % kRing]);
      continue;
    }
    // The ends drawn out by most of a radius (a dab's circle reaches past its centre).
    auto extend = [](Pt& end, const Pt& in) {
      const double dx = end.x - in.x, dz = end.z - in.z, l = std::hypot(dx, dz);
      if (l > 1e-6) end.x += dx / l * end.half * 0.8, end.z += dz / l * end.half * 0.8;
    };
    extend(c.front(), c[1]), extend(c.back(), c[c.size() - 2]);
    // Rows every 2 m along the polyline (and at its corners): three vertices across.
    std::vector<Pt> rows;
    std::vector<double> dir_x, dir_z;
    for (size_t i = 0; i + 1 < c.size(); ++i) {
      const double dx = c[i + 1].x - c[i].x, dz = c[i + 1].z - c[i].z, l = std::hypot(dx, dz);
      const int steps = std::max(1, int(std::ceil(l / 2)));
      for (int k = (i ? 1 : 0); k <= steps; ++k) {
        const double t = double(k) / steps;
        rows.push_back({c[i].x + dx * t, c[i].z + dz * t, c[i].half + (c[i + 1].half - c[i].half) * t});
        dir_x.push_back(l > 1e-6 ? dx / l : 1), dir_z.push_back(l > 1e-6 ? dz / l : 0);
      }
    }
    double along = 0;
    uint32_t last[3] = {};
    bool have_last = false;  // the row before was laid (a row over no ground, the sea, breaks the strip)
    for (size_t r = 0; r < rows.size(); ++r) {
      // The cap checked as it grows (once a chain was done, one long chain went 3.6 times past it: 0.4 GB here).
      if (nv2 > 1000000) return why = "too much trail", false;
      if (r) along += std::hypot(rows[r].x - rows[r - 1].x, rows[r].z - rows[r - 1].z);
      if (std::isnan(ground(rows[r].x, rows[r].z))) {
        have_last = false;
        continue;
      }
      double nx = dir_x[r], nz = dir_z[r];
      if (r + 1 < rows.size()) nx += dir_x[r + 1], nz += dir_z[r + 1];
      const double nl = std::hypot(nx, nz);
      if (nl > 1e-6) nx /= nl, nz /= nl;
      const double px = -nz, pz = nx;  // across
      uint32_t row[3];
      for (int k = 0; k < 3; ++k) {
        const double u = k / 2.0, off = (u - 0.5) * 2 * rows[r].half;
        row[k] = vertex(rows[r].x + px * off, rows[r].z + pz * off, u, along);
      }
      if (have_last)
        for (int k = 0; k < 2; ++k) tri(last[k], last[k + 1], row[k]), tri(row[k], last[k + 1], row[k + 1]);
      std::copy(row, row + 3, last);
      have_last = true;
    }
    if (nv2 > 1000000) return why = "too much trail", false;
  }
  if (!added) return why = "no dirt to lay as a trail", false;
  // The new record: the road's names and its words, our first index, triangles and box (y as the road's).
  const uint8_t* rw = visual.data() + road_names_end;
  std::vector<uint8_t> rec(visual.begin() + long(road), visual.begin() + long(road_names_end));
  PutBe32(rec, ni), PutBe32(rec, uint32_t(added));
  PutF(rec, float(bx0)), PutF(rec, GetF(rw + 12)), PutF(rec, float(bz0));
  PutF(rec, float(bx1)), PutF(rec, GetF(rw + 24)), PutF(rec, float(bz1));
  PutBe32(rec, Be32(rw + 32));
  std::vector<uint8_t> out;
  out.reserve(visual.size() + rec.size() + verts.size() + idx.size());
  out.insert(out.end(), visual.begin(), visual.begin() + 4);
  PutBe32(out, count + 1);
  out.insert(out.end(), visual.begin() + 8, visual.begin() + long(at));
  out.insert(out.end(), rec.begin(), rec.end());
  PutBe32(out, nv2), PutBe32(out, nv2 * 28), PutBe32(out, ni + uint32_t(added) * 3);
  out.insert(out.end(), visual.begin() + long(vstart), visual.begin() + long(istart));
  out.insert(out.end(), verts.begin(), verts.end());
  out.insert(out.end(), visual.begin() + long(istart), visual.begin() + long(iend));
  out.insert(out.end(), idx.begin(), idx.end());
  out.insert(out.end(), visual.begin() + long(iend), visual.end());
  visual.swap(out);
  return true;
}

}  // namespace bf1943::ground_paint
