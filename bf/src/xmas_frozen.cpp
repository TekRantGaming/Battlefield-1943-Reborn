// Wake Island Frozen: Christmas Conquest on Wake Island with the lagoon frozen (docs/CHRISTMAS-FROZEN.md;
// TekRantGaming, 13 Dec 2026: "freeze the water make it walkable for players it should use ice textures ... and friction
// and slipperiness should be applied to this area of the map").
//
// - The level: a built-in level variant (level_variants.cpp), folder wake_island_frozen, built on every PC from the
//   player's own game files: Wake Island's level under its own name (custom_maps.cpp BuildRenamedLevel), with its own
//   terrain archive whose lagoon samples inside TekRantGaming's marked area (xmas_frozen_shared.h, kIceRuns) are raised
//   to the ice's top (215.4 m, the sea at 215.0). The game's own physics then has ground there: soldiers walk, run, go
//   prone and fight on it and never swim; boats meet it as a shore; server and players have the same ground, from the
//   same table and the same game files. The ice's cells of the ground's material map become one material (Rock), whose
//   physics friction is lowered in the level's materials (the vehicles' slide), and whose footsteps and hits are hard
//   ground's, not water's.
// - The switch: only the event server's (events.json "frozen": server/xmas_frozen.py writes frozen_mode.txt); the
//   server then loads Wake Island Frozen in place of Wake Island from the next Wake round (server_rotation.cpp). A
//   player's game knows it from the level it loads: no message of its own.
// - The soldiers' slip: in the ground states, on the ice, the share by which a soldier's velocity follows the one it
//   wants each tick is smaller (xmas_frozen_shared.h IceShare; tick_rate.cpp's hook of sub_8291A390). The server's and
//   the players' games run the same code on the same positions, the bots' soldiers too.

#include "xmas_frozen.h"

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "bf1943_pch.h"

#include <bf/reborn/whole_files.h>  // ours: note_level
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>  // SetFrozenIce (the ice drawn: NXR D602)

#include "custom_maps.h"
#include "level_build.h"
#include "level_variants.h"
#include "terrain_shape.h"
#include "xmas_frozen_shared.h"

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(std::string, user_data_root);

namespace bf1943 {
const char* BfVersion();  // pipeline_upload.cpp
}

namespace fs = std::filesystem;

