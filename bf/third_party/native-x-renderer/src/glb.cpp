// NativeXRenderer - see glb.h (D417).

#include "glb.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace native_x_renderer {

namespace {

// ---------------------------------------------------------------------------------------------------------------
// A small JSON reader: enough for glTF (objects, arrays, numbers, strings with escapes, true, false, null).
struct Json {
  enum Type { kNull, kBool, kNumber, kString, kArray, kObject } type = kNull;
  bool b = false;
  double n = 0.0;
  std::string s;
  std::vector<Json> a;
  // An object's members as two lists (keys, values): std::pair<std::string, Json> needs Json complete, which
  // libstdc++ (the Linux build) refuses inside Json's own body; std::vector<Json> of the incomplete type is fine.
  std::vector<std::string> ok;
  std::vector<Json> ov;

  const Json* Get(const char* key) const {
    if (type != kObject) return nullptr;
    for (size_t i = 0; i < ok.size(); ++i)
      if (ok[i] == key) return &ov[i];
    return nullptr;
  }
  const Json* At(size_t i) const { return type == kArray && i < a.size() ? &a[i] : nullptr; }
  size_t Size() const { return type == kArray ? a.size() : 0; }
  double Num(const char* key, double fallback) const {
    const Json* v = Get(key);
    return v && v->type == kNumber ? v->n : fallback;
  }
  int Int(const char* key, int fallback) const {
    const Json* v = Get(key);
    return v && v->type == kNumber ? int(v->n) : fallback;
  }
  std::string Str(const char* key) const {
    const Json* v = Get(key);
    return v && v->type == kString ? v->s : std::string();
  }
};

class JsonReader {
 public:
  JsonReader(const char* p, const char* end) : p_(p), end_(end) {}
  bool Read(Json& out, int depth = 0) {
    Skip();
    if (p_ >= end_ || depth > 64) return false;
    const char c = *p_;
    if (c == '{') {
      out.type = Json::kObject;
      ++p_;
      Skip();
      if (p_ < end_ && *p_ == '}') return ++p_, true;
      for (;;) {
        Skip();
        std::string key;
        if (!String(key)) return false;
        Skip();
        if (p_ >= end_ || *p_ != ':') return false;
        ++p_;
        out.ok.push_back(std::move(key));
        out.ov.emplace_back();
        if (!Read(out.ov.back(), depth + 1)) return false;
        Skip();
        if (p_ < end_ && *p_ == ',') {
          ++p_;
          continue;
        }
        if (p_ < end_ && *p_ == '}') return ++p_, true;
        return false;
      }
    }
    if (c == '[') {
      out.type = Json::kArray;
      ++p_;
      Skip();
      if (p_ < end_ && *p_ == ']') return ++p_, true;
      for (;;) {
        out.a.emplace_back();
        if (!Read(out.a.back(), depth + 1)) return false;
        Skip();
        if (p_ < end_ && *p_ == ',') {
          ++p_;
          continue;
        }
        if (p_ < end_ && *p_ == ']') return ++p_, true;
        return false;
      }
    }
    if (c == '"') {
      out.type = Json::kString;
      return String(out.s);
    }
    if (Word("true")) return out.type = Json::kBool, out.b = true, true;
    if (Word("false")) return out.type = Json::kBool, out.b = false, true;
    if (Word("null")) return out.type = Json::kNull, true;
    // A number.
    const char* start = p_;
    while (p_ < end_ && (std::strchr("+-.eE", *p_) || (*p_ >= '0' && *p_ <= '9'))) ++p_;
    if (p_ == start || p_ - start > 63) return false;
    char buffer[64];
    std::memcpy(buffer, start, size_t(p_ - start));
    buffer[p_ - start] = 0;
    char* stop = nullptr;
    out.type = Json::kNumber;
    out.n = std::strtod(buffer, &stop);
    return stop && *stop == 0;
  }

