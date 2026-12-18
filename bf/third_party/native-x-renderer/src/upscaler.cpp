// NativeXRenderer - temporal antialiasing through NVIDIA DLSS (see upscaler.h).

#include "upscaler.h"

#include "gtao.h"  // GtaoProjection (D827)

#include <rex/logging.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "GraphicsAccessories.hpp"
#include "fsr.h"
#include "taa.h"
#include "xess.h"
#include "glsl.h"
#include "motion.h"

// The interfaces even without DLSS (Linux): the class keeps empty pointers to them, and their destructor needs the
// types.
#include "SuperResolution.h"
#include "SuperResolutionFactory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "version.lib")
#else
#include <fstream>
#endif

namespace native_x_renderer {

using namespace Diligent;

namespace {

// The DLSS runtime the process loaded, with its file version (D805): NVIDIA's NGX loads the newest it is allowed to,
// ours beside the executable or the NVIDIA app's override from the driver's store, so the log says which one runs.
std::string LoadedDlssRuntimes() {
  std::string out;
#if defined(_WIN32)
  HMODULE modules[1024];
  DWORD needed = 0;
  if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return out;
  for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 1024; ++i) {
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(modules[i], path, MAX_PATH)) continue;
    std::wstring p(path);
    std::wstring lower(p);
    for (wchar_t& c : lower) c = c == wchar_t(92) ? L'/' : towlower(c);  // the separators as '/'
    if (lower.find(L"nvngx_dlss") == std::wstring::npos && lower.find(L"/ngx/models/") == std::wstring::npos) continue;
    std::string version = "?";
    DWORD handle = 0, size = GetFileVersionInfoSizeW(path, &handle);
    std::vector<uint8_t> info(size);
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT length = 0;
    if (size && GetFileVersionInfoW(path, 0, size, info.data()) &&
        VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) && fixed) {
      version = fmt::format("{}.{}.{}.{}", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS),
                            HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS));
    }
    std::string narrow;
    for (wchar_t c : p) narrow += c == wchar_t(92) ? '/' : c < 128 ? char(c) : '?';
    // Only the file's own name and the store's folders: no user names in the log.
    const size_t models = lower.find(L"/ngx/models/");
    const size_t slash = narrow.find_last_of('/');
    const std::string shown = models != std::wstring::npos ? "NVIDIA's store: " + narrow.substr(models + 1)
                                                            : narrow.substr(slash == std::string::npos ? 0 : slash + 1);
    out += (out.empty() ? "" : "; ") + shown + " " + version;
  }
#else
  std::ifstream maps("/proc/self/maps");
  std::string line;
  while (std::getline(maps, line)) {
    const size_t at = line.find("libnvidia-ngx-dlss");
    if (at == std::string::npos) continue;
    const size_t slash = line.find_last_of('/');
    const std::string name = line.substr(slash == std::string::npos ? at : slash + 1);
    if (out.find(name) == std::string::npos) out += (out.empty() ? "" : "; ") + name;
  }
#endif
  return out.empty() ? std::string("none found") : out;
}

constexpr TEXTURE_FORMAT kMotionFormat = kMotionVectorFormat;

// The motion vectors: from a pixel's depth (the jitter taken out), where the last frame's matrix put the same point. In
// host pixels, from this frame's position to the last frame's, as DLSS takes them. One matrix takes this frame's clip
// position to the last frame's: this frame's matrix inverted, then the last frame's, multiplied on the CPU in double
// precision (D117). The game's matrices are rows for a row vector (clip = position * M); loaded as a GLSL mat4
// (columns), M * v computes that product.
constexpr const char* kMotionVS = R"(#version 450
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr const char* kMotionPS = R"(#version 450
layout(set = 0, binding = 0) uniform MotionConstants {
  mat4 reprojection;  // clip, this frame -> clip, the last frame
  vec4 size;          // width, height, 1 / width, 1 / height
  vec4 jitter;        // this frame's, in pixels (x right, y down)
  vec4 depth_range;   // the depth at the near plane, at the far plane (reversed if near > far)
  vec4 world_range;   // D824: the world's (the camera vote's) near and far depth, z 1 when known
  vec4 projections;   // D827: the world's projection's a, b (clip z = a x view z + b, w = view z), the weapon's
  vec4 encode;        // D827: the depth copy's near and far, 1 when the world's projection is known, the weapon's
  vec4 weapon_range;  // D827: the weapon's depth range
};
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform sampler2D worldTex;
layout(location = 0) out vec2 out_motion;
// D827: a pixel of the world: its depth is the world's copy's (D824's combined depth took the nearer of the two; the
// first-person weapon's are nearer). Its projection's z by the world's range, and not clamped below 0: Battlefield 1943's
// world projection has its z 0 plane at about 21 m and does not clip there, everything nearer is stored above the near
// plane's depth (0.0047 to about 0.014) and its z is below 0, which the reprojection takes as it is (a projective
// matrix). D824 took those for the weapon's range and clamped them to the far plane: the ground and everything within
// about 21 m had no parallax.
bool WorldPixel(float stored, ivec2 pixel) {
  return world_range.z > 0.5 && stored == texelFetch(worldTex, pixel, 0).r;
}
// (D823: an infinity or a NaN has every exponent bit set. A bit test, as the GLSL is compiled without NaN-preserving
// controls and isnan() may be folded away.)
bool Finite(float x) { return (floatBitsToUint(x) & 0x7F800000u) != 0x7F800000u; }
void main() {
  ivec2 pixel = ivec2(gl_FragCoord.xy);
  // The stored depth back to the projection's z (0 at the near plane, 1 at the far one): the world's by its own range
  // (below 0 nearer than its z 0 plane), the rest (the weapon) within its range.
  float stored = texelFetch(depthTex, pixel, 0).r;
  float depth;
  if (WorldPixel(stored, pixel)) {
    depth = (stored - world_range.x) / (world_range.y - world_range.x);
    depth = Finite(depth) ? clamp(depth, -1.0e4, 1.0) : 1.0;
  } else {
    depth = (stored - depth_range.x) / (depth_range.y - depth_range.x);
    depth = Finite(depth) ? clamp(depth, 0.0, 1.0) : 1.0;
  }
  vec2 uv = (vec2(pixel) + 0.5 - jitter.xy) * size.zw;
  vec4 last = reprojection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
  // D823: a point at or behind the last frame's camera plane (w 0 or below: beside it, a respawn) has no place in the
  // last frame: no motion, rather than an infinity or a NaN that every provider (DLSS, FSR, XeSS, TAA, frame
  // generation) would carry into its history. At most a screen's width and height.
  vec2 motion = vec2(0.0);
  if (last.w > 1e-6) {
    vec2 last_uv = vec2(last.x / last.w * 0.5 + 0.5, 0.5 - last.y / last.w * 0.5);
    motion = (last_uv - uv) * size.xy;
    motion = Finite(motion.x) && Finite(motion.y) ? clamp(motion, -size.xy, size.xy) : vec2(0.0);
  }
  out_motion = motion;
}
)";

// FSR 3.1 (D116): the view's depth as R32_FLOAT, FidelityFX's Vulkan backend making its own views of the images it
// gets (a depth-stencil image would need its depth aspect). 0 at the near plane, 1 at the far one.
// D827: with the world's projection known, the distance itself put into one ordinary projection (near encode.x, far
// encode.y, FSR's camera told the same): the world's own projection puts everything within about 21 m below 0, which the
// copy clamped (FSR saw the near ground, the walls and the bushes at one depth), and the weapon's has its own range.
constexpr const char* kDepthCopyPS = R"(#version 450
layout(set = 0, binding = 0) uniform MotionConstants {
  mat4 reprojection;
  vec4 size;
  vec4 jitter;
  vec4 depth_range;
  vec4 world_range;
  vec4 projections;
  vec4 encode;
  vec4 weapon_range;
};
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform sampler2D worldTex;
layout(location = 0) out float out_depth;
bool Finite(float x) { return (floatBitsToUint(x) & 0x7F800000u) != 0x7F800000u; }
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  float stored = texelFetch(depthTex, p, 0).r;
  const bool world = world_range.z > 0.5 && stored == texelFetch(worldTex, p, 0).r;
  float depth = 1.0;
  if (world && encode.z > 0.5) {
    float z = (stored - world_range.x) / (world_range.y - world_range.x);
    float distance = projections.y / (z - projections.x);
    depth = distance > 0.0 ? encode.y / (encode.y - encode.x) * (1.0 - encode.x / distance) : 1.0;
  } else if (!world && encode.w > 0.5) {
    float z = (stored - weapon_range.x) / (weapon_range.y - weapon_range.x);
    float distance = projections.w / (z - projections.z);
    depth = distance > 0.0 ? encode.y / (encode.y - encode.x) * (1.0 - encode.x / distance) : 1.0;
  } else {
    vec2 r = world ? world_range.xy : depth_range.xy;
    depth = (stored - r.x) / (r.y - r.x);
  }
  // Within 0 to 1 (D823), the far plane for a value that is not finite.
  out_depth = Finite(depth) ? clamp(depth, 0.0, 1.0) : 1.0;
}
)";

// D824: the view's depth with the world's put back. On foot Battlefield 1943 clears the depth before it draws the
// first-person weapon (D162, D489), so at the upscale the view's depth held the weapon alone: the motion vectors took
// every world pixel for the far plane (no parallax when the player moves), the objects' own motion (D48, depth tested
// equal to what each draw wrote) was drawn for none of the world's objects, and DLSS, FSR 3.1 and XeSS were given a
// world without depth. The nearer of the view's depth and the world's copy from before the clear (D162's), written as
// depth into a target of the view's depth format: the motion vectors, the objects' motion, the depth copy and DLSS take
// it in place of the view's.
constexpr const char* kCombinePS = R"(#version 450
layout(set = 0, binding = 0) uniform MotionConstants {
  mat4 reprojection;
  vec4 size;
  vec4 jitter;
  vec4 depth_range;
  vec4 world_range;
};
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(set = 0, binding = 2) uniform sampler2D worldTex;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  float v = texelFetch(depthTex, p, 0).r, w = texelFetch(worldTex, p, 0).r;
  gl_FragDepth = world_range.x > world_range.y ? max(v, w) : min(v, w);  // the nearer (reversed: the larger)
}
)";

