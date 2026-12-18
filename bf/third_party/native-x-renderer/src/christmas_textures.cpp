// NativeXRenderer - see christmas_textures.h (D601).
#include "christmas_textures.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/logging.h>

// (Its own copy of stb_image's JPEG reader, static as glb.cpp's: that one is static to its file.)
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

#include "RefCntAutoPtr.hpp"
#include "Texture.h"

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

constexpr uint32_t kSize = 512;
constexpr const char* kNames[kPhotoCount] = {"bark",  "needles", "ice",     "snow",  "paper", "satin",
                                             "felt",  "fur",     "leather", "wood",  "brushed", "iron",
                                             "foil",  "biscuit", "sugar",   "rubber", "coal"};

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
  return exe.parent_path() / "data" / "christmas" / "textures";
}

// A picture of kSize x kSize, as `channels` bytes a texel; empty if missing or of another size.
std::vector<uint8_t> Read(const std::filesystem::path& path, int channels) {
  // (Read here, not by stb's own fopen: the game's folder may have any characters in its path.)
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

// A layer's mips (the first its own), halved by a box filter; sRGB colours averaged in linear light.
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

struct Decoded {
  // [layer][mip]: rgba
  std::vector<std::vector<std::vector<uint8_t>>> colour, normal;
};

struct State {
  std::mutex mutex;
  bool started = false, failed = false, uploaded = false;
  std::unique_ptr<Decoded> decoded;
  RefCntAutoPtr<ITexture> colour, normal, neutral_colour, neutral_normal;
} g_state;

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
  for (uint32_t l = 0; l < layers; ++l)  // (array slice by slice, each its mips)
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
    auto out = std::make_unique<Decoded>();
    const std::filesystem::path dir = Folder();
    std::string missing;
    for (int l = 0; l < kPhotoCount; ++l) {
      const std::string base = kNames[l];
      std::vector<uint8_t> c = Read(dir / (base + "_c.jpg"), 3), n = Read(dir / (base + "_n.jpg"), 3),
                           r = Read(dir / (base + "_r.jpg"), 1);
      if (c.empty() || n.empty() || r.empty()) {
        // (13 Dec 2026: a layer added later, missing from an older folder, is a plain one: the others still drawn.
        // Its colour mid grey with a middling roughness, its normal flat.)
        if (l >= kPhotoCoal) {
          REXLOG_INFO("[native_x_renderer] Christmas photo textures (D601): no {} layer in {}: a plain one", base, dir.string());
          c.assign(size_t(kSize) * kSize * 3, 128), n.assign(size_t(kSize) * kSize * 3, 128), r.assign(size_t(kSize) * kSize, 160);
          for (size_t i = 0; i < size_t(kSize) * kSize; ++i) n[i * 3 + 2] = 128;
        } else {
          missing += (missing.empty() ? "" : ", ") + base;
          continue;
        }
      }
      std::vector<uint8_t> cr(size_t(kSize) * kSize * 4), nh(size_t(kSize) * kSize * 4);
      for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
        cr[i * 4] = c[i * 3], cr[i * 4 + 1] = c[i * 3 + 1], cr[i * 4 + 2] = c[i * 3 + 2], cr[i * 4 + 3] = r[i];
        nh[i * 4] = n[i * 3], nh[i * 4 + 1] = n[i * 3 + 1], nh[i * 4 + 2] = n[i * 3 + 2], nh[i * 4 + 3] = 255;
      }
      out->colour.push_back(Mips(std::move(cr), true));
      out->normal.push_back(Mips(std::move(nh), false));
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    std::lock_guard lock(g_state.mutex);
    if (!missing.empty()) {
      g_state.failed = true;
      REXLOG_WARN("[native_x_renderer] Christmas photo textures (D601): missing or not {} x {} in {}: {}; the event's own "
                  "patterns kept",
                  kSize, kSize, dir.string(), missing);
      return;
    }
    REXLOG_INFO("[native_x_renderer] Christmas photo textures (D601): {} layers read in {:.0f} ms", int(kPhotoCount), ms);
    g_state.decoded = std::move(out);
  }).detach();
}

}  // namespace