namespace bf1943::frozen {
namespace {

using lvl::Archive;
using lvl::Entry;
using lvl::Node;
using lvl::OutEntry;

// Bump when the built level changes: a level of an older recipe is built again.
constexpr int kRecipe = 1;

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t Be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
void Put32(std::vector<uint8_t>& o, uint32_t v) {
  o.push_back(uint8_t(v >> 24)), o.push_back(uint8_t(v >> 16)), o.push_back(uint8_t(v >> 8)), o.push_back(uint8_t(v));
}
float BeFloat(const uint8_t* p) {
  const uint32_t u = Be32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
bool EndsWith(const std::string& s, const char* tail) {
  const size_t n = std::strlen(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// ---- the ground's material map (its TerrainMaterialMap; shader_prep.cpp ReadGrassMap has the format): u32 BE side,
// u16 BE chunk count, each chunk (512 cells by 256 rows) its u32 BE byte count, its rows, 256 u16 BE row lengths; a row
// 256 bytes of two cells each (low four bits first), run length coded (a byte; when the next repeats it, a third byte:
// the run's length less one); then the material names.
bool DecodeMaterials(const std::vector<uint8_t>& b, uint32_t& side, std::vector<uint8_t>& cells, size_t& names_at) {
  if (b.size() < 6) return false;
  side = Be32(b.data());
  const uint32_t chunks = Be16(b.data() + 4);
  if (side == 0 || side % 512 != 0 || side > 8192 || chunks == 0 || chunks % (side / 512) != 0 ||
      chunks / (side / 512) * 256 != side)
    return false;
  const uint32_t across = side / 512;
  cells.assign(size_t(side) * side, 0);
  size_t at = 6;
  for (uint32_t k = 0; k < chunks; ++k) {
    if (at + 4 > b.size()) return false;
    const uint32_t n = Be32(&b[at]);
    at += 4;
    if (at + size_t(n) + 512 > b.size()) return false;
    const uint8_t* data = &b[at];
    const uint8_t* lengths = &b[at + n];
    at += size_t(n) + 512;
    size_t o = 0;
    for (uint32_t r = 0; r < 256; ++r) {
      const uint32_t length = Be16(lengths + 2 * r);
      if (o + length > n) return false;
      const uint8_t* p = data + o;
      uint8_t row[256];
      uint32_t w = 0;
      for (uint32_t i = 0; i < length && w < 256;) {
        const uint8_t v = p[i++];
        row[w++] = v;
        if (i < length && p[i] == v) {
          ++i;
          if (w < 256) row[w++] = v;
          if (i < length) {
            const uint32_t total = uint32_t(p[i++]) + 1;
            for (uint32_t e = 2; e < total && w < 256; ++e) row[w++] = v;
          }
        }
      }
      if (w != 256) return false;
      o += length;
      uint8_t* line = &cells[(size_t(k / across) * 256 + r) * side + size_t(k % across) * 512];
      for (uint32_t x = 0; x < 256; ++x) line[2 * x] = row[x] & 15, line[2 * x + 1] = row[x] >> 4;
    }
  }
  names_at = at;
  return true;
}
std::vector<uint8_t> EncodeMaterials(uint32_t side, const std::vector<uint8_t>& cells, const std::vector<uint8_t>& names) {
  const uint32_t across = side / 512, chunks = across * (side / 256);
  std::vector<uint8_t> o;
  Put32(o, side);
  o.push_back(uint8_t(chunks >> 8)), o.push_back(uint8_t(chunks));
  for (uint32_t k = 0; k < chunks; ++k) {
    std::vector<uint8_t> data;
    uint16_t lengths[256];
    for (uint32_t r = 0; r < 256; ++r) {
      const uint8_t* line = &cells[(size_t(k / across) * 256 + r) * side + size_t(k % across) * 512];
      uint8_t row[256];
      for (uint32_t x = 0; x < 256; ++x) row[x] = uint8_t((line[2 * x] & 15) | (line[2 * x + 1] & 15) << 4);
      const size_t before = data.size();
      for (uint32_t i = 0; i < 256;) {
        uint32_t j = i;
        while (j < 256 && row[j] == row[i]) ++j;
        data.push_back(row[i]);
        if (j - i >= 2) data.push_back(row[i]), data.push_back(uint8_t(j - i - 1));
        i = j;
      }
      lengths[r] = uint16_t(data.size() - before);
    }
    Put32(o, uint32_t(data.size()));
    o.insert(o.end(), data.begin(), data.end());
    for (uint16_t l : lengths) o.push_back(uint8_t(l >> 8)), o.push_back(uint8_t(l));
  }
  o.insert(o.end(), names.begin(), names.end());
  return o;
}

// The ice's cells made the ice's material (and that material's few cells elsewhere another), checked by decoding the
// result again. False (the map left as it was): not as expected.
bool IceMaterials(std::vector<uint8_t>& b, double x0, double z0, double span, std::string& said) {
  uint32_t side = 0;
  std::vector<uint8_t> cells;
  size_t names_at = 0;
  if (!DecodeMaterials(b, side, cells, names_at) || names_at + 4 > b.size()) return false;
  const std::vector<uint8_t> names(b.begin() + long(names_at), b.end());
  const uint32_t names_size = Be32(&b[names_at]);
  if (names_at + 4 + names_size > b.size()) return false;
  int ice = -1, elsewhere = -1, index = 0;
  std::string name;
  for (uint32_t i = 0; i < names_size; ++i) {
    const char c = char(b[names_at + 4 + i]);
    if (c) {
      name += c;
      continue;
    }
    if (name == kIceMaterial) ice = index;
    if (name == kIceMaterialElsewhere) elsewhere = index;
    name.clear(), ++index;
  }
  if (ice < 0 || elsewhere < 0 || ice > 15 || elsewhere > 15) return false;
  const double cell = span / side;
  size_t on_ice = 0, moved = 0;
  for (uint32_t z = 0; z < side; ++z) {
    const double wz = z0 + (z + 0.5) * cell;
    for (uint32_t x = 0; x < side; ++x) {
      uint8_t& m = cells[size_t(z) * side + x];
      if (IceAt(x0 + (x + 0.5) * cell, wz)) m = uint8_t(ice), ++on_ice;
      else if (m == uint8_t(ice)) m = uint8_t(elsewhere), ++moved;
    }
  }
  std::vector<uint8_t> out = EncodeMaterials(side, cells, names);
  uint32_t side2 = 0;
  std::vector<uint8_t> check;
  size_t names2 = 0;
  if (!DecodeMaterials(out, side2, check, names2) || side2 != side || check != cells) return false;
  b = std::move(out);
  said = fmt::format("{} ground cells of {:.1f} m made {} ({} of it elsewhere made {})", on_ice, cell, kIceMaterial, moved,
                     kIceMaterialElsewhere);
  return true;
}

// The terrain archive: Wake Island's, its ice samples raised to the ice's top, its coarse heights after them, its ice
// cells of one material.
bool BuildTerrain(const fs::path& base, const fs::path& out) {
  const auto start = std::chrono::steady_clock::now();
  Archive a;
  if (!a.Load(base)) {
    REXLOG_ERROR("BF Wake Island Frozen: {} could not be read", base.string());
    return false;
  }
  std::vector<OutEntry> entries;
  bool heights = false;
  size_t raised = 0;
  double box[6] = {};
  for (const Entry& e : a.entries) entries.push_back({e.name, e.type, a.Bytes(e)});
  for (OutEntry& e : entries) {
    const std::string n = lvl::Lower(e.name);
    std::vector<uint8_t>& b = e.bytes;
    if (!EndsWith(n, ".heightfield-000.res") || b.size() < maps::kHeightsAt + size_t(kSide) * kSide * 2) continue;
    for (int i = 0; i < 6; ++i) box[i] = BeFloat(&b[4 * i]);
    // The table is Wake Island's heightfield's: the same box, or no ice.
    if (std::abs(box[0] - kMin) > 0.01 || std::abs(box[2] - kMin) > 0.01 || std::abs(box[3] - (kMin + kSpan)) > 0.01 ||
        std::abs(box[5] - (kMin + kSpan)) > 0.01 || !(box[4] > box[1])) {
      REXLOG_ERROR("BF Wake Island Frozen: the heightfield's box ({:.1f} {:.1f} {:.1f} to {:.1f} {:.1f} {:.1f}) is not Wake "
                   "Island's: no ice",
                   box[0], box[1], box[2], box[3], box[4], box[5]);
      return false;
    }
    const double v = std::ceil((double(kIceTop) - box[1]) / (box[4] - box[1]) * 65535.0);
    const uint16_t top = uint16_t(std::clamp(v, 0.0, 65535.0));
    std::vector<uint16_t> h(size_t(kSide) * kSide);
    for (size_t i = 0; i < h.size(); ++i) h[i] = maps::HeightAt(b, i);
    const std::vector<uint16_t> before = h;
    for (const auto& run : kIceRuns)
      for (int c = run[1]; c <= run[2]; ++c) {
        uint16_t& s = h[size_t(run[0]) * kSide + size_t(c)];
        if (s < top) s = top, ++raised;
      }
    for (size_t i = 0; i < h.size(); ++i)
      if (h[i] != before[i]) maps::SetHeightAt(b, i, h[i]);
    if (!maps::ShapeSummaries(b, before, h, kSide))
      REXLOG_WARN("BF Wake Island Frozen: the terrain's coarse heights not as expected: the ice far off unchanged");
    heights = true;
  }
  if (!heights) {
    REXLOG_ERROR("BF Wake Island Frozen: {} has no heightfield", base.string());
    return false;
  }
  std::string materials = "the ground's materials left as they were";
  for (OutEntry& e : entries) {
    if (!EndsWith(lvl::Lower(e.name), "-materialmap.res")) continue;
    std::vector<uint8_t> b = e.bytes;
    std::string said;
    if (IceMaterials(b, box[0], box[2], box[3] - box[0], said)) e.bytes = std::move(b), materials = said;
    else REXLOG_WARN("BF Wake Island Frozen: the ground's material map not as expected: the ice's footsteps are water's");
  }
  if (!lvl::WriteArchive(out, entries)) {
    REXLOG_ERROR("BF Wake Island Frozen: {} could not be written", out.string());
    return false;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF Wake Island Frozen: its terrain: {} samples raised to the ice ({:.1f} m), {}, in {} ms", raised, kIceTop,
              materials, ms.count());
  return true;
}

// The ice's material with less grip (the level's materials_xenon.dbx): its physics properties against anything.
bool IceFriction(std::vector<uint8_t>& b, std::string& said) {
  lvl::Partition p;
  if (!p.Load(b)) return false;
  std::string ice;
  for (Node* m : p.OfType("Entity.MaterialData"))
    if (lvl::TextOf(*m, "Name") == kIceMaterial) ice = lvl::IdOf(*m);
  if (ice.empty()) return false;
  int set = 0;
  for (Node* r : p.OfType("Entity.MaterialRelationData")) {
    const std::string m1 = lvl::RefOf(*r, "Material1"), m2 = lvl::RefOf(*r, "Material2");
    if (!((m1 == ice && (m2 == "null" || m2.empty())) || (m2 == ice && (m1 == "null" || m1.empty())))) continue;
    Node* data = lvl::Field(*r, "Data");
    if (!data) continue;
    for (const Node& item : data->children) {
      Node* d = p.Get(lvl::AttrOr(item, "ref"));
      if (!d || lvl::AttrOr(*d, "type") != "Physics.MaterialPropertyPhysicsData") continue;
      lvl::SetFloat(*d, "DynamicFrictionModifier", kIceFriction);
      lvl::SetFloat(*d, "StaticFrictionModifier", kIceFriction);
      ++set;
    }
  }
  if (!set) return false;
  b = lvl::WriteDbx(p.roots);
  said = fmt::format("{}'s friction {:.2f} ({} physics properties)", kIceMaterial, kIceFriction, set);
  return true;
}

// ---- the server's switch (frozen_mode.txt: "frozen 1"), looked at every 2 s.
struct Config {
  std::mutex mutex;
  bool on = false;
  bool boss = false;  // the boss fight's switch (event_mode.txt "boss 1"): Wake Island rounds take turns
  std::string text = "-";
  std::chrono::steady_clock::time_point looked{};
};
Config& g_cfg = *new Config;  // never destroyed: the rotation asks from its own thread until the process ends

void ReadConfigLocked() {
  const auto now = std::chrono::steady_clock::now();
  if (now - g_cfg.looked < std::chrono::seconds(2)) return;
  g_cfg.looked = now;
  std::string text;
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_FROZEN"); v && *v == '1') text = "frozen 1\n";
#endif
  const fs::path dir = REXCVAR_GET(user_data_root);
  if (text.empty() && !dir.empty()) {
    std::ifstream f(dir / "frozen_mode.txt");
    if (f) {
      std::stringstream ss;
      ss << f.rdbuf();
      text = ss.str();
    }
  }
  bool on = false;
  std::istringstream in(text);
  std::string key;
  double value;
  while (in >> key >> value)
    if (key == "frozen") on = value >= 1;
  // The boss fight's switch too (xmas_boss.cpp reads the same file, event_mode.txt, "boss 1"): with both on, every Wake
  // Island round is frozen with the boss fight on it (D610; before it, they took turns).
  std::string boss_text;
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_BOSS"); v && *v == '1') boss_text = "boss 1\n";
#endif
  if (boss_text.empty() && !dir.empty()) {
    std::ifstream f(dir / "event_mode.txt");
    if (f) {
      std::stringstream ss;
      ss << f.rdbuf();
      boss_text = ss.str();
    }
  }
  bool boss = false;
  std::istringstream boss_in(boss_text);
  while (boss_in >> key >> value)
    if (key == "boss") boss = value >= 1;
  if (boss != g_cfg.boss && on)
    REXLOG_INFO("BF Wake Island Frozen: the boss fight is {}{}", boss ? "on too" : "off",
                boss ? ": every Wake Island round frozen, the boss fight on it (D610)" : ": every Wake Island round frozen");
  g_cfg.boss = boss;
  if (text != g_cfg.text) {
    REXLOG_INFO("BF Wake Island Frozen: the event server's switch is {}{}", on ? "on" : "off",
                on ? ": Wake Island Frozen from the next Wake Island round" : "");
    g_cfg.text = text;
  }
  g_cfg.on = on;
}

// ---- the soldiers' positions (NoteSoldier), by their physics object, and the one moving now (the ground states).
struct Seen {
  std::atomic<uint32_t> physics{0};
  std::atomic<uint8_t> on_ice{0};
};
std::array<Seen, 256> g_seen;
std::atomic<bool> g_level{false};  // the level now loaded is Wake Island Frozen (looked at every half second)
// The soldier whose state runs now: its physics object and the state (BF_FROZEN_STATE below: 1 sub_82520808, 2
// sub_8251D5C0, 3 sub_8251D9C8, 4 sub_82513958, 6 sub_82514198; the parachute's, 5, and the swimming one, 7, never
// slip and are not hooked).
struct Moving {
  uint32_t physics = 0;
  int state = 0;
};
thread_local Moving t_moving;
// The states on the ground (bits by state).
constexpr uint32_t kGroundStates = 1u << 1 | 1u << 2 | 1u << 3;

bool SoldierOnIce(uint32_t physics) {
  if (!physics) return false;
  const size_t h = (physics >> 4) * 2654435761u >> 24;
  for (size_t i = 0; i < 8; ++i) {
    const Seen& s = g_seen[(h + i) & 255];
    const uint32_t p = s.physics.load(std::memory_order_relaxed);
    if (p == physics) return s.on_ice.load(std::memory_order_relaxed) != 0;
    if (!p) return false;
  }
  return false;
}

uint32_t GuestU32(const uint8_t* base, uint32_t a) { return Be32(base + a); }

// ---- the ice for the renderer (a player's game: SetFrozenIce, NXR christmas_ice.h): over the ice's samples and 16
// round them, each sample's signed distance to the ice's edge (128 + 8 x metres, inside positive; the edge half way
// between an ice sample and the next) and how near the open sea beside it is (kOpenRuns: 255 at it, 0 from 12 m).
// Distances by a two pass chamfer (1 and the square root of 2 a sample): near enough for an edge and a band of drifts.
void GiveRendererIce(bool on) {
  if (REXCVAR_GET(server)) return;
  if (!on) {
    native_x_renderer::SetFrozenIce(nullptr, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f);
    return;
  }
  int r0 = kSide, r1 = -1, c0 = kSide, c1 = -1;
  for (const auto& run : kIceRuns) r0 = std::min<int>(r0, run[0]), r1 = std::max<int>(r1, run[0]), c0 = std::min<int>(c0, run[1]), c1 = std::max<int>(c1, run[2]);
  constexpr int kMargin = 16;
  r0 = std::max(0, r0 - kMargin), c0 = std::max(0, c0 - kMargin);
  r1 = std::min(kSide - 1, r1 + kMargin), c1 = std::min(kSide - 1, c1 + kMargin);
  const int w = c1 - c0 + 1, h = r1 - r0 + 1;
  if (w < 2 || h < 2) return;
  std::vector<uint8_t> ice(size_t(w) * h, 0), open(size_t(w) * h, 0);
  auto mark = [&](std::vector<uint8_t>& m, const int16_t (*runs)[3], int count) {
    for (int k = 0; k < count; ++k)
      for (int c = runs[k][1]; c <= runs[k][2]; ++c)
        if (runs[k][0] >= r0 && runs[k][0] <= r1 && c >= c0 && c <= c1) m[size_t(runs[k][0] - r0) * w + (c - c0)] = 1;
  };
  mark(ice, kIceRuns, kIceRunCount);
  mark(open, kOpenRuns, kOpenRunCount);
  // The distance (in samples) from each sample to the nearest whose mask is `want`.
  auto distance = [&](const std::vector<uint8_t>& m, uint8_t want) {
    std::vector<float> d(size_t(w) * h);
    for (size_t i = 0; i < d.size(); ++i) d[i] = m[i] == want ? 0.0f : 1e6f;
    constexpr float kD = 1.41421356f;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        float& v = d[size_t(y) * w + x];
        if (x > 0) v = std::min(v, d[size_t(y) * w + x - 1] + 1.0f);
        if (y > 0) {
          v = std::min(v, d[size_t(y - 1) * w + x] + 1.0f);
          if (x > 0) v = std::min(v, d[size_t(y - 1) * w + x - 1] + kD);
          if (x + 1 < w) v = std::min(v, d[size_t(y - 1) * w + x + 1] + kD);
        }
      }
    for (int y = h - 1; y >= 0; --y)
      for (int x = w - 1; x >= 0; --x) {
        float& v = d[size_t(y) * w + x];
        if (x + 1 < w) v = std::min(v, d[size_t(y) * w + x + 1] + 1.0f);
        if (y + 1 < h) {
          v = std::min(v, d[size_t(y + 1) * w + x] + 1.0f);
          if (x + 1 < w) v = std::min(v, d[size_t(y + 1) * w + x + 1] + kD);
          if (x > 0) v = std::min(v, d[size_t(y + 1) * w + x - 1] + kD);
        }
      }
    return d;
  };
  const std::vector<float> to_out = distance(ice, 0), to_ice = distance(ice, 1), to_open = distance(open, 1);
  const float cell = float(kSpan / double(kSide - 1));
  std::vector<uint8_t> field(size_t(w) * h * 2);
  for (size_t i = 0; i < size_t(w) * h; ++i) {
    const float metres = (ice[i] ? to_out[i] - 0.5f : -(to_ice[i] - 0.5f)) * cell;
    field[i * 2] = uint8_t(std::clamp(std::lround(128.0f + 8.0f * metres), 0L, 255L));
    field[i * 2 + 1] = uint8_t(std::clamp(std::lround(255.0f * (1.0f - to_open[i] * cell / 12.0f)), 0L, 255L));
  }
  native_x_renderer::SetFrozenIce(field.data(), uint32_t(w), uint32_t(h), float(kMin + c0 * double(cell)),
                                  float(kMin + r0 * double(cell)), cell, kIceTop);
}

}  // namespace

bool BuildLevel(const fs::path& game, const fs::path& out) {
  const fs::path levels = game / "dist" / "xenon" / "levels";
  std::string stamp = fmt::format("recipe {} {} ice {} {:.2f} {:.2f}", kRecipe, BfVersion(), kIceRunCount, kIceTop,
                                  kIceFriction);
  for (const char* f : {"wake_island_s/reduced-level-00.fbrb", "wake_island_s/terrain-00.fbrb",
                        "guadal_canal/reduced-level-00.fbrb", "iwo_jima_s/reduced-level-00.fbrb",
                        "coral_sea/reduced-level-00.fbrb", "levels-common-00.fbrb"}) {
    std::error_code ec;
    stamp += fmt::format(" {} {}", f, fs::file_size(levels / f, ec));
  }
  const fs::path terrain = out.parent_path() / "terrain-00.fbrb";
  fs::path stamp_file = out;
  stamp_file += ".stamp";
  {
    std::ifstream in(stamp_file);
    std::string had((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::error_code ec;
    if (had == stamp && fs::exists(out, ec) && fs::exists(terrain, ec)) return true;
  }
  std::error_code ec;
  fs::remove(stamp_file, ec);
  fs::create_directories(out.parent_path(), ec);
  const auto start = std::chrono::steady_clock::now();
  // The terrain first: the level's archive is what says the variant is there (a level without its ice must never
  // load: a server and a player would not agree on the ground).
  fs::remove(out, ec);
  if (!BuildTerrain(levels / kBaseFolder / "terrain-00.fbrb", terrain)) return false;
  std::string friction = "the ice's friction left as it was";
  if (!maps::BuildRenamedLevel(kBaseFolder, out, [&](const std::string& name, std::vector<uint8_t>& bytes) {
        if (name != std::string("levels/") + kBaseFolder + "/materials_xenon.dbx") return;
        std::string said;
        if (IceFriction(bytes, said)) friction = said;
        else REXLOG_WARN("BF Wake Island Frozen: the level's materials not as expected: the vehicles do not slide");
      })) {
    fs::remove(out, ec);
    return false;
  }
  bf::reborn::note_level(out);  // ours: what the archives are, for whoever opens them (level_variants.cpp)
  std::ofstream(stamp_file, std::ios::trunc) << stamp;
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF Wake Island Frozen: built {} ({}) in {} ms", out.parent_path().string(), friction, ms.count());
  return true;
}

bool LevelLoaded() {
  static std::atomic<int64_t> looked{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now - looked.load(std::memory_order_relaxed) >= 500) {
    looked.store(now, std::memory_order_relaxed);
    const bool on = LastLevelFolder() == kFolder;
    if (g_level.exchange(on) != on) {
      REXLOG_INFO("BF Wake Island Frozen: {}", on ? "the level is loaded: the lagoon is ice" : "another level is loaded");
      GiveRendererIce(on);
    }
  }
  return g_level.load(std::memory_order_relaxed);
}

bool ModeOn() {
  std::lock_guard lock(g_cfg.mutex);
  ReadConfigLocked();
  return g_cfg.on;
}

// With the boss fight on too (TekRantGaming's event server, 14 Dec 2026: both on Wake Island), Wake Island rounds take
// turns: the next one is the other kind from the last Wake Island round that was loaded (frozen first). Asked at each
// level change with the ending level still the one loaded, so every Wake Island round is seen, and asked again while a
// restart is held without changing the answer (it depends only on what was loaded).
std::string LevelFor(const std::string& level) {
  static std::atomic<int> last_wake{0};  // 0 none yet, 1 plain (the boss's), 2 frozen
  const std::string now = LastLevelFolder();
  if (now == kFolder) last_wake.store(2);
  else if (now == kBaseFolder) last_wake.store(1);
  std::string lower = lvl::Lower(level);
  if (lower != lvl::Lower(kBaseLevel) || !ModeOn()) return level;
  bool boss;
  {
    std::lock_guard lock(g_cfg.mutex);
    boss = g_cfg.boss;
  }
  // D610 (TekRantGaming, 14 Dec 2026: the frozen lake "extracted and merged into the boss fight version. I want those to
  // become one"): no more turns; every Wake Island round is Wake Island Frozen, the boss fight on it when that is on
  // too (xmas_boss.cpp). (The boss stands in the sea south of the island, clear of the ice.)
  static std::atomic<bool> said{false};
  if (boss && !said.exchange(true))
    REXLOG_INFO("BF Wake Island Frozen: the boss fight on too: it runs on Wake Island Frozen (D610)");
  return kLevel;
}

void NoteSoldier(const uint8_t* base, uint32_t physics, uint32_t position) {
  if (!physics || !position || !LevelLoaded()) return;
  const bool ice = IceAt(BeFloat(base + position), BeFloat(base + position + 8));
  const size_t h = (physics >> 4) * 2654435761u >> 24;
  for (size_t i = 0; i < 8; ++i) {
    Seen& s = g_seen[(h + i) & 255];
    uint32_t p = s.physics.load(std::memory_order_relaxed);
    if (p == physics || (!p && s.physics.compare_exchange_strong(p, physics))) {
      s.on_ice.store(ice ? 1 : 0, std::memory_order_relaxed);
      return;
    }
  }
  // A full neighbourhood (soldiers come and go: their objects are new ones): this soldier's slot is the first.
  g_seen[h & 255].physics.store(physics, std::memory_order_relaxed);
  g_seen[h & 255].on_ice.store(ice ? 1 : 0, std::memory_order_relaxed);
}

bool SlipNow() {
  return t_moving.physics && (kGroundStates >> t_moving.state & 1) && g_level.load(std::memory_order_relaxed) &&
         SoldierOnIce(t_moving.physics);
}

float SlipShare(float share) {
#if defined(BF_DEV_TOOLS)
  // BF_DEV_FROZEN_LOG=1: each state's shares the first time seen, on the ice or not.
  static const bool log = std::getenv("BF_DEV_FROZEN_LOG") != nullptr;
  if (log && t_moving.physics) {
    static std::mutex mutex;
    static std::vector<std::pair<int, uint32_t>> seen;
    const uint32_t bits = std::bit_cast<uint32_t>(share);
    std::lock_guard lock(mutex);
    if (seen.size() < 64 && std::find(seen.begin(), seen.end(), std::make_pair(t_moving.state, bits)) == seen.end()) {
      seen.push_back({t_moving.state, bits});
      REXLOG_INFO("BF Wake Island Frozen: state {} share {:.4f} (on the ice: {})", t_moving.state, share,
                  SoldierOnIce(t_moving.physics));
    }
  }
#endif
  return SlipNow() ? IceShare(share) : share;
}

}  // namespace bf1943::frozen

// The soldier's states that call the speed share (tick_rate.cpp sub_8291A390), each (state r3, X r4 with X+20 the
// character physics, step r5, velocity r6): the physics of the soldier they move is the one SlipNow looks up, and
// which state it is (only the ground ones slip; BF_DEV_FROZEN_LOG=1 in developer builds logs each state's shares).
#define BF_FROZEN_STATE(fn, id)                                                                    \
  REX_EXTERN(__imp__##fn);                                                                         \
  REX_HOOK_RAW(fn) {                                                                               \
    const bf1943::frozen::Moving before = bf1943::frozen::t_moving;                                \
    bf1943::frozen::t_moving = {ctx.r4.u32 ? bf1943::frozen::GuestU32(base, ctx.r4.u32 + 20) : 0u, \
                                id};                                                               \
    __imp__##fn(ctx, base);                                                                        \
    bf1943::frozen::t_moving = before;                                                             \
  }
BF_FROZEN_STATE(sub_82520808, 1)
BF_FROZEN_STATE(sub_8251D5C0, 2)
BF_FROZEN_STATE(sub_8251D9C8, 3)
BF_FROZEN_STATE(sub_82513958, 4)
BF_FROZEN_STATE(sub_82514198, 6)
#undef BF_FROZEN_STATE
