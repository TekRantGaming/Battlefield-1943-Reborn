// The frames of the GPU tests (docs/r2d/hud.md), one source for both programs: ours (test_gpu.cpp) and the reference's
// (reference.cpp). Before it is included, `g` names the GPU layer: Diligent's or ours.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace marks_test {

struct Field {
  uint32_t width = 0, height = 0;
  std::vector<float> texels;  // four a texel
};

// What a program gives: the device, a frame recorded and waited for, a texture read back, the clock held.
struct Host {
  virtual ~Host() = default;
  g::IRenderDevice* device = nullptr;
  virtual bool frame(const std::function<void(g::IDeviceContext&)>& record) = 0;
  virtual bool read(g::ITexture* texture, Field& out) = 0;
  virtual g::RefCntAutoPtr<g::IShader> shader(const char* name, g::SHADER_TYPE type) = 0;
  // A texture whose desc asks for more than one sample.
  virtual g::RefCntAutoPtr<g::ITexture> multisampled(const g::TextureDesc& desc) = 0;
  virtual void clock(double seconds) = 0;
  virtual double real_ms() = 0;
};

// The time of what is recorded between begin and end, on the GPU.
struct Timer {
  g::RefCntAutoPtr<g::IQuery> query;
  explicit Timer(Host& host) {
    g::QueryDesc desc;
    desc.Name = "marks test";
    desc.Type = g::QUERY_TYPE_DURATION;
    host.device->CreateQuery(desc, &query);
  }
  bool read(double& ms) {
    g::QueryDataDuration data;
    if (!query || !query->GetData(&data, sizeof(data), true) || !data.Frequency) return false;
    ms = double(data.Duration) * 1000.0 / double(data.Frequency);
    return true;
  }
};

// Other programs only add to a time, so the fastest tenth is taken.
inline double undisturbed(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 10];
}

inline uint32_t mix(uint32_t x) {
  x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
  return x;
}
inline float random01(uint32_t a, uint32_t b, uint32_t c) {
  return float(mix(a * 0x9E3779B9u ^ mix(b + 0x51ED270Bu) ^ mix(c * 31u + 7u)) & 0xFFFFFFu) / float(0x1000000);
}
inline uint16_t half(float value) {  // of a positive number the half holds, cut
  if (value < 6.2e-5f) return 0;
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  return uint16_t(std::min<uint32_t>((bits >> 13) - (112u << 10), 0x7BFFu));
}

// ---------------------------------------------------------------------------------------------------------------
// The screen's comfort: runs of pictures with a clock.

struct ComfortCase {
  const char* name;
  uint32_t width, height;
  int frames;
  // Of frame i: the level, the matrix (null: none), the seconds since the last frame.
  int (*level)(int i);
  const float* (*matrix)(int i);
  double (*step)(int i);
};

inline constexpr float kDeuteranopia[9] = {0.90f, 0.32f, -0.22f, 0.05f, 0.86f, 0.09f, -0.02f, 0.11f, 0.91f};
inline constexpr float kStrong[9] = {0.2f, 1.6f, -0.8f, -0.4f, 1.2f, 0.2f, 2.5f, -1.0f, -0.5f};

inline const std::vector<ComfortCase>& comfort_cases() {
  static const std::vector<ComfortCase> all = {
      {"reduced", 320, 180, 40, [](int) { return 1; }, [](int) -> const float* { return nullptr; },
       [](int) { return 1.0 / 60.0; }},
      {"minimal", 427, 241, 40, [](int) { return 2; }, [](int) -> const float* { return nullptr; },
       [](int i) { return i % 7 ? 1.0 / 144.0 : 0.2; }},
      {"colours", 320, 180, 3, [](int) { return 0; }, [](int i) -> const float* { return i == 1 ? kStrong : kDeuteranopia; },
       [](int) { return 1.0 / 60.0; }},
      // Off and on again, a stall, another level, all three together.
      {"switched", 256, 144, 36, [](int i) { return i < 8 ? 1 : i < 12 ? 0 : i < 24 ? 2 : i < 30 ? 1 : 2; },
       [](int i) -> const float* { return i % 10 > 6 ? kDeuteranopia : nullptr; },
       [](int i) { return i == 18 ? 0.7 : i == 27 ? 0.5 : 1.0 / 60.0; }},
      {"full", 1920, 1080, 4, [](int) { return 2; }, [](int) -> const float* { return kDeuteranopia; },
       [](int) { return 1.0 / 60.0; }},
  };
  return all;
}

