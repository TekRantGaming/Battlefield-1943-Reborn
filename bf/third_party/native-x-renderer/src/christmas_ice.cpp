// NativeXRenderer - see christmas_ice.h (D602).
#include "christmas_ice.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/logging.h>

// (Its own copy of stb_image's JPEG reader, static as christmas_textures.cpp's and glb.cpp's.)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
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

#include <native_x_renderer/native_x_renderer.h>
#include "glsl.h"
#include "terrain.h"  // TerrainFrame (was grass.h's: the grass prototype is gone)
#include "sky.h"    // SkyLightUnderClouds
#include "Sampler.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace Diligent;

namespace native_x_renderer {

namespace {

// ---------------------------------------------------------------------------------------------------------------
// The game's field (SetFrozenIce).
struct Field {
  std::mutex mutex;
  std::vector<uint8_t> bytes;  // width x height x 2
  uint32_t width = 0, height = 0;
  float x0 = 0.0f, z0 = 0.0f, cell = 1.0f, top = 0.0f;
  uint64_t version = 0;
  std::atomic<bool> set{false};
} g_field;

// ---------------------------------------------------------------------------------------------------------------
// The textures (data/christmas/ice: tools/xmas_frozen/textures.py), read on a thread of their own the first time the
// ice is drawn; a neutral layer until then.
constexpr uint32_t kSize = 1024;
constexpr int kLayers = 3;
constexpr const char* kNames[kLayers] = {"ice_a", "ice_b", "drift"};

std::filesystem::path Folder() {
#ifdef _WIN32
  wchar_t path[MAX_PATH] = {};
  const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::filesystem::path exe(std::wstring(path, length));
#else
  char path[4096] = {};
  const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
  std::filesystem::path exe(std::string(path, length > 0 ? size_t(length) : 0));
#endif
  return exe.parent_path() / "data" / "christmas" / "ice";
}

std::vector<uint8_t> ReadJpg(const std::filesystem::path& path, int channels) {
  std::ifstream file(path, std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  int w = 0, h = 0, n = 0;
  stbi_uc* pixels =
      bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &n, channels);
  std::vector<uint8_t> out;
  if (pixels && w == int(kSize) && h == int(kSize)) out.assign(pixels, pixels + size_t(w) * h * channels);
  if (pixels) stbi_image_free(pixels);
  return out;
}

float ToLinear(uint8_t v) {
  const float c = v / 255.0f;
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
uint8_t ToSrgb(float c) {
  c = std::clamp(c, 0.0f, 1.0f);
  const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
  return uint8_t(std::lround(s * 255.0f));
}

std::vector<std::vector<uint8_t>> Mips(std::vector<uint8_t> top, bool srgb) {
  std::vector<std::vector<uint8_t>> levels;
  levels.push_back(std::move(top));
  uint32_t w = kSize;
  while (w > 1) {
    const std::vector<uint8_t>& up = levels.back();
    const uint32_t nw = w / 2;
    std::vector<uint8_t> down(size_t(nw) * nw * 4);
    for (uint32_t y = 0; y < nw; ++y)
      for (uint32_t x = 0; x < nw; ++x)
        for (int c = 0; c < 4; ++c) {
          float sum = 0.0f;
          for (uint32_t dy = 0; dy < 2; ++dy)
            for (uint32_t dx = 0; dx < 2; ++dx) {
              const uint8_t v = up[(size_t(y * 2 + dy) * w + x * 2 + dx) * 4 + c];
              sum += srgb && c < 3 ? ToLinear(v) : float(v);
            }
          sum *= 0.25f;
          down[(size_t(y) * nw + x) * 4 + c] = srgb && c < 3 ? ToSrgb(sum) : uint8_t(std::min(sum + 0.5f, 255.0f));
        }
    levels.push_back(std::move(down));
    w = nw;
  }
  return levels;
}

struct Photos {
  std::mutex mutex;
  bool started = false, uploaded = false;
  std::unique_ptr<std::vector<std::vector<std::vector<uint8_t>>>[]> decoded;  // [0] colour, [1] normal
  RefCntAutoPtr<ITexture> colour, normal, neutral_colour, neutral_normal;
} g_photos;

RefCntAutoPtr<ITexture> MakeArray(IRenderDevice* device, uint32_t size, uint32_t layers,
                                  const std::vector<std::vector<std::vector<uint8_t>>>& data, bool srgb,
                                  const char* name) {
  const uint32_t mips = uint32_t(data[0].size());
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
  desc.Width = desc.Height = size;
  desc.ArraySize = layers;
  desc.MipLevels = mips;
  desc.Format = srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  desc.Usage = USAGE_IMMUTABLE;
  std::vector<TextureSubResData> sub;
  sub.reserve(size_t(layers) * mips);
  for (uint32_t l = 0; l < layers; ++l)
    for (uint32_t m = 0; m < mips; ++m) {
      TextureSubResData s;
      s.pData = data[l][m].data();
      s.Stride = uint64_t(std::max(1u, size >> m)) * 4;
      sub.push_back(s);
    }
  TextureData init{sub.data(), uint32_t(sub.size())};
  RefCntAutoPtr<ITexture> texture;
  device->CreateTexture(desc, &init, &texture);
  return texture;
}

void StartRead() {
  std::thread([] {
    const auto from = std::chrono::steady_clock::now();
    auto out = std::make_unique<std::vector<std::vector<std::vector<uint8_t>>>[]>(2);
    const std::filesystem::path dir = Folder();
    std::string missing;
    for (int l = 0; l < kLayers; ++l) {
      const std::string base = kNames[l];
      std::vector<uint8_t> c = ReadJpg(dir / (base + "_c.jpg"), 3), n = ReadJpg(dir / (base + "_n.jpg"), 3),
                           r = ReadJpg(dir / (base + "_r.jpg"), 1);
      if (c.empty() || n.empty() || r.empty()) {
        missing += (missing.empty() ? "" : ", ") + base;
        continue;
      }
      std::vector<uint8_t> cr(size_t(kSize) * kSize * 4), nh(size_t(kSize) * kSize * 4);
      for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
        cr[i * 4] = c[i * 3], cr[i * 4 + 1] = c[i * 3 + 1], cr[i * 4 + 2] = c[i * 3 + 2], cr[i * 4 + 3] = r[i];
        nh[i * 4] = n[i * 3], nh[i * 4 + 1] = n[i * 3 + 1], nh[i * 4 + 2] = n[i * 3 + 2], nh[i * 4 + 3] = 255;
      }
      out[0].push_back(Mips(std::move(cr), true));
      out[1].push_back(Mips(std::move(nh), false));
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    std::lock_guard lock(g_photos.mutex);
    if (!missing.empty()) {
      REXLOG_WARN("[native_x_renderer] Wake Island Frozen's ice (D602): textures missing or not {} x {} in {}: {}; "
                  "the ice drawn plain",
                  kSize, kSize, dir.string(), missing);
      return;
    }
    REXLOG_INFO("[native_x_renderer] Wake Island Frozen's ice (D602): {} texture layers read in {:.0f} ms", kLayers, ms);
    g_photos.decoded = std::move(out);
  }).detach();
}

struct PhotoViews {
  ITextureView* colour = nullptr;
  ITextureView* normal = nullptr;
};

PhotoViews IcePhotos(IRenderDevice* device) {
  PhotoViews v;
  std::lock_guard lock(g_photos.mutex);
  if (!g_photos.started) {
    g_photos.started = true;
    StartRead();
  }
  if (!g_photos.neutral_colour) {
    std::vector<std::vector<std::vector<uint8_t>>> c, n;
    for (int l = 0; l < kLayers; ++l) c.push_back({{188, 188, 188, 60}}), n.push_back({{128, 128, 128, 255}});
    g_photos.neutral_colour = MakeArray(device, 1, kLayers, c, true, "NativeXRenderer ice textures (none yet)");
    g_photos.neutral_normal = MakeArray(device, 1, kLayers, n, false, "NativeXRenderer ice normals (none yet)");
  }
  if (g_photos.decoded && !g_photos.uploaded) {
    g_photos.uploaded = true;
    g_photos.colour = MakeArray(device, kSize, kLayers, g_photos.decoded[0], true, "NativeXRenderer ice textures");
    g_photos.normal = MakeArray(device, kSize, kLayers, g_photos.decoded[1], false, "NativeXRenderer ice normals");
    g_photos.decoded.reset();
    if (!g_photos.colour || !g_photos.normal) {
      g_photos.colour.Release(), g_photos.normal.Release();
      REXLOG_ERROR("[native_x_renderer] Wake Island Frozen's ice (D602): its texture arrays could not be made");
    }
  }
  ITexture* c = g_photos.colour ? g_photos.colour.RawPtr() : g_photos.neutral_colour.RawPtr();
  ITexture* n = g_photos.normal ? g_photos.normal.RawPtr() : g_photos.neutral_normal.RawPtr();
  if (c && n) v.colour = c->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), v.normal = n->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  return v;
}

// ---------------------------------------------------------------------------------------------------------------
// The shaders.
struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float field[4];  // uv = (xz - field.xy) * field.zw
  float ice[4];    // x the top, y seconds, z 1: the blocker map's cover, w 1: the shadow map is read
  float eye[4];
  float to_sun[4], key[4], sky[4], gain[4];
  float cover[9][4];  // the shadow map's three cascades, three rows each
};

constexpr float kTopOver = 0.04f;    // metres the top is drawn over the raised ground (no fight with it)
constexpr float kCoverOver = 1.95f;  // the blocker map's cover over the top (the fog pass's SNOW_BURY 1.5, its look 0.3 up)
constexpr float kSideDown = 0.8f;    // the open sea's side: from the top to this far under it
constexpr float kSideIn = 0.15f;     // ...this far in from the field's edge (the top overhangs it a little)

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform IceConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_field, k_ice, k_eye;
  vec4 k_sun, k_key, k_sky, k_gain;
  vec4 k_cover[9];
};
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(std430, set = 0, binding = 1) readonly buffer IceVerts { vec4 g_v[]; };
layout(location = 0) out vec3 v_w;
layout(location = 1) out vec3 v_n;
layout(location = 2) out float v_v;
layout(location = 3) flat out int v_kind;
void main() {
  vec4 a = g_v[gl_VertexIndex * 2], b = g_v[gl_VertexIndex * 2 + 1];
  vec3 p = a.xyz;
  if (k_ice.z > 0.5) p.y = k_ice.x + COVER_OVER;
  vec4 q = vec4(p, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], q), dot(k_wvp[1], q), dot(k_wvp[2], q), dot(k_wvp[3], q));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_w = p;
  v_n = vec3(b.x, 0.0, b.y);
  v_v = b.z;
  v_kind = int(a.w + 0.5);
}
)GLSL";

