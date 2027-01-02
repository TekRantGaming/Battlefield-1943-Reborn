// Building a level archive from the player's own game files: level_build.h.

#include "level_build.h"

#include <bf/reborn/large_reads.h>  // ours
#include <bf/reborn/level_making.h>  // ours
#include <bf/reborn/player_file.h>  // ours: put_in_place

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>  // ours
#include <system_error>
#include <thread>

#include <bf/reborn/unpack.h>  // ours

#include "../third_party/miniz/miniz.h"

#ifdef _WIN32
#include <process.h>
static int BuildPid() { return _getpid(); }
#else
#include <unistd.h>
static int BuildPid() { return int(getpid()); }
#endif

namespace fs = std::filesystem;

namespace bf1943::lvl {
namespace {

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void PutBe32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(uint8_t(x >> 24)), v.push_back(uint8_t(x >> 16)), v.push_back(uint8_t(x >> 8)), v.push_back(uint8_t(x));
}

bool Gzip(const std::vector<uint8_t>& in, int level, std::vector<uint8_t>& out) {
  size_t len = 0;
  void* p = tdefl_compress_mem_to_heap(in.data(), in.size(), &len, tdefl_create_comp_flags_from_zip_params(level, -15, 0));
  if (!p) return false;
  static const uint8_t head[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0x0B};
  out.assign(head, head + 10);
  out.insert(out.end(), static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + len);
  mz_free(p);
  const uint32_t crc = uint32_t(mz_crc32(MZ_CRC32_INIT, in.data(), in.size())), size = uint32_t(in.size());
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(crc >> (8 * i)));
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(size >> (8 * i)));
  return true;
}

// Ours: the same in pieces of 1 MB that are packed side by side and set one behind the other: 0.2 s for a level where one stream takes 0.6.
// It unpacks to the same. The bytes do not depend on how many threads there are, for no piece knows of another.
bool GzipPieces(const std::vector<uint8_t>& in, int level, std::vector<uint8_t>& out) {
  constexpr size_t kPiece = size_t(1) << 20;
  const size_t count = std::max<size_t>(1, (in.size() + kPiece - 1) / kPiece);
  std::vector<std::vector<uint8_t>> pieces(count);
  std::atomic<size_t> next{0};
  std::atomic<bool> good{true};
  const auto put = [](const void* p, int n, void* to) -> mz_bool {
    auto& v = *static_cast<std::vector<uint8_t>*>(to);
    v.insert(v.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    return MZ_TRUE;
  };
  const auto work = [&] {
    try {
      const std::unique_ptr<tdefl_compressor> c(new tdefl_compressor);
      for (size_t i; good && (i = next.fetch_add(1)) < count;) {
        const size_t from = i * kPiece, size = std::min(kPiece, in.size() - from);
        pieces[i].reserve(size / 2);
        const bool last = i + 1 == count;
        if (tdefl_init(c.get(), put, &pieces[i], int(tdefl_create_comp_flags_from_zip_params(level, -15, 0))) != TDEFL_STATUS_OKAY ||
            tdefl_compress_buffer(c.get(), in.data() + from, size, last ? TDEFL_FINISH : TDEFL_SYNC_FLUSH) != (last ? TDEFL_STATUS_DONE : TDEFL_STATUS_OKAY))
          good = false;
      }
    } catch (const std::exception&) {  // no memory
      good = false;
    }
  };
  std::vector<std::thread> others;
  const auto pace = bf::reborn::level_making::pace();
  const size_t threads = std::min<size_t>({count, 4, std::max(1u, std::thread::hardware_concurrency())});
  try {
    for (size_t t = 1; t < threads; ++t)
      others.emplace_back([&] { bf::reborn::level_making::keep_pace(pace), work(); });
  } catch (const std::system_error&) {  // no thread to be had: this one does it
  }
  work();
  for (std::thread& t : others) t.join();
  if (!good) return false;
  size_t all = 18;
  for (const auto& p : pieces) all += p.size();
  out = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0x0B};
  out.reserve(all);
  for (const auto& p : pieces) out.insert(out.end(), p.begin(), p.end());
  const uint32_t crc = uint32_t(mz_crc32(MZ_CRC32_INIT, in.data(), in.size())), size = uint32_t(in.size());
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(crc >> (8 * i)));
  for (int i = 0; i < 4; ++i) out.push_back(uint8_t(size >> (8 * i)));
  return true;
}

