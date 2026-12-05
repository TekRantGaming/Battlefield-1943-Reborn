// NativeXRenderer - a sky of its own (sky.h).

#include "sky.h"
#include "storm.h"

#include <mutex>

#include <rex/logging.h>

#include <algorithm>
#include <memory>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

#include "glsl.h"
#include <native_x_renderer/native_x_renderer.h>  // LightningStrike
#include <rex/cvar.h>

REXCVAR_DECLARE(double, native_grass_water_level);  // the level's water mesh height (grass.cpp; D242)

namespace native_x_renderer {
namespace renderer {
void SkySectionBegin(int part);  // renderer.cpp: the sky's parts' GPU times
void SkySectionEnd(int part);
}  // namespace renderer
extern std::atomic<bool> g_frame_dump_now;  // device.cpp DumpFrame: NXR_FRAME_DUMP's "rain" start (TraceRain, tests)

using namespace Diligent;

namespace {

// ---------------------------------------------------------------------------------------------------------------
// The noise (Beachhead's crates/sim/src/cloudnoise.rs, in C++): tiling volumes from fixed seeds.
//   shape, 128^3 RGBA8: R a Perlin fractal remapped by Worley cells ("Perlin-Worley"), G, B, A Worley fractals of
//     rising frequency; detail, 32^3 RGB8: three Worley fractals; the weather map, 512^2 RG8: two value-noise fractals.

uint64_t SplitMix(uint64_t& state) {
  state += 0x9e3779b97f4a7c15ull;
  uint64_t z = state;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}
float Uniform(uint64_t& state) { return (float(SplitMix(state) >> 40) + 1.0f) / 16777216.0f; }
uint64_t CellState(uint64_t seed, uint32_t ix, uint32_t iy, uint32_t iz) {
  const uint64_t key = (uint64_t(iz) << 42) ^ (uint64_t(iy) << 21) ^ uint64_t(ix);
  return seed ^ (key * 0x9e3779b97f4a7c15ull);
}
uint64_t Stream(uint64_t seed, uint64_t k) {
  uint64_t s = seed ^ (k * 0xd6e8feb86659fd93ull);
  return SplitMix(s);
}
int Wrap(int v, int n) {
  const int r = v % n;
  return r < 0 ? r + n : r;
}

struct WorleyGrid {
  uint32_t cells = 0;
  std::vector<std::array<float, 3>> points;
  WorleyGrid(uint32_t n, uint64_t seed) : cells(n), points(size_t(n) * n * n) {
    size_t i = 0;
    for (uint32_t z = 0; z < n; ++z)
      for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
          uint64_t s = CellState(seed, x, y, z);
          const float a = Uniform(s), b = Uniform(s), c = Uniform(s);
          points[i++] = {a, b, c};
        }
  }
  float Sample(const float p[3]) const {
    const int c = int(cells);
    const float q[3] = {p[0] * cells, p[1] * cells, p[2] * cells};
    const int base[3] = {int(std::floor(q[0])), int(std::floor(q[1])), int(std::floor(q[2]))};
    float best = 1e30f;
    for (int dz = -1; dz <= 1; ++dz) {
      const int cz = base[2] + dz, wz = Wrap(cz, c);
      for (int dy = -1; dy <= 1; ++dy) {
        const int cy = base[1] + dy, wy = Wrap(cy, c);
        for (int dx = -1; dx <= 1; ++dx) {
          const int cx = base[0] + dx;
          const auto& f = points[(size_t(wz) * cells + wy) * cells + Wrap(cx, c)];
          const float ex = cx + f[0] - q[0], ey = cy + f[1] - q[1], ez = cz + f[2] - q[2];
          best = std::min(best, ex * ex + ey * ey + ez * ez);
        }
      }
    }
    return 1.0f - std::min(std::sqrt(best), 1.0f);
  }
};
float WorleyFbm(const WorleyGrid& a, const WorleyGrid& b, const WorleyGrid& c, const float p[3]) {
  return 0.625f * a.Sample(p) + 0.25f * b.Sample(p) + 0.125f * c.Sample(p);
}

const float kGradients[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1},  {-1, 0, 1},
                                 {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
float Fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
float Perlin(const float p[3], uint32_t cells, uint64_t seed) {
  const int c = int(cells);
  const float q[3] = {p[0] * cells, p[1] * cells, p[2] * cells};
  const float base[3] = {std::floor(q[0]), std::floor(q[1]), std::floor(q[2])};
  const float t[3] = {q[0] - base[0], q[1] - base[1], q[2] - base[2]};
  const int i[3] = {int(base[0]), int(base[1]), int(base[2])};
  const float u[3] = {Fade(t[0]), Fade(t[1]), Fade(t[2])};
  auto corner = [&](int dx, int dy, int dz) {
    uint64_t s = CellState(seed, uint32_t(Wrap(i[0] + dx, c)), uint32_t(Wrap(i[1] + dy, c)), uint32_t(Wrap(i[2] + dz, c)));
    const float* g = kGradients[SplitMix(s) % 12];
    return g[0] * (t[0] - dx) + g[1] * (t[1] - dy) + g[2] * (t[2] - dz);
  };
  const float x00 = Lerp(corner(0, 0, 0), corner(1, 0, 0), u[0]), x10 = Lerp(corner(0, 1, 0), corner(1, 1, 0), u[0]);
  const float x01 = Lerp(corner(0, 0, 1), corner(1, 0, 1), u[0]), x11 = Lerp(corner(0, 1, 1), corner(1, 1, 1), u[0]);
  return std::clamp(Lerp(Lerp(x00, x10, u[1]), Lerp(x01, x11, u[1]), u[2]), -1.0f, 1.0f);
}
float PerlinFbm(const float p[3], uint32_t cells, uint64_t seed) {
  float sum = 0, amp = 1;
  for (uint32_t o = 0; o < 5; ++o) {
    sum += amp * Perlin(p, cells << o, seed + o);
    amp *= 0.5f;
  }
  return std::clamp(0.5f + 0.5f * sum, 0.0f, 1.0f);
}
uint8_t ToU8(float v) { return uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }
float Remap01(float v, float lo, float hi) { return std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f); }

// A volume of `size`^3 texels of 4 bytes, each slice filled by `texel(x, y, z, out)`, on every processor.
std::vector<uint8_t> FillVolume(uint32_t size, const std::function<void(uint32_t, uint32_t, uint32_t, uint8_t*)>& texel) {
  std::vector<uint8_t> data(size_t(size) * size * size * 4);
  const uint32_t threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::min(size, 16u));
  std::vector<std::thread> pool;
  std::atomic<uint32_t> next{0};
  for (uint32_t t = 0; t < threads; ++t)
    pool.emplace_back([&] {
      for (uint32_t z; (z = next.fetch_add(1)) < size;)
        for (uint32_t y = 0; y < size; ++y)
          for (uint32_t x = 0; x < size; ++x) texel(x, y, z, &data[((size_t(z) * size + y) * size + x) * 4]);
    });
  for (auto& t : pool) t.join();
  return data;
}
float Centre(uint32_t i, uint32_t size) { return (float(i) + 0.5f) / float(size); }

std::vector<uint8_t> ShapeVolume(uint32_t size, uint64_t seed) {
  const uint64_t ws = Stream(seed, 1), ps = Stream(seed, 2);
  std::vector<WorleyGrid> grids;
  for (uint32_t k = 0; k < 6; ++k) grids.emplace_back(4u << k, ws + k);
  return FillVolume(size, [&](uint32_t x, uint32_t y, uint32_t z, uint8_t* out) {
    const float p[3] = {Centre(x, size), Centre(y, size), Centre(z, size)};
    const float wfbm = WorleyFbm(grids[0], grids[1], grids[2], p);
    out[0] = ToU8(Remap01(PerlinFbm(p, 4, ps), wfbm - 1.0f, 1.0f));
    out[1] = ToU8(WorleyFbm(grids[1], grids[2], grids[3], p));
    out[2] = ToU8(WorleyFbm(grids[2], grids[3], grids[4], p));
    out[3] = ToU8(WorleyFbm(grids[3], grids[4], grids[5], p));
  });
}
std::vector<uint8_t> DetailVolume(uint32_t size, uint64_t seed) {
  const uint64_t ws = Stream(seed, 3);
  std::vector<WorleyGrid> grids;
  for (uint32_t k = 0; k < 5; ++k) grids.emplace_back(4u << k, ws + k);
  return FillVolume(size, [&](uint32_t x, uint32_t y, uint32_t z, uint8_t* out) {
    const float p[3] = {Centre(x, size), Centre(y, size), Centre(z, size)};
    for (uint32_t c = 0; c < 3; ++c) out[c] = ToU8(WorleyFbm(grids[c], grids[c + 1], grids[c + 2], p));
    out[3] = 255;
  });
}
float ValueNoise(float px, float py, uint32_t cells, uint64_t seed) {
  const int c = int(cells);
  const float qx = px * cells, qy = py * cells, fx = std::floor(qx), fy = std::floor(qy);
  const float tx = Fade(qx - fx), ty = Fade(qy - fy);
  auto at = [&](int dx, int dy) {
    uint64_t s = CellState(seed, uint32_t(Wrap(int(fx) + dx, c)), uint32_t(Wrap(int(fy) + dy, c)), 0);
    return Uniform(s);
  };
  return Lerp(Lerp(at(0, 0), at(1, 0), tx), Lerp(at(0, 1), at(1, 1), tx), ty);
}
float ValueFbm(float px, float py, uint32_t cells, uint64_t seed) {
  float sum = 0, amp = 1, norm = 0;
  for (uint32_t o = 0; o < 4; ++o) {
    sum += amp * ValueNoise(px, py, cells << o, seed + o);
    norm += amp;
    amp *= 0.5f;
  }
  return sum / norm;
}
std::vector<uint8_t> WeatherMap(uint32_t size, uint64_t seed) {
  const uint64_t rs = Stream(seed, 4), gs = Stream(seed, 5);
  std::vector<uint8_t> data(size_t(size) * size * 2);
  for (uint32_t y = 0; y < size; ++y)
    for (uint32_t x = 0; x < size; ++x) {
      data[(size_t(y) * size + x) * 2] = ToU8(ValueFbm(Centre(x, size), Centre(y, size), 4, rs));
      data[(size_t(y) * size + x) * 2 + 1] = ToU8(ValueFbm(Centre(x, size), Centre(y, size), 2, gs));
    }
  return data;
}
// The next mip level of a volume of 4 byte texels: each texel the mean of 2x2x2.
std::vector<uint8_t> HalveVolume(const std::vector<uint8_t>& src, uint32_t size) {
  const uint32_t n = size / 2;
  std::vector<uint8_t> dst(size_t(n) * n * n * 4);
  for (uint32_t z = 0; z < n; ++z)
    for (uint32_t y = 0; y < n; ++y)
      for (uint32_t x = 0; x < n; ++x)
        for (uint32_t c = 0; c < 4; ++c) {
          uint32_t sum = 0;
          for (uint32_t k = 0; k < 8; ++k)
            sum += src[((size_t(z * 2 + (k >> 2)) * size + y * 2 + ((k >> 1) & 1)) * size + x * 2 + (k & 1)) * 4 + c];
          dst[((size_t(z) * n + y) * n + x) * 4 + c] = uint8_t((sum + 4) / 8);
        }
  return dst;
}

constexpr uint32_t kShapeSize = 128, kDetailSize = 32, kWeatherSize = 512;

// ---------------------------------------------------------------------------------------------------------------
// The shaders.

constexpr const char* kVS = R"(#version 450
layout(location = 0) out vec2 v_uv;
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  v_uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// D193: the player is on foot (SetEyeOnFoot; true until told otherwise).
std::atomic<bool> g_eye_on_foot{true};
// The view is the player's own, alive in the world (SetEyeInWorld; true until told otherwise).
std::atomic<bool> g_eye_in_world{true};

// What both pixel shaders share: the constants, the ray of a view coordinate, and the sky's colour (Beachhead's
// sky_color.gdshaderinc: the gradient, the sun, at night the stars and the moon, the cirrus).
constexpr const char* kCommon = R"(#version 450
layout(std140, set = 0, binding = 0) uniform SkyConstants {
  vec4 inv0, inv1, inv2;  // the world from clip x, y and w, rows
  vec4 eye;               // xyz the camera; w the world's time, seconds
  vec4 to_ndc;            // the view's 0 to 1 coordinate to NDC (uv * xy + zw)
  vec4 view;              // xy the view's size in pixels; z the exposure; w the debug mode
  vec4 sun_dir;           // xyz toward the sun; w its energy
  vec4 sun_color;         // rgb; w the night, 0 to 1
  vec4 moon_dir;          // xyz toward the moon; w the cirrus's cover
  vec4 moon_color;        // rgb
  vec4 moon_light;        // rgb: the moon's light on the clouds
  vec4 fog_color, zenith_color, horizon_color, mid_color;  // the sky's palette, horizon to zenith
  vec4 cloud;             // x the cover, y the type, z the base's altitude, w the layer's thickness
  vec4 drift;             // xy the clouds' drift, m; z their slow change; w their density
  vec4 last0, last1, last2;  // the last frame's clip x, y and w from a world direction, rows
  vec4 last_to_ndc;          // and its view coordinate to NDC
  vec4 misc;                 // x this frame's number (the march's start in each pixel); y 1 with a last frame to blend; z the cloud layer's scale in the world; w how much of this frame the blend takes
  vec4 eye_world;            // xyz the camera in the world; w the sea's height there
  vec4 fog_a;                // x the haze's density at the sea, 1/m; y its scale height; z the ground fog's density; w its top over the sea
  vec4 fog_b;                // x the stored depth's numerator; y the rain shafts, 0 to 1; z 1 with the sea's height known; w the rain here, 0 to 1
  vec4 flash;                // xyz the lightning's place (x, the height over the sea, z); w its light now
  vec4 cover_m[9];           // the rain's cover: three cascades' transforms from the world, three rows each
  vec4 rain;                 // x how far the rain leans (the tangent); y 1 with a cover map; the lens: z how many of the rain's drops, w of a splash's (view.z and view.w: how strongly each shows)
  vec4 ssr;                  // D190: x the sea's reflection of the renderer's own (0 off, 1 on); y the wind, 0 to 1
  vec4 bolt;                 // D192: x how many of the bolt's pieces (0: none); y its light now; z pixels a metre makes at 1 m; w flags for the clouds: 1 skip hidden rays, 2 the checkerboard (half the texels marched a frame)
  vec4 bolt_box;             // the view's pixels it may show in (x0, y0, x1, y1)
  vec4 bolt_seg[144];        // each piece: its ends in the view's pixels (ax, ay, bx, by); their distances along the view, its half width (m), how bright
  vec4 gale;                 // D194: x the storm's mist, 0 to 1 (the ground fog filled in, low on the ground under what is seen)
  vec4 storm_a;              // D208: the hurricane (storm.h): its centre (x, z), its eye's radius and its rain shield's
  vec4 storm_b;              // its strength, its bands' turn, 1 while there is one, its volutus (D211)
  vec4 layers;               // D211: x the altocumulus's cover, y its brightness; z the clouds' shadows on (D214)
  vec4 storm_c;              // D229: the storm's clouds from the fluid: x on, y the density's gain, z the volume's width in rain shields, w the eye's opening
  vec4 ground_w;             // D231: the ground fog pushed about: xy its field's corner in the world (x, z), z 1 / its size, w 1 with one
  vec4 surf;                 // D231: the surface fog: x its density (1/m), y its depth (m), z how sparse (the noise's level its patches begin at), w 1 with it
  vec4 surf_b;               // x how high over the sea it reaches (m): low ground only
  vec4 terr_scale, terr_offset, terr_uv;  // D231: the terrain: world = (grid.x, height, grid.y) * scale + offset; uv = grid * uv.xy + uv.zw
  vec4 terr;                 // x its heightmap's size, y how its texels are read, z 1 with one
  vec4 mass_w;               // D232: the clouds' mass as particles: xy its grid's corner in the world (x, z), z 1 / its size, w 1 with one
  vec4 mass_b;               // x the rain under its gathered mass at its most (the match's weather's)
  vec4 wake_seg[48];         // D234: the planes' wakes: each piece's ends in the world (xyz) and how long ago (w), a then b
  vec4 wake_n;               // x how many pieces
  vec4 rooms[192];           // D222: per room (kMaxRooms) the world to its space (three rows), its half size and lift (w), its box on the view (0 to 1), its roof's slopes (xy)
  vec4 room_info;            // D222: x how many rooms; y 1 to tint them
  vec4 room_depth;           // D222: the world's farthest partition: stored depth = x / distance + y, from z down (z 0: none)
  vec4 rain_b;               // 0.4.8.6 (rain2): x the rain's lean turning now (radians a second), y the way it leans
  vec4 disco;                // Community Night 1: rgb the beat's colour (the lightning's light takes it), w how much (0: none)
  vec4 disco_b;              // x the beat's light now, y the bass, z the highs
  vec4 show_a;               // Wake Island's show: x its look (0 none, 1 the white and yellow light show, 2 the RGB club, 3 the storm's), y how much, z the song's time (s), w the beat's light
  vec4 show_b;               // xyz the level's middle (x, the sea's height, z), w its reach (m)
  vec4 show_c;               // rgb the beat's colour (as bright as a white), w the bass
  vec4 show_d;               // rgb the second colour, w the song's beat number
};
layout(set = 0, binding = 1) uniform sampler2D weatherTex;

vec3 Ray(vec2 uv) {
  vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  return normalize(vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c)));
}
float hash13(vec3 p) {
  p = fract(p * 0.1031);
  p += dot(p, p.zyx + 31.32);
  return fract((p.x + p.y) * p.z);
}
float h21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}
float vnoise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(h21(i), h21(i + vec2(1.0, 0.0)), f.x), mix(h21(i + vec2(0.0, 1.0)), h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
vec3 stars(vec3 rd) {
  vec3 q = rd * 95.0;
  vec3 id = floor(q);
  vec3 f = fract(q) - 0.5;
  float h = hash13(id);
  if (h < 0.975) return vec3(0.0);
  vec3 off = vec3(hash13(id + 7.1), hash13(id + 13.7), hash13(id + 29.3)) - 0.5;
  float d = length(f - off * 0.5);
  float mag = 0.35 + 0.65 * hash13(id + 3.3);
  float twinkle = 1.0 + 0.25 * sin(eye.w * (2.0 + 3.0 * h) + h * 400.0);
  vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.9, 0.75), hash13(id + 91.7));
  return tint * smoothstep(0.2, 0.02, d) * mag * mag * twinkle * 2.2;
}
// The moon's face without a picture of it: a lit sphere with a few dark seas of noise.
vec3 lunar_surface(vec2 uv) {
  float z = sqrt(max(0.0, 1.0 - dot(uv, uv)));
  float seas = smoothstep(0.45, 0.7, vnoise(uv * 2.3 + 4.0) * 0.6 + vnoise(uv * 5.1 + 9.0) * 0.4);
  float sphere_light = 0.40 + 0.60 * max(dot(vec3(uv, z), normalize(vec3(-0.25, 0.15, 1.0))), 0.0);
  return vec3(0.82, 0.83, 0.80) * mix(1.0, 0.62, seas) * sphere_light * 1.1;
}
// D238: the sky's colour at the horizon and under it. The haze's grey (fog_color) only as much as there is haze in the
// air (the fog's setting, the weather's mist); on a clear day the horizon's own colour a little lighter, so no grey
// wall stands at the horizon (the user, 24 Nov 2026: "get rid of the grey wall at the horizon, so we can make it look
// like infinite sea against the color of the sky like the original skybox does with haze").
vec3 low_haze() {
  return mix(horizon_color.rgb * 1.06, fog_color.rgb, 1.0 - exp(-fog_a.x * 1500.0));
}
vec3 sky_color(vec3 rd) {
  float up = clamp(rd.y, 0.0, 1.0);
  vec3 sky = mix(low_haze(), horizon_color.rgb, smoothstep(0.0, 0.1, up));
  sky = mix(sky, mid_color.rgb, smoothstep(0.1, 0.5, up));
  sky = mix(sky, zenith_color.rgb, smoothstep(0.5, 1.0, up));
  float night_amount = sun_color.w;
  float sun_cos = dot(rd, normalize(sun_dir.xyz));
  sky += sun_color.rgb * sun_dir.w * (0.18 * pow(max(sun_cos, 0.0), 8.0) + 0.6 * pow(max(sun_cos, 0.0), 400.0));
  float sun_edge = max(fwidth(sun_cos), 0.000006);
  float sun_disc = smoothstep(cos(radians(2.0)) - sun_edge, cos(radians(2.0)) + sun_edge, sun_cos);
  sky += sun_color.rgb * sun_disc * 6.0 * sun_dir.w;
  if (night_amount > 0.0) {
    float vis = smoothstep(0.02, 0.3, rd.y) * night_amount * night_amount;
    sky += stars(rd) * vis;
    vec3 md = normalize(moon_dir.xyz);
    float moon_cos = dot(rd, md);
    float edge = max(fwidth(moon_cos), 0.000004);
    float disc = smoothstep(cos(radians(1.5)) - edge, cos(radians(1.5)) + edge, moon_cos);
    vec3 moon_tex = vec3(0.0);
    if (disc > 0.0) {
      vec3 right = normalize(cross(abs(md.y) > 0.98 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0), md));
      vec3 top = cross(md, right);
      vec2 muv = vec2(dot(rd, right), dot(rd, top)) / sin(radians(1.5));
      moon_tex = lunar_surface(muv);
    }
    sky = mix(sky, moon_tex * 1.35, disc * night_amount);
    sky += moon_color.rgb * (0.10 * pow(max(moon_cos, 0.0), 400.0) + 0.035 * pow(max(moon_cos, 0.0), 24.0)) * night_amount;
  }
  // D211: altocumulus, a mid-level layer 5 km up (the user, 19 Nov 2026: "Clouds should be able to form on multiple
  // altitude layers, including cirrus high above"): small rounded cells in patches (two of the weather map's scales),
  // drifting slower than the low clouds, their tops lit toward the sun, grey beneath.
  if (rd.y > 0.01 && layers.x > 0.0) {
    vec2 hit = rd.xz / rd.y * 5000.0 + drift.xy * 0.35;
    float clump = smoothstep(0.35, 0.75, texture(weatherTex, hit / 26000.0 + 0.13).g);
    float cells = texture(weatherTex, hit / 2400.0).r * 0.55 + texture(weatherTex, hit / 700.0 + 0.41).g * 0.45;
    float c = smoothstep(1.0 - layers.x, 1.0 - layers.x + 0.18, cells) * clump;
    vec2 to_sun = normalize(sun_dir.xz + vec2(1e-4));
    float lit = texture(weatherTex, (hit - to_sun * 60.0) / 700.0 + 0.41).g;
    float shade = clamp(0.55 + (cells - lit) * 3.0, 0.25, 1.0);
    c *= smoothstep(0.01, 0.12, rd.y);
    vec3 grey = mix(fog_color.rgb, mid_color.rgb, 0.5) * 0.9;
    vec3 top = vec3(1.0) * (0.75 + 0.35 * sun_dir.w) * (1.0 - 0.92 * night_amount);
    sky = mix(sky, mix(grey, top, shade) * layers.y, c * 0.85);
  }
  // D212: the hurricane's wall seen from outside it: the low layer's own clouds fade into the horizon's haze a few
  // degrees up, so a storm a few kilometres off did not show. Toward the storm, over the angle its dense part takes,
  // its towers at the eyewall (3 km tall as it forms, 10 km at full strength; the anvil's flat top): dark blue-grey
  // in the sky's own colours, the top lit, the foot in the haze. Only while the eye is outside the dense part.
  // A thunderstorm's only since D234: a hurricane's deck is drawn by the clouds themselves now, low and wide, and this
  // dome painted behind it showed under the deck's middle as dark blocks of streaks (runs st_final_storm, rp_a; with
  // the far rain shafts off, run rp_b, the same; gone without it, run d234v).
  if (storm_b.z > 0.5 && storm_b.z < 1.5 && rd.y > -0.02) {
    vec2 to = storm_a.xy - eye.xz;
    float dist = length(to);
    float dense = storm_a.w * 0.75;
    if (dist > dense * 0.9) {
      float edge = max(dist - 1.1 * storm_a.z, 400.0);  // to the eyewall, where the towers stand (D226: 1.8 eyes before)
      vec2 dir = normalize(rd.xz + vec2(1e-5));
      float off = acos(clamp(dot(dir, to / dist), -1.0, 1.0));
      float span = asin(clamp(dense / dist, 0.0, 1.0));
      float across = off / max(span, 1e-3);
      if (across < 1.0) {
        float az = atan(dir.y, dir.x);
        // Its towers 0.6 km tall as the storm forms, 2 km at full strength (D213: 3 and 10 km before, too large for the
        // game's levels); an anvil's broad flat top.
        float tall = 600.0 + 1400.0 * smoothstep(0.25, 1.0, storm_b.x * smoothstep(0.0, 1.0, 1.0 - dist / (4.0 * storm_a.w)));
        float top = atan(tall / edge) * sqrt(max(1.0 - pow(across, 4.0), 0.0));
        top *= 0.75 + 0.25 * texture(weatherTex, vec2(az * 3.0, 0.37)).r + 0.15 * texture(weatherTex, vec2(az * 17.0, 0.71)).g;
        float el = asin(clamp(rd.y, -1.0, 1.0));
        if (el < top) {
          float h = clamp(el / max(top, 1e-3), 0.0, 1.0);
          // Billows: the weather map at two scales, alike across and up (stretched up it streaked like a curtain).
          float body = texture(weatherTex, vec2(az, el) * 5.0 + 0.1).r * 0.6 + texture(weatherTex, vec2(az, el) * 15.0 + 0.37).g * 0.4;
          // In the sky's own colours: a dark blue-grey body, its top lit near the horizon's brightness.
          vec3 base = mix(fog_color.rgb, horizon_color.rgb, 0.5);
          vec3 dark = base * mix(0.32, 0.5, body) * vec3(0.85, 0.92, 1.05);
          vec3 lit = horizon_color.rgb * 1.05;
          vec3 wall = mix(dark, lit, smoothstep(0.75, 1.0, h) * (0.4 + 0.6 * body));
          // (D225: its foot a curtain of rain, not a flat slab: falling streaks, lighter and hazier toward the horizon,
          // so under a near deck, where only its lowest degrees show, it reads as rain beyond, run stypec1.)
          float shafts = texture(weatherTex, vec2(az * 24.0, el * 1.5 + 0.13)).r;
          float foot = 1.0 - smoothstep(0.0, 0.08, el);
          wall = mix(wall, mix(fog_color.rgb, base * 0.6, 0.35 + 0.4 * shafts), foot * 0.75);
          wall *= 1.0 - 0.9 * night_amount;
          // (D225: its sides fade over 40% of its width, 15% before; and it shows only out from under the storm, from
          // its rain shield's edge: under the shield's deck only a strip of it showed at the horizon, a flat dark slab
          // with hard ends, run stypeb0.)
          float amount = storm_b.x * smoothstep(1.0, 0.6, across) * smoothstep(top, top * 0.93, el);
          // (D226: none from near the cloud base up: drawn as from the ground, it stood from a plane over the clouds
          // as a dark slab out of the deck, run hurrup_a; up there the clouds below show the storm themselves.)
          float base_h = cloud.z * max(misc.z, 1e-3);
          amount *= 1.0 - smoothstep(base_h * 0.7, base_h * 1.05, eye_world.y - eye_world.w);
          float haze = 1.0 - exp(-edge / 30000.0);
          sky = mix(sky, mix(wall, fog_color.rgb, haze * 0.8), amount * smoothstep(storm_a.w * 0.95, storm_a.w * 1.35, dist));
        }
      }
    }
  }
  // Cirrus: the ray to a plane 10 km up, the weather map stretched along the upper wind into streaks.
  float cirrus = moon_dir.w;
  if (rd.y > 0.01 && cirrus > 0.0) {
    vec2 hit = rd.xz / rd.y * 10000.0 + drift.xy * 0.6;
    vec2 along = normalize(vec2(-0.97, -0.24));
    vec2 cuv = vec2(dot(hit, along) / 60000.0, dot(hit, vec2(-along.y, along.x)) / 9000.0);
    float n = texture(weatherTex, cuv).r * 0.65 + texture(weatherTex, cuv * 3.7 + 0.31).r * 0.35;
    float c = smoothstep(1.0 - cirrus, 1.0 - cirrus + 0.35, n);
    c *= smoothstep(0.01, 0.15, rd.y);
    sky = mix(sky, vec3(1.0) * (0.8 + 0.3 * sun_dir.w) * (1.0 - 0.93 * night_amount), c * 0.55);
  }
  return sky;
}
)";

// The clouds (Beachhead's cloud_core.gdshaderinc, without its towers and its storms): a layer between two altitudes on
// a round planet, marched along the ray; premultiplied light in rgb and what shows through in a.
constexpr const char* kCloudBindings = R"(
layout(set = 0, binding = 2) uniform sampler3D shapeTex;
layout(set = 0, binding = 3) uniform sampler3D detailTex;
layout(set = 0, binding = 7) uniform sampler2D cloudDepthTex;  // the view's depth (full size), for the hidden rays
layout(set = 0, binding = 8) uniform sampler2D stormCloudTex;  // D229: the storm's flow map from the fluid
layout(set = 0, binding = 10) uniform sampler2D cloudMassTex;  // D232: the clouds' mass as particles (cloud_mass.h)
layout(set = 0, binding = 9) uniform sampler2D stormConvTex;   // D229: its convection
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_where;
)";
// The clouds' density where they are (D214: shared with the fog's pass, for the clouds' shadows on the ground).
constexpr const char* kCloudShared = R"(
const float PI = 3.14159265;
const float PLANET_R = 6360000.0;
const float shape_scale = 9000.0;
const float detail_scale = 1400.0;
const float weather_scale = 40000.0;
const float max_distance = 30000.0;
const float interior_extinction = 0.60;
const float outside_extinction = 0.16;
const int steps = 48;
const int light_steps = 5;

vec2 sphere_hits(vec3 ro, vec3 rd, float r) {
  vec3 c = vec3(ro.x, -PLANET_R, ro.z);
  vec3 oc = ro - c;
  float b = dot(oc, rd);
  float q = dot(oc, oc) - r * r;
  float h = b * b - q;
  if (h < 0.0) return vec2(-1.0);
  h = sqrt(h);
  return vec2(-b - h, -b + h);
}
float altitude(vec3 p, vec3 cam) { return length(p - vec3(cam.x, -PLANET_R, cam.z)) - PLANET_R; }
float remap(float v, float lo, float hi, float a, float b) { return a + (clamp(v, lo, hi) - lo) / max(hi - lo, 1e-5) * (b - a); }
float height_gradient(float h, float ctype) {
  float stratus = smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.15, 0.3, h));
  float cumulus = smoothstep(0.0, 0.04, h) * (1.0 - smoothstep(0.35, 0.9, h));
  float cb = smoothstep(0.0, 0.1, h) * (1.0 - smoothstep(0.85, 1.0, h));
  return ctype < 0.5 ? mix(stratus, cumulus, ctype * 2.0) : mix(cumulus, cb, ctype * 2.0 - 1.0);
}
// The fair-weather deck in three altitude bands, each with its own pattern: clouds above and below each other.
float layer_amount(float cov, float thick) {
  return smoothstep(900.0, 1200.0, thick) * (1.0 - smoothstep(1600.0, 2200.0, thick)) * (1.0 - smoothstep(0.7, 0.95, cov));
}
float cloud_density(vec3 p, vec3 cam, bool cheap) {
  float coverage = cloud.x, cloud_type = cloud.y, base_altitude = cloud.z, thickness = cloud.w;
  float evolve = drift.z;
  vec2 wp = p.xz + drift.xy;
  float alt = altitude(p, cam);
  if (alt - base_altitude > thickness + 400.0) return 0.0;
  float lay = layer_amount(coverage, thickness) * (1.0 - smoothstep(0.15, 0.4, cloud_type));
  float band_h = mix(thickness, thickness / 3.0, lay);
  float band = lay > 0.01 ? clamp(floor((alt - base_altitude) / band_h), 0.0, 2.0) : 0.0;
  wp += band * vec2(7300.0, 4100.0);
  vec2 wm = texture(weatherTex, wp / weather_scale).rg;
  float cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
  // D208: the storm's cloud where it is: a whole deck under its strength, its layers merged into one. D226: by its
  // look (storm.h storm_look: a hurricane's dense core, its bands and their gaps), and none in a hurricane's eye.
  vec2 storm_p = p.xz * max(misc.z, 1e-3);
  float storm = storm_look(storm_p, storm_a, storm_b);
  // D229: the storm made of the sky's own clouds (renderer.cpp StepStormClouds): where the fluid's air has carried them
  // from (its flow map, storm_c.z rain shields across round the storm's centre, nothing at its edges), the weather map
  // and the shape read there, so the clouds coming in are pulled round into the storm; its two phases blended (b's
  // share flow_w). Its convection, times the storm's strength, in place of the drawn shape.
  vec2 flow_a = vec2(0.0), flow_b = vec2(0.0);
  float flow_w = 0.0;
  bool flowing = false;
  if (storm_c.x > 0.5) {
    vec2 suv = (storm_p - storm_a.xy) / (storm_a.w * storm_c.z) + 0.5;
    float in_field = 1.0 - smoothstep(0.4, 0.48, max(abs(suv.x - 0.5), abs(suv.y - 0.5)));
    vec4 flow = textureLod(stormCloudTex, clamp(suv, 0.0, 1.0), 0.0) * (in_field * storm_a.w / (1000.0 * max(misc.z, 1e-3)));
    flow_a = flow.xy, flow_b = flow.zw, flow_w = 1.0 - storm_c.y;
    flowing = in_field > 0.0;
    // (The weather map as carried, the lowest band's, baked by the fluid with both phases blended: one read here
    // instead of two at the flowed places in every sample of the march.)
    vec4 conv = textureLod(stormConvTex, clamp(suv, 0.0, 1.0), 0.0);
    if (band < 0.5) {
      wm = mix(wm, conv.gb, in_field);
      cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
    }
    storm = clamp(conv.r, 0.0, 1.0) * in_field * storm_b.x;
  }
  // D232: the clouds' mass as particles (cloud_mass.h; a developer's first slice): how many of its tracers are here
  // makes the sky's own clouds here more or less (the weather map's cover, the lowest band's): at rest (a half) as
  // they are, gathered they thicken and tower, drawn away they thin and clear. Nothing changes outside its grid.
  // The storm is the clouds it has gathered ("Can we have the storm just build FROM the clouds, instead of it being
  // it's own thing?"): with the mass, its drawn look (D226) and the fluid's convection (D229) are not laid over the
  // sky; where the mass is well over what the sky has at rest, that is the storm's cloud (a whole deck, towering),
  // and its eye is where the tracers do not go, not a drawn one.
  float in_mass = 0.0;
  if (mass_w.w > 0.5) {
    vec2 muv = (storm_p - mass_w.xy) * mass_w.z;
    vec2 medge = min(muv, 1.0 - muv);
    in_mass = smoothstep(0.0, 0.06, min(medge.x, medge.y));
    if (in_mass > 0.0) {
      float mass = clamp(textureLod(cloudMassTex, muv, 0.0).r, 0.0, 1.0);
      if (band < 0.5) {
        wm.r = mix(wm.r, clamp(wm.r * (0.25 + 1.5 * mass) + (mass - 0.5) * 0.5, 0.0, 1.0), in_mass);
        cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
      }
      float gathered = smoothstep(0.74, 0.98, mass);
      // (A hurricane's gathered cloud in spiral bands, as its drawn look has them (storm.h storm_look): the mass alone
      // is an even disc, and from above or outside an even disc is a drum, not a storm turning.)
      if (storm_b.z > 1.5 && storm_b.z < 2.5) {
        vec2 sd = storm_p - storm_a.xy;
        float sr = length(sd), swall = 1.25 * storm_a.z;
        float sband = 0.5 + 0.5 * cos(2.0 * atan(sd.y, sd.x + 1e-4) - 5.5 * log(max(sr, swall) / swall) - storm_b.y);
        float score = 1.0 - smoothstep(0.30 * storm_a.w, 0.46 * storm_a.w, sr);
        gathered *= max(score, mix(0.42, 1.0, smoothstep(0.20, 0.95, sband)));
      }
      storm = mix(storm, gathered, in_mass);
    }
  }
  cover = mix(cover, 1.0, 0.92 * storm);
  // (taken off the density at its end; D229: with the fluid, as far as its eye has opened)
  // (D234, the user, 23 Nov 2026: "The eye of the hurricane looks covered. It should be a clear hole to the sky": a
  // thirtieth of the density left there was still a whole layer's depth of cloud, opaque from above and below. None.)
  float eye_clear = 1.0 - storm_eye(storm_p, storm_a, storm_b) * (storm_c.x > 0.5 ? storm_c.w : 1.0) * (1.0 - in_mass);
  lay *= 1.0 - storm;
  // D211: in the storm's bands the low clouds tower (cumulonimbus: the tallest kind, the whole layer's depth).
  float storm_type = smoothstep(0.2, 0.7, storm);
  float local_type = clamp(cloud_type + (wm.g - 0.5) * 0.8 + (wm.r - 0.5) * 0.6, 0.0, 1.0);
  // (D234: a hurricane's clouds round its eye on the deck's foot too. The storm's cloud is cleared in the eye a little
  // further out than the eye clears the sky's own, so a ring of the ordinary low clouds, on their own base 400 m under
  // the storm's, hung under the deck round the eye, sunlit down it: from outside a bright lump under the storm's middle
  // (the user, 23 Nov 2026: "The underside of the center of the storm protrudes like a nipple"; runs rp_a, d234v3).)
  float round_eye = storm_b.z > 1.5 && storm_b.z < 2.5
      ? 1.0 - smoothstep(1.2, 1.8, length(storm_p - storm_a.xy) / max(storm_a.z, 1.0)) : 0.0;
  local_type = mix(local_type, 1.0, max(storm_type, round_eye));
  float local_base = base_altitude + local_type * local_type * 400.0;
  local_base += (vnoise(wp / 3200.0 + 17.0) - 0.5) * mix(300.0, 0.0, lay);
  float local_thick = thickness * mix(0.3, 1.0, smoothstep(0.3, 0.9, local_type));
  // A hurricane is low and wide (the user, 23 Nov 2026: "The storm is too tall, which results in it looking like a
  // giant cylinder vs a swirling hurricane"): a level-sized storm a kilometre or two across filled the layer's whole
  // depth, 2.8 km, taller than it was wide. Its cloud is no deeper than three tenths of its rain shield's radius at
  // the eye's wall, and under half of that at its edge: a disc that rises to the wall, as the real one's deck does.
  float hurricane = storm_b.z > 1.5 && storm_b.z < 2.5 ? 1.0 : 0.0;
  if (hurricane > 0.5 && (storm > 0.0 || round_eye > 0.0)) {  // (D234: round its eye as well: no taller than the wall)
    float flat_h = clamp(0.30 * storm_a.w / max(misc.z, 1e-3), 220.0, thickness);
    flat_h *= mix(1.0, 0.45, smoothstep(0.25, 0.95, length(storm_p - storm_a.xy) / max(storm_a.w, 1.0)));
    local_thick = mix(local_thick, min(local_thick, flat_h), max(storm_type, round_eye));
  }
  // The bands' own heights and depths only where there are bands: times nothing (lay 0, as with the layer's depth and
  // kind now) they change nothing, and their two noises were worked out for every sample (the Night Ops performance
  // pass, 20 Nov 2026). gale.w 1: the old way.
  if (lay > 0.0 || gale.w > 0.5) {
    local_base += lay * (band * band_h - local_type * local_type * 400.0 + vnoise(wp / 2600.0 + 31.0) * 90.0);
    local_thick = mix(local_thick, band_h * 0.66 * mix(0.45, 1.0, vnoise(wp / 4200.0 + 41.0)), lay);
  }
  // How deep inside a cloud mass this column is, from the shape noise at the base: small puffs stay shallow.
  // The depth only thins the column (times 0.32 to 1), so a sample under its base or over the column's whole depth is
  // out of the cloud whatever the noise there: its look up is passed over (the Night Ops performance pass, 20 Nov
  // 2026: most of the march's samples lie in the layer's shell over the low clouds' tops). gale.z 1: the old way.
  float above = alt - local_base;
  float h = -1.0;
  if (gale.z > 0.5 || (above >= 0.0 && above <= local_thick * 1.001)) {
    vec4 fs = textureLod(shapeTex, vec3(wp.x + flow_a.x, local_base + evolve * 40.0, wp.y + flow_a.y) / shape_scale, 2.0);
    if (flowing)  // (D229)
      fs = mix(fs, textureLod(shapeTex, vec3(wp.x + flow_b.x, local_base + evolve * 40.0, wp.y + flow_b.y) / shape_scale, 2.0),
               flow_w);
    float foot = clamp((fs.r - (1.0 - cover)) / max(cover, 1e-3), 0.0, 1.0);
    local_thick *= mix(0.32, 1.0, pow(foot, mix(0.6, 0.95, lay)));
    // (D234: a hurricane's deck heaped, not a plateau: under a whole cover every column reached the cap and its top was
    // one flat grey shelf from above, run st_form1. Its columns' heights by the shape at their foot and by how much of
    // the storm's cloud the air has gathered there, so its bands stand up out of the deck.)
    if (hurricane > 0.5 && storm > 0.0) {
      local_thick *= mix(1.0, clamp(0.2 + 0.95 * fs.r, 0.3, 1.0) * mix(0.55, 1.0, smoothstep(0.3, 0.9, storm)), storm_type);
      // (Turrets on it: under a whole cover every sample up to the column's top is cloud, so the deck's top is its
      // columns' heights, and by the shape at 9000 those change slowly: round the eye, where the storm is whole, it was
      // one smooth lit surface from above, a disc of icing (runs st_eye1, d234v). Their heights by the shape at a
      // quarter of that scale too.)
      float turret = textureLod(shapeTex, vec3(wp.x + flow_a.x, local_base * 0.5, wp.y + flow_a.y) / 2200.0, 1.0).r;
      local_thick *= mix(1.0, mix(0.6, 1.08, smoothstep(0.25, 0.8, turret)), storm_type);
    }
    h = above / local_thick;
  }
  float low = 0.0;
  // The shape at this height can be no more than its profile here (`shape_most`: the noise's remap is 0 to 1), and
  // the cloud is 0 wherever that is under the cover's threshold, while the storm does not fill the deck in (under 0.3
  // its fill below is exactly nothing): then the shape's look up and the rest are passed over (the Night Ops
  // performance pass, 20 Nov 2026: the clear night's thin cloud made the march the sky's most). gale.y 1: the old way.
  // (The profile only inside the layer, as before: worked out for every sample it cost more than the look up saved.)
  float dome = 0.0, shape_most = 0.0;
  bool can_show = false;
  if (h >= 0.0 && h <= 1.0) {
    dome = smoothstep(0.0, 0.05, h) * sqrt(max(1.0 - pow(h, 1.7), 0.0)) * mix(1.0, 0.8, smoothstep(0.55, 1.0, h));
    shape_most = mix(height_gradient(h, local_type), dome, lay);
    can_show = shape_most > 1.0 - cover || storm > 0.3 || gale.y > 0.5;
  }
  if (can_show) {
    vec3 sp = vec3(wp.x, p.y + evolve * 40.0, wp.y) / shape_scale;
    vec4 s = textureLod(shapeTex, sp + vec3(flow_a.x / shape_scale, 0.0, flow_a.y / shape_scale + evolve * 0.002), 0.0);
    // (D229: the two phases' shapes blended, their contrast kept: an even blend of two noises is flatter than either.)
    if (flowing) {
      vec4 sb = textureLod(shapeTex, sp + vec3(flow_b.x / shape_scale, 0.0, flow_b.y / shape_scale + evolve * 0.002), 0.0);
      float keep = inversesqrt(flow_w * flow_w + (1.0 - flow_w) * (1.0 - flow_w));
      s = clamp((mix(s, sb, flow_w) - 0.5) * keep + 0.5, 0.0, 1.0);
    }
    float wfbm = s.g * 0.625 + s.b * 0.25 + s.a * 0.125;
    float base = remap(s.r, wfbm - 1.0, 1.0, 0.0, 1.0);
    base *= shape_most;
    float c = remap(base, 1.0 - cover, 1.0, 0.0, 1.0);
    c = clamp(c * (1.0 + 0.3 * lay), 0.0, 1.0);
    if (c > 0.0 && !cheap) {
      vec2 dw = wp + mix(flow_a, flow_b, flow_w);  // (D229)
      vec3 d = textureLod(detailTex, vec3(dw.x, p.y, dw.y) / detail_scale + evolve * 0.01, 0.0).rgb;
      float dfbm = d.r * 0.625 + d.g * 0.25 + d.b * 0.125;
      float erode = mix(dfbm, 1.0 - dfbm, clamp(h * 4.0, 0.0, 1.0));
      c = remap(c, erode * 0.7 * (1.0 - 0.25 * lay), 1.0, 0.0, 1.0);
    }
    if (!cheap) c = clamp(c * mix(2.2, 1.0, lay), 0.0, 1.0);  // crisp silhouettes in fair weather
    // D217: under the storm a whole deck, its noise only its underside's texture (at 75% between the bands the cover
    // alone left broken cumulus and blue sky, run stormsky1): filled in from 30% of its strength, whole by 70%.
    // Seen from outside (the user, 23 Nov 2026: "Yes, fix its look"; runs cstorm4_in, cstorm4_out): filled so through
    // 8 to 80% of the layer's whole depth wherever the storm was over 0.3, it stood as a pale slab with straight sides
    // and a flat top. The fill is the storm's deck, the lowest fifth or so of the layer; it reaches higher only toward
    // the storm's core, as far up as the shape noise has it there (a heaped top, not a lid), and thins out to its
    // top. Over it the cloud is the tall kind's own shape and erosion, as anywhere. From below it is the same deck.
    float core = smoothstep(0.55, 0.95, storm);
    // (A hurricane's deck, already low: filled through most of its own depth.)
    float fill_top = mix(mix(0.22, 0.62, hurricane), 0.86, core * (0.45 + 0.55 * s.r));
    float fill = smoothstep(0.3, 0.7, storm) * smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(fill_top * 0.62, fill_top, h));
    c = mix(c, max(c, 0.55 + 0.45 * base), fill);
    low = max(c, 0.0);
  }
  // D211: the volutus, a roll cloud along the storm's gust front (the user: "Cloud generation should match photoreal
  // topical clouds too, including volutus clouds"): a long horizontal tube low in the layer just outside the rain
  // shield, its cross-section 450 of the layer's units round, broken here and there along its length and eroded at its
  // edges, while the storm comes in (storm_b.w). A thunderstorm's only (D234): round a hurricane it was a whole ring
  // at the rain shield's edge, seen from above a smooth white arc drawn round the storm (runs st_eye1, st_form1); a
  // roll cloud is a gust front's, and a hurricane's edge is its outer bands.
  if (storm_b.w > 0.0 && storm_b.z > 0.5 && storm_b.z < 1.5) {
    float ws = max(misc.z, 1e-3);
    vec2 rel = p.xz * ws - storm_a.xy;
    float ring = (storm_a.w * 1.05) / ws;
    vec2 q = vec2(length(rel) / ws - ring, (alt - base_altitude - 380.0) * 1.3) / 450.0;
    float tube = 1.0 - smoothstep(0.45, 1.0, length(q));
    if (tube > 0.0) {
      float along = atan(rel.y, rel.x) * ring;
      float breaks = smoothstep(0.25, 0.55, vnoise(vec2(along / 2600.0, 3.7)));
      vec4 s = textureLod(shapeTex, vec3(p.x, p.y * 2.0, p.z) / 3000.0, 0.0);
      float roll = tube * breaks * (0.55 + 0.45 * s.r);
      if (!cheap) {
        vec3 d = textureLod(detailTex, p / detail_scale, 0.0).rgb;
        roll = remap(roll, (d.r * 0.625 + d.g * 0.25 + d.b * 0.125) * 0.5, 1.0, 0.0, 1.0);
      }
      low = max(low, clamp(roll * 1.6, 0.0, 1.0) * storm_b.w);
    }
  }
  // D226: none in a hurricane's eye. (Taken off the cover instead, the cover near nothing there, the GPU was lost
  // on the AMD driver as the level loaded, runs hurrup_b, hurrup_b2; bisected, runs bisect_a and bisect_b.)
  return low * drift.w * (1.0 + 0.9 * storm) * eye_clear;
}
)";
constexpr const char* kCloudPS = R"(
float hg(float cos_t, float g) {
  float g2 = g * g;
  return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * cos_t, 1.5));
}
float ign(vec2 px) { return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))); }
// Where the ray crosses the cloud layer; false when it does not.
bool cloud_shell(vec3 cam, vec3 rd, out float t0, out float t1) {
  float base_altitude = cloud.z, top = cloud.w + 400.0;
  float cam_alt = altitude(cam, cam);
  vec2 lo = sphere_hits(cam, rd, PLANET_R + base_altitude);
  vec2 hi = sphere_hits(cam, rd, PLANET_R + base_altitude + top);
  if (cam_alt < base_altitude) {
    t0 = lo.y;
    t1 = hi.y;
  } else if (cam_alt > base_altitude + top) {
    t0 = hi.x;
    t1 = lo.x > 0.0 ? lo.x : hi.y;
  } else {
    t0 = 0.0;
    t1 = lo.x > 0.0 ? lo.x : hi.y;
  }
  t0 = max(t0, 0.0);
  return t1 > t0;
}
// D234: the planes' wakes (the user, 23 Nov 2026: "if a plane were to fly through a cloud, it should punch out the
// other side pulling a short wisp trail like it realistically would"). Pieces of their paths (renderer.cpp WakeInputs)
// carve a hole along them, 28 m round growing a metre a second, held 15 s and closing by 45 s; and for half a
// minute the cloud a plane came out of is drawn out after it past the far side as a tongue that thins. Which pieces a
// pixel's ray passes near is found once (a bit each), so the march's samples look at none of them unless it does.
// (28 m and a metre a second: 22 m and half a metre were hardly seen from outside a cloud, run wk2.)
float wake_radius(float age) { return 28.0 + 1.0 * age; }
uint wake_mask(vec3 cam, vec3 rd, float world_scale) {
  uint mask = 0u;
  int n = min(int(wake_n.x + 0.5), 24);
  for (int i = 0; i < n; ++i) {
    vec4 wa = wake_seg[i * 2], wb = wake_seg[i * 2 + 1];
    vec3 sea = vec3(0.0, eye_world.w, 0.0);  // (the layer's heights are over the sea's)
    vec3 a = (wa.xyz - sea) / world_scale, ab = (wb.xyz - sea) / world_scale - a, w0 = cam - a;
    float aa = max(dot(ab, ab), 1e-6), bb = dot(rd, ab), dd = dot(rd, w0), ee = dot(ab, w0);
    float den = aa - bb * bb;
    float s = den > 1e-6 ? clamp((ee - bb * dd) / den, 0.0, 1.0) : 0.0;
    float t = max(dot(a + ab * s - cam, rd), 0.0);
    s = clamp(dot(cam + rd * t - a, ab) / aa, 0.0, 1.0);
    vec3 dv = cam + rd * t - (a + ab * s);
    float reach = (wake_radius(max(wa.w, wb.w)) * 1.3 + 30.0) / world_scale;
    if (dot(dv, dv) < reach * reach) {
      mask |= 1u << uint(i);
    }
  }
  return mask;
}
float wake_density(vec3 p, vec3 cam, uint mask, float world_scale) {
  float keep = 1.0, tongue = 0.0;
  vec3 pull = vec3(0.0);
  int n = min(int(wake_n.x + 0.5), 24);
  for (int i = 0; i < n; ++i) {
    if ((mask & (1u << uint(i))) == 0u) continue;
    vec4 wa = wake_seg[i * 2], wb = wake_seg[i * 2 + 1];
    vec3 sea = vec3(0.0, eye_world.w, 0.0);
    vec3 a = (wa.xyz - sea) / world_scale, ab = (wb.xyz - sea) / world_scale - a;
    float aa = max(dot(ab, ab), 1e-6);
    float s = clamp(dot(p - a, ab) / aa, 0.0, 1.0);
    float r = length(p - a - ab * s) * world_scale;
    float age = mix(wa.w, wb.w, s);
    // (Its edge torn, not a bored tube: a perfectly round tunnel with smooth walls, run st_wake3. Torn by the detail's
    // own 3D noise at two scales: a 2D noise with the height added in layered it every 13 m, and from outside the hole's
    // walls stood in ribs like contour lines, runs wk4, wk5.)
    vec3 q = p * world_scale;
    float torn = textureLod(detailTex, q / 45.0, 0.0).r * 0.65 + textureLod(detailTex, q / 17.0 + 0.37, 0.0).g * 0.35;
    float rad = wake_radius(age) * (0.6 + 0.8 * torn);
    keep = min(keep, mix(smoothstep(0.55 * rad, 1.15 * rad, r), 1.0, smoothstep(15.0, 45.0, age)));
    float g = exp(-(r * r) / (0.6 * rad * rad)) * (1.0 - smoothstep(4.0, 30.0, age));
    if (g > tongue) {
      tongue = g;
      pull = ab * inversesqrt(aa) * (40.0 + 3.0 * age) / world_scale;
    }
  }
  float d = cloud_density(p, cam, false);
  float here = d * keep;
  // (Only out of the cloud: inside it the hole stays a hole.)
  if (tongue > 0.01 && d < 0.05) here += cloud_density(p - pull, cam, false) * 0.7 * tongue * (1.0 - d / 0.05);
  return here;
}
void main() {
  // The layer is marched at its own scale (Beachhead's), the eye and the distances taken into it: in the world it is
  // smaller by misc.z, and looks the same from the ground.
  float world_scale = max(misc.z, 1e-3);
  // The texel this one marches: itself, or with the checkerboard (bolt.w's 2, native_x_renderer_cloud_checkerboard)
  // the pass runs over half the width and each fragment marches the texel of this frame's parity in its pair (every
  // thread of a group at work: a whole size checkerboard left half of each group idle and saved almost nothing).
  ivec2 texel = ivec2(gl_FragCoord.xy);
  vec2 uv = v_uv;
  if ((int(bolt.w + 0.5) & 2) != 0) {
    ivec2 size = max(ivec2(view.xy) / 2, ivec2(1));
    texel.x = texel.x * 2 + ((texel.y + int(misc.x)) & 1);
    if (texel.x >= size.x) {
      out_color = vec4(0.0, 0.0, 0.0, 1.0);
      out_where = vec4(0.0);
      return;
    }
    uv = (vec2(texel) + 0.5) / vec2(size);
  }
  vec3 rd = Ray(uv);
  vec3 cam = eye.xyz / world_scale;
  out_color = vec4(0.0, 0.0, 0.0, 1.0);
  out_where = vec4(0.0);
  float t0, t1;
  bool under = cam.y < cloud.z;
  if ((under && rd.y < -0.02) || !cloud_shell(cam, rd, t0, t1)) return;
  t1 = min(t1, 60000.0);
  float thickness = cloud.w, base_altitude = cloud.z;
  float len_low = t1 - t0;
  if (len_low < 1.0) return;
  int cloud_flags = int(bolt.w + 0.5);
  // A hidden ray is not marched (the Night Ops performance pass, 20 Nov 2026: the march was most of the sky's 3 ms a
  // frame in a storm, and its long low rays, up to 144 steps, are the ones the island, the ship and the buildings
  // hide). Hidden: every full size pixel this one covers, and one more round them (the reach of the passes' bilinear
  // reads of this texture), shows the scene nearer than where the ray enters the layer. Those pixels show no sky and
  // none of this ray's cloud (the over pass takes only cloud that lies before the scene), so what is written here is
  // never seen.
  if ((cloud_flags & 1) != 0) {
    ivec2 full = ivec2(view.xy);
    ivec2 b = texel * 2 - 1;
    float far_depth = 1e9;  // the smallest stored depth among them: the farthest (0: the sky)
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x)
        far_depth = min(far_depth, texelFetch(cloudDepthTex, clamp(b + ivec2(x, y), ivec2(0), full - 1), 0).r);
    }
    if (far_depth > 1e-6) {
      vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
      vec3 c = vec3(ndc, 1.0);
      vec3 r = vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
      if (fog_b.x / far_depth * length(r) < t0 * world_scale * 0.9) return;
    }
  }
  // Long grazing paths get more steps.
  int n = clamp(int(len_low / 150.0), steps, steps * 3);
  float dt = len_low / float(n);
  float near_d = max(cloud_density(cam, cam, true), cloud_density(cam + rd * 40.0, cam, true));
  float inside = smoothstep(0.0, 0.08, near_d);
  float extinction = mix(outside_extinction, interior_extinction, inside);
  uint wakes = wake_n.x > 0.5 ? wake_mask(cam, rd, world_scale) : 0u;  // D234
  // Each pixel's march starts elsewhere within a step, another place each frame (the golden ratio spreads a pixel's
  // starts evenly over the step): the frames blended (the resolve) smooth the grain away.
  float t = t0 + (inside > 0.01 ? min(dt, 12.0) * 0.5 : dt * fract(ign(vec2(texel) + 0.5) + 0.618034 * misc.x));
  float night_amount = sun_color.w;
  bool moon_key = night_amount > 0.5;
  vec3 ls = normalize(moon_key ? moon_dir.xyz : sun_dir.xyz);
  vec3 key_col = moon_key ? moon_light.rgb * 4.5 : sun_color.rgb * sun_dir.w;
  float cos_t = dot(rd, ls);
  vec3 ambient_top = mix(fog_color.rgb, mid_color.rgb, 0.6);
  vec3 scatter = vec3(0.0);
  float trans = 1.0, w_all = 0.0, w_t = 0.0, w_tt = 0.0, t_first = -1.0;
  for (int i = 0; i < n * 4 + 16; i++) {
    if (t > t1) break;
    vec3 p = cam + rd * t;
    float ray_step = inside > 0.01 && t < 192.0 ? min(dt, 12.0) : dt;
    // (D234: no finer steps near a wake. Steps of 12 m there, all or nothing, drew the reach's edge as a seam, and even
    // eased in by how near the ray passes, clouds marched that finely stood in ribs like contour lines among the soft
    // ones round them (runs wk2 to wk6). The hole is wider now than the march's steps and their start is dithered
    // each frame, so the frames blended find it.)
    float d = wakes != 0u ? wake_density(p, cam, wakes, world_scale) : cloud_density(p, cam, false);  // (D234)
    if (d > 0.002) {
      float rel = altitude(p, cam) - base_altitude;
      // The light's way toward the sun or the moon: five steps of 80 m through the uneroded density.
      float od = 0.0, prev = 0.0;
      for (int j = 1; j <= light_steps; j++) {
        float dj = 80.0 * float(j);
        od += cloud_density(p + ls * dj, cam, true) * (dj - prev);
        prev = dj;
      }
      // The eroded density a short way toward the light: where it drops, this billow faces the light.
      float d_sun = cloud_density(p + ls * 50.0, cam, false);
      float facing = clamp(0.5 + (d - d_sun) / max(d, 0.12) * 0.5, 0.0, 1.0);
      float od_l = od * 0.09 * 0.5;
      float powder = 1.0 - exp(-od_l * 2.0);
      float h = clamp(rel / thickness, 0.0, 1.0);
      vec3 amb = mix(fog_color.rgb * 0.45, ambient_top, h * h) * 1.1;  // (Beachhead: 0.16 and 0.75; seen from the ground the bases were heavy)
      // Multiple scattering in three octaves: each sees less extinction and a flatter phase.
      float ms = 0.0, oa = 1.0, ob = 1.0, oc = 1.0;
      for (int o = 0; o < 3; o++) {
        ms += ob * exp(-od_l * oa) * (mix(hg(cos_t, 0.6 * oc), hg(cos_t, -0.25 * oc), 0.3) * 10.0 + 0.5);
        oa *= 0.4;
        ob *= 0.5;
        oc *= 0.5;
      }
      float surface = mix(0.5, 1.35, facing);
      vec3 light = key_col * ms * mix(1.0, powder, 0.45) * 0.8 * surface + amb + moon_light.rgb * (0.4 + 0.6 * h);
      // Thin wisps warm white, dense cores blue-grey.
      float dn = smoothstep(0.15, 1.0, d / max(drift.w, 1e-3));
      light *= mix(vec3(1.0), mix(vec3(1.0, 0.97, 0.91), vec3(0.6, 0.66, 0.76), dn), 0.8 * (1.0 - disco.w));
      // D223: the storm's clouds dark, nearly black, blue-grey (the user, 19 Nov 2026: "Storm clouds should look dark,
      // almost black/blue/grey"): where the storm is strong (its strength there, 0.35 to 0.85), the denser the darker,
      // down to about a third of the light, the bases the darkest.
      float st = storm_look(p.xz * world_scale, storm_a, storm_b);  // (D226: the bands' look)
      float dark = smoothstep(0.35, 0.85, st) * (0.45 + 0.55 * dn) * (1.0 - 0.35 * h);
      // (D234: dark under and inside, where the deck hides the sun; its sunlit top white, as a hurricane is from above:
      // darkened through its whole depth it was a grey disc sunk in the white cloud round it, run st_form1.)
      dark *= smoothstep(15.0, 150.0, od);
      // (Community Night 1: the storm's dark in the disco's colour, not its blue-grey: run cn1_t9's muddy skies.)
      vec3 dark_col = mix(vec3(0.2, 0.235, 0.3), 0.3 + 0.25 * disco.rgb, disco.w);
      light *= mix(vec3(1.0), dark_col, dark * 0.85);
      // The lightning: a light inside the layer, in the bolt's colour (D223: "Lightning should light up clouds with its
      // color, and illuminate them from inside"): a wide glow and a bright core round where it flashes, stronger in the
      // denser cloud, which it fills. After the storm's darkening, so the dark clouds light up.
      if (flash.w > 0.0) {
        vec3 dp = p - flash.xyz / world_scale;
        float r2 = dot(dp, dp);
        // (Softer and wider than first tried: a bright core 240 across lit a ball the flat base and top of an even deck
        // cut into a rounded box, run stypeb1. The cloud's own density now shapes it: its billows lit, its thin parts
        // less.)
        float glow = 14.0 / (1.0 + r2 / (900.0 * 900.0)) + 20.0 * exp(-r2 / (520.0 * 520.0));
        light += mix(vec3(0.64, 0.7, 1.0), disco.rgb, disco.w) * flash.w * glow * (0.25 + 1.1 * dn);
      }
      float a = exp(-d * extinction * ray_step);
      float w = trans * (1.0 - a);
      scatter += light * w;
      w_all += w;
      w_t += w * t;
      w_tt += w * t * t * 1e-6;
      if (t_first < 0.0) t_first = max(t - ray_step, t0);
      trans *= a;
      if (trans < 0.01) break;
    }
    t += ray_step;
  }
  // Far clouds fade into the haze.
  float t_eff = w_t / max(w_all, 1e-4);
  float haze = 1.0 - exp(-t_eff / (max_distance * 0.45));
  scatter = mix(scatter, fog_color.rgb * (1.0 - trans), haze);
  // Toward the horizon the far clouds thin out into the haze (they stood on it as a dark band: run sky10).
  // (Only from under the layer: in it and over it the clouds are all around and below.)
  float low = mix(smoothstep(0.0, 0.07, rd.y), 1.0, smoothstep(cloud.z - 150.0, cloud.z, cam.y));
  out_color = vec4(scatter * low, mix(1.0, trans, low));
  if (wake_n.y > 0.5 && wakes != 0u) out_color.r += 0.4;  // (D234, NXR_WAKE_DEBUG=1: the rays that pass near a wake)
  // Where the cloud lies along the ray, in the world's kilometres: its mean distance, half its extent (a slab's, from
  // its spread) and its beginning; each times how much cloud there is, so that blending them stays right.
  float mean_km = t_eff * 1e-3;
  float half_km = sqrt(max(w_tt / max(w_all, 1e-4) - mean_km * mean_km, 0.0)) * 1.73 + dt * 0.5e-3;
  out_where = vec4(mean_km * world_scale, half_km * world_scale, 1.0, max(t_first, 0.0) * 1e-3 * world_scale) * w_all;
}
)";

// This frame's clouds blended with the last frames', taken where they are seen now.
constexpr const char* kResolvePS = R"(
layout(set = 0, binding = 2) uniform sampler2D cloudTex;
layout(set = 0, binding = 3) uniform sampler2D historyTex;
layout(set = 0, binding = 4) uniform sampler2D whereTex;
layout(set = 0, binding = 5) uniform sampler2D whereHistoryTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_where;
void main() {
  vec4 now = textureLod(cloudTex, v_uv, 0.0);
  vec4 now_w = textureLod(whereTex, v_uv, 0.0);
  vec2 px = 1.0 / vec2(textureSize(cloudTex, 0));
  // The checkerboard (native_x_renderer_cloud_checkerboard): this frame's marched texels are those of one parity; a
  // texel of the other takes the mean of its four marched neighbours as its "now", and the box its history is kept
  // in comes from marched texels only (its four neighbours; a marched texel's: its four diagonals).
  bool checker = (int(bolt.w + 0.5) & 2) != 0;
  ivec2 me = ivec2(gl_FragCoord.xy);
  ivec2 size = textureSize(cloudTex, 0);
  bool marched = !checker || ((me.x + me.y + int(misc.x)) & 1) == 0;
  if (checker) {
    // This frame's marched texels are packed into the texture's left half (x / 2 of each row).
    if (marched) {
      now = texelFetch(cloudTex, ivec2(me.x >> 1, me.y), 0), now_w = texelFetch(whereTex, ivec2(me.x >> 1, me.y), 0);
    } else {
      now = vec4(0.0), now_w = vec4(0.0);
      float n = 0.0;
      for (int k = 0; k < 4; ++k) {
        ivec2 q = me + ivec2(k == 0 ? 1 : k == 1 ? -1 : 0, k == 2 ? 1 : k == 3 ? -1 : 0);
        if (any(lessThan(q, ivec2(0))) || q.x >= size.x || q.y >= size.y) continue;
        now += texelFetch(cloudTex, ivec2(q.x >> 1, q.y), 0), now_w += texelFetch(whereTex, ivec2(q.x >> 1, q.y), 0);
        n += 1.0;
      }
      now /= max(n, 1.0), now_w /= max(n, 1.0);
    }
  }
  out_color = now;
  out_where = now_w;
  if (misc.y < 0.5) return;
  vec3 rd = Ray(v_uv);
  vec3 c = vec3(dot(last0.xyz, rd), dot(last1.xyz, rd), dot(last2.xyz, rd));
  if (c.z <= 1e-4) return;
  vec2 uv = (c.xy / c.z - last_to_ndc.zw) / last_to_ndc.xy;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
  vec4 then = textureLod(historyTex, uv, 0.0);
  vec4 then_w = textureLod(whereHistoryTex, uv, 0.0);
  // Kept within what this frame shows around the pixel: clouds that moved or changed do not leave a trail.
  vec4 lo = now, hi = now, lo_w = now_w, hi_w = now_w;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
      vec4 s, sw;
      if (checker) {
        if ((((x + y) & 1) != 0) == marched) continue;  // only this frame's marched texels
        ivec2 q = me + ivec2(x, y);
        if (any(lessThan(q, ivec2(0))) || q.x >= size.x || q.y >= size.y) continue;
        s = texelFetch(cloudTex, ivec2(q.x >> 1, q.y), 0), sw = texelFetch(whereTex, ivec2(q.x >> 1, q.y), 0);
      } else {
        vec2 at = v_uv + vec2(float(x), float(y)) * px;
        s = textureLod(cloudTex, at, 0.0), sw = textureLod(whereTex, at, 0.0);
      }
      lo = min(lo, s), hi = max(hi, s);
      lo_w = min(lo_w, sw), hi_w = max(hi_w, sw);
    }
  then = clamp(then, lo, hi);
  then_w = clamp(then_w, lo_w, hi_w);
  // (The faster the eye moves through the layer, the more of this frame: the frames before were seen from elsewhere.)
  float take = misc.w > 0.0 ? misc.w : 0.1;
  out_color = mix(then, now, take);
  out_where = mix(then_w, now_w, take);
}
)";

// The sky drawn where the view's depth holds nothing, the clouds over it.
constexpr const char* kSkyPS = R"(
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D cloudTex;
layout(set = 0, binding = 4) uniform sampler3D shapeDebugTex;
layout(set = 0, binding = 5) uniform sampler3D detailDebugTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
void main() {
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  int debug = int(view.w + 0.5);
  if (debug == 2) {  // everything painted: green where the depth holds nothing, red elsewhere
    out_color = vec4((depth > 1e-6 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)) * view.z, 1.0);
    return;
  }
  if (depth > 1e-6) discard;
  if (debug == 1) {  // the sky's pixels in one flat colour
    out_color = vec4(vec3(1.0, 0.0, 1.0) * view.z, 1.0);
    return;
  }
  vec2 uv = gl_FragCoord.xy / view.xy;
  if (debug == 3) {  // the noise volumes' slices: the shape's four channels, then the detail's
    vec3 q = vec3(uv.x * 5.0, uv.y * 2.0, 0.37);
    int band = int(uv.x * 5.0);
    vec4 s = textureLod(shapeDebugTex, q, 0.0);
    float v = band == 0 ? s.r : band == 1 ? s.g : band == 2 ? s.b : band == 3 ? s.a : textureLod(detailDebugTex, q, 0.0).r;
    out_color = vec4(vec3(v) * view.z, 1.0);
    return;
  }
  vec3 rd = Ray(uv);
  vec3 sky = sky_color(rd);
  vec4 clouds = textureLod(cloudTex, uv, 0.0);
  vec3 seen = sky * clouds.a + clouds.rgb;
  // D238: the far clouds in the haze (the user, 24 Nov 2026: "get rid of the grey wall at the horizon"): the cloud
  // deck tens of kilometres off, low over the horizon, stood there as a flat grey sheet over the sea. Taken as at
  // 1.5 km up, a cloud fades into the sky behind it by its distance (a tenth gone at 3 km up the sky, half at 20 km,
  // all of it at the horizon).
  if (rd.y > 0.0) seen = mix(sky, seen, exp(-1500.0 / max(rd.y, 1e-3) / 30000.0));
  // Under the weather's whole cover the deck is one flat grey seen from below ("Sky box does this when the camera
  // looks up to the sky", 14 Nov 2026: nothing but a grey field): lighter and darker patches are laid over it, as an
  // overcast's base has, drifting with the clouds.
  float heavy = clamp((drift.w - 1.0) / 0.8, 0.0, 1.0);
  if (heavy > 0.0 && rd.y > 0.02) {
    vec2 hit = rd.xz / rd.y * 1500.0 + drift.xy;
    float patches = texture(weatherTex, hit / 14000.0).r * 0.6 + texture(weatherTex, hit / 3700.0 + 0.37).g * 0.4;
    seen *= mix(1.0, 0.66 + 0.68 * patches, heavy * smoothstep(0.02, 0.3, rd.y));
  }
  out_color = vec4(seen * view.z, 1.0);
}
)";

// The clouds over what the view's depth holds: as much of each ray's cloud as lies before it. Premultiplied, as the
// fog.
constexpr const char* kOverPS = R"(
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D cloudTex;
layout(set = 0, binding = 4) uniform sampler2D whereTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
void main() {
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  if (depth <= 1e-6) discard;  // the sky: the clouds are in it already
  vec2 uv = gl_FragCoord.xy / view.xy;
  vec4 clouds = textureLod(cloudTex, uv, 0.0);
  vec4 where = textureLod(whereTex, uv, 0.0);
  float opacity = 1.0 - clouds.a;
  if (opacity < 0.004 || where.z < 1e-3) discard;
  vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  vec3 r = vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
  float km = fog_b.x / depth * length(r) * 1e-3;
  float mean = where.x / where.z, half_km = where.y / where.z, first = where.w / where.z;
  float before = km <= first ? 0.0 : smoothstep(max(mean - half_km, first), mean + half_km, km);
  if (before <= 0.0) discard;
  out_color = vec4(clouds.rgb * before * view.z, 1.0 - opacity * before);
}
)";

// The fog over the view: what the haze, the low layer and the far rain put between the eye and what the depth holds.
// Premultiplied: rgb the fog's own light, a what still shows through.
constexpr const char* kFogShared = R"(
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2DArray coverTex;
layout(set = 0, binding = 4) uniform sampler2D sceneTex;  // D190: the scene as drawn before the fog (the sea's reflection)
layout(set = 0, binding = 5) uniform sampler2D seaMaskTex;  // D190: where the sea is drawn (its depth; 0 elsewhere)
layout(set = 0, binding = 6) uniform sampler2D seaAfterTex;  // D190: the picture just after the sea was drawn
layout(set = 0, binding = 7) uniform sampler2D seaFloorTex;  // D190: the world's depth without the sea (0: not known)
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
// 1 where the world's point p is under cover: in the first cascade of the game's shadow map that holds it, something
// stands between it and the light (40 cm nearer at the least).
float Covered(vec3 p) {
  if (rain.y < 0.5) return 0.0;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = cover_m[i * 3], ry = cover_m[i * 3 + 1], rz = cover_m[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(coverTex, vec3(at + 0.5, float(i)), 0.0).r;
      return dot(rz.xyz, p) + rz.w > stored + 0.4 * length(rz.xyz) ? 1.0 : 0.0;
    }
  }
  return 0.0;
}
// The unnormalised ray of a pixel: the world's point at the view distance w along it is the eye + w * ray.
vec3 ViewRay(vec2 px) {
  vec2 ndc = px / view.xy * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  return vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
}
)";
// D214: the clouds' textures in the fog's pass (the clouds' shadows on the ground).
constexpr const char* kFogClouds = R"(
layout(set = 0, binding = 8) uniform sampler3D shapeTex;
layout(set = 0, binding = 9) uniform sampler3D detailTex;
// D221: the clouds as laid over the view this frame (CloudsOver, before the fog): their shadows are kept off them.
layout(set = 0, binding = 10) uniform sampler2D overCloudTex;
layout(set = 0, binding = 11) uniform sampler2D overWhereTex;
layout(set = 0, binding = 12) uniform sampler2D stormCloudTex;  // D229: the storm's flow map from the fluid
layout(set = 0, binding = 13) uniform sampler2D stormConvTex;   // D229: its convection
layout(set = 0, binding = 14) uniform sampler2D groundTex;      // D231: the ground fog pushed about (b: how much is there)
layout(set = 0, binding = 15) uniform sampler2DArray heightTex; // D231: the terrain's heightmap (grass.cpp reads it so)
layout(set = 0, binding = 16) uniform sampler2D cloudMassTex;   // D232: the clouds' mass as particles (cloud_mass.h)
layout(set = 0, binding = 17) uniform sampler2D planarTex;      // D252: the world mirrored in the sea (DrawPlanar)
layout(set = 0, binding = 18) uniform sampler2D planarDepthTex; // D252: its depth (0: nothing there)
// How much of the clouds' mass is over a place of the world (a half at rest; outside its grid, at rest).
float MassAt(vec2 xz) {
  vec2 muv = (xz - mass_w.xy) * mass_w.z;
  vec2 medge = min(muv, 1.0 - muv);
  return mix(0.5, clamp(textureLod(cloudMassTex, muv, 0.0).r, 0.0, 1.0), smoothstep(0.0, 0.06, min(medge.x, medge.y)));
}
float TerrainTexel(ivec2 p) {
  float n = terr.x;
  vec2 uv = (vec2(clamp(p, ivec2(0), ivec2(int(n) - 1))) + 0.5) / n;
  float h = textureLod(heightTex, vec3(uv, 0.0), 0.0).r;
  if (terr.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (terr.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float TerrainHeight(vec2 xz) {
  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;
  vec2 t = (g * terr_uv.xy + terr_uv.zw) * terr.x - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(TerrainTexel(i), TerrainTexel(i + ivec2(1, 0)), f.x);
  float b = mix(TerrainTexel(i + ivec2(0, 1)), TerrainTexel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * terr_scale.y + terr_offset.y;
}
)";
// Community Night 1, Wake Island's show (TekRantGaming, 4 Dec 2026; Disco::show): searchlights and laser fans from a
// ring round the level, a mirror ball turning over its middle, and the ball's spots on the sky and on the world; the
// first song white and yellow, the second and the storm's in every colour to the beat. Drawn by the fog pass over all
// else (kFogPS's end): the beams as light in the air (each the glow round its line, nearest the ray, hidden by what is
// nearer), the ball as a solid. Its values: show_a to show_d (Sky::Fill).
constexpr const char* kShowGlsl = R"(
float ShowHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
vec3 ShowHue(float h) { return clamp(abs(fract(h + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0); }
// A beam's light seen along the ray from E (rd, to L): from O along D (a unit), `len` long, r0 metres round its core at
// O and wider by `cone` a metre along it; px the angle a pixel takes. Narrower than a pixel and a half: dimmer, not
// wider. Seen along its length, brighter (more of it in the way).
float ShowBeam(vec3 E, vec3 rd, float L, vec3 O, vec3 D, float len, float r0, float cone, float px) {
  vec3 w0 = E - O;
  float b = dot(rd, D), d = dot(rd, w0), e = dot(D, w0);
  float den = max(1.0 - b * b, 1e-4);
  float t = clamp((b * e - d) / den, 0.0, L);
  float s = clamp(dot(E + rd * t - O, D), 0.0, len);
  t = clamp(dot(O + D * s - E, rd), 0.0, L);
  s = clamp(dot(E + rd * t - O, D), 0.0, len);
  float dist = length(E + rd * t - O - D * s);
  float r = r0 + cone * s;
  float rp = max(r, max(t, 1.0) * px * 1.5);
  float glow = exp(-dist * dist / (rp * rp)) + 0.12 * exp(-dist / (rp * 5.0));
  float tip = 1.0 - smoothstep(len * 0.4, len, s);
  return glow * (r / rp) * tip * min(inversesqrt(den), 3.0) * exp(-t / 7000.0);
}
// The show's light along the ray (rgb, added) and how much of what is behind the ball hides (a).
vec4 ShowLights(vec3 E, vec3 rd, float L, bool nothing, vec3 P, vec3 facing, float px) {
  float look = show_a.x, T = show_a.z, pulse = show_a.w;
  vec3 C = show_b.xyz;
  float reach = clamp(show_b.w, 300.0, 3000.0);
  float beatn = show_d.w;
  bool rgb = look > 1.5;
  float storm = look > 2.5 ? 1.25 : 1.0;
  const vec3 warm = vec3(1.0, 0.74, 0.3), white = vec3(1.0, 0.95, 0.86), gold = vec3(1.0, 0.86, 0.45);
  vec3 add = vec3(0.0);
  float hide = 0.0;
  // The mirror ball, 340 m over the level's middle, turning (run show2: 34 m across a third of the level read as a dot).
  const float R = 60.0;
  vec3 B = C + vec3(0.0, 340.0, 0.0);
  float spin = T * 0.45, cs = cos(spin), sn = sin(spin);
  {
    vec3 oc = E - B;
    float tc = -dot(oc, rd);
    float dc = sqrt(max(dot(oc, oc) - tc * tc, 0.0));
    if (tc > 0.0 && tc - R < L) {
      float cov = clamp((R - dc) / (max(tc, 1.0) * px) + 0.5, 0.0, 1.0);
      float th = tc - sqrt(max(R * R - dc * dc, 0.0));
      if (cov > 0.0 && th < L) {
        vec3 n = normalize(E + rd * th - B);
        vec3 nl = vec3(n.x * cs - n.z * sn, n.y, n.x * sn + n.z * cs);
        const float rows = 22.0;
        float fr = (asin(clamp(nl.y, -1.0, 1.0)) / 3.14159265 + 0.5) * rows;
        float ri = min(floor(fr), rows - 1.0);
        float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
        float cols = max(4.0, floor(44.0 * cos(latc)));
        float fc = (atan(nl.z, nl.x) / 6.2831853 + 0.5) * cols;
        float ci = floor(fc);
        float lonc = (ci + 0.5) / cols * 6.2831853 - 3.14159265;
        vec3 fl = vec3(cos(latc) * cos(lonc), sin(latc), cos(latc) * sin(lonc));
        vec3 fw = vec3(fl.x * cs + fl.z * sn, fl.y, -fl.x * sn + fl.z * cs);
        vec3 refl = reflect(rd, fw);
        float id = ShowHash(vec2(ri, ci));
        vec2 gq = abs(fract(vec2(fr, fc)) - 0.5);
        float grout = mix(0.12, 1.0, smoothstep(0.5, 0.36, max(gq.x, gq.y)));
        vec3 tint = rgb ? ShowHue(id + beatn * 0.0625) : mix(white, gold, step(0.5, id));
        // Its mirrors: the night in them (a little of the show's light), and the searchlights below flashing in each
        // as it turns to them, and some twinkling to the beat.
        vec3 col = mix(vec3(0.10, 0.11, 0.13), tint * 0.35, 0.4 + 0.6 * id) * (0.55 + 0.45 * max(refl.y, 0.0));
        float spark = 0.0;
        for (int i = 0; i < 6; ++i) {
          float a = float(i) * 1.0471976 + 0.2;
          vec3 Ld = normalize(C + vec3(cos(a) * reach * 1.25, 0.0, sin(a) * reach * 1.25) - B);
          spark += pow(max(dot(refl, Ld), 0.0), 600.0);
        }
        spark += step(0.86 - 0.1 * pulse, ShowHash(vec2(id * 91.0, floor(T * 9.0))));
        col += tint * spark * 5.0;
        col *= grout * (1.0 + 0.8 * pulse);
        add += col * cov;
        hide = cov;
        if (cov > 0.5) L = th;
      }
    }
    // a glow round it
    add += (rgb ? show_c.rgb : gold) * (0.10 + 0.12 * pulse) * exp(-max(dc - R, 0.0) / (R * 0.8)) * step(0.0, tc) * (1.0 - hide);
  }
  // Its rays: twelve, from the ball out and down through the air to its spots, turning with it.
  for (int i = 0; i < 12; ++i) {
    float fi = float(i);
    float yaw = fi * 0.5235988 + spin + 0.3 * sin(fi * 1.7);
    float el = -0.25 - 0.45 * ShowHash(vec2(fi, 4.0));
    vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
    float g = ShowBeam(E, rd, L, B + D * R, D, 1400.0, 0.6, 0.004, px);
    vec3 col = rgb ? ShowHue(fi / 12.0 + beatn * 0.125) : (mod(fi, 3.0) < 1.0 ? gold : white);
    add += col * g * (0.35 + 0.5 * pulse);
  }
  // Searchlights: eight, at the sea round the level, sweeping slowly.
  float Rs = reach * 1.25 + 250.0;
  for (int i = 0; i < 8; ++i) {
    float fi = float(i);
    float a = fi * 0.7853982 + 0.2;
    vec3 O = C + vec3(cos(a) * Rs, 2.0, sin(a) * Rs);
    float tilt = 0.30 + 0.24 * sin(T * 0.37 + fi * 1.7);
    float yaw = a + 3.14159265 + 1.2 * sin(T * 0.29 + fi * 2.3);
    vec3 D = vec3(cos(yaw) * sin(tilt), cos(tilt), sin(yaw) * sin(tilt));
    float g = ShowBeam(E, rd, L, O, D, 3200.0, 2.5, 0.028, px);
    bool even = mod(fi, 2.0) < 0.5;
    vec3 col = rgb ? (even ? show_c.rgb : show_d.rgb) : (even ? white : warm);
    add += col * g * (rgb ? 0.45 + 0.9 * pulse : 0.42 + 0.3 * pulse) * storm;
  }
  // Laser fans: four, nearer in, six beams each, their figure (spread, sweep and rise) changing all the time. (A new
  // figure each bar jumped every beam to it: TekRantGaming, 4 Dec 2026, "a continuous loop ... we don't get that
  // snapping". Each fan's sweep, rise and spread now move at their own steady pace, so a figure flows into the next.)
  float Rl = reach * 0.9 + 150.0;
  for (int j = 0; j < 4; ++j) {
    float fj = float(j);
    float a = fj * 1.5707963 + 0.785;
    vec3 O = C + vec3(cos(a) * Rl, 4.0, sin(a) * Rl);
    float fig = 0.5 + 0.5 * sin(T * (0.21 + 0.05 * fj) + fj * 2.4);
    float spread = 0.12 + 0.5 * fig;
    float yaw0 = a + 3.14159265 + 0.9 * sin(T * (0.62 + 0.11 * fj) + fj * 1.3);
    float el = 0.3 + 0.55 * (0.5 + 0.5 * sin(T * (0.97 + 0.13 * fj) + fj * 2.1));
    // (the white show: the fans by turns on the beat; the club's all of them, harder on the beat)
    float on = rgb ? 0.7 + 0.6 * pulse : (mod(beatn + fj, 2.0) < 1.0 ? 1.0 : 0.3);
    for (int k = 0; k < 6; ++k) {
      float fk = float(k) - 2.5;
      float yaw = yaw0 + fk / 2.5 * spread;
      vec3 D = vec3(cos(yaw) * cos(el), sin(el), sin(yaw) * cos(el));
      float g = ShowBeam(E, rd, L, O, D, 4500.0, 0.3, 0.0006, px);
      vec3 col = rgb ? ShowHue(fj * 0.25 + float(k) * 0.07 + beatn * 0.125) : (mod(fj + float(k), 2.0) < 1.0 ? gold : white);
      add += col * g * on * 1.3 * storm;
    }
  }
  // The ball's spots, turning with it: on the sky round it and on the world (lit where it faces the ball).
  {
    vec3 X = nothing ? E + rd * 2500.0 : P;
    vec3 u = X - B;
    float du = max(length(u), 1.0);
    u /= du;
    vec3 ul = vec3(u.x * cs - u.z * sn, u.y, u.x * sn + u.z * cs);
    const float rows = 16.0;
    float lat = asin(clamp(ul.y, -1.0, 1.0));
    float fr = (lat / 3.14159265 + 0.5) * rows;
    float ri = floor(fr);
    float latc = (ri + 0.5) / rows * 3.14159265 - 1.5707963;
    float cols = max(3.0, floor(32.0 * cos(latc)));
    float fc = (atan(ul.z, ul.x) / 6.2831853 + 0.5) * cols;
    float ci = floor(fc);
    float h = ShowHash(vec2(ri + 17.0, ci + 3.0));
    vec2 jit = vec2(ShowHash(vec2(ci, ri + 5.0)), ShowHash(vec2(ri, ci + 9.0))) * 0.5 + 0.25;
    vec2 q = (fract(vec2(fr, fc)) - jit) * vec2(3.14159265 / rows, 6.2831853 / cols * cos(lat));
    float spot = smoothstep(0.02, 0.014, length(q)) * step(0.4, h);
    vec3 col = rgb ? ShowHue(h * 3.0 + beatn * 0.125) : mix(white, gold, step(0.7, h));
    float beat_k = 0.6 + 0.6 * pulse;
    if (nothing) add += col * spot * 0.4 * beat_k * smoothstep(-0.05, 0.1, rd.y);
    else add += col * spot * max(dot(facing, -u), 0.0) * 0.45 * beat_k / (1.0 + du * du / 4.0e5);
  }
  return vec4(add * show_a.y, hide * show_a.y);
}
)";

constexpr const char* kFogPS = R"(
float ign(vec2 px) { return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))); }
// The haze's optical depth: a density a at the sea thinning by exp(-h / H), from the height h0 along dy for L metres.
float haze_depth(float a, float H, float h0, float dy, float L) {
  float x = dy / H * L;
  float f = abs(x) < 1e-3 ? 1.0 : (1.0 - exp(-x)) / x;
  return a * exp(-max(h0, 0.0) / H) * L * f;
}
// The drop that lands in the 32 cm square of the ground around xz now: xy where (metres), z how far through its
// second or so it is (0 to 1), w whether there is one (the more rain, the more squares have one).
// D222: the buildings' rooms at night (TekRantGaming, 23 Nov 2026: "the insides of buildings are far too dark"): what
// is inside a room is drawn brighter, the scene's own colour times the room's lift (its share of the fog pass's alpha,
// which keeps the scene by what shows through the fog). Inside: within the box of the inside faces of its walls, floor
// and ceiling (a pitched roof's underside falls from the ridge toward the walls), less a margin, fading in from there.
// Returns the lift (1: none); `seen` how much of a room this is, `left` how much the fade toward the walls takes off.
const float kRoomInset = 0.15;  // metres the light stops short of a room's walls and ceiling
const float kRoomFade = 0.6;    // metres over which it comes in from there
// D222: the distance along the view (ViewRay's units) for the rooms: 0.1 / depth (fog_b.x) in the game's nearer depth
// partitions; in its farthest, whose depth reaches 0 at its far plane, from that partition's own curve. (TekRantGaming,
// 25 Nov 2026, from a plane: "I can see the light boxes for all the buildings": 0.1 / depth put a roof 200 m away 6 m
// too deep, inside its room.)
float RoomDistance(float depth) {
  if (room_depth.z > 0.0 && depth <= room_depth.z) return room_depth.x / max(depth - room_depth.y, 1e-9);
  return fog_b.x / max(depth, 1e-7);
}
float RoomLift(vec3 P, vec3 facing, out float seen, out float left) {
  float room = 1.0;
  seen = 0.0, left = 0.0;
  int rn = int(room_info.x + 0.5);
  vec2 uv = gl_FragCoord.xy / view.xy;
  for (int i = 0; i < rn; ++i) {
    vec4 rect = rooms[i * 6 + 4];
    if (uv.x < rect.x || uv.y < rect.y || uv.x > rect.z || uv.y > rect.w) continue;
    vec4 r0 = rooms[i * 6], r1 = rooms[i * 6 + 1], r2 = rooms[i * 6 + 2], hl = rooms[i * 6 + 3];
    vec2 roof = rooms[i * 6 + 5].xy;
    vec3 q = vec3(dot(r0.xyz, P) + r0.w, dot(r1.xyz, P) + r1.w, dot(r2.xyz, P) + r2.w);
    vec3 out_by = abs(q) - hl.xyz;  // over 0: beyond the inside face on that axis
    if (q.y > 0.0) out_by.y = q.y - (hl.y - roof.x * abs(q.x) - roof.y * abs(q.z));
    // (24 Nov 2026, TekRantGaming: "the box needs to be reduced on all buildings a little as the light can bleed into
    // the texture or bleed into the outside of the building", and it flickered as the eye moved.) The light stops
    // kRoomInset short of the walls and the ceiling and fades in over kRoomFade, so no wall, outside face or roof is
    // ever lifted, whatever way it faces: no facing test (the facing from the depth's neighbours shimmered at edges).
    // The floor keeps its 15 cm under the box (it is the box's bottom face, and the walls' fade bounds it).
    float edge = max(max(out_by.x, out_by.z), q.y > 0.0 ? out_by.y : -1e3) + kRoomInset;
    if (edge >= 0.0 || (q.y < 0.0 && out_by.y > 0.15)) continue;
    float k = smoothstep(0.0, kRoomFade, -edge);
    left = max(left, 1.0 - k);
    if (k * (hl.w - 1.0) > (room - 1.0)) room = 1.0 + k * (hl.w - 1.0);
    seen = max(seen, k);
  }
  return room;
}
vec4 Drop(vec2 xz, float amount, float tsec) {
  vec2 id = floor(xz / 0.32);
  float h = h21(id), hh = h21(id + 19.7);
  float clock = tsec * (1.1 + 0.8 * hh) + h * 7.0;
  float turn = floor(clock);
  vec2 centre = id + 0.3 + 0.4 * vec2(h21(id + turn), h21(id - turn));
  return vec4(centre * 0.32, fract(clock), step(1.0 - amount * 0.6, h21(id + turn * 3.1)));
}
// 0.4.8.6 (rain2): the streaks of one field of rain round the eye (main's rain here): cylinders round `axis`, the way
// the rain falls from (e1 level across the wind, the same whatever the lean, so a change of the lean turns the whole
// field as one), in each column a drop every 0.8 to 1.6 m falling at 8 to 11 m/s. How they were made before (0.4.8.6
// test2 and earlier, still in main for NXR_RAIN_OLD) put the drops a column holds at (their place along it plus the
// clock times their speed) over a spacing that shrank with the rain here (a downpour's more drops) and columns that
// narrowed with it: with the clock at thousands of seconds, a change of the rain here by a few thousandths a second (as
// the storm's cells go over, or the eye goes through them) slid every drop along its column by tens to hundreds of
// metres a second, up as the rain eased and down as it grew, and the columns sideways (TekRantGaming, 1 Dec 2026, on
// 0.4.8.6-test2: "the rain, again, moving in the wrong direction during certain points"; and over a lit room, where
// rain shows best at night, "it looked to have froze ... in place": streaks stepping their own spacing a frame). Now
// the spacing and the columns are a downpour's at all weathers, a lighter rain having fewer of its drops (the same
// number a cubic metre as before), so nothing but the clock moves a drop. The clock: `clock64`, the rain's seconds over
// 64, wrapped at 64 (Sky::Fog); each column's drops pass a place a whole number of times in 64 seconds, so the wrap
// moves none of them (it jumped every drop once an hour before). The drops a slot holds by its number in 64.
// `turn`: how fast the field turns now (the lean easing to the weather's, radians a second, its share along a drop's
// way on the view here): a far drop whose fall the turn would outrun is let go (none while the lean holds). Returns the
// streaks here, 0 to 1, faded as main's were toward where the rain comes from.
float RainField(vec3 rd, vec3 rdx, vec3 rdy, vec3 axis, vec3 e1, float seen, float amount, float heavy, float clock64,
                float turn) {
  vec3 e2 = cross(axis, e1);
  float along_ray = dot(rd, axis);
  vec3 off = rd - along_ray * axis;
  float flat_len = length(off);
  if (flat_len < 0.05) return 0.0;
  float a = dot(off, e1), b = dot(off, e2);
  float ang = atan(a, b);
  // The angle's change to the next pixels worked out, not fwidth's: no line where atan wraps, and none in pixels this
  // runs for alone (the upright field's).
  float ab2 = max(a * a + b * b, 1e-10);
  float dang = (abs(b * dot(rdx, e1) - a * dot(rdx, e2)) + abs(b * dot(rdy, e1) - a * dot(rdy, e2))) / ab2;
  // As many drops as before in a cubic metre: the share of the downpour's that falls now.
  float share = min(amount * 0.85 + 0.13 * heavy, 1.0) * (1.0 + 0.8 * heavy) / 1.8 * (1.0 - 0.35 * heavy) / 0.65;
  float sum = 0.0;
  for (int i = 0; i < 6; ++i) {
    float fi = float(i);
    if (i == 5 && heavy < 0.01) break;
    float R = 3.0 * pow(1.8, fi);
    float t = R / flat_len;
    if (t > seen) continue;
    float y = along_ray * t;
    float per_m = 14.0 / (1.0 + 0.7 * fi) * 1.8;
    float u = ang * R * per_m + fi * 17.3;
    float wpx = max(dang * R * per_m, 1e-4);
    float col = floor(u);
    float h1 = h21(vec2(col, fi * 7.0 + 1.0));
    float half_w = 0.002 * per_m;
    float across = 1.0 - smoothstep(0.0, max(half_w, wpx), abs(fract(u) - 0.5 - (h1 - 0.5) * 0.6));
    across *= clamp(half_w / wpx, 0.15, 1.0);
    if (across <= 0.0) continue;
    float h2 = h21(vec2(col, fi * 7.0 + 2.0)), h3 = h21(vec2(col, fi * 7.0 + 3.0));
    float period = (1.2 + 1.3 * h2) * 0.65;
    float rate = floor((8.0 + 3.0 * h1) / period * 64.0 + 0.5);  // drops past a place in 64 seconds
    float v = y / period + rate * clock64 + h3 * 10.0;
    float on = step(1.0 - share, h21(vec2(col + mod(floor(v), 64.0) * 13.0, fi + 40.0)));
    if (i == 5) on *= heavy;
    float f = fract(v);
    float len = 0.3 / period * (1.0 + 0.15 * fi) * (1.0 + 0.45 * heavy);
    float drop_here = on * across * smoothstep(0.0, len * 0.2, f) * (1.0 - smoothstep(len * 0.6, len, f));
    if (turn > 0.0) drop_here *= smoothstep(1.0, 2.0, 8.0 * flat_len * flat_len / R / turn);
    if (drop_here <= 0.0 || Covered(eye_world.xyz + rd * t) > 0.5) continue;
    sum += drop_here * 0.55 / (1.0 + 0.3 * fi);
  }
  return min(sum, 1.0) * smoothstep(0.05, 0.16, flat_len) * mix(0.25, 1.0, smoothstep(0.16, 0.5, flat_len));
}
void main() {
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  vec3 r = ViewRay(gl_FragCoord.xy);
  vec3 r_down = dFdy(r);
  float rl = length(r);
  vec3 rd = r / rl;
  vec3 rd_dx = dFdx(rd), rd_dy = dFdy(rd);  // (rain2: RainField's, taken here where every pixel runs)
  bool nothing = depth <= 1e-6;  // the sky
  float L = nothing ? 60000.0 : fog_b.x / depth * rl;
  // What is seen there, and which way it faces (from its neighbours in the picture).
  vec3 P = eye_world.xyz + r * (fog_b.x / max(depth, 1e-7));
  vec3 facing = normalize(cross(dFdx(P), dFdy(P)));
  if (dot(facing, r) > 0.0) facing = -facing;  // toward the eye
  // D222: the pass drawn for the rooms alone (no fog, weather or rain now): their lift, nothing else.
  if (room_info.z > 0.5) {
    float seen, left;
    float lift = nothing ? 1.0 : RoomLift(eye_world.xyz + r * RoomDistance(depth), facing, seen, left);
    vec3 tint = room_info.y > 0.5 && !nothing ? (vec3(0.0, 0.25, 0.0) * seen + vec3(0.3, 0.0, 0.0) * left) * view.z : vec3(0.0);
    out_color = vec4(tint, lift);
    return;
  }
  float seen = L;
  float sea = eye_world.w;
  float eye_h = eye_world.y - sea;
  int debug = int(view.w + 0.5);
  // D232: the rain is the clouds' (the user, 21 Nov 2026: "Could we do this for the rain, lightning and the wetness
  // shaders too? I want weather to feel as real as possible"): with the clouds' mass, it rains here as much as the
  // mass is gathered over the eye (none under the sky at rest, all of the match's rain under a storm's cloud), and the
  // far shafts hang under the gathered mass; without it, as the weather here says.
  float rain_now = fog_b.w, shafts_now = fog_b.y;
  if (mass_w.w > 0.5) {
    rain_now = mass_b.x * smoothstep(0.74, 0.96, MassAt(eye_world.xz));
    shafts_now = mass_b.x;
  }
  if (debug == 4) {  // the distance: red every 10 m, green every 100 m, blue every 1000 m
    out_color = vec4(nothing ? vec3(0.0) : vec3(fract(L / 10.0), fract(L / 100.0), fract(L / 1000.0)) * view.z, 0.0);
    return;
  }
  if (debug == 5) {  // the height over the sea: red every 1 m, green every 10 m; blue under it
    float h = eye_h + rd.y * L;
    out_color = vec4(nothing ? vec3(0.0) : vec3(fract(h), fract(h / 10.0), h < -0.5 ? 1.0 : 0.0) * view.z, 0.0);
    return;
  }
  if (debug == 6) {  // the rain's cover: red where what is seen is under something, green where it is open
    float under = Covered(P + vec3(0.0, 0.3, 0.0));
    out_color = vec4(nothing ? vec3(0.0) : vec3(under, 1.0 - under, 0.0) * 0.3 * view.z, nothing ? 1.0 : 0.5);
    return;
  }
  // Not under the sea (a ray that finds nothing below the horizon ends at it).
  if (rd.y < -1e-5 && eye_h > 0.0) L = min(L, eye_h / -rd.y);
  float night_amount = sun_color.w;
  float dither = ign(gl_FragCoord.xy);

  // The distance fog.
  float tau = fog_a.x > 0.0 ? haze_depth(fog_a.x, fog_a.y, eye_h, rd.y, L) : 0.0;

  // The ground fog: a layer from the sea up to its top, in patches that drift; marched for 2.5 km, its mean beyond.
  // D194: in a full storm (gale.x) the mist the storm kicks up: the patches filled in, drifting faster, and the layer
  // from the ground under what is seen, not the sea (2 m under it: so over the island too, not only the shore).
  float tau_low = 0.0;
  float top = fog_a.w;
  int fog_off = int(bolt.w + 0.5);  // BF_FOG_PARTS (tests): 8 the ground fog off, 16 the shafts, 32 the rain here, 64 the sea, 128 the horizon's haze (D238); 256: the planar reflection is there (D252); 8192: Fast clouds (the shafts' march halved)
  if (fog_a.z > 0.0 && fog_b.z > 0.5 && (fog_off & 8) == 0) {
    float floor_h = nothing ? 0.0 : max(eye_h + rd.y * L - 2.0, 0.0) * gale.x;
    float eh = eye_h - floor_h;  // the eye over the layer's floor
    float ta = 0.0, tb = L;
    if (abs(rd.y) > 1e-5) {
      float t0 = -eh / rd.y, t1 = (top - eh) / rd.y;
      ta = max(min(t0, t1), 0.0);
      tb = min(max(t0, t1), L);
    } else if (eh < 0.0 || eh > top) {
      tb = -1.0;
    }
    const float reach = 2500.0;
    const int n = 16;
    float tm = min(tb, reach);
    if (tm > ta) {
      float dt = (tm - ta) / float(n);
      float t = ta + dt * dither;
      vec2 wind = drift.xy * (0.15 + 0.45 * gale.x);
      for (int i = 0; i < n; ++i) {
        float h = eh + rd.y * t;
        vec2 xz = eye.xz + rd.xz * t + wind;
        float patches = smoothstep(0.32, 0.68, texture(weatherTex, xz / 900.0).r);
        patches = mix(patches, 0.55 + 0.45 * patches, gale.x);
        float up = exp(-max(h, 0.0) / (top * 0.3)) * (1.0 - smoothstep(top * 0.6, top, h));
        // Thinner right at the eye, so that what is held in the hand stays clear.
        tau_low += fog_a.z * patches * up * dt * smoothstep(0.0, 6.0, t);
        t += dt;
      }
    }
    if (tb > reach && tb > ta) {
      float from = max(ta, reach);
      float h_mid = clamp(eh + rd.y * 0.5 * (from + tb), 0.0, top);
      tau_low += fog_a.z * 0.5 * exp(-h_mid / (top * 0.3)) * (tb - from);
    }
  }

  // D231: the surface fog (the user, 21 Nov 2026: "surface fog ... thick and shin-high, like a bog or swamp. much like
  // it does on islands in real life. Sparsely covering and moving slowly over terrain and water surface"; "more wispy
  // like in The Division"; "should also be elevation based"; pushed about by what moves through it, ground_fog.h).
  // A low layer of billows on the ground or the water under what is seen: the terrain's height there (its heightmap,
  // "use the heightmap of the terrain"), or the sea's where the ground is under it. What stands on the terrain (a
  // wall, a hull, a roof) has the fog only as far up it as the layer goes. The
  // ray's last stretch, from where it comes into the layer down to what is seen (14 m of it at the most), in six
  // steps: at each the clouds' own noise volumes at a few metres' scale (the shape's billows, worn by the detail's
  // wisps), thick at the ground and breaking up toward the layer's top (twice its set depth), drifting a third of a
  // metre a second and slowly turning over. In patches (surf.z how sparse), low ground only (thinning from 40% of
  // surf_b.x metres over the sea, none above it), times how much of it the field holds there. Its light: the haze's,
  // darker in its depths than at its tops. Within 300 m.
  float surf_through = 1.0, surf_lit = 0.0;  // what shows through it, and its own light (of the haze's)
  if (surf.w > 0.5 && terr.z > 0.5 && !nothing && seen > 1.2 && seen < 300.0) {
    float ground_y = TerrainHeight(P.xz);
    if (fog_b.z > 0.5) ground_y = max(ground_y, sea);
    float over = max(P.y - ground_y, 0.0);
    float deep = surf.y * 2.0;
    float low_ground = fog_b.z > 0.5 ? 1.0 - smoothstep(surf_b.x * 0.4, surf_b.x, ground_y - sea) : 1.0;
    if (over < deep && low_ground > 0.0) {
      vec2 slow = drift.xy * 0.05;
      vec2 at = P.xz + slow;
      float lumps = textureLod(weatherTex, at / 260.0, 0.0).r * 0.7 + textureLod(weatherTex, at / 41.0 + 0.37, 0.0).g * 0.3;
      float sparse = smoothstep(surf.z, surf.z + 0.22, lumps);
      vec2 guv = (P.xz - ground_w.xy) * ground_w.z;
      vec2 edge = min(guv, 1.0 - guv);
      float pushed = ground_w.w > 0.5
          ? mix(1.0, min(textureLod(groundTex, guv, 0.0).b, 2.0), smoothstep(0.0, 0.08, min(edge.x, edge.y))) : 1.0;
      float amount = sparse * pushed * low_ground * (1.0 - smoothstep(200.0, 300.0, seen));
      if (amount > 0.002) {
        // Wisps, not a blanket (the user's picture of The Division's ground fog, 21 Nov 2026): thin enough that its
        // billows show (seen straight down through a billow's middle about two thirds hidden at the most set, a veil
        // between them), clumps of a few metres standing higher than the mist between, each sample lit by how high in
        // its clump it is (bright tops, dim depths), summed from the eye's side so the near billows hide the far ones.
        // Far off the noise is read coarser (no shimmer).
        float climb = max(abs(rd.y), 0.04);
        float len = min((deep - over) / climb, 9.0);
        const int ns = 8;
        float ds = len / float(ns);
        float turn = eye.w * 0.03;
        float coarse = max(0.5, 2.5 * smoothstep(50.0, 220.0, seen));
        float through = 1.0, lit = 0.0;
        for (int i = ns - 1; i >= 0; --i) {  // from the eye's side down to what is seen
          // (Each sample moved by a third of a step at the most from the middle of its own: less grain.)
          float along = len * (float(i) + 0.5 + (dither - 0.5) * 0.65) / float(ns);
          vec3 X = P - rd * along;
          float hn = (over + along * climb) / deep;  // 0 at the ground, 1 at the layer's top
          vec3 q = vec3(X.x + slow.x, hn * deep * 2.2 + turn, X.z + slow.y);
          float clump = textureLod(shapeTex, vec3(q.x, turn * 0.6, q.z) / 34.0, coarse).r;
          float billow = textureLod(shapeTex, q / 8.0, coarse).r;
          float wisp = textureLod(detailTex, q / 1.9 + vec3(0.0, turn, 0.0), coarse).r;
          float stands = mix(0.3, 1.0, smoothstep(0.38, 0.72, clump));  // how high the fog stands here, of the layer
          float hl = hn / stands;
          float d = (billow * 0.75 + clump * 0.55) * 1.9 - 0.88 - hl * 0.75;
          d -= (1.0 - wisp) * 0.38 * (0.25 + hl);
          d = smoothstep(0.0, 0.4, d);
          float part = 1.0 - exp(-surf.x * d * amount * ds);
          lit += through * part * mix(0.38, 1.2, clamp(hl, 0.0, 1.0)) * (1.0 - 0.2 * d);
          through *= 1.0 - part;
        }
        surf_through = through;
        surf_lit = lit;
      }
    }
  }
  // D231 (native_x_renderer_sky_debug 13): the ground fog alone: red how much it hides (1 - exp(-tau)), green its
  // density's setting times 10, blue 1 where the sea's height is not known.
  if (debug == 13) {
    out_color = vec4(vec3(1.0 - surf_through, surf.x * 0.1, fog_b.z > 0.5 ? 0.0 : 1.0) * view.z, 0.0);
    return;
  }
  // The rain shafts: under the thicker cloud (the clouds' own map), from the cloud base down, slanted by the wind.
  float tau_rain = 0.0;
  if (shafts_now > 0.0 && (fog_off & 16) == 0) {
    float base = cloud.z;
    float t_end = min(L, 16000.0);
    if (rd.y > 1e-4) t_end = min(t_end, (base + 200.0 - eye_h) / rd.y);
    const float t_start = 500.0;
    // With the clouds' mass the shafts hang under the storm alone, a kilometre or two across: twenty steps through
    // 16 km (800 m each) put it down as a few dark blocks (runs cstorm4_in, cstorm4_out). Marched only where the ray
    // is inside the storm's rain shield and a little round it (a cylinder round its centre); a ray that misses it
    // has no shaft.
    float t_from = t_start;
    if (mass_w.w > 0.5 && storm_b.z > 0.5) {
      vec2 off = eye_world.xz - storm_a.xy;
      float reach = storm_a.w * 1.15;
      float aa = dot(rd.xz, rd.xz), bb = dot(off, rd.xz), cc = dot(off, off) - reach * reach;
      float disc = bb * bb - aa * cc;
      if (aa > 1e-8 && disc > 0.0) {
        float root = sqrt(disc);
        t_from = max(t_from, (-bb - root) / aa);
        t_end = min(t_end, (-bb + root) / aa);
      } else {
        t_end = t_from;
      }
    }
    if (t_end > t_from && eye_h < base) {
      // (With Fast clouds, 8192, ten steps (ally-0486, 1 Dec 2026: the shafts were 1.0 ms of a 15 W ROG Ally's storm
      // frame, ~1 of the fog and rain pass's 3.4); the steps' dither and the antialiasing's frames hide the longer
      // step. 16384: NXR_FOG_OFF's twenty kept with Fast clouds, for comparisons.)
      const int n = (fog_off & 8192) != 0 && (fog_off & 16384) == 0 ? 10 : 20;
      float dt = (t_end - t_from) / float(n);
      float t = t_from + dt * dither;
      float edge = mix(0.74, 0.44, shafts_now);
      // (0.4.8.6 rain2: rain_b.y -1, slanted the clouds' wind's way: see the streaks' wind_way.)
      vec2 along = normalize(vec2(6.0, 3.0)) * (rain_b.y < 0.0 ? -1.0 : 1.0);
      for (int i = 0; i < n; ++i) {
        float a = eye_h + rd.y * t;
        vec2 wp = eye.xz + rd.xz * t + drift.xy - along * (base - a) * (0.1 + rain.x);
        float cell = smoothstep(edge, edge + 0.1, texture(weatherTex, wp / 40000.0).r);
        // D232: with the clouds' mass, the shafts hang under where it is gathered (the rain is the clouds').
        if (mass_w.w > 0.5) cell = smoothstep(0.74, 0.96, MassAt(eye_world.xz + rd.xz * t));
        float streak = 0.5 + 0.5 * texture(weatherTex, wp / 1700.0).r;
        float under = 1.0 - smoothstep(base - 350.0, base + 150.0, a);
        // (Its streaks' look up skipped where the step adds nothing cost more than it saved: the gradients it then needs
        // at every step, for the same texture level. Measured on four maps, 20 Nov 2026.)
        tau_rain += 0.0007 * shafts_now * cell * streak * under * dt * smoothstep(t_start, t_start + 700.0, t);
        t += dt;
      }
    }
  }

  // The fog's own light: the horizon's haze, the sun's glow through it, and the lightning's.
  float sun_cos = dot(rd, normalize(sun_dir.xyz));
  vec3 haze = fog_color.rgb + sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.3 * pow(max(sun_cos, 0.0), 8.0) +
              moon_light.rgb * 2.0;
  vec3 low = mix(haze, vec3(dot(haze, vec3(0.333))) * 1.08, 0.5);
  vec3 rain_far = fog_color.rgb * 0.3;  // (named rain until 17 Nov 2026, it hid the constants' rain below: the streaks leant by a tenth or so of the fog's colour, whatever the wind)
  // (The rain's streaks take the haze's light as it is without the lightning: lit by a flash's quick strokes the
  // falling rain was seen in jumps, as under a strobe, "Rainfall still resets/pulls-up when lightning flashes",
  // 14 Nov 2026.)
  vec3 calm = haze;
  if (flash.w > 0.0) {
    vec3 fd = normalize(flash.xyz - vec3(eye.x, eye_h, eye.z));
    vec3 lit = mix(vec3(0.72, 0.8, 1.0), disco.rgb, disco.w) * flash.w * (0.05 + 0.4 * pow(max(dot(rd, fd), 0.0), 8.0));
    // (Not the far rain shafts: dark faint curtains from the cloud base to the ground, lit they stood out all at
    // once as bright columns reaching up into the cloud, which may be what read as the rain "pulling-up when
    // lightning flashes", 14 Nov 2026: neither the rain's clock nor the antialiasing explains it.)
    haze += lit, low += lit;
  }
  // The rain here ("Then rain", 14 Nov 2026). Streaks on five upright cylinders around the eye, 3 m to 31 m out,
  // each hidden where the view's depth is nearer: columns around the cylinder, in each a drop every metre or two
  // falling at 8 to 11 m/s, leaning by the wind's setting. (At first from 1.6 m, with drops 45 cm long every few
  // metres: few, long, bright lines that crossed each other, "The rain streaks ... look bad".) None under cover. What is rained on is a little darker (wet). Where a drop lands on what lies
  // flat (the ground, a deck, the sea; not the sides of things: "they look a bit weird on the sides of objects",
  // 14 Nov 2026), within 45 m a ring spreads, and within 18 m the drop kicks up a small splash ("we should also had
  // rain kick up"): a few centimetres high for the first third of the drop's second, found from the pixels under this
  // one in the picture (the ground there, and whether a drop has just landed on it).
  vec3 rain_light = vec3(0.0);
  float wet = 1.0, streaks = 0.0;
  if (rain_now > 0.0 && (fog_off & 32) == 0) {
    // (0.4.8.6: the rain's own clock, rain.z (Sky::Fog), not the world's: it only runs forward and never stops while
    // frames are drawn. See the streaks' place below. rain.w: NXR_RAIN_OLD's tests: 1 the way before 0.4.8.6, 2 the
    // way of 0.4.8.6-test2; 0 now (rain2), its clock in 64ths of the seconds, see RainField.)
    int rain_way = int(rain.w + 0.5);
    bool rain_old = rain_way == 1;
    float amount = rain_now, tsec = rain_old ? eye.w : rain_way == 0 ? rain.z * 64.0 : rain.z;
    // (With most of the lightning's light again, now that a flash is one smooth swell: unlit, the streaks went dark
    // against the lit scene for the flash's half second and came back after it, as if the rain stopped and began
    // again: runs fl0 and fl1.)
    vec3 streak = mix(calm, haze, 0.7) * 0.6 + vec3(0.015);
    // The cylinders' axis is the way the rain falls (straight down, leant by the wind), so every streak runs along
    // it: they lean together and draw toward one point, as rain does. (Upright cylinders with a lean on each made
    // streaks that crossed: run cov2.)
    // 0.4.8.6 (rain2): rain_b.y -1, the rain blown the way the clouds' wind blows (toward -6, -3: the weather map is read
    // at a place plus its drift, so what it shows goes that way: the clouds, the storm's mist and the ground fog; and the
    // clouds' mass is pushed so, renderer.cpp's step.wind). It leant the other way: its streaks and far shafts came from
    // where the clouds and the mist went to.
    vec2 wind_way = normalize(vec2(6.0, 3.0)) * rain.x * (rain_b.y < 0.0 ? -1.0 : 1.0);
    vec3 axis = normalize(vec3(-wind_way.x, 1.0, -wind_way.y));
    vec3 e1 = normalize(cross(axis, vec3(0.0, 0.0, 1.0)));
    vec3 e2 = cross(axis, e1);
    float along_ray = dot(rd, axis);
    vec3 off = rd - along_ray * axis;
    float flat_len = length(off);
    float ang = atan(dot(off, e1), dot(off, e2));
    // 0.4.8.6: a drop's place along the rain's way is measured from the eye, not from the world's origin
    // (TekRantGaming, 29 Nov 2026: "rain sometimes goes in the wrong direction ... it would change direction when i
    // walk about and move in the game it also froze at one point"). The cylinders go with the eye, so with the eye's
    // place along the way in it the streaks fell at their speed plus the eye's own speed along the rain's lean:
    // walking with the wind slowed them, a jeep driven with it (the eye going 7 to 8 m/s along the rain's way) held
    // them still in the air and faster sent them up, and a jump of the camera (out of a vehicle, a respawn) jerked
    // them all (NXR_RAIN_TRACE, runs rain_b1 and rain_b2). Now they always fall at 8 to 11 m/s past the eye.
    // A downpour (the user, 17 Nov 2026: "make the rain itself more visible/dense at 100% weather"): from 75% of the
    // weather up, more drops in each column, longer and brighter, and a sixth cylinder further out.
    float heavy = smoothstep(0.75, 1.0, amount);
    if (rain_way == 0) {
      // 0.4.8.6 (rain2, TekRantGaming, 1 Dec 2026: "make sure ... it's definitely always just moving in from the sky
      // down to the ground"). The streaks: RainField's (see there why the old way's slid along their columns). Their
      // frame turns about e1, level across the wind, so a change of the lean turns them as one (the frame before twisted
      // round the rain's way as the lean changed, so the columns swept round). And every streak goes down the picture:
      // on the view, the drops of a leaned rain go away from the point it comes from, so above that point (looking up
      // into the wind, where a storm's rain comes from 25 degrees over the horizon) and below the point it goes to
      // (looking down with the wind from up high), they went UP the picture, as rain blown at the eye does. There the
      // leaned field gives way to an upright one, whose drops go away from straight up, down the picture whatever way
      // one looks: `down` is how a leaned drop's way here lies to straight down on the view (cos), the leaned field
      // shown from 0.3 (73 degrees off) and gone by 0.05 (sideways), the upright field in the rest.
      vec3 downw = rd * rd.y - vec3(0.0, 1.0, 0.0);
      vec3 fallw = rd * along_ray - axis;
      float fall_len = length(fallw);
      float down = dot(fallw, downw) / max(fall_len * length(downw), 1e-6);
      float lean_show = smoothstep(0.05, 0.3, down);
      vec3 e1_level = normalize(vec3(3.0, 0.0, -6.0));
      // The lean's turn (rain_b.x, radians a second): how far it pushes a leaned drop here across the view, over how much
      // of the drop's fall goes down the picture (RainField lets a drop go whose fall down would not stay at least twice
      // the push, so no push can turn it up the picture: a drop going nearly sideways, in the band where the upright field
      // takes over, was tipped up by the turn, run r2_orbit1).
      float turn = abs(rain_b.x) * length(cross(e1_level, rd)) / max(down, 1e-3);
      float s_lean = lean_show > 0.0 ? RainField(rd, rd_dx, rd_dy, axis, e1_level, seen, amount, heavy, rain.z, turn) : 0.0;
      float s_up = lean_show < 1.0 ? RainField(rd, rd_dx, rd_dy, vec3(0.0, 1.0, 0.0), e1_level, seen, amount, heavy, rain.z, 0.0) : 0.0;
      streaks = s_lean * lean_show + s_up * (1.0 - lean_show);
    } else {
    float eye_along = rain_old ? dot(eye_world.xyz, axis) : 0.0;
    float sum = 0.0;
    for (int i = 0; i < 6; ++i) {
      float fi = float(i);
      if (i == 5 && heavy < 0.01) break;
      float R = 3.0 * pow(1.8, fi);
      float t = R / max(flat_len, 0.05);
      float y = eye_along + along_ray * t;
      float per_m = 14.0 / (1.0 + 0.7 * fi) * (1.0 + 0.8 * heavy);  // (more columns in a downpour)
      float u = ang * R * per_m + fi * 17.3;
      float wpx = max(fwidth(u), 1e-4);
      if (t > seen || flat_len < 0.05) continue;
      float col = floor(u);
      float h1 = h21(vec2(col, fi * 7.0 + 1.0));
      // Across the column first: the streak is thin, and away from it the rest is not needed (all of it is times this).
      float half_w = 0.002 * per_m;  // half as thick as at first ("make the world rain itself about 50% thinner")
      float across = 1.0 - smoothstep(0.0, max(half_w, wpx), abs(fract(u) - 0.5 - (h1 - 0.5) * 0.6));
      across *= clamp(half_w / wpx, 0.15, 1.0);
      if (across <= 0.0 && (fog_off & 4) == 0) continue;  // (BF_FOG_AB's old way: every drop's hashes)
      float h2 = h21(vec2(col, fi * 7.0 + 2.0)), h3 = h21(vec2(col, fi * 7.0 + 3.0));
      float period = (1.2 + 1.3 * h2) * (1.0 - 0.35 * heavy);
      float v = (y + tsec * (8.0 + 3.0 * h1)) / period + h3 * 10.0;
      float on = step(1.0 - amount * 0.85 - 0.13 * heavy, h21(vec2(col + floor(v) * 13.0, fi + 40.0)));
      if (i == 5) on *= heavy;
      float f = fract(v);
      float len = 0.3 / period * (1.0 + 0.15 * fi) * (1.0 + 0.45 * heavy);
      float along = smoothstep(0.0, len * 0.2, f) * (1.0 - smoothstep(len * 0.6, len, f));
      // Under cover (a roof, the carrier's island) only where a drop is drawn at all: most of a cylinder's pixels are
      // between its thin streaks, and the shadow map's look up was made for every one of them (the Night Ops
      // performance pass, 20 Nov 2026: the fog and rain pass 0.5 ms at the clear night, 1.85 in the full storm).
      float drop_here = on * along * across;
      if ((int(bolt.w + 0.5) & 4) != 0) {  // BF_FOG_AB's old order, for comparisons: the look up first, for all
        if (Covered(eye_world.xyz + rd * t) > 0.5) continue;
      } else if (drop_here <= 0.0 || Covered(eye_world.xyz + rd * t) > 0.5) {
        continue;
      }
      sum += drop_here * 0.55 / (1.0 + 0.3 * fi);
    }
    // A streak brightens what is behind it by a share (the pass's alpha, over 1) more than it adds a light of its
    // own, so it shows as well against a bright sky as against a dark one. (Only adding, the streaks were lost
    // against the lightning's glow, which is strongest high up: as a flash faded they came back from the bottom of
    // the view upward, "Rainfall still looks like it's being pulled-up when lightning flashes", 14 Nov 2026.)
    // (Shown nearly up to where the eye looks along the rain: looking up, the streaks fan out from that point as
    // rain coming at the eye does. Hidden from further off, a look up into a storm showed no rain at all.)
    // D195: thinner still within about 30 degrees of that point (the user, 18 Nov 2026: looking "toward the direction
    // rain is coming from ... looks like the player is in a circular tunnel": the cylinders' streaks lined up in rings).
    streaks = min(sum, 1.0) * smoothstep(0.05, 0.16, flat_len) * mix(0.25, 1.0, smoothstep(0.16, 0.5, flat_len));
    }
    rain_light = streak * streaks * (0.45 + 0.45 * heavy);
    // (Not what faces down, a roof's or a porch's underside: 30 cm over a thin roof's underside is out in the rain
    // above it, and rings, splashes and the wet showed on the inside of the roofs: the user, 17 Nov 2026.)
    // BF_FOG_AB's old way: looked up for every pixel, as it was.
    bool old_way = (int(bolt.w + 0.5) & 4) != 0;
    float open_all = old_way ? (facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0))) : 0.0;
    if (!nothing && seen > 1.2) {
      // (Only here is it used: the sky's pixels, and those right at the eye, look nothing up.)
      float open = old_way ? open_all : (facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0)));
      wet = 1.0 - 0.12 * amount * open;
      if (seen < 45.0 && facing.y > 0.96 && open > 0.5 && P.y < eye_world.y - 0.05) {
        vec4 drop = Drop(P.xz, amount, tsec);
        float rr = length(P.xz - drop.xy);
        float ring = (1.0 - smoothstep(0.0, 0.012, abs(rr - drop.z * 0.13))) * (1.0 - drop.z) * (1.0 - drop.z);
        rain_light += streak * ring * drop.w * 0.6 * (1.0 - smoothstep(25.0, 45.0, seen));
      }
    }
    // The kick-up. Toward the ground in the picture: the way the rays go down.
    if (seen > 1.2) {
      float dir = r_down.y < 0.0 ? 1.0 : -1.0;
      float ray_px = length(r_down);
      // How far off the ground under this pixel is (8 pixels down, of a 1440 pixel view), for the splash's size here.
      float scale = view.y / 1440.0;
      float d0 = texelFetch(depthTex, ivec2(gl_FragCoord.xy + vec2(0.0, dir * 8.0 * scale)), 0).r;
      float w0 = fog_b.x / max(d0, 1e-7);
      if (d0 > 1e-6 && w0 < 18.0) {
        float step_px = clamp(0.08 / (ray_px * w0) / 8.0, 1.0, 10.0);
        float kick = 0.0;
        vec3 before = vec3(0.0);
        for (int k = 1; k <= 9; ++k) {
          vec2 q = gl_FragCoord.xy + vec2(0.0, dir * float(k) * step_px);
          if (q.y < 0.0 || q.y >= view.y) break;
          float dq = texelFetch(depthTex, ivec2(q), 0).r;
          if (dq <= 1e-6) continue;
          float wq = fog_b.x / dq;
          vec3 rq = ViewRay(q);
          vec3 G = eye_world.xyz + rq * wq;
          vec3 was = before;
          before = G;
          if (k == 1) continue;
          float away = wq * length(rq);
          // Flat ground only (it hardly rises from one place to the next), not behind what this pixel shows, and
          // under the eye: what lies flat and is seen from beneath (a ceiling, a roof's underside) faces down.
          if (away > 18.0 || away > seen + 0.05 || abs(G.y - was.y) > 0.5 * length(G.xz - was.xz) + 0.003 ||
              G.y > eye_world.y - 0.05)
            continue;
          vec4 drop = Drop(G.xz, amount, tsec);
          if (drop.w < 0.5 || drop.z > 0.3 || Covered(G + vec3(0.0, 0.3, 0.0)) > 0.5) continue;
          float off = length(G.xz - drop.xy);
          float high = float(k) * step_px * ray_px * wq;
          float top = 0.075 * sin(3.14159 * drop.z / 0.3);
          if (off < 0.03 && high < top) kick = max(kick, (1.0 - off / 0.03) * (1.0 - 0.6 * high / max(top, 1e-4)));
        }
        rain_light += streak * kick * 0.8;
      }
    }
  }
  // D190: the sea's reflection of the renderer's own (the user, 17 Nov 2026: "turn those reflections off and use our own
  // SSR on them and the water"; the game's own is a day sky's cube map, which the draw path leaves out of the sea's
  // shaders while this is on). The sea is the plane at its height (Sky::ReadSea): a pixel whose ray meets it before
  // what the depth holds (or at it) shows the sea. Its facing: up, rippled by a few small waves (more with the wind,
  // calmer far off). The reflected ray is marched through the view's depth (40 steps growing from about half a metre);
  // where it passes behind what is drawn, that is what the sea shows. Where it leaves the view or meets only the sky:
  // the sky drawn in its direction if that is in the view, else the sky's own palette that way. As much as Fresnel
  // gives (2% straight down to all of it at a grazing look), taken from the game's own colour of the water.
  vec3 sea_refl = vec3(0.0);
  float sea_f = 0.0;
  vec3 dbg_sky = vec3(0.0), dbg_own = vec3(0.0);  // D204 debug 7 to 9: the sky mirrored, where from, the water's own
  float dbg_src = 0.0;
  vec3 dbg_add = vec3(0.0);
  float dbg_self = 0.0, dbg_f0 = 0.0, dbg_got = 0.0;
  if (ssr.x > 0.0 && fog_b.z > 0.5 && rd.y < -1e-4 && eye_h > 0.05 && (fog_off & 64) == 0) {
    float ts = eye_h / -rd.y;
    // (Where the sea's draws are, when they could be drawn again (ssr.z); flat ground at the sea's height is not it.
    // With them, the sea is wherever they are, its waves too: by the plane alone the crests near the eye, above it,
    // were left out (the user, 17 Nov 2026: "isn't being used at near-field").)
    bool masked = mod(ssr.z, 10.0) > 0.5;
    bool sea_here = masked ? !nothing && textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r > 0.0
                           : nothing || ts <= L + 0.2 + 0.002 * L;
    if (sea_here) {
      if (masked) ts = fog_b.x / depth * rl;  // the surface drawn, its waves
      vec3 S = eye_world.xyz + rd * ts;
      float tsec = eye.w;
      float amp = (0.05 + 0.14 * ssr.y) / (1.0 + ts / 150.0);
      // (Waves alone, five of them, lay in even bands across the middle distance: run ssr_g1. Their phases are now
      // shifted by a drifting noise, and two octaves of the noise's own slope are added.)
      vec2 g = vec2(0.0);
      vec2 warp = vec2(vnoise(S.xz * 0.045 + tsec * 0.02), vnoise(S.xz * 0.045 + 7.3 - tsec * 0.017)) * 6.0;
      for (int k = 0; k < 5; ++k) {
        float fk = float(k);
        float a = fk * 2.399 + 0.6;
        vec2 dir = vec2(cos(a), sin(a));
        float freq = 0.55 * pow(1.7, fk);
        float ph = dot(dir, S.xz) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 1.7 + warp.x * (0.5 + 0.3 * fk) + warp.y;
        g += dir * (cos(ph) / (1.0 + fk * 0.6));
      }
      for (int k = 0; k < 2; ++k) {
        float sc = k == 0 ? 0.35 : 1.1;
        vec2 q = S.xz * sc + vec2(tsec * 0.13, -tsec * 0.09) * (1.0 + float(k));
        const float e = 0.15;
        float n0 = vnoise(q);
        g += vec2(vnoise(q + vec2(e, 0.0)) - n0, vnoise(q + vec2(0.0, e)) - n0) / e * (k == 0 ? 0.9 : 0.5);
      }
      // (Ripples tilted the reflection so far that near the eye it broke up into bright smears of the beach and the
      // hills, run sea_fix_a: their slope is held to 0.08 near, more freedom far off where a pixel covers more water.)
      vec2 slope = g * amp;
      float most = 0.08 + 0.1 * smoothstep(20.0, 200.0, ts);
      slope *= min(1.0, most / max(length(slope), 1e-5));
      vec3 N = normalize(vec3(-slope.x, 1.0, -slope.y));
      vec3 R = reflect(rd, N);
      R.y = max(R.y, 0.01);
      R = normalize(R);
      float cosv = clamp(dot(-rd, N), 0.0, 1.0);
      // D204: far off, how much is reflected from the sea's mean surface, flat (a pixel there covers many ripples;
      // they still turn the reflected ray above). Taken from the rippled facing alone, it stayed about half at a
      // grazing look to the horizon, and the other half was the game's own water, which with our sky's small cube in
      // it is a clipped pale cyan there (the user, 19 Nov 2026: "with SSR on the water, the horizon looks awful and
      // blindingly bright blue at the horizon line"; run sea_dbg7: the sky mirrored 166 167 182, the strength 0.47,
      // the game's own water 201 254 254).
      cosv = mix(cosv, clamp(-rd.y, 0.0, 1.0), smoothstep(120.0, 600.0, ts));
      sea_f = 0.02 + 0.98 * pow(1.0 - cosv, 5.0);
      dbg_f0 = sea_f;
      // The view's forward: from the world's offset from the eye to clip x, y and w (the inverse of inv0 to inv2).
      mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
      vec3 found = vec3(0.0);
      float got = 0.0;
      vec3 X = S + R * 0.05;
      float step_len = 0.4 + ts * 0.004;
      // D252: the planar reflection, in place of the march. A point along the rippled reflected ray, D from the water,
      // seen in the mirror is the eye's look through the water to its mirror image: S plus that ray with its height
      // turned down. Flat (R the plain reflection), that is the pixel itself; the ripples move it by their tilt.
      // (D: a nominal distance to what is reflected, longer far out where a pixel covers more water.)
      if ((fog_off & 256) != 0) {
        float D = 20.0 + 0.2 * ts;
        vec3 cm = to_clip * (S + vec3(R.x, -R.y, R.z) * D - eye_world.xyz);
        if (cm.z > 0.05) {
          vec2 uv = clamp((cm.xy / cm.z - to_ndc.zw) / to_ndc.xy, vec2(0.0), vec2(1.0));
          if (textureLod(planarDepthTex, uv * ssr.w, 0.0).r > 0.0) {
            found = textureLod(planarTex, uv * ssr.w, 0.0).rgb;
            got = 1.0;
          }
        }
      }
      for (int i = 0; i < 40 && (fog_off & 256) == 0; ++i) {
        X += R * step_len;
        vec3 c = to_clip * (X - eye_world.xyz);
        if (c.z <= 0.05) break;
        vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float dq = texelFetch(depthTex, ivec2(uv * view.xy), 0).r;
        float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
        if (c.z > wq && c.z - wq < max(1.0, step_len * 1.5) && wq > c.z * 0.85) {  // (not far nearer: the tower's near legs mirrored in the far sea, run glass_dbg)
          // Where between the last step and this one it went behind (halved five times): the place itself, not up to
          // a step past it (a step's error far out drew the shore as streaks).
          vec3 lo = X - R * step_len, hi = X;
          for (int b = 0; b < 5; ++b) {
            vec3 m = 0.5 * (lo + hi);
            vec3 cm = to_clip * (m - eye_world.xyz);
            vec2 um = (cm.xy / cm.z - to_ndc.zw) / to_ndc.xy;
            float dm = texelFetch(depthTex, ivec2(clamp(um, vec2(0.0), vec2(1.0)) * (view.xy - 1.0)), 0).r;
            if (dm > 1e-6 && cm.z > fog_b.x / dm) hi = m; else lo = m;
          }
          vec3 ch = to_clip * (hi - eye_world.xyz);
          uv = clamp((ch.xy / ch.z - to_ndc.zw) / to_ndc.xy, vec2(0.0), vec2(1.0));
          // D204: not the sea itself. At a grazing look the ray climbs a centimetre a metre and went behind the game's
          // own waves further out: the far water mirrored its own pale cyan at the horizon (run sea_dbg8: what was
          // added there 208 254 254, the crests a quarter of it). What it meets within a metre of the sea, or on the
          // sea's own draws, is passed and the march goes on.
          if (hi.y - sea < 1.0 || (masked && textureLod(seaMaskTex, uv * ssr.w, 0.0).r > 0.0)) {
            dbg_self = 1.0;
            step_len *= 1.13;
            continue;
          }
          vec2 edge = min(uv, 1.0 - uv);
          got = smoothstep(0.0, 0.08, min(edge.x, edge.y));
          found = textureLod(sceneTex, uv, 0.0).rgb;
          break;
        }
        step_len *= 1.13;
      }
      // The sky that way: as drawn in the view, that way or the nearest sky above it in the picture (the sky the
      // renderer draws, its clouds and its overcast); only where the view holds no sky there, its palette, greyed by
      // the clouds' cover. (The palette alone is a clear sky's: under an overcast the sea shone blue as if the game's
      // own sky were in it, the user, 17 Nov 2026: "isn't taking into account our sky".)
      vec3 sky_way = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(R.y, 0.0, 1.0)));
      sky_way = mix(sky_way, vec3(dot(sky_way, vec3(0.3, 0.55, 0.15))) * 0.9, smoothstep(0.2, 0.8, cloud.x) * (1.0 - disco.w)) * view.z;
      vec3 cd = to_clip * R;
      if (cd.z > 1e-4) {
        vec2 uv = (cd.xy / cd.z - to_ndc.zw) / to_ndc.xy;
        vec3 cu = to_clip * normalize(R + vec3(0.0, 0.25, 0.0));
        vec2 up = cu.z > 1e-4 ? (cu.xy / cu.z - to_ndc.zw) / to_ndc.xy - uv : vec2(0.0, -1.0);
        up = length(up) > 1e-5 ? normalize(up) : vec2(0.0, -1.0);
        vec2 q = clamp(uv, vec2(0.0), vec2(1.0));
        for (int k = 0; k < 24; ++k) {
          // (Above the horizon only: the far sea past the game's draw distance holds no depth either, and taken for
          // the sky it mirrored its own pale far water at the horizon, the user, 18 Nov 2026: "Water near the horizon
          // is really pale blue during the day".)
          if (texelFetch(depthTex, ivec2(q * (view.xy - 1.0)), 0).r <= 1e-6 && normalize(ViewRay(q * view.xy)).y > 0.002) {
            sky_way = textureLod(sceneTex, q, 0.0).rgb;
            dbg_src = 1.0;
            break;
          }
          q += up * 0.025;
          if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) break;
        }
      }
      sea_refl = mix(sky_way, found, got);
      dbg_sky = sky_way;
      dbg_got = got;
      dbg_own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
      sea_f *= ssr.x;
      // Not over the foam the sea's own shader draws where it washes up on the shore (the user, 17 Nov 2026: "New
      // water reflections are now hiding the shoreline wash animations"): in the shallows (under 0.6 m of water, from
      // the world's depth without the sea), and where the water's colour is near white.
      {
        float fz = texelFetch(seaFloorTex, ivec2(gl_FragCoord.xy), 0).r;
        if (fz > 1e-6) {
          float under = (fog_b.x / fz * rl - ts) * -rd.y;  // the water's depth straight down
          sea_f *= smoothstep(0.1, 0.6, under);  // (to 1.2 m a sandbar out at sea showed as a dark ring: run shore_on5)
        } else if (terr.z > 0.5) {
          // D252: without the world's depth under the sea (it is copied for the night's pass only), the terrain's
          // heightmap gives the water's depth there (the user, 25 Nov 2026: "Make sure we're rendering the shoreline
          // wash effects from the game": by day the reflection lay over the wash round the beach's obstacles).
          sea_f *= smoothstep(0.1, 0.6, S.y - TerrainHeight(S.xz));
        }
        vec3 own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        float most = max(max(own.r, own.g), own.b), least = min(min(own.r, own.g), own.b);
        float foam = smoothstep(0.7, 0.88, least / max(most, 1e-4)) * smoothstep(0.25, 0.45, most);
        // D204: near only (the far water's pale cyan was taken for foam and halved the reflection at the horizon; far
        // shores are left to the shallows above).
        foam *= 1.0 - smoothstep(120.0, 600.0, ts);
        sea_f *= 1.0 - 0.9 * foam;
        // The foam and the crests the game draws on its waves out at sea kept through the reflection (the user, 18
        // Nov 2026: "the SSR hides the seafoam animation that's on the original water waves"): what of the water is
        // brighter than the water round it (four places 6 pixels off, of a 1440 view) is added back over it.
        float o = 6.0 * view.y / 1440.0;
        vec2 at0 = gl_FragCoord.xy, last_px = view.xy - 1.0;
        // D204: a place above the horizon is sky, not water round it (its darker sky made the horizon's row of water
        // "brighter than round it"): the pixel's own colour stands in for it.
        vec3 round_it = vec3(0.0);
        for (int k = 0; k < 4; ++k) {
          vec2 d = k == 0 ? vec2(o, 0.0) : k == 1 ? vec2(-o, 0.0) : k == 2 ? vec2(0.0, o) : vec2(0.0, -o);
          vec2 p = clamp(at0 + d, vec2(0.0), last_px);
          round_it += normalize(ViewRay(p)).y < -1e-4 ? texelFetch(sceneTex, ivec2(p), 0).rgb : own;
        }
        round_it *= 0.25;
        sea_refl += max(own - round_it, vec3(0.0)) * 1.3;
        dbg_add = max(own - round_it, vec3(0.0)) * 1.3;
      }
      // Not over what see-through was drawn over the sea after it (a flag, smoke, spray: the user, 17 Nov 2026: "Flags
      // also now have a water shader on them"): where the picture is no longer what the sea left.
      if (mod(ssr.z, 10.0) > 1.5) {
        vec3 now = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        vec3 then = texelFetch(seaAfterTex, ivec2(gl_FragCoord.xy), 0).rgb;
        float differs = length(now - then) / (0.03 + max(max(then.r, then.g), then.b));
        float kept = 1.0 - smoothstep(0.03, 0.12, differs);
        // NXR_SEA_DEBUG=1: where it is left out (something drawn over the sea after it) in red.
        if (ssr.z > 9.5 && kept < 0.5) { sea_refl = vec3(1.0, 0.0, 0.0) / max(view.z, 1e-3); sea_f = 1.0; kept = 1.0; }
        sea_f *= kept;
      }
    }
  }
  float t_fog = exp(-tau), t_low = exp(-tau_low), t_rain = exp(-tau_rain);
  // The low layer nearest, the haze behind it, the far rain behind both.
  vec3 light = low * (1.0 - t_low) + t_low * (haze * (1.0 - t_fog) + t_fog * rain_far * (1.0 - t_rain));
  float shows = t_low * t_fog * t_rain;
  {  // D231: the surface fog, under the rest (it lies at the far end of the ray)
    // (Its light: the haze's, a little of the sun's own toward the sun by day.)
    vec3 own = (low + sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.3) * surf_lit +
               sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.06 * (1.0 - surf_through) *
                                    pow(max(sun_cos, 0.0), 6.0);
    // (Wake Island's show, the club's songs: the smoke on the ground in the beat's colour, brighter on the beat.)
    if (show_a.x > 1.5)
      own = mix(own, show_c.rgb * surf_lit * (0.2 + 0.9 * show_a.w + 0.25 * show_c.w) / max(view.z, 1e-6), 0.85 * show_a.y);
    light += shows * own;
    shows *= surf_through;
  }
  // D192: the bolt (Sky::FillBolt lays its pieces out in the view's pixels): a white-hot core in a blue glow (Beachhead's
  // bolt shader), hidden where the view's depth is nearer, seen through the haze between.
  vec3 bolt_light = vec3(0.0);
  if (bolt.x > 0.5 && all(greaterThanEqual(gl_FragCoord.xy, bolt_box.xy)) && all(lessThanEqual(gl_FragCoord.xy, bolt_box.zw))) {
    float scene_w = nothing ? 1e9 : fog_b.x / depth;
    float core = 0.0, glow = 0.0, at_w = 0.0;
    int bn = int(bolt.x + 0.5);
    for (int i = 0; i < bn; ++i) {
      vec4 bs = bolt_seg[2 * i], bm = bolt_seg[2 * i + 1];
      vec2 ab = bs.zw - bs.xy, ap = gl_FragCoord.xy - bs.xy;
      float bt = clamp(dot(ap, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
      float bw = mix(bm.x, bm.y, bt);
      if (bw > scene_w) continue;
      float bd = length(ap - ab * bt);
      float hw = bm.z * bolt.z / bw;
      // At least about a pixel and a half wide, dimmer for it (far off a bolt is thinner than a pixel).
      float hc = max(hw, 0.75);
      float c = (1.0 - smoothstep(hc * 0.35, hc, bd)) * bm.w * max(hw / hc, 0.4);
      float hg = max(hw * 2.6, 2.0);
      float g = exp(-bd * bd / (hg * hg)) * 0.3 * bm.w;
      if (c + g > core + glow) at_w = bw;
      core = max(core, c);
      glow = max(glow, g);
    }
    if (core + glow > 0.0) {
      float tb = fog_a.x > 0.0 ? exp(-haze_depth(fog_a.x, fog_a.y, eye_h, rd.y, at_w * rl)) : 1.0;
      vec3 tint = mix(vec3(0.62, 0.68, 1.0), disco.rgb, disco.w);
      // (Community Night 1: the disco's bolt coloured to its core, its glow wider.)
      vec3 hot = mix(vec3(1.0), tint * 1.6, disco.w * 0.75);
      bolt_light = (mix(tint, hot, smoothstep(0.35, 0.9, core)) * core * 6.0 + tint * glow * (1.5 + 2.5 * disco.w)) * bolt.y * tb * t_low;
    }
  }
  // D204 (native_x_renderer_sky_debug): 7 the sky the sea mirrors, 8 its strength (red: the sky's palette, green: the
  // picture's sky; blue: what the march found), 9 the water's own colour under the reflection, 10 the reflection as
  // added (sea_refl * sea_f * shows), 11 the crests added back, 12 the strength: red by Fresnel alone, green as
  // drawn (after the foam and what was drawn over the sea), blue where the march passed the sea itself.
  if (debug >= 7 && debug <= 12) {
    vec3 c = debug == 7 ? dbg_sky : debug == 8 ? vec3(sea_f * (1.0 - dbg_src), sea_f * dbg_src, dbg_got)
           : debug == 9 ? dbg_own : debug == 10 ? sea_refl * sea_f * shows : debug == 11 ? dbg_add
           : vec3(dbg_f0, sea_f, dbg_self);
    out_color = vec4(c, 0.0);
    return;
  }
  // D214: the clouds' shadows on the ground (the user, 19 Nov 2026: "Can we get clouds to cast shadows onto the map
  // from the direction of the sun?"): from the point seen toward the sun, the clouds' own density (their shared code,
  // the cheap kind) at a quarter and three quarters of the layer's depth; what light gets through takes the direct
  // sun's share off what shows of the scene (three quarters at the most: the sky's light stays). By day, the sun over
  // 3 degrees; nothing for the sky.
  float cloud_shade = 1.0;
  if (!nothing && layers.z > 0.5 && sun_dir.w > 0.0 && sun_color.w < 0.5) {
    vec3 ls = normalize(sun_dir.xyz);
    if (ls.y > 0.05) {
      float ws = max(misc.z, 1e-3);
      vec3 q = (eye.xyz + rd * L) / ws;
      float od = 0.0;
      for (int k = 0; k < 2; k++) {
        float h = cloud.z + cloud.w * (k == 0 ? 0.25 : 0.75);
        float t = (h - q.y) / ls.y;
        if (t > 0.0) od += cloud_density(q + ls * t, q + ls * t, true);
      }
      // (D215: darker, the user: "Let's make cloud shadow darker than that please", "Darker still", then "That's a
      // little too dark": 6.0 and 0.91, between 4.5 and 0.88 (the ground 21% darker) and 7.5 and 0.93 (34%);
      // D214's 2.2 and 0.75 (9%). Then "A bit darker": 6.75 and 0.92, about 31%. D221: "cloud shadows are still
      // too dark", 19 Nov 2026, seen from over the clouds: 5.0 and 0.89, about 24%. D235: "Cloud shadows are also far
      // too dark, and should be about 50% light than they currently are", 24 Nov 2026: the share taken halved, 0.445,
      // about 12%, the shadows' shapes and edges the same.)
      float through = exp(-od * 5.0);
      // Under the weather's overcast there is little direct sun left to take (the sun's light 75% down at full
      // weather, Fill): the shadows' most falls to 15% of it as the weather here closes in (D217: under a 100% storm
      // the tank and the ground were left nearly black, runs vwet1 and vwet2).
      float direct = 1.0 - 0.85 * smoothstep(0.3, 0.9, layers.w);
      cloud_shade = mix(1.0, through, 0.445 * direct * smoothstep(0.05, 0.12, ls.y));
    }
  }
  float keep = shows * wet * (1.0 + (0.45 + 0.35 * smoothstep(0.75, 1.0, rain_now)) * streaks) * (1.0 - sea_f);
  // D221: the clouds laid over the ground before this pass (CloudsOver) are not in their own shadow (from over the
  // clouds the shadows showed on the clouds' tops, the user's picture of 19 Nov 2026): what they added (as that pass
  // works it out) is given back the share the shadow took, so only the ground through them is darkened.
  vec3 cloud_back = vec3(0.0);
  if (layers.z > 1.5 && cloud_shade < 1.0) {
    vec2 uv = gl_FragCoord.xy / view.xy;
    vec4 oc = textureLod(overCloudTex, uv, 0.0), ow = textureLod(overWhereTex, uv, 0.0);
    if (1.0 - oc.a >= 0.004 && ow.z >= 1e-3) {
      float km = seen * 1e-3;
      float mean = ow.x / ow.z, half_km = ow.y / ow.z, first = ow.w / ow.z;
      float before = km <= first ? 0.0 : smoothstep(max(mean - half_km, first), mean + half_km, km);
      cloud_back = oc.rgb * before * view.z * keep * (1.0 - cloud_shade);
    }
  }
  // (D222, upstream's: the buildings' rooms lifted at night, with this pass.)
  float room_seen = 0.0, room_left = 0.0;
  float room = !nothing && room_info.x > 0.5 ? RoomLift(eye_world.xyz + r * RoomDistance(depth), facing, room_seen, room_left) : 1.0;
  vec3 room_tint = room_info.y > 0.5 ? (vec3(0.0, 0.25, 0.0) * room_seen + vec3(0.3, 0.0, 0.0) * room_left) * view.z : vec3(0.0);
  out_color = vec4((light + rain_light + bolt_light) * view.z + sea_refl * sea_f * shows + cloud_back + room_tint,
                   keep * cloud_shade * room);
  // Community Night 1: the far scene (the sea, the islands, the ships off) in the disco's colour, as bright as it was
  // drawn and brighter on the beat, from 120 m out, whole by 800 m (run cn1_t9: the sea's own grey water stood under
  // the coloured sky). What is near keeps its own colours.
  if (disco.w > 0.0 && !nothing) {
    float far_m = disco.w * 0.65 * smoothstep(120.0, 800.0, seen);
    if (far_m > 0.001) {
      vec3 sc = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
      float sl = dot(sc, vec3(0.2126, 0.7152, 0.0722));
      vec3 dc = disco.rgb / sqrt(max(dot(disco.rgb, vec3(0.2126, 0.7152, 0.0722)), 0.05));
      out_color.rgb += dc * sl * out_color.a * far_m * (1.0 + disco_b.x);
      out_color.a *= 1.0 - far_m;
    }
  }
  // D238: the horizon's haze, always (the user, 24 Nov 2026: "We really need to make our horizon blend neatly like the
  // SDK renderer does, but for all times of day"). With the fog setting at 0 nothing hazed the far sea, and the game's
  // pale far water met our sky in a hard line at the horizon. What is far takes the sky's own colour just over the
  // horizon in its direction (its haze and the sun's or the moon's glow, as the sky pass draws it there, without the sun's disc), at
  // any hour and weather; below the horizon where nothing was drawn (past the sea's own draws) it is the sea's plane
  // distance, so the drawn sea and what is past it end in the same colour.
  // Past the sea's draws (they end a few kilometres out) the sea goes on: in that band under the horizon, the colour
  // of the farthest sea drawn below it on the screen (found by steps toward where the view looks lower), so the sea
  // runs on to the horizon as the original skybox's painted sea did, not the sky's haze standing up from its edge.
  // The haze is on the world too, not on the sky alone (the user, 24 Nov 2026: "the distant fog only fills the
  // skybox, it does not actually fill the level's world"): all that is drawn, by its distance (from 400 m: a tenth by
  // 1 km, a quarter by 2, half by 5, most by 15) and thinner up high (a scale height of 1200 m: peaks and what is seen
  // from a plane up there keep more of their colour).
  vec2 lower = -vec2(dFdx(rd.y), dFdy(rd.y));
  if (eye_h > 0.0 && (!nothing || rd.y < -1e-5) && (fog_off & 128) == 0) {
    float h = 1.0 - exp(-haze_depth(1.0 / 6000.0, 1200.0, eye_h, rd.y, max(L - 400.0, 0.0)));
    // (The sky as the sky pass draws it just over the horizon that way: its haze, the sun's glow and the moon's.)
    vec3 flat_rd = normalize(vec3(rd.x, 0.0, rd.z) + vec3(1e-5, 0.0, 0.0));
    float sc = max(dot(flat_rd, normalize(sun_dir.xyz)), 0.0), mc = max(dot(flat_rd, normalize(moon_dir.xyz)), 0.0);
    vec3 at_horizon = low_haze() + sun_color.rgb * sun_dir.w * 0.18 * pow(sc, 8.0) +
                      moon_color.rgb * (0.10 * pow(mc, 400.0) + 0.035 * pow(mc, 24.0)) * sun_color.w;
    // The sea's last degree under the horizon fades into that sky, however far it is (as a skybox's painted haze:
    // from the deck the sea's own drawn edge a kilometre or two out met the sky in a line, run hz3_on_1050). Only the
    // sea (what lies on its plane, or nothing past its draws): islands and ships there keep their own colours.
    // D242: the sea by its height, within 1 m of the level's water (its waves; 3 m faded a carrier's waterline, run
    // hzi_sun), over its last two degrees (one was a few pixels of a fade): by the distance to the sea's plane (97%
    // of it), a low eye's sea failed and stayed a bright band under a duller sky (the user, 24 Nov 2026: "get rid of the grey band on the sky box at the horizon, so the
    // water and the sky blend better at that point"; run rel2_false, Iwo Jima's beach).
    // D246: only the far sea (from 300 m, whole by 700 m): near the water's level at eye height that band reaches tens
    // of metres out, and the rocks, beaches and obstacles at the waterline took the sky's colour over them (the user,
    // 24 Nov 2026, with screenshots: "water just now has this weird translucent layer over objects and terrain at
    // eye-level").
    if (nothing || (rd.y < -1e-5 && abs(eye_h + rd.y * L) < 1.0))
      h = max(h, (1.0 - smoothstep(0.0, 0.035, -rd.y)) * (nothing ? 1.0 : smoothstep(300.0, 700.0, L)));
    if (nothing && dot(lower, lower) > 1e-14) {
      vec2 dir = normalize(lower), last_px = view.xy - 1.0;
      float lo = 0.0, hi = -1.0;
      for (int i = 0; i < 12; ++i) {
        float s = exp2(float(i));
        vec2 p = gl_FragCoord.xy + dir * s;
        if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, last_px))) break;
        if (texelFetch(depthTex, ivec2(p), 0).r > 1e-6) { hi = s; break; }
        lo = s;
      }
      if (hi > 0.0) {
        for (int i = 0; i < 6; ++i) {
          float m = (lo + hi) * 0.5;
          if (texelFetch(depthTex, ivec2(gl_FragCoord.xy + dir * m), 0).r > 1e-6) hi = m; else lo = m;
        }
        vec2 e = clamp(gl_FragCoord.xy + dir * (hi + 2.0), vec2(0.0), last_px);
        float ed = texelFetch(depthTex, ivec2(e), 0).r;
        vec3 er = ViewRay(e);
        float erl = length(er);
        // (Only the sea: what is drawn there lies on the sea's plane, not an island or a ship at the sea's edge.)
        // (D242: by its height, within 1 m of the level's water, as above.)
        float e_l = ed > 1e-6 ? fog_b.x / ed * erl : 0.0;
        if (ed > 1e-6 && er.y < 0.0 && abs(eye_h + er.y / erl * e_l) < 1.0) {
          // (The scene before this pass: the sea there as drawn, not yet hazed; this band is hazed by its own distance.)
          vec3 edge = texelFetch(sceneTex, ivec2(e), 0).rgb;
          // (What this pass lays there (the weather's mist and rain) over it as over the sea.)
          out_color = vec4((edge * out_color.a + out_color.rgb) * (1.0 - h) + at_horizon * view.z * h, 0.0);
          h = 0.0;
        }
      }
    }
    if (h > 0.001) out_color = vec4(out_color.rgb * (1.0 - h) + at_horizon * view.z * h, out_color.a * (1.0 - h));
  }
  // Community Night 1, Wake Island's show (kShowGlsl): its beams, its mirror ball and the ball's spots over all else.
  if (show_a.x > 0.5 && show_a.y > 0.001) {
    vec4 sh = ShowLights(eye_world.xyz, rd, L, nothing, P, facing, max(length(rd_dy), 1e-5));
    out_color = vec4(out_color.rgb * (1.0 - sh.a) + sh.rgb, out_color.a * (1.0 - sh.a));
  }
  // D252 (NXR_PLANAR_DEBUG): the planar reflection itself over the whole view (magenta where nothing was drawn).
  if ((fog_off & 512) != 0) {
    vec2 uv = gl_FragCoord.xy / view.xy * ssr.w;
    out_color = vec4(textureLod(planarDepthTex, uv, 0.0).r > 0.0 ? textureLod(planarTex, uv, 0.0).rgb
                                                                 : vec3(0.5, 0.0, 0.5) * view.z, 0.0);
  }
}
)";
// The view's lowest heights, for the sea's (Sky::ReadSea): each pixel of the small target the lowest of 4 x 4 places of
// its part of the view, 6 m to 150 m away (not what is held in the hand; further away the heights found drift by
// metres: run fog5).
constexpr const char* kSeaPS = R"(
void main() {
  vec2 cell = view.xy / vec2(32.0, 18.0);
  float lowest = 1e9;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      vec2 px = (floor(gl_FragCoord.xy) + (vec2(float(x), float(y)) + 0.5) / 4.0) * cell;
      float depth = texelFetch(depthTex, ivec2(px), 0).r;
      if (depth <= 1e-6) continue;
      vec3 r = ViewRay(px);
      float w = fog_b.x / depth;
      float dist = w * length(r);
      if (dist < 6.0 || dist > 150.0) continue;
      lowest = min(lowest, eye_world.y + r.y * w);
    }
  // 0.4.8.6 (rain2): row 16 the lit rooms' roofs (Sky::RoomRoofs): for room x, five places 40 cm under its roof's
  // underside (its middle and halfway to its corners), how many the game's shadow map holds and how many of those are
  // under cover, as 5e8 + (held x 8 + covered) x 1024 (over the sea's heights' 1e8: not taken for heights). A roof that
  // stands covers them whatever way the camera looks; a destroyed house's are open.
  if (ivec2(gl_FragCoord.xy).y == 16) {
    int j = ivec2(gl_FragCoord.xy).x;
    if (j < int(room_info.x + 0.5) && rain.y > 0.5) {
      vec4 r0 = rooms[j * 6], r1 = rooms[j * 6 + 1], r2 = rooms[j * 6 + 2], hl = rooms[j * 6 + 3];
      vec2 roof = rooms[j * 6 + 5].xy;
      float held = 0.0, under = 0.0;
      for (int c = 0; c < 5; ++c) {
        vec2 lxz = c == 0 ? vec2(0.0) : vec2((c & 1) != 0 ? 0.5 : -0.5, (c & 2) != 0 ? 0.5 : -0.5) * hl.xz;
        vec3 l = vec3(lxz.x, hl.y - roof.x * abs(lxz.x) - roof.y * abs(lxz.y) - 0.4, lxz.y);
        vec3 p = r0.xyz * (l.x - r0.w) + r1.xyz * (l.y - r1.w) + r2.xyz * (l.z - r2.w);
        for (int i = 0; i < 3; ++i) {
          vec4 rx = cover_m[i * 3], ry = cover_m[i * 3 + 1], rz = cover_m[i * 3 + 2];
          vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
          if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
            float stored = textureLod(coverTex, vec3(at + 0.5, float(i)), 0.0).r;
            held += 1.0;
            under += dot(rz.xyz, p) + rz.w > stored + 0.4 * length(rz.xyz) ? 1.0 : 0.0;
            break;
          }
        }
      }
      lowest = 5e8 + (held * 8.0 + under) * 1024.0;
    } else {
      lowest = 1e9;
    }
  }
  // The last pixel tells whether the eye is under cover (3e9) or not (2e9), for the rain on the lens and the wetness.
  // (Five places, the eye's and four 1.2 m around it: under cover when most are. One place alone took a davit's
  // arm over a carrier's deck for a roof, and nothing got wet there: run kitJ3.)
  if (ivec2(gl_FragCoord.xy) == ivec2(31, 17)) {
    vec3 at = eye_world.xyz + vec3(0.0, 0.5, 0.0);
    float under = Covered(at) + Covered(at + vec3(1.2, 0.0, 0.0)) + Covered(at - vec3(1.2, 0.0, 0.0)) +
                  Covered(at + vec3(0.0, 0.0, 1.2)) + Covered(at - vec3(0.0, 0.0, 1.2));
    lowest = under > 3.5 ? 3e9 : 2e9;
  }
  out_color = vec4(lowest, 0.0, 0.0, 1.0);
}
)";

// Rain on the lens (Sky::Lens). Two sizes of beads, each in a square of its own: it swells, sits for 7 to 20 seconds
// and goes; and drops that run down in columns, wavering, with a thin wet trail above them. Each bends the picture
// behind it as a small lens does (what shows in a drop is the picture around it, turned over).
constexpr const char* kLensPS = R"(
layout(set = 0, binding = 2) uniform sampler2D sceneTex;
layout(set = 0, binding = 3) uniform sampler2D glassTex;       // D191: the panes' depth (0: no glass)
layout(set = 0, binding = 4) uniform sampler2D worldDepthTex;  // the world's depth before the first person weapon
layout(set = 0, binding = 5) uniform sampler2D viewDepthTex;   // the view's depth at its end
layout(set = 0, binding = 6) uniform sampler2D reflectTex;     // the scene again, filtered
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
vec3 Beads(vec2 q, float scale, float t, float amount) {
  vec2 g = q * scale;
  vec2 id = floor(g), f = fract(g) - 0.5;
  vec2 rnd = vec2(h21(id), h21(id + 37.3));
  float life = fract(t * (0.05 + 0.09 * rnd.x) + rnd.y * 10.0);
  float pick = h21(id + 5.1);
  float show = step(1.0 - amount * 0.07, pick) * view.z;  // few: "it's a bit too busy" (14 Nov 2026)
  float size = (0.1 + 0.22 * h21(id + 9.2)) * smoothstep(0.0, 0.08, life) * (1.0 - smoothstep(0.8, 1.0, life));
  vec2 d = f - (rnd - 0.5) * 0.5;
  // Not a perfect circle ("break up the perfect circles, making them more blob-like", 14 Nov 2026): each a little
  // longer one way, at its own angle, with an uneven edge.
  float turn = rnd.x * 6.2832, longer = 0.12 + 0.22 * rnd.y;
  vec2 across = vec2(cos(turn), sin(turn));
  vec2 e = d + across * dot(d, across) * longer * -1.0;
  float edge = length(e) + size * 0.3 * (vnoise(g * 4.5 + rnd * 9.0) - 0.5);
  float m = smoothstep(size, size * 0.55, edge) * show;
  return vec3(-d / max(size, 1e-3) * m, m);
}
vec3 Runners(vec2 q, float t, float amount) {
  float cx = q.x * 16.0;
  float id = floor(cx), fx = fract(cx) - 0.5;
  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));
  float pick = h21(vec2(id, 11.0));
  // (D217: more of them the harder it rains, 0.2 to 0.45 of the columns.)
  float show = max(step(1.0 - amount * (0.2 + 0.25 * amount), pick) * view.z, step(1.0 - amount * 0.2 - rain.w * 0.3, pick) * view.w);
  float clock = t * (0.06 + 0.1 * r1) * (1.0 + 2.5 * rain.w) + r2;  // splashed water runs off fast
  // It runs in fits: quick, then nearly still.
  float y = fract(clock) + 0.015 * sin(clock * 40.0);
  // A streak of water, not a tadpole ("The running droplets look like tadpoles, not wet droplets streaking",
  // 14 Nov 2026: a round head on a thin wavy tail): the head small and longer than wide, the wet trail above it as
  // wide as the head and narrowing upward as it thins, nearly straight, with a few small beads left behind in it.
  float dx = fx - 0.045 * sin(q.y * 8.0 + r2 * 20.0) * (0.5 + 0.5 * r1);
  float dy = (q.y - y * 1.2 + 0.1) * 16.0;
  vec2 d = vec2(dx, dy * 0.42);
  float head = smoothstep(0.13, 0.06, length(d));
  float up = clamp(-dy / 7.0, 0.0, 1.0);
  float width = mix(0.115, 0.035, up);  // ("make the streaks a bit wider and less dark")
  float above = step(dy, 0.0);
  float trail = smoothstep(width, width * 0.4, abs(dx)) * above * (1.0 - up) * (1.0 - up) * 0.6;
  float left = smoothstep(0.05, 0.02, length(vec2(dx, (fract(dy * 0.8 + r1) - 0.5) * 0.7))) * step(dy, -0.6) * (1.0 - up) * 0.5;
  return vec3(-d / 0.13 * head + vec2(-dx / width, 0.0) * trail, max(head, max(trail, left))) * show;
}
void main() {
  vec2 px = gl_FragCoord.xy;
  vec2 q = px / view.y;  // squares stay square
  float t = eye.w, amount = rain.z;
  // Few of them. The beads, which sit, keep out of the middle of the view; the drops that run down may cross it, but
  // nothing covers the sights themselves ("drops can occasionally streak down the screen ... we just don't want
  // droplets obscuring the crosshair", 14 Nov 2026).
  vec2 mid = (px - 0.5 * view.xy) / view.y;
  float clear = smoothstep(0.24, 0.46, length(mid * vec2(0.7, 1.0)));
  float sights = smoothstep(0.045, 0.1, length(mid));
  // (The beads only where they may show: everything of theirs is times `clear`, 0 in the middle of the view; the
  // runners only where `sights` lets them. The Night Ops performance pass, 20 Nov 2026.)
  vec3 a = vec3(0.0), b = vec3(0.0), r = vec3(0.0);
  if (clear > 0.0) a = Beads(q, 13.0, t, amount), b = Beads(q + 3.7, 27.0, t * 1.3, amount);
  if (sights > 0.0) r = Runners(q, t, amount);
  // D195: in a vehicle (ssr.y) the drops are on its glass (the user, 18 Nov 2026: "For the planes, the camera droplet
  // effect should be on the first-person cockpit glass"): where what is seen is more than about 2 m off, not on the
  // cockpit's frame and instruments nearer than that (its glass writes no depth).
  if (ssr.y > 0.5) {
    vec2 c_uv = px / view.xy;
    float z = max(textureLod(worldDepthTex, c_uv * cloud.xy, 0.0).r, textureLod(viewDepthTex, c_uv * cloud.zw, 0.0).r);
    float on_glass = z > 1e-6 ? smoothstep(1.6, 2.6, 0.1 / z) : 1.0;
    clear *= on_glass, sights *= on_glass;
  }
  vec2 bend = (a.xy + b.xy * 0.5) * clear + r.xy * sights;
  float m_beads = clamp((a.z + b.z) * clear, 0.0, 1.0), m_runs = r.z * sights;
  float m = clamp(m_beads + m_runs, 0.0, 1.0);
  // A splash is not the rain's beads ("maybe we use a different shader for the splash effect?", then "A little more
  // subtle than that, with sparse blurred splotching maybe", 14 Nov 2026): a few soft patches of water on the lens,
  // the picture blurred and wavering a little inside each, sliding slowly down; they fade as it dries (view.w).
  float blot = 0.0;
  if (view.w > 0.0) {
    vec2 bq = q * 2.6 + vec2(3.1, -t * 0.04);
    blot = smoothstep(0.6, 0.82, vnoise(bq) * 0.7 + vnoise(bq * 2.3 + 5.7) * 0.3) * view.w * mix(0.3, 1.0, sights);
    bend += (vec2(vnoise(q * 14.0 + 1.7), vnoise(q * 14.0 + 9.2)) - 0.5) * 0.25 * blot;
  }
  // D189, D193: a strong storm's shake: the picture moved by drift.zw (of the view's height) and turned a little about
  // its middle by drift.y (the crosshair's aim stays where it is; the drops on the lens do not move). D251: at its own
  // size (it was drawn larger by the shake's strength to keep its corners filled, so it zoomed in and out with the
  // wind's gusts and a strike's shove: "like lens distortion is being turned on and off"); the few pixels at the edge
  // the shake uncovers are the picture's own, mirrored.
  vec2 from = px;
  if (drift.x > 0.0) {
    vec2 c = 0.5 * view.xy, d = px - c;
    float ca = cos(drift.y), sa = sin(drift.y);
    from = c + vec2(ca * d.x - sa * d.y, sa * d.x + ca * d.y) + drift.zw * view.y;
    from = view.xy - abs(view.xy - abs(from));  // mirrored at the edges
  }
  vec2 at = clamp(from + bend * 0.035 * view.y, vec2(0.5), view.xy - 0.5);
  vec3 seen = texelFetch(sceneTex, ivec2(at), 0).rgb;
  if (blot > 0.01) {  // the patch's blur: eight places around, further out the more water
    float reach = 0.007 * view.y * blot;
    vec3 sum = seen;
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n);
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.55), vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    seen = mix(seen, sum / 9.0, min(blot * 1.5, 1.0)) * (1.0 + 0.03 * blot);
  }
  // A drop on the lens ("more transparent, blurred, and reflective too", 14 Nov 2026): clear water, so the picture
  // shows through it only a little darker at the rim; out of focus, so what shows is blurred; and it catches the
  // light: a glint on its upper side and a soft brightening there from what is around it.
  float glint = clamp(bend.y, 0.0, 1.0) * m;
  float rim = 4.0 * m_beads * (1.0 - m_beads) + 0.25 * 4.0 * m_runs * (1.0 - m_runs);  // the runs' wet trail hardly darkens
  if (m > 0.01) {
    float reach = 0.0045 * view.y * m;
    vec3 sum = seen;
    for (int n = 0; n < 8; ++n) {
      float ang = 0.785398 * float(n);
      vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.55), vec2(0.5), view.xy - 0.5);
      sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
    }
    vec3 soft = sum / 9.0;
    seen = mix(seen, soft, min(m * 1.4, 1.0));
    seen += soft * 0.22 * glint + vec3(dot(soft, vec3(0.333))) * 0.3 * glint * glint;
  }
  // D191: the window glass's reflection of the renderer's own (the user, 17 Nov 2026: "use our own SSR on them"): where
  // a pane is nearer than the world's opaque depth and nothing nearer covers it (the weapon), its place from its depth
  // and its facing from its neighbours'; the reflected ray marched through the world's depth as the sea's (D190), else
  // the sky drawn that way, else the sky's palette. Fresnel from 4%, the most it takes 85%. (cloud: the depths'
  // shares of their textures here; ssr.z the exposure.)
  {
    vec2 g_uv = from / view.xy;
    float gz = ssr.x > 0.5 ? textureLod(glassTex, g_uv, 0.0).r : 0.0;
    vec2 gndc = g_uv * to_ndc.xy + to_ndc.zw;
    vec3 gray = vec3(dot(inv0.xyz, vec3(gndc, 1.0)), dot(inv1.xyz, vec3(gndc, 1.0)), dot(inv2.xyz, vec3(gndc, 1.0)));
    vec3 GP = eye_world.xyz + gray * (fog_b.x / max(gz, 1e-7));
    vec3 GN = cross(dFdx(GP), dFdy(GP));
    if (ssr.w > 0.5 && gz >= 0.999) seen = vec3(1.0, 1.0, 0.0);  // NXR_GLASS_DEBUG=2: the panes' coverage in yellow
    if (ssr.w > 2.5 && all(lessThan(px, vec2(24.0)))) seen = vec3(1.0, 0.0, 1.0);  // =3: a corner mark, the pass ran
    if (gz > 0.0) {
      float wz = textureLod(worldDepthTex, g_uv * cloud.xy, 0.0).r;
      float vz = textureLod(viewDepthTex, g_uv * cloud.zw, 0.0).r;
      float nl = length(GN);
      if (ssr.w > 2.5) {  // NXR_GLASS_DEBUG=3: why a pane fails (red: behind the world's depth, blue: covered at the
                          // view's end, green: no facing; white: passes), brighter the further off
        vec3 why = vec3(gz < wz * 0.9995 ? 0.3 + 0.7 * clamp((wz - gz) / max(wz, 1e-9) * 20.0, 0.0, 1.0) : 0.0,
                        nl <= 1e-8 ? 1.0 : 0.0,
                        vz > gz * 1.002 ? 0.3 + 0.7 * clamp((vz - gz) / max(gz, 1e-9) * 20.0, 0.0, 1.0) : 0.0);
        seen = dot(why, vec3(1.0)) > 0.0 ? why : vec3(1.0);
      } else if (gz >= wz * 0.9995 && vz <= gz * 1.002 && nl > 1e-8) {
        vec3 rd = normalize(gray);
        vec3 N = GN / nl;
        if (dot(N, rd) > 0.0) N = -N;
        vec3 R = normalize(reflect(rd, N));
        float cosv = clamp(dot(-rd, N), 0.0, 1.0);
        float F = min(0.04 + 0.96 * pow(1.0 - cosv, 5.0), 0.85);
        mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
        vec3 found = vec3(0.0);
        float got = 0.0;
        float wdist = fog_b.x / gz;
        vec3 X = GP + R * 0.05;
        float step_len = 0.25 + wdist * 0.004;
        for (int i = 0; i < 36; ++i) {
          X += R * step_len;
          step_len *= 1.14;
          vec3 c = to_clip * (X - eye_world.xyz);
          if (c.z <= 0.05) break;
          vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
          if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
          float dq = textureLod(worldDepthTex, uv * cloud.xy, 0.0).r;
          if (dq <= 1e-6) continue;
          float wq = fog_b.x / dq;
          if (c.z > wq && c.z - wq < max(0.8, step_len * 1.5) && wq > c.z * 0.85) {
            vec2 edge = min(uv, 1.0 - uv);
            got = smoothstep(0.0, 0.08, min(edge.x, edge.y));
            found = textureLod(reflectTex, uv, 0.0).rgb;
            break;
          }
        }
        vec3 sky_way = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(R.y, 0.0, 1.0))) * ssr.z;
        vec3 cd = to_clip * R;
        if (cd.z > 1e-4) {
          vec2 uv = (cd.xy / cd.z - to_ndc.zw) / to_ndc.xy;
          if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) &&
              textureLod(worldDepthTex, uv * cloud.xy, 0.0).r <= 1e-6) {
            sky_way = textureLod(reflectTex, uv, 0.0).rgb;
          }
        }
        seen = mix(seen, mix(sky_way, found, got), F);
        if (ssr.w > 0.5) seen = mix(seen, vec3(1.0, 0.0, 1.0), 0.6);  // NXR_GLASS_DEBUG=1: the panes in magenta
      } else if (ssr.w > 0.5) {
        seen = mix(seen, vec3(0.0, 1.0, 1.0), 0.4);  // hidden panes in cyan
      }
    }
  }
  // D189: the storm's edges: blurred more toward the corners, and a little darker. D194 (the user, 18 Nov 2026: "I
  // didn't see the edge vignette blur"): its own strength (misc.w: in a vehicle too), from nearer the middle, out to
  // 1.6% of the view's height, two rings of eight places around, and 15% darker at the most.
  if (misc.w > 0.0) {
    float e = smoothstep(0.25, 0.75, length(mid * vec2(0.62, 1.0))) * misc.w;
    if (e > 0.01) {
      float reach = 0.016 * view.y * e;
      vec3 sum = seen;
      for (int n = 0; n < 16; ++n) {
        float ang = 0.392699 * float(n) + 0.3;
        vec2 p = clamp(at + vec2(cos(ang), sin(ang)) * reach * (n % 2 == 0 ? 1.0 : 0.45), vec2(0.5), view.xy - 0.5);
        sum += texelFetch(sceneTex, ivec2(p), 0).rgb;
      }
      seen = mix(seen, sum / 17.0, min(e * 1.4, 1.0)) * (1.0 - 0.15 * e);
    }
  }
  out_color = vec4(seen * (1.0 + 0.03 * m - 0.12 * rim), 1.0);
}
)";

// A wet copy of a colour texture (Sky::WetCopy): the surface darker, as wet things are, and beads of water in two
// sizes, each in a square of the texture: a darker rim, a little of the surface's own colour brightened inside, and a
// small white glint toward one side. Which squares have a bead goes by `count` (rain.z); all of it shows by view.z.
constexpr const char* kWetPS = R"(
layout(set = 0, binding = 2) uniform sampler2D srcTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
// As the lens's drops ("Let's make it look similar to the lens droplets", then "make them look more wet reflective
// and a bit 3D", 14 Nov 2026): xy the place within the drop (-1 to 1 across it), z how much of a drop is here, w the
// shadow it casts beside itself.
vec4 Bead(vec2 px, float cell, float count, float key) {
  // (D217: the drops seeded by `key`, the cell's size at 1024 texels, not by its size here: a vehicle's colour and its
  // normal map, copied at other sizes, get their drops in the same places.)
  vec2 g = px / cell;
  vec2 id = floor(g), f = fract(g) - 0.5;
  vec2 rnd = vec2(h21(id + key), h21(id + 37.3 + key));
  // (Half as many as at first: "it's a bit too much there too. Probably about 50% less droplets", 14 Nov 2026. D217:
  // plenty again, "rain-drop sized, and plenty", 19 Nov 2026: 0.45 of the cells on the weapon, 0.6 on a vehicle.)
  float on = step(1.0 - count * (rain.x > 0.5 ? 0.6 : 0.45), h21(id + 5.1 + key));
  float size = (0.12 + 0.22 * h21(id + 9.2)) * (0.6 + 0.4 * count);
  vec2 d = f - (rnd - 0.5) * 0.5;
  // A blob, not a circle (as the lens's): a little longer one way, with an uneven edge.
  float turn = rnd.x * 6.2832;
  vec2 across = vec2(cos(turn), sin(turn));
  vec2 e = d - across * dot(d, across) * (0.12 + 0.22 * rnd.y);
  float edge = length(e) + size * 0.28 * (vnoise(g * 4.5 + rnd * 9.0) - 0.5);
  float m = smoothstep(size, size * 0.62, edge) * on;
  float shadow = smoothstep(size * 1.2, size * 0.7, length(d - vec2(0.22, 0.22) * size)) * on * (1.0 - m);
  return vec4(d / max(size, 1e-3), m, shadow);
}
// Water running down ("We can have streaks on the weapon and hands too", 14 Nov 2026): in columns of the texture, a
// small drop that creeps along it with a thin wet trail behind. xy the place within its head, z the head, w the trail.
// (Along the texture, which is not down on every part of the model: the texture does not say which way is down.)
vec4 Run(vec2 px, float cell, float count, float t) {
  float cx = px.x / cell;
  float id = floor(cx), fx = fract(cx) - 0.5;
  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));
  // (as many runs as at first, asked back on 14 Nov 2026; D217: "more frequent droplet runs", in 0.6 of the columns)
  // (the wetter and the harder it rains, the more: to 85% of the columns)
  float on = step(1.0 - min(count * 0.85 * (0.5 + 0.5 * rain.y), 0.85), h21(vec2(id, 11.0)));
  float clock = t * (0.012 + 0.02 * r1) + r2;
  float y = fract(clock);
  float dx = fx - 0.06 * sin(px.y / cell * 0.9 + r2 * 20.0);
  float dy = (px.y / view.y - y) * view.y / cell;
  vec2 d = vec2(dx, dy * 0.5);
  float head = smoothstep(0.16, 0.08, length(d)) * on;
  float up = clamp(-dy / 6.0, 0.0, 1.0);
  float width = mix(0.11, 0.03, up);
  float trail = smoothstep(width, width * 0.4, abs(dx)) * step(dy, 0.0) * (1.0 - up) * (1.0 - up) * on;
  return vec4(d / 0.16, head, trail * (1.0 - head));
}
void main() {
  vec2 px = gl_FragCoord.xy;
  vec4 c = textureLod(srcTex, px / view.xy, 0.0);
  if (view.w > 1.5) {  // the developer's check 98: the texture's colour on the whole (its smallest level)
    out_color = vec4(textureLod(srcTex, vec2(0.5), 16.0).rgb, c.a);
    return;
  }
  if (view.w > 0.5) {
    float check = mod(floor(px.x / (view.x / 16.0)) + floor(px.y / (view.y / 16.0)), 2.0);
    out_color = vec4(mix(vec3(1.0, 0.0, 1.0), vec3(0.0, 1.0, 0.0), check), c.a);
    return;
  }
  // Not a texture that is no colour at all: the hands' large texture is their surface's relief (its colour on the
  // whole is grey or bluish, not a surface's colour; drawn flat it left the hands as they were, and drops in it showed as dark
  // dents: runs mrg5 and avg1). It is left as it is; the hands still shine when wet.
  vec3 relief = textureLod(srcTex, vec2(0.5), 16.0).rgb;
  // A normal map (its colour on the whole is the blue of one: the weapon's own, found so and not by its number,
  // which differs between the game's ways of drawing a weapon; run slot1) gets the drops as relief ("Can we make the
  // water droplets on the gun a bump map too so they protrude in 3D?", 14 Nov 2026): under each drop, in the same
  // place as in the colour texture, the surface's normal leans outward from the drop's middle, as a dome's does.
  if (abs(relief.r - 0.5) < 0.12 && abs(relief.g - 0.5) < 0.12 && relief.b > 0.7) {
    if (rain.w > 0.5) {  // the hands': no drops ("just keep them looking wet with the shine", 14 Nov 2026)
      out_color = c;
      return;
    }
    float n_count = rain.z, n_scale = view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : clamp(view.y / view.x, 0.4, 1.0));  // (D217)
    vec4 na = Bead(px, 30.0 * n_scale, n_count, 30.0), nb = Bead(px + 7.0 * n_scale, 15.0 * n_scale, n_count, 15.0);
    vec4 nrun = Run(px, 30.0 * n_scale, n_count, eye.w);
    vec4 at = na.z >= nb.z ? na : nb;
    if (nrun.z > at.z) at = vec4(nrun.xy, nrun.z, 0.0);
    vec3 normal = c.rgb * 2.0 - 1.0;
    normal.xy += at.xy * at.z * 1.5 * view.z;
    out_color = vec4(normalize(normal) * 0.5 + 0.5, c.a);
    return;
  }
  // The colour's drops only in the weapon's large colour texture (the smaller ones are other things); a vehicle's
  // texture that is not its colour and no normal map is left as it is (D217).
  if ((view.x < 1000.0 && rain.x < 0.5) || rain.x > 1.5) {
    out_color = c;
    return;
  }
  // (Nor bluish only: grey on the whole too, run mrg7. A weapon's own colours are warm: its red over its blue.)
  // (Only asked of the hands' textures now, which are told by their material: asked of a weapon's too, a weapon of
  // cool grey steel, the Type 100, got no drops at all: run kitJ.)
  if (rain.w > 0.5 && relief.r - relief.b < 0.035) {
    out_color = c;
    return;
  }
  float count = rain.z, show = view.z;
  // D217: on a vehicle's copy (twice its texture's size, its texture over several metres) the cells a quarter as
  // large: drops of about 5 to 14 mm.
  float scale = view.x / 1024.0 * (rain.x > 0.5 ? 0.23 : 1.0);
  // A long weapon's texture (twice as wide as tall: the bazooka's, 1024 x 512) is spread over a longer model: its
  // cells smaller by the texture's height over its width, so its drops come as small and as many as the Thompson's
  // (the user, 19 Nov 2026: "The droplets on the thompson are dens enough, but not on things like the Bazooka").
  if (rain.x < 0.5) scale *= clamp(view.y / view.x, 0.4, 1.0);
  vec4 a = Bead(px, 30.0 * scale, count, 30.0), b = Bead(px + 7.0 * scale, 15.0 * scale, count, 15.0);
  vec4 run = Run(px, 30.0 * scale, count, eye.w);  // (D217: columns 30 wide, 44 before: more runs)
  vec4 drop_at = a.z >= b.z ? a : b;
  if (run.z > drop_at.z) drop_at = vec4(run.xy, run.z, 0.0);
  vec2 n = drop_at.xy;
  float m = drop_at.z, shadow = max(a.w, b.w), trail = run.w;
  // No drops on skin ("Should we remove droplets on the hands? they still look like black dots instead of transparent
  // water beads that streak towards the ground", 14 Nov 2026): the hands' texture (rain.w: told by the shaders it is
  // drawn with; by its colour on the whole the weapon's wood and worn metal passed for skin, run mrg1) only gets wet,
  // darker and shining.
  if (rain.w > 0.5) m = 0.0, shadow = 0.0, trail = 0.0;
  // And none where the surface itself is warm in colour (red well over green, green over blue: skin, and wood too):
  // in a hosted match the hands are drawn in other ways and are not told from the weapon (runs mrg3 and mrg4).
  float warm = smoothstep(1.1, 1.28, c.r / max(c.g, 1e-3)) * smoothstep(1.02, 1.14, c.g / max(c.b, 1e-3));
  m *= 1.0 - warm, shadow *= 1.0 - warm, trail *= 1.0 - warm;
  float darker = 1.0 - 0.22 * min(count * 2.0, 1.0);
  // A drop as glass ("Make the droplets and the wetness almost glass-like", 14 Nov 2026): clear, so what is under it
  // shows drawn in and turned over, hardly darkened; the light gathers in a bright crescent on the far side; a sharp
  // glint and a soft reflection of the sky on the near side; a thin bright line along the near edge and only a
  // faint dark one along the far; a little shadow beside it.
  vec3 through = textureLod(srcTex, (px - n * m * 8.0 * scale) / view.xy, 0.0).rgb * mix(darker, 1.0, 0.5);
  float toward = clamp(-(n.x + n.y) * 0.7, 0.0, 1.0);
  float glint = smoothstep(0.34, 0.05, length(n + vec2(0.4, 0.4))) * m;
  float sky = smoothstep(0.25, -0.7, n.y + n.x * 0.5) * m;
  float gathered = smoothstep(0.8, 0.2, length(n - vec2(0.32, 0.32))) * m;
  float rim = 4.0 * m * (1.0 - m);
  vec3 drop = through * (1.0 + 0.45 * gathered - 0.14 * rim * (1.0 - toward)) + vec3(0.55, 0.62, 0.72) * 0.25 * sky +
              vec3(0.8) * rim * toward * 0.35 + vec3(1.0) * glint;
  // The wet surface: darker, and where water has run a slightly brighter, clearer line.
  vec3 surface = c.rgb * darker * (1.0 - 0.18 * shadow);
  surface = mix(surface, c.rgb * mix(darker, 1.0, 0.35) + vec3(0.06), trail * 0.7);
  vec3 wet = mix(surface, drop, m);
  // (No brighter than the texture's own brightest channel here, or white: over the player's weapon skin, whose float
  // copy is above white, a drop's glint brightened its arcs past what the game's colour target holds.)
  out_color = vec4(min(mix(c.rgb, wet, show), vec3(max(max(c.r, c.g), max(c.b, 1.0)))), c.a);
}
)";

// Every texel read of the sky's shaders stays inside its texture (D230). A read at a place worked out in floats
// (the rain's kick-up eight pixels under a pixel, the reflection's march, a place that came out as not a number:
// the kick-up's loop left on `q.y < 0.0 || q.y >= view.y`, which a NaN passes) went outside it, which Vulkan
// leaves undefined without robust image access: the cause of the AMD driver's "GPU page fault", a read far
// from any bound memory, inside the fog pass, in storms. NXR_SKY_FETCH_RAW=1 (a developer's): as before.
std::string WithSafeFetch(const std::string& source) {
  static const bool raw_fetch = [] {
    const char* v = std::getenv("NXR_SKY_FETCH_RAW");
    return v && *v == '1';
  }();
  std::string text = source;
  if (!raw_fetch && text.rfind("#version", 0) == 0) {
    const size_t eol = text.find('\n');
    if (eol != std::string::npos)
      text.insert(eol + 1, "#define texelFetch(t, p, l) texelFetch(t, clamp(ivec2(p), ivec2(0), textureSize(t, l) - 1), l)\n");
  }
  return text;
}

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& source, const char* name) {
  RefCntAutoPtr<IShader> shader;
  // NXR_SKY_DEFINES=A,B (a developer's, for bisecting the shaders): #define A and B after the #version line.
  std::string text = source;
  static const std::string defines = [] {
    const char* v = std::getenv("NXR_SKY_DEFINES");
    std::string out;
    for (std::string rest = v ? v : ""; !rest.empty();) {
      const size_t comma = rest.find(',');
      const std::string one = rest.substr(0, comma);
      if (!one.empty()) out += "#define " + one + "\n";
      rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    }
    return out;
  }();
  if (!defines.empty() && text.rfind("#version", 0) == 0) {
    const size_t eol = text.find('\n');
    if (eol != std::string::npos) text.insert(eol + 1, defines);
  }
  if (type == SHADER_TYPE_PIXEL) text = WithSafeFetch(text);
  std::vector<uint32_t> spirv = CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel, text, name);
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

// ---------------------------------------------------------------------------------------------------------------
// The time of day (Beachhead's atmosphere_view.gd, _apply_time_weather): colours are sRGB there, linear here.

struct Rgb {
  float r, g, b;
};
Rgb Mix(const Rgb& a, const Rgb& b, float t) { return {Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t)}; }
float ToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
void StoreLinear(float* out, const Rgb& c, float w) { out[0] = ToLinear(c.r), out[1] = ToLinear(c.g), out[2] = ToLinear(c.b), out[3] = w; }
float Smooth(float lo, float hi, float v) {
  const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

}  // namespace

// D222: the rooms the fog pass lights at most (kCommon's rooms[192]: six vec4 each).
constexpr uint32_t kMaxRooms = 32;
constexpr uint32_t kRoomRows = 6;
struct SkyConstantBlock {
  float inv[3][4];
  float eye[4], to_ndc[4], view[4];
  float sun_dir[4], sun_color[4], moon_dir[4], moon_color[4], moon_light[4];
  float fog[4], zenith[4], horizon[4], mid[4];
  float cloud[4], drift[4];
  float last[3][4], last_to_ndc[4], misc[4];
  float eye_world[4], fog_a[4], fog_b[4], flash[4];
  float cover_m[9][4], rain[4];
  float ssr[4];  // D190
  float bolt[4], bolt_box[4], bolt_seg[144][4];  // D192
  float gale[4];  // D194
  float storm_a[4], storm_b[4];  // D208
  float layers[4];               // D211
  float storm_c[4];              // D229
  float ground_w[4];             // D231
  float surf[4];                 // D231
  float surf_b[4];
  float terr_scale[4], terr_offset[4], terr_uv[4], terr[4];  // D231
  float mass_w[4];  // D232
  float mass_b[4];
  float wake_seg[Sky::Inputs::kWakeSegments * 2][4];  // D234
  float wake_n[4];
  float rooms[kMaxRooms * kRoomRows][4];  // D222: per room the world to its space (three rows), its half size and lift, its box on the view, its roof
  float room_info[4];             // D222: x how many rooms; y 1 to tint them (the developer's view)
  float room_depth[4];            // D222: the farthest partition's depth curve for the rooms (Sky::Inputs::room_depth)
  float rain_b[4];                // 0.4.8.6 (rain2): the lean's turn (rad/s), the way it leans
  float disco[4], disco_b[4];     // Community Night 1 (SetSkyDisco)
  float show_a[4], show_b[4], show_c[4], show_d[4];  // Wake Island's show (SetSkyDisco)
};

static_assert(kMaxRooms * kRoomRows == 192, "kCommon's rooms[] holds six vec4 a room");

// D222: the nearest rooms in view into the fog pass's constants: each its world to its space, its half size and lift
// (1 + (lift - 1) times the amount), and the part of the view (0 to 1) its box can show in. A box that reaches behind
// the eye covers the whole view. Returns how many.
static uint32_t PackRooms(const Sky::Inputs& in, SkyConstantBlock& k, std::vector<uint32_t>* order = nullptr) {
  if (!in.rooms || !in.room_count || in.room_amount <= 0.001f || !in.width || !in.height ||
      std::abs(in.to_ndc[0]) < 1e-6f || std::abs(in.to_ndc[1]) < 1e-6f)
    return 0;
  struct Near {
    float d2;
    uint32_t i;
    float rect[4];
  };
  std::vector<Near> near;
  near.reserve(in.room_count);
  constexpr float kReach = 250.0f;  // metres: farther rooms are a few pixels, and their light is not missed
  for (uint32_t i = 0; i < in.room_count; ++i) {
    const NightRoom& r = in.rooms[i];
    const float dx = r.centre[0] - in.eye[0], dy = r.centre[1] - in.eye[1], dz = r.centre[2] - in.eye[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > kReach * kReach) continue;
    // Its eight corners (a little outside its faces, where its light can still be) on the view. The room's own space
    // to the world: the rows of to_local are a rotation's (its columns the world's axes in the room's space).
    float rect[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    bool behind = false;
    for (int c = 0; c < 8 && !behind; ++c) {
      const float l[3] = {(c & 1 ? 1.0f : -1.0f) * (r.half[0] + 0.3f), (c & 2 ? 1.0f : -1.0f) * (r.half[1] + 0.3f),
                          (c & 4 ? 1.0f : -1.0f) * (r.half[2] + 0.3f)};
      float d[3];
      for (int a = 0; a < 3; ++a) d[a] = r.centre[a] + r.to_local[0][a] * l[0] + r.to_local[1][a] * l[1] + r.to_local[2][a] * l[2] - in.eye[a];
      float clip[3];
      for (int row = 0; row < 3; ++row) clip[row] = in.forward[row][0] * d[0] + in.forward[row][1] * d[1] + in.forward[row][2] * d[2];
      if (clip[2] < 0.05f) {
        behind = true;
        break;
      }
      const float u = (clip[0] / clip[2] - in.to_ndc[2]) / in.to_ndc[0], v = (clip[1] / clip[2] - in.to_ndc[3]) / in.to_ndc[1];
      rect[0] = std::min(rect[0], u), rect[1] = std::min(rect[1], v), rect[2] = std::max(rect[2], u), rect[3] = std::max(rect[3], v);
    }
    if (behind) rect[0] = rect[1] = -1.0f, rect[2] = rect[3] = 2.0f;
    if (rect[2] < 0.0f || rect[3] < 0.0f || rect[0] > 1.0f || rect[1] > 1.0f) continue;  // out of view
    near.push_back({d2, i, {rect[0], rect[1], rect[2], rect[3]}});
  }
  if (near.size() > kMaxRooms) {
    std::partial_sort(near.begin(), near.begin() + kMaxRooms, near.end(), [](const Near& a, const Near& b) { return a.d2 < b.d2; });
    near.resize(kMaxRooms);
  }
  uint32_t n = 0;
  if (order) order->clear();
  for (const Near& e : near) {
    const NightRoom& r = in.rooms[e.i];
    if (order) order->push_back(e.i);
    float (*out)[4] = k.rooms + n * kRoomRows;
    for (int a = 0; a < 3; ++a) std::memcpy(out[a], r.to_local[a], sizeof(float) * 4);
    out[3][0] = r.half[0], out[3][1] = r.half[1], out[3][2] = r.half[2];
    out[3][3] = 1.0f + (std::max(r.lift, 1.0f) - 1.0f) * in.room_amount;
    std::memcpy(out[4], e.rect, sizeof(e.rect));
    out[5][0] = r.slope[0], out[5][1] = r.slope[1], out[5][2] = out[5][3] = 0.0f;
    ++n;
  }
  return n;
}

bool Sky::SeaSkyColours(float zenith[3], float horizon[3]) const {
  if (last_fill_.size() != sizeof(SkyConstantBlock)) return false;
  SkyConstantBlock k;
  std::memcpy(&k, last_fill_.data(), sizeof(k));
  const float grey = std::clamp((k.cloud[0] - 0.2f) / 0.6f, 0.0f, 1.0f);
  // (Community Night 1: the sea's far band in the disco's colours, not greyed under the storm's cover.)
  const float g = grey * grey * (3.0f - 2.0f * grey) * (1.0f - std::clamp(k.disco[3], 0.0f, 1.0f));
  for (float* out : {zenith, horizon}) {
    const float* in = out == zenith ? k.zenith : k.horizon;
    const float lum = (0.3f * in[0] + 0.55f * in[1] + 0.15f * in[2]) * 0.9f;
    // (Times 0.62: the palette with the exposure came to about 1.0 at the horizon where the sky drawn there is about
    // 0.64, and the sea's far band shone white, run shore_on4.)
    for (int c = 0; c < 3; ++c) out[c] = (in[c] + (lum - in[c]) * g) * k.view[2] * 0.62f;
  }
  return true;
}

bool Sky::WetCopy(IDeviceContext* context, ITextureView* from, ITexture* to, float count, float show, bool tint,
                  double seconds, bool skin, bool vehicle, bool relief_only) {
  if (!from || !to || !Ready()) return false;
  const TextureDesc& desc = to->GetDesc();
  // A float copy: the wetness over the player's weapon skin (weapon_skin.h), whose arcs are brighter than white; its
  // own pipeline, so the skin keeps its glow under the drops.
  const bool hdr = desc.Format == TEX_FORMAT_RGBA16_FLOAT;
  RefCntAutoPtr<IPipelineState>& pso = hdr ? wet_hdr_pso_ : wet_pso_;
  RefCntAutoPtr<IShaderResourceBinding>& srb = hdr ? wet_hdr_srb_ : wet_srb_;
  if (!pso) {
    SamplerDesc linear;
    linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
    linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "srcTex", linear}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky wet copy";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = hdr ? TEX_FORMAT_RGBA16_FLOAT : TEX_FORMAT_RGBA8_UNORM;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = wet_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
    if (!srb) return false;
  }
  if (!srb || (desc.Format != TEX_FORMAT_RGBA8_UNORM && !hdr)) return false;
  TextureViewDesc first;
  first.ViewType = TEXTURE_VIEW_RENDER_TARGET;
  first.TextureDim = desc.Type;  // (the game's textures are arrays of one layer: the copy is as they are)
  first.MostDetailedMip = 0, first.NumMipLevels = 1;
  first.FirstArraySlice = 0, first.NumArraySlices = 1;
  RefCntAutoPtr<ITextureView> target;
  to->CreateView(first, &target);
  if (!target) return false;
  SkyConstantBlock k{};
  k.view[0] = float(desc.Width), k.view[1] = float(desc.Height), k.view[2] = show, k.view[3] = tint ? (whole_colour_ ? 2.0f : 1.0f) : 0.0f;
  k.rain[2] = count;
  k.rain[3] = skin ? 1.0f : 0.0f;
  k.rain[0] = relief_only ? 2.0f : vehicle ? 1.0f : 0.0f;  // D217 (2: a vehicle's texture that is not its colour)
  k.rain[1] = std::clamp(lens_rain_, 0.0f, 1.0f);  // D217: how hard it rains here (the runs' number)
  // D217: the runs' own clock (the user, 19 Nov 2026: "The droplet runs should be a lot more frequent and faster when
  // directly in the rain, but when under cover, the drying begins and the become less frequent and slower"): it runs at
  // 0.3 to 2.5 times the world's by how wet the surface is (its share of drops: building in the rain, drying under
  // cover), summed as the copies are made, so a change of pace never jumps a run along.
  {
    static double last = -1.0, clock = 0.0;
    // (And by how hard it rains where the eye is, lens_rain_: "Speed and frequency of all droplet runs (including the
    // player camera) should be tied to weather percentage too", 19 Nov 2026: 0.6 to 1.4 times.)
    if (last >= 0.0 && seconds > last && seconds - last < 1.0)
      clock += (seconds - last) * (0.3 + 2.2 * std::clamp(count, 0.0f, 1.0f)) * (0.6 + 0.8 * std::clamp(lens_rain_, 0.0f, 1.0f));
    if (seconds != last) last = seconds;
    k.eye[3] = float(std::fmod(clock, 3600.0));
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "srcTex")) v->Set(from);
  ITextureView* rtv = target;
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(desc.Width);
  viewport.Height = float(desc.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(pso);
  context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  context->GenerateMips(to->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  return true;
}

static double WallSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr double kShoveLength = 1.6;  // D222: a shove's length, seconds

bool Sky::Lens(IDeviceContext* context, ITexture* color, uint32_t width, uint32_t height, bool drops,
               const GlassInputs* glass) {
  if (!color || !width || !height || !Ready()) return false;
  const bool glassy = glass && glass->mask && glass->world_depth && glass->view_depth &&
                      last_fill_.size() == sizeof(SkyConstantBlock);
  if ((!drops || lens_wet() < 0.01f) && sway_ < 0.005f && edge_ < 0.005f && !glassy && !shoving()) return false;
  const bool depthy = glass && glass->world_depth && glass->view_depth;  // D195
  const TextureDesc& desc = color->GetDesc();
  if (!lens_pso_ || lens_format_ != desc.Format) {
    lens_pso_.Release(), lens_srb_.Release();
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    SamplerDesc lin;
    lin.MinFilter = lin.MagFilter = lin.MipFilter = FILTER_TYPE_LINEAR;
    lin.AddressU = lin.AddressV = lin.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "sceneTex", point},
                                       {SHADER_TYPE_PIXEL, "glassTex", point},
                                       {SHADER_TYPE_PIXEL, "worldDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "viewDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "reflectTex", lin}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky lens";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = desc.Format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = lens_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 5;
    device_->CreateGraphicsPipelineState(info, &lens_pso_);
    if (lens_pso_) lens_pso_->CreateShaderResourceBinding(&lens_srb_, true);
    lens_format_ = desc.Format;
    if (!lens_srb_) return false;
  }
  if (!lens_copy_ || lens_copy_->GetDesc().Width != desc.Width || lens_copy_->GetDesc().Height != desc.Height ||
      lens_copy_->GetDesc().Format != desc.Format) {
    lens_copy_.Release();
    TextureDesc copy;
    copy.Name = "NativeXRenderer sky lens, the view behind";
    copy.Type = RESOURCE_DIM_TEX_2D;
    copy.Width = desc.Width, copy.Height = desc.Height;
    copy.Format = desc.Format;
    copy.BindFlags = BIND_SHADER_RESOURCE;
    device_->CreateTexture(copy, nullptr, &lens_copy_);
    if (!lens_copy_) return false;
  }
  ITextureView* target = color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy(color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, lens_copy_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyTexture(copy);
  SkyConstantBlock k{};
  // D191: the view's own constants (its rays, the sea's height, the sky's palette) under the lens's.
  if (glassy) {
    std::memcpy(&k, last_fill_.data(), sizeof(k));
    k.ssr[0] = 1.0f;
    k.ssr[2] = k.view[2];  // the exposure, before the lens takes view.z
    static const float debug = [] {
      const char* v = std::getenv("NXR_GLASS_DEBUG");
      return v && *v >= '1' && *v <= '4' ? float(*v - '0') : 0.0f;
    }();
    k.ssr[3] = debug;
    k.cloud[0] = glass->world_uv[0], k.cloud[1] = glass->world_uv[1];
    k.cloud[2] = glass->view_uv[0], k.cloud[3] = glass->view_uv[1];
    k.drift[0] = k.drift[1] = 0.0f;
  } else {
    k.ssr[0] = 0.0f;
    if (depthy) {  // D195: the depths alone, for the drops on a vehicle's glass
      k.cloud[0] = glass->world_uv[0], k.cloud[1] = glass->world_uv[1];
      k.cloud[2] = glass->view_uv[0], k.cloud[3] = glass->view_uv[1];
    }
  }
  k.ssr[1] = depthy && glass->cockpit ? 1.0f : 0.0f;  // D195
  k.view[0] = float(width), k.view[1] = float(height);
  // D217: the lens's drops on a clock paced by how hard it rains here (0.4 to 2.4 times the world's), summed so a change
  // of pace never jumps them along.
  {
    static double last = -1.0, clock = 0.0;
    if (last >= 0.0 && lens_seconds_ > last && lens_seconds_ - last < 1.0)
      clock += (lens_seconds_ - last) * (0.4 + 2.0 * std::clamp(lens_rain_, 0.0f, 1.0f));
    if (lens_seconds_ != last) last = lens_seconds_;
    k.eye[3] = float(std::fmod(clock, 3600.0));
  }
  k.rain[2] = lens_peak_;
  k.rain[3] = splash_peak_;
  k.view[2] = lens_peak_ > 0.0f ? std::clamp(lens_wet_ / lens_peak_, 0.0f, 1.0f) : 0.0f;
  k.view[3] = splash_peak_ > 0.0f ? std::clamp(splash_wet_ / splash_peak_, 0.0f, 1.0f) : 0.0f;
  if (!drops) k.view[2] = k.view[3] = 0.0f;
  // D193: the storm's shake (the user, 18 Nov 2026: "The screen wobble is incorrect. It should be lightly shaking the
  // player camera when outside and not in a vehicle"; D189's was a slow lean of up to 0.6 degrees): how strong
  // (drift.x), the picture's roll now (drift.y, radians, to about 0.09 degrees) and its offset (drift.zw, to about 0.16%
  // of the view's height: 2 pixels at 1440): a quick jitter of 6 to 18 Hz, in buffets that come and go over a few
  // seconds. On the wall clock, smooth whatever the world's clock does.
  {
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const float buffet = float(0.65 + 0.35 * (0.6 * std::sin(t * 0.43) + 0.4 * std::sin(t * 1.07 + 1.3)));
    const float jx = float(0.5 * std::sin(t * 41.0) + 0.3 * std::sin(t * 67.0 + 1.1) + 0.2 * std::sin(t * 109.0 + 2.3));
    const float jy = float(0.5 * std::sin(t * 37.0 + 0.7) + 0.3 * std::sin(t * 73.0 + 2.9) + 0.2 * std::sin(t * 97.0 + 0.4));
    const float jr = float(0.6 * std::sin(t * 47.0 + 1.9) + 0.4 * std::sin(t * 83.0 + 0.2));
    const float s = sway_ * buffet;
    // drift.x: above 0 while the picture is shaken (D251: no longer a zoom; the edges mirrored instead).
    k.drift[0] = sway_;
    k.misc[3] = edge_;  // D194
    k.drift[1] = s * 0.0016f * jr;
    k.drift[2] = s * 0.0016f * jx;
    k.drift[3] = s * 0.0016f * jy;
    // D222: a close strike's shove: a push of up to 1.1% of the view's height away from it (the picture moved the
    // other way), swinging back at 2 Hz and settling within about a second, a little down and a little turned with
    // it, and the thunder's rumble on it (11 Hz, gone in half a second).
    const double ts = t - shove_start_;
    if (shove_amp_ > 0.0f && ts >= 0.0 && ts < kShoveLength) {
      const float e = float(std::exp(-ts * 3.0)) * float(std::min(1.0, (kShoveLength - ts) / 0.2));
      const float tau = 6.2831853f;
      const float swing = float(std::sin(tau * 2.0 * ts)) * e;
      const float rumble = float(std::sin(tau * 11.0 * ts) * std::exp(-ts * 6.0)) * 0.18f;
      const float a = 0.011f * shove_amp_;
      k.drift[2] += -shove_side_ * a * (swing + rumble);
      k.drift[3] += a * 0.45f * (float(std::sin(tau * 2.0 * ts + 0.6)) * e + rumble);
      k.drift[1] += shove_side_ * 0.007f * shove_amp_ * float(std::sin(tau * 1.6 * ts + 0.3)) * e;
      k.drift[0] += e;
    }
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "sceneTex"))
    v->Set(lens_copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "reflectTex"))
    v->Set(lens_copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    auto set = [&](const char* name, ITextureView* view) {
      if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) {
        if (view) v->Set(view);
      }
    };
    set("glassTex", glassy ? glass->mask : none);
    set("worldDepthTex", depthy ? glass->world_depth : none);
    set("viewDepthTex", depthy ? glass->view_depth : none);
  }
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(width);
  viewport.Height = float(height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(lens_pso_);
  context->CommitShaderResources(lens_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

// The lightning (sky.h): the world's clock in slots (16 s in a storm's first stage down to 5 s in its worst), most
// of them with one flash of one to four strokes, each a sharp light that dies away in a tenth of a second.
namespace {
std::atomic<bool> g_lightning{true};
}
void SetSkyLightning(bool on) { g_lightning.store(on, std::memory_order_relaxed); }
namespace {
std::atomic<bool> g_cloud_shadows{true};  // D214
}  // namespace
void SetCloudShadows(bool on) { g_cloud_shadows.store(on, std::memory_order_relaxed); }
// Community Night 1 (native_x_renderer.h SetDisco): set by the game's sound thread, read by Fill.
namespace {
std::mutex g_disco_mutex;
Disco g_disco;
}  // namespace
void SetSkyDisco(const Disco& disco) {
  std::lock_guard lock(g_disco_mutex);
  g_disco = disco;
}
static Disco SkyDisco() {
  std::lock_guard lock(g_disco_mutex);
  Disco d = g_disco;
  // The player's own "no lightning" (the storm's flashes off): the colours stay, without the beats' light.
  if (!g_lightning.load(std::memory_order_relaxed)) d.pulse = d.bolt = 0.0f;
  // (Never a NaN into the sky's constants: one poisons the clouds' march and the exposure.)
  for (float* v : {&d.amount, &d.theme_amount, &d.show_amount, &d.song_time, &d.pulse, &d.bass, &d.high, &d.bolt, d.color, d.color + 1, d.color + 2, d.color2,
                   d.color2 + 1, d.color2 + 2})
    if (!std::isfinite(*v)) *v = 0.0f;
  return d;
}
Disco DiscoNow() { return SkyDisco(); }
// NXR_DISCO_OFF=<bits> (tests): parts of the disco left out, to find one's cost: 1 the palette, 2 the beats' light in
// the clouds, 4 the bars' bolts, 8 the lightning's colour in the shaders.
static int DiscoOff() {
  static const int off = [] {
    const char* v = std::getenv("NXR_DISCO_OFF");
    const int bits = v ? std::atoi(v) : 0;
    if (bits) REXLOG_INFO("[native_x_renderer] sky: NXR_DISCO_OFF {}: the disco without those parts", bits);
    return bits;
  }();
  return off;
}
// A bar's bolt (Disco::bolt): ahead of the eye, within about 35 degrees of the view's middle, 1.6 to 3 km off, each bar
// somewhere else.
static bool DiscoBolt(const Sky::Inputs& in, const Disco& d, float* x, float* z) {
  if (d.amount <= 0.001f || d.bolt <= 0.0f) return false;
  const float ax = in.inverse[0][2], az = in.inverse[2][2];  // the view's middle, flat (as NXR_BOLT's)
  const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
  const float yaw = std::atan2(ax / al, az / al) + (float((d.bar * 5u) % 7u) / 6.0f - 0.5f) * 1.2f;
  const float far = 1600.0f + 1400.0f * float((d.bar * 3u) % 4u) / 3.0f;
  *x = in.eye[0] + std::sin(yaw) * far, *z = in.eye[2] + std::cos(yaw) * far;
  return true;
}
namespace {
std::atomic<bool> g_storm_sway{true};
}
void SetStormSway(bool on) { g_storm_sway.store(on, std::memory_order_relaxed); }
void SetEyeOnFoot(bool on_foot) { g_eye_on_foot.store(on_foot, std::memory_order_relaxed); }
void SetEyeInWorld(bool in_world) { g_eye_in_world.store(in_world, std::memory_order_relaxed); }
// When a first person weapon was last drawn (DrawPath: a draw with the weapon's own projection): the steady clock's
// count. A soldier on foot who is alive holds something; the camera of his death does not.
std::atomic<int64_t> g_first_person_weapon_at{0};
void NoteFirstPersonWeaponDrawn() {
  g_first_person_weapon_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
namespace {
std::atomic<bool> g_sea_reflection{true};
}
void SetSeaReflection(bool on) { g_sea_reflection.store(on, std::memory_order_relaxed); }
bool SeaReflection() { return g_sea_reflection.load(std::memory_order_relaxed); }
namespace {
std::atomic<bool> g_horizon_haze{true};
}
void SetHorizonHaze(bool on) { g_horizon_haze.store(on, std::memory_order_relaxed); }
bool HorizonHaze() { return g_horizon_haze.load(std::memory_order_relaxed); }

namespace {
// One slot's flash, if it has one: when it starts on the world's clock, its strokes' strengths, where it is.
struct SlotFlash {
  double at = 0.0;
  int strokes = 0;
  float amp[4] = {};
  float angle = 0.0f, far = 0.0f;
  bool bolt = false;   // D192: a bolt to the ground
  uint64_t shape = 0;  // its shape's seed
};
// D208: where the strikes may fall: the hurricane, the middle of the eye's 4 km square (the strikes' offsets are from
// there), and where the players are gathered (the game's, SetPlayerGroups). Set each frame (renderer.cpp).
struct StrikeWorld {
  storm::Storm storm;
  float square[2] = {};
  float groups[16] = {};
  int count = 0;
};
std::mutex g_strike_mutex;
StrikeWorld g_strike;
StrikeWorld StrikeContext() {
  std::lock_guard lock(g_strike_mutex);
  return g_strike;
}

// D232: the strikes by the clouds' mass (renderer.cpp tells): where a storm's gathered cloud is, not its drawn look.
std::atomic<bool> g_strike_by_mass{false};
bool FlashInSlot(int64_t s, double period, float storm, SlotFlash& f) {
  uint64_t state = 0x1943ull ^ (uint64_t(s) * 0x9e3779b97f4a7c15ull);
  if (Uniform(state) > 0.65f + 0.35f * storm) return false;
  f.at = double(s) * period + Uniform(state) * (period - 2.0);
  f.strokes = 1 + int(SplitMix(state) % 4);
  f.angle = Uniform(state) * 6.2831853f;
  // Most strike 1.5 to 10 km off; about one in six within 300 m to 1.5 km (17 Nov 2026, with the storm's sounds: a
  // close strike's crack), the same draw split so the rest of each slot's numbers stay as they were.
  const float u = Uniform(state);
  f.far = u < 0.18f ? 300.0f + u / 0.18f * 1200.0f : 1500.0f + (u - 0.18f) / 0.82f * 8500.0f;
  for (int k = 0; k < f.strokes; ++k) f.amp[k] = 0.45f + 0.55f * Uniform(state);
  // D192: a bolt to the ground (Beachhead's lightning.gd, its ground and close strikes): always within 1.5 km (where
  // the thunder is a close strike's crack), further out to 7 km now and then, more often the worse the storm; the
  // rest stay flashes inside the cloud. Drawn after the slot's other numbers, which stay as they were.
  const float b = Uniform(state);
  f.bolt = f.far < 1500.0f || (f.far < 7000.0f && b < 0.35f + 0.4f * storm);
  f.shape = SplitMix(state);
  // D208: under the hurricane only, and near the players now and then (the user, 19 Nov 2026: "Thunder and lighting
  // only happen directly under the storm itself too", "Lightning bolts should also have a higher chance to strike near
  // a group of players, resulting in the close lightning audio being loud enough to startle the player"). Three in
  // ten go to one of the players' groups, 60 to 400 m from it, as a bolt; the others stay where they were drawn. A
  // strike falls only where the storm is strong: kept with the chance smoothstep(0.45, 0.85, its strength there).
  // Drawn after the slot's other numbers, which stay as they were.
  const StrikeWorld w = StrikeContext();
  if (w.storm.on) {
    float ox = std::sin(f.angle) * f.far, oz = std::cos(f.angle) * f.far;
    const float near_group = Uniform(state);
    const uint64_t pick = SplitMix(state);
    const float ja = Uniform(state) * 6.2831853f, jr = 60.0f + 340.0f * Uniform(state);
    const float keep = Uniform(state);
    if (w.count > 0 && near_group < 0.3f) {
      const int g = int(pick % uint64_t(w.count));
      ox = w.groups[g * 2] + std::sin(ja) * jr - w.square[0];
      oz = w.groups[g * 2 + 1] + std::cos(ja) * jr - w.square[1];
      f.bolt = true;
    }
    else {
      // D213: in the storm itself (a level-sized storm: placed in the 4 km square and kept only under the storm, most
      // strikes were lost): within its rain shield, the same draws.
      float rr = w.storm.radius * std::sqrt(Uniform(state));
      const float ra = Uniform(state) * 6.2831853f;
      // D232: with the clouds' mass, where its tracers come to rest (cloud_mass.cpp: between the eye's wall and the
      // rain shield's edge, more of them far in): the strikes come from the thickest cloud, the wall's. The same draw.
      const bool by_mass = g_strike_by_mass.load(std::memory_order_relaxed);
      if (by_mass) {
        const float wall = std::max(1.25f * w.storm.eye, 0.12f * w.storm.radius);
        const float u01 = rr / std::max(w.storm.radius, 1.0f);
        rr = Lerp(wall, 0.95f * w.storm.radius, std::pow(u01 * u01, 1.4f));
      }
      ox = w.storm.cx + std::sin(ra) * rr - w.square[0];
      oz = w.storm.cz + std::cos(ra) * rr - w.square[1];
    }
    const float here = storm::At(w.storm, w.square[0] + ox, w.square[1] + oz);
    // (With the clouds' mass a strike in the storm is kept: it was put where the cloud is. Near the players: as before.)
    if (!(g_strike_by_mass.load(std::memory_order_relaxed) && !(w.count > 0 && near_group < 0.3f)) &&
        keep > storm::Smooth(0.3f, 0.7f, here))
      return false;
    f.angle = std::atan2(ox, oz);
    f.far = std::max(std::sqrt(ox * ox + oz * oz), 1.0f);
  }
  return true;
}

// D192: a bolt's channel (Beachhead's _build_bolt, _jag): from the cloud base straight down to the sea, jagged by
// halving each piece with a sideways offset (5 halvings: 32 pieces), and a few branches off it that run down and
// out, some splitting once more. Each piece: its two ends (world), its half width (metres), how bright it is.
struct BoltPiece {
  float a[3], b[3];
  float half = 0.0f, bright = 1.0f;
};
constexpr int kBoltPieces = 72;
void Jag(const float a[3], const float b[3], int levels, uint64_t& state, std::vector<std::array<float, 3>>& out) {
  out.assign({{a[0], a[1], a[2]}, {b[0], b[1], b[2]}});
  const float len = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
  float off = len * 0.16f;
  for (int l = 0; l < levels; ++l) {
    std::vector<std::array<float, 3>> next;
    next.reserve(out.size() * 2);
    for (size_t i = 0; i + 1 < out.size(); ++i) {
      const auto& p = out[i];
      const auto& q = out[i + 1];
      float dir[3] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
      const float dl = std::max(std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]), 1e-4f);
      for (float& c : dir) c /= dl;
      float rnd[3] = {Uniform(state) * 2.0f - 1.0f, Uniform(state) * 2.0f - 1.0f, Uniform(state) * 2.0f - 1.0f};
      const float along = rnd[0] * dir[0] + rnd[1] * dir[1] + rnd[2] * dir[2];
      float perp[3] = {rnd[0] - dir[0] * along, rnd[1] - dir[1] * along, rnd[2] - dir[2] * along};
      const float pl = std::max(std::sqrt(perp[0] * perp[0] + perp[1] * perp[1] + perp[2] * perp[2]), 1e-4f);
      const float k = off * (Uniform(state) * 2.0f - 1.0f) / pl;
      next.push_back(p);
      next.push_back({(p[0] + q[0]) * 0.5f + perp[0] * k, (p[1] + q[1]) * 0.5f + perp[1] * k, (p[2] + q[2]) * 0.5f + perp[2] * k});
    }
    next.push_back(out.back());
    out.swap(next);
    off *= 0.55f;
  }
}
// The bolt of a strike `dist` metres off: its foot at `foot` (x, the sea's height, z), its top at the cloud base.
std::vector<BoltPiece> BoltShape(uint64_t seed, const float foot[3], float base, float dist) {
  uint64_t state = seed;
  std::vector<BoltPiece> pieces;
  const float width = 0.45f + dist * 0.0013f;  // (Beachhead's: wider far off, so it stays seen)
  const float ground[3] = {foot[0], foot[1], foot[2]};
  const float top[3] = {foot[0] + (Uniform(state) - 0.5f) * 0.1f * dist, base + 30.0f, foot[2] + (Uniform(state) - 0.5f) * 0.1f * dist};
  auto add = [&](const std::vector<std::array<float, 3>>& pts, float half, float bright, bool taper) {
    const size_t n = pts.size();
    for (size_t i = 0; i + 1 < n && pieces.size() < size_t(kBoltPieces); ++i) {
      BoltPiece p;
      for (int c = 0; c < 3; ++c) p.a[c] = pts[i][c], p.b[c] = pts[i + 1][c];
      const float t = taper ? 1.0f - 0.7f * float(i) / float(n) : 1.0f;
      p.half = half * t, p.bright = bright * t;
      pieces.push_back(p);
    }
  };
  std::vector<std::array<float, 3>> main, branch, twig;
  Jag(top, ground, 5, state, main);
  add(main, width * 0.5f, 1.0f, false);
  const int branches = 3 + int(SplitMix(state) % 3);
  for (int b = 0; b < branches; ++b) {
    const size_t at = size_t(float(main.size()) * (0.08f + 0.67f * Uniform(state)));
    const auto& p = main[std::min(at, main.size() - 1)];
    float rem[3] = {ground[0] - p[0], ground[1] - p[1], ground[2] - p[2]};
    const float rl = std::max(std::sqrt(rem[0] * rem[0] + rem[1] * rem[1] + rem[2] * rem[2]), 1e-3f);
    const float sa = Uniform(state) * 6.2831853f;
    float d[3] = {rem[0] / rl * 0.6f + std::sin(sa) * 0.8f, rem[1] / rl * 0.6f + (Uniform(state) * 0.3f - 0.2f),
                  rem[2] / rl * 0.6f + std::cos(sa) * 0.8f};
    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float len = rl * (0.15f + 0.25f * Uniform(state));
    const float from[3] = {p[0], p[1], p[2]};
    const float to[3] = {p[0] + d[0] / dl * len, p[1] + d[1] / dl * len, p[2] + d[2] / dl * len};
    Jag(from, to, 3, state, branch);
    add(branch, width * 0.5f * 0.45f, 0.6f, true);
    if (Uniform(state) < 0.4f) {
      const auto& q = branch[branch.size() / 2];
      const float qf[3] = {q[0], q[1], q[2]};
      const float qt[3] = {q[0] + (d[0] / dl + std::sin(sa) * 0.5f) * len * 0.5f, q[1] - len * 0.2f,
                           q[2] + (d[2] / dl + std::cos(sa) * 0.5f) * len * 0.5f};
      Jag(qf, qt, 2, state, twig);
      add(twig, width * 0.5f * 0.28f, 0.45f, true);
    }
  }
  return pieces;
}
// D211: lightning inside the clouds (the user's reference of a tropical storm, 19 Nov 2026: bolts branching through
// the clouds): an in-cloud strike's channel crawls along under the cloud base, 1.5 to 4 km, dipping a little, with
// four to six branches forking off sideways and down, some forking once more.
std::vector<BoltPiece> CrawlerShape(uint64_t seed, const float start[3], float dist) {
  uint64_t state = seed ^ 0xc4a71e5ull;
  std::vector<BoltPiece> pieces;
  const float width = (0.4f + dist * 0.0011f) * 1.6f;  // D212: 1.6 times (thin and faint seen across a storm)
  const float a = Uniform(state) * 6.2831853f, len = 1500.0f + 2500.0f * Uniform(state);
  const float end[3] = {start[0] + std::sin(a) * len, start[1] - 60.0f - 140.0f * Uniform(state), start[2] + std::cos(a) * len};
  auto add = [&](const std::vector<std::array<float, 3>>& pts, float half, float bright) {
    const size_t n = pts.size();
    for (size_t i = 0; i + 1 < n && pieces.size() < size_t(kBoltPieces); ++i) {
      BoltPiece q;
      for (int c = 0; c < 3; ++c) q.a[c] = pts[i][c], q.b[c] = pts[i + 1][c];
      const float t = 1.0f - 0.6f * float(i) / float(n);
      q.half = half * t, q.bright = bright * t;
      pieces.push_back(q);
    }
  };
  std::vector<std::array<float, 3>> main, branch, twig;
  Jag(start, end, 5, state, main);
  add(main, width * 0.5f, 0.85f);
  const int branches = 4 + int(SplitMix(state) % 3);
  for (int b = 0; b < branches; ++b) {
    const auto& q = main[std::min(size_t(float(main.size()) * (0.05f + 0.85f * Uniform(state))), main.size() - 1)];
    const float side = (Uniform(state) < 0.5f ? -1.0f : 1.0f) * (0.6f + 0.9f * Uniform(state));
    const float da = a + side, bl = len * (0.15f + 0.3f * Uniform(state));
    const float from[3] = {q[0], q[1], q[2]};
    const float to[3] = {q[0] + std::sin(da) * bl, q[1] - bl * (0.05f + 0.25f * Uniform(state)), q[2] + std::cos(da) * bl};
    Jag(from, to, 3, state, branch);
    add(branch, width * 0.5f * 0.45f, 0.55f);
    if (Uniform(state) < 0.45f) {
      const auto& r = branch[branch.size() / 2];
      const float tf[3] = {r[0], r[1], r[2]};
      const float tt[3] = {r[0] + std::sin(da + side * 0.5f) * bl * 0.4f, r[1] - bl * 0.15f, r[2] + std::cos(da + side * 0.5f) * bl * 0.4f};
      Jag(tf, tt, 2, state, twig);
      add(twig, width * 0.5f * 0.28f, 0.4f);
    }
  }
  return pieces;
}

// How bright the bolt is dt seconds into its flash: each stroke a sharp light (it flickers, as Beachhead's return
// strokes do), and faint between them until the flash is over. 0: no bolt now.
float BoltLight(const SlotFlash& f, double dt) {
  const double end = (f.strokes - 1) * 0.12 + 0.5;
  if (dt < 0.0 || dt > end) return 0.0f;
  float v = 0.0f;
  for (int k = 0; k < f.strokes; ++k) {
    const double since = dt - k * 0.12;
    if (since >= 0.0) v = std::max(v, f.amp[k] * float((1.0 - std::exp(-since * 150.0)) * std::exp(-since * 14.0)));
  }
  return std::max(v, 0.1f * float(1.0 - dt / end));
}
}  // namespace

void SetStrikeWorld(const storm::Storm& storm, float square_x, float square_z) {
  std::lock_guard lock(g_strike_mutex);
  g_strike.storm = storm, g_strike.square[0] = square_x, g_strike.square[1] = square_z;
}
void SetStrikeByMass(bool on) { g_strike_by_mass.store(on, std::memory_order_relaxed); }
void SetStrikeGroups(const float* xz, uint32_t count) {
  std::lock_guard lock(g_strike_mutex);
  g_strike.count = int(std::min<uint32_t>(xz ? count : 0, 8));
  for (int i = 0; i < g_strike.count * 2; ++i) g_strike.groups[i] = xz[i];
}

uint32_t LightningStrikes(double from, double to, float weather, LightningStrike* out, uint32_t max) {
  if (!g_lightning.load(std::memory_order_relaxed) || !out || max == 0 || to <= from) return 0;
  const float storm = Smooth(0.6f, 0.95f, weather);
  if (storm <= 0.0f || to < 0.0) return 0;
  const double period = Lerp(16.0f, 5.0f, storm);
  uint32_t n = 0;
  for (int64_t s = std::max<int64_t>(0, int64_t(from / period) - 1); s <= int64_t(to / period) && n < max; ++s) {
    SlotFlash f;
    if (!FlashInSlot(s, period, storm, f) || f.at <= from || f.at > to) continue;
    LightningStrike& o = out[n++];
    o.at = f.at;
    o.x = std::sin(f.angle) * f.far, o.z = std::cos(f.angle) * f.far;
    o.strokes = f.strokes;
    o.bolt = f.bolt;  // D225
    float sum = 0.0f;
    for (int k = 0; k < f.strokes; ++k) sum += f.amp[k];
    o.strength = std::min(1.0f, sum / 2.0f);
  }
  return n;
}

SkyFlash SkyFlashAt(double seconds, float weather) {
  SkyFlash out;
  if (!g_lightning.load(std::memory_order_relaxed)) return out;
  // NXR_FLASH=1 (a developer's check): one flash held on, 5 km off.
  static const bool held = [] {
    const char* v = std::getenv("NXR_FLASH");
    return v && *v == '1';
  }();
  if (held) return {1.0f, 3500.0f, 3500.0f};
  const float storm = Smooth(0.6f, 0.95f, weather);
  if (storm <= 0.0f || seconds < 0.0) return out;
  const double period = Lerp(16.0f, 5.0f, storm);
  const int64_t slot = int64_t(seconds / period);
  for (int64_t s = slot; s >= slot - 1 && s >= 0; --s) {
    SlotFlash f;
    if (!FlashInSlot(s, period, storm, f)) continue;
    const double dt = seconds - f.at;
    const int strokes = f.strokes;
    const float angle = f.angle, far = f.far;
    float light = 0.0f;
    for (int k = 0; k < strokes; ++k) {
      const float amp = f.amp[k];
      // Each stroke swells in a few hundredths of a second and dies away over half a second, so a flash is one
      // light that swells and fades with a slight flicker. (Strokes that each died within a tenth of a second
      // lit the sky and the fog in sharp separate flashes, and the rain seen against them between the flashes
      // looked held or pulled up, as a wheel's spokes do under a strobe: "Rainfall still looks like it's being
      // pulled-up when lightning flashes", 14 Nov 2026.)
      const double since = dt - k * 0.12;
      if (since >= 0.0 && since < 1.5)
        light += amp * 0.6f * float((1.0 - std::exp(-since * 45.0)) * std::exp(-since * 6.0));
    }
    // D208: a strike far off lights the scene less (a quarter at 9 km), now that strikes are where the storm is.
    light *= 1.0f - 0.75f * Smooth(1500.0f, 9000.0f, far);
    if (light > 0.004f) {
      out.light = light;
      out.x = std::sin(angle) * far, out.z = std::cos(angle) * far;
      return out;
    }
  }
  return out;
}

// The same time of day as Apply's (the sun's elevation and what follows from it), for the game's own light.
SkyLight SkyLightAt(double hour_in, float weather) {
  const float hour = float(std::fmod(std::fmod(hour_in, 24.0) + 24.0, 24.0));
  const float el = 70.0f * std::sin(3.14159265f * (hour - 6.0f) / 12.0f);
  const float day = Smooth(-14.0f, 6.0f, el), direct = Smooth(-3.0f, 6.0f, el);
  const float ext = Lerp(0.5f, 1.0f, Smooth(0.0f, 15.0f, el));
  const float warm = (1.0f - Smooth(4.0f, 28.0f, el)) * Smooth(-9.0f, 0.0f, el);
  const float night = 1.0f - day;
  const Rgb noon{1.0f, 0.96f, 0.9f}, moon{0.62f, 0.75f, 1.0f};
  const Rgb sun = Mix(noon, {1.0f, 0.42f, 0.14f}, warm * 0.9f);
  const Rgb mid_day{0.4f, 0.54f, 0.8f};
  const Rgb mid = Mix(Mix(mid_day, {0.55f, 0.40f, 0.55f}, warm * 0.3f * day), {0.03f, 0.05f, 0.12f}, night);
  const float moon_up = Smooth(0.0f, 0.2f, std::sin(-el * 3.14159265f / 180.0f));
  // The moon's light on the ground against the sun's at noon: far more than the real 1 in 400,000, as a film's night.
  const float moonlight = 0.07f * night * moon_up;
  SkyLight out;
  out.sun_elevation = el;
  out.sun_turn = 15.0f * (hour - 12.0f);
  const float key[3] = {sun.r / noon.r, sun.g / noon.g, sun.b / noon.b}, m[3] = {moon.r, moon.g, moon.b};
  const float sky[3] = {mid.r / mid_day.r, mid.g / mid_day.g, mid.b / mid_day.b};
  for (int i = 0; i < 3; ++i) {
    out.key[i] = key[i] * direct * ext + m[i] * moonlight;
    out.sky[i] = sky[i];
    out.ground[i] = 0.5f * (out.key[i] + out.sky[i]);
  }
  // The painted sky is a picture of a blue afternoon: at dusk it is dimmed and pushed toward the sunset's colours
  // (run dn1: with the sky's light alone it stayed a day's sky over a dusk's ground).
  const float dusk[3] = {1.0f, 0.6f, 0.45f};
  for (int i = 0; i < 3; ++i) out.painted[i] = Lerp(out.sky[i], dusk[i], warm * 0.6f) * Lerp(1.0f, 0.6f, warm);
  // The weather: under an overcast the sun's light goes (a quarter is left), and the sky's turns grey and dimmer.
  const float w = std::clamp(weather, 0.0f, 1.0f);
  if (w > 0.0f) {
    const float sky_grey = (out.sky[0] + out.sky[1] + out.sky[2]) / 3.0f;
    const float painted_grey = (out.painted[0] + out.painted[1] + out.painted[2]) / 3.0f;
    for (int i = 0; i < 3; ++i) {
      out.key[i] *= 1.0f - 0.75f * w;
      out.sky[i] = Lerp(out.sky[i], sky_grey, 0.6f * w) * (1.0f - 0.3f * w);
      out.painted[i] = Lerp(out.painted[i], painted_grey * 0.9f, 0.7f * w) * (1.0f - 0.35f * w);
      out.ground[i] = 0.5f * (out.key[i] + out.sky[i]);
    }
  }
  return out;
}

int TestSkyShaders() {
  return int(CompileGlsl(GlslStage::kVertex, kVS, "sky VS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + storm::kGlsl + kCloudBindings + kCloudShared + kCloudPS), "sky clouds PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kResolvePS), "sky clouds resolve PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kSkyPS), "sky PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kOverPS), "sky clouds over PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kFogShared + kFogClouds + storm::kGlsl + kCloudShared + kShowGlsl + kFogPS), "sky fog PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kFogShared + kSeaPS), "sky sea PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kLensPS), "sky lens PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kWetPS), "sky wet PS").empty());
}

Sky::~Sky() {
  if (noise_thread_.joinable()) noise_thread_.join();
}

bool Sky::Load(IRenderDevice* device) {
  device_ = device;
  vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer sky VS");
  cloud_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + storm::kGlsl + kCloudBindings + kCloudShared + kCloudPS,
                         "NativeXRenderer sky clouds PS");
  resolve_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kResolvePS, "NativeXRenderer sky clouds resolve PS");
  sky_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kSkyPS, "NativeXRenderer sky PS");
  over_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kOverPS, "NativeXRenderer sky clouds over PS");
  fog_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kFogShared + kFogClouds + storm::kGlsl + kCloudShared + kShowGlsl + kFogPS,
                       "NativeXRenderer sky fog PS");
  sea_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kFogShared + kSeaPS, "NativeXRenderer sky sea PS");
  lens_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kLensPS, "NativeXRenderer sky lens PS");
  wet_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kWetPS, "NativeXRenderer sky wet PS");
  BufferDesc constants;
  constants.Name = "NativeXRenderer sky constants";
  constants.Size = sizeof(SkyConstantBlock);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  if (!vs_ || !cloud_ps_ || !resolve_ps_ || !sky_ps_ || !over_ps_ || !fog_ps_ || !sea_ps_ || !lens_ps_ || !wet_ps_ || !constants_) {
    REXLOG_ERROR("[native_x_renderer] sky: its passes could not be set up");
    failed_ = true;
    return false;
  }
  noise_thread_ = std::thread([this] {
    const auto t0 = std::chrono::steady_clock::now();
    shape_mips_.push_back(ShapeVolume(kShapeSize, 1942));
    for (uint32_t size = kShapeSize; size > 4; size /= 2) shape_mips_.push_back(HalveVolume(shape_mips_.back(), size));
    detail_mips_.push_back(DetailVolume(kDetailSize, 1943));
    for (uint32_t size = kDetailSize; size > 4; size /= 2) detail_mips_.push_back(HalveVolume(detail_mips_.back(), size));
    weather_data_ = WeatherMap(kWeatherSize, 1944);
    uint64_t sum[4] = {};
    uint8_t lo[4] = {255, 255, 255, 255}, hi[4] = {};
    const auto& s0 = shape_mips_[0];
    for (size_t i = 0; i < s0.size(); ++i) sum[i & 3] += s0[i], lo[i & 3] = std::min(lo[i & 3], s0[i]), hi[i & 3] = std::max(hi[i & 3], s0[i]);
    const double n = double(s0.size() / 4);
    REXLOG_INFO("[native_x_renderer] sky: the cloud noise made in {:.1f} s; the shape's channels mean {:.0f} {:.0f} {:.0f} "
                "{:.0f}, from {} {} {} {} to {} {} {} {}",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), sum[0] / n, sum[1] / n,
                sum[2] / n, sum[3] / n, lo[0], lo[1], lo[2], lo[3], hi[0], hi[1], hi[2], hi[3]);
    noise_ready_.store(true, std::memory_order_release);
  });
  return true;
}

bool Sky::MakeTextures() {
  if (noise_thread_.joinable()) noise_thread_.join();
  auto volume = [&](const char* name, uint32_t size, const std::vector<std::vector<uint8_t>>& mips,
                    RefCntAutoPtr<ITexture>& out) {
    TextureDesc desc;
    desc.Name = name;
    desc.Type = RESOURCE_DIM_TEX_3D;
    desc.Width = desc.Height = desc.Depth = size;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;
    desc.MipLevels = uint32_t(mips.size());
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    std::vector<TextureSubResData> levels(mips.size());
    for (size_t i = 0; i < mips.size(); ++i) {
      const uint32_t n = size >> i;
      levels[i].pData = mips[i].data();
      levels[i].Stride = uint64_t(n) * 4;
      levels[i].DepthStride = uint64_t(n) * n * 4;
    }
    TextureData data(levels.data(), uint32_t(levels.size()));
    device_->CreateTexture(desc, &data, &out);
  };
  volume("NativeXRenderer sky shape noise", kShapeSize, shape_mips_, shape_);
  volume("NativeXRenderer sky detail noise", kDetailSize, detail_mips_, detail_);
  {
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky weather map";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = desc.Height = kWeatherSize;
    desc.Format = TEX_FORMAT_RG8_UNORM;
    desc.MipLevels = 1;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    TextureSubResData level;
    level.pData = weather_data_.data();
    level.Stride = uint64_t(kWeatherSize) * 2;
    TextureData data(&level, 1);
    device_->CreateTexture(desc, &data, &weather_);
  }
  shape_mips_.clear(), detail_mips_.clear(), weather_data_.clear();
  return shape_ && detail_ && weather_;
}

bool Sky::Ready() {
  if (failed_ || !device_) return false;
  if (!noise_ready_.load(std::memory_order_acquire)) return false;
  if (!textures_made_) {
    textures_made_ = true;
    if (!MakeTextures()) {
      REXLOG_ERROR("[native_x_renderer] sky: the noise textures could not be made");
      failed_ = true;
      return false;
    }
  }
  return true;
}

// The constants every pass shares: the camera, the time of day's sun, moon and colours, the clouds, the fog.
static_assert(kBoltPieces * 2 == 144, "the fog shader's bolt_seg");

// D192: the bolt in its flash now, if a strike has one, laid out in the view's pixels for the fog's pass. NXR_BOLT=<m>
// (a developer's check): a bolt held on that far straight ahead of the camera.
void Sky::FillBolt(const Inputs& in, SkyConstantBlock& k, float weather, float sea, float scale) {
  k.bolt[0] = 0.0f;
  static const float held = [] {
    const char* v = std::getenv("NXR_BOLT");
    return v ? float(std::atof(v)) : 0.0f;
  }();
  float light = 0.0f, x = 0.0f, z = 0.0f;
  uint64_t seed = 0;
  bool crawler = false;  // D211: an in-cloud strike's channel
  // NXR_CRAWLER=<m> (a developer's check, D211): an in-cloud strike's channel held on that far straight ahead.
  static const float held_crawler = [] {
    const char* v = std::getenv("NXR_CRAWLER");
    return v ? float(std::atof(v)) : 0.0f;
  }();
  if (held > 0.0f) {
    const float ax = in.inverse[0][2], az = in.inverse[2][2];  // the view's middle, flat
    const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
    x = in.eye[0] + ax / al * held, z = in.eye[2] + az / al * held;
    light = 1.0f, seed = 0x1943b0170ull;
  } else if (held_crawler > 0.0f) {
    const float ax = in.inverse[0][2], az = in.inverse[2][2];
    const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
    x = in.eye[0] + ax / al * held_crawler, z = in.eye[2] + az / al * held_crawler;
    light = 0.7f, seed = 0x1943c4a7ull, crawler = true;
  } else if (const Disco disco = SkyDisco();
             !(DiscoOff() & 4) && g_lightning.load(std::memory_order_relaxed) && DiscoBolt(in, disco, &x, &z)) {
    // Community Night 1: the bar's bolt, in its colour (the bolt's tint takes the disco's)
    light = disco.bolt * std::clamp(disco.amount, 0.0f, 1.0f), seed = 0xD15C0000ull + disco.bar;
  } else if (g_lightning.load(std::memory_order_relaxed)) {
    const float storm = Smooth(0.6f, 0.95f, weather);
    if (storm <= 0.0f || in.seconds < 0.0) return;
    const double period = Lerp(16.0f, 5.0f, storm);
    const int64_t slot = int64_t(in.seconds / period);
    for (int64_t s = slot; s >= slot - 1 && s >= 0; --s) {
      SlotFlash f;
      if (!FlashInSlot(s, period, storm, f)) continue;
      // D211: a flash inside the clouds within 9 km shows its channel crawling along the cloud base.
      if (!f.bolt && f.far > 9000.0f) continue;
      light = BoltLight(f, in.seconds - f.at) * (f.bolt ? 1.0f : 0.9f);  // (D212: 0.9, 0.7 before)
      if (light <= 0.0f) continue;
      crawler = !f.bolt;
      // Where the sky lights it (Fill's flash, LightningStrikes): the strike's offset from the middle of the eye's
      // 4 km square.
      x = std::round(in.eye[0] / 4000.0f) * 4000.0f + std::sin(f.angle) * f.far;
      z = std::round(in.eye[2] / 4000.0f) * 4000.0f + std::cos(f.angle) * f.far;
      seed = f.shape;
      break;
    }
  }
  if (light <= 0.0f) return;
  // None seen from in or over the clouds (the layer would hide it).
  const float base = k.cloud[2] * scale;
  light *= 1.0f - Smooth(base * 0.85f, base, in.eye[1] - sea);
  if (light <= 0.0f) return;
  const float dist = std::sqrt((x - in.eye[0]) * (x - in.eye[0]) + (z - in.eye[2]) * (z - in.eye[2]));
  const float foot[3] = {x, sea, z};
  const float start[3] = {x, sea + base - 40.0f, z};
  const std::vector<BoltPiece> pieces = crawler ? CrawlerShape(seed, start, dist) : BoltShape(seed, foot, sea + base, dist);
  const float w = float(in.width), h = float(in.height);
  if (w < 1.0f || h < 1.0f || std::abs(in.to_ndc[0]) < 1e-6f || std::abs(in.to_ndc[1]) < 1e-6f) return;
  // The view's pixels a metre across makes 1 m along the view.
  const float* fy = in.forward[1];
  const float per_m = std::sqrt(fy[0] * fy[0] + fy[1] * fy[1] + fy[2] * fy[2]) / std::abs(in.to_ndc[1]) * h;
  auto clip = [&](const float p[3], float c[3]) {
    const float d[3] = {p[0] - in.eye[0], p[1] - in.eye[1], p[2] - in.eye[2]};
    for (int r = 0; r < 3; ++r) c[r] = in.forward[r][0] * d[0] + in.forward[r][1] * d[1] + in.forward[r][2] * d[2];
  };
  float box[4] = {1e9f, 1e9f, -1e9f, -1e9f};
  int n = 0;
  for (const BoltPiece& p : pieces) {
    float ca[3], cb[3];
    clip(p.a, ca), clip(p.b, cb);
    constexpr float kNear = 1.0f;
    if (ca[2] < kNear && cb[2] < kNear) continue;
    if (ca[2] < kNear || cb[2] < kNear) {  // cut at 1 m in front of the eye
      float* behind = ca[2] < kNear ? ca : cb;
      const float* front = ca[2] < kNear ? cb : ca;
      const float t = (kNear - behind[2]) / (front[2] - behind[2]);
      for (int c = 0; c < 3; ++c) behind[c] += (front[c] - behind[c]) * t;
    }
    const float pa[2] = {(ca[0] / ca[2] - in.to_ndc[2]) / in.to_ndc[0] * w, (ca[1] / ca[2] - in.to_ndc[3]) / in.to_ndc[1] * h};
    const float pb[2] = {(cb[0] / cb[2] - in.to_ndc[2]) / in.to_ndc[0] * w, (cb[1] / cb[2] - in.to_ndc[3]) / in.to_ndc[1] * h};
    const float reach = std::max(p.half * 2.6f * per_m / std::min(ca[2], cb[2]), 2.0f) * 3.0f + 2.0f;
    const float lo[2] = {std::min(pa[0], pb[0]) - reach, std::min(pa[1], pb[1]) - reach};
    const float hi[2] = {std::max(pa[0], pb[0]) + reach, std::max(pa[1], pb[1]) + reach};
    if (hi[0] < 0.0f || hi[1] < 0.0f || lo[0] > w || lo[1] > h) continue;  // off the view
    float* seg = k.bolt_seg[2 * n];
    seg[0] = pa[0], seg[1] = pa[1], seg[2] = pb[0], seg[3] = pb[1];
    float* more = k.bolt_seg[2 * n + 1];
    more[0] = ca[2], more[1] = cb[2], more[2] = p.half, more[3] = p.bright;
    box[0] = std::min(box[0], lo[0]), box[1] = std::min(box[1], lo[1]);
    box[2] = std::max(box[2], hi[0]), box[3] = std::max(box[3], hi[1]);
    ++n;
  }
  if (n == 0) return;
  k.bolt[0] = float(n), k.bolt[1] = light, k.bolt[2] = per_m;
  k.bolt_box[0] = std::max(box[0], 0.0f), k.bolt_box[1] = std::max(box[1], 0.0f);
  k.bolt_box[2] = std::min(box[2], w), k.bolt_box[3] = std::min(box[3], h);
  if (seed != said_bolt_) {
    said_bolt_ = seed;
    // (Its place in the world too: to see where the strikes land against the storm's centre and its cloud.)
    REXLOG_INFO("[native_x_renderer] sky: a lightning bolt {:.0f} m off, {} of its {} pieces in view, at {:.0f} {:.0f}", dist, n,
                pieces.size(), x, z);
  }
}

// D222: a close strike shoves the view (the user, 19 Nov 2026: "When lightning strikes close to the player camera, it
// should harshly shake the camera, but not too fast. It should feel like a slight shove against the player model"):
// a bolt within 600 m (full within 120 m), when its thunder gets here (343 m/s). The shove itself is the lens pass's
// (Lens): one strong push away from the strike that swings back and settles in about a second, with the thunder's
// rumble on it. Only with the storm's shake on (native_x_renderer_storm_sway).
bool Sky::shoving() const {
  const double t = WallSeconds() - shove_start_;
  return t > -3.0 && t < kShoveLength && shove_amp_ > 0.0f;
}
void Sky::WatchShove(const Inputs& in) {
  if (!g_lightning.load(std::memory_order_relaxed) || !g_storm_sway.load(std::memory_order_relaxed) || in.seconds < 0.0)
    return;
  const float weather = std::max(in.match_weather, std::clamp(in.weather, 0.0f, 1.0f));  // (as Fill's strikes)
  const float storm = Smooth(0.6f, 0.95f, weather);
  if (storm <= 0.0f) return;
  const double period = Lerp(16.0f, 5.0f, storm);
  const int64_t slot = int64_t(in.seconds / period);
  for (int64_t s = slot; s >= slot - 1 && s >= 0; --s) {
    SlotFlash f;
    if (!FlashInSlot(s, period, storm, f) || !f.bolt) continue;
    const double since = in.seconds - f.at;
    if (since < 0.0 || since > 2.5 || f.at == shove_strike_) continue;
    const float x = std::round(in.eye[0] / 4000.0f) * 4000.0f + std::sin(f.angle) * f.far;
    const float z = std::round(in.eye[2] / 4000.0f) * 4000.0f + std::cos(f.angle) * f.far;
    const float dx = in.eye[0] - x, dz = in.eye[2] - z;
    const float up = sea_known_ ? std::max(0.0f, in.eye[1] - sea_) : 0.0f;
    const float d = std::sqrt(dx * dx + dz * dz + up * up);
    if (d >= 600.0f) continue;
    shove_strike_ = f.at;
    shove_amp_ = 1.0f - Smooth(120.0f, 600.0f, d);
    shove_start_ = WallSeconds() + std::max(0.0, double(d) / 343.0 - since);
    // Away from the strike, across the view (the view's right: the first row of its world-to-clip transform).
    const float rx = in.forward[0][0], rz = in.forward[0][2];
    shove_side_ = dx * rx + dz * rz >= 0.0f ? 1.0f : -1.0f;
    REXLOG_INFO("[native_x_renderer] sky: a strike {:.0f} m off shoves the view ({:.2f}, to the {}) in {:.2f} s", d,
                shove_amp_, shove_side_ > 0.0f ? "right" : "left", shove_start_ - WallSeconds());
    return;
  }
}

void Sky::Fill(const Inputs& in, SkyConstantBlock& k) {
  const float hour = float(std::fmod(std::fmod(in.hour, 24.0) + 24.0, 24.0));
  const float kPi = 3.14159265f;
  const float el = 70.0f * std::sin(kPi * (hour - 6.0f) / 12.0f);  // the sun's elevation, degrees
  const float az = (in.sun_azimuth - 15.0f * (hour - 12.0f)) * kPi / 180.0f;
  const float ce = std::cos(el * kPi / 180.0f);
  const float to_sun[3] = {ce * std::sin(az), std::sin(el * kPi / 180.0f), ce * std::cos(az)};
  const float day = Smooth(-14.0f, 6.0f, el), direct = Smooth(-3.0f, 6.0f, el);
  const float ext = Lerp(0.5f, 1.0f, Smooth(0.0f, 15.0f, el));
  const float warm = (1.0f - Smooth(4.0f, 28.0f, el)) * Smooth(-9.0f, 0.0f, el);
  const float night = 1.0f - day;
  const Rgb kDuskSun{1.0f, 0.42f, 0.14f}, kDuskHaze{0.88f, 0.52f, 0.32f}, kDuskMid{0.55f, 0.40f, 0.55f},
      kDuskZenith{0.12f, 0.16f, 0.35f};
  const Rgb kNightFog{0.04f, 0.06f, 0.125f}, kNightHorizon{0.065f, 0.095f, 0.18f}, kNightMid{0.03f, 0.05f, 0.12f},
      kNightZenith{0.01f, 0.022f, 0.08f};
  // D242: a clear day's horizon a pale sky blue (it was 0.6 0.66 0.76, a grey lavender, its red as its green, darker
  // than the blue over it, and the lowest part of the sky up to 17 degrees grey behind the clouds: "the grey band on
  // the sky box at the horizon", "this greyness behind the clouds", the user, 24 Nov 2026), so the sky goes from pale
  // to deep blue and the sea's far band fades into the sky's own colour rather than a grey wall.
  const Rgb kFog{0.71f, 0.74f, 0.79f}, kHorizon{0.6f, 0.75f, 0.96f}, kMid{0.4f, 0.54f, 0.8f}, kZenith{0.24f, 0.45f, 0.82f};
  const Rgb kMoon{0.62f, 0.75f, 1.0f};
  const Rgb sun_color = Mix({1.0f, 0.96f, 0.9f}, kDuskSun, warm * 0.9f);
  const float moon_up = Smooth(0.0f, 0.2f, -to_sun[1]);
  const float moon_energy = 0.25f * night * moon_up;

  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) k.inv[r][c] = in.inverse[r][c];
  // The eye above the sea: the sea's height as the fog's pass found it (ReadSea), and until then taken as 30 m under
  // the lowest eye seen (a soldier's on a beach).
  if (in.eye[1] != 0.0f) lowest_eye_ = std::min(lowest_eye_, in.eye[1]);
  const float sea = sea_known_ ? sea_ : lowest_eye_ < 1e8f ? lowest_eye_ - 30.0f : in.eye[1] - 30.0f;
  k.eye[0] = in.eye[0], k.eye[2] = in.eye[2];
  k.eye[1] = std::max(in.eye[1] - sea, 2.0f) + in.cloud_lift;
  k.eye[3] = float(std::fmod(in.seconds, 3600.0));
  std::memcpy(k.to_ndc, in.to_ndc, sizeof(k.to_ndc));
  k.view[0] = float(in.width), k.view[1] = float(in.height), k.view[2] = in.exposure, k.view[3] = float(in.debug);
  for (int i = 0; i < 3; ++i) k.sun_dir[i] = to_sun[i], k.moon_dir[i] = -to_sun[i];
  const float weather = std::clamp(in.weather, 0.0f, 1.0f);
  k.sun_dir[3] = direct * ext * (1.0f - 0.75f * weather);
  StoreLinear(k.sun_color, sun_color, night);
  k.moon_dir[3] = 0.12f;  // the cirrus's cover (Beachhead's 0.25 streaked the whole sky: run sky10)
  // D211: the hurricane's outflow: the cirrus thickens as it comes (to 0.4 of the sky); altocumulus in patches,
  // more under a greyer sky, dimmer as the weather closes in.
  k.moon_dir[3] += 0.28f * Smooth(0.25f, 0.7f, in.match_weather);
  k.layers[0] = 0.22f + 0.3f * Smooth(0.1f, 0.6f, in.weather_outside), k.layers[1] = 1.0f - 0.35f * weather;
  k.layers[2] = g_cloud_shadows.load(std::memory_order_relaxed) ? 1.0f : 0.0f;  // D214: the clouds' shadows
  k.layers[3] = weather;  // D217: the weather here, for the clouds' shadows under an overcast
  for (int i = 0; i < 4; ++i) k.storm_c[i] = in.storm_cloud && in.storm_conv ? in.storm_c[i] : 0.0f;  // D229
  {  // D234
    const int n = std::clamp(in.wake_count, 0, Sky::Inputs::kWakeSegments);
    for (int i = 0; i < n; ++i)
      for (int c = 0; c < 4; ++c) k.wake_seg[i * 2][c] = in.wake[i][c], k.wake_seg[i * 2 + 1][c] = in.wake[i][4 + c];
    k.wake_n[0] = float(n);
    static const bool wake_debug = [] {
      const char* v = std::getenv("NXR_WAKE_DEBUG");
      return v && *v == '1';
    }();
    k.wake_n[1] = wake_debug ? 1.0f : 0.0f;
  }
  if (in.cloud_mass && in.cloud_mass_size > 0.0f)  // D232
    k.mass_w[0] = in.cloud_mass_origin[0], k.mass_w[1] = in.cloud_mass_origin[1], k.mass_w[2] = 1.0f / in.cloud_mass_size,
    k.mass_w[3] = 1.0f;
  k.mass_b[0] = Smooth(0.45f, 0.9f, std::max(in.match_weather, weather));
  if (in.terrain && in.terrain_size > 0.0f) {  // D231
    std::memcpy(k.terr_scale, in.terrain_scale, sizeof(k.terr_scale));
    std::memcpy(k.terr_offset, in.terrain_offset, sizeof(k.terr_offset));
    std::memcpy(k.terr_uv, in.terrain_uv, sizeof(k.terr_uv));
    k.terr[0] = in.terrain_size, k.terr[1] = in.terrain_decode, k.terr[2] = 1.0f;
  }
  if (in.ground && in.ground_size > 0.0f)  // D231
    k.ground_w[0] = in.ground_origin[0], k.ground_w[1] = in.ground_origin[1], k.ground_w[2] = 1.0f / in.ground_size, k.ground_w[3] = 1.0f;
  StoreLinear(k.moon_color, kMoon, 0.0f);
  StoreLinear(k.moon_light, kMoon, 0.0f);
  for (int i = 0; i < 3; ++i) k.moon_light[i] *= moon_energy * 0.3f;
  // Under the weather the sky's colours go grey (their own brightness, a little less).
  auto grey = [weather](const Rgb& c) {
    const float l = (c.r + c.g + c.b) / 3.0f * 0.85f;
    return Mix(c, Rgb{l, l, l * 1.04f}, 0.75f * weather);
  };
  StoreLinear(k.fog, grey(Mix(Mix(kFog, kDuskHaze, warm * 0.5f * day), kNightFog, night)), 0.0f);
  StoreLinear(k.horizon, grey(Mix(Mix(kHorizon, kDuskHaze, warm * 0.55f * day), kNightHorizon, night)), 0.0f);
  StoreLinear(k.mid, grey(Mix(Mix(kMid, kDuskMid, warm * 0.3f * day), kNightMid, night)), 0.0f);
  StoreLinear(k.zenith, grey(Mix(Mix(kZenith, kDuskZenith, warm * 0.3f * day), kNightZenith, night)), 0.0f);
  // Community Night 1: the sky's palette in the beat's colours (the low sky and the fog the beat's, the top the
  // second), as bright as it was and brighter on the beat. The fog's colour is the distance fog's, the ground fog's
  // (its light is the haze's), the storm's mist's and the clouds' light from below; the palette lights the clouds.
  const Disco disco = SkyDisco();
  const float disco_on = std::clamp(disco.amount, 0.0f, 1.0f);
  // Community Night 1's Iwo Jima, the neon80s theme (TekRantGaming, 3 Dec 2026: "80s retro Far Cry Blood Dragon kind
  // of mood with the neon colours, you know, the purple ... the fog colour, the ambient colours, like everything"):
  // the night's palette in neon, glowing over a night's own darkness: a hot pink horizon, a purple haze and fog, the
  // sky violet to a deep indigo top, and a pinker moon. The beats' disco (a storm song's) over it.
  const float theme_on = disco.theme == 1 ? std::clamp(disco.theme_amount, 0.0f, 1.0f) : 0.0f;
  if (theme_on > 0.001f) {
    auto neon = [&](float* c, const float* col, float floor, float times) {
      const float l = std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], floor) * times;
      const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
      for (int i = 0; i < 3; ++i) c[i] = Lerp(c[i], col[i] / own * l, theme_on);
    };
    // (Softer and brighter so they do not grey: TekRantGaming on run cn1_t14, "a little too dark and too intense";
    // the fog a quarter toward white, the sky's horizon, middle and top an eighth (run cn1_t16: a quarter made the
    // clear sky a brownish maroon).)
    static constexpr float kHorizon[3] = {1.0f, 0.19f, 0.6f}, kFogNeon[3] = {0.663f, 0.28f, 0.812f},
                           kMidNeon[3] = {0.49f, 0.14f, 0.91f}, kTop[3] = {0.23f, 0.14f, 0.52f},
                           kMoonNeon[3] = {1.0f, 0.65f, 1.0f};
    neon(k.horizon, kHorizon, 0.014f, 2.9f);
    neon(k.fog, kFogNeon, 0.013f, 2.8f);
    neon(k.mid, kMidNeon, 0.010f, 2.4f);
    neon(k.zenith, kTop, 0.005f, 1.9f);
    for (int i = 0; i < 3; ++i) {
      k.moon_color[i] = Lerp(k.moon_color[i], k.moon_color[i] * kMoonNeon[i], theme_on);
      k.moon_light[i] = Lerp(k.moon_light[i], k.moon_light[i] * kMoonNeon[i], theme_on);  // (its light on the clouds)
    }
  }
  if (disco_on > 0.001f && !(DiscoOff() & 1)) {
    // Each colour as bright as the sky there was (a little more, more on the beat): a blue's or a magenta's own
    // darkness made up for by half (by its square root), so they show as strongly as a yellow without a blue's
    // fourteen times (run cn1_t8: the blues and purples a muddy wash).
    // On the neon80s map the beats colour its neon sky, not replace it (run cn1_t13: a cyan beat made the whole sky
    // cyan, a blue one a plain night's navy): the horizon keeps most of its hot pink, the top most of its indigo.
    auto tint = [&](float* c, const float* col, float lift, float themed) {
      const float l = std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], 0.006f) * (1.8f + lift);
      const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
      const float w = Lerp(0.95f, themed, theme_on) * disco_on;
      for (int i = 0; i < 3; ++i) c[i] = Lerp(c[i], col[i] / own * l, w);
    };
    float both[3];
    for (int i = 0; i < 3; ++i) both[i] = 0.5f * (disco.color[i] + disco.color2[i]);
    tint(k.fog, disco.color, 3.0f * disco.pulse + 1.0f * disco.bass, 0.6f);
    tint(k.horizon, disco.color, 3.5f * disco.pulse + 1.0f * disco.bass, 0.45f);
    tint(k.mid, both, 2.5f * disco.pulse + 0.5f * disco.bass, 0.6f);
    tint(k.zenith, disco.color2, 2.0f * disco.pulse + 0.5f * disco.high, 0.5f);
  }
  // Fair weather: cumulus from 1500 m, 1800 m deep at the most; a light wind carries them.
  // The weather brings more cloud (toward a whole cover) and denser.
  // D208: the weather outside the hurricane; the clouds' shader adds the hurricane's own where it is.
  const float outside = std::clamp(in.storm_b[2] > 0.5f ? in.weather_outside : weather, 0.0f, 1.0f);
  k.cloud[0] = std::clamp(Lerp(in.coverage, 1.0f, 0.85f * outside), 0.0f, 1.0f);
  for (int i = 0; i < 4; ++i) k.storm_a[i] = in.storm_a[i], k.storm_b[i] = in.storm_b[i];
  {  // (D217, a check: what the sky's passes get of the storm, every 10 s)
    static auto said = std::chrono::steady_clock::time_point{};
    if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
      said = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] sky: the storm as the sky gets it: a {:.0f} {:.0f} {:.0f} {:.0f}, b {:.2f} {:.2f} {:.0f} "
                  "{:.2f}; the weather here {:.2f}, outside {:.2f}, the cover {:.2f}, the eye {:.0f} {:.0f} {:.0f}, scale {:.2f}",
                  in.storm_a[0], in.storm_a[1], in.storm_a[2], in.storm_a[3], in.storm_b[0], in.storm_b[1], in.storm_b[2],
                  in.storm_b[3], in.weather, in.weather_outside, k.cloud[0], in.eye[0], in.eye[1], in.eye[2], k.misc[2]);
    }
  }
  // Taller and fuller (the user, 16 Nov 2026: "more vertically dense. Right now they look thin and whispy"): the
  // layer 2800 m deep in its own scale (was 1800) and its clouds of a taller kind (0.62, was 0.5).
  k.cloud[1] = 0.62f, k.cloud[2] = 1500.0f, k.cloud[3] = 2800.0f;
  // In the world the layer is smaller by this (sky.h: the planes reach it), its base at the height set.
  const float scale = std::clamp(in.cloud_height, 100.0f, 3000.0f) / k.cloud[2];
  k.misc[2] = scale;
  k.drift[0] = float(std::fmod(in.seconds * 6.0, 50400.0)), k.drift[1] = float(std::fmod(in.seconds * 3.0, 50400.0));
  cloud_drift_[0] = k.drift[0], cloud_drift_[1] = k.drift[1], cloud_scale_ = scale, cloud_known_ = true;  // D229
  // How the clouds form and change: Beachhead's forming clock (atmosphere_view.gd's _evolve: 1 a second at its
  // 100% cloud generation speed), kept by the renderer at the rate set (renderer.cpp, World).
  k.drift[2] = float(std::fmod(in.evolve, 1000.0)), k.drift[3] = 1.0f + 0.8f * outside;
  cloud_coverage_ = k.cloud[0], cloud_evolve_ = k.drift[2];  // D234

  // The fog. The distance fog's setting squared, to a sight of about 1 km at its most; the storm's mist adds to it
  // and brings a low layer of its own. The ground fog: to 28 m over the sea, a sight of about 60 m in its patches
  // at its most.
  const float mist = Smooth(0.45f, 1.0f, weather);
  const float fog = std::clamp(in.fog, 0.0f, 1.0f), ground = std::clamp(in.ground_fog, 0.0f, 1.0f);
  k.eye_world[0] = in.eye[0], k.eye_world[1] = in.eye[1], k.eye_world[2] = in.eye[2], k.eye_world[3] = sea;
  // (The mist stays low, 300 m: thicker or higher it hid the storm's clouds whole, run fog6.)
  k.fog_a[0] = fog * fog * 0.0035f + mist * 0.0006f;
  k.fog_a[1] = Lerp(500.0f, 300.0f, mist * (1.0f - fog));
  // D194: the storm's mist (the user, 18 Nov 2026: "low but thick Ground fog should be all over the map being kicked
  // up by that 100% storm weather"): from 75% of the weather, the ground fog thicker (to a sight of about 60 m in it
  // at the eye's height), lower (to 12 m) and everywhere (the shader fills its patches in and lays it on the ground).
  const float gale = Smooth(0.75f, 1.0f, weather);
  k.gale[0] = gale;
  // D231: the ground fog is the surface fog now (the sheet in the shader), no longer a share of this layer, which
  // is the storm's mist alone. The sheet: as deep as set (shin high: half a metre), seen straight down through it
  // hiding by 3 times the setting's square whatever its depth (thick at its most), and as sparse as set (from
  // everywhere to a few small patches: the level of its noise, which is 0.5 on average, where its patches begin).
  k.fog_a[2] = mist * 0.0035f + gale * 0.022f;
  k.fog_a[3] = Lerp(Lerp(28.0f, 60.0f, mist), 12.0f, gale);
  if (ground > 0.001f) {
    const float deep = std::clamp(in.ground_fog_height, 0.2f, 5.0f);
    // (Its density: thin enough for the billows to show, sky.cpp's shader.)
    k.surf[0] = 3.2f * ground * ground / deep, k.surf[1] = deep;
    k.surf_b[0] = std::clamp(in.ground_fog_reach, 1.0f, 500.0f);
    k.surf[2] = Lerp(0.05f, 0.72f, std::clamp(in.ground_fog_sparse, 0.0f, 1.0f)), k.surf[3] = 1.0f;
  }
  k.fog_b[0] = in.depth_near;
  k.fog_b[1] = Smooth(0.45f, 0.9f, weather);
  k.fog_b[2] = sea_known_ ? 1.0f : 0.0f;
  // The rain here: from a little over half the weather; none over the clouds it falls from.
  // (D212: the eye's height over the sea, as the cloud base is set: the user, 19 Nov 2026: "rain also shouldn't show
  // when the camera is above the clouds". Taken over the world's 0 before, which on Guadalcanal, its sea at 173 m,
  // put the fade 173 m low.)
  k.fog_b[3] = Smooth(0.55f, 0.95f, weather) *
               (1.0f - Smooth(k.cloud[2] * scale, (k.cloud[2] + 0.3f * k.cloud[3]) * scale, k.eye[1] - sea));
  // The rain's lean: the wind's setting, to 35 degrees at its most. Its cover.
  // A strong storm drives it far harder (the user, 17 Nov 2026: "Wind setting should also drastically affect rain
  // slant at 100% storm strength"): from 80% of the weather the lean grows to 2.1 (65 degrees) at full wind.
  k.rain[0] = std::clamp(in.wind, 0.0f, 1.0f) * (0.7f + 1.4f * Smooth(0.8f, 1.0f, weather));
  k.rain[1] = in.cover ? 1.0f : 0.0f;
  k.ssr[0] = SeaReflection() ? 1.0f : 0.0f;
  k.ssr[1] = std::clamp(in.wind, 0.0f, 1.0f);
  k.ssr[2] = sea_mask ? (sea_after ? 2.0f : 1.0f) : 0.0f;
  static const bool sea_debug = [] {
    const char* v = std::getenv("NXR_SEA_DEBUG");
    return v && *v == '1';
  }();
  if (sea_debug) k.ssr[2] += 10.0f;
  k.ssr[3] = sea_mask_uv[0];
  std::memcpy(k.cover_m, in.cover_m, sizeof(k.cover_m));
  // The lightning, in the middle of the cloud layer.
  const SkyFlash flash = SkyFlashAt(in.seconds, std::max(in.match_weather, weather));  // D208
  k.flash[0] = std::round(in.eye[0] / 4000.0f) * 4000.0f + flash.x;
  k.flash[1] = (k.cloud[2] + 0.45f * k.cloud[3]) * scale;
  k.flash[2] = std::round(in.eye[2] / 4000.0f) * 4000.0f + flash.z;
  k.flash[3] = flash.light;
  // Community Night 1: a light in the clouds on each beat, in its colour, each beat in another part of the sky round
  // the eye (the golden angle on, 1.2 to 2.1 km off), unless the storm's own lightning is brighter.
  float disco_x, disco_z;
  if (disco_on > 0.001f && !(DiscoOff() & 4) && DiscoBolt(in, disco, &disco_x, &disco_z) && 0.8f * disco.bolt * disco_on > k.flash[3]) {
    k.flash[0] = disco_x, k.flash[2] = disco_z, k.flash[3] = 0.8f * disco.bolt * disco_on;  // the bar's bolt lights its cloud
  }
  if (disco_on > 0.001f) {
    const float light = (DiscoOff() & 2) ? 0.0f : 0.6f * disco.pulse * disco_on;
    if (light > k.flash[3]) {
      const float angle = float(disco.beat % 1000u) * 2.39996f;
      const float far = 1200.0f + 900.0f * float((disco.beat * 7u) % 5u) / 4.0f;
      k.flash[0] = in.eye[0] + std::sin(angle) * far;
      k.flash[2] = in.eye[2] + std::cos(angle) * far;
      k.flash[3] = light;
    }
    // (On the neon80s map the storm's clouds, the sea and the far scene keep a third of its purple under the beat.)
    static constexpr float kThemePurple[3] = {0.775f, 0.287f, 1.0f};
    for (int i = 0; i < 3; ++i) k.disco[i] = Lerp(disco.color[i], kThemePurple[i], 0.35f * theme_on);
    k.disco[3] = (DiscoOff() & 8) ? 0.0f : disco_on;
    k.disco_b[0] = disco.pulse, k.disco_b[1] = disco.bass, k.disco_b[2] = disco.high;
  }
  // (The neon80s theme without the beats: its clouds' dark, the lightning, the sea and the far scene in its purple.)
  if (theme_on > 0.001f && k.disco[3] < 0.8f * theme_on) {
    static constexpr float kNeonPurple[3] = {0.775f, 0.287f, 1.0f};
    for (int i = 0; i < 3; ++i) k.disco[i] = Lerp(kNeonPurple[i], k.disco[i], k.disco[3] / (0.8f * theme_on));
    k.disco[3] = 0.8f * theme_on;
  }
  // Wake Island's show (Disco::show; kShowGlsl draws it): its look, the level's middle, the beat's colours (each as
  // bright as a white: a blue's darkness made up for). The club's songs (2, 3): the ground in a club's smoke, deeper,
  // everywhere and over higher ground than the ground fog's own, coloured by the shader to the beat.
  {
    const float amount = disco.show ? std::clamp(disco.show_amount, 0.0f, 1.0f) : 0.0f;
    k.show_a[0] = amount > 0.001f ? float(std::min(disco.show, 3u)) : 0.0f;
    // Its clock (TekRantGaming, 4 Dec 2026: the lights "play their animation, then snap back into their position and
    // replay the animation ... better if the animation was a continuous loop"): the song's time moved the lights, so
    // a song played again (the storm's loops) or the next one put every light back where it began. The show's own
    // clock goes on by the song's steps forward and never back: a song from its start carries on from where the
    // lights are.
    static double show_clock = 0.0;
    static float last_song_time = 0.0f;
    if (const float st = std::isfinite(disco.song_time) ? disco.song_time : 0.0f; st != last_song_time) {
      if (const float step = st - last_song_time; step > 0.0f && step < 0.5f) show_clock += step;
      else if (step < -0.5f && amount > 0.001f)
        REXLOG_INFO("[native_x_renderer] sky: Wake Island's show: the song went back from {:.1f} s to {:.1f} s; the "
                    "lights carry on at {:.1f} s of the show's clock", last_song_time, st, show_clock);
      last_song_time = st;
    }
    k.show_a[1] = amount, k.show_a[2] = float(show_clock), k.show_a[3] = disco.pulse;
    k.show_b[0] = in.map_area[0], k.show_b[1] = sea, k.show_b[2] = in.map_area[1], k.show_b[3] = in.map_area[2];
    auto bright = [](float* out, const float* c) {
      const float l = std::sqrt(std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], 0.04f));
      for (int i = 0; i < 3; ++i) out[i] = std::min(c[i] / l, 3.0f);
    };
    bright(k.show_c, disco.color), bright(k.show_d, disco.color2);
    k.show_c[3] = disco.bass, k.show_d[3] = float(disco.song_beat);
    static uint32_t said_show = 0;
    if (amount > 0.001f && disco.show != said_show) {
      said_show = disco.show;
      REXLOG_INFO("[native_x_renderer] sky: Wake Island's show, look {}: the level's middle {:.0f} {:.0f}, its reach {:.0f} m, "
                  "the sea {:.1f}; the eye {:.0f} {:.0f} {:.0f}", disco.show, in.map_area[0], in.map_area[1],
                  in.map_area[2], sea, in.eye[0], in.eye[1], in.eye[2]);
    }
    if (disco.show >= 2 && amount > 0.001f) {
      // (run show2: 0.8 and 1.6 m deep hid the level under a white blanket)
      const float g = std::max(ground, 0.5f * amount);
      const float deep = std::max(std::clamp(in.ground_fog_height, 0.2f, 5.0f), Lerp(0.5f, 1.0f, amount));
      const float sparse = k.surf[3] > 0.5f ? k.surf[2] : 0.72f;
      k.surf[0] = 3.2f * g * g / deep, k.surf[1] = deep;
      k.surf_b[0] = std::max(std::clamp(in.ground_fog_reach, 1.0f, 500.0f), 60.0f * amount);
      k.surf[2] = Lerp(sparse, 0.42f, amount), k.surf[3] = 1.0f;
    }
  }
  FillBolt(in, k, std::max(in.match_weather, weather), sea, scale);  // D208
  last_fill_.assign(reinterpret_cast<const uint8_t*>(&k), reinterpret_cast<const uint8_t*>(&k) + sizeof(k));
  if (!said_) {
    said_ = true;
    REXLOG_INFO("[native_x_renderer] sky: the view {}x{}; {:.1f} h: the sun {:.0f} degrees up, night {:.2f}; the eye at "
                "{:.0f}, {:.0f}, {:.0f}",
                in.width, in.height, hour, el, night, in.eye[0], in.eye[1], in.eye[2]);
  }
}

// D221: the world jumped to a new round (renderer SnapWorld): the lens, what is held and the storm's sway and blurred
// edges dry at once, and the clouds' frames start again (their blend would show the last round's clouds for a moment).
void Sky::DryForNewRound(const Inputs& in) {
  if (in.world_snaps == world_snaps_) return;
  world_snaps_ = in.world_snaps;
  lens_wet_ = lens_peak_ = splash_wet_ = splash_peak_ = weapon_wet_ = weapon_peak_ = 0.0f;
  sway_ = edge_ = 0.0f;
  history_valid_ = false;
}

bool Sky::FogWanted(const Inputs& in) {
  return in.fog > 0.001f || in.ground_fog > 0.001f || in.weather > 0.45f || in.debug == 4 || in.debug == 5 || in.debug == 6 ||
         SeaReflection() || HorizonHaze();  // D238: the haze is there with no fog set too
}

// The sea's height from the small target's copy (made a few frames ago): the view's lowest heights; where the lowest
// of them lie flat (the 5th and the 20th of a hundred within a metre), that is the sea, or a deck or an airfield
// with no sea in sight. The lowest such seen in the last minutes is taken.
void Sky::ReadSea(IDeviceContext* context) {
  MappedTextureSubresource mapped;
  context->MapTextureSubresource(sea_staging_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
  static int said = 0;
  if (!mapped.pData) {
    if (said++ < 3) REXLOG_INFO("[native_x_renderer] sky: the sea's heights could not be read");
    return;
  }
  std::vector<float> seen;
  for (uint32_t y = 0; y < 18; ++y) {
    const float* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData) + y * mapped.Stride);
    if (y == 16) {  // (rain2) the rooms' roofs: 5e8 + (known x 8 + covered) x 1024
      std::vector<RoomRoof> roofs;
      for (uint32_t x = 0; x < room_probe_.size() && x < 32; ++x) {
        if (!(row[x] >= 4.9e8f && row[x] < 6e8f)) continue;
        const int code = int(std::lround((double(row[x]) - 5e8) / 1024.0));
        RoomRoof r = room_probe_[x];
        r.known = code / 8, r.covered = code % 8;
        roofs.push_back(r);
      }
      room_roofs_.swap(roofs);
      ++room_roofs_seq_;
      continue;
    }
    if (y == 17 && row[31] > 1.5e9f) {
      eye_open_ = row[31] < 2.5e9f;
      NoteEyeCovered(!eye_open_);  // (the weather's sounds: rain muffled under cover)
    }
    for (uint32_t x = 0; x < 32; ++x)
      if (std::isfinite(row[x]) && row[x] < 1e8f) seen.push_back(row[x]);
  }
  context->UnmapTextureSubresource(sea_staging_, 0, 0);
  // D242: the level's own water height (its water mesh, read when the level loads) when it is known: the lowest flat
  // ground in sight was the sea only where the sea is in sight (Wake Island's flag C: 233.4 m, the airfield, for a sea
  // at 213.7), and on Iwo Jima 4.4 m for the game's water drawn at 5.3, which kept the horizon's fade off the sea.
  if (const double water = REXCVAR_GET(native_grass_water_level); water > -10000.0) {
    if (!sea_known_ || std::abs(float(water) - sea_) > 0.01f)
      REXLOG_INFO("[native_x_renderer] sky: the sea's height is the level's water, {:.2f} m (D242)", water);
    sea_ = float(water), sea_known_ = true;
    return;
  }
  std::sort(seen.begin(), seen.end());
  if (seen.size() < 40) return;
  const float low = seen[seen.size() / 20], more = seen[seen.size() / 5];
  if (more - low > 1.0f) return;
  sea_seen_.push_back(low);
  if (sea_seen_.size() > 240) sea_seen_.pop_front();
  const float sea = *std::min_element(sea_seen_.begin(), sea_seen_.end());
  if (!sea_known_ || std::abs(sea - sea_) > 0.5f)
    REXLOG_INFO("[native_x_renderer] sky: the sea's height taken as {:.1f} (the lowest flat ground in sight now {:.1f})", sea, low);
  sea_ = sea, sea_known_ = true;
}

// NXR_RAIN_TRACE=1 (tests; 0.4.8.6 rain2): how the rain's streaks move, worked out each fog pass from the very
// constants kFogPS gets, three ways at once: now (rain2), as 0.4.8.6-test2 made them and as before 0.4.8.6 (the
// NXR_RAIN_OLD ways; only the one chosen is drawn). Over a grid of 24 x 14 places on the view, for each cylinder and
// for the slowest and fastest columns (their speed and spacing), the bit of rain seen there in the last pass is found
// again in this one (its column and its place in it: the drop and how far along it) and its move is measured: on the
// view (radians, and pixels at this view's scale) against straight down there (where a point falling straight down
// would go on the view), and in the world (m/s). Each counted by how much it shows (as kFogPS fades it; depth is not
// known here, so drops behind what is drawn count too: the worst case). A line a second for each way: the share of
// what shows that went UP the picture (more than 6 degrees over level), went sideways, or all but stood (under a
// quarter of its own fall's speed on the view), the slowest fall down the picture of what shows well (px/s), the
// fastest drops in the world, the lean and the rain here; the first passes with streaks going up logged as they come.
struct RainTraceInputs {
  double target, lean, turn;  // the weather's lean (radians), the lean drawn now (rain2), its turn (rad/s)
  double clock, clock64;      // the rain's clock (seconds, wrapped at 3600) and in 64ths (wrapped at 64)
  double step;                // the clock's step this pass
  int way;                    // the way drawn (NXR_RAIN_OLD)
  bool cut;                   // the camera jumped this pass (a respawn, a seat's view): the picture is new, not counted
};
namespace rain_trace {
struct V3 {
  double x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline V3 Unit(V3 a) {
  const double l = Len(a);
  return l > 1e-12 ? a * (1.0 / l) : V3{};
}
inline double SmoothD(double a, double b, double x) {
  const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}
inline double Fract(double x) { return x - std::floor(x); }
// One way's field of streaks at one pass: what kFogPS's streak code has for it.
struct Field {
  V3 axis, e1, e2;
  double clock = 0;      // test2: seconds; old: the world's seconds; rain2: 64ths
  double eye_along = 0;  // old: the eye's place along the axis
  double amount = 0, heavy = 0;
  bool rain2 = false;
};
Field Make(int way, double lean_tan, double clock, const float* eye_world, double amount, double lean_way = 1.0) {
  Field f;
  const double n6 = 6.0 / std::sqrt(45.0) * lean_way, n3 = 3.0 / std::sqrt(45.0) * lean_way;
  f.axis = Unit(V3{-n6 * lean_tan, 1.0, -n3 * lean_tan});
  f.rain2 = way == 0;
  f.e1 = f.rain2 ? Unit(V3{3.0, 0.0, -6.0}) : Unit(Cross(f.axis, V3{0.0, 0.0, 1.0}));
  f.e2 = Cross(f.axis, f.e1);
  f.clock = clock;
  f.eye_along = way == 1 ? Dot(V3{eye_world[0], eye_world[1], eye_world[2]}, f.axis) : 0.0;
  f.amount = amount, f.heavy = SmoothD(0.75, 1.0, amount);
  return f;
}
double PerM(const Field& f, int i) { return 14.0 / (1.0 + 0.7 * i) * (f.rain2 ? 1.8 : 1.0 + 0.8 * f.heavy); }
double Period(const Field& f, double h2) { return (1.2 + 1.3 * h2) * (f.rain2 ? 0.65 : 1.0 - 0.35 * f.heavy); }
// A drop's label (along its column) for a place y along the axis.
double Label(const Field& f, double y, double s, double period, double h3) {
  if (f.rain2) return y / period + std::floor(s / period * 64.0 + 0.5) * f.clock + h3 * 10.0;
  return (y + f.eye_along + f.clock * s) / period + h3 * 10.0;
}
double PlaceOf(const Field& f, double label, double s, double period, double h3) {
  if (f.rain2) return (label - h3 * 10.0 - std::floor(s / period * 64.0 + 0.5) * f.clock) * period;
  return (label - h3 * 10.0) * period - f.clock * s - f.eye_along;
}
double Shows(double flat_len) {
  return SmoothD(0.05, 0.16, flat_len) * (0.25 + 0.75 * SmoothD(0.16, 0.5, flat_len));
}
struct Tally {
  double shown = 0, up = 0, side = 0, held = 0;
  double slowest_px = 1e9, fall_min = 1e9, fall_max = -1e9;
  int up_passes = 0, passes = 0, cuts = 0;
  long long up_passes_all = 0, passes_all = 0;
};
}  // namespace rain_trace

static void TraceRain(const SkyConstantBlock& k, const RainTraceInputs& in) {
  using namespace rain_trace;
  static const bool on = [] {
    const char* v = std::getenv("NXR_RAIN_TRACE");
    return v && *v == '1';
  }();
  if (!on) return;
  static const char* kName[3] = {"now", "before 0.4.8.6", "0.4.8.6-test2"};
  static Field last[3];
  static bool have = false;
  static Tally tally[3];
  static int told = 0;
  static double heavy_rate = 0.0, eye_speed = 0.0, lean_turn = 0.0;
  static float last_eye[3] = {};
  static auto said = std::chrono::steady_clock::now();
  static auto last_at = said;
  const auto now = std::chrono::steady_clock::now();
  const double amount = k.fog_b[3];
  Field cur[3];
  cur[0] = Make(0, std::tan(in.lean), in.clock64, k.eye_world, amount, k.rain_b[1] < 0.0f ? -1.0 : 1.0);
  cur[1] = Make(1, std::tan(in.target), k.eye[3], k.eye_world, amount);
  cur[2] = Make(2, std::tan(in.target), in.clock, k.eye_world, amount);
  const double wall = std::chrono::duration<double>(now - last_at).count();
  if (have && wall > 1e-4 && amount > 0.0 && in.cut) {
    for (int w = 0; w < 3; ++w) ++tally[w].cuts;
  } else if (have && wall > 1e-4 && amount > 0.0) {
    // The view's rays (ViewRay) and its scale: pixels a radian, from the middle column's top and bottom.
    auto ray = [&](double u, double v) {
      const double nx = u * k.to_ndc[0] + k.to_ndc[2], ny = v * k.to_ndc[1] + k.to_ndc[3];
      return Unit(V3{k.inv[0][0] * nx + k.inv[0][1] * ny + k.inv[0][2], k.inv[1][0] * nx + k.inv[1][1] * ny + k.inv[1][2],
                     k.inv[2][0] * nx + k.inv[2][1] * ny + k.inv[2][2]});
    };
    const double vfov = std::acos(std::clamp(Dot(ray(0.5, 0.0), ray(0.5, 1.0)), -1.0, 1.0));
    const double px_rad = vfov > 1e-4 ? k.view[1] / vfov : 0.0;
    const double dt = wall;
    heavy_rate = std::max(heavy_rate, std::abs(cur[0].heavy - last[0].heavy) / dt);
    const double dx = k.eye_world[0] - last_eye[0], dy = k.eye_world[1] - last_eye[1], dz = k.eye_world[2] - last_eye[2];
    eye_speed = std::max(eye_speed, std::sqrt(dx * dx + dy * dy + dz * dz) / dt);
    lean_turn = std::max(lean_turn, std::abs(in.turn));
    const V3 up{0.0, 1.0, 0.0};
    const V3 level = Unit(V3{3.0, 0.0, -6.0});
    for (int w = 0; w < 3; ++w) {
      const Field& a = last[w];
      const Field& b = cur[w];
      // The clocks' wraps: test2's hourly one moved every drop (left in: it is so); rain2's moves none (whole drops).
      Field bw = b;
      if (b.rain2 && b.clock < a.clock - 32.0) bw.clock += 64.0;
      double shown = 0, up_w = 0, side_w = 0, held_w = 0, slowest = 1e9;
      for (int gy = 0; gy < 14; ++gy)
        for (int gx = 0; gx < 24; ++gx) {
          const V3 d = ray((gx + 0.5) / 24.0, (gy + 0.5) / 14.0);
          const V3 down_raw = d * d.y - up;  // straight down on the view here
          if (Len(down_raw) < 1e-3) continue;
          const V3 down = Unit(down_raw);
          // rain2: the leaned field where its drops go down the picture, the upright one in the rest (kFogPS).
          double lean_show = 1.0, lean_down = 1.0;
          if (b.rain2) {
            const V3 fallw = d * Dot(d, b.axis) - b.axis;
            lean_down = Dot(fallw, down_raw) / std::max(Len(fallw) * Len(down_raw), 1e-9);
            lean_show = SmoothD(0.05, 0.3, lean_down);
          }
          for (int field = 0; field < (b.rain2 ? 2 : 1); ++field) {
            const double fw = field == 0 ? lean_show : 1.0 - lean_show;
            if (fw <= 0.0) continue;
            Field fa = a, fb = bw;
            if (field == 1) fa.axis = fb.axis = up, fa.e2 = Cross(up, level), fb.e2 = fa.e2;
            const double al_a = Dot(d, fa.axis);
            const double fl_a = Len(d - fa.axis * al_a);
            if (fl_a < 0.05) continue;
            const double ang = std::atan2(Dot(d, fa.e1), Dot(d, fa.e2));
            const double turn = field == 0 && b.rain2 ? std::abs(in.turn) * Len(Cross(level, d)) / std::max(lean_down, 1e-3) : 0.0;
            for (int i = 0; i < 6; ++i) {
              if (i == 5 && b.heavy < 0.01) break;
              const double R = 3.0 * std::pow(1.8, i);
              double weight = fw * Shows(fl_a) / (1.0 + 0.3 * i) * (i == 5 ? b.heavy : 1.0);
              if (turn > 0.0) weight *= SmoothD(1.0, 2.0, 8.0 * fl_a * fl_a / R / turn);
              if (weight < 0.02) continue;
              const double t = R / fl_a, y = al_a * t;
              const double u = ang * R * PerM(fa, i) + i * 17.3;  // the bit's place across: its column, kept
              for (int c = 0; c < 4; ++c) {
                const double h1 = c & 1 ? 0.98 : 0.02, h2 = c & 2 ? 0.98 : 0.02, h3 = 0.37;
                const double s = 8.0 + 3.0 * h1;
                const double label = Label(fa, y, s, Period(fa, h2), h3);
                const double y2 = PlaceOf(fb, label, s, Period(fb, h2), h3);
                const double ang2 = (u - i * 17.3) / (R * PerM(fb, i));
                const V3 p1 = d * t;
                const V3 p2 = (fb.e1 * std::sin(ang2) + fb.e2 * std::cos(ang2)) * R + fb.axis * y2;
                const V3 m = Unit(p2) - d;
                const double ml = Len(m);
                const double fall_world = (p2.y - p1.y) / dt;  // m/s, below 0 falling
                Tally& tl = tally[w];
                tl.fall_min = std::min(tl.fall_min, fall_world), tl.fall_max = std::max(tl.fall_max, fall_world);
                const double cw = weight * 0.25;
                shown += cw;
                const double cosd = ml > 1e-12 ? Dot(m, down) / ml : 0.0;
                const double own = 8.0 * fl_a * fl_a / R * dt;  // its own fall's move on the view this pass
                if (ml < 0.25 * own) held_w += cw;
                else if (cosd < -0.1) up_w += cw;
                else if (cosd < 0.1) side_w += cw;
                if (weight >= 0.25 && px_rad > 0.0) slowest = std::min(slowest, cosd * ml * px_rad / dt);
                if (cosd < -0.1 && ml >= 0.25 * own && weight >= 0.1 && told < 40) {
                  ++told;
                  REXLOG_INFO("[native_x_renderer] rain trace: {}: a streak went UP the picture ({:.0f} px/s; {:+.1f} m/s "
                              "in the world, up +): cylinder {} ({:.0f} m), the view {:.0f} deg over level, lean {:.1f} "
                              "deg (drawn), the rain here {:.3f} (heavy {:.3f} -> {:.3f}), clock step {:.4f} s in {:.4f} s",
                              kName[w], -cosd * ml * px_rad / dt, fall_world, i, R, std::asin(std::clamp(d.y, -1.0, 1.0)) * 57.2958,
                              std::atan(Len(Cross(fb.axis, up))) * 57.2958, amount, a.heavy, b.heavy, in.step, dt);
                }
              }
            }
          }
        }
      Tally& tl = tally[w];
      tl.shown += shown, tl.up += up_w, tl.side += side_w, tl.held += held_w;
      tl.slowest_px = std::min(tl.slowest_px, slowest);
      ++tl.passes, ++tl.passes_all;
      if (shown > 0.0 && up_w / shown > 0.001) ++tl.up_passes, ++tl.up_passes_all;
      if (w == 2) {  // NXR_FRAME_DUMP's "rain" start: test2's streaks going up for a second and a half
        static int up_run = 0;
        up_run = shown > 0.0 && up_w / shown > 0.01 ? up_run + 1 : 0;
        if (up_run == 90 && !g_frame_dump_now.exchange(true))
          REXLOG_INFO("[native_x_renderer] rain trace: test2's streaks would have gone up for 90 passes in a row: a "
                      "frame dump starts now (if NXR_FRAME_DUMP says rain)");
      }
    }
  }
  if (amount > 0.0 || have) {
    have = true;
    for (int w = 0; w < 3; ++w) last[w] = cur[w];
    for (int a = 0; a < 3; ++a) last_eye[a] = k.eye_world[a];
  }
  last_at = now;
  if (std::chrono::duration<double>(now - said).count() >= 1.0 && tally[0].passes) {
    for (int w : {0, 2, 1}) {
      Tally& tl = tally[w];
      const double sh = std::max(tl.shown, 1e-12);
      REXLOG_INFO("[native_x_renderer] rain trace: {}: {} passes, of what shows {:.3f}% went up the picture, {:.3f}% "
                  "sideways, {:.3f}% all but stood; up in {} passes ({} of {} so far); the slowest down the picture "
                  "{:.0f} px/s; in the world {:+.1f} to {:+.1f} m/s; {} camera cuts not counted",
                  kName[w], tl.passes, 100.0 * tl.up / sh, 100.0 * tl.side / sh, 100.0 * tl.held / sh, tl.up_passes,
                  tl.up_passes_all, tl.passes_all, tl.slowest_px > 1e8 ? 0.0 : tl.slowest_px, tl.fall_min, tl.fall_max,
                  tl.cuts);
      const long long ua = tl.up_passes_all, pa = tl.passes_all;
      tl = Tally{};
      tl.up_passes_all = ua, tl.passes_all = pa;
    }
    REXLOG_INFO("[native_x_renderer] rain trace: the rain here {:.3f} (heavy changing {:.4f}/s at most), lean {:.1f} deg "
                "(the weather's {:.1f}, turning {:.3f} deg/s at most), the eye {:.1f} m/s at most, at {:.0f} {:.0f} {:.0f}; "
                "clock {:.1f} s",
                amount, heavy_rate, in.lean * 57.2958, in.target * 57.2958, lean_turn * 57.2958, eye_speed,
                k.eye_world[0], k.eye_world[1], k.eye_world[2], in.clock);
    heavy_rate = eye_speed = lean_turn = 0.0;
    said = now;
  }
}

bool Sky::Fog(IDeviceContext* context, const Inputs& in) {
  const bool clouds_over = clouds_over_;  // D221
  clouds_over_ = false;
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready()) return false;
  const TextureDesc& color = in.color->GetDesc();
  SamplerDesc repeat, point;
  repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
  repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  auto pipeline = [&](const char* name, IShader* ps, TEXTURE_FORMAT format, bool blend, RefCntAutoPtr<IPipelineState>& pso,
                      RefCntAutoPtr<IShaderResourceBinding>& srb) {
    SamplerDesc clamp_linear;
    clamp_linear.MinFilter = clamp_linear.MagFilter = clamp_linear.MipFilter = FILTER_TYPE_LINEAR;
    clamp_linear.AddressU = clamp_linear.AddressV = clamp_linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "coverTex", point},
                                       {SHADER_TYPE_PIXEL, "sceneTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "seaMaskTex", point},
                                       {SHADER_TYPE_PIXEL, "seaAfterTex", point},
                                       {SHADER_TYPE_PIXEL, "seaFloorTex", point},
                                       {SHADER_TYPE_PIXEL, "shapeTex", repeat},   // D214
                                       {SHADER_TYPE_PIXEL, "detailTex", repeat},
                                       {SHADER_TYPE_PIXEL, "overCloudTex", clamp_linear},  // D221
                                       {SHADER_TYPE_PIXEL, "overWhereTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "stormCloudTex", clamp_linear},  // D229
                                       {SHADER_TYPE_PIXEL, "stormConvTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "groundTex", clamp_linear},  // D231
                                       {SHADER_TYPE_PIXEL, "heightTex", point},
                                       {SHADER_TYPE_PIXEL, "cloudMassTex", clamp_linear},  // D232
                                       {SHADER_TYPE_PIXEL, "planarTex", clamp_linear},  // D252
                                       {SHADER_TYPE_PIXEL, "planarDepthTex", point}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    if (blend) {  // the fog's light added, what is there kept by what shows through; its alpha left alone
      auto& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
      rt.BlendEnable = True;
      rt.SrcBlend = BLEND_FACTOR_ONE, rt.DestBlend = BLEND_FACTOR_SRC_ALPHA, rt.BlendOp = BLEND_OPERATION_ADD;
      rt.SrcBlendAlpha = BLEND_FACTOR_ZERO, rt.DestBlendAlpha = BLEND_FACTOR_ONE, rt.BlendOpAlpha = BLEND_OPERATION_ADD;
    }
    info.pVS = vs_;
    info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    // 0.4.8.4: back to 0.4.8.2's 16 (the black textures of 0.4.8.3, planar for everyone). 4931cf39 gave the list's own
    // length (D252's two planar samplers, which patch 0012's fallback stands in for); bring that back with planar.
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 16;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
  };
  if (!no_cover_) {  // what the cover's place holds without a shadow map: three layers of nothing
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no cover";
    desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    desc.Width = desc.Height = 1;
    desc.ArraySize = 3;
    desc.Format = TEX_FORMAT_R32_FLOAT;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const float far_away = 1e9f;
    TextureSubResData layers[3];
    for (auto& l : layers) l.pData = &far_away, l.Stride = 4;
    TextureData data(layers, 3);
    device_->CreateTexture(desc, &data, &no_cover_);
    if (!no_cover_) return false;
  }
  if (!no_scene_) {  // D190: the scene's place before it is copied: one black texel
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no scene";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = desc.Height = 1;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const uint32_t black = 0;
    TextureSubResData texel{&black, 4};
    TextureData data(&texel, 1);
    device_->CreateTexture(desc, &data, &no_scene_);
  }
  if (!fog_pso_ || fog_format_ != color.Format) {
    fog_pso_.Release(), fog_srb_.Release();
    pipeline("NativeXRenderer sky fog", fog_ps_, color.Format, true, fog_pso_, fog_srb_);
    fog_format_ = color.Format;
  }
  if (!sea_pso_) {
    pipeline("NativeXRenderer sky sea", sea_ps_, TEX_FORMAT_R32_FLOAT, false, sea_pso_, sea_srb_);
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky sea heights";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = 32, desc.Height = 18;
    desc.Format = TEX_FORMAT_R32_FLOAT;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(desc, nullptr, &sea_target_);
    desc.Name = "NativeXRenderer sky sea heights, read";
    desc.BindFlags = BIND_NONE;
    desc.Usage = USAGE_STAGING;
    desc.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(desc, nullptr, &sea_staging_);
  }
  if (!fog_srb_ || !sea_srb_ || !sea_target_ || !sea_staging_) {
    REXLOG_ERROR("[native_x_renderer] sky: no fog pipeline (the view's format {})", int(color.Format));
    failed_ = true;
    return false;
  }
  DryForNewRound(in);  // D221
  SkyConstantBlock k{};
  Fill(in, k);
  k.bolt[3] = (in.old_rain_order ? 4.0f : 0.0f) + float(in.fog_parts_off);  // BF_FOG_AB, BF_FOG_PARTS (tests)
  if (!HorizonHaze() && (in.fog_parts_off & 128) == 0) k.bolt[3] += 128.0f;  // D238 off
  if (in.checker_clouds) k.bolt[3] += 8192.0f;  // Fast clouds: the rain shafts' march halved too (ally-0486)
  if (planar && planar_depth) {  // D252
    k.bolt[3] += 256.0f;
    static const bool shown = [] {
      const char* v = std::getenv("NXR_PLANAR_DEBUG");
      return v && *v && *v != '0';
    }();
    if (shown) k.bolt[3] += 512.0f;
  }
  // D221: 2 when the clouds were laid over the view this frame (their textures bound below).
  // (D229: laid this frame, the textures it laid still the clouds' own.)
  const bool over_known = clouds_over && clouds_over_frame_ == frames_ && over_tex_[0] && over_tex_[1];
  if (k.layers[2] > 0.5f && over_known) k.layers[2] = 2.0f;
  k.room_info[0] = float(PackRooms(in, k, &room_order_));  // D222 (rain2: which rooms, for the roofs' probe)
  k.room_info[1] = in.room_debug ? 1.0f : 0.0f;
  k.room_info[2] = FogWanted(in) ? 0.0f : 1.0f;  // drawn for the rooms alone
  for (int i = 0; i < 3; ++i) k.room_depth[i] = in.room_depth[i];
  {
    // 0.4.8.6: the rain's own clock (rain.z, the streaks', rings' and splashes'). The world's clock (in.seconds) is the
    // server's, eased toward each of its answers and set anew when it is more than five seconds off (renderer.cpp
    // World), which in a full storm happens every 10 to 11 seconds (the forming clock runs up to three times the
    // host's rate there, storm::RateFactor; NXR_RAIN_TRACE, runs rain_b1 and rain_b2): each set jumped every drop
    // back by up to a hundredth of a second. This one is only ever this game's own time going on, a
    // thirtieth of a second a pass at the most: across a hitch the rain goes on where it was, and in a frame rate
    // under 30 it falls a little slower instead of a step a frame long enough to be seen going the wrong way (the
    // streaks repeat every 0.8 to 2.5 m along their columns).
    const auto now = std::chrono::steady_clock::now();
    // NXR_RAIN_STEP=<s> (tests, rain2): the rain's clock goes on exactly that much a pass, so a frame dump's frames
    // (each one stalls the game) follow its drops as a steady frame rate would show them.
    static const double fixed_step = [] {
      const char* v = std::getenv("NXR_RAIN_STEP");
      return v && *v ? std::clamp(std::atof(v), 0.0, 1.0 / 30.0) : -1.0;
    }();
    double step = 0.0;
    // NXR_RAIN_CLOCK0=<s> (tests, rain2): the rain's clock starts there, as after that long a game (the old ways' drops
    // slid along their columns by the clock times the change of the rain here).
    if (!rain_clock_at_.time_since_epoch().count())
      if (const char* v = std::getenv("NXR_RAIN_CLOCK0"); v && *v)
        rain_clock_ = std::clamp(std::atof(v), 0.0, 3599.0), rain_clock64_ = std::fmod(rain_clock_ / 64.0, 64.0);
    if (rain_clock_at_.time_since_epoch().count()) {
      step = std::chrono::duration<double>(now - rain_clock_at_).count();
      step = step > 0.0 ? std::min(step, 1.0 / 30.0) : 0.0;
      if (fixed_step >= 0.0) step = fixed_step;
      rain_clock_ += step;
    }
    rain_clock_at_ = now;
    if (!(rain_clock_ >= 0.0 && rain_clock_ < 3600.0))
      rain_clock_ = std::isfinite(rain_clock_) && rain_clock_ > 0.0 ? std::fmod(rain_clock_, 3600.0) : 0.0;
    // (rain2) The same clock in 64ths of the seconds, wrapped at 64 (4096 s): see kFogPS's RainField.
    rain_clock64_ += step / 64.0;
    if (!(rain_clock64_ >= 0.0 && rain_clock64_ < 64.0))
      rain_clock64_ = std::isfinite(rain_clock64_) && rain_clock64_ > 0.0 ? std::fmod(rain_clock64_, 64.0) : 0.0;
    // NXR_RAIN_HERE=<middle>,<swing>,<seconds> (tests, rain2): the rain here (fog_b.w) swinging that much about the
    // middle, once in that many seconds of the rain's clock, as the storm's cells going over do (his 0.85 to 0.99
    // weather here as he moved, 1 Dec 2026), wherever the test stands.
    static const std::array<float, 3> here = [] {
      std::array<float, 3> h{-1.0f, 0.0f, 30.0f};
      if (const char* v = std::getenv("NXR_RAIN_HERE"); v && *v) std::sscanf(v, "%f,%f,%f", &h[0], &h[1], &h[2]);
      return h;
    }();
    if (here[0] >= 0.0f)
      k.fog_b[3] = std::clamp(here[0] + here[1] * float(std::sin(6.283185307 * rain_clock_ / std::max(here[2], 1.0f))), 0.0f, 1.0f);
    // NXR_RAIN_OLD (tests): 1 the streaks as before 0.4.8.6, 2 as 0.4.8.6-test2 (the world's clock, or the rain's in
    // seconds, and the lean as the weather here has it), for comparisons in one build; else now.
    static const int rain_way = [] {
      const char* v = std::getenv("NXR_RAIN_OLD");
      return v && *v == '1' ? 1 : v && *v == '2' ? 2 : 0;
    }();
    k.rain[3] = float(rain_way);
    k.rain[2] = rain_way == 0 ? float(rain_clock64_) : float(rain_clock_);
    // (rain2) The lean as drawn: toward the weather's lean at most kTurn a second (a turn of the streaks' field moves
    // its far drops across the view; at this rate none of them visibly, kFogPS's guard taking the few it would). Set at
    // once while no rain shows, on the first pass, and when the camera jumps (a respawn, getting in or out of a
    // vehicle's seat view: the picture changes anyway). The weather here is the storm's where the eye is (its cells
    // turn and drift over it), so the target moves as one goes through the storm; the lean used to follow it at once.
    const double target = std::atan(double(k.rain[0]));
    constexpr double kTurn = 0.5 * 3.14159265358979 / 180.0;  // radians a second
    const float* eye = k.eye_world;
    const double jump = std::sqrt(double(eye[0] - rain_eye_[0]) * (eye[0] - rain_eye_[0]) +
                                  double(eye[1] - rain_eye_[1]) * (eye[1] - rain_eye_[1]) +
                                  double(eye[2] - rain_eye_[2]) * (eye[2] - rain_eye_[2]));
    rain_dry_passes_ = k.fog_b[3] > 0.0f ? 0 : rain_dry_passes_ + 1;
    const double before = rain_lean_;
    if (rain_lean_ < 0.0 || rain_dry_passes_ > 0 || jump > 25.0 || !std::isfinite(rain_lean_)) {
      rain_lean_ = target;
    } else {
      rain_lean_ += std::clamp(target - rain_lean_, -kTurn * step, kTurn * step);
    }
    rain_turn_ = before >= 0.0 && step > 0.0 && jump <= 25.0 && rain_dry_passes_ == 0 ? (rain_lean_ - before) / step : 0.0;
    for (int a = 0; a < 3; ++a) rain_eye_[a] = eye[a];
    if (rain_way == 0) k.rain[0] = float(std::tan(rain_lean_));
    k.rain_b[0] = rain_way == 0 ? float(rain_turn_) : 0.0f;
    // (rain2) The way it leans: with the clouds' wind (see kFogPS's wind_way); NXR_RAIN_LEAN=old (tests) the other way,
    // as before (the NXR_RAIN_OLD ways always so).
    static const bool lean_old = [] {
      const char* v = std::getenv("NXR_RAIN_LEAN");
      return v && std::strcmp(v, "old") == 0;
    }();
    k.rain_b[1] = rain_way == 0 && !lean_old ? -1.0f : 1.0f;
    TraceRain(k, RainTraceInputs{target, rain_lean_, rain_turn_, rain_clock_, rain_clock64_, step, rain_way, jump > 25.0});
  }
  {
    static uint64_t said_at = 0;
    if (fog_frames_ >= said_at + 3600) {
      said_at = fog_frames_;
      REXLOG_INFO("[native_x_renderer] night rooms (D222): {} of {} lit in view, amount {:.2f}", int(k.room_info[0]),
                  in.room_count, in.room_amount);
    }
  }
  {
    // How wet the lens is: it builds up in two seconds of rain on the eye, and dries in four under cover or once
    // the rain stops.
    const auto now = std::chrono::steady_clock::now();
    const float dt = lens_at_.time_since_epoch().count() ? std::min(std::chrono::duration<float>(now - lens_at_).count(), 0.25f) : 0.0f;
    lens_at_ = now;
    lens_rain_ = k.fog_b[3];
    lens_seconds_ = in.seconds;
    const float aim = eye_open_ ? lens_rain_ : 0.0f;
    // D189: a strong storm's sway (the user, 17 Nov 2026: "a minor screen wobble/lean and slight vignette blur on edges
    // of player camera that sells the effect of a strong storm"): from 80% of the weather and a fresh wind up. D193:
    // only on foot (SetEyeOnFoot) and in the open, none under cover or in a vehicle; two seconds to come, half a
    // second to go.
    {
      const float storm = Smooth(0.8f, 1.0f, in.weather) * Smooth(0.35f, 1.0f, in.wind);
      const bool out_on_foot = eye_open_ && g_eye_on_foot.load(std::memory_order_relaxed);
      const float sway_aim = g_storm_sway.load(std::memory_order_relaxed) && out_on_foot ? storm : 0.0f;
      sway_ += std::clamp(sway_aim - sway_, -dt / 0.5f, dt / 2.0f);
      // D194: the blurred edges in the open whether on foot or in a vehicle; none under a roof.
      const float edge_aim = g_storm_sway.load(std::memory_order_relaxed) && eye_open_ ? storm : 0.0f;
      edge_ += std::clamp(edge_aim - edge_, -dt / 0.5f, dt / 2.0f);
      static bool shaking = false;
      WatchShove(in);  // D222
      if ((sway_ > 0.5f) != shaking) {
        shaking = !shaking;
        REXLOG_INFO("[native_x_renderer] sky: the storm's shake {} (on foot {}, in the open {})", shaking ? "on" : "off",
                    g_eye_on_foot.load(std::memory_order_relaxed), eye_open_);
      }
    }
    lens_wet_ = aim > lens_wet_ ? std::min(aim, lens_wet_ + dt / 2.0f) : std::max(aim, lens_wet_ - dt / 4.0f);
    // (While it gets wetter the drops come one by one; drying, all there are fade together.)
    if (lens_wet_ >= lens_peak_ || lens_wet_ <= 0.0f || (aim > 0.0f && lens_wet_ == aim)) lens_peak_ = lens_wet_;
    // Water splashed on it (sky.h): by the eye's height over the sea and how fast it moves along the ground.
    splash_wet_ = std::max(0.0f, splash_wet_ - dt / splash_dry_);
    if (splash_wet_ <= 0.0f) splash_peak_ = 0.0f;
    // Only the player's own eye, alive in the world, and not on the frames round a cut of the camera (the user, 22 Nov
    // 2026: "Why does it show the water splash on screen and wetness on gun when you die to respawn": the camera of
    // a death, of the deploy screen or of a change of team is not an eye in the sea, wherever it is put). The view
    // must have been the player's for three quarters of a second, and not have jumped (3 m in a frame, or 80 m/s).
    static float steady = 0.0f;
    {
      const float jx = in.eye[0] - last_eye_[0], jy = in.eye[1] - last_eye_[1], jz = in.eye[2] - last_eye_[2];
      const float jump = last_eye_valid_ ? std::sqrt(jx * jx + jy * jy + jz * jz) : 1e9f;
      const bool cut = jump > std::max(3.0f, 80.0f * dt);
      steady = g_eye_in_world.load(std::memory_order_relaxed) && !cut ? steady + dt : 0.0f;
      if (sea_known_ && steady < 0.75f && in.eye[1] - sea_ < 0.3f && in.eye[1] - sea_ > -30.0f) {
        static auto said_at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
        if (std::chrono::steady_clock::now() - said_at > std::chrono::seconds(2)) {
          said_at = std::chrono::steady_clock::now();
          REXLOG_INFO("[native_x_renderer] sky: no splash from a camera that is not the player's eye in the world (in the world {}, "
                      "moved {:.1f} m this frame, {:.1f} m over the sea)",
                      g_eye_in_world.load(std::memory_order_relaxed), std::min(jump, 99999.0f), in.eye[1] - sea_);
        }
      }
    }
    // NXR_SPLASH_ANY_CAMERA=1 (a developer's check): as it was, any camera's place taken for the eye's.
    static const bool any_camera = [] {
      const char* v = std::getenv("NXR_SPLASH_ANY_CAMERA");
      return v && *v == '1';
    }();
    // And on foot, only an eye that holds a weapon: run skin48_old, the splash came 1.4 s after a death on the American
    // airfield, the game still calling the player on foot and the view steady: the dying camera lies on the ground,
    // and with no sea in sight the "sea" is the lowest flat ground seen, the airfield itself.
    const double since_weapon =
        double(std::chrono::steady_clock::now().time_since_epoch().count() - g_first_person_weapon_at.load(std::memory_order_relaxed)) *
        double(std::chrono::steady_clock::period::num) / double(std::chrono::steady_clock::period::den);
    const bool living = !g_eye_on_foot.load(std::memory_order_relaxed) || since_weapon < 0.5;
    if (sea_known_ && steady >= 0.75f && !living && in.eye[1] - sea_ < 0.3f && in.eye[1] - sea_ > -30.0f) {
      static auto said_at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
      if (std::chrono::steady_clock::now() - said_at > std::chrono::seconds(2)) {
        said_at = std::chrono::steady_clock::now();
        REXLOG_INFO("[native_x_renderer] sky: no splash on a view that holds no weapon ({:.1f} m over the sea at {:.1f}; a weapon was "
                    "last drawn {:.1f} s ago)",
                    in.eye[1] - sea_, sea_, std::min(since_weapon, 9999.0));
      }
    }
    if (sea_known_ && last_eye_valid_ && dt > 0.0f && ((steady >= 0.75f && living) || any_camera)) {
      const float over = in.eye[1] - sea_;
      const float dx = in.eye[0] - last_eye_[0], dz = in.eye[2] - last_eye_[2];
      const float speed = std::sqrt(dx * dx + dz * dz) / dt;
      if (over < 0.3f && over > -30.0f) {
        if (splash_wet_ < 0.9f)
          REXLOG_INFO("[native_x_renderer] sky: the sea splashes on the view ({:.1f} m over the sea at {:.1f}; in the world {}, the view "
                      "steady for {:.2f} s)",
                      over, sea_, g_eye_in_world.load(std::memory_order_relaxed), steady);
        splash_wet_ = splash_peak_ = 1.0f, splash_dry_ = 5.0f;
      } else if (over < 1.1f && speed > 1.5f && speed < 40.0f && splash_wet_ < 0.6f) {
        splash_wet_ = splash_peak_ = 0.6f, splash_dry_ = 3.0f / 0.6f;
      }
    }
    std::memcpy(last_eye_, in.eye, sizeof(last_eye_));
    last_eye_valid_ = true;
    // What is held in the hand (sky.h): wet in twelve seconds of rain, at once under the sea; dry in thirty.
    if (splash_wet_ >= 1.0f) weapon_wet_ = 1.0f;
    weapon_wet_ = aim > weapon_wet_ ? std::min(aim, weapon_wet_ + dt / 12.0f) : std::max(aim, weapon_wet_ - dt / 30.0f);
    if (weapon_wet_ >= weapon_peak_ || weapon_wet_ <= 0.0f) weapon_peak_ = weapon_wet_;
    // NXR_LENS_SPLASH=1 (a developer's check): soaked again every six seconds.
    static const bool test = [] {
      const char* v = std::getenv("NXR_LENS_SPLASH");
      return v && *v == '1';
    }();
    if (test && std::fmod(in.seconds, 6.0) < 0.1) splash_wet_ = splash_peak_ = 1.0f, splash_dry_ = 5.0f;
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto draw = [&](ITextureView* target, uint32_t width, uint32_t height, IPipelineState* pso, IShaderResourceBinding* srb) {
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "weatherTex")) v->Set(weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")) v->Set(in.depth_srv);
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "coverTex"))
      v->Set(in.cover ? in.cover : no_cover_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  // The sea's height: the lowest heights drawn and copied out every half second or so, read four frames later.
  if (sea_wait_ > 0) {
    if (--sea_wait_ == 0) ReadSea(context);
  } else if (fog_frames_ % 30 == 0) {
    draw(sea_target_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), 32, 18, sea_pso_, sea_srb_);
    room_probe_.clear();  // (rain2) the rooms its row 16 looks at
    for (uint32_t j = 0; j < room_order_.size() && j < 32 && in.rooms; ++j) {
      RoomRoof roof{};
      std::memcpy(roof.centre, in.rooms[room_order_[j]].centre, sizeof(roof.centre));
      room_probe_.push_back(roof);
    }
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs copy(sea_target_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, sea_staging_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
    sea_wait_ = 4;
  }
  const bool probed = sea_wait_ == 4;
  ++fog_frames_;
  // Without fog, weather or rain the pass only keeps the sea's height and the lens (D222: and lights no rooms).
  if (!FogWanted(in) && k.room_info[0] < 0.5f) return probed;
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return probed;
  // D190: the scene as it is, for the sea's reflection; D238: and for the sea carried on past its draws to the horizon.
  {
    const TextureDesc& cd = in.color->GetDesc();
    if (!fog_scene_ || fog_scene_->GetDesc().Width != cd.Width || fog_scene_->GetDesc().Height != cd.Height ||
        fog_scene_->GetDesc().Format != cd.Format) {
      fog_scene_.Release();
      TextureDesc copy;
      copy.Name = "NativeXRenderer sky fog, the scene for the sea's reflection";
      copy.Type = RESOURCE_DIM_TEX_2D;
      copy.Width = cd.Width, copy.Height = cd.Height;
      copy.Format = cd.Format;
      copy.BindFlags = BIND_SHADER_RESOURCE;
      device_->CreateTexture(copy, nullptr, &fog_scene_);
    }
    if (fog_scene_) {
      context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
      CopyTextureAttribs copy(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_scene_,
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->CopyTexture(copy);
    }
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaFloorTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_floor) v->Set(sea_floor);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaAfterTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_after) v->Set(sea_after);
    else if (none) v->Set(none);
  }
  // D252: the planar reflection (a black texel without one: the pass then marches as before).
  for (const auto& [name, view] : {std::pair<const char*, ITextureView*>{"planarTex", planar},
                                   std::pair<const char*, ITextureView*>{"planarDepthTex", planar_depth}}) {
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) {
      ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
      if (view && planar && planar_depth) v->Set(view);
      else if (none) v->Set(none);
    }
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaMaskTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_mask) v->Set(sea_mask);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "sceneTex")) {
    ITexture* scene = fog_scene_ ? fog_scene_.RawPtr() : no_scene_.RawPtr();
    if (scene) v->Set(scene->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "shapeTex")) v->Set(shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));  // D214
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "detailTex")) v->Set(detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "stormCloudTex")) v->Set(StormCloudView(in));  // D229
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "stormConvTex")) v->Set(StormCloudView(in, true));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "cloudMassTex"))  // D232
    v->Set(in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "heightTex"))  // D231 (the cover's empty layers without one)
    v->Set(in.terrain && in.terrain_size > 0.0f ? in.terrain : no_cover_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "groundTex")) {  // D231 (a black texel without one)
    if (in.ground && in.ground_size > 0.0f) v->Set(in.ground);
    else if (no_scene_) v->Set(no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  {  // D221: the clouds as laid over the view (a black texel when they were not)
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    ITextureView* oc = over_known ? over_tex_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : none;
    ITextureView* ow = over_known ? over_tex_[1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : none;
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "overCloudTex"); v && oc) v->Set(oc);
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "overWhereTex"); v && ow) v->Set(ow);
  }
  // BF_FOG_CHECK=1 (tests): every 60th fog pass drawn twice from the same picture, this way and the old way (bolt.w's
  // 4: the rain's cover, the shafts' streaks and the ground fog's patches looked up for every pixel and step), the
  // two read back and compared: the pixels that differ and by how much.
  static const bool fog_check = [] {
    const char* v = std::getenv("BF_FOG_CHECK");
    return v && *v == '1';
  }();
  const TextureDesc& cd = in.color->GetDesc();
  bool check = fog_check && (fog_check_count_++ % 60) == 0;
  if (check) {
    for (RefCntAutoPtr<ITexture>* t : {std::addressof(fog_before_), std::addressof(fog_staging_[0]), std::addressof(fog_staging_[1])}) {
      if (*t && (*t)->GetDesc().Width == cd.Width && (*t)->GetDesc().Height == cd.Height && (*t)->GetDesc().Format == cd.Format)
        continue;
      t->Release();
      TextureDesc d;
      d.Name = "NativeXRenderer fog check";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = cd.Width, d.Height = cd.Height, d.Format = cd.Format;
      if (t == std::addressof(fog_before_)) {
        d.BindFlags = BIND_SHADER_RESOURCE;
      } else {
        d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
      }
      device_->CreateTexture(d, nullptr, &(*t));
      if (!*t) check = false;
    }
  }
  if (check) {
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs keep(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_before_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(keep);
  }
  draw(target, in.width, in.height, fog_pso_, fog_srb_);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  if (check) {
    CopyTextureAttribs first(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_staging_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(first);
    CopyTextureAttribs back(fog_before_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(back);
    SkyConstantBlock old = k;
    old.bolt[3] = 4.0f + float(in.fog_parts_off);
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &old, sizeof(old));
    context->UnmapBuffer(constants_, MAP_WRITE);
    draw(target, in.width, in.height, fog_pso_, fog_srb_);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs second(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_staging_[1], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(second);
    context->WaitForIdle();
    MappedTextureSubresource ma, mb;
    context->MapTextureSubresource(fog_staging_[0], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, ma);
    context->MapTextureSubresource(fog_staging_[1], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mb);
    uint64_t differ = 0;
    int most = 0;
    if (ma.pData && mb.pData) {
      const uint32_t bytes = uint32_t(std::min<uint64_t>(std::min<uint64_t>(ma.Stride, mb.Stride), uint64_t(in.width) * 4));
      for (uint32_t y = 0; y < in.height; ++y) {
        const uint8_t* pa = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride;
        const uint8_t* pb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride;
        if (std::memcmp(pa, pb, bytes) == 0) continue;
        for (uint32_t x = 0; x + 4 <= bytes; x += 4) {
          int d = 0;
          for (int c = 0; c < 4; ++c) d = std::max(d, std::abs(int(pa[x + c]) - int(pb[x + c])));
          if (d) ++differ, most = std::max(most, d);
        }
      }
    }
    if (ma.pData) context->UnmapTextureSubresource(fog_staging_[0], 0, 0);
    if (mb.pData) context->UnmapTextureSubresource(fog_staging_[1], 0, 0);
    REXLOG_INFO("[native_x_renderer] sky: fog check: {}x{} format {}, rain {:.2f}: {} pixels differ, by {} at most (a byte)",
                in.width, in.height, int(cd.Format), k.fog_b[3], differ, most);
  }
  return true;
}

// D229: the storm's clouds from the fluid, or a texel of nothing while there are none (storm_c.x then says off).
ITextureView* Sky::StormCloudView(const Inputs& in, bool conv) {
  if (in.storm_cloud && in.storm_conv) return conv ? in.storm_conv : in.storm_cloud;
  if (!no_storm_cloud_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky no storm cloud";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.Format = TEX_FORMAT_RGBA8_UNORM;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    const uint8_t zero[4] = {};
    TextureSubResData sub{zero, 4};
    TextureData data(&sub, 1);
    device_->CreateTexture(d, &data, &no_storm_cloud_);
  }
  return no_storm_cloud_ ? no_storm_cloud_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

bool Sky::CloudMap(ITextureView** weather, float drift[2], float* scale) const {
  if (!cloud_known_ || !weather_) return false;
  *weather = weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  drift[0] = cloud_drift_[0], drift[1] = cloud_drift_[1];
  *scale = cloud_scale_;
  return true;
}
bool Sky::CloudShape(ITextureView** shape, float* coverage, float* evolve) const {
  if (!cloud_known_ || !shape_) return false;
  *shape = shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  *coverage = cloud_coverage_, *evolve = cloud_evolve_;
  return true;
}

bool Sky::CloudsOver(IDeviceContext* context, const Inputs& in) {
  if (!clouds_fresh_) return false;
  clouds_fresh_ = false;
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready() || !history_[history_now_] ||
      !where_history_[history_now_]) {
    return false;
  }
  const TextureDesc& color = in.color->GetDesc();
  if (!over_pso_ || over_format_ != color.Format) {
    over_pso_.Release(), over_srb_.Release();
    SamplerDesc clamp, point;
    clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
    clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", clamp},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereTex", clamp}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky clouds over";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = color.Format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    auto& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];  // the cloud's light added, the rest kept by what shows through
    rt.BlendEnable = True;
    rt.SrcBlend = BLEND_FACTOR_ONE, rt.DestBlend = BLEND_FACTOR_SRC_ALPHA, rt.BlendOp = BLEND_OPERATION_ADD;
    rt.SrcBlendAlpha = BLEND_FACTOR_ZERO, rt.DestBlendAlpha = BLEND_FACTOR_ONE, rt.BlendOpAlpha = BLEND_OPERATION_ADD;
    info.pVS = vs_;
    info.pPS = over_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 4;
    device_->CreateGraphicsPipelineState(info, &over_pso_);
    if (over_pso_) over_pso_->CreateShaderResourceBinding(&over_srb_, true);
    over_format_ = color.Format;
    if (!over_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the clouds over the view (its format {})", int(color.Format));
      return false;
    }
  }
  if (!over_srb_) return false;
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  SkyConstantBlock k{};
  Fill(in, k);
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = over_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("depthTex", in.depth_srv);
  set("cloudTex", history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("whereTex", where_history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(in.width);
  viewport.Height = float(in.height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(over_pso_);
  context->CommitShaderResources(over_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  clouds_over_ = true;  // D221
  // D229: the two copied for the fog (sampled only: never a target).
  clouds_over_frame_ = frames_;
  ITexture* laid[2] = {history_[history_now_], where_history_[history_now_]};
  for (int i = 0; i < 2; ++i) {
    const TextureDesc& ld = laid[i]->GetDesc();
    if (!over_tex_[i] || over_tex_[i]->GetDesc().Width != ld.Width || over_tex_[i]->GetDesc().Height != ld.Height ||
        over_tex_[i]->GetDesc().Format != ld.Format) {
      over_tex_[i].Release();
      TextureDesc cd = ld;
      cd.Name = i == 0 ? "NativeXRenderer sky clouds over, the fog's" : "NativeXRenderer sky clouds over, where, the fog's";
      cd.BindFlags = BIND_SHADER_RESOURCE;
      device_->CreateTexture(cd, nullptr, &over_tex_[i]);
    }
    if (over_tex_[i]) {
      CopyTextureAttribs copy(laid[i], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, over_tex_[i],
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->CopyTexture(copy);
    }
  }
  return true;
}

bool Sky::Apply(IDeviceContext* context, const Inputs& in) {
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready()) return false;
  DryForNewRound(in);  // D221
  const TextureDesc& color = in.color->GetDesc();
  SamplerDesc repeat, clamp, point;
  repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
  repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
  clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
  clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  uint32_t targets = 1;  // the clouds' passes draw two: the clouds, and where they lie along the ray
  auto pipeline = [&](const char* name, IShader* ps, TEXTURE_FORMAT format, const ImmutableSamplerDesc* samplers,
                      uint32_t count, RefCntAutoPtr<IPipelineState>& pso, RefCntAutoPtr<IShaderResourceBinding>& srb) {
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = uint8_t(targets);
    for (uint32_t i = 0; i < targets; ++i) info.GraphicsPipeline.RTVFormats[i] = format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = count;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
  };
  if (!cloud_pso_) {
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "shapeTex", repeat},
                                       {SHADER_TYPE_PIXEL, "detailTex", repeat},
                                       {SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "cloudDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "stormCloudTex", clamp},  // D229
                                       {SHADER_TYPE_PIXEL, "stormConvTex", clamp},
                                       {SHADER_TYPE_PIXEL, "cloudMassTex", clamp}};  // D232
    targets = 2;
    pipeline("NativeXRenderer sky clouds", cloud_ps_, TEX_FORMAT_RGBA16_FLOAT, samplers, 7, cloud_pso_, cloud_srb_);
  }
  if (!resolve_pso_) {
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "historyTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereHistoryTex", clamp}};
    targets = 2;
    pipeline("NativeXRenderer sky clouds resolve", resolve_ps_, TEX_FORMAT_RGBA16_FLOAT, samplers, 5, resolve_pso_, resolve_srb_);
  }
  targets = 1;
  if (!sky_pso_ || format_ != color.Format) {
    sky_pso_.Release(), sky_srb_.Release();
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "shapeDebugTex", repeat},
                                       {SHADER_TYPE_PIXEL, "detailDebugTex", repeat}};
    pipeline("NativeXRenderer sky", sky_ps_, color.Format, samplers, 5, sky_pso_, sky_srb_);
    format_ = color.Format;
  }
  if (!cloud_srb_ || !resolve_srb_ || !sky_srb_) {
    REXLOG_ERROR("[native_x_renderer] sky: no pipeline (the view's format {})", int(color.Format));
    failed_ = true;
    return false;
  }
  // The clouds at half the view's size.
  const uint32_t cw = std::max(in.width / 2, 1u), ch = std::max(in.height / 2, 1u);
  if (!clouds_ || clouds_->GetDesc().Width != cw || clouds_->GetDesc().Height != ch) {
    clouds_.Release();
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky clouds";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = cw;
    desc.Height = ch;
    desc.Format = TEX_FORMAT_RGBA16_FLOAT;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(desc, nullptr, &clouds_);
    for (auto& h : history_) {
      h.Release();
      desc.Name = "NativeXRenderer sky clouds over frames";
      device_->CreateTexture(desc, nullptr, &h);
    }
    where_.Release();
    desc.Name = "NativeXRenderer sky clouds, where";
    device_->CreateTexture(desc, nullptr, &where_);
    for (auto& h : where_history_) {
      h.Release();
      desc.Name = "NativeXRenderer sky clouds, where, over frames";
      device_->CreateTexture(desc, nullptr, &h);
    }
    history_valid_ = false;
    if (!clouds_ || !history_[0] || !history_[1] || !where_ || !where_history_[0] || !where_history_[1]) {
      failed_ = true;
      return false;
    }
    // D229: cleared as they are made, so no pass ever reads one never written (on the AMD driver an unwritten target's
    // compression data is undefined).
    for (ITexture* t : {clouds_.RawPtr(), history_[0].RawPtr(), history_[1].RawPtr(), where_.RawPtr(),
                        where_history_[0].RawPtr(), where_history_[1].RawPtr()}) {
      const float zero[4] = {};
      context->ClearRenderTarget(t->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
  }

  SkyConstantBlock k{};
  Fill(in, k);
  k.bolt[3] = (in.skip_hidden_clouds ? 1.0f : 0.0f) + (in.checker_clouds ? 2.0f : 0.0f);  // the clouds' march's flags
  k.gale[1] = in.old_cloud_density ? 1.0f : 0.0f;
  k.gale[2] = in.old_cloud_reach ? 1.0f : 0.0f;
  k.gale[3] = in.old_cloud_bands ? 1.0f : 0.0f;  // BF_CLOUD_BANDS_AB (tests): the bands' noises for every sample  // BF_CLOUD_REACH_AB (tests): the column's depth looked up for every sample  // BF_CLOUD_DENSITY_AB (tests): the shape looked up for every sample
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) k.last[r][c] = last_forward_[r][c];
  std::memcpy(k.last_to_ndc, last_to_ndc_, sizeof(k.last_to_ndc));
  k.misc[0] = float(frames_++ % 1024), k.misc[1] = history_valid_ ? 1.0f : 0.0f;
  {
    // How far the eye went through the layer since the last frame (at the layer's own scale): the blend's share of
    // this frame, a tenth standing still, more the faster it flies.
    float moved = 0.0f;
    if (cloud_eye_valid_) {
      const float dx = in.eye[0] - cloud_eye_[0], dy = in.eye[1] - cloud_eye_[1], dz = in.eye[2] - cloud_eye_[2];
      moved = std::sqrt(dx * dx + dy * dy + dz * dz) / std::max(k.misc[2], 1e-3f);
    }
    std::memcpy(cloud_eye_, in.eye, sizeof(cloud_eye_));
    cloud_eye_valid_ = true;
    k.misc[3] = std::clamp(0.1f + moved / 20.0f, 0.1f, 0.6f);
    // D223: while lightning lights the clouds and for a little after, most of this frame (with a tenth, a flash of a
    // fifth of a second hardly showed in them before it was gone).
    if (k.flash[3] > 0.003f) cloud_flash_at_ = in.seconds;
    if (in.seconds >= cloud_flash_at_ && in.seconds - cloud_flash_at_ < 0.6) k.misc[3] = std::max(k.misc[3], 0.8f);
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto draw = [&](ITextureView* target, uint32_t width, uint32_t height, IPipelineState* pso, IShaderResourceBinding* srb) {
    context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  auto draw2 = [&](ITextureView* first, ITextureView* second, uint32_t width, uint32_t height, IPipelineState* pso,
                   IShaderResourceBinding* srb) {
    ITextureView* both[2] = {first, second};
    context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  auto set = [](IShaderResourceBinding* srb, const char* name, IDeviceObject* object) {
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
  };
  if (in.debug != 1) {
    set(cloud_srb_, "SkyConstants", constants_);
    set(cloud_srb_, "shapeTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "detailTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "cloudDepthTex", in.depth_srv);
    set(cloud_srb_, "stormCloudTex", StormCloudView(in));  // D229
    set(cloud_srb_, "stormConvTex", StormCloudView(in, true));
    set(cloud_srb_, "cloudMassTex", in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));  // D232
    renderer::SkySectionBegin(0);
    draw2(clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), where_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
          in.checker_clouds ? (cw + 1) / 2 : cw, ch, cloud_pso_, cloud_srb_);
    renderer::SkySectionEnd(0);
    // BF_CLOUD_CHECK=1 (tests): every 60th march made again the old way (gale.y, z and w 1: the shape, the column's depth and the bands' noises for every
    // sample) from the same constants, both read back and compared (the march's two outputs, 16 bit floats).
    static const bool cloud_check = [] {
      const char* v = std::getenv("BF_CLOUD_CHECK");
      return v && *v == '1';
    }();
    if (cloud_check && (cloud_check_count_++ % 60) == 0) {
      bool ok = true;
      for (RefCntAutoPtr<ITexture>* t : {std::addressof(cloud_staging_[0]), std::addressof(cloud_staging_[1]),
                                          std::addressof(cloud_staging_[2]), std::addressof(cloud_staging_[3])}) {
        if (*t && (*t)->GetDesc().Width == cw && (*t)->GetDesc().Height == ch) continue;
        t->Release();
        TextureDesc d;
        d.Name = "NativeXRenderer clouds check";
        d.Type = RESOURCE_DIM_TEX_2D;
        d.Width = cw, d.Height = ch, d.Format = TEX_FORMAT_RGBA16_FLOAT;
        d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
        device_->CreateTexture(d, nullptr, &(*t));
        if (!*t) ok = false;
      }
      if (ok) {
        context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs c0(clouds_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        CopyTextureAttribs w0(where_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[1], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->CopyTexture(c0), context->CopyTexture(w0);
        SkyConstantBlock old = k;
        old.gale[1] = 1.0f, old.gale[2] = 1.0f, old.gale[3] = 1.0f;
        void* data = nullptr;
        context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
        std::memcpy(data, &old, sizeof(old));
        context->UnmapBuffer(constants_, MAP_WRITE);
        draw2(clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), where_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
              in.checker_clouds ? (cw + 1) / 2 : cw, ch, cloud_pso_, cloud_srb_);
        context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs c1(clouds_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[2], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        CopyTextureAttribs w1(where_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[3], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->CopyTexture(c1), context->CopyTexture(w1);
        context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
        std::memcpy(data, &k, sizeof(k));
        context->UnmapBuffer(constants_, MAP_WRITE);
        context->WaitForIdle();
        uint64_t differ[2] = {0, 0};
        for (int pair = 0; pair < 2; ++pair) {
          MappedTextureSubresource ma, mb;
          context->MapTextureSubresource(cloud_staging_[pair], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, ma);
          context->MapTextureSubresource(cloud_staging_[pair + 2], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mb);
          if (ma.pData && mb.pData) {
            const uint32_t bytes = std::min<uint32_t>(uint32_t(std::min<uint64_t>(ma.Stride, mb.Stride)), cw * 8);
            for (uint32_t y = 0; y < ch; ++y) {
              const uint8_t* pa = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride;
              const uint8_t* pb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride;
              if (std::memcmp(pa, pb, bytes) == 0) continue;
              for (uint32_t x = 0; x + 8 <= bytes; x += 8) differ[pair] += std::memcmp(pa + x, pb + x, 8) != 0 ? 1 : 0;
            }
          }
          if (ma.pData) context->UnmapTextureSubresource(cloud_staging_[pair], 0, 0);
          if (mb.pData) context->UnmapTextureSubresource(cloud_staging_[pair + 2], 0, 0);
        }
        REXLOG_INFO("[native_x_renderer] sky: clouds check: {}x{}, coverage {:.2f}: {} texels of the clouds and {} of "
                    "where they are differ",
                    cw, ch, k.cloud[0], differ[0], differ[1]);
      }
    }
    // Blended with the frames before, into the other of the two kept textures.
    history_now_ ^= 1;
    set(resolve_srb_, "SkyConstants", constants_);
    set(resolve_srb_, "cloudTex", clouds_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "historyTex", history_[history_now_ ^ 1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "whereTex", where_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "whereHistoryTex", where_history_[history_now_ ^ 1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    renderer::SkySectionBegin(1);
    draw2(history_[history_now_]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
          where_history_[history_now_]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), cw, ch, resolve_pso_, resolve_srb_);
    renderer::SkySectionEnd(1);
    history_valid_ = true;
    clouds_fresh_ = in.debug == 0;
    std::memcpy(last_forward_, in.forward, sizeof(last_forward_));
    std::memcpy(last_to_ndc_, in.to_ndc, sizeof(last_to_ndc_));
  }
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  set(sky_srb_, "SkyConstants", constants_);
  set(sky_srb_, "weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "depthTex", in.depth_srv);
  set(sky_srb_, "cloudTex", history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "shapeDebugTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "detailDebugTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  // The view's part of the colour only (its texture may be larger).
  renderer::SkySectionBegin(2);
  draw(target, in.width, in.height, sky_pso_, sky_srb_);
  renderer::SkySectionEnd(2);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

}  // namespace native_x_renderer