// The field and the ragged edge (both pixel shaders).
constexpr const char* kField = R"GLSL(
layout(set = 0, binding = 2) uniform sampler2D g_field;
float Hash(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}
float Noise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(mix(Hash(i), Hash(i + vec2(1.0, 0.0)), u.x), mix(Hash(i + vec2(0.0, 1.0)), Hash(i + vec2(1.0, 1.0)), u.x), u.y);
}
// x the metres to the ice's edge (inside positive), y how near the open sea is (1 at it, 0 from 12 m off).
vec2 IceField(vec2 xz) {
  vec2 t = texture(g_field, (xz - k_field.xy) * k_field.zw).rg;
  return vec2((t.r * 255.0 - 128.0) / 8.0, t.g);
}
// The same with the edge made ragged (less so along the open sea, where the slab's side stands).
float IceEdge(vec2 xz, out float open) {
  vec2 f = IceField(xz);
  open = f.y;
  float n = Noise(xz / 3.1) * 0.65 + Noise(xz / 0.9 + 17.0) * 0.35 - 0.5;
  return f.x + n * mix(1.4, 0.3, open);
}
)GLSL";

// The cover in the blocker map: over the ice but a ragged band along its shores (where the fog pass's snow lies: the
// drifts), narrower along the open sea.
constexpr const char* kCoverPS = R"GLSL(
layout(location = 0) in vec3 v_w;
layout(location = 1) in vec3 v_n;
layout(location = 2) in float v_v;
layout(location = 3) flat in int v_kind;
layout(location = 0) out vec4 o_color;
void main() {
  float open;
  float d = IceEdge(v_w.xz, open);
  float drift = mix(5.0, 1.0, open) + 6.0 * Noise(v_w.xz / 14.0 + 5.3) + 1.5 * Noise(v_w.xz / 3.3 + 1.7);
  if (d < drift) discard;
  o_color = vec4(1.0);
}
)GLSL";