// The picture of a frame: a slow gradient with noise, a bright box that moves, and a flash of all or half of it.
inline std::vector<uint16_t> comfort_picture(const ComfortCase& c, int frame) {
  std::vector<uint16_t> out(size_t(c.width) * c.height * 4);
  const bool flash = frame % 9 == 5 || frame % 9 == 6, left_only = frame % 2 == 0;
  const float dim = frame % 13 > 9 ? 0.3f : 1.0f;
  for (uint32_t y = 0; y < c.height; ++y) {
    for (uint32_t x = 0; x < c.width; ++x) {
      const float u = float(x) / float(c.width), v = float(y) / float(c.height);
      uint16_t* t = &out[(size_t(y) * c.width + x) * 4];
      const float bx = u - 0.2f - 0.015f * float(frame), by = v - 0.4f;
      const bool box = bx > 0.0f && bx < 0.25f && by > 0.0f && by < 0.3f;
      for (uint32_t k = 0; k < 3; ++k) {
        float value = dim * (0.05f + 0.35f * (k == 0 ? u : k == 1 ? v : 1.0f - u) + 0.1f * random01(x / 3, y / 3, k));
        if (box) value = 0.9f - 0.2f * float(k);
        if (flash && (!left_only || u < 0.5f)) value = value * 0.2f + 0.8f;
        t[k] = half(std::floor(value * 1023.0f + 0.5f) / 1023.0f);
      }
      t[3] = half(0.25f + 0.75f * random01(x, y, 9));
    }
  }
  return out;
}

inline g::RefCntAutoPtr<g::ITexture> comfort_texture(Host& host, const ComfortCase& c, int frame) {
  const std::vector<uint16_t> texels = comfort_picture(c, frame);
  g::TextureDesc d;
  d.Name = "a frame's picture", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = c.width, d.Height = c.height;
  d.Format = g::TEX_FORMAT_RGBA16_FLOAT, d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureSubResData sub(texels.data(), uint64_t(c.width) * 8);
  g::TextureData data(&sub, 1);
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, &data, &out);
  return out;
}

// ---------------------------------------------------------------------------------------------------------------
// The marks on the ground.

struct MarksCase {
  const char* name;
  double hour;
  float weather;
  int heightmap;  // 0: R16_UNORM as it is, 1: a k_16 held by R16_FLOAT, 2: by R16_SNORM, -1: none
  bool shadow;
  float eye[3], at[3];
  uint32_t width = 960, height = 540;
  uint32_t samples = 1;  // more: the marks go into multisampled targets, as with host MSAA, and every sample is compared
};

inline const std::vector<MarksCase>& marks_cases() {
  static const std::vector<MarksCase> all = {
      {"noon", 12.5, 0.0f, 0, true, {52.0f, 17.5f, 44.0f}, {64.0f, 14.0f, 62.0f}},
      {"evening", 18.0, 0.2f, 1, true, {60.0f, 16.4f, 58.0f}, {65.0f, 14.0f, 64.0f}},
      {"night", 1.0, 0.0f, 2, false, {70.0f, 18.0f, 50.0f}, {62.0f, 14.0f, 64.0f}},
      {"storm", 9.0, 0.9f, 0, true, {64.0f, 26.0f, 63.0f}, {64.0f, 14.0f, 64.5f}},
      {"far", 15.0, 0.0f, 1, false, {20.0f, 24.0f, 20.0f}, {64.0f, 14.0f, 64.0f}},
      {"no_heights", 14.0, 0.0f, -1, true, {58.0f, 17.0f, 52.0f}, {64.0f, 14.0f, 64.0f}},
      {"large", 10.0, 0.0f, 1, true, {52.0f, 17.5f, 44.0f}, {64.0f, 14.0f, 62.0f}, 1920, 1080},
      {"noon_msaa4", 12.5, 0.0f, 0, true, {52.0f, 17.5f, 44.0f}, {64.0f, 14.0f, 62.0f}, 960, 540, 4},
      {"evening_msaa2", 18.0, 0.2f, 1, true, {60.0f, 16.4f, 58.0f}, {65.0f, 14.0f, 64.0f}, 960, 540, 2},
      {"far_msaa4", 15.0, 0.0f, 1, false, {20.0f, 24.0f, 20.0f}, {64.0f, 14.0f, 64.0f}, 960, 540, 4},
      {"large_msaa4", 10.0, 0.0f, 1, true, {52.0f, 17.5f, 44.0f}, {64.0f, 14.0f, 62.0f}, 1920, 1080, 4},
  };
  return all;
}