void Varint(std::vector<uint8_t>& out, uint32_t v) {
  do {
    uint8_t b = v & 0x7F;
    v >>= 7;
    if (v) b |= 0x80;
    out.push_back(b);
  } while (v);
}
struct StringTable {
  std::vector<std::string> list;
  std::unordered_map<std::string, uint32_t> index;
  uint32_t Add(const std::string& s) {
    if (s.empty()) return 0;
    auto it = index.find(s);
    if (it != index.end()) return it->second;
    list.push_back(s);
    return index[s] = uint32_t(list.size());
  }
};
void WriteNode(const Node& n, StringTable& st, std::vector<uint8_t>& out) {
  Varint(out, st.Add(n.tag));
  out.push_back(uint8_t(n.attrs.size() & 15) | uint8_t(n.kind << 4) | (n.children.empty() ? 0 : 0x80));
  for (const auto& [k, v] : n.attrs) Varint(out, st.Add(k)), Varint(out, st.Add(v));
  if (n.kind == 2) {
    Varint(out, st.Add(n.text));
  } else if (n.kind == 6) {
    Varint(out, uint32_t(n.bytes.size()));
    out.insert(out.end(), n.bytes.begin(), n.bytes.end());
  } else if (n.kind == 7) {
    const int size = std::max(1, n.array_size);
    Varint(out, uint32_t(n.bytes.size() / size));
    out.push_back(uint8_t(size));
    out.insert(out.end(), n.bytes.begin(), n.bytes.end());
  }
  if (!n.children.empty()) {
    for (const Node& c : n.children) WriteNode(c, st, out);
    out.push_back(0);
  }
}
void SetWord(Node& n, const char* name, uint32_t w) {
  Node* f = Field(n, name);
  if (!f) return;
  f->kind = 7, f->array_size = 4, f->bytes.clear();
  PutBe32(f->bytes, w);
}
}  // namespace

std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
std::string Upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}
bool ReadAll(const fs::path& p, std::vector<uint8_t>& out) {
  bf::reborn::LargeReads f(p);  // ours: in large calls, and on a hard disk by turns with the others of a first start
  out.resize(f.size());
  return f.size() && f.read(out.data(), out.size());
}

bool Archive::Load(const fs::path& path, bool want_data) {
  entries.clear(), data.clear(), by.clear();
  std::vector<uint8_t> d;
  if (!ReadAll(path, d) || d.size() < 8 || std::memcmp(d.data(), "FbRB", 4) != 0) return false;
  const uint32_t hs = Be32(&d[4]);
  if (8 + size_t(hs) > d.size()) return false;
  std::vector<uint8_t> h;
  if (!bf::reborn::unpack_gzip(&d[8], hs, h) || h.size() < 12) return false;
  const uint32_t ss = Be32(&h[4]);
  if (8 + size_t(ss) + 4 > h.size()) return false;
  const uint8_t* strs = &h[8];
  const uint8_t* rest = strs + ss;
  const uint32_t count = Be32(rest);
  if (size_t(rest - h.data()) + 4 + size_t(count) * 24 > h.size()) return false;
  auto str = [&](uint32_t o) { return o < ss ? std::string(reinterpret_cast<const char*>(strs + o)) : std::string(); };
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = rest + 4 + i * 24;
    entries.push_back({str(Be32(e)), str(Be32(e + 20)), Be32(e + 8), Be32(e + 12)});
    by[Lower(entries.back().name)] = entries.size() - 1;
  }
  if (!want_data) return true;
  const uint8_t* raw = &d[8 + hs];
  const size_t rn = d.size() - 8 - hs;
  if (rn >= 2 && raw[0] == 0x1F && raw[1] == 0x8B) {
    if (!bf::reborn::unpack_gzip(raw, rn, data)) return false;
  } else {
    data.assign(raw, raw + rn);
  }
  for (const Entry& e : entries)
    if (size_t(e.offset) + e.size > data.size()) return false;
  // Ours: what a level is made of is counted while it is read.
  if (bf::reborn::level_making::Reads read(path); read)
    for (const Entry& e : entries) read.entry(e.name, data.data() + e.offset, e.size);
  return true;
}
const Entry* Archive::Find(const std::string& lower) const {
  auto it = by.find(lower);
  return it == by.end() ? nullptr : &entries[it->second];
}
std::vector<uint8_t> Archive::Bytes(const Entry& e) const {
  return std::vector<uint8_t>(data.begin() + e.offset, data.begin() + e.offset + e.size);
}
std::vector<uint8_t> Archive::Bytes(const std::string& lower) const {
  const Entry* e = Find(lower);
  return e ? Bytes(*e) : std::vector<uint8_t>();
}