// D825: the reactive mask (AMD's FSR 3.1 guide; DLSS's bias-current-colour mask; Intel's responsive pixel mask): how
// much each pixel should take this frame's colour over its history. Battlefield 1943's blended draws (smoke, dust,
// fire, explosions, muzzle flashes, tracers) have no motion of their own: without the mask the upscalers drag them
// along as ghosts. The mask is the change those draws made: the colour at the end of the view's opaque draws (kept by
// KeepOpaque) against the colour at the upscale point before our own passes (the late sky, the fog, the weather), the
// largest channel's difference times a scale, at most 0.9 (AMD's ceiling). Not where something was drawn over with
// depth after the opaque end (the first-person weapon: the view's depth nearer than the world's copy from before it),
// and not the sky: Battlefield 1943 draws its sky after the opaque end, so every sky pixel changed, and a reactive sky
// takes the history from what is thin against it (the power lines, the palms' fronds; run t17's mask). The sky is where
// the world's copy still holds the far plane. D834 (on by default): the reference is instead the colour kept just
// before the frame's first effect draw, after the sky, so every pixel is compared, the sky's too (flak, tracers and
// smoke against it), and a frame with no effect draw has an empty mask.
constexpr const char* kReactivePS = R"(#version 450
layout(set = 0, binding = 0) uniform ReactiveConstants {
  vec4 params;  // the scale, the ceiling, 1 for reversed depth (near above far), 1 when the depths are given
  vec4 sky;     // the world's far plane depth, 1 when known, 1 when the colour before the effects was kept (D834),
                // 1 for D837's mode: the scale (at most the ceiling) where skyTex's red (the sea's mask: its depth there,
                // 0 elsewhere) is not 0
  vec4 near_a;  // D830: the world's depth range (z 0, z 1) and its projection's a, b (clip z = a x distance + b)
  vec4 near_b;  // D830: the distance under which a pixel is the first-person weapon's, 1 when known
};
layout(set = 0, binding = 1) uniform sampler2D opaqueTex;
layout(set = 0, binding = 2) uniform sampler2D colorTex;
layout(set = 0, binding = 3) uniform sampler2D worldTex;
layout(set = 0, binding = 4) uniform sampler2D viewTex;
layout(set = 0, binding = 5) uniform sampler2D skyTex;
layout(location = 0) out float out_reactive;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  if (sky.w > 0.5) {
    out_reactive = texelFetch(skyTex, p, 0).r != 0.0 ? clamp(params.x, 0.0, params.y) : 0.0;
    return;
  }
  if (params.w > 0.5) {
    float w = texelFetch(worldTex, p, 0).r, v = texelFetch(viewTex, p, 0).r;
    if (params.z > 0.5 ? v > w : v < w) {
      out_reactive = 0.0;
      return;
    }
    // The sky, drawn after the opaque end: 0, unless the colour before the effects was kept (D834).
    if (sky.z < 0.5 && sky.y > 0.5 && abs(w - sky.x) <= 1e-7) {
      out_reactive = 0.0;
      return;
    }
    // D830: the weapon by its distance (its depth is often in the world's copy too: drawn before the opaque end, its
    // colour after it). The world's projection gives the weapon's distance as its own does (run t29: 0.45 m both).
    if (near_b.y > 0.5) {
      float distance = near_a.w / ((v - near_a.x) / (near_a.y - near_a.x) - near_a.z);
      if (distance > 0.0 && distance < near_b.x) {
        out_reactive = 0.0;
        return;
      }
    }
  }
  vec3 d = abs(texelFetch(colorTex, p, 0).rgb - (sky.z > 0.5 ? texelFetch(skyTex, p, 0).rgb : texelFetch(opaqueTex, p, 0).rgb));
  float r = max(d.r, max(d.g, d.b)) * params.x;
  out_reactive = (floatBitsToUint(r) & 0x7F800000u) != 0x7F800000u ? clamp(r, 0.0, params.y) : 0.0;
}
)";

struct MotionConstants {
  float reprojection[16];
  float size[4];
  float jitter[4];
  float depth_range[4];
  float world_range[4];   // D824
  float projections[4];   // D827: the world's a, b, the weapon's a, b
  float encode[4];        // D827: the depth copy's near, far; the world's projection known, the weapon's
  float weapon_range[4];  // D827
};

float Halton(uint32_t index, uint32_t base) {
  float result = 0.0f, fraction = 1.0f;
  while (index) {
    fraction /= float(base);
    result += fraction * float(index % base);
    index /= base;
  }
  return result;
}

// The inverse of a 4x4 matrix (rows); false if it is singular.
bool Invert(const std::array<float, 16>& m, double out[16]) {
  double a[4][8];
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      a[r][c] = m[r * 4 + c];
      a[r][c + 4] = r == c ? 1.0 : 0.0;
    }
  }
  for (int c = 0; c < 4; ++c) {
    int pivot = c;
    for (int r = c + 1; r < 4; ++r) {
      if (std::abs(a[r][c]) > std::abs(a[pivot][c])) pivot = r;
    }
    if (std::abs(a[pivot][c]) < 1e-12) return false;
    if (pivot != c) std::swap(a[pivot], a[c]);
    double scale = 1.0 / a[c][c];
    for (int k = 0; k < 8; ++k) a[c][k] *= scale;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      double factor = a[r][c];
      for (int k = 0; k < 8; ++k) a[r][k] -= factor * a[c][k];
    }
  }
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
  }
  return true;
}

}  // namespace

void CameraFromViewProjection(const std::array<float, 16>& m, float& near_plane, float& far_plane, float& fov_y) {
  double y[4], z[4], w[4];
  for (int r = 0; r < 4; ++r) {
    y[r] = m[r * 4 + 1];
    z[r] = m[r * 4 + 2];
    w[r] = m[r * 4 + 3];
  }
  double ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
  double yy = y[0] * y[0] + y[1] * y[1] + y[2] * y[2];
  if (ww < 1e-12 || yy < 1e-12) return;
  double a = (z[0] * w[0] + z[1] * w[1] + z[2] * w[2]) / ww;
  double b = z[3] - a * w[3];
  if (std::abs(a) < 1e-9 || std::abs(1.0 - a) < 1e-9) return;
  double n = -b / a, f = b / (1.0 - a);
  if (n > f) std::swap(n, f);
  if (!(n > 0.0) || !(f > n) || !std::isfinite(f)) return;
  near_plane = float(n);
  far_plane = float(f);
  fov_y = float(2.0 * std::atan(std::sqrt(ww / yy)));
}