 private:
  void Skip() {
    while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) ++p_;
  }
  bool Word(const char* w) {
    const size_t n = std::strlen(w);
    if (size_t(end_ - p_) < n || std::memcmp(p_, w, n)) return false;
    p_ += n;
    return true;
  }
  static void Utf8(std::string& out, uint32_t c) {
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6)), out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += char(0xE0 | (c >> 12)), out += char(0x80 | ((c >> 6) & 0x3F)), out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xF0 | (c >> 18)), out += char(0x80 | ((c >> 12) & 0x3F)), out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  bool Hex4(uint32_t& v) {
    if (end_ - p_ < 4) return false;
    v = 0;
    for (int i = 0; i < 4; ++i, ++p_) {
      const char h = *p_;
      v <<= 4;
      if (h >= '0' && h <= '9') v |= uint32_t(h - '0');
      else if (h >= 'a' && h <= 'f') v |= uint32_t(h - 'a' + 10);
      else if (h >= 'A' && h <= 'F') v |= uint32_t(h - 'A' + 10);
      else return false;
    }
    return true;
  }
  bool String(std::string& out) {
    if (p_ >= end_ || *p_ != '"') return false;
    ++p_;
    while (p_ < end_ && *p_ != '"') {
      if (*p_ != '\\') {
        out += *p_++;
        continue;
      }
      if (++p_ >= end_) return false;
      const char e = *p_++;
      switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t c;
          if (!Hex4(c)) return false;
          if (c >= 0xD800 && c < 0xDC00 && end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
            p_ += 2;
            uint32_t low;
            if (!Hex4(low)) return false;
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
          }
          Utf8(out, c);
          break;
        }
        default: return false;
      }
    }
    if (p_ >= end_) return false;
    ++p_;
    return true;
  }
  const char* p_;
  const char* end_;
};

// ---------------------------------------------------------------------------------------------------------------
using Mat = std::array<double, 16>;  // column major, as glTF's

Mat Identity() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }

Mat Mul(const Mat& a, const Mat& b) {
  Mat r{};
  for (int c = 0; c < 4; ++c)
    for (int row = 0; row < 4; ++row) {
      double v = 0;
      for (int k = 0; k < 4; ++k) v += a[k * 4 + row] * b[c * 4 + k];
      r[c * 4 + row] = v;
    }
  return r;
}

Mat NodeMatrix(const Json& node) {
  if (const Json* m = node.Get("matrix"); m && m->Size() == 16) {
    Mat r;
    for (int i = 0; i < 16; ++i) r[i] = m->a[i].n;
    return r;
  }
  double t[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
  if (const Json* v = node.Get("translation"); v && v->Size() == 3)
    for (int i = 0; i < 3; ++i) t[i] = v->a[i].n;
  if (const Json* v = node.Get("rotation"); v && v->Size() == 4)
    for (int i = 0; i < 4; ++i) q[i] = v->a[i].n;
  if (const Json* v = node.Get("scale"); v && v->Size() == 3)
    for (int i = 0; i < 3; ++i) s[i] = v->a[i].n;
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  const double r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w),     2 * (x * z - y * w),
                       2 * (x * y - z * w),     1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                       2 * (x * z + y * w),     2 * (y * z - x * w),     1 - 2 * (x * x + y * y)};  // columns
  Mat m = Identity();
  for (int c = 0; c < 3; ++c)
    for (int row = 0; row < 3; ++row) m[c * 4 + row] = r[c * 3 + row] * s[c];
  m[12] = t[0], m[13] = t[1], m[14] = t[2];
  return m;
}

struct Reader {
  const Json& doc;
  const uint8_t* bin;
  size_t bin_size;
  std::string* error;

  bool Fail(const std::string& why) {
    if (error) *error = why;
    return false;
  }