XmasPhotoViews XmasPhotos(IRenderDevice* device) {
  XmasPhotoViews v;
  if (!device) return v;
  std::lock_guard lock(g_state.mutex);
  if (!g_state.started) {
    g_state.started = true;
    StartRead();
  }
  if (!g_state.neutral_colour) {
    // One layer of one texel: colour a middle grey (0.5 in linear light: a grey layer's mean), roughness 0.63; a flat
    // normal, a middle height.
    std::vector<std::vector<std::vector<uint8_t>>> c{{{188, 188, 188, 160}}}, n{{{128, 128, 128, 255}}};
    g_state.neutral_colour = MakeArray(device, 1, 1, c, true, "NativeXRenderer Christmas photos (none yet)");
    g_state.neutral_normal = MakeArray(device, 1, 1, n, false, "NativeXRenderer Christmas photo normals (none yet)");
  }
  if (g_state.decoded && !g_state.uploaded) {
    g_state.uploaded = true;
    g_state.colour = MakeArray(device, kSize, kPhotoCount, g_state.decoded->colour, true, "NativeXRenderer Christmas photos");
    g_state.normal =
        MakeArray(device, kSize, kPhotoCount, g_state.decoded->normal, false, "NativeXRenderer Christmas photo normals");
    g_state.decoded.reset();
    if (!g_state.colour || !g_state.normal) {
      g_state.colour.Release(), g_state.normal.Release();
      REXLOG_ERROR("[native_x_renderer] Christmas photo textures (D601): their arrays could not be made");
    } else {
      REXLOG_INFO("[native_x_renderer] Christmas photo textures (D601): uploaded ({} layers of {} x {}, with mips)",
                  int(kPhotoCount), kSize, kSize);
    }
  }
  // Tests: NXR_XMAS_PHOTOS=0 the photos left out (the neutral layer: the materials' own patterns), =ab on and off by
  // turns, 5 s each (on first), for pictures and GPU times old and new in the same views.
  static const int mode = [] {
    const char* e = std::getenv("NXR_XMAS_PHOTOS");
    if (!e) return 1;
    return std::string(e) == "0" ? 0 : std::string(e) == "ab" ? 2 : 1;
  }();
  static const auto since = std::chrono::steady_clock::now();
  const double age = std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
  const bool off = mode == 0 || (mode == 2 && int(age / 5.0) % 2 == 1);
  const bool ready = g_state.colour && g_state.normal && !off;
  ITexture* c = ready ? g_state.colour.RawPtr() : g_state.neutral_colour.RawPtr();
  ITexture* n = ready ? g_state.normal.RawPtr() : g_state.neutral_normal.RawPtr();
  if (!c || !n) return v;
  v.colour = c->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  v.normal = n->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  v.ready = ready;
  return v;
}