namespace {
// Ours: WriteArchive's writing. False: it is not on the disk, and what lay there is as it was.
bool PutArchive(const fs::path& path, const std::vector<uint8_t>& gh, const std::vector<uint8_t>& gd) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  // A temporary file of this build's own (two builds of one folder at once, a level load and the editor's, wrote one
  // shared .tmp and could mix), written whole, flushed and its size checked before it replaces the archive (a short
  // file on a full disk was renamed into place and then trusted).
  static std::atomic<uint32_t> g_tmp_n{0};
  fs::path tmp = path;
  tmp += "." + std::to_string(BuildPid()) + "." + std::to_string(g_tmp_n.fetch_add(1)) + ".tmp";
  std::vector<uint8_t> head = {'F', 'b', 'R', 'B'};
  PutBe32(head, uint32_t(gh.size()));
  const size_t total = head.size() + gh.size() + gd.size();
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(head.data()), std::streamsize(head.size()));
    f.write(reinterpret_cast<const char*>(gh.data()), std::streamsize(gh.size()));
    f.write(reinterpret_cast<const char*>(gd.data()), std::streamsize(gd.size()));
    f.flush();
    if (!f) {
      f.close();
      fs::remove(tmp, ec);
      return false;
    }
  }
  if (fs::file_size(tmp, ec) != total || ec) {
    fs::remove(tmp, ec);
    return false;
  }
  // Ours: a scanner may look at one of the two just then. And the error of the renaming stays: that of the removing stood in its
  // place, and a level that was never there counted as made.
  if (bf::reborn::put_in_place(tmp, path, ec)) return true;
  std::error_code gone;
  fs::remove(tmp, gone);
  return false;
}
}  // namespace

bool WriteArchive(const fs::path& path, const std::vector<OutEntry>& entries, bool pieces) {
  std::vector<uint8_t> strs, rows, data;
  std::unordered_map<std::string, uint32_t> at;
  auto s = [&](const std::string& x) {
    auto it = at.find(x);
    if (it != at.end()) return it->second;
    const uint32_t o = uint32_t(strs.size());
    strs.insert(strs.end(), x.begin(), x.end());
    strs.push_back(0);
    at[x] = o;
    return o;
  };
  size_t all = 0;
  for (const OutEntry& e : entries) all += e.bytes.size();
  data.reserve(all);
  for (const OutEntry& e : entries) {
    PutBe32(rows, s(e.name)), PutBe32(rows, 0x10000), PutBe32(rows, uint32_t(data.size()));
    PutBe32(rows, uint32_t(e.bytes.size())), PutBe32(rows, uint32_t(e.bytes.size())), PutBe32(rows, s(e.type));
    data.insert(data.end(), e.bytes.begin(), e.bytes.end());
  }
  std::vector<uint8_t> h;
  PutBe32(h, 2), PutBe32(h, uint32_t(strs.size()));
  h.insert(h.end(), strs.begin(), strs.end());
  PutBe32(h, uint32_t(entries.size()));
  h.insert(h.end(), rows.begin(), rows.end());
  h.push_back(1);
  PutBe32(h, uint32_t(data.size()));
  std::vector<uint8_t> gh, gd;
  if (!Gzip(h, 6, gh) || !(pieces ? GzipPieces(data, 1, gd) : Gzip(data, 1, gd))) return false;
  // Ours: a disk that is full or a folder that nobody may write into keeps nobody from playing: the archive stays in memory then.
  if (!bf::reborn::level_making::memory_only() && PutArchive(path, gh, gd)) {
    bf::reborn::level_making::forget(path);
    return true;
  }
  if (!bf::reborn::level_making::serves()) return false;
  std::vector<uint8_t> whole = {'F', 'b', 'R', 'B'};
  whole.reserve(8 + gh.size() + gd.size());
  PutBe32(whole, uint32_t(gh.size()));
  whole.insert(whole.end(), gh.begin(), gh.end());
  whole.insert(whole.end(), gd.begin(), gd.end());
  bf::reborn::level_making::keep(path, std::move(whole));
  return true;
}

bool ParseDbx(const std::vector<uint8_t>& d, std::vector<Node>& roots) { return dbx::Parse(d, roots); }