// The hills: the same sum as marks_scene_ps's.
inline constexpr float kHills[4] = {14.0f, 0.45f, 0.35f, 0.27f};
inline float hill(float x, float z) { return kHills[0] + kHills[1] * (std::sin(x * kHills[2]) + std::cos(z * kHills[3])); }
// The terrain's constants: a heightmap of 129 texels over 128 m, 10 m high from 10 m (so that the bits stay under the
// infinities of a half).
inline constexpr uint32_t kHeightSize = 129;
inline constexpr float kScale[4] = {128.0f, 10.0f, 128.0f, 0.0f}, kOffset[4] = {0.0f, 10.0f, 0.0f, 0.0f};
inline constexpr float kUv[4] = {128.0f / 129.0f, 128.0f / 129.0f, 0.5f / 129.0f, 0.5f / 129.0f};

struct View {
  float right[3], up[3], forward[3];
  float half_x, half_y;        // tangents
  float wvp[2][4][4];          // near and far
  float depth[2][2];           // the viewports' depth ranges
  int32_t far_from = 0;        // the far part's scissor starts there, so that a scissor counts
};

inline void cross(const float* a, const float* b, float* out) {
  const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
  out[0] = x, out[1] = y, out[2] = z;
}
inline void unit(float* v) {
  const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  for (int i = 0; i < 3; ++i) v[i] /= n;
}

inline View view_of(const MarksCase& c) {
  View v{};
  for (int i = 0; i < 3; ++i) v.forward[i] = c.at[i] - c.eye[i];
  unit(v.forward);
  const float world_up[3] = {0.0f, 1.0f, 0.0f};
  cross(world_up, v.forward, v.right), unit(v.right);
  cross(v.forward, v.right, v.up);
  v.half_y = 0.55f, v.half_x = v.half_y * float(c.width) / float(c.height);
  // The game's depth partitions: 0.1 to 7.5 m and beyond, with 0.1 / distance stored in both.
  const float limits[2][2] = {{0.1f, 7.5f}, {7.5f, 5000.0f}};
  for (int p = 0; p < 2; ++p) {
    const float n = limits[p][0], f = limits[p][1], a = f / (f - n), b = -f * n / (f - n);
    const float* axes[4] = {v.right, v.up, v.forward, v.forward};
    const float scales[4] = {1.0f / v.half_x, 1.0f / v.half_y, a, 1.0f};
    for (int r = 0; r < 4; ++r) {
      float away = 0.0f;
      for (int i = 0; i < 3; ++i) v.wvp[p][r][i] = axes[r][i] * scales[r], away += axes[r][i] * c.eye[i];
      v.wvp[p][r][3] = -away * scales[r] + (r == 2 ? b : 0.0f);
    }
    v.depth[p][0] = 0.1f / n, v.depth[p][1] = 0.1f / f;
  }
  v.far_from = int32_t(c.width / 16);
  return v;
}

struct SceneConstants {
  float eye[4], right[4], up[4], forward[4], size[4], hills[4];
};

