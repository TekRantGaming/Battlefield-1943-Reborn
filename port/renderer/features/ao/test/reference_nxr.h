// The types NativeXRenderer's gtao.cpp and ssgi.cpp work their constants out with (Reborn 0.4.8.12: gtao.h, ssgi.h,
// camera_vote.h, scale.h; NativeXRenderer is MIT, Copyright (c) 2026 Gustavo Garcia), with DiligentCore's objects
// left out. run.py takes the code itself from local/reborn-0814 into the build folder at test time (nxr_constants.cc,
// never committed); this header gives it what it needs to compile without DiligentCore. Task T-0212.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <tuple>

namespace native_x_renderer {

using Mat4d = std::array<double, 16>;
struct ITextureView {};  // only its address is taken

struct RenderScale {
  float x = 1.0f, y = 1.0f;
};

struct GtaoSettings {
  int mode = 1;
  int strength = 3;
  int samples = 3;
  enum class Quality { kAuto, kFull, kHalf };
  Quality quality = Quality::kAuto;
  int normal_smoothing = 2;
  bool temporal = true;
  bool temporal_upscaler = false;
  bool gpu_time = false;
  float radius = 0.0f;
  float radius_scale = 1.0f;
  float falloff = 0.0f;
  float power = 0.0f;
  float fade = 0.0f;
};

struct GtaoProjection {
  float px = 0.0f, py = 0.0f;
  float cx = 0.0f, cy = 0.0f;
  float a = 0.0f, b = 0.0f;
  float near_plane() const;
  float far_plane() const;
  bool valid() const;
  static bool FromMatrix(const Mat4d& clip_from_position, GtaoProjection& out);
};

class Gtao {
 public:
  struct Inputs {
    const void* depth = nullptr;
    const void* color = nullptr;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    GtaoProjection projection;
    float z_min = 0.0f, z_max = 1.0f;
    RenderScale scale;
    RenderScale display_scale{0.0f, 0.0f};
    uint64_t frame = UINT64_MAX;
    const Mat4d* reprojection = nullptr;
    uint32_t votes = 0, offers = 0;
    ITextureView* keep_out = nullptr;  // the mask's view: only whether there is one counts here
  };
  static float RadiusInNearPlanes(int strength);
  static float FinalPower(int strength);
  struct Smoothing {
    float max_pixels_1080 = 0.0f;
    float radius_fraction = 0.0f;
    float full_angle_degrees = 0.0f;
    float max_angle_degrees = 0.0f;
  };
  static constexpr float kPlaneFullDegrees = 20.0f, kPlaneMaxDegrees = 40.0f;
  static Smoothing SmoothingFor(int level);

  // Apply's part from the resolution to the constants (nxr_constants.cc). `out` gets the 288 bytes; `half` and
  // `temporal` as Apply has them. False when it refused.
  bool Reference(const Inputs& in, void* out, bool& half, bool& temporal);

  GtaoSettings settings_;
  struct HistoryKey {
    int mode = 0, strength = 0, samples = 0, normal_smoothing = 0;
    uint32_t step = 0;
    float radius = 0, radius_scale = 0, falloff = 0, power = 0, fade = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    float z_min = 0, z_max = 0;
    bool operator==(const HistoryKey& o) const;
  };
  uint64_t history_frame_ = UINT64_MAX;
  HistoryKey history_key_, last_key_;
  GtaoProjection history_projection_;
  uint64_t history_frames_ = 0;
  int32_t origin_x_ = 0, origin_y_ = 0;
  uint32_t step_ = 1;
  bool refuse(const char*) { return false; }
  bool EnsureImages(uint32_t, uint32_t, uint32_t, uint32_t, bool) { return true; }
  ITextureView* NoKeepOut() { return nullptr; }
};

struct SsgiSettings {
  int mode = 1;
  int quality = 2;
  int distance = 2;
  float intensity = 1.0f;
  enum class Resolution { kAuto, kFull, kHalf };
  Resolution resolution = Resolution::kAuto;
  bool temporal = true;
  bool temporal_upscaler = false;
  bool gpu_time = false;
  float radius = 0.0f;
  float thickness = 0.0f;
  float albedo = 0.75f;
  float occlusion = 0.0f;
  int debug = 0;
  float ambient = 0.25f;
  float gamma = 2.2f;
  float sunlit = 0.65f;
};

struct SsgiLevel {
  uint32_t slices = 0;
  uint32_t steps = 0;
  uint32_t denoise = 0;
  bool half = true;
  float radius = 0.0f;
};

class Ssgi {
 public:
  struct Inputs {
    const void* depth = nullptr;
    const void* color = nullptr;
    const void* color_texture = nullptr;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    GtaoProjection projection;
    float z_min = 0.0f, z_max = 1.0f;
    RenderScale scale;
    uint64_t frame = UINT64_MAX;
    const Mat4d* reprojection = nullptr;
    uint32_t votes = 0, offers = 0;
    bool ao_on = false;
    const float* ambient = nullptr;
  };
  static SsgiLevel LevelFor(int quality);
  static float DistanceMetres(int distance);
  static constexpr uint32_t kRadianceMips = 5;
  static constexpr float kMaxScreenRadius = 0.45f;
  static constexpr float kCalibration = 3.0f;
  static constexpr float kNewWeight = 0.20f;
  static constexpr float kDarkest = 0.35f;
  static constexpr float kPrefilterRadiusInNearPlanes = 6.0f;

  // Apply's part from the level to the constants (nxr_constants.cc): `out` gets the 336 bytes.
  bool Reference(const Inputs& in, void* out, bool& half, bool& local, bool& history);

  SsgiSettings settings_;
  struct HistoryKey {
    int quality = 0, distance = 0;
    uint32_t step = 0;
    float radius = 0, thickness = 0, gamma = 0, sunlit = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    float z_min = 0, z_max = 0;
    bool operator==(const HistoryKey& o) const;
  };
  uint64_t history_frame_ = UINT64_MAX;
  HistoryKey history_key_, last_key_;
  GtaoProjection history_projection_;
  uint64_t history_frames_ = 0;
  uint32_t step_ = 1;
  bool refuse(const char*) { return false; }
  bool EnsureImages(uint32_t, uint32_t) { return true; }
  bool EnsureCopy(int) { return true; }
};

}  // namespace native_x_renderer