std::vector<uint8_t> WriteDbx(const std::vector<Node>& roots) {
  StringTable st;
  std::vector<uint8_t> body;
  for (const Node& r : roots) WriteNode(r, st, body);
  std::vector<uint8_t> sec = {0}, offs;
  for (const std::string& s : st.list) {
    PutBe32(offs, uint32_t(sec.size()));
    sec.insert(sec.end(), s.begin(), s.end());
    sec.push_back(0);
  }
  const uint32_t count = uint32_t(st.list.size() + 1), start = uint32_t(28 + offs.size() + sec.size());
  std::vector<uint8_t> out = {'{', 'b', 'i', 'n', 'a', 'r', 'y', '}'};
  PutBe32(out, start), PutBe32(out, 0), PutBe32(out, start - 24), PutBe32(out, count), PutBe32(out, 0);
  out.insert(out.end(), offs.begin(), offs.end());
  out.insert(out.end(), sec.begin(), sec.end());
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

std::string AttrOr(const Node& n, const char* k) {
  const std::string* v = n.Attr(k);
  return v ? *v : std::string();
}
void SetAttr(Node& n, const char* k, const std::string& v) {
  for (auto& [a, b] : n.attrs)
    if (a == k) {
      b = v;
      return;
    }
  n.attrs.emplace_back(k, v);
}
Node* Field(Node& n, const char* name) {
  for (Node& c : n.children)
    if (const std::string* a = c.Attr("name"); a && *a == name) return &c;
  return nullptr;
}
std::string RefOf(const Node& n, const char* name) {
  const Node* f = n.Field(name);
  return f ? Lower(AttrOr(*f, "ref")) : std::string();
}
std::string TextOf(const Node& n, const char* name) {
  const Node* f = n.Field(name);
  return f ? f->text : std::string();
}
bool IntOf(const Node& n, const char* name, int32_t& out) {
  const Node* f = n.Field(name);
  return f && f->Int(out);
}
void SetText(Node& n, const char* name, const std::string& v) {
  Node* f = Field(n, name);
  if (!f) return;
  f->kind = 2, f->text = v, f->bytes.clear(), f->array_size = 0;
}
void SetInt(Node& n, const char* name, int32_t v) { SetWord(n, name, uint32_t(v)); }
void SetFloat(Node& n, const char* name, float v) {
  uint32_t w;
  std::memcpy(&w, &v, 4);
  SetWord(n, name, w);
}
void SetByte(Node& n, const char* name, bool v) {
  Node* f = Field(n, name);
  if (!f) return;
  f->kind = 6, f->bytes.assign(1, uint8_t(v ? 1 : 0)), f->array_size = 0;
}
void SetRef(Node& n, const char* name, const std::string& r) {
  if (Node* f = Field(n, name)) SetAttr(*f, "ref", r);
}
Node Item(const std::string& ref) {
  Node i;
  i.tag = "item";
  i.attrs.emplace_back("ref", ref);
  return i;
}
void SetItems(Node& n, const char* name, const std::vector<std::string>& refs) {
  Node* a = Field(n, name);
  if (!a) return;
  a->children.clear();
  for (const std::string& r : refs) a->children.push_back(Item(r));
}
Tf GetTf(const Node& n) {
  Tf m{};
  const Node* f = n.Field("Transform");
  if (!f || f->bytes.size() < 64) return m;
  for (int i = 0; i < 16; ++i) {
    const uint32_t w = Be32(&f->bytes[i * 4]);
    float x;
    std::memcpy(&x, &w, 4);
    m[i] = x;
  }
  return m;
}
void SetTf(Node& n, const Tf& m) {
  Node* f = Field(n, "Transform");
  if (!f) return;
  f->kind = 7, f->array_size = 4, f->bytes.clear();
  for (double v : m) {
    const float x = float(v);
    uint32_t w;
    std::memcpy(&w, &x, 4);
    PutBe32(f->bytes, w);
  }
}
Tf TfAt(double x, double y, double z) { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 0}; }
Tf TfEuler(double x, double y, double z, double yaw, double pitch, double roll) {
  const double k = 3.14159265358979323846 / 180.0;
  const double cy = std::cos(yaw * k), sy = std::sin(yaw * k), cp = std::cos(pitch * k), sp = std::sin(pitch * k),
               cr = std::cos(roll * k), sr = std::sin(roll * k);
  // Yaw: forward (sy, 0, cy), right (cy, 0, -sy), up (0, 1, 0). Pitch turns forward up towards up; roll turns
  // right and up about the forward axis.
  const double f[3] = {sy * cp, sp, cy * cp};
  const double u0[3] = {-sy * sp, cp, -cy * sp};
  const double r0[3] = {cy, 0, -sy};
  double r[3], u[3];
  for (int i = 0; i < 3; ++i) r[i] = r0[i] * cr + u0[i] * sr, u[i] = u0[i] * cr - r0[i] * sr;
  return {r[0], r[1], r[2], 0, u[0], u[1], u[2], 0, f[0], f[1], f[2], 0, x, y, z, 0};
}
std::string Guid(const std::string& space, const std::string& label) {
  const std::string s = space + "/" + label;
  auto fnv = [&](uint64_t h) {
    for (unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
  };
  char x[33];
  std::snprintf(x, sizeof(x), "%016llx%016llx", static_cast<unsigned long long>(fnv(0xcbf29ce484222325ull)),
                static_cast<unsigned long long>(fnv(0x84222325cbf29ce4ull)));
  const std::string h(x);
  return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}
std::string IdOf(const Node& n) { return Lower(AttrOr(n, "guid")); }

bool Partition::Load(const std::vector<uint8_t>& d) {
  roots.clear(), by.clear(), part = level = nullptr;
  if (!ParseDbx(d, roots) || roots.empty()) return false;
  part = &roots[0];
  part->children.reserve(part->children.size() + 32768);
  for (size_t i = 0; i < part->children.size(); ++i) {
    Node& c = part->children[i];
    if (c.tag != "instance") continue;
    by[Lower(AttrOr(c, "guid"))] = i;
    if (AttrOr(c, "type") == "GameSharedResources.LevelData") level = &c;
  }
  return true;
}
Node* Partition::Get(const std::string& id) {
  auto it = by.find(Lower(id));
  return it == by.end() ? nullptr : &part->children[it->second];
}
Node* Partition::FindPrefix(const std::string& prefix) {
  Node* hit = nullptr;
  for (const auto& [g, i] : by)
    if (g.compare(0, prefix.size(), prefix) == 0) {
      if (hit) return nullptr;
      hit = &part->children[i];
    }
  return hit;
}
std::vector<Node*> Partition::OfType(const std::string& suffix) {
  std::vector<Node*> out;
  for (Node& c : part->children) {
    const std::string t = AttrOr(c, "type");
    if (c.tag == "instance" && t.size() >= suffix.size() && t.compare(t.size() - suffix.size(), suffix.size(), suffix) == 0)
      out.push_back(&c);
  }
  return out;
}
Node* Partition::Add(Node n, bool in_objects) {
  const std::string g = Lower(AttrOr(n, "guid"));
  part->children.push_back(std::move(n));
  by[g] = part->children.size() - 1;
  if (in_objects && level) Field(*level, "Objects")->children.push_back(Item(g));
  return &part->children.back();
}
std::vector<Node>& Partition::Connections() { return Field(*level, "EventConnections")->children; }

bool MergeMaterials(const std::vector<uint8_t>& base, const std::vector<uint8_t>& other, std::vector<uint8_t>& out,
                    std::vector<std::string>& refs) {
  Partition c, w;
  if (!c.Load(base) || !w.Load(other)) return false;
  auto grid = [](Partition& p) {
    auto v = p.OfType("Entity.MaterialGridData");
    return v.empty() ? nullptr : v[0];
  };
  Node *cg = grid(c), *wg = grid(w);
  if (!cg || !wg) return false;
  std::map<std::string, std::string> cm;
  for (Node* i : c.OfType("Entity.MaterialData")) cm[TextOf(*i, "Name")] = IdOf(*i);
  std::vector<std::pair<std::string, std::string>> added;
  std::unordered_map<std::string, std::string> to_ours;
  for (Node* i : w.OfType("Entity.MaterialData")) {
    const std::string name = TextOf(*i, "Name"), g = IdOf(*i);
    auto it = cm.find(name);
    to_ours[g] = it == cm.end() ? g : it->second;
    if (it == cm.end()) added.emplace_back(name, g);
  }
  std::unordered_set<std::string> taken;
  std::function<void(const std::string&)> bring = [&](const std::string& g) {
    if (taken.count(g) || c.Get(g)) return;
    taken.insert(g);
    Node n = *w.Get(g);
    std::function<void(Node&)> fix = [&](Node& node) {
      if (const std::string* r = node.Attr("ref"); r && *r != "null") {
        if (r->find('/') == std::string::npos) {
          const std::string rl = Lower(*r);
          if (auto it = to_ours.find(rl); it != to_ours.end()) SetAttr(node, "ref", it->second);
          else bring(rl);
        } else {
          refs.push_back(Lower(r->substr(0, r->rfind('/'))));
        }
      }
      for (Node& k : node.children) fix(k);
    };
    fix(n);
    c.Add(std::move(n), false);
  };
  std::unordered_set<std::string> fresh;
  for (const auto& [name, g] : added) {
    bring(g);
    fresh.insert(g);
    cg = grid(c);
    Field(*cg, "Materials")->children.push_back(Item(g));
  }
  for (const Node& item : Field(*wg, "MaterialRelations")->children) {
    const std::string rg = Lower(AttrOr(item, "ref"));
    const Node* rel = w.Get(rg);
    if (!rel) continue;
    if (fresh.count(RefOf(*rel, "Material1")) || fresh.count(RefOf(*rel, "Material2"))) {
      bring(rg);
      cg = grid(c);
      Field(*cg, "MaterialRelations")->children.push_back(Item(rg));
    }
  }
  out = WriteDbx(c.roots);
  return true;
}

std::vector<std::string> Closure(const Archive& src, const std::unordered_set<std::string>& have, std::vector<std::string> todo) {
  std::vector<std::string> need, walked;  // walked: every partition followed, needed or already there
  std::unordered_set<std::string> got, seen;
  while (!todo.empty()) {
    const std::string p = todo.back();
    todo.pop_back();
    // Another level's ground (its terrain's textures): never needed by an object, and the game then looks for it on disk.
    if (p.rfind("terrains/", 0) == 0) continue;
    for (const std::string& cand : {p + ".dbx", p + ".res"}) {
      if (!src.Find(cand) || seen.count(cand)) continue;
      seen.insert(cand);
      // A partition the archive being built already has is still followed: what it refers to may not be there (Wake
      // Island has Guadalcanal's number sign's partition but not its physics; the load then looked for it on disk and
      // crashed, run ball_28_6).
      if (!have.count(cand)) got.insert(cand), need.push_back(cand);
      if (cand.size() > 4 && cand.compare(cand.size() - 4, 4, ".dbx") == 0) {
        walked.push_back(cand);
        std::vector<Node> roots;
        if (!ParseDbx(src.Bytes(*src.Find(cand)), roots)) continue;
        std::function<void(const Node&)> walk = [&](const Node& n) {
          if (const std::string* r = n.Attr("ref"); r && r->find('/') != std::string::npos)
            todo.push_back(Lower(r->substr(0, r->rfind('/'))));
          for (const Node& k : n.children) walk(k);
        };
        for (const Node& r : roots) walk(r);
      }
    }
  }
  std::vector<std::string> stems, folders;
  for (const std::string& n : walked)
    if (n.size() > 4 && n.compare(n.size() - 4, 4, ".dbx") == 0) {
      stems.push_back(n.substr(0, n.size() - 4));
      const std::string f = n.substr(0, n.rfind('/') + 1);
      if (f.rfind("objects/", 0) == 0) folders.push_back(f);
    }
  for (const auto& [lower, index] : src.by) {
    if (got.count(lower) || have.count(lower) || lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".res") != 0)
      continue;
    bool take = false;
    for (const std::string& s : stems) take = take || lower.rfind(s, 0) == 0;
    for (const std::string& f : folders) take = take || lower.rfind(f, 0) == 0;
    if (const size_t t = lower.find("/textures/"); !take && t != std::string::npos && lower.rfind("objects/", 0) == 0)
      for (const std::string& f : folders) take = take || f.rfind(lower.substr(0, t + 1), 0) == 0;
    if (take) got.insert(lower), need.push_back(lower);
  }
  std::sort(need.begin(), need.end());
  return need;
}

const std::vector<BaseLevel>& BaseLevels() {
  static const std::vector<BaseLevel> levels = {{"wake_island_s", "Levels/Wake_island_s", "Wake Island"},
                                                {"guadal_canal", "Levels/Guadal_Canal", "Guadalcanal"},
                                                {"iwo_jima_s", "Levels/Iwo_Jima_s", "Iwo Jima"},
                                                {"coral_sea", "Levels/Coral_sea", "Coral Sea"}};
  return levels;
}
const BaseLevel* FindBaseLevel(const std::string& folder) {
  for (const BaseLevel& b : BaseLevels())
    if (folder == b.folder) return &b;
  return nullptr;
}

}  // namespace bf1943::lvl
