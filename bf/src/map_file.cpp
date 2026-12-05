// A custom map's file: map_file.h. Read and written with toml++ (the SDK's), written by hand so the file is the same
// bytes for the same map on every PC (its hash is the map's identity).

#include "map_file.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#if defined(_WIN32)
#include <io.h>  // _commit
#else
#include <unistd.h>  // fsync
#endif

// toml++ 3.4.0's parser assumes, in a release build, conditions a damaged file can break: "[=" (two bytes) reaches
// parse_key with neither a key character nor a quote, where TOML_ASSERT_ASSUME becomes the compiler's assume, so the
// branch that reports the error may be compiled away (undefined behaviour in every player's game that reads a map a
// server sent; found by bf/tests/map_file_fuzz.cpp, 26 Nov). Here the assumptions are only checks the parser already
// makes (it reports "expected bare key ..." when not assumed), and toml++ is built without exceptions so its parser
// sits in its own namespace (impl_noex), apart from the SDK's assuming copy (rexruntime.lib: impl_ex, as long as the
// SDK is built with exceptions). The utf8 reader below the parser is shared inline code; its assumptions are the
// reader's own bookkeeping, not anything a file's bytes decide.
// SDK v0.11 (29 Nov 2026): other files include toml++ with its default settings (compat/cvar.cpp, with exceptions).
// The library is header only, so two settings of its inline code under the same names is a clash the linker settles
// by keeping one: on v0.11 the game read every map as "format 0" and a test linking the two the other way round
// crashed (F:/mebuild/tests11/odr). This file's copy is under a name of its own: every toml++ name here, its
// parser's included, is bf1943_map_toml (the macro below renames the library's top namespace in this file only).
#define toml bf1943_map_toml
#define TOML_EXCEPTIONS 0
#include <toml++/impl/preprocessor.hpp>
#undef TOML_ASSERT_ASSUME
#define TOML_ASSERT_ASSUME(expr) static_cast<void>(0)
#include <toml++/toml.hpp>

#include "update_sha256.h"
#include "../third_party/miniz/miniz.h"

namespace fs = std::filesystem;

namespace bf1943::maps {
namespace {

std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') out += '\\', out += char(c);
    else if (c == '\n') out += "\\n";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20) {
      char b[8];
      std::snprintf(b, sizeof(b), "\\u%04x", c);
      out += b;
    } else out += char(c);
  }
  return out + "\"";
}
// Numbers to the millimetre and the tenth of a millidegree: enough, and the same text everywhere.
std::string Num(double v) {
  char b[32];
  std::snprintf(b, sizeof(b), "%.3f", std::round(v * 1000.0) / 1000.0);
  std::string s = b;
  if (s == "-0.000") s = "0.000";
  while (s.size() > 1 && s.back() == '0') s.pop_back();
  if (s.back() == '.') s += '0';
  return s;
}
template <size_t N>
std::string Vec(const std::array<double, N>& v) {
  std::string s = "[";
  for (size_t i = 0; i < N; ++i) s += (i ? ", " : "") + Num(v[i]);
  return s + "]";
}

// A TOML number as written bare: -?(0|[1-9][0-9]*)(.[0-9]+)? (".5", "5.", "007" or "1.2.3" were written bare and the
// saved file could not be read again).
// Only what reads back as the same text: at most 15 whole digits (toml++ refuses an integer past int64) and 3 decimals
// (numbers are read back to the millimetre: "1.2345" came back "1.235"); others are kept quoted, as written.
bool TomlNumber(const std::string& v) {
  size_t i = v.size() > 0 && v[0] == '-' ? 1 : 0;
  const size_t start = i;
  while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
  if (i == start || i - start > 15 || (v[start] == '0' && i - start > 1)) return false;
  if (i == v.size()) return v != "-0";
  if (v[i] != '.') return false;
  const size_t frac = ++i;
  while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
  return i > frac && i - frac <= 3 && v[i - 1] != '0' && i == v.size();
}

std::string Inline(const Props& p) {
  std::string s = "{";
  for (size_t i = 0; i < p.size(); ++i) {
    const std::string& v = p[i].second;
    const bool plain = v == "true" || v == "false" || TomlNumber(v);
    s += (i ? ", " : " ") + p[i].first + " = " + (plain ? v : Quote(v));
  }
  return s + (p.empty() ? "}" : " }");
}
Props ReadProps(const toml::node_view<const toml::node>& n) {
  Props out;
  if (const toml::table* t = n.as_table())
    for (const auto& [k, v] : *t) {
      std::string text;
      if (v.is_boolean()) text = *v.value<bool>() ? "true" : "false";
      else if (v.is_integer()) text = std::to_string(*v.value<int64_t>());
      else if (v.is_floating_point()) {
        const double d = *v.value<double>();
        if (std::isfinite(d)) text = Num(d);  // nan and inf: not a value the game's fields take (left unchanged)
      }
      else if (auto s = v.value<std::string>()) text = *s;
      if (!text.empty()) out.emplace_back(std::string(k.str()), text);
    }
  return out;
}