namespace {

// D811: how far the reprojection (this frame's clip position to the last frame's, rows, as Apply makes it) carries the
// picture: the median move, in normalized device units (the picture is 2 wide), of a 3 x 3 grid of points at several
// depths. With the view's matrix the depths are those of 40 and 200 units' view distance; without it (Battlefield's
// views come without one) a spread of depth values in both directions (0 or 1 at the near plane). A point that lands
// behind the last camera counts as moved across the whole picture.
double ReprojectionMove(const Mat4d& m, const std::array<float, 16>& view_projection) {
  // (Fixed arrays: called once or twice an upscaled frame, D817.)
  std::array<double, 6> depths{};
  size_t depth_count = 0;
  double w[4], z[4];
  for (int r = 0; r < 4; ++r) z[r] = view_projection[r * 4 + 2], w[r] = view_projection[r * 4 + 3];
  const double ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
  if (ww >= 1e-12) {
    // The clip z of a point at view distance d, over its w (= d): a + b / d (CameraFromViewProjection's a and b).
    const double a = (z[0] * w[0] + z[1] * w[1] + z[2] * w[2]) / ww;
    const double b = z[3] - a * w[3];
    float near_plane = 0.1f, far_plane = 1000.0f, fov = 1.0f;
    CameraFromViewProjection(view_projection, near_plane, far_plane, fov);
    for (double d : {40.0, 200.0})
      depths[depth_count++] = a + b / std::clamp(d, double(near_plane) * 4.0, double(far_plane) * 0.5);
  } else {
    depths = {0.001, 0.01, 0.1, 0.9, 0.99, 0.999};
    depth_count = 6;
  }
  std::array<double, 6 * 9> moves{};
  size_t count = 0;
  for (size_t di = 0; di < depth_count; ++di) {
    const double zc = depths[di];
    for (double y : {-0.6, 0.0, 0.6}) {
      for (double x : {-0.6, 0.0, 0.6}) {
        const double v[4] = {x, y, zc, 1.0};
        double o[4] = {};
        for (int c = 0; c < 4; ++c)
          for (int k = 0; k < 4; ++k) o[c] += v[k] * m[k * 4 + c];
        if (!(o[3] > 1e-9) || !std::isfinite(o[0]) || !std::isfinite(o[1])) {
          moves[count++] = 4.0;
          continue;
        }
        moves[count++] = std::hypot(o[0] / o[3] - x, o[1] / o[3] - y);
      }
    }
  }
  std::nth_element(moves.begin(), moves.begin() + count / 2, moves.begin() + count);
  return moves[count / 2];
}

RefCntAutoPtr<ITexture> CreateTexture(IRenderDevice* device, const char* name, uint32_t width, uint32_t height,
                                      TEXTURE_FORMAT format, BIND_FLAGS bind) {
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = width;
  desc.Height = height;
  desc.Format = format;
  desc.BindFlags = bind;
  RefCntAutoPtr<ITexture> texture;
  device->CreateTexture(desc, nullptr, &texture);
  return texture;
}

RefCntAutoPtr<IShader> CreateShader(IRenderDevice* device, SHADER_TYPE type, const char* source, const char* name) {
  RefCntAutoPtr<IShader> shader;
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

}  // namespace

Upscaler::Upscaler() = default;
Upscaler::~Upscaler() = default;

float Upscaler::Ratio(Provider provider, Mode mode) {
  if (provider == Provider::kXess) {
    switch (mode) {
      case Mode::kDlaa: return 1.0f;
      case Mode::kUltraQualityPlus: return 1.3f;
      case Mode::kUltraQuality: return 1.5f;
      case Mode::kQuality: return 1.7f;
      case Mode::kBalanced: return 2.0f;
      case Mode::kPerformance: return 2.3f;
      case Mode::kUltraPerformance: return 3.0f;
    }
    return 1.0f;
  }
  switch (mode) {
    case Mode::kDlaa: return 1.0f;
    case Mode::kQuality:
    case Mode::kUltraQualityPlus:
    case Mode::kUltraQuality: return 1.5f;
    case Mode::kBalanced: return 1.7f;
    case Mode::kPerformance: return 2.0f;
    case Mode::kUltraPerformance: return 3.0f;
  }
  return 1.0f;
}

const char* Upscaler::ModeName(Provider provider, Mode mode) {
  if (provider == Provider::kTaa) return "TAA";
  if (provider == Provider::kXess) {  // Intel's names (D807)
    switch (mode) {
      case Mode::kDlaa: return "XeSS Native AA";
      case Mode::kUltraQualityPlus: return "XeSS Ultra Quality Plus";
      case Mode::kUltraQuality: return "XeSS Ultra Quality";
      case Mode::kQuality: return "XeSS Quality";
      case Mode::kBalanced: return "XeSS Balanced";
      case Mode::kPerformance: return "XeSS Performance";
      case Mode::kUltraPerformance: return "XeSS Ultra Performance";
    }
    return "XeSS";
  }
  if (provider == Provider::kFsr) {
    const bool four = fsr_generation >= 4;
    switch (mode) {
      case Mode::kDlaa: return four ? "FSR 4 Native AA" : "FSR 3.1 Native AA";
      case Mode::kQuality: return four ? "FSR 4 Quality" : "FSR 3.1 Quality";
      case Mode::kBalanced: return four ? "FSR 4 Balanced" : "FSR 3.1 Balanced";
      case Mode::kPerformance: return four ? "FSR 4 Performance" : "FSR 3.1 Performance";
      case Mode::kUltraPerformance: return four ? "FSR 4 Ultra Performance" : "FSR 3.1 Ultra Performance";
      default: break;
    }
    return four ? "FSR 4" : "FSR 3.1";
  }
  switch (mode) {
    case Mode::kDlaa: return "DLAA";
    case Mode::kQuality: return "DLSS Quality";
    case Mode::kBalanced: return "DLSS Balanced";
    case Mode::kPerformance: return "DLSS Performance";
    case Mode::kUltraPerformance: return "DLSS Ultra Performance";
    default: break;
  }
  return "DLSS";
}

void Upscaler::Release() {
  dlss_.Release();
  if (fsr_) fsr_->Release();
  if (xess_) xess_->Release();
  if (taa_) taa_->Release();
  motion_.Release();
  output_.Release();
  depth_copy_.Release();
  // D842: the image sized resources added since (D824's combined depth, D825's opaque colour and reactive mask, D834's
  // colour before the effects) too, and the reactive passes' bindings that hold the last of them (made again at the
  // next use). Left, an upscaler switched off in a match kept about 100 MB at 1440p (FXAA after DLAA: 953 MB used
  // against 870 before any upscaler).
  combined_.Release();
  opaque_.Release();
  effects_kept_.Release();
  reactive_.Release();
  reactive_srb_.Release();
  reactive_pso_.Release();
  reactive_max_srb_.Release();
  reactive_max_pso_.Release();
  opaque_frame_ = reactive_frame_ = effects_kept_frame_ = weather_kept_frame_ = UINT32_MAX;
  available_ = false;
  failed_ = false;
  last_applied_frame_ = UINT32_MAX;
  last_depth_inverted_ = -1;
  frame_inputs_ = {};
}

bool Upscaler::Initialize(IRenderDevice* device, uint32_t output_width, uint32_t output_height, Mode mode,
                          Provider provider) {
  Release();
  device_ = device;
  mode_ = mode;
  provider_ = provider;
  output_size_[0] = input_size_[0] = output_width;
  output_size_[1] = input_size_[1] = output_height;
  if (!(provider_ != Provider::kDlss ? InitializeFsr(output_width, output_height)
                                    : InitializeDlss(output_width, output_height))) {
    return false;
  }

  // The motion vector pass, and FSR's depth copy: full-screen passes reading the view's depth (point sampled). Made
  // once: a live switch keeps them (D804).
  if (motion_srb_ && depth_copy_srb_) {
    available_ = true;
    NextFrame();
    return true;
  }
  BufferDesc constants;
  constants.Name = "NativeXRenderer motion vector constants";
  constants.Size = sizeof(MotionConstants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  RefCntAutoPtr<IShader> vs = CreateShader(device, SHADER_TYPE_VERTEX, kMotionVS, "NativeXRenderer motion vectors VS");
  RefCntAutoPtr<IShader> ps = CreateShader(device, SHADER_TYPE_PIXEL, kMotionPS, "NativeXRenderer motion vectors PS");
  auto depth_pass = [&](RefCntAutoPtr<IPipelineState>& pso, RefCntAutoPtr<IShaderResourceBinding>& srb,
                        const char* name, IShader* pixel, TEXTURE_FORMAT format) {
    if (!constants_ || !vs || !pixel) return;
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs;
    info.pPS = pixel;
    // D827: the world's depth copy too (to tell the world's pixels from the weapon's).
    ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_PIXEL, "depthTex", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                              {SHADER_TYPE_PIXEL, "worldTex", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "depthTex", point}, {SHADER_TYPE_PIXEL, "worldTex", point}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
    info.PSODesc.ResourceLayout.Variables = variables;
    info.PSODesc.ResourceLayout.NumVariables = 2;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 2;
    device->CreateGraphicsPipelineState(info, &pso);
    if (pso) {
      pso->GetStaticVariableByName(SHADER_TYPE_PIXEL, "MotionConstants")->Set(constants_);
      pso->CreateShaderResourceBinding(&srb, true);
    }
  };
  depth_pass(motion_pso_, motion_srb_, "NativeXRenderer motion vectors", ps, kMotionFormat);
  if (!motion_srb_) {
    REXLOG_ERROR("[native_x_renderer] {}: the motion vector pass could not be set up", Name());
    return false;
  }
  {
    RefCntAutoPtr<IShader> depth_ps =
        CreateShader(device, SHADER_TYPE_PIXEL, kDepthCopyPS, "NativeXRenderer FSR depth copy PS");
    depth_pass(depth_copy_pso_, depth_copy_srb_, "NativeXRenderer FSR depth copy", depth_ps, TEX_FORMAT_R32_FLOAT);
    if (!depth_copy_srb_) {
      REXLOG_ERROR("[native_x_renderer] {}: the depth copy pass could not be set up", Name());
      return false;
    }
  }
  available_ = true;
  NextFrame();
  return true;
}

bool Upscaler::InitializeFsr(uint32_t output_width, uint32_t output_height) {
  // The providers' objects are kept across live switches (D804): their libraries load once.
  if (provider_ == Provider::kTaa) {
    if (!taa_) taa_ = std::make_unique<Taa>();
    if (!taa_->Load(device_)) return false;
    mode_ = Mode::kDlaa;  // at the render resolution only
  } else if (provider_ == Provider::kXess) {
    if (!xess_) xess_ = std::make_unique<Xess>();
    if (!xess_->Load(device_)) return false;
  } else {
    if (!fsr_) fsr_ = std::make_unique<Fsr>();
    fsr_->SetGeneration(fsr_generation);
    if (!fsr_->Load(device_)) return false;
  }
  // The modes' input sizes: the output's over the vendor's ratio (AMD's for FSR, Intel's for XeSS, D807).
  static constexpr Mode kOrder[] = {Mode::kDlaa, Mode::kUltraQualityPlus, Mode::kUltraQuality, Mode::kQuality,
                                    Mode::kBalanced, Mode::kPerformance, Mode::kUltraPerformance};
  std::string modes;
  for (Mode m : kOrder) {
    if (provider_ != Provider::kXess && (m == Mode::kUltraQualityPlus || m == Mode::kUltraQuality)) continue;
    const float ratio = Ratio(provider_, m);
    const uint32_t width = std::max(1u, uint32_t(float(output_width) / ratio));
    const uint32_t height = std::max(1u, uint32_t(float(output_height) / ratio));
    if (!modes.empty()) modes += ", ";
    modes += fmt::format("{} {}x{}", ModeName(provider_, m), width, height);
    if (m == mode_) {
      input_size_[0] = std::min(width, output_width);
      input_size_[1] = std::min(height, output_height);
    }
  }
  REXLOG_INFO("[native_x_renderer] {} available; for a {}x{} output: {}",
              provider_ == Provider::kTaa    ? "TAA"
              : provider_ == Provider::kXess ? "XeSS"
              : fsr_generation >= 4          ? "FSR 4"
                                             : "FSR 3.1",
              output_width,
              output_height, modes);
  // AMD's jitter phases for the ratio (8 for native AA).
  jitter_phases_ = Fsr::JitterPhases(input_size_[0], output_size_[0]);
  return true;
}

bool Upscaler::InitializeDlss(uint32_t output_width, uint32_t output_height) {
#if NATIVE_X_RENDERER_DLSS
  IRenderDevice* device = device_;
  Mode mode = mode_;
  // NGX starts once (DiligentCore's factory): a live switch keeps it (D804).
  if (!factory_) {
    SuperResolutionFactoryCreateInfo create_info;
    create_info.pDevice = device;
    CreateSuperResolutionFactory(create_info, &factory_);
  }
  if (!factory_) {
    REXLOG_WARN("[native_x_renderer] DLSS: DiligentCore's super resolution factory could not be created");
    return false;
  }
  Uint32 count = 0;
  factory_->EnumerateVariants(count, nullptr);
  std::vector<SuperResolutionInfo> variants(count);
  factory_->EnumerateVariants(count, variants.data());
  const SuperResolutionInfo* dlss = nullptr;
  for (const SuperResolutionInfo& variant : variants) {
    if (variant.Type == SUPER_RESOLUTION_TYPE_TEMPORAL &&
        std::string_view(variant.Name).find("DLSS") != std::string_view::npos) {
      dlss = &variant;
    }
  }
  if (!dlss) {
    REXLOG_INFO("[native_x_renderer] DLSS: not available on this GPU or driver ({} other upscalers)", count);
    return false;
  }
  static_assert(sizeof(variant_) == sizeof(INTERFACE_ID));
  std::memcpy(variant_.data(), &dlss->VariantId, sizeof(variant_));
  // The input sizes NGX recommends for each quality mode, for this output (the upscaling modes, later).
  static constexpr struct {
    Mode mode;
    SUPER_RESOLUTION_OPTIMIZATION_TYPE type;
    const char* name;
  } kModes[] = {{Mode::kQuality, SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_QUALITY, "quality"},
                {Mode::kBalanced, SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED, "balanced"},
                {Mode::kPerformance, SUPER_RESOLUTION_OPTIMIZATION_TYPE_HIGH_PERFORMANCE, "performance"},
                {Mode::kUltraPerformance, SUPER_RESOLUTION_OPTIMIZATION_TYPE_MAX_PERFORMANCE, "ultra performance"}};
  std::string modes;
  for (const auto& entry : kModes) {
    SuperResolutionSourceSettingsAttribs attribs;
    attribs.VariantId = dlss->VariantId;
    attribs.OutputWidth = output_width;
    attribs.OutputHeight = output_height;
    attribs.OptimizationType = entry.type;
    SuperResolutionSourceSettings settings;
    factory_->GetSourceSettings(attribs, settings);
    if (!modes.empty()) modes += ", ";
    modes += fmt::format("{} {}x{}", entry.name, settings.OptimalInputWidth, settings.OptimalInputHeight);
    if (entry.mode == mode && settings.OptimalInputWidth && settings.OptimalInputHeight) {
      input_size_[0] = std::min(settings.OptimalInputWidth, output_width);
      input_size_[1] = std::min(settings.OptimalInputHeight, output_height);
      optimization_type_ = uint8_t(entry.type);
    }
  }
  bool native = (dlss->TemporalCapFlags & SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE) != 0;
  REXLOG_INFO("[native_x_renderer] DLSS available ({}{}); for a {}x{} output: {}", dlss->Name,
              native ? ", native resolution (DLAA)" : "", output_width, output_height, modes);
  if (mode == Mode::kDlaa && !native) return false;
  if (mode != Mode::kDlaa && !upscales()) {
    REXLOG_WARN("[native_x_renderer] DLSS: no input resolution for {}; DLAA instead", Name());
    mode_ = Mode::kDlaa;
    if (!native) return false;
  }
  // The jitter's phases: 8 per output pixel per input pixel (NVIDIA's guide), and 64 at least.
  double ratio = double(output_size_[0]) * output_size_[1] / (double(input_size_[0]) * input_size_[1]);
  jitter_phases_ = std::max(64u, uint32_t(std::ceil(8.0 * ratio)));
  return true;
#else
  (void)output_width;
  (void)output_height;
  REXLOG_INFO("[native_x_renderer] DLSS: not in this build");
  return false;
#endif
}

Upscaler::Stats Upscaler::TakeStats() {
  Stats out = stats_;
  const uint32_t made = (fsr_ ? fsr_->contexts_made() : 0) + (xess_ ? xess_->contexts_made() : 0);
  out.provider_made += made - provider_made_seen_;
  provider_made_seen_ = made;
  out.gpu = gpu_span_.Take();
  out.provider_gpu = provider_span_.Take();
  for (int i = 0; i < 3; ++i) out.parts[i] = part_spans_[i].Take();
  stats_ = {};
  return out;
}

void Upscaler::NextFrame() {
  ++frame_;
  uint32_t phase = frame_ % jitter_phases_ + 1;
  jitter_[0] = Halton(phase, 2) - 0.5f;
  jitter_[1] = Halton(phase, 3) - 0.5f;
}

bool Upscaler::EnsureResources(ITexture* color, ITexture* depth, ITexture* output) {
  if (provider_ != Provider::kDlss) {
    const TextureDesc& color_desc = color->GetDesc();
    const TextureDesc& output_desc = output->GetDesc();
    if (motion_ && output_ && depth_copy_ && motion_->GetDesc().Width == color_desc.Width &&
        motion_->GetDesc().Height == color_desc.Height && output_->GetDesc().Width == output_desc.Width &&
        output_->GetDesc().Height == output_desc.Height && output_->GetDesc().Format == output_desc.Format) {
      return true;
    }
    // FSR's own context is made again by its next upscale at these sizes (fsr.cpp).
    motion_ = CreateTexture(device_, "NativeXRenderer motion vectors", color_desc.Width, color_desc.Height,
                            kMotionFormat, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
    depth_copy_ = CreateTexture(device_, "NativeXRenderer FSR depth", color_desc.Width, color_desc.Height,
                                TEX_FORMAT_R32_FLOAT, BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
    output_ = CreateTexture(device_, "NativeXRenderer FSR output", output_desc.Width, output_desc.Height,
                            output_desc.Format,
                            provider_ == Provider::kTaa ? BIND_SHADER_RESOURCE | BIND_RENDER_TARGET
                                                        : BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS);
    bool ok = motion_ && depth_copy_ && output_;
    ++stats_.resources_made;
    if (ok) {
      REXLOG_INFO("[native_x_renderer] {}: {}x{} to {}x{}, color {}, depth {}", Name(), color_desc.Width,
                  color_desc.Height, output_desc.Width, output_desc.Height,
                  GetTextureFormatAttribs(color_desc.Format).Name, GetTextureFormatAttribs(depth->GetDesc().Format).Name);
    }
    last_applied_frame_ = UINT32_MAX;  // new resources: no history
    return ok;
  }
#if NATIVE_X_RENDERER_DLSS
  const TextureDesc& color_desc = color->GetDesc();
  const TextureDesc& output_desc = output->GetDesc();
  TEXTURE_FORMAT depth_format = depth->GetDesc().Format;
  if (dlss_) {
    const SuperResolutionDesc& desc = dlss_->GetDesc();
    if (desc.InputWidth == color_desc.Width && desc.InputHeight == color_desc.Height &&
        desc.OutputWidth == output_desc.Width && desc.OutputHeight == output_desc.Height &&
        desc.ColorFormat == color_desc.Format && desc.OutputFormat == output_desc.Format &&
        desc.DepthFormat == depth_format && desc.DLSSRenderPreset == dlss_preset) {
      return true;
    }
    dlss_.Release();
  }
  SuperResolutionDesc desc;
  desc.Name = "NativeXRenderer DLSS";
  std::memcpy(&desc.VariantId, variant_.data(), sizeof(variant_));
  desc.InputWidth = color_desc.Width;
  desc.InputHeight = color_desc.Height;
  desc.OutputWidth = output_desc.Width;
  desc.OutputHeight = output_desc.Height;
  desc.ColorFormat = color_desc.Format;
  desc.OutputFormat = output_desc.Format;
  desc.DepthFormat = depth_format;
  desc.MotionFormat = kMotionFormat;
  // The model NGX picks: by the quality mode when upscaling (DiligentCore patch 0005), DLAA's otherwise.
  desc.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE(optimization_type_);
  desc.DLSSRenderPreset = dlss_preset;  // D832 (DiligentCore patch 0018)
  // No exposure of the game's own to give. DiligentCore (ComputeDLSSFeatureFlags) gives NGX its HDR and auto
  // exposure flags only for a float colour; Battlefield 1943's (RGBA8, tone mapped) is LDR and gets neither.
  desc.Flags = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
  factory_->CreateSuperResolution(desc, &dlss_);
  log_dlss_runtime_ = true;
  ++stats_.resources_made;
  ++stats_.provider_made;
  last_depth_inverted_ = -1;  // the feature itself is made at its first Execute

  auto create = [&](RefCntAutoPtr<ITexture>& texture, const char* name, const TextureDesc& size, TEXTURE_FORMAT format,
                    BIND_FLAGS bind) {
    texture.Release();
    TextureDesc texture_desc;
    texture_desc.Name = name;
    texture_desc.Type = RESOURCE_DIM_TEX_2D;
    texture_desc.Width = size.Width;
    texture_desc.Height = size.Height;
    texture_desc.Format = format;
    texture_desc.BindFlags = bind;
    device_->CreateTexture(texture_desc, nullptr, &texture);
    return texture != nullptr;
  };
  // The motion vectors at the input resolution, in its pixels (DiligentCore creates DLSS with MVLowRes); the depth copy
  // for frame generation (D123).
  bool ok = dlss_ &&
            create(motion_, "NativeXRenderer motion vectors", color_desc, kMotionFormat,
                   BIND_SHADER_RESOURCE | BIND_RENDER_TARGET) &&
            create(output_, "NativeXRenderer DLSS output", output_desc, output_desc.Format,
                   BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS) &&
            (!frame_inputs_on_ || create(depth_copy_, "NativeXRenderer depth copy", color_desc, TEX_FORMAT_R32_FLOAT,
                                         BIND_SHADER_RESOURCE | BIND_RENDER_TARGET));
  if (ok) {
    REXLOG_INFO("[native_x_renderer] {}: {}x{} to {}x{}, color {}, depth {}", Name(), color_desc.Width,
                color_desc.Height, output_desc.Width, output_desc.Height,
                GetTextureFormatAttribs(color_desc.Format).Name, GetTextureFormatAttribs(depth_format).Name);
  }
  last_applied_frame_ = UINT32_MAX;  // new resources: no history
  return ok;
#else
  (void)color;
  (void)depth;
  (void)output;
  return false;
#endif
}

bool Upscaler::Combine(IDeviceContext* context, ITexture* depth, ITextureView* depth_srv, ITextureView* world_srv) {
  if (combine_failed_ || !depth || !depth_srv || !world_srv || !constants_) return false;
  const TextureDesc& d = depth->GetDesc();
  const TextureDesc& w = world_srv->GetTexture()->GetDesc();
  // The world's copy is of the same target (its texels the view's); host MSAA's depth is not combined.
  if (d.SampleCount > 1 || w.Width != d.Width || w.Height != d.Height) return false;
  if (!combine_srb_ || combine_format_ != d.Format) {
    combine_pso_.Release();
    combine_srb_.Release();
    combine_format_ = d.Format;
    RefCntAutoPtr<IShader> vs = CreateShader(device_, SHADER_TYPE_VERTEX, kMotionVS, "NativeXRenderer depth combine VS");
    RefCntAutoPtr<IShader> ps = CreateShader(device_, SHADER_TYPE_PIXEL, kCombinePS, "NativeXRenderer depth combine PS");
    if (vs && ps) {
      GraphicsPipelineStateCreateInfo info;
      info.PSODesc.Name = "NativeXRenderer depth combine (D824)";
      info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
      info.GraphicsPipeline.NumRenderTargets = 0;
      info.GraphicsPipeline.DSVFormat = d.Format;
      info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
      info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
      info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
      info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNC_ALWAYS;
      info.pVS = vs;
      info.pPS = ps;
      ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_PIXEL, "depthTex", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                                {SHADER_TYPE_PIXEL, "worldTex", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
      SamplerDesc point;
      point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
      point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
      ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "depthTex", point}, {SHADER_TYPE_PIXEL, "worldTex", point}};
      info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
      info.PSODesc.ResourceLayout.Variables = variables;
      info.PSODesc.ResourceLayout.NumVariables = 2;
      info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
      info.PSODesc.ResourceLayout.NumImmutableSamplers = 2;
      device_->CreateGraphicsPipelineState(info, &combine_pso_);
      if (combine_pso_) {
        combine_pso_->GetStaticVariableByName(SHADER_TYPE_PIXEL, "MotionConstants")->Set(constants_);
        combine_pso_->CreateShaderResourceBinding(&combine_srb_, true);
      }
    }
    if (!combine_srb_) {
      combine_failed_ = true;
      REXLOG_WARN("[native_x_renderer] {}: the depth combine pass could not be made (depth format {}): the view's depth "
                  "as it is (D824)", Name(), GetTextureFormatAttribs(d.Format).Name);
      return false;
    }
  }
  if (!combined_ || combined_->GetDesc().Width != d.Width || combined_->GetDesc().Height != d.Height ||
      combined_->GetDesc().Format != d.Format) {
    combined_.Release();
    TextureDesc c;
    c.Name = "NativeXRenderer view depth with the world's (D824)";
    c.Type = RESOURCE_DIM_TEX_2D;
    c.Width = d.Width;
    c.Height = d.Height;
    c.Format = d.Format;
    c.BindFlags = BIND_DEPTH_STENCIL | BIND_SHADER_RESOURCE;
    device_->CreateTexture(c, nullptr, &combined_);
    if (!combined_) {
      combine_failed_ = true;
      REXLOG_WARN("[native_x_renderer] {}: no target for the combined depth (D824)", Name());
      return false;
    }
    ++stats_.resources_made;
  }
  ITextureView* dsv = combined_->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
  context->SetRenderTargets(0, nullptr, dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(d.Width);
  viewport.Height = float(d.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(combine_pso_);
  combine_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")->Set(depth_srv);
  combine_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "worldTex")->Set(world_srv);
  context->CommitShaderResources(combine_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

void Upscaler::KeepOpaque(IDeviceContext* context, ITexture* color) {
  if (!available_ || reactive_failed_ || !color) return;
  const TextureDesc& d = color->GetDesc();
  if (d.SampleCount > 1 || d.Type != RESOURCE_DIM_TEX_2D) return;
  if (!opaque_ || opaque_->GetDesc().Width != d.Width || opaque_->GetDesc().Height != d.Height ||
      opaque_->GetDesc().Format != d.Format) {
    opaque_.Release();
    reactive_.Release();
    opaque_ = CreateTexture(device_, "NativeXRenderer colour at the opaque end (D825)", d.Width, d.Height, d.Format,
                            BIND_SHADER_RESOURCE);
    reactive_ = CreateTexture(device_, "NativeXRenderer reactive mask (D825)", d.Width, d.Height, TEX_FORMAT_R8_UNORM,
                              BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
    if (!opaque_ || !reactive_) {
      reactive_failed_ = true;
      REXLOG_WARN("[native_x_renderer] {}: no targets for the reactive mask (D825)", Name());
      return;
    }
    ++stats_.resources_made;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy{color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, opaque_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
  context->CopyTexture(copy);
  opaque_frame_ = frame_;
}

void Upscaler::KeepBeforeEffects(IDeviceContext* context, ITexture* color) {
  if (!available_ || reactive_failed_ || !color) return;
  const TextureDesc& d = color->GetDesc();
  if (d.SampleCount > 1 || d.Type != RESOURCE_DIM_TEX_2D) return;
  if (!effects_kept_ || effects_kept_->GetDesc().Width != d.Width || effects_kept_->GetDesc().Height != d.Height ||
      effects_kept_->GetDesc().Format != d.Format) {
    effects_kept_.Release();
    effects_kept_ = CreateTexture(device_, "NativeXRenderer colour before the effects (D834)", d.Width, d.Height, d.Format,
                              BIND_SHADER_RESOURCE);
    if (!effects_kept_) return;
    ++stats_.resources_made;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy{color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, effects_kept_,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
  context->CopyTexture(copy);
  effects_kept_frame_ = frame_;
}

bool Upscaler::MarkReactive(IDeviceContext* context, ITexture* color, ITextureView* world_srv, ITextureView* view_srv,
                            bool reversed, float scale, const float* sky_depth, const float* near_test,
                            bool effects_only) {
  reactive_ready_ = false;
  if (!available_ || reactive_failed_ || !color || !opaque_ || opaque_frame_ != frame_) return false;
  const TextureDesc& d = color->GetDesc();
  if (opaque_->GetDesc().Width != d.Width || opaque_->GetDesc().Height != d.Height || opaque_->GetDesc().Format != d.Format)
    return false;
  if (!reactive_srb_) {
    BufferDesc constants;
    constants.Name = "NativeXRenderer reactive mask constants";
    constants.Size = 64;
    constants.Usage = USAGE_DYNAMIC;
    constants.BindFlags = BIND_UNIFORM_BUFFER;
    constants.CPUAccessFlags = CPU_ACCESS_WRITE;
    device_->CreateBuffer(constants, nullptr, &reactive_constants_);
    RefCntAutoPtr<IShader> vs = CreateShader(device_, SHADER_TYPE_VERTEX, kMotionVS, "NativeXRenderer reactive mask VS");
    RefCntAutoPtr<IShader> ps = CreateShader(device_, SHADER_TYPE_PIXEL, kReactivePS, "NativeXRenderer reactive mask PS");
    if (reactive_constants_ && vs && ps) {
      GraphicsPipelineStateCreateInfo info;
      info.PSODesc.Name = "NativeXRenderer reactive mask (D825)";
      info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
      info.GraphicsPipeline.NumRenderTargets = 1;
      info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_R8_UNORM;
      info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
      info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
      info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
      info.pVS = vs;
      info.pPS = ps;
      static const char* kNames[] = {"opaqueTex", "colorTex", "worldTex", "viewTex", "skyTex"};
      ShaderResourceVariableDesc variables[5];
      ImmutableSamplerDesc samplers[5];
      SamplerDesc point;
      point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
      point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
      for (int i = 0; i < 5; ++i) {
        variables[i] = {SHADER_TYPE_PIXEL, kNames[i], SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
        samplers[i] = {SHADER_TYPE_PIXEL, kNames[i], point};
      }
      info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
      info.PSODesc.ResourceLayout.Variables = variables;
      info.PSODesc.ResourceLayout.NumVariables = 5;
      info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
      info.PSODesc.ResourceLayout.NumImmutableSamplers = 5;
      device_->CreateGraphicsPipelineState(info, &reactive_pso_);
      if (reactive_pso_) {
        reactive_pso_->GetStaticVariableByName(SHADER_TYPE_PIXEL, "ReactiveConstants")->Set(reactive_constants_);
        reactive_pso_->CreateShaderResourceBinding(&reactive_srb_, true);
      }
    }
    if (!reactive_srb_) {
      reactive_failed_ = true;
      REXLOG_WARN("[native_x_renderer] {}: the reactive mask pass could not be made (D825)", Name());
      return false;
    }
  }
  // The depths must share the colour's texels; else the weapon is not told apart (the whole change is the mask).
  // D834: this frame's colour before its first effect, of the colour's size and format.
  const bool sky_kept = effects_kept_ && effects_kept_frame_ == frame_ && effects_kept_->GetDesc().Width == d.Width &&
                        effects_kept_->GetDesc().Height == d.Height && effects_kept_->GetDesc().Format == d.Format;
  if (effects_only && !sky_kept) {  // no effect drawn: nothing the game blends this frame
    ITextureView* rtv = reactive_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    context->ClearRenderTarget(rtv, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    reactive_ready_ = true;
    reactive_frame_ = frame_;
    ++stats_.reactive;
    return true;
  }
  const bool depths = world_srv && view_srv && world_srv->GetTexture()->GetDesc().Width == view_srv->GetTexture()->GetDesc().Width &&
                      world_srv->GetTexture()->GetDesc().Height == view_srv->GetTexture()->GetDesc().Height &&
                      view_srv->GetTexture()->GetDesc().SampleCount == 1;
  {
    const bool near_known = near_test && near_test[1] != near_test[0] && near_test[3] != 0.0f;
    const float params[16] = {std::max(scale, 0.0f), 0.9f, reversed ? 1.0f : 0.0f, depths ? 1.0f : 0.0f,
                              sky_depth ? *sky_depth : 0.0f, sky_depth ? 1.0f : 0.0f, sky_kept ? 1.0f : 0.0f, 0.0f,
                              near_known ? near_test[0] : 0.0f, near_known ? near_test[1] : 1.0f,
                              near_known ? near_test[2] : 0.0f, near_known ? near_test[3] : 0.0f,
                              near_known ? near_test[4] : 0.0f, near_known ? 1.0f : 0.0f, 0.0f, 0.0f};
    void* data = nullptr;
    context->MapBuffer(reactive_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, params, sizeof(params));
    context->UnmapBuffer(reactive_constants_, MAP_WRITE);
  }
  ITextureView* rtv = reactive_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(d.Width);
  viewport.Height = float(d.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(reactive_pso_);
  reactive_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "opaqueTex")->Set(opaque_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  reactive_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "colorTex")->Set(color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  // (Unused without the depths: the colour stands in, so every binding is set.)
  ITextureView* colour_srv = color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  reactive_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "worldTex")->Set(depths ? world_srv : colour_srv);
  reactive_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "viewTex")->Set(depths ? view_srv : colour_srv);
  reactive_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "skyTex")
      ->Set(sky_kept ? effects_kept_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : colour_srv);
  context->CommitShaderResources(reactive_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  reactive_ready_ = true;
  reactive_frame_ = frame_;
  ++stats_.reactive;
  return true;
}

// D835: the weather's particles (the near rain's streaks and splashes, the snow's flakes: WeatherParticles) are drawn
// after the mask (MarkReactive comes before the renderer's own passes, the fog changing every pixel) and they have no
// motion of their own: the upscalers took them into their history like the ground behind them, and the flakes faded
// (run t87 to t89, a blizzard: the sky's bright pixels 9 % native, 6.2 % DLSS Quality, 4.7 % FSR Quality). The colour
// is kept just before them (in D834's copy, done with by then) and their change since is added to the mask, the
// larger of the two, by the mask's own shader (no depths, the kept copy as its reference).
void Upscaler::KeepBeforeWeather(IDeviceContext* context, ITexture* color) {
  weather_kept_frame_ = UINT32_MAX;
  if (!reactive_ready_ || reactive_frame_ != frame_) return;  // no mask this frame: nothing to add to
  const uint32_t effects_frame = effects_kept_frame_;
  effects_kept_frame_ = UINT32_MAX;
  KeepBeforeEffects(context, color);
  weather_kept_frame_ = effects_kept_frame_;
  effects_kept_frame_ = effects_frame;
}

bool Upscaler::MakeReactiveMax() {
  if (reactive_max_srb_) return true;
  if (reactive_max_failed_ || !reactive_constants_) return false;
  {
    RefCntAutoPtr<IShader> vs = CreateShader(device_, SHADER_TYPE_VERTEX, kMotionVS, "NativeXRenderer weather mask VS");
    RefCntAutoPtr<IShader> ps = CreateShader(device_, SHADER_TYPE_PIXEL, kReactivePS, "NativeXRenderer weather mask PS");
    if (vs && ps) {
      GraphicsPipelineStateCreateInfo info;
      info.PSODesc.Name = "NativeXRenderer reactive mask, the weather's (D835)";
      info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
      info.GraphicsPipeline.NumRenderTargets = 1;
      info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_R8_UNORM;
      info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
      info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
      info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
      RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
      blend.BlendEnable = True;
      blend.SrcBlend = blend.DestBlend = BLEND_FACTOR_ONE;
      blend.SrcBlendAlpha = blend.DestBlendAlpha = BLEND_FACTOR_ONE;
      blend.BlendOp = blend.BlendOpAlpha = BLEND_OPERATION_MAX;
      info.pVS = vs;
      info.pPS = ps;
      static const char* kNames[] = {"opaqueTex", "colorTex", "worldTex", "viewTex", "skyTex"};
      ShaderResourceVariableDesc variables[5];
      ImmutableSamplerDesc samplers[5];
      SamplerDesc point;
      point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
      point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
      for (int i = 0; i < 5; ++i) {
        variables[i] = {SHADER_TYPE_PIXEL, kNames[i], SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
        samplers[i] = {SHADER_TYPE_PIXEL, kNames[i], point};
      }
      info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
      info.PSODesc.ResourceLayout.Variables = variables;
      info.PSODesc.ResourceLayout.NumVariables = 5;
      info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
      info.PSODesc.ResourceLayout.NumImmutableSamplers = 5;
      device_->CreateGraphicsPipelineState(info, &reactive_max_pso_);
      if (reactive_max_pso_) {
        reactive_max_pso_->GetStaticVariableByName(SHADER_TYPE_PIXEL, "ReactiveConstants")->Set(reactive_constants_);
        reactive_max_pso_->CreateShaderResourceBinding(&reactive_max_srb_, true);
      }
    }
    if (!reactive_max_srb_) {
      reactive_max_failed_ = true;
      REXLOG_WARN("[native_x_renderer] {}: the reactive mask's adding pass could not be made (D835)", Name());
      return false;
    }
  }
  return true;
}

bool Upscaler::MarkWeather(IDeviceContext* context, ITexture* color, float scale) {
  if (!color || !reactive_ready_ || reactive_frame_ != frame_ || weather_kept_frame_ != frame_ || !effects_kept_ ||
      !reactive_ || !reactive_constants_ || reactive_max_failed_)
    return false;
  const TextureDesc& d = color->GetDesc();
  if (effects_kept_->GetDesc().Width != d.Width || effects_kept_->GetDesc().Height != d.Height ||
      effects_kept_->GetDesc().Format != d.Format || reactive_->GetDesc().Width != d.Width ||
      reactive_->GetDesc().Height != d.Height)
    return false;
  if (!MakeReactiveMax()) return false;
  {
    // No depths (params.w 0): the whole change counts; the reference is the copy before the weather (sky.z 1).
    const float params[16] = {std::max(scale, 0.0f), 0.9f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
                              0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    void* data = nullptr;
    context->MapBuffer(reactive_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, params, sizeof(params));
    context->UnmapBuffer(reactive_constants_, MAP_WRITE);
  }
  ITextureView* rtv = reactive_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(d.Width);
  viewport.Height = float(d.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(reactive_max_pso_);
  ITextureView* colour_srv = color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  for (const char* unused : {"opaqueTex", "worldTex", "viewTex"})
    reactive_max_srb_->GetVariableByName(SHADER_TYPE_PIXEL, unused)->Set(colour_srv);
  reactive_max_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "colorTex")->Set(colour_srv);
  reactive_max_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "skyTex")
      ->Set(effects_kept_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  context->CommitShaderResources(reactive_max_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  ++stats_.reactive_weather;
  return true;
}

// D837: the sea. Its shader animates the water on its own (the waves' textures drift, the shore's wash; with the
// renderer's sea reflection, D190, its ripples' noise drifts too) and its only motion is the camera's: on Wake Island
// from a moving boat (runs t116 to t118) the far sea moved 1 to 2 pixels a frame against its vectors (a constant shift
// matched it better than they did: 5.5 against 8.0), and both upscalers smeared its foam into streaks. AMD's guide gives
// animated surfaces a reactive value, NVIDIA's the bias-current-colour mask: the sea's mask (its draws drawn again for
// the reflection, depth tested) times `value` is added, the larger of the two.
bool Upscaler::MarkSea(IDeviceContext* context, ITextureView* sea_mask, float value) {
  if (!sea_mask || value <= 0.0f || !reactive_ready_ || reactive_frame_ != frame_ || !reactive_ || !reactive_constants_)
    return false;
  const TextureDesc& m = sea_mask->GetTexture()->GetDesc();
  if (m.Width != reactive_->GetDesc().Width || m.Height != reactive_->GetDesc().Height || m.SampleCount != 1) return false;
  if (!MakeReactiveMax()) return false;
  {
    const float params[16] = {std::min(value, 0.9f), 0.9f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                              0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    void* data = nullptr;
    context->MapBuffer(reactive_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, params, sizeof(params));
    context->UnmapBuffer(reactive_constants_, MAP_WRITE);
  }
  ITextureView* rtv = reactive_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(m.Width);
  viewport.Height = float(m.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(reactive_max_pso_);
  for (const char* unused : {"opaqueTex", "colorTex", "worldTex", "viewTex", "skyTex"})
    reactive_max_srb_->GetVariableByName(SHADER_TYPE_PIXEL, unused)->Set(sea_mask);
  context->CommitShaderResources(reactive_max_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  ++stats_.reactive_sea;
  return true;
}

void Upscaler::CopyDepth(IDeviceContext* context, ITextureView* depth_srv) {
  // The depth copy reads the motion vector pass's constants (this frame's depth range).
  ITextureView* depth_rtv = depth_copy_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &depth_rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(depth_copy_->GetDesc().Width);
  viewport.Height = float(depth_copy_->GetDesc().Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(depth_copy_pso_);
  depth_copy_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")->Set(depth_srv);
  depth_copy_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "worldTex")->Set(world_srv_ ? world_srv_ : depth_srv);
  context->CommitShaderResources(depth_copy_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

bool Upscaler::ApplyFsr(IDeviceContext* context, ITexture* color, ITextureView* depth_srv,
                        const std::array<float, 16>& view_projection, bool reset) {
  CopyDepth(context, depth_srv);
  Fsr::Inputs in;
  in.color = color;
  in.depth = depth_copy_;
  in.motion = motion_;
  in.output = output_;
  // NXR_JITTER_SIGN=<x><y> (tests): the signs FSR, XeSS, the TAA and DLSS are given the jitter with, each + or - (e.g.
  // "+-").
  static const char* const jitter_sign = std::getenv("NXR_JITTER_SIGN");
  const bool flip_x = jitter_sign && jitter_sign[0] == '-';
  const bool flip_y = jitter_sign && jitter_sign[0] && jitter_sign[1] == '-';
  in.jitter_x = flip_x ? -jitter_[0] : jitter_[0];
  in.jitter_y = flip_y ? -jitter_[1] : jitter_[1];
  in.reset = reset;
  in.sharpness = sharpness;
  in.inverted_depth = false;  // the copy is 0 at the near plane, 1 at the far one
  in.reactive = reactive_ready_ && reactive_frame_ == frame_ ? reactive_.RawPtr() : nullptr;  // D825
  CameraFromViewProjection(view_projection, in.camera_near, in.camera_far, in.fov_y);
  if (encoded_) in.camera_near = kEncodeNear, in.camera_far = encode_far_, in.fov_y = encode_fov_y_;  // D827
  if (provider_ == Provider::kTaa) return taa_->Dispatch(context, in);
  if (provider_ == Provider::kXess) return xess_->Dispatch(context, in, int(mode_));
  return fsr_->Dispatch(context, in);
}

bool Upscaler::Apply(IDeviceContext* context, ITexture* color, ITexture* depth, ITextureView* depth_srv,
                     ITexture* output, const std::array<float, 16>& view_projection, float z_min, float z_max,
                     const std::function<void(ITextureView*, ITextureView*)>& object_motion,
                     const Mat4d* camera_reprojection, const WorldDepth* world) {
  if (!available_ || failed_ || !color || !depth || !depth_srv || !output) return false;
  if (!EnsureResources(color, depth, output)) {
    REXLOG_ERROR("[native_x_renderer] {}: could not be set up; the scene is not antialiased", Name());
    failed_ = true;
    return false;
  }
  const TextureDesc& desc = color->GetDesc();
  using Clock = std::chrono::steady_clock;
  const Clock::time_point cpu_start = Clock::now();
  gpu_span_.Begin(device_, context, "NativeXRenderer upscaler time");
  // History is kept only from the frame before: after a frame without the view (menus, loads), DLSS starts
  // again, and the motion vectors are zero.
  bool reset = last_applied_frame_ == UINT32_MAX || last_applied_frame_ + 1 != frame_;

  // The reprojection: this frame's matrix inverted, then the last frame's, as one matrix (rows, in double). Done on the
  // GPU in single precision, a pixel's way to the world and back left a static camera's far pixels a fraction of a
  // pixel off at random, frame to frame, which DLSS and FSR took for motion and blurred (D117). The same matrix both
  // frames then makes the identity here, and no motion.
  // The camera vote's (D118) is the transpose of that (column form: last clip = r x this clip), and replaces it.
  MotionConstants constants{};
  double inverse[16];
  Mat4d from_view{}, from_vote{};
  bool has_view = !reset && Invert(view_projection, inverse);
  if (has_view) {
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        double sum = 0.0;
        for (int k = 0; k < 4; ++k) sum += inverse[r * 4 + k] * double(last_view_projection_[k * 4 + c]);
        from_view[r * 4 + c] = sum;
      }
    }
  }
  bool has_vote = !reset && camera_reprojection;
  if (has_vote) {
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) from_vote[r * 4 + c] = (*camera_reprojection)[c * 4 + r];
    }
  }
  // Measured on their column forms (the transposes), as the vote's are.
  auto transpose = [](const Mat4d& m) {
    Mat4d out;
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) out[r * 4 + c] = m[c * 4 + r];
    }
    return out;
  };
  last_vote_difference_px_ = has_view && has_vote ? CameraVote::DistancePx(transpose(from_view), transpose(from_vote),
                                                                           output_size_[0], output_size_[1])
                                                  : -1.0;
  if (!has_view && !has_vote) reset = true;
  // D811: a camera cut (a spawn, the kill cam, a scripted or spectator camera) starts the history again, as NVIDIA's
  // and AMD's guides ask: the last frame's picture is of another place, and motion vectors across the jump would carry
  // parts of it in. A cut: the reprojection moves the picture by more than kCutMove (30% of its width; a turn that
  // fast is about 25 degrees in one frame). Measured 16 Dec 2026 (NXR_REPROJECTION_LOG's "moved"): full-stick turns
  // peak at 0.43; getting in a plane is either one jump (0.62-1.14, a cut) or the camera blended over two frames
  // (0.38 + 0.26, 0.23 + 0.41), whose motion vectors follow it: no cut needed.
  static constexpr double kCutMove = 0.6;
  if (cut_next_) {
    cut_next_ = false;
    // Only while the collapsed vote's winner is a still camera (what the draws that move with the camera vote for):
    // in a fast turn toward the sky the votes fall quickly too, but the winner still turns.
    const bool still = !has_vote || ReprojectionMove(from_vote, view_projection) < 0.02;
    if (!reset && still) {
      reset = true;
      ++stats_.cuts;
      if (cuts_logged_ < 8) {
        ++cuts_logged_;
        REXLOG_INFO("[native_x_renderer] {}: a camera cut (the camera vote's winner had {} votes, {:.0f} recently): "
                    "history started again (D811)", Name(), cut_votes_, cut_average_);
      }
    }
  }
  double moved = -1.0;  // (NXR_REPROJECTION_LOG's: -1 when the history already started again)
  if (!reset) {
    // The larger of the view's (the game's camera matrices) and the vote's: across a jump hardly any draw of the new
    // place has a match in the last frame but those that move with the camera (the sky, the weapon), so the vote's
    // winner can be a still camera when the camera jumped.
    moved = std::max(has_view ? ReprojectionMove(from_view, view_projection) : 0.0,
                                  has_vote ? ReprojectionMove(from_vote, view_projection) : 0.0);
    stats_.max_move = std::max(stats_.max_move, moved);
    if (moved > kCutMove) {
      reset = true;
      ++stats_.cuts;
      if (cuts_logged_ < 8) {
        ++cuts_logged_;
        REXLOG_INFO("[native_x_renderer] {}: a camera cut (the picture moved {:.2f} of its half width): history started "
                    "again (D811)", Name(), moved);
      }
    }
  }
  if (reset) ++stats_.resets;
  for (int i = 0; i < 16; ++i) {
    constants.reprojection[i] = reset ? (i % 5 == 0 ? 1.0f : 0.0f) : float(has_vote ? from_vote[i] : from_view[i]);
  }
  // NXR_REPROJECTION_LOG=<from>,<count>: the reprojection of `count` upscales from the `from`th, in the log (tests).
  {
    static const std::pair<uint64_t, uint64_t> log_range = [] {
      const char* e = std::getenv("NXR_REPROJECTION_LOG");
      unsigned long long from = 0, count = 0;
      if (e && std::sscanf(e, "%llu,%llu", &from, &count) == 2) return std::pair<uint64_t, uint64_t>{from, count};
      return std::pair<uint64_t, uint64_t>{0, 0};
    }();
    static uint64_t upscales = 0;
    ++upscales;
    if (log_range.second && upscales >= log_range.first && upscales < log_range.first + log_range.second) {
      const float* m = constants.reprojection;
      REXLOG_INFO("[native_x_renderer] {}: reprojection {} ({}{}): {:.6f} {:.6f} {:.6f} {:.6f} | {:.6f} {:.6f} {:.6f} "
                  "{:.6f} | {:.6f} {:.6f} {:.6f} {:.6f} | {:.6f} {:.6f} {:.6f} {:.6f}; depth ranges {} {} world {} {}; "
                  "moved {:.3f} of the half width",
                  Name(), upscales, has_vote ? "the vote's" : "the view's", reset ? ", reset" : "", m[0], m[1], m[2],
                  m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15], z_min, z_max,
                  world ? world->z_min : 0.0f, world ? world->z_max : 0.0f, moved);
    }
  }
  constants.size[0] = float(desc.Width);
  constants.size[1] = float(desc.Height);
  constants.size[2] = 1.0f / float(desc.Width);
  constants.size[3] = 1.0f / float(desc.Height);
  constants.jitter[0] = jitter_[0];
  constants.jitter[1] = jitter_[1];
  constants.depth_range[0] = z_min;
  constants.depth_range[1] = z_max != z_min ? z_max : z_min + 1.0f;
  const bool world_known = world && world->srv && world->z_max != world->z_min;
  constants.world_range[0] = world_known ? world->z_min : 0.0f;
  constants.world_range[1] = world_known ? world->z_max : 1.0f;
  constants.world_range[2] = world_known ? 1.0f : 0.0f;
  // D827: the projections, for the depth copy's distances (FSR, XeSS, TAA); FSR's camera told the same (ApplyFsr).
  world_srv_ = world_known ? world->srv : nullptr;
  encoded_ = world_known && world->projection[1] != 0.0f;
  if (world_known) {
    constants.projections[0] = world->projection[0], constants.projections[1] = world->projection[1];
    constants.projections[2] = world->weapon_projection[0], constants.projections[3] = world->weapon_projection[1];
    constants.weapon_range[0] = world->weapon_z[0];
    constants.weapon_range[1] = world->weapon_z[1] != world->weapon_z[0] ? world->weapon_z[1] : world->weapon_z[0] + 1.0f;
    GtaoProjection p;
    p.a = world->projection[0], p.b = world->projection[1], p.px = world->projection[2], p.py = world->projection[3];
    encode_far_ = p.far_plane();
    encode_fov_y_ = p.py > 0.0f ? 2.0f * std::atan(1.0f / p.py) : 0.0f;
    encoded_ = encoded_ && encode_far_ > kEncodeNear * 2.0f && encode_fov_y_ > 0.0f;
    constants.encode[0] = kEncodeNear, constants.encode[1] = encode_far_;
    constants.encode[2] = encoded_ ? 1.0f : 0.0f;
    constants.encode[3] = encoded_ && world->weapon_projection[1] != 0.0f ? 1.0f : 0.0f;
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &constants, sizeof(constants));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  static const bool parts = [] {
    const char* v = std::getenv("NXR_UPSCALE_PARTS");
    return v && v[0] == '1';
  }();
  if (parts) part_spans_[0].Begin(device_, context, "NativeXRenderer upscaler part: combine and motion");
  // D824: the world's depth put back under the first-person weapon's; everything below reads it.
  ITextureView* object_depth = nullptr;  // the objects' motion's depth test: null, the view's own
  bool depth_is_world = false;  // D1003: DLSS reads the world's depth put back (its direction the vote's)
  if (world_known && Combine(context, depth, depth_srv, world->srv)) {
    depth_is_world = true;
    depth_srv = combined_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    object_depth = combined_->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    ++stats_.combined;
    combined_frame_ = frame_;
  }
  ITextureView* motion_rtv = motion_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &motion_rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(desc.Width);
  viewport.Height = float(desc.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(motion_pso_);
  motion_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")->Set(depth_srv);
  motion_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "worldTex")->Set(world_srv_ ? world_srv_ : depth_srv);
  context->CommitShaderResources(motion_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  // The objects that moved on their own, over the camera's motion (D48). Not after a reset: DLSS takes no
  // motion then.
  if (parts) part_spans_[0].End(context), part_spans_[1].Begin(device_, context, "NativeXRenderer upscaler part: objects");
  if (!reset && object_motion) object_motion(motion_rtv, object_depth);
  if (parts) part_spans_[1].End(context);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

  bool ok = false;
  frame_inputs_ = {};
  const Clock::time_point cpu_provider = Clock::now();
  provider_span_.Begin(device_, context, "NativeXRenderer upscaler provider time");
  if (provider_ != Provider::kDlss) {
    ok = ApplyFsr(context, color, depth_srv, view_projection, reset);
  } else {
    if (frame_inputs_on_) CopyDepth(context, depth_srv);
#if NATIVE_X_RENDERER_DLSS
  ExecuteSuperResolutionAttribs attribs;
  attribs.pContext = context;
  attribs.pColorTextureSRV = color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  attribs.pDepthTextureSRV = depth_srv;
  attribs.pMotionVectorsSRV = motion_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  attribs.pOutputTextureView = output_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS);
  {
    // NXR_JITTER_SIGN (tests), as ApplyFsr's.
    static const char* const jitter_sign = std::getenv("NXR_JITTER_SIGN");
    attribs.JitterX = jitter_sign && jitter_sign[0] == '-' ? -jitter_[0] : jitter_[0];
    attribs.JitterY = jitter_sign && jitter_sign[0] && jitter_sign[1] == '-' ? -jitter_[1] : jitter_[1];
  }
  attribs.ResetHistory = reset ? True : False;
  // D825: DLSS's bias-current-colour mask (DiligentCore's ignore-history slot; its transparency mask NGX leaves unused).
  if (reactive_ready_ && reactive_frame_ == frame_ && dlss_bias_mask) attribs.pIgnoreHistoryMaskTextureSRV = reactive_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  // Reversed depth (the near plane above the far one): DiligentCore tells NGX when CameraNear > CameraFar, and makes
  // the DLSS feature again whenever that direction changes (its feature flags, D803).
  // D1003 (perf-win, 17 Dec 2026): the direction came from the last jittered draw's depth range, which in a few frames
  // a minute ran the other way while the world's did not (Classic Guadalcanal's building and props shots: 6 to 25
  // turns a benchmark run). Each turn made the DLSS feature again, about 30 ms in NGX on the renderer's thread (a 35 ms
  // frame, then 20) and its history started again; FSR, XeSS and the TAA (their depth copied near 0, far 1) had none.
  // Now the direction is the depth's DLSS reads: the world's (the camera vote's) when that is put back (D824), else the
  // jittered draw's; and a turn counts only once it has lasted kDepthTurnFrames upscales.
  static constexpr int kDepthTurnFrames = 8;
  const bool now_inverted = depth_is_world ? world->z_min > world->z_max : z_min > z_max;
  int inverted = now_inverted ? 1 : 0;
  if (last_depth_inverted_ >= 0 && inverted != last_depth_inverted_) {
    if (++depth_turn_frames_ < kDepthTurnFrames) {
      if (depth_turns_logged_ < 6) {
        ++depth_turns_logged_;
        REXLOG_INFO("[native_x_renderer] {}: the depth's direction turned for a frame, held (D1003): the jittered "
                    "draw's {:.4f} to {:.4f}, the world's {:.4f} to {:.4f} ({})",
                    Name(), z_min, z_max, world_known ? world->z_min : 0.0f, world_known ? world->z_max : 0.0f,
                    depth_is_world ? "put back" : "not put back");
      }
      ++stats_.depth_turns_held;
      inverted = last_depth_inverted_;
    }
  } else {
    depth_turn_frames_ = 0;
  }
  if (inverted) {
    attribs.CameraNear = 1.0f;
    attribs.CameraFar = 0.0f;
  }
  if (last_depth_inverted_ >= 0 && last_depth_inverted_ != inverted) ++stats_.depth_flips, ++stats_.provider_made;
  if (last_depth_inverted_ != inverted) depth_turn_frames_ = 0;
  last_depth_inverted_ = inverted;
  dlss_->Execute(attribs);
  if (log_dlss_runtime_) {
    // After the feature's first Execute (NGX loads the runtime then): which DLSS runs, and the model NGX picks by
    // default for the mode (NVIDIA's guide: K for DLAA, Quality and Balanced, M for Performance, L for Ultra
    // Performance; the NVIDIA app's override may choose another).
    log_dlss_runtime_ = false;
    static constexpr const char* kPreset[] = {"K", "K", "K", "M", "L"};
    REXLOG_INFO("[native_x_renderer] {}: DLSS runtime in use: {}; the model left to NGX (its default for this mode: "
                "preset {}, unless the NVIDIA app overrides it){}{}",
                Name(), LoadedDlssRuntimes(), kPreset[std::clamp(int(mode_), 0, 4)],
                dlss_preset ? "; asked for preset " : "",
                dlss_preset ? std::string(1, char('A' + std::min<uint32_t>(dlss_preset, 25) - 1)) : std::string());
  }
  ok = true;
#endif
  }
  // NGX and FSR record their own compute pipelines and bindings into the command buffer, behind DiligentCore's
  // back: its cache of what is bound is no longer true (the texture loads also use compute pipelines). The cache is
  // cleared, the draws that follow bind everything again. The commands stay in the command buffer, submitted with
  // the frame's (DiligentCore patch 0010, D122: a submission here cost 1.5 % of the renderer thread).
  const Clock::time_point cpu_provider_end = Clock::now();
  provider_span_.End(context);
  context->InvalidateState();
  reactive_ready_ = false;  // D825: this frame's only
  if (!ok) {
    gpu_span_.End(context);
    REXLOG_ERROR("[native_x_renderer] {}: the upscale failed; the scene is not antialiased", Name());
    failed_ = true;
    return false;
  }
  CopyTextureAttribs copy{output_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, output,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
  if (parts) part_spans_[2].Begin(device_, context, "NativeXRenderer upscaler part: copy out");
  context->CopyTexture(copy);
  if (parts) part_spans_[2].End(context);
  gpu_span_.End(context);

  if (frame_inputs_on_ && depth_copy_) {
    frame_inputs_.depth = depth_copy_;
    frame_inputs_.motion = motion_;
    frame_inputs_.jitter_x = jitter_[0];
    frame_inputs_.jitter_y = jitter_[1];
    CameraFromViewProjection(view_projection, frame_inputs_.camera_near, frame_inputs_.camera_far, frame_inputs_.fov_y);
    frame_inputs_.reset = reset;
  }

  last_view_projection_ = view_projection;
  last_applied_frame_ = frame_;
  ++applied_;
  // D808: the upscale's CPU time on the renderer's thread: ours (motion vectors, object motion, depth copy, the copy
  // out) and the provider's own call (NGX's evaluation, FSR's or XeSS's dispatch), the longest provider call too.
  const Clock::time_point cpu_end = Clock::now();
  const double provider_ms = std::chrono::duration<double, std::milli>(cpu_provider_end - cpu_provider).count();
  stats_.cpu_provider_ms += provider_ms;
  stats_.cpu_provider_max_ms = std::max(stats_.cpu_provider_max_ms, provider_ms);
  stats_.cpu_total_ms += std::chrono::duration<double, std::milli>(cpu_end - cpu_start).count();
  ++stats_.cpu_count;
  return true;
}

}  // namespace native_x_renderer