  // An accessor's elements as floats (`width` per element), normalized integers turned into 0..1 or -1..1.
  bool Floats(int index, int width, std::vector<float>& out) {
    const Json* acc = doc.Get("accessors") ? doc.Get("accessors")->At(size_t(index)) : nullptr;
    if (!acc) return Fail("an accessor is missing");
    if (acc->Get("sparse")) return Fail("sparse accessors are not read");
    const std::string type = acc->Str("type");
    const int comps = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
    if (comps < width) return Fail("an accessor of type " + type);
    const int ct = acc->Int("componentType", 0);
    const size_t csize = ct == 5126 || ct == 5125 ? 4 : ct == 5122 || ct == 5123 ? 2 : ct == 5120 || ct == 5121 ? 1 : 0;
    if (!csize) return Fail("an accessor's component type");
    const bool normalized = acc->Get("normalized") && acc->Get("normalized")->b;
    const size_t count = size_t(std::max(0, acc->Int("count", 0)));
    const uint8_t* base;
    size_t stride, available;
    if (!View(*acc, comps * csize, base, stride, available)) return false;
    if (count && (count - 1) * stride + comps * csize > available) return Fail("an accessor runs past its buffer view");
    out.resize(count * size_t(width));
    for (size_t i = 0; i < count; ++i) {
      const uint8_t* e = base + i * stride;
      for (int c = 0; c < width; ++c) {
        const uint8_t* p = e + size_t(c) * csize;
        float v = 0.0f;
        switch (ct) {
          case 5126: std::memcpy(&v, p, 4); break;
          case 5125: { uint32_t u; std::memcpy(&u, p, 4); v = float(u); break; }
          case 5123: { uint16_t u; std::memcpy(&u, p, 2); v = normalized ? float(u) / 65535.0f : float(u); break; }
          case 5122: { int16_t u; std::memcpy(&u, p, 2); v = normalized ? std::max(float(u) / 32767.0f, -1.0f) : float(u); break; }
          case 5121: v = normalized ? float(*p) / 255.0f : float(*p); break;
          case 5120: v = normalized ? std::max(float(int8_t(*p)) / 127.0f, -1.0f) : float(int8_t(*p)); break;
        }
        out[i * size_t(width) + size_t(c)] = v;
      }
    }
    return true;
  }

  bool Indices(int index, std::vector<uint32_t>& out) {
    const Json* acc = doc.Get("accessors") ? doc.Get("accessors")->At(size_t(index)) : nullptr;
    if (!acc) return Fail("an index accessor is missing");
    const int ct = acc->Int("componentType", 0);
    const size_t csize = ct == 5125 ? 4 : ct == 5123 ? 2 : ct == 5121 ? 1 : 0;
    if (!csize || acc->Str("type") != "SCALAR") return Fail("an index accessor's type");
    const size_t count = size_t(std::max(0, acc->Int("count", 0)));
    const uint8_t* base;
    size_t stride, available;
    if (!View(*acc, csize, base, stride, available)) return false;
    if (count && (count - 1) * stride + csize > available) return Fail("indices run past their buffer view");
    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const uint8_t* p = base + i * stride;
      if (csize == 4) std::memcpy(&out[i], p, 4);
      else if (csize == 2) { uint16_t u; std::memcpy(&u, p, 2); out[i] = u; }
      else out[i] = *p;
    }
    return true;
  }

  bool View(const Json& acc, size_t element, const uint8_t*& base, size_t& stride, size_t& available) {
    const Json* views = doc.Get("bufferViews");
    const Json* view = views ? views->At(size_t(std::max(-1, acc.Int("bufferView", -1)))) : nullptr;
    if (!view) return Fail("an accessor without a buffer view");
    if (view->Int("buffer", 0) != 0) return Fail("a buffer other than the binary chunk");
    const size_t offset = size_t(std::max(0, view->Int("byteOffset", 0))) + size_t(std::max(0, acc.Int("byteOffset", 0)));
    const size_t length = size_t(std::max(0, view->Int("byteLength", 0)));
    const size_t view_offset = size_t(std::max(0, view->Int("byteOffset", 0)));
    if (view_offset + length > bin_size || offset > view_offset + length) return Fail("a buffer view past the binary chunk");
    stride = size_t(std::max(0, view->Int("byteStride", 0)));
    if (!stride) stride = element;
    base = bin + offset;
    available = view_offset + length - offset;
    return true;
  }

  bool Image(int index, GlbImage& out) {
    const Json* images = doc.Get("images");
    const Json* image = images ? images->At(size_t(index)) : nullptr;
    if (!image) return Fail("an image is missing");
    const Json* views = doc.Get("bufferViews");
    const Json* view = views ? views->At(size_t(std::max(-1, image->Int("bufferView", -1)))) : nullptr;
    if (!view) return Fail("an image outside the binary chunk (" + image->Str("uri").substr(0, 40) + ")");
    const size_t offset = size_t(std::max(0, view->Int("byteOffset", 0)));
    const size_t length = size_t(std::max(0, view->Int("byteLength", 0)));
    if (offset + length > bin_size || length > size_t(INT32_MAX)) return Fail("an image past the binary chunk");
    int w = 0, h = 0, n = 0;
    stbi_uc* pixels = stbi_load_from_memory(bin + offset, int(length), &w, &h, &n, 4);
    if (!pixels) return Fail(std::string("an image could not be decoded: ") + stbi_failure_reason());
    out.width = uint32_t(w), out.height = uint32_t(h);
    out.rgba.assign(pixels, pixels + size_t(w) * size_t(h) * 4);
    stbi_image_free(pixels);
    return true;
  }
};