template <size_t N>
void ReadVec(const toml::node_view<const toml::node>& n, std::array<double, N>& out) {
  if (const toml::array* a = n.as_array())
    for (size_t i = 0; i < N && i < a->size(); ++i) out[i] = (*a)[i].value_or(0.0);
}
std::string Str(const toml::node_view<const toml::node>& n, const std::string& def = {}) {
  return n.value_or(def);
}
double Dbl(const toml::node_view<const toml::node>& n, double def) { return n.value_or(def); }
EditorMeta ReadMeta(const toml::node_view<const toml::node>& n) {
  EditorMeta e;
  e.label = Str(n["label"]), e.group = Str(n["group"]);
  e.hidden = n["hidden"].value_or(false), e.locked = n["locked"].value_or(false);
  e.unit = n["unit"].value_or(false);
  return e;
}
// A record's keys outside known, as TOML lines (plain values and inline arrays; a table inside a record is not kept).
std::string KeptOf(const toml::node& n, std::initializer_list<std::string_view> known) {
  const toml::table* t = n.as_table();
  if (!t) return {};
  toml::table keep;
  for (const auto& [k, v] : *t) {
    if (std::find(known.begin(), known.end(), k.str()) != known.end()) continue;
    const toml::array* arr = v.as_array();
    if (v.is_table() || (arr && !arr->empty() && arr->is_array_of_tables())) continue;
    keep.insert(k, v);
  }
  if (keep.empty()) return {};
  std::ostringstream o;
  o << keep;
  std::string s = o.str();
  if (!s.empty() && s.back() != '\n') s += '\n';
  return s;
}
std::string MetaText(const EditorMeta& e) {
  std::string t;
  if (!e.label.empty()) t += "label = " + Quote(e.label) + "\n";
  if (!e.group.empty()) t += "group = " + Quote(e.group) + "\n";
  if (e.hidden) t += "hidden = true\n";
  if (e.locked) t += "locked = true\n";
  if (e.unit) t += "unit = true\n";
  t += e.kept;
  return t;
}

}  // namespace

bool PaintLayerKnown(const std::string& layer) {
  return layer == "dirt" || layer == "grass" || layer == "sand" || layer == "dirtyard" || layer == "concrete";
}

double TerrainWork(const std::vector<Stroke>& strokes) {
  double w = 0;
  for (const Stroke& st : strokes) {
    const double r = std::isfinite(st.radius) ? std::clamp(st.radius, 1.0, 500.0) : 500.0;
    w += r * r * (st.shape == "smooth" ? 4.0 : st.shape == "erode" ? 32.0 : 1.0);  // smooth reads 25 neighbours a cell; erode up to 80 passes
  }
  return w;
}

namespace {
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string Base64(const std::vector<uint8_t>& in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    const uint32_t v = uint32_t(in[i]) << 16 | (i + 1 < in.size() ? uint32_t(in[i + 1]) << 8 : 0) |
                       (i + 2 < in.size() ? in[i + 2] : 0);
    out += kB64[v >> 18 & 63], out += kB64[v >> 12 & 63];
    out += i + 1 < in.size() ? kB64[v >> 6 & 63] : '=';
    out += i + 2 < in.size() ? kB64[v & 63] : '=';
  }
  return out;
}
bool Unbase64(const std::string& in, std::vector<uint8_t>& out) {
  if (in.size() % 4) return false;
  out.clear();
  out.reserve(in.size() / 4 * 3);
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
  };
  for (size_t i = 0; i < in.size(); i += 4) {
    int v[4];
    for (int k = 0; k < 4; ++k) {
      v[k] = in[i + k] == '=' && i + 4 == in.size() && k >= 2 ? 0 : val(in[i + k]);
      if (v[k] < 0) return false;
    }
    const uint32_t w = uint32_t(v[0]) << 18 | uint32_t(v[1]) << 12 | uint32_t(v[2]) << 6 | uint32_t(v[3]);
    out.push_back(uint8_t(w >> 16));
    if (in[i + 2] != '=') out.push_back(uint8_t(w >> 8));
    if (in[i + 3] != '=') out.push_back(uint8_t(w));
  }
  return true;
}
}  // namespace

// Each row's first height, then each cell's difference from the one before it (wrapping, u16 little endian): ground
// changes little cell to cell, so the deflated rows are a few times smaller than the heights.
std::string HeightmapText(const Heightmap& hm) {
  if (hm.Empty() || hm.h->size() != size_t(hm.size) * hm.size) return {};
  const std::vector<uint16_t>& h = *hm.h;
  std::vector<uint8_t> raw(h.size() * 2);
  for (int z = 0; z < hm.size; ++z)
    for (int x = 0; x < hm.size; ++x) {
      const size_t i = size_t(z) * hm.size + x;
      const uint16_t d = x ? uint16_t(h[i] - h[i - 1]) : h[i];
      raw[i * 2] = uint8_t(d), raw[i * 2 + 1] = uint8_t(d >> 8);
    }
  mz_ulong n = mz_compressBound(mz_ulong(raw.size()));
  std::vector<uint8_t> packed(n);
  if (mz_compress2(packed.data(), &n, raw.data(), mz_ulong(raw.size()), 9) != MZ_OK) return {};
  packed.resize(n);
  return Base64(packed);
}
bool HeightmapFromText(const std::string& text, int size, Heightmap& out) {
  if (size < kHeightmapMin || size > kHeightmapMax || text.size() > 6u * 1024 * 1024) return false;
  std::vector<uint8_t> packed;
  if (!Unbase64(text, packed)) return false;
  std::vector<uint8_t> raw(size_t(size) * size * 2);
  mz_ulong n = mz_ulong(raw.size());
  if (mz_uncompress(raw.data(), &n, packed.data(), mz_ulong(packed.size())) != MZ_OK || n != raw.size()) return false;
  auto h = std::make_shared<std::vector<uint16_t>>(size_t(size) * size, uint16_t(0));
  for (int z = 0; z < size; ++z)
    for (int x = 0; x < size; ++x) {
      const size_t i = size_t(z) * size + x;
      const uint16_t d = uint16_t(raw[i * 2] | raw[i * 2 + 1] << 8);
      (*h)[i] = x ? uint16_t((*h)[i - 1] + d) : d;
    }
  out.size = size, out.h = std::move(h);
  return true;
}