constexpr const char* kPS = R"GLSL(
layout(set = 0, binding = 3) uniform sampler2DArray t_ice_c;
layout(set = 0, binding = 4) uniform sampler2DArray t_ice_n;
layout(set = 0, binding = 5) uniform sampler2DArray t_cover;
layout(location = 0) in vec3 v_w;
layout(location = 1) in vec3 v_n;
layout(location = 2) in float v_v;
layout(location = 3) flat in int v_kind;
layout(location = 0) out vec4 o_color;
const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
// 1 where nothing stands between p and the sun in the game's shadow map (the snow cover's look-up, D302).
float Sunlit(vec3 p) {
  if (k_ice.w < 0.5) return 1.0;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = k_cover[i * 3], ry = k_cover[i * 3 + 1], rz = k_cover[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(t_cover, vec3(at + 0.5, float(i)), 0.0).r;
      float len = max(length(rz.xyz), 1e-6);
      return dot(rz.xyz, p) + rz.w <= stored + 0.25 * len ? 1.0 : 0.0;
    }
  }
  return 1.0;
}
vec2 Turn(vec2 p, float a) { return vec2(cos(a) * p.x - sin(a) * p.y, sin(a) * p.x + cos(a) * p.y); }
void main() {
  vec3 to_eye = k_eye.xyz - v_w;
  float dist = length(to_eye);
  vec3 V = to_eye / max(dist, 1e-3);
  float open = 0.0, d = 0.0;
  vec4 ca, na, cb, cd;
  vec2 xz = v_w.xz;
  if (v_kind == 0) {
    d = IceEdge(xz, open);
    // The surface: Ice004's plates, cracks and scratches (3 m a repeat), Ice001 turned and larger (9 m) mixed in by a
    // slow noise so neither repeats plainly; under it the clear ice's darker layer seen 40 cm down along the view.
    ca = texture(t_ice_c, vec3(xz / 3.0, 0.0));
    na = texture(t_ice_n, vec3(xz / 3.0, 0.0));
    cb = texture(t_ice_c, vec3(Turn(xz, 0.7) / 9.0, 1.0));
    vec2 deep = xz - V.xz / max(V.y, 0.25) * 0.4;
    cd = texture(t_ice_c, vec3(Turn(deep, 2.1) / 6.5, 1.0));
  } else {
    open = 1.0;
    vec2 side = vec2(dot(xz, vec2(-v_n.z, v_n.x)), v_w.y);
    ca = texture(t_ice_c, vec3(side / 2.0, 1.0));
    na = vec4(0.5, 0.5, 0.5, 1.0);
    cb = ca, cd = ca;
  }
  vec3 L = normalize(k_sun.xyz);
  vec3 n;
  vec3 albedo;
  float rough;
  if (v_kind == 0) {
    float big = Noise(xz / 41.0 + 3.7), mid = Noise(xz / 11.0 + 9.1);
    float la = dot(ca.rgb, kL), lb = dot(cb.rgb, kL), ld = dot(cd.rgb, kL);
    float surf = mix(la, lb, smoothstep(0.35, 0.65, mid));
    // How frosted: the surface's own light parts (its cracks, its scratches, its frozen bubbles), more in some
    // stretches than others, more toward the shores (where the fog pass's snow begins).
    float frost = clamp((surf - 0.3) * 1.5 + (big - 0.5) * 0.7, 0.0, 1.0);
    frost = clamp(frost + 0.45 * (1.0 - smoothstep(1.0, 9.0, d)) * (1.0 - open), 0.0, 1.0);
    vec3 clear = vec3(0.07, 0.16, 0.21) * (0.6 + 1.0 * ld);
    vec3 white = vec3(0.80, 0.88, 0.95) * (0.85 + 0.3 * lb);
    albedo = mix(clear, white, frost);
    vec2 s = na.rg * 2.0 - 1.0;
    n = normalize(vec3(-s.x * 0.3, 1.0, -s.y * 0.3));
    rough = mix(0.04, 0.4, frost) * (0.6 + 0.8 * ca.a);
    // Snow on the ice (Snow009A): streaks the wind has laid across it (a noise stretched along one way) and a rim
    // along the shores under the weather's own drifts; none along the open sea, where the waves keep it bare.
    vec2 w = Turn(xz, 0.45);
    float streak = smoothstep(0.6, 0.78, Noise(vec2(w.x / 26.0, w.y / 5.5) + 1.3) + 0.25 * (Noise(xz / 7.0) - 0.5));
    float drift = max(streak * 0.85, 1.0 - smoothstep(0.5, 3.5, d)) * (1.0 - open);
    // (D906: read before the branch: its edge splits 2x2 groups, and a texture's mip level inside it is undefined.)
    vec4 cs = texture(t_ice_c, vec3(xz / 2.5, 2.0));
    if (drift > 0.01) {
      drift *= smoothstep(0.25, 0.6, drift + 0.35 * (dot(cs.rgb, kL) - 0.5));
      albedo = mix(albedo, cs.rgb * 1.08, drift);
      n = normalize(mix(n, vec3(0.0, 1.0, 0.0), drift));
      rough = mix(rough, 0.75, drift);
    }
  } else {
    // The slab's side: white at its top (the frost), blue-green below, the sea's under it.
    float la = dot(ca.rgb, kL);
    albedo = mix(vec3(0.62, 0.74, 0.80), vec3(0.05, 0.14, 0.17), smoothstep(0.0, 0.6, v_v)) * (0.75 + 0.5 * la);
    n = normalize(v_n);
    rough = 0.25;
  }
  // The light: the sun's off in the game's shadow (four looks a quarter metre round: a soft edge).
  float lit = 0.0;
  for (int k = 0; k < 4; ++k) {
    vec2 o = vec2(k == 0 || k == 3 ? 0.25 : -0.25, k < 2 ? 0.25 : -0.25);
    lit += 0.25 * Sunlit(v_w + vec3(o.x, 0.3, o.y));
  }
  float sun = max(dot(n, L), 0.0);
  // (a touch cooler than the light: the blue that ice scatters back, so it reads as ice in the warm low sun too)
  vec3 diffuse = k_key.rgb * (sun * lit * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  diffuse = mix(diffuse, vec3(dot(diffuse, kL)), 0.5) * vec3(0.9, 0.98, 1.08);
  float nv = max(dot(n, V), 0.0);
  // D901: pow() bases clamped to 0..1: a dot of unit vectors can pass 1 by a rounding step, and pow() of a negative
  // base is undefined (NaN on drivers that work it as exp2(log2(x) * y): black or white ice pixels).
  float F = (0.02 + 0.98 * pow(clamp(1.0 - nv, 0.0, 1.0), 5.0)) * (1.0 - rough);
  // The sky it mirrors: the sky light's brightness in a cool grey (the light's own colour is the warm under-cloud
  // ambient, which tinted the far ice salmon where the sky you see behind it is grey-white: run f6).
  vec3 sky = vec3(dot(k_sky.rgb, kL)) * vec3(0.92, 0.97, 1.04) * (1.5 * k_gain.y) + k_key.rgb * 0.04;
  vec3 H = normalize(L + V);
  // The glint rougher with distance: the cracks' normals far off sparkle frame to frame otherwise.
  float gr = max(rough, 0.08 + dist * 0.002);
  float e = clamp(2.0 / max(gr * gr, 1e-4) - 2.0, 8.0, 3000.0);
  float fs = 0.02 + 0.98 * pow(clamp(1.0 - max(dot(H, V), 0.0), 0.0, 1.0), 5.0);
  vec3 glint = k_key.rgb * (k_gain.x * lit * fs * pow(max(dot(n, H), 0.0), e) * (e + 8.0) / 25.13 * sun);
  vec3 c = albedo * diffuse * (1.0 - F) + sky * F + min(glint, vec3(2.5));
  if (v_kind == 0 && d < 0.0) discard;  // (after the textures: their filtering wants the whole quad)
  o_color = vec4(c, 1.0);
}
)GLSL";

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& body, const char* name) {
  RefCntAutoPtr<IShader> shader;
  char defines[96];
  std::snprintf(defines, sizeof(defines), "#define COVER_OVER %.3f\n", double(kCoverOver));
  std::string source = std::string(kCommon) + defines + body;
  std::vector<uint32_t> spirv =
      CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel, source, name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

// The eye: where the view's x, y and w rows are all 0 (clip = row . (p, 1)).
bool EyeOf(const float m[4][4], float eye[3]) {
  const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double b[3] = {-m[0][3], -m[1][3], -m[3][3]};
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!(std::abs(det) > 1e-18)) return false;
  for (int k = 0; k < 3; ++k) {
    double c[3][3];
    std::memcpy(c, a, sizeof(c));
    for (int r = 0; r < 3; ++r) c[r][k] = b[r];
    const double dk = c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                      c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0]);
    eye[k] = float(dk / det);
  }
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