// The shader side. XmasPhoto samples a layer on a thing from three sides of its own frame: q the place in that frame
// (any units: a thing's frame may be its metres or its size taken as 1), w the world place, n the world normal (bent
// here by the layer's normal map, `bend` its strength), `tiles` the repeats a metre. It returns false where the
// screen gives no frame to work from (a pixel edge on), else the colour (linear) with the roughness in alpha, and
// the height (0 to 1). Everything it needs of the thing's frame comes from the screen's derivatives (Mikkelsen's
// surface gradients, "Surface Gradient Based Bump Mapping", 2020): the metres in a unit of q, how far each of q's
// axes leans out of the surface (the three sides' weights) and q's directions along it (the bumps), whichever way
// round the frame's axes are and however it is turned or scaled. A frame scaled the same along its three axes only.
const char* const kXmasPhotoGlsl = R"GLSL(
layout(set = 0, binding = XMAS_PHOTO_BINDING) uniform sampler2DArray t_xmas_c;
layout(set = 0, binding = XMAS_PHOTO_BINDING + 1) uniform sampler2DArray t_xmas_n;
bool XmasPhotoReady() { return textureSize(t_xmas_c, 0).z > 1; }
// A layer's mean colour (its smallest mip): what its detail is measured against.
vec3 XmasPhotoMean(float layer) { return textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0).rgb; }
// A normal map's texel as its height's slopes along u and v.
vec2 XmasSlope(vec4 t) {
  vec2 s = t.rg * 2.0 - 1.0;
  float z = sqrt(max(1.0 - dot(s, s), 0.04));
  return -s / z;
}
bool XmasPhoto(float layer, vec3 q, vec3 w, float tiles, float bend, inout vec3 n, out vec4 col, out float height) {
  col = vec4(0.0), height = 0.5;
  vec3 qx = dFdx(q), qy = dFdy(q), wx = dFdx(w), wy = dFdy(w);
  // (D924: every derivative taken here, before the first return: a pixel of a quad that returned leaves its
  // neighbours' later dFdx undefined in Vulkan, AMD's own garbage. The tile place's are q's scaled: per is the
  // frame's own scale, the same over a thing.)
  const vec3 q_dx = qx, q_dy = qy;
  float qq = dot(qx, qx) + dot(qy, qy);
  if (qq < 1e-24) return false;
  float per = sqrt((dot(wx, wx) + dot(wy, wy)) / qq);  // metres in a unit of q
  vec3 r1 = cross(wy, n), r2 = cross(n, wx);
  float det = dot(wx, r1);
  if (abs(det) < 1e-24) return false;
  qx *= per / det, qy *= per / det;
  // The surface gradients of q's three coordinates (in metres): each axis's direction along the surface.
  vec3 gx = qx.x * r1 + qy.x * r2, gy = qx.y * r1 + qy.y * r2, gz = qx.z * r1 + qy.z * r2;
  // How far each axis leans out of the surface (a unit's gradient less its part along it): the sides' weights.
  vec3 out_of = sqrt(max(1.0 - vec3(dot(gx, gx), dot(gy, gy), dot(gz, gz)), 0.0));
  vec3 k = out_of * out_of;
  k *= k;
  k /= max(k.x + k.y + k.z, 1e-4);
  // (Run b25: the three sides sampled everywhere cost a close view 0.25 ms at 3200 x 1800. A side under 3 % of the
  // blend is left out, most pixels then reading one or two: their gradients from the place's own derivatives, taken
  // before the branches, so a side read by some pixels of a quad and not others is still filtered right.)
  k = max(k - 0.03, 0.0);
  k /= max(k.x + k.y + k.z, 1e-4);
  vec3 m = q * (per * tiles), mx = q_dx * (per * tiles), my = q_dy * (per * tiles);
  // Far off, where a pixel spans 32 to 64 texels (the photo's mips 5 to 6: near its mean), it fades to its mean and
  // is not read at all beyond: most of the fight's views (the tree a few hundred metres off) pay for nothing.
  float fade = 1.0 - smoothstep(0.0625, 0.125, max(length(mx), length(my)));
  if (fade <= 0.0) return false;
  vec2 sl;
  vec3 grad = vec3(0.0);
  vec4 t;
  if (k.x > 0.0) {
    col += k.x * textureGrad(t_xmas_c, vec3(m.zy, layer), mx.zy, my.zy);
    t = textureGrad(t_xmas_n, vec3(m.zy, layer), mx.zy, my.zy);
    sl = XmasSlope(t), height += k.x * (t.b - 0.5), grad += k.x * (sl.x * gz + sl.y * gy);
  }
  if (k.y > 0.0) {
    col += k.y * textureGrad(t_xmas_c, vec3(m.xz, layer), mx.xz, my.xz);
    t = textureGrad(t_xmas_n, vec3(m.xz, layer), mx.xz, my.xz);
    sl = XmasSlope(t), height += k.y * (t.b - 0.5), grad += k.y * (sl.x * gx + sl.y * gz);
  }
  if (k.z > 0.0) {
    col += k.z * textureGrad(t_xmas_c, vec3(m.xy, layer), mx.xy, my.xy);
    t = textureGrad(t_xmas_n, vec3(m.xy, layer), mx.xy, my.xy);
    sl = XmasSlope(t), height += k.z * (t.b - 0.5), grad += k.z * (sl.x * gx + sl.y * gy);
  }
  // (A slope per texture unit is a slope per tile; along the surface that is the slope itself, a tile's metres
  // cancelling: the gradients are of metres, not of the texture's units.)
  if (fade < 1.0) col = mix(textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0), col, fade);
  height = mix(0.5, height, fade);
  n = normalize(n - (bend * fade) * grad);
  return true;
}
)GLSL";

}  // namespace native_x_renderer