std::string Unsound(const Map& m) {
  bool finite = true;
  auto num = [&](double v) { finite = finite && std::isfinite(v) && std::fabs(v) <= kMaxCoordinate; };
  auto vec = [&](const auto& a) {
    for (double v : a) num(v);
  };
  for (const auto& p : m.area) vec(p);
  vec(m.camera), vec(m.camera_angles);
  for (const auto& vw : m.views) vec(vw);
  for (const Flag& f : m.flags) {
    vec(f.pos), num(f.radius);
    for (const Spawn& sp : f.spawns) vec(sp.pos), num(sp.yaw);
  }
  for (const Stroke& st : m.terrain) vec(st.pos), num(st.radius), num(st.amount), num(st.hardness);
  for (const GroundPaint& gp : m.paint) vec(gp.pos), num(gp.radius), num(gp.hardness), num(gp.strength);
  for (const LevelFlag& lf : m.level_flags) vec(lf.pos);
  for (const Moved& mv : m.moved) vec(mv.pos), vec(mv.rot);
  for (const Vehicle& v : m.vehicles) vec(v.pos), vec(v.rot), num(v.respawn);
  for (const Object& o : m.objects) vec(o.pos), vec(o.rot);
  if (m.world.set) {
    const World& w = m.world;
    for (double v : {w.hour, w.day_minutes, w.cloud_cover, w.cloud_rate, w.weather, w.fog, w.ground_fog, w.wind, w.cloud_height})
      num(v);
  }
  if (!finite) return "The map file has a number that is not one (nan or inf) or is far off the map.";
  if (m.world.set) {
    const World& w = m.world;
    auto unit = [](double v) { return v >= 0 && v <= 1; };
    if (w.hour < 0 || w.hour > 24 || w.day_minutes < 0 || w.day_minutes > 1440 || !unit(w.cloud_cover) ||
        !unit(w.cloud_rate) || !unit(w.weather) || !unit(w.fog) || !unit(w.ground_fog) || !unit(w.wind) ||
        w.cloud_height < 200 || w.cloud_height > 1500)
      return "The map's world (time, clouds, weather, fog, wind) is out of range.";
  }
  // Text that goes into the level as the game's own names: their shapes only (as tools/add_map.py checks them).
  auto only = [](const std::string& s, size_t most, const char* extra, bool upper, bool lower) {
    if (s.size() > most) return false;
    for (unsigned char c : s) {
      const bool ok = (c >= '0' && c <= '9') || (upper && c >= 'A' && c <= 'Z') || (lower && c >= 'a' && c <= 'z') ||
                      (c && std::strchr(extra, c));
      if (!ok) return false;
    }
    return true;
  };
  auto team = [](const std::string& t) { return t == "us" || t == "japan" || t == "neutral"; };
  auto letter = [](const std::string& l) { return l.size() == 1 && l[0] >= 'A' && l[0] <= 'Z'; };
  auto path = [&](const std::string& p) {
    const bool top = p.rfind("objects/", 0) == 0 || p.rfind("effects/", 0) == 0 || p.rfind("fx/", 0) == 0 ||
                     p.rfind("sound/", 0) == 0;
    return top && p.find("..") == std::string::npos && only(p, 200, "_/-.", false, true);
  };
  auto props = [&](const Props& ps) {
    for (const auto& [k, v] : ps)
      if (k.empty() || !only(k, 64, "_", true, true) || v.size() > 32) return false;
    return true;
  };
  if (m.name.size() > 80 || m.author.size() > 80 || m.description.size() > 1000 || !only(m.mode, 32, "_", false, true) ||
      !only(m.base, 40, "_", false, true))
    return "The map's name, author, description, mode or base level is too long or not as the editor writes it.";
  for (const Flag& f : m.flags)
    if (!letter(f.letter) || !only(f.name, 64, "_ ", true, false) || !team(f.owner) || !props(f.props))
      return "Flag " + f.letter.substr(0, 8) + " is not as the editor writes one (its letter, name, owner or properties).";
  for (const Vehicle& v : m.vehicles)
    if (!only(v.type, 80, "_-+", false, true) || v.type.empty() || !team(v.team) || (!v.flag.empty() && !letter(v.flag)) ||
        !props(v.props))
      return "A vehicle spawner is not as the editor writes one (its kind, team, flag or properties).";
  for (size_t i = 0; i < m.objects.size(); ++i)
    if (!path(m.objects[i].type))
      return "Object " + std::to_string(i + 1) + " is not one of the game's (its kind is not a game path).";
  auto meta = [&](const EditorMeta& e) {
    // A group is a folder's: a unit with no folder is not one the editor writes.
    return only(e.label, kMaxLabel, " _-.", true, true) && only(e.group, kMaxLabel, " _-./", true, true) &&
           (!e.unit || !e.group.empty());
  };
  for (const Object& ob : m.objects) {
    if (!meta(ob.meta)) return "A placed object's name or folder is not as the editor writes one.";
    // A look: "default", or a reference inside the blueprint's own folder (lower case letters, digits, _ - /).
    if (!ob.look.empty() && ob.look != "default") {
      const std::string folder = ob.type.substr(0, ob.type.rfind('/') + 1);
      bool ok = ob.look.size() <= 200 && !folder.empty() && ob.look.rfind(folder, 0) == 0 &&
                ob.look.find("..") == std::string::npos;
      for (char c : ob.look) ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '/');
      if (!ok) return "A placed object's look is not one of its blueprint's.";
    }
  }
  for (const Vehicle& v : m.vehicles)
    if (!meta(v.meta)) return "A vehicle spawner's name or folder is not as the editor writes one.";
  for (const std::string& id : m.removed)
    if (!only(id, 64, "-", false, true)) return "A removed thing's id is not one of the level's.";
  for (const Moved& mv : m.moved)
    if (!only(mv.id, 64, "-", false, true) || !props(mv.props)) return "A moved thing's id or properties are not the level's.";
  for (const LevelFlag& lf : m.level_flags)
    if (!only(lf.id, 64, "-", false, true) || !only(lf.name, 64, "_ ", true, false) ||
        (!lf.owner.empty() && !team(lf.owner)) || !props(lf.props))
      return "A change to one of the level's flags is not as the editor writes one.";
  for (const Stroke& st : m.terrain)
    if ((st.shape != "raise" && st.shape != "lower" && st.shape != "flatten" && st.shape != "smooth" &&
         st.shape != "level" && st.shape != "noise" && st.shape != "erode") ||
        !(st.hardness >= 0 && st.hardness <= 0.95))
      return "A terrain stroke's shape is not raise, lower, flatten, smooth, level, noise or erode (or its hardness is not 0 to "
             "0.95).";
  if (m.paint.size() > kMaxPaint)
    return "The map paints the ground more than " + std::to_string(kMaxPaint) + " times (fewer, larger dabs).";
  for (const GroundPaint& gp : m.paint)
    if (!PaintLayerKnown(gp.layer) || !(gp.radius >= 0.5 && gp.radius <= 100) ||
        !(gp.hardness >= 0 && gp.hardness <= 0.95) || !(gp.strength >= 0.05 && gp.strength <= 1))
      return "A ground paint dab's layer is not dirt, grass, sand, dirtyard or concrete (or its radius is not 0.5 to "
             "100 m, its hardness 0 to 0.95, its strength 0.05 to 1).";
  if (!props(m.rules_us) || !props(m.rules_japan)) return "A team's rules are not as the editor writes them.";
  if (m.tickets_us < 0 || m.tickets_us > 100000 || m.tickets_japan < 0 || m.tickets_japan > 100000)
    return "A team's tickets are not 0 to 100000.";
  if (m.flags.size() > kMaxFlags) return "The map has more than " + std::to_string(kMaxFlags) + " flags of its own.";
  for (size_t i = 0; i < m.flags.size(); ++i)  // a letter once (a vehicle spawner belongs to a flag by its letter)
    for (size_t j = 0; j < i; ++j)
      if (m.flags[i].letter == m.flags[j].letter) return "The map has two flags lettered " + m.flags[i].letter + ".";
  if (m.objects.size() + m.vehicles.size() > kMaxPlaced)
    return "The map places more than " + std::to_string(kMaxPlaced) + " objects and vehicle spawners (the game's limit).";
  for (const Flag& f : m.flags)
    if (f.spawns.size() > kMaxSpawnsPerFlag)
      return "Flag " + f.letter + " has more than " + std::to_string(kMaxSpawnsPerFlag) + " soldier spawns.";
  if (m.area.size() > kMaxAreaPoints)
    return "The map's playable area has more than " + std::to_string(kMaxAreaPoints) + " points.";
  // The level's own things changed: a level has some tens of flags and some thousands of objects; a file with far
  // more (100000 flag entries in 4 MB) only makes every player's build of the level run for minutes.
  if (m.level_flags.size() > kMaxLevelFlags)
    return "The map changes more than " + std::to_string(kMaxLevelFlags) + " of the level's flags.";
  if (m.moved.size() > kMaxLevelObjects || m.removed.size() > kMaxLevelObjects)
    return "The map moves or removes more than " + std::to_string(kMaxLevelObjects) + " of the level's objects.";
  for (const Flag& f : m.flags)
    if (!(f.radius > 0 && f.radius <= 500))
      return "Flag " + f.letter + "'s capture radius is not above 0 and at most 500 m.";
  if (!m.heightmap.Empty() &&
      (m.heightmap.size < kHeightmapMin || m.heightmap.size > kHeightmapMax ||
       m.heightmap.h->size() != size_t(m.heightmap.size) * m.heightmap.size || !(m.heightmap.blend >= 0) ||
       !(m.heightmap.blend <= 1)))
    return "The map's imported heightmap is not as the editor writes one (16 to 1024 heights a side, blend 0 to 1).";
  if (TerrainWork(m.terrain) > kTerrainWorkMax)
    return "The map's terrain shaping is more than a map may hold (fewer or smaller strokes).";
  return {};
}