double Seconds() {
  static const auto from = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

}  // namespace

void SetFrozenIce(const uint8_t* field, uint32_t width, uint32_t height, float x0, float z0, float cell, float top) {
  std::lock_guard lock(g_field.mutex);
  const bool given = field && width > 1 && height > 1 && cell > 0.0f && std::isfinite(top);
  if (given) g_field.bytes.assign(field, field + size_t(width) * height * 2);
  else g_field.bytes.clear();
  g_field.width = given ? width : 0, g_field.height = given ? height : 0;
  g_field.x0 = x0, g_field.z0 = z0, g_field.cell = cell, g_field.top = top;
  ++g_field.version;
  if (g_field.set.exchange(given) != given || given)
    REXLOG_INFO("[native_x_renderer] Wake Island Frozen's ice (D602): {}", given
                    ? fmt::format("a field of {} x {} cells of {:.2f} m from {:.0f}, {:.0f}, its top at {:.2f} m", width,
                                  height, cell, x0, z0, top)
                    : std::string("none (the level is not Wake Island Frozen)"));
}

bool FrozenIceSet() { return g_field.set.load(std::memory_order_relaxed); }

bool ChristmasIce::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer ice VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kField) + kPS, "NativeXRenderer ice PS");
    cover_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kField) + kCoverPS, "NativeXRenderer ice cover PS");
    BufferDesc desc;
    desc.Name = "NativeXRenderer ice constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    ready_ = vs_ && ps_ && cover_ps_ && constants_;
    if (!ready_) REXLOG_ERROR("[native_x_renderer] Wake Island Frozen's ice (D602): could not start (shaders or constants)");
  }
  return ready_;
}

