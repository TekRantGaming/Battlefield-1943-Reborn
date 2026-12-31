// The constants of the ambient occlusion and the global illumination (task T-0212): ours (Gtao::constants_for and
// Ssgi::constants_for, ../src) against NativeXRenderer's own Apply (taken from local/reborn-0814 by run.py into the build
// folder: nxr_gtao.cc and nxr_ssgi.cc), byte for byte, on random settings, cameras, pictures and frames. The history
// is kept on both sides after random frames, so the frames that reuse it are checked too.
//
// The settings cover every value the menus offer (native_ao_mode, native_ao_strength, native_ao_samples,
// native_gi_mode, native_gi_quality, native_gi_distance) and the cvars of the F8 panel around them.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../../game/frame.h"
#include "../src/gtao.h"
#include "../src/ssgi.h"
#include "reference_nxr.h"

namespace ours = bf::render::features::ao;
namespace nxr = native_x_renderer;

namespace {

struct Random {
  std::mt19937_64 engine;
  explicit Random(uint64_t seed) : engine(seed) {}
  double real(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(engine); }
  int pick(int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(engine); }
  bool chance(double p) { return real(0.0, 1.0) < p; }
};

// A camera: a perspective of the game's kind (reversed depth, Battlefield 1943's weapon and world ranges) most of the
// time, else anything, so the refusals are compared too.
nxr::GtaoProjection camera(Random& r) {
  nxr::GtaoProjection p;
  p.px = float(r.real(0.3, 3.5));
  p.py = float(r.real(0.3, 3.5));
  p.cx = r.chance(0.7) ? 0.0f : float(r.real(-0.2, 0.2));
  p.cy = r.chance(0.7) ? 0.0f : float(r.real(-0.2, 0.2));
  if (r.chance(0.8)) {
    // clip z / w = a + b / w: reversed (1 at the near plane, 0 at the far) or not.
    const double n = r.real(0.05, 25.0), f = n * r.real(10.0, 5000.0);
    if (r.chance(0.6)) {
      p.a = float(-n / (f - n));
      p.b = float(n * f / (f - n));
    } else {
      p.a = float(f / (f - n));
      p.b = float(-n * f / (f - n));
    }
  } else {
    p.a = float(r.real(-2.0, 2.0));
    p.b = float(r.real(-30.0, 30.0));
  }
  if (r.chance(0.02)) p.px = 0.0f;
  return p;
}

void settings(Random& r, nxr::GtaoSettings& a, ours::GtaoSettings& b) {
  a.mode = r.pick(0, 2);
  a.strength = r.pick(1, 3);
  a.samples = r.pick(1, 3);
  a.quality = nxr::GtaoSettings::Quality(r.pick(0, 2));
  a.normal_smoothing = r.pick(0, 2);
  a.temporal = r.chance(0.8);
  a.temporal_upscaler = r.chance(0.2);
  a.radius = r.chance(0.8) ? 0.0f : float(r.real(0.0, 20.0));
  a.radius_scale = r.chance(0.8) ? 1.0f : float(r.real(-0.5, 3.0));
  a.falloff = r.chance(0.8) ? 0.0f : float(r.real(0.0, 1.5));
  a.power = r.chance(0.8) ? 0.0f : float(r.real(0.0, 4.0));
  a.fade = r.chance(0.8) ? 0.0f : float(r.real(0.0, 200.0));
  b.mode = a.mode;
  b.strength = a.strength;
  b.samples = a.samples;
  b.quality = ours::GtaoSettings::Quality(int(a.quality));
  b.normal_smoothing = a.normal_smoothing;
  b.temporal = a.temporal;
  b.temporal_upscaler = a.temporal_upscaler;
  b.radius = a.radius;
  b.radius_scale = a.radius_scale;
  b.falloff = a.falloff;
  b.power = a.power;
  b.fade = a.fade;
}

void settings(Random& r, nxr::SsgiSettings& a, ours::SsgiSettings& b) {
  a.mode = r.pick(0, 2);
  a.quality = r.pick(1, 3);
  a.distance = r.pick(1, 4);
  a.intensity = r.chance(0.8) ? 1.0f : float(r.real(0.0, 8.0));
  a.resolution = nxr::SsgiSettings::Resolution(r.pick(0, 2));
  a.temporal = r.chance(0.8);
  a.temporal_upscaler = r.chance(0.2);
  a.radius = r.chance(0.8) ? 0.0f : float(r.real(0.0, 20.0));
  a.thickness = r.chance(0.8) ? 0.0f : float(r.real(0.0, 3.0));
  a.albedo = r.chance(0.8) ? 0.75f : float(r.real(0.05, 1.0));
  a.occlusion = r.chance(0.8) ? 0.0f : float(r.real(0.0, 1.0));
  a.debug = r.chance(0.9) ? 0 : r.pick(0, 3);
  a.ambient = r.chance(0.8) ? 0.25f : float(r.real(0.01, 1.0));
  a.gamma = r.chance(0.8) ? 2.2f : float(r.real(1.0, 3.0));
  a.sunlit = r.chance(0.8) ? 0.65f : float(r.real(0.0, 2.0));
  b.mode = a.mode;
  b.quality = a.quality;
  b.distance = a.distance;
  b.intensity = a.intensity;
  b.resolution = ours::SsgiSettings::Resolution(int(a.resolution));
  b.temporal = a.temporal;
  b.temporal_upscaler = a.temporal_upscaler;
  b.radius = a.radius;
  b.thickness = a.thickness;
  b.albedo = a.albedo;
  b.occlusion = a.occlusion;
  b.debug = a.debug;
  b.ambient = a.ambient;
  b.gamma = a.gamma;
  b.sunlit = a.sunlit;
}

// The picture, the depth range, the scale, the frame and the camera vote, alike on both sides.
template <typename N, typename O>
void picture(Random& r, N& a, O& b, uint64_t frame, const nxr::Mat4d& vote, const bf::render::features::Mat4d& vote_ours) {
  a.x = r.chance(0.8) ? 0 : r.pick(0, 300);
  a.y = r.chance(0.8) ? 0 : r.pick(0, 300);
  const int kind = r.pick(0, 3);
  a.width = kind == 0 ? 1280u : kind == 1 ? 3200u : uint32_t(r.pick(1, 4000));
  a.height = kind == 0 ? 720u : kind == 1 ? 1800u : uint32_t(r.pick(1, 2400));
  const float scales[] = {1.0f, 1.25f, 1.49f, 1.5f, 1.51f, 2.0f, 2.5f};
  a.scale.x = scales[r.pick(0, 6)];
  a.scale.y = r.chance(0.8) ? a.scale.x : scales[r.pick(0, 6)];
  if (r.chance(0.6)) {
    a.z_min = 1.0f;
    a.z_max = 0.0f;
  } else if (r.chance(0.5)) {
    a.z_min = 0.0f;
    a.z_max = 1.0f;
  } else {
    a.z_min = float(r.real(0.0, 1.0));
    a.z_max = r.chance(0.05) ? a.z_min : float(r.real(0.0, 1.0));
  }
  a.frame = r.chance(0.05) ? UINT64_MAX : frame;
  a.votes = uint32_t(r.pick(0, 8));
  a.offers = uint32_t(r.pick(0, 12));
  a.reprojection = r.chance(0.7) ? &vote : nullptr;
  b.x = a.x;
  b.y = a.y;
  b.width = a.width;
  b.height = a.height;
  b.scale.x = a.scale.x;
  b.scale.y = a.scale.y;
  b.z_min = a.z_min;
  b.z_max = a.z_max;
  b.frame = a.frame;
  b.votes = a.votes;
  b.offers = a.offers;
  b.reprojection = a.reprojection ? &vote_ours : nullptr;
  b.projection.px = a.projection.px;
  b.projection.py = a.projection.py;
  b.projection.cx = a.projection.cx;
  b.projection.cy = a.projection.cy;
  b.projection.a = a.projection.a;
  b.projection.b = a.projection.b;
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 20000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  Random r(seed);
  nxr::Gtao ref_ao;
  ours::Gtao our_ao;
  nxr::Ssgi ref_gi;
  ours::Ssgi our_gi;
  uint64_t checks = 0, failures = 0, refused = 0, ao_history = 0, gi_history = 0, frame = 100;
  for (uint64_t round = 0; round < rounds; ++round) {
    // Most rounds keep the settings, so that contiguous frames can use the history.
    if (round == 0 || r.chance(0.15)) {
      ours::GtaoSettings a;
      settings(r, ref_ao.settings_, a);
      our_ao.configure(a);
      ours::SsgiSettings g;
      settings(r, ref_gi.settings_, g);
      our_gi.configure(g);
    }
    frame += r.chance(0.85) ? 1 : uint64_t(r.pick(2, 5));
    nxr::Mat4d vote;
    bf::render::features::Mat4d vote_ours;
    for (int i = 0; i < 16; ++i) vote[i] = vote_ours[i] = r.real(-2.0, 2.0);
    const nxr::GtaoProjection p = camera(r);
    Random same = r;  // the GI's picture from the same draws as the AO's, sometimes
    {
      nxr::Gtao::Inputs a;
      ours::Gtao::Inputs b;
      a.projection = p;
      picture(r, a, b, frame, vote, vote_ours);
      // Apply's own refusals before the span (gtao.cpp): ours makes them in apply, so they are left out here.
      const float zs = a.z_max - a.z_min;
      if (a.width < 2 || a.height < 2 || !p.valid() || zs == 0.0f || !std::isfinite(zs)) {
        ++refused;
      } else {
        alignas(16) uint8_t theirs[288] = {};
        bool half_a = false, temporal_a = false;
        // The display's scale with an upscaler (D843), and the keep out mask (D432).
        static nxr::ITextureView some_view;
        if (r.chance(0.6)) {
          const float displays[] = {1.0f, 1.25f, 1.49f, 1.5f, 2.0f, 3.0f};
          a.display_scale.x = b.display_scale.x = displays[r.pick(0, 5)];
          a.display_scale.y = b.display_scale.y = r.chance(0.9) ? a.display_scale.x : 0.0f;
        }
        if (r.chance(0.5)) {
          a.keep_out = &some_view;
          b.keep_out.view = reinterpret_cast<VkImageView>(uintptr_t(1));  // any view that is not null
        }
        ref_ao.Reference(a, theirs, half_a, temporal_a);
        bool half_b = false, temporal_b = false, history_b = false;
        uint32_t pw = 0, ph = 0;
        const ours::Gtao::Constants k = our_ao.constants_for(b, half_b, temporal_b, history_b, pw, ph);
        ++checks;
        const bool same_bytes = std::memcmp(theirs, &k, sizeof(k)) == 0;
        if (!same_bytes || half_a != half_b || temporal_a != temporal_b) {
          if (++failures <= 10) {
            std::printf("FAIL gtao round %llu: bytes %s, half %d %d, temporal %d %d\n", (unsigned long long)round,
                        same_bytes ? "same" : "differ", half_a, half_b, temporal_a, temporal_b);
            for (size_t i = 0; i < sizeof(k); i += 4) {
              uint32_t x, y;
              std::memcpy(&x, theirs + i, 4);
              std::memcpy(&y, reinterpret_cast<const uint8_t*>(&k) + i, 4);
              if (x != y) std::printf("  byte %zu: theirs %08X ours %08X\n", i, x, y);
            }
          }
        }
        if (history_b) ++ao_history;
        // The frame's result becomes the history when the local filter ran (gtao.cpp after the temporal pass).
        if (temporal_a && r.chance(0.9)) {
          ref_ao.history_frame_ = a.frame;
          ref_ao.history_key_ = ref_ao.last_key_;
          ref_ao.history_projection_ = p;
          our_ao.keep_history(b.frame, b.projection);
        } else {
          ref_ao.history_frame_ = UINT64_MAX;
          our_ao.forget_targets();
        }
      }
    }
    {
      Random& rr = r.chance(0.5) ? same : r;
      nxr::Ssgi::Inputs a;
      ours::Ssgi::Inputs b;
      a.projection = p;
      picture(rr, a, b, frame, vote, vote_ours);
      a.ao_on = b.ao_on = r.chance(0.5);
      float ambient[3] = {float(r.real(-1.0, 5.0)), float(r.real(0.0, 1.0)), r.chance(0.1) ? NAN : 0.3f};
      if (r.chance(0.1)) a.ambient = b.ambient = ambient;
      const float zs = a.z_max - a.z_min;
      if (a.width < 16 || a.height < 16 || !p.valid() || zs == 0.0f || !std::isfinite(zs)) {
        ++refused;
      } else {
        alignas(16) uint8_t theirs[336] = {};
        bool half_a = false, local_a = false, history_a = false;
        ref_gi.Reference(a, theirs, half_a, local_a, history_a);
        bool half_b = false, local_b = false, history_b = false;
        uint32_t pw = 0, ph = 0;
        const ours::Ssgi::Constants k = our_gi.constants_for(b, half_b, local_b, history_b, pw, ph);
        ++checks;
        const bool same_bytes = std::memcmp(theirs, &k, sizeof(k)) == 0;
        if (!same_bytes || half_a != half_b || local_a != local_b || history_a != history_b) {
          if (++failures <= 10) {
            std::printf("FAIL ssgi round %llu: bytes %s, half %d %d, local %d %d, history %d %d\n",
                        (unsigned long long)round, same_bytes ? "same" : "differ", half_a, half_b, local_a, local_b,
                        history_a, history_b);
            for (size_t i = 0; i < sizeof(k); i += 4) {
              uint32_t x, y;
              std::memcpy(&x, theirs + i, 4);
              std::memcpy(&y, reinterpret_cast<const uint8_t*>(&k) + i, 4);
              if (x != y) std::printf("  byte %zu: theirs %08X ours %08X\n", i, x, y);
            }
          }
        }
        if (history_b) ++gi_history;
        if (local_a && r.chance(0.9)) {
          ref_gi.history_frame_ = a.frame;
          ref_gi.history_key_ = ref_gi.last_key_;
          ref_gi.history_projection_ = p;
          our_gi.keep_history(b.frame, b.projection);
        } else {
          ref_gi.history_frame_ = UINT64_MAX;
          our_gi.forget_targets();
        }
      }
    }
  }
  std::printf("constants: seed %llu, %llu rounds, %llu checks (%llu with the AO's history, %llu with the GI's), %llu "
              "refused before the constants, %llu failures\n",
              (unsigned long long)seed, (unsigned long long)rounds, (unsigned long long)checks,
              (unsigned long long)ao_history, (unsigned long long)gi_history, (unsigned long long)refused,
              (unsigned long long)failures);
  return failures ? 1 : 0;
}