inline SceneConstants scene_constants(const MarksCase& c, const View& v) {
  SceneConstants k{};
  for (int i = 0; i < 3; ++i) {
    k.eye[i] = c.eye[i], k.right[i] = v.right[i], k.up[i] = v.up[i], k.forward[i] = v.forward[i];
  }
  k.eye[3] = v.half_x, k.up[3] = v.half_y;
  k.size[0] = float(c.width), k.size[1] = float(c.height);
  std::memcpy(k.hills, kHills, sizeof(kHills));
  return k;
}

inline g::RefCntAutoPtr<g::ITexture> height_texture(Host& host, int kind) {
  std::vector<uint16_t> texels(size_t(kHeightSize) * kHeightSize);
  for (uint32_t y = 0; y < kHeightSize; ++y) {
    for (uint32_t x = 0; x < kHeightSize; ++x) {
      const float h = std::clamp((hill(float(x), float(y)) - kOffset[1]) / kScale[1], 0.0f, 0.48f);
      texels[size_t(y) * kHeightSize + x] = uint16_t(h * 65535.0f + 0.5f);
    }
  }
  g::TextureDesc d;
  d.Name = "the heights", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = d.Height = kHeightSize, d.ArraySize = 1;
  d.Format = kind == 1 ? g::TEX_FORMAT_R16_FLOAT : kind == 2 ? g::TEX_FORMAT_R16_SNORM : g::TEX_FORMAT_R16_UNORM;
  d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureSubResData sub(texels.data(), uint64_t(kHeightSize) * 2);
  g::TextureData data(&sub, 1);
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, &data, &out);
  return out;
}

// The game's shadow map: three cascades round the drawing, with bars of shade.
inline constexpr uint32_t kShadowSize = 256;
inline void shadow_rows(float (&rows)[3][3][4]) {
  const float reach[3] = {14.0f, 45.0f, 160.0f};
  for (int i = 0; i < 3; ++i) {
    const float s = 1.0f / reach[i];
    const float middle[3] = {64.0f, 14.0f, 64.0f};
    const float axes[3][3] = {{s, 0.3f * s, 0.0f}, {0.0f, 0.2f * s, s}, {0.004f, -0.01f, 0.003f}};
    for (int r = 0; r < 3; ++r) {
      float w = r == 2 ? 0.5f : 0.0f;
      for (int k = 0; k < 3; ++k) rows[i][r][k] = axes[r][k], w -= axes[r][k] * middle[k];
      rows[i][r][3] = w;
    }
  }
}
inline g::RefCntAutoPtr<g::ITexture> shadow_texture(Host& host) {
  std::vector<float> texels(size_t(kShadowSize) * kShadowSize * 3);
  for (uint32_t layer = 0; layer < 3; ++layer)
    for (uint32_t y = 0; y < kShadowSize; ++y)
      for (uint32_t x = 0; x < kShadowSize; ++x)
        texels[(size_t(layer) * kShadowSize + y) * kShadowSize + x] = ((x / 9 + y / 17) % 3 == 0) ? 0.2f : 0.9f;
  g::TextureDesc d;
  d.Name = "the shadow map", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = d.Height = kShadowSize, d.ArraySize = 3;
  d.Format = g::TEX_FORMAT_R32_FLOAT, d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureSubResData sub[3];
  for (int i = 0; i < 3; ++i) {
    sub[i] = g::TextureSubResData(&texels[size_t(i) * kShadowSize * kShadowSize], uint64_t(kShadowSize) * 4);
  }
  g::TextureData data(sub, 3);
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, &data, &out);
  return out;
}