// The field as a texture, and the meshes: the top's tiles (8 m, where the ice comes within 2 m) and the open sea's
// side (the field's edge found by marching squares in the cells near the open sea, each piece a face down from the top).
bool ChristmasIce::Update(IRenderDevice* device) {
  std::vector<uint8_t> bytes;
  uint32_t w = 0, h = 0;
  float x0 = 0, z0 = 0, cell = 1, top = 0;
  {
    std::lock_guard lock(g_field.mutex);
    if (g_field.version == version_) return field_ && mesh_;
    version_ = g_field.version;
    bytes = g_field.bytes, w = g_field.width, h = g_field.height;
    x0 = g_field.x0, z0 = g_field.z0, cell = g_field.cell, top = g_field.top;
  }
  field_.Release(), mesh_.Release();
  top_vertices_ = side_vertices_ = 0;
  if (bytes.empty()) return false;
  TextureDesc desc;
  desc.Name = "NativeXRenderer ice field";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = w, desc.Height = h;
  desc.Format = TEX_FORMAT_RG8_UNORM;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  TextureSubResData sub{bytes.data(), uint64_t(w) * 2};
  TextureData init{&sub, 1};
  device->CreateTexture(desc, &init, &field_);
  if (!field_) {
    REXLOG_ERROR("[native_x_renderer] Wake Island Frozen's ice (D602): its field ({} x {}) could not be made a texture", w, h);
    return false;
  }
  field_info_[0] = x0 - 0.5f * cell, field_info_[1] = z0 - 0.5f * cell;
  field_info_[2] = 1.0f / (float(w) * cell), field_info_[3] = 1.0f / (float(h) * cell);
  top_ = top;
  auto sdf = [&](uint32_t i, uint32_t j) { return (float(bytes[(size_t(j) * w + i) * 2]) - 128.0f) / 8.0f; };
  auto open = [&](uint32_t i, uint32_t j) { return bytes[(size_t(j) * w + i) * 2 + 1]; };
  std::vector<float> all;
  auto vert = [&](float x, float y, float z, float kind, float nx, float nz, float v) {
    const float q[8] = {x, y, z, kind, nx, nz, v, 0.0f};
    all.insert(all.end(), q, q + 8);
  };
  const uint32_t tile = std::max(1u, uint32_t(std::lround(8.0f / cell)));
  const float y = top + kTopOver;
  for (uint32_t tj = 0; tj < h; tj += tile)
    for (uint32_t ti = 0; ti < w; ti += tile) {
      const uint32_t i1 = std::min(ti + tile, w - 1), j1 = std::min(tj + tile, h - 1);
      bool close = false;
      for (uint32_t j = tj; j <= j1 && !close; ++j)
        for (uint32_t i = ti; i <= i1 && !close; ++i) close = sdf(i, j) > -2.0f;
      if (!close) continue;
      const float ax = x0 + float(ti) * cell, az = z0 + float(tj) * cell, bx = x0 + float(i1) * cell,
                  bz = z0 + float(j1) * cell;
      vert(ax, y, az, 0, 0, 0, 0), vert(bx, y, az, 0, 0, 0, 0), vert(bx, y, bz, 0, 0, 0, 0);
      vert(ax, y, az, 0, 0, 0, 0), vert(bx, y, bz, 0, 0, 0, 0), vert(ax, y, bz, 0, 0, 0, 0);
    }
  top_vertices_ = uint32_t(all.size() / 8);
  float side_metres = 0.0f;
  for (uint32_t j = 0; j + 1 < h; ++j)
    for (uint32_t i = 0; i + 1 < w; ++i) {
      if (std::max(std::max(open(i, j), open(i + 1, j)), std::max(open(i, j + 1), open(i + 1, j + 1))) < 205) continue;
      const float s[4] = {sdf(i, j), sdf(i + 1, j), sdf(i + 1, j + 1), sdf(i, j + 1)};  // round the cell
      const float px[4] = {0, 1, 1, 0}, pz[4] = {0, 0, 1, 1};
      float cx[4], cz[4];
      int n = 0;
      for (int e = 0; e < 4; ++e) {
        const int a = e, b = (e + 1) % 4;
        if ((s[a] > 0.0f) == (s[b] > 0.0f)) continue;
        const float t = s[a] / (s[a] - s[b]);
        cx[n] = px[a] + t * (px[b] - px[a]), cz[n] = pz[a] + t * (pz[b] - pz[a]);
        ++n;
      }
      if (n < 2) continue;
      // The way out of the ice here: down the field's slope.
      float gx = 0.5f * (s[1] - s[0] + s[2] - s[3]), gz = 0.5f * (s[3] - s[0] + s[2] - s[1]);
      const float gl = std::sqrt(gx * gx + gz * gz);
      if (gl < 1e-5f) continue;
      const float ox = -gx / gl, oz = -gz / gl;
      for (int k = 0; k + 1 < n; k += 2) {  // (a saddle's two pieces as found: rare, and a face either way)
        const float ax = x0 + (float(i) + cx[k]) * cell - ox * kSideIn, az = z0 + (float(j) + cz[k]) * cell - oz * kSideIn;
        const float bx = x0 + (float(i) + cx[k + 1]) * cell - ox * kSideIn,
                    bz = z0 + (float(j) + cz[k + 1]) * cell - oz * kSideIn;
        const float lo = top - kSideDown;
        vert(ax, y, az, 1, ox, oz, 0), vert(bx, y, bz, 1, ox, oz, 0), vert(bx, lo, bz, 1, ox, oz, 1);
        vert(ax, y, az, 1, ox, oz, 0), vert(bx, lo, bz, 1, ox, oz, 1), vert(ax, lo, az, 1, ox, oz, 1);
        side_metres += std::hypot(bx - ax, bz - az);
      }
    }
  side_vertices_ = uint32_t(all.size() / 8) - top_vertices_;
  if (!all.empty()) {
    BufferDesc b;
    b.Name = "NativeXRenderer ice mesh";
    b.Usage = USAGE_IMMUTABLE;
    b.BindFlags = BIND_SHADER_RESOURCE;
    b.Mode = BUFFER_MODE_STRUCTURED;
    b.ElementByteStride = 16;
    b.Size = all.size() * sizeof(float);
    BufferData data(all.data(), b.Size);
    device->CreateBuffer(b, &data, &mesh_);
  }
  if (!mesh_) top_vertices_ = side_vertices_ = 0;
  REXLOG_INFO("[native_x_renderer] Wake Island Frozen's ice (D602): {} tiles of its top, {:.0f} m of its side along the "
              "open sea ({} vertices)",
              top_vertices_ / 6, side_metres, top_vertices_ + side_vertices_);
  return field_ && mesh_;
}