int TextureImage(const Json& doc, const Json* texture_info) {
  if (!texture_info) return -1;
  const Json* textures = doc.Get("textures");
  const Json* texture = textures ? textures->At(size_t(std::max(-1, texture_info->Int("index", -1)))) : nullptr;
  return texture ? texture->Int("source", -1) : -1;
}

}  // namespace

bool ReadGlb(const uint8_t* data, size_t size, GlbModel& out, std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  out = GlbModel{};
  if (!data || size < 20) return fail("too short for a .glb");
  uint32_t header[3];
  std::memcpy(header, data, 12);
  if (header[0] != 0x46546C67u) return fail("not a .glb (no glTF magic)");
  if (header[1] != 2) return fail("glTF version " + std::to_string(header[1]));
  const size_t total = std::min<size_t>(size, header[2]);
  const char* json = nullptr;
  size_t json_size = 0;
  const uint8_t* bin = nullptr;
  size_t bin_size = 0;
  for (size_t at = 12; at + 8 <= total;) {
    uint32_t chunk[2];
    std::memcpy(chunk, data + at, 8);
    if (at + 8 + chunk[0] > total) return fail("a chunk runs past the file");
    if (chunk[1] == 0x4E4F534Au && !json) json = reinterpret_cast<const char*>(data + at + 8), json_size = chunk[0];
    else if (chunk[1] == 0x004E4942u && !bin) bin = data + at + 8, bin_size = chunk[0];
    at += 8 + ((size_t(chunk[0]) + 3) & ~size_t(3));
  }
  if (!json) return fail("no JSON chunk");
  Json doc;
  if (!JsonReader(json, json + json_size).Read(doc) || doc.type != Json::kObject) return fail("its JSON could not be read");
  Reader r{doc, bin, bin_size, error};

  // The images, decoded once each, only those a material uses.
  std::map<int, int> image_slot;
  auto image_of = [&](int source) -> int {
    if (source < 0) return -1;
    if (auto it = image_slot.find(source); it != image_slot.end()) return it->second;
    GlbImage img;
    if (!r.Image(source, img)) return -2;
    out.images.push_back(std::move(img));
    return image_slot[source] = int(out.images.size() - 1);
  };

  const Json* nodes = doc.Get("nodes");
  const Json* meshes = doc.Get("meshes");
  const Json* materials = doc.Get("materials");
  if (!meshes || !meshes->Size()) return fail("no meshes");
  // The scene's roots (the default scene, else the first; with no scenes, every node no other names as a child).
  std::vector<int> roots;
  if (const Json* scenes = doc.Get("scenes"); scenes && scenes->Size()) {
    const Json* scene = scenes->At(size_t(std::clamp(doc.Int("scene", 0), 0, int(scenes->Size()) - 1)));
    if (const Json* list = scene ? scene->Get("nodes") : nullptr)
      for (const Json& n : list->a) roots.push_back(int(n.n));
  } else if (nodes) {
    std::vector<bool> child(nodes->Size(), false);
    for (const Json& n : nodes->a)
      if (const Json* c = n.Get("children"))
        for (const Json& k : c->a)
          if (size_t(k.n) < child.size()) child[size_t(k.n)] = true;
    for (size_t i = 0; i < child.size(); ++i)
      if (!child[i]) roots.push_back(int(i));
  }
  bool any_bounds = false;
  std::vector<std::pair<int, Mat>> stack;
  for (int root : roots) stack.push_back({root, Identity()});
  int visited = 0;
  while (!stack.empty()) {
    auto [index, parent] = stack.back();
    stack.pop_back();
    if (++visited > 100000) return fail("its node tree loops");
    const Json* node = nodes ? nodes->At(size_t(std::max(0, index))) : nullptr;
    if (!node) continue;
    const Mat world = Mul(parent, NodeMatrix(*node));
    if (const Json* c = node->Get("children"))
      for (const Json& k : c->a) stack.push_back({int(k.n), world});
    const Json* mesh = meshes->At(size_t(std::max(-1, node->Int("mesh", -1))));
    if (!mesh) continue;
    // Normals go through the inverse transpose of the upper 3x3.
    double m3[9], inv[9];
    for (int c = 0; c < 3; ++c)
      for (int row = 0; row < 3; ++row) m3[c * 3 + row] = world[c * 4 + row];
    const double det = m3[0] * (m3[4] * m3[8] - m3[7] * m3[5]) - m3[3] * (m3[1] * m3[8] - m3[7] * m3[2]) +
                       m3[6] * (m3[1] * m3[5] - m3[4] * m3[2]);
    const double id = std::abs(det) > 1e-20 ? 1.0 / det : 0.0;
    // (Cofactors: the inverse transpose of a column-major 3x3, also column major.)
    inv[0] = (m3[4] * m3[8] - m3[5] * m3[7]) * id, inv[1] = (m3[5] * m3[6] - m3[3] * m3[8]) * id;
    inv[2] = (m3[3] * m3[7] - m3[4] * m3[6]) * id, inv[3] = (m3[2] * m3[7] - m3[1] * m3[8]) * id;
    inv[4] = (m3[0] * m3[8] - m3[2] * m3[6]) * id, inv[5] = (m3[1] * m3[6] - m3[0] * m3[7]) * id;
    inv[6] = (m3[1] * m3[5] - m3[2] * m3[4]) * id, inv[7] = (m3[2] * m3[3] - m3[0] * m3[5]) * id;
    inv[8] = (m3[0] * m3[4] - m3[1] * m3[3]) * id;
    const bool flip = det < 0.0;  // a mirroring transform turns the triangles' winding
    const Json* prims = mesh->Get("primitives");
    for (size_t pi = 0; prims && pi < prims->Size(); ++pi) {
      const Json& prim = prims->a[pi];
      const int mode = prim.Int("mode", 4);
      if (mode != 4 && mode != 5 && mode != 6) continue;  // points and lines: nothing to draw
      const Json* attrs = prim.Get("attributes");
      if (!attrs || !attrs->Get("POSITION")) continue;
      std::vector<float> pos, nrm, uv;
      if (!r.Floats(attrs->Int("POSITION", -1), 3, pos)) return false;
      if (attrs->Get("NORMAL") && !r.Floats(attrs->Int("NORMAL", -1), 3, nrm)) return false;
      if (attrs->Get("TEXCOORD_0") && !r.Floats(attrs->Int("TEXCOORD_0", -1), 2, uv)) return false;
      const size_t count = pos.size() / 3;
      std::vector<uint32_t> idx;
      if (prim.Get("indices")) {
        if (!r.Indices(prim.Int("indices", -1), idx)) return false;
      } else {
        idx.resize(count);
        for (size_t i = 0; i < count; ++i) idx[i] = uint32_t(i);
      }
      for (uint32_t i : idx)
        if (i >= count) return fail("an index past its vertices");
      std::vector<uint32_t> tris;
      if (mode == 4) {
        tris.assign(idx.begin(), idx.begin() + (idx.size() / 3) * 3);
      } else if (mode == 5) {
        for (size_t i = 2; i < idx.size(); ++i) {
          const bool odd = (i & 1) != 0;
          tris.insert(tris.end(), {idx[i - 2], odd ? idx[i] : idx[i - 1], odd ? idx[i - 1] : idx[i]});
        }
      } else {
        for (size_t i = 2; i < idx.size(); ++i) tris.insert(tris.end(), {idx[0], idx[i - 1], idx[i]});
      }
      if (flip)
        for (size_t i = 0; i + 2 < tris.size(); i += 3) std::swap(tris[i + 1], tris[i + 2]);
      GlbPart part;
      part.vertices.resize(count * 8, 0.0f);
      for (size_t i = 0; i < count; ++i) {
        float* v = &part.vertices[i * 8];
        const double x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
        for (int c = 0; c < 3; ++c) v[c] = float(world[c] * x + world[4 + c] * y + world[8 + c] * z + world[12 + c]);
        if (!nrm.empty()) {
          double n[3];
          for (int c = 0; c < 3; ++c) n[c] = inv[c] * nrm[i * 3] + inv[3 + c] * nrm[i * 3 + 1] + inv[6 + c] * nrm[i * 3 + 2];
          const double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
          for (int c = 0; c < 3; ++c) v[3 + c] = l > 0 ? float(n[c] / l) : 0.0f;
        }
        if (!uv.empty()) v[6] = uv[i * 2], v[7] = uv[i * 2 + 1];
        for (int c = 0; c < 3; ++c) {
          if (!any_bounds) out.min[c] = out.max[c] = v[c];
          out.min[c] = std::min(out.min[c], v[c]), out.max[c] = std::max(out.max[c], v[c]);
        }
        any_bounds = true;
      }
      if (nrm.empty()) {  // flat: each vertex the sum of its triangles' normals
        for (size_t i = 0; i + 2 < tris.size(); i += 3) {
          float* a = &part.vertices[tris[i] * 8];
          float* b = &part.vertices[tris[i + 1] * 8];
          float* c = &part.vertices[tris[i + 2] * 8];
          const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
          const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
          for (float* v : {a, b, c})
            for (int k = 0; k < 3; ++k) v[3 + k] += n[k];
        }
        for (size_t i = 0; i < count; ++i) {
          float* v = &part.vertices[i * 8 + 3];
          const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
          if (l > 0) v[0] /= l, v[1] /= l, v[2] /= l;
        }
      }
      part.indices = std::move(tris);
      out.triangles += uint32_t(part.indices.size() / 3);
      if (const Json* mat = materials ? materials->At(size_t(std::max(-1, prim.Int("material", -1)))) : nullptr) {
        if (const Json* pbr = mat->Get("pbrMetallicRoughness")) {
          if (const Json* f = pbr->Get("baseColorFactor"); f && f->Size() == 4)
            for (int c = 0; c < 4; ++c) part.base[c] = float(f->a[c].n);
          part.metallic = float(pbr->Num("metallicFactor", 1.0));
          part.roughness = float(pbr->Num("roughnessFactor", 1.0));
          part.base_image = image_of(TextureImage(doc, pbr->Get("baseColorTexture")));
          part.metal_rough_image = image_of(TextureImage(doc, pbr->Get("metallicRoughnessTexture")));
        }
        if (const Json* f = mat->Get("emissiveFactor"); f && f->Size() == 3)
          for (int c = 0; c < 3; ++c) part.emissive[c] = float(f->a[c].n);
        if (const Json* ext = mat->Get("extensions"))
          if (const Json* strength = ext->Get("KHR_materials_emissive_strength"))
            for (float& e : part.emissive) e *= float(strength->Num("emissiveStrength", 1.0));
        part.emissive_image = image_of(TextureImage(doc, mat->Get("emissiveTexture")));
        if (const Json* n = mat->Get("normalTexture")) {
          part.normal_image = image_of(TextureImage(doc, n));
          part.normal_scale = float(n->Num("scale", 1.0));
        }
        if (mat->Str("alphaMode") == "MASK") part.alpha_cutoff = float(mat->Num("alphaCutoff", 0.5));
        part.double_sided = mat->Get("doubleSided") && mat->Get("doubleSided")->b;
        if (part.base_image == -2 || part.metal_rough_image == -2 || part.normal_image == -2 || part.emissive_image == -2)
          return false;
      } else {
        part.metallic = 0.0f;  // glTF's default material: white, not metal, fully rough
      }
      if (!part.indices.empty()) out.parts.push_back(std::move(part));
    }
  }
  if (out.parts.empty()) return fail("no triangles in its scene");
  return true;
}

bool ReadGlbFile(const std::string& path, GlbModel& out, std::string* error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (error) *error = "could not be opened";
    return false;
  }
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  return ReadGlb(data.data(), data.size(), out, error);
}

}  // namespace native_x_renderer