std::string PropValue(const Props& p, const std::string& field) {
  for (const auto& [k, v] : p)
    if (k == field) return v;
  return {};
}
void SetPropValue(Props& p, const std::string& field, const std::string& value) {
  for (auto it = p.begin(); it != p.end(); ++it)
    if (it->first == field) {
      if (value.empty()) p.erase(it);
      else it->second = value;
      return;
    }
  if (!value.empty()) p.emplace_back(field, value);
}

size_t Clamp(Map& m) {
  size_t n = 0;
  auto c = [&](double& v, double lo, double hi) {
    const double was = v;
    v = std::isnan(v) ? lo : std::clamp(v, lo, hi);
    n += v != was || std::isnan(was);
  };
  if (m.world.set) {
    World& w = m.world;
    c(w.hour, 0, 24), c(w.day_minutes, 0, 1440), c(w.cloud_cover, 0, 1), c(w.cloud_rate, 0, 1), c(w.weather, 0, 1);
    c(w.fog, 0, 1), c(w.ground_fog, 0, 1), c(w.wind, 0, 1), c(w.cloud_height, 200, 1500);
  }
  // (only what Unsound refuses: a stroke's radius and amount need only be numbers within the coordinate limit)
  for (Stroke& st : m.terrain)
    c(st.hardness, 0, 0.95), c(st.radius, -kMaxCoordinate, kMaxCoordinate), c(st.amount, -kMaxCoordinate, kMaxCoordinate);
  for (GroundPaint& gp : m.paint) c(gp.radius, 0.5, 100), c(gp.hardness, 0, 0.95), c(gp.strength, 0.05, 1);
  if (!m.heightmap.Empty()) c(m.heightmap.blend, 0, 1);
  for (Flag& f : m.flags) c(f.radius, 1, 500);
  for (double& v : m.camera) c(v, -kMaxCoordinate, kMaxCoordinate);
  for (double& v : m.camera_angles) c(v, -kMaxCoordinate, kMaxCoordinate);
  for (auto& vw : m.views)
    for (double& v : vw) c(v, -kMaxCoordinate, kMaxCoordinate);
  return n;
}