// The drawing: strokes as they come out of a picture turned into sand, on a mesh of half metre squares.
struct Drawing {
  std::vector<float> vertices;
  std::vector<uint8_t> rgba;
  uint32_t width = 300, height = 129;
  float right[2] = {0.8f, 0.6f}, up[2] = {0.6f, -0.8f};
  float fade_from = 40.0f, fade_to = 62.0f;
};
inline Drawing drawing() {
  Drawing d;
  d.rgba.resize(size_t(d.width) * d.height * 4);
  for (uint32_t y = 0; y < d.height; ++y) {
    for (uint32_t x = 0; x < d.width; ++x) {
      uint8_t* t = &d.rgba[(size_t(y) * d.width + x) * 4];
      const float wave = std::sin(float(x) * 0.21f + 3.0f * std::sin(float(y) * 0.07f));
      const float side = std::cos(float(x) * 0.21f + 3.0f * std::sin(float(y) * 0.07f));
      t[0] = uint8_t(127.5f + 100.0f * side), t[1] = uint8_t(127.5f + 60.0f * side * std::cos(float(y) * 0.07f));
      t[2] = uint8_t(255.0f - 70.0f * std::max(wave, 0.0f));
      t[3] = wave > -0.2f ? uint8_t(200 + int(50.0f * random01(x, y, 4))) : 0;
    }
  }
  const float across = 14.0f, down = 6.0f;
  const int nu = 28, nv = 12;
  const auto put = [&](int i, int j) {
    const float u = float(i) / float(nu), v = float(j) / float(nv);
    const float a = (u - 0.5f) * across, b = (0.5f - v) * down;
    const float x = 64.0f + d.right[0] * a + d.up[0] * b, z = 64.0f + d.right[1] * a + d.up[1] * b;
    // (The given height is a little off, as the game's file is.)
    const float words[5] = {x, hill(x, z) + 0.05f, z, u, v};
    d.vertices.insert(d.vertices.end(), words, words + 5);
  };
  for (int j = 0; j < nv; ++j)
    for (int i = 0; i < nu; ++i) {
      put(i, j), put(i + 1, j), put(i, j + 1);
      put(i + 1, j), put(i + 1, j + 1), put(i, j + 1);
    }
  return d;
}

// The rings: two flag zones on the ground, one on a roof over it, one half in it.
struct RingOf {
  float centre[3], radius, width, turn, colour[4];
};
inline constexpr RingOf kRings[4] = {
    {{64.0f, 14.0f, 64.0f}, 4.0f, 0.22f, 0.4f, {1.0f, 1.0f, 1.0f, 0.65f}},
    {{58.0f, 14.5f, 60.0f}, 2.0f, 0.5f, 1.7f, {0.2f, 0.4f, 1.0f, 0.8f}},
    {{70.0f, 16.8f, 61.0f}, 1.5f, 0.3f, 0.0f, {1.0f, 0.3f, 0.2f, 0.9f}},
    {{66.0f, 13.2f, 72.0f}, 6.0f, 3.0f, 5.0f, {1.2f, 0.9f, 0.1f, 1.0f}},
};