ChristmasIce::Pass* ChristmasIce::GetPass(TEXTURE_FORMAT color, TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                                          bool cover) {
  const auto key = std::make_tuple(int(color), int(depth), int(depth_func), int(samples), int(cover));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = cover ? "NativeXRenderer ice cover" : "NativeXRenderer ice";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = depth;
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(depth_func);
  info.GraphicsPipeline.BlendDesc.RenderTargets[0].RenderTargetWriteMask = cover ? COLOR_MASK_RED : COLOR_MASK_RGB;
  info.pVS = vs_;
  info.pPS = cover ? cover_ps_ : ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "IceVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_field", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_ice_c", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_ice_n", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_cover", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_WRAP;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "g_field", linear},
                                     {SHADER_TYPE_PIXEL, "t_ice_c", photo},
                                     {SHADER_TYPE_PIXEL, "t_ice_n", photo},
                                     {SHADER_TYPE_PIXEL, "t_cover", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = cover ? 2u : uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = cover ? 1u : uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] Wake Island Frozen's ice (D602): no pipeline for formats {} {}", int(color), int(depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "IceConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

bool ChristmasIce::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& view, double hour,
                        float weather, float noon_azimuth, ITextureView* shadow, const float cascades[3][3][4],
                        ITextureView* color_rtv, ITextureView* depth_dsv) {
  if (!FrozenIceSet() || !device || !context || !color_rtv || !depth_dsv || !view.valid || !view.partition_count) return false;
  if (!Start(device) || !Update(device) || !top_vertices_) return false;
  const PhotoViews photos = IcePhotos(device);
  if (!photos.colour || !photos.normal) return false;
  // (Without a shadow map this frame, a stand-in that is never read: k_ice.w 0.)
  static RefCntAutoPtr<ITexture> no_shadow;
  if (!no_shadow) {
    TextureDesc d;
    d.Name = "NativeXRenderer ice: no shadow map";
    d.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    d.Width = d.Height = 1;
    d.ArraySize = 3;
    d.Format = TEX_FORMAT_R32_FLOAT;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    const float one = 1.0f;
    TextureSubResData s[3] = {{&one, 4}, {&one, 4}, {&one, 4}};
    TextureData init{s, 3};
    device->CreateTexture(d, &init, &no_shadow);
    if (!no_shadow) return false;
  }
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, view.depth_func,
                       color ? color->GetDesc().SampleCount : 1u, false);
  if (!pass) return false;
  Constants k{};
  std::memcpy(k.field, field_info_, sizeof(k.field));
  k.ice[0] = top_, k.ice[1] = float(std::fmod(Seconds(), 3600.0)), k.ice[2] = 0.0f;
  k.ice[3] = shadow && cascades ? 1.0f : 0.0f;
  if (cascades) std::memcpy(k.cover, cascades, sizeof(k.cover));
  const SkyLight at = SkyLightUnderClouds(hour, weather);
  const float rad = 3.14159265f / 180.0f;
  const float el = at.sun_elevation * rad, az = (noon_azimuth - at.sun_turn) * rad;
  float to_sun[3] = {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
  if (at.sun_elevation < -3.0f)
    for (float& v : to_sun) v = -v;
  for (int i = 0; i < 3; ++i) {
    k.to_sun[i] = to_sun[i];
    k.key[i] = std::isfinite(at.key[i]) ? std::clamp(at.key[i], 0.0f, 4.0f) : 1.0f;
    k.sky[i] = std::isfinite(at.sky[i]) ? std::clamp(at.sky[i], 0.0f, 4.0f) : 1.0f;
  }
  k.gain[0] = 1.8f, k.gain[1] = 0.9f;  // (the game's world lit twice the sky's measure: christmas.cpp's)
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "IceVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "g_field")->Set(field_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_ice_c")->Set(photos.colour);
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_ice_n")->Set(photos.normal);
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_cover")
      ->Set(shadow && cascades ? shadow : no_shadow->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  bool drawn = false;
  for (uint32_t p = 0; p < view.partition_count && p < view.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = view.partitions[p];
    if (part.only_model >= 0) continue;
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) continue;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs draw(top_vertices_ + side_vertices_, DRAW_FLAG_VERIFY_ALL);
    context->Draw(draw);
    drawn = true;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drawn;
}