bool ValidId(const std::string& id) {
  // Never "__": custom_maps.cpp's second name for a map ends "__e".
  if (id.empty() || id.size() > 40 || id.find("__") != std::string::npos) return false;
  for (char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
  return true;
}

std::string ToText(const Map& m) {
  std::ostringstream o;
  o << "# Battlefield 1943 Reborn custom map (made with the map editor). Only our own placements and settings: every\n"
       "# player's game builds the level from its own game files.\n";
  o << "format = " << m.format << "\n";
  o << "id = " << Quote(m.id) << "\n";
  o << "name = " << Quote(m.name) << "\n";
  o << "description = " << Quote(m.description) << "\n";
  o << "author = " << Quote(m.author) << "\n";
  o << "base = " << Quote(m.base) << "\n";
  o << "mode = " << Quote(m.mode) << "\n";
  o << "tickets_us = " << m.tickets_us << "\n";
  o << "tickets_japan = " << m.tickets_japan << "\n";
  if (!m.rules_us.empty()) o << "rules_us = " << Inline(m.rules_us) << "\n";
  if (!m.rules_japan.empty()) o << "rules_japan = " << Inline(m.rules_japan) << "\n";
  o << "keep_base_objects = " << (m.keep_base_objects ? "true" : "false") << "\n";
  o << "keep_base_flags = " << (m.keep_base_flags ? "true" : "false") << "\n";
  // Written only when off (maps made before these keep them).
  if (!m.keep_base_trees) o << "keep_base_trees = false\n";
  if (!m.keep_base_bushes) o << "keep_base_bushes = false\n";
  if (!m.keep_base_rocks) o << "keep_base_rocks = false\n";
  if (!m.area.empty()) {
    o << "area = [";
    for (size_t i = 0; i < m.area.size(); ++i) o << (i ? ", " : "") << Vec(m.area[i]);
    o << "]\n";
  }
  o << "removed = [";
  for (size_t i = 0; i < m.removed.size(); ++i) o << (i ? ", " : "") << Quote(m.removed[i]);
  o << "]\n";
  o << "camera = " << Vec(m.camera) << "\n";
  o << "camera_angles = " << Vec(m.camera_angles) << "\n";
  {
    bool any = false;
    for (const auto& vw : m.views) any = any || vw[0] != 0 || vw[1] != 0 || vw[2] != 0;
    if (any) {
      o << "views = [";
      for (size_t i = 0; i < m.views.size(); ++i) o << (i ? ", " : "") << Vec(m.views[i]);
      o << "]\n";
    }
  }
  if (!m.kept_keys.empty()) o << "# kept from the file (this version does not use them)\n" << m.kept_keys << "\n";
  if (m.world.set) {
    const World& w = m.world;
    o << "\n[world]\nday_night = " << (w.day_night ? "true" : "false") << "\nhour = " << Num(w.hour)
      << "\nday_minutes = " << Num(w.day_minutes) << "\ncloud_cover = " << Num(w.cloud_cover)
      << "\ncloud_rate = " << Num(w.cloud_rate) << "\nweather = " << Num(w.weather) << "\nfog = " << Num(w.fog)
      << "\nground_fog = " << Num(w.ground_fog) << "\nwind = " << Num(w.wind) << "\ncloud_height = " << Num(w.cloud_height)
      << "\n";
  }
  for (const Flag& f : m.flags) {
    o << "\n[[flag]]\nletter = " << Quote(f.letter) << "\nname = " << Quote(f.name) << "\npos = " << Vec(f.pos)
      << "\nradius = " << Num(f.radius) << "\nowner = " << Quote(f.owner) << "\nbase = " << (f.base ? "true" : "false")
      << "\n";
    if (!f.spawning) o << "spawning = false\n";  // written only when off: older files read the same
    if (!f.props.empty()) o << "props = " << Inline(f.props) << "\n";
    for (const Spawn& s : f.spawns) o << "[[flag.spawn]]\npos = " << Vec(s.pos) << "\nyaw = " << Num(s.yaw) << "\n";
  }
  if (!m.heightmap.Empty())
    o << "\n[heightmap]\nsize = " << m.heightmap.size << "\nblend = " << Num(m.heightmap.blend) << "\ndata = \""
      << HeightmapText(m.heightmap) << "\"\n";
  for (const Stroke& st : m.terrain)
    o << "\n[[terrain]]\nshape = " << Quote(st.shape) << "\npos = " << Vec(st.pos) << "\nradius = " << Num(st.radius)
      << "\namount = " << Num(st.amount) << "\n" << (st.hardness > 0 ? "hardness = " + Num(st.hardness) + "\n" : std::string())
      << (st.square ? "square = true\n" : "");
  for (const GroundPaint& gp : m.paint)
    o << "\n[[paint]]\nlayer = " << Quote(gp.layer) << "\npos = " << Vec(gp.pos) << "\nradius = " << Num(gp.radius)
      << "\nhardness = " << Num(gp.hardness) << "\n"
      << (gp.strength < 1 ? "strength = " + Num(gp.strength) + "\n" : std::string()) << (gp.erase ? "erase = true\n" : "");
  for (const LevelFlag& lf : m.level_flags) {
    o << "\n[[level_flag]]\nid = " << Quote(lf.id) << "\n";
    if (lf.moved) o << "pos = " << Vec(lf.pos) << "\n";
    if (!lf.name.empty()) o << "name = " << Quote(lf.name) << "\n";
    if (!lf.owner.empty()) o << "owner = " << Quote(lf.owner) << "\n";
    if (!lf.props.empty()) o << "props = " << Inline(lf.props) << "\n";
    if (!lf.spawning) o << "spawning = false\n";  // written only when off: older files read the same
  }
  for (const Moved& mv : m.moved) {
    o << "\n[[moved]]\nid = " << Quote(mv.id) << "\npos = " << Vec(mv.pos) << "\nrot = " << Vec(mv.rot) << "\n";
    if (!mv.props.empty()) o << "props = " << Inline(mv.props) << "\n";
  }
  for (const Vehicle& v : m.vehicles)
    o << "\n[[vehicle]]\ntype = " << Quote(v.type) << "\npos = " << Vec(v.pos) << "\nrot = " << Vec(v.rot)
      << "\nteam = " << Quote(v.team) << "\nflag = " << Quote(v.flag) << "\nrespawn = " << Num(v.respawn) << "\n"
      << (v.props.empty() ? std::string() : "props = " + Inline(v.props) + "\n") << MetaText(v.meta);
  for (const Object& b : m.objects)
    o << "\n[[object]]\ntype = " << Quote(b.type) << "\npos = " << Vec(b.pos) << "\nrot = " << Vec(b.rot) << "\n"
      << (b.look.empty() ? std::string() : "look = " + Quote(b.look) + "\n") << MetaText(b.meta);
  if (!m.kept_tables.empty()) o << "\n# kept from the file (this version does not use them)\n" << m.kept_tables << "\n";
  return o.str();
}

bool Save(const fs::path& path, const Map& m, std::string* why) {
  // Never a file Load would refuse.
  if (const std::string bad = Unsound(m); !bad.empty()) {
    if (why) *why = bad;
    return false;
  }
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  fs::path tmp = path;
  tmp += ".tmp";
  {
    // Written whole, flushed to the disk and its size checked before it replaces the map: a buffered stream's last
    // chunk lost on a full disk went unseen, and the rename then put a short file (still valid TOML, objects missing)
    // over the real map.
    const std::string text = ToText(m);
    auto fail = [&](const char* what) {
      if (why) *why = std::string("The map could not be ") + what + " (" + tmp.string() + "): is the disk full?";
      std::error_code ec2;
      fs::remove(tmp, ec2);
      return false;
    };
#if defined(_WIN32)
    FILE* f = _wfopen(tmp.c_str(), L"wb");
#else
    FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
    if (!f) return fail("written");
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
#if defined(_WIN32)
    ok = ok && _commit(_fileno(f)) == 0;
#else
    ok = ok && fsync(fileno(f)) == 0;
#endif
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) return fail("written");
    if (fs::file_size(tmp, ec) != text.size() || ec) return fail("written whole");
  }
  fs::rename(tmp, path, ec);
  if (ec && why) *why = "The map could not be saved as " + path.string();
  return !ec;
}