// The scene's targets with the scene drawn into them: with more than one sample a second pair of them too.
class SceneTargets {
 public:
  bool make(Host& host, uint32_t width, uint32_t height, uint32_t samples) {
    if (color && color->GetDesc().Width == width && color->GetDesc().Height == height && samples_ == samples) return true;
    samples_ = samples;
    g::TextureDesc d;
    d.Name = "scene colour", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = width, d.Height = height;
    d.Format = g::TEX_FORMAT_RGBA16_FLOAT, d.BindFlags = g::BIND_FLAGS(g::BIND_RENDER_TARGET | g::BIND_SHADER_RESOURCE);
    color.Release(), depth.Release();
    host.device->CreateTexture(d, nullptr, &color);
    d.Name = "scene depth", d.Format = g::TEX_FORMAT_D32_FLOAT;
    d.BindFlags = g::BIND_FLAGS(g::BIND_DEPTH_STENCIL | g::BIND_SHADER_RESOURCE);
    host.device->CreateTexture(d, nullptr, &depth);
    color_twin.Release(), depth_twin.Release(), side_by_side.Release();
    if (samples > 1) {
      d.SampleCount = samples;
      d.Name = "scene depth, multisampled", d.BindFlags = g::BIND_DEPTH_STENCIL;
      depth_twin = host.multisampled(d);
      d.Name = "scene colour, multisampled", d.Format = g::TEX_FORMAT_RGBA16_FLOAT;
      d.BindFlags = g::BIND_FLAGS(g::BIND_RENDER_TARGET | g::BIND_SHADER_RESOURCE);
      color_twin = host.multisampled(d);
      d.Name = "the samples", d.Width = width * samples, d.SampleCount = 1;
      host.device->CreateTexture(d, nullptr, &side_by_side);
      if (!depth_twin || !color_twin || !side_by_side || !make_split(host)) return false;
    }
    return color && depth && make_scene(host, 0) && (samples == 1 || make_scene(host, samples == 4 ? 2 : 1));
  }
  // The pipeline that draws the scene, for one sample, two or four.
  bool make_scene(Host& host, int which) {
    g::RefCntAutoPtr<g::IPipelineState>& pipeline = pipelines_[which];
    g::RefCntAutoPtr<g::IShaderResourceBinding>& binding = bindings_[which];
    if (!pipeline) {
      auto vs = host.shader("marks_scene_vs", g::SHADER_TYPE_VERTEX), ps = host.shader("marks_scene_ps", g::SHADER_TYPE_PIXEL);
      if (!vs || !ps) return false;
      g::GraphicsPipelineStateCreateInfo info;
      info.PSODesc.Name = "marks scene", info.PSODesc.PipelineType = g::PIPELINE_TYPE_GRAPHICS;
      info.GraphicsPipeline.SmplDesc.Count = 1u << which;
      auto& p = info.GraphicsPipeline;
      p.NumRenderTargets = 1, p.RTVFormats[0] = g::TEX_FORMAT_RGBA16_FLOAT, p.DSVFormat = g::TEX_FORMAT_D32_FLOAT;
      p.PrimitiveTopology = g::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, p.RasterizerDesc.CullMode = g::CULL_MODE_NONE;
      p.DepthStencilDesc.DepthEnable = true, p.DepthStencilDesc.DepthWriteEnable = true;
      p.DepthStencilDesc.DepthFunc = g::COMPARISON_FUNC_ALWAYS;
      info.pVS = vs, info.pPS = ps;
      info.PSODesc.ResourceLayout.DefaultVariableType = g::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
      host.device->CreateGraphicsPipelineState(info, &pipeline);
      if (!pipeline) return false;
      pipeline->CreateShaderResourceBinding(&binding, true);
      if (!constants_) {
        g::BufferDesc b;
        b.Name = "marks scene", b.Size = sizeof(SceneConstants), b.Usage = g::USAGE_DYNAMIC;
        b.BindFlags = g::BIND_UNIFORM_BUFFER, b.CPUAccessFlags = g::CPU_ACCESS_WRITE;
        host.device->CreateBuffer(b, nullptr, &constants_);
      }
      binding->GetVariableByName(g::SHADER_TYPE_PIXEL, "SceneConstants")->Set(constants_);
    }
    return true;
  }
  // The pass that lays the samples side by side, so that one picture is read back.
  bool make_split(Host& host) {
    if (split_) return true;
    auto vs = host.shader("marks_scene_vs", g::SHADER_TYPE_VERTEX), ps = host.shader("marks_samples_ps", g::SHADER_TYPE_PIXEL);
    if (!vs || !ps) return false;
    g::GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "marks samples", info.PSODesc.PipelineType = g::PIPELINE_TYPE_GRAPHICS;
    auto& p = info.GraphicsPipeline;
    p.NumRenderTargets = 1, p.RTVFormats[0] = g::TEX_FORMAT_RGBA16_FLOAT;
    p.PrimitiveTopology = g::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, p.RasterizerDesc.CullMode = g::CULL_MODE_NONE;
    p.DepthStencilDesc.DepthEnable = false, p.DepthStencilDesc.DepthWriteEnable = false;
    info.pVS = vs, info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = g::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    g::SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = g::FILTER_TYPE_POINT;
    g::ImmutableSamplerDesc samplers[] = {{g::SHADER_TYPE_PIXEL, "g_samples", point}};
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    host.device->CreateGraphicsPipelineState(info, &split_);
    if (!split_) return false;
    split_->CreateShaderResourceBinding(&split_binding_, true);
    return split_binding_ != nullptr;
  }
  void draw(g::IDeviceContext& x, const SceneConstants& k) {
    constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    void* mapped = nullptr;
    x.MapBuffer(constants_, g::MAP_WRITE, g::MAP_FLAG_DISCARD, mapped);
    std::memcpy(mapped, &k, sizeof(k));
    x.UnmapBuffer(constants_, g::MAP_WRITE);
    g::Viewport port(0.0f, 0.0f, k.size[0], k.size[1]);
    for (int twin = 0; twin < (samples_ > 1 ? 2 : 1); ++twin) {
      const int which = !twin ? 0 : samples_ == 4 ? 2 : 1;
      g::ITextureView* target = (twin ? color_twin : color)->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);
      x.SetRenderTargets(1, &target, (twin ? depth_twin : depth)->GetDefaultView(g::TEXTURE_VIEW_DEPTH_STENCIL), kMove);
      x.SetViewports(1, &port, 0, 0);
      x.SetPipelineState(pipelines_[which]);
      x.CommitShaderResources(bindings_[which], kMove);
      x.Draw(g::DrawAttribs(3, g::DRAW_FLAG_VERIFY_ALL));
    }
    x.SetRenderTargets(0, nullptr, nullptr, g::RESOURCE_STATE_TRANSITION_MODE_NONE);
  }
  // Every sample of the colour into side_by_side.
  void split(g::IDeviceContext& x) {
    constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
    g::ITextureView* target = side_by_side->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);
    x.SetRenderTargets(1, &target, nullptr, kMove);
    g::Viewport port(0.0f, 0.0f, float(side_by_side->GetDesc().Width), float(side_by_side->GetDesc().Height));
    x.SetViewports(1, &port, 0, 0);
    x.SetPipelineState(split_);
    split_binding_->GetVariableByName(g::SHADER_TYPE_PIXEL, "g_samples")
        ->Set(color_twin->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
    x.CommitShaderResources(split_binding_, kMove);
    x.Draw(g::DrawAttribs(3, g::DRAW_FLAG_VERIFY_ALL));
    x.SetRenderTargets(0, nullptr, nullptr, g::RESOURCE_STATE_TRANSITION_MODE_NONE);
  }
  // What the marks are drawn into, the depth the drawing is tested with, and the picture to read back.
  g::ITexture* drawn_color() const { return samples_ > 1 ? color_twin : color; }
  g::ITexture* drawn_depth() const { return samples_ > 1 ? depth_twin : depth; }
  g::ITexture* seen() const { return samples_ > 1 ? side_by_side : color; }
  bool multisampled() const { return samples_ > 1; }
  g::RefCntAutoPtr<g::ITexture> color, depth;

 private:
  uint32_t samples_ = 0;
  g::RefCntAutoPtr<g::ITexture> color_twin, depth_twin, side_by_side;
  g::RefCntAutoPtr<g::IPipelineState> pipelines_[3], split_;
  g::RefCntAutoPtr<g::IShaderResourceBinding> bindings_[3], split_binding_;
  g::RefCntAutoPtr<g::IBuffer> constants_;
};

inline bool write_field(const std::string& path, const Field& field) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const uint32_t size[2] = {field.width, field.height};
  const bool ok = std::fwrite(size, 4, 2, f) == 2 &&
                  std::fwrite(field.texels.data(), 4, field.texels.size(), f) == field.texels.size();
  std::fclose(f);
  return ok;
}
inline bool read_field(const std::string& path, Field& out) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  uint32_t size[2] = {};
  bool ok = std::fread(size, 4, 2, f) == 2 && size[0] && size[0] < 16384 && size[1] && size[1] < 16384;
  if (ok) {
    out.width = size[0], out.height = size[1];
    out.texels.resize(size_t(size[0]) * size[1] * 4);
    ok = std::fread(out.texels.data(), 4, out.texels.size(), f) == out.texels.size();
  }
  std::fclose(f);
  return ok;
}

}  // namespace marks_test