bool ChristmasIce::DrawCover(IRenderDevice* device, IDeviceContext* context, ITextureView* color_rtv,
                             ITextureView* depth_dsv, const double to_map[16], uint32_t size) {
  if (!FrozenIceSet() || !device || !context || !color_rtv || !depth_dsv || !to_map || !size) return false;
  if (!Start(device) || !Update(device) || !top_vertices_) return false;
  // (The blocker map keeps the highest: its depth test GREATER, D304.)
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, uint8_t(COMPARISON_FUNC_GREATER), 1u, true);
  if (!pass) return false;
  Constants k{};
  std::memcpy(k.field, field_info_, sizeof(k.field));
  k.ice[0] = top_, k.ice[2] = 1.0f;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) k.wvp[r][c] = float(to_map[r * 4 + c]);
  k.ndc_scale[0] = k.ndc_scale[1] = k.ndc_scale[2] = 1.0f;
  void* mapped = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
  if (!mapped) return false;
  std::memcpy(mapped, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "IceVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "g_field")->Set(field_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  Viewport viewport;
  viewport.TopLeftX = viewport.TopLeftY = 0.0f;
  viewport.Width = viewport.Height = float(size);
  viewport.MinDepth = 0.0f, viewport.MaxDepth = 1.0f;
  const Rect scissor{0, 0, int32_t(size), int32_t(size)};
  context->SetViewports(1, &viewport, 0, 0);
  context->SetScissorRects(1, &scissor, 0, 0);
  context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw(top_vertices_, DRAW_FLAG_VERIFY_ALL);  // (the top's tiles only)
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

}  // namespace native_x_renderer