bool Load(const fs::path& path, Map& m, std::string* why) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (why) *why = "The map file " + path.string() + " could not be opened.";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string text = ss.str();
  toml::table t;
#if TOML_EXCEPTIONS
  try {
    t = toml::parse(text, path.string());
  } catch (const toml::parse_error& e) {
    if (why) *why = std::string("The map file is not valid: ") + std::string(e.description());
    return false;
  }
#else
  toml::parse_result r = toml::parse(text, path.string());
  if (!r) {
    if (why) *why = std::string("The map file is not valid: ") + std::string(r.error().description());
    return false;
  }
  t = std::move(r).table();
#endif
  const toml::node_view<const toml::node> v{static_cast<const toml::node*>(&t)};
  m = Map{};
  m.format = int(v["format"].value_or(int64_t(0)));
  if (m.format < 1 || m.format > kFormat) {
    if (why) *why = "This map was made by a newer version of the game (map format " + std::to_string(m.format) + ").";
    return false;
  }
  {
    // Keys this version does not read: kept to be written back (Map::kept_keys, kept_tables).
    static const char* kKnown[] = {"format", "id", "name", "description", "author", "base", "mode", "tickets_us",
                                   "tickets_japan", "rules_us", "rules_japan", "keep_base_objects", "keep_base_flags",
                                   "keep_base_trees", "keep_base_bushes", "keep_base_rocks", "area", "removed", "views",
                                   "camera", "camera_angles", "world", "flag", "heightmap", "terrain", "paint",
                                   "level_flag", "moved", "vehicle", "object"};
    toml::table keys, tables;
    for (const auto& [k, node] : t) {
      const std::string key(k.str());
      if (std::any_of(std::begin(kKnown), std::end(kKnown), [&](const char* x) { return key == x; })) continue;
      const toml::array* arr = node.as_array();
      const bool table_like = node.is_table() || (arr && !arr->empty() && arr->is_array_of_tables());
      (table_like ? tables : keys).insert(k, node);
    }
    if (!keys.empty()) {
      std::ostringstream ks;
      ks << keys;
      m.kept_keys = ks.str();
    }
    if (!tables.empty()) {
      std::ostringstream ts;
      ts << tables;
      m.kept_tables = ts.str();
    }
  }
  m.id = Str(v["id"]);
  m.name = Str(v["name"]);
  m.description = Str(v["description"]);
  m.author = Str(v["author"]);
  m.base = Str(v["base"]);
  m.mode = Str(v["mode"], "conquest");
  // Out of range: -1, which Unsound refuses (a cast would wrap a huge count into range).
  auto tickets = [](int64_t t) { return t < 0 || t > 100000 ? -1 : int(t); };
  m.tickets_us = tickets(v["tickets_us"].value_or(int64_t(0)));
  m.tickets_japan = tickets(v["tickets_japan"].value_or(int64_t(0)));
  m.rules_us = ReadProps(v["rules_us"]);
  m.rules_japan = ReadProps(v["rules_japan"]);
  m.keep_base_objects = v["keep_base_objects"].value_or(true);
  m.keep_base_flags = v["keep_base_flags"].value_or(true);
  m.keep_base_trees = v["keep_base_trees"].value_or(true);
  m.keep_base_bushes = v["keep_base_bushes"].value_or(true);
  m.keep_base_rocks = v["keep_base_rocks"].value_or(true);
  if (const toml::array* a = v["area"].as_array())
    for (const toml::node& n : *a) {
      std::array<double, 3> p{};
      ReadVec(toml::node_view<const toml::node>{&n}, p);
      m.area.push_back(p);
    }
  if (const toml::array* a = v["removed"].as_array())
    for (const toml::node& n : *a)
      if (auto s = n.value<std::string>()) m.removed.push_back(*s);
  ReadVec(v["camera"], m.camera);
  ReadVec(v["camera_angles"], m.camera_angles);
  if (const toml::array* a = v["views"].as_array())
    for (size_t i = 0; i < a->size() && i < m.views.size(); ++i)
      ReadVec(toml::node_view<const toml::node>{a->get(i)}, m.views[i]);
  if (v["world"].as_table()) {
    const auto w = v["world"];
    World& o = m.world;
    o.set = true;
    o.day_night = w["day_night"].value_or(false);
    o.hour = Dbl(w["hour"], 16), o.day_minutes = Dbl(w["day_minutes"], 0), o.cloud_cover = Dbl(w["cloud_cover"], 0.35);
    o.cloud_rate = Dbl(w["cloud_rate"], 0.33), o.weather = Dbl(w["weather"], 0), o.fog = Dbl(w["fog"], 0);
    o.ground_fog = Dbl(w["ground_fog"], 0), o.wind = Dbl(w["wind"], 0.3), o.cloud_height = Dbl(w["cloud_height"], 450);
  }
  if (v["heightmap"].as_table()) {
    const auto hv = v["heightmap"];
    const int size = int(hv["size"].value_or(int64_t(0)));
    if (!HeightmapFromText(Str(hv["data"]), size, m.heightmap)) {
      if (why) *why = "The map's imported heightmap could not be read (its size or data is not as the editor writes them).";
      return false;
    }
    m.heightmap.blend = Dbl(hv["blend"], 1);
  }
  if (!ValidId(m.id)) {
    if (why) *why = "The map's id must be lower case letters, digits and _ (it is \"" + m.id + "\").";
    return false;
  }
  if (const toml::array* a = v["flag"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> fv{&n};
      Flag fl;
      fl.letter = Str(fv["letter"]);
      fl.name = Str(fv["name"]);
      ReadVec(fv["pos"], fl.pos);
      fl.radius = Dbl(fv["radius"], 20);
      fl.owner = Str(fv["owner"], "neutral");
      fl.base = fv["base"].value_or(false);
      fl.spawning = fv["spawning"].value_or(true);
      fl.props = ReadProps(fv["props"]);
      if (const toml::array* sp = fv["spawn"].as_array())
        for (const toml::node& sn : *sp) {
          const toml::node_view<const toml::node> sv{&sn};
          Spawn s;
          ReadVec(sv["pos"], s.pos);
          s.yaw = Dbl(sv["yaw"], 0);
          fl.spawns.push_back(s);
        }
      m.flags.push_back(std::move(fl));
    }
  if (const toml::array* a = v["terrain"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> tv{&n};
      Stroke st;
      st.shape = Str(tv["shape"], "raise");
      ReadVec(tv["pos"], st.pos);
      st.radius = Dbl(tv["radius"], 10), st.amount = Dbl(tv["amount"], 2), st.hardness = Dbl(tv["hardness"], 0);
      st.square = tv["square"].value_or(false);
      m.terrain.push_back(std::move(st));
    }
  if (const toml::array* a = v["paint"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> pv{&n};
      GroundPaint gp;
      gp.layer = Str(pv["layer"], "dirt");
      ReadVec(pv["pos"], gp.pos);
      gp.radius = Dbl(pv["radius"], 3), gp.hardness = Dbl(pv["hardness"], 0.5), gp.strength = Dbl(pv["strength"], 1);
      gp.erase = pv["erase"].value_or(false);
      m.paint.push_back(std::move(gp));
    }
  if (const toml::array* a = v["level_flag"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> fv{&n};
      LevelFlag lf;
      lf.id = Str(fv["id"]);
      if (fv["pos"]) lf.moved = true, ReadVec(fv["pos"], lf.pos);
      lf.name = Str(fv["name"]);
      lf.owner = Str(fv["owner"]);
      lf.props = ReadProps(fv["props"]);
      lf.spawning = fv["spawning"].value_or(true);
      if (!lf.id.empty()) m.level_flags.push_back(std::move(lf));
    }
  if (const toml::array* a = v["moved"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> mv{&n};
      Moved mo;
      mo.id = Str(mv["id"]);
      ReadVec(mv["pos"], mo.pos);
      ReadVec(mv["rot"], mo.rot);
      mo.props = ReadProps(mv["props"]);
      if (!mo.id.empty()) m.moved.push_back(std::move(mo));
    }
  if (const toml::array* a = v["vehicle"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> vv{&n};
      Vehicle ve;
      ve.type = Str(vv["type"]);
      ReadVec(vv["pos"], ve.pos);
      ReadVec(vv["rot"], ve.rot);
      ve.team = Str(vv["team"], "neutral");
      ve.flag = Str(vv["flag"]);
      ve.respawn = Dbl(vv["respawn"], 0);
      ve.props = ReadProps(vv["props"]);
      ve.meta = ReadMeta(vv);
      ve.meta.kept = KeptOf(n, {"type", "pos", "rot", "team", "flag", "respawn", "props", "label", "group", "hidden",
                                "locked", "unit"});
      m.vehicles.push_back(std::move(ve));
    }
  if (const toml::array* a = v["object"].as_array())
    for (const toml::node& n : *a) {
      const toml::node_view<const toml::node> ov{&n};
      Object ob;
      ob.type = Str(ov["type"]);
      ReadVec(ov["pos"], ob.pos);
      ReadVec(ov["rot"], ob.rot);
      ob.meta = ReadMeta(ov);
      ob.meta.kept = KeptOf(n, {"type", "pos", "rot", "look", "label", "group", "hidden", "locked", "unit"});
      ob.look = Str(ov["look"]);
      if (!ob.type.empty()) m.objects.push_back(std::move(ob));
    }
  // What a map may hold, checked for every reader (the editor, servers, and players' games given it by a server).
  if (const std::string bad = Unsound(m); !bad.empty()) {
    if (why) *why = bad;
    return false;
  }
  return true;
}

std::string FileHash(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  update::Sha256 sha;
  char buf[65536];
  while (f.read(buf, sizeof(buf)) || f.gcount() > 0) sha.Update(buf, size_t(f.gcount()));
  return sha.HexDigest();
}

}  // namespace bf1943::maps
