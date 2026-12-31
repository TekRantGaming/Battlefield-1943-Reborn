// The test of the shadow maps and the soft shadows (task T-0223): ours against NativeXRenderer's own code, taken from
// local/reborn by run.py (reference_shadows.h, nxr_shadows.cc). No GPU.
//
// 1. The shadow maps' scale (shadow_map_scale, D92) against NativeXRenderer's start, on random settings, largest
//    textures and render scales.
// 2. The kind of target of each surface (Targets::kind_for) against NativeXRenderer's TargetFor, over random runs of
//    draws, clears and resolves on a pool of surfaces (the output's size and others, depth and color, bound or not),
//    with the shadow maps on and off; the surfaces marked are kept from call to call on both sides.
// 3. The soft shadows (SoftShadows) against NativeXRenderer's ApplyOutdoorLight cascades, NoteShadowMap and its own
//    shadows.cpp (UpdateSoftShadows): random draws of the game's shaders (listed with the shadow transforms or the
//    camera, listed without them, not listed, a stage the table does not give), with random constants and float
//    bitmaps, frames, modes and texture bindings; the numbers and the cascades compared bit for bit after each step.
// 4. The soft shadow rows of the system constants (fill_system_constants, D258) against FillSystemConstants' own.
//
// Usage: test_shadows [--seed N] [--rounds N]. Exit code 0 when every check passed.
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "../src/constants.h"
#include "../src/soft_shadows.h"
#include "../src/targets.h"
#include "reference_shadows.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
}

using Rng = std::mt19937_64;

// A float: often an ordinary one, sometimes 0, a tiny or huge one, an infinity or a NaN.
float random_float(Rng& rng, float spread) {
  switch (rng() % 16) {
    case 0:
      return 0.0f;
    case 1:
      return std::bit_cast<float>(uint32_t(rng()));
    case 2:
      return std::numeric_limits<float>::quiet_NaN();
    case 3:
      return (rng() & 1 ? 1.0f : -1.0f) * std::numeric_limits<float>::infinity();
    case 4:
      return float(std::ldexp(double(rng() % 1000) / 1000.0, -int(rng() % 40)));
    default: {
      std::uniform_real_distribution<float> d(-spread, spread);
      return d(rng);
    }
  }
}

void test_scale(Rng& rng, uint32_t rounds) {
  static const double kAsked[] = {0.0, 1.0, 2.0, 2.5, 3.0, 4.0, 8.0, 16.0, -1.0};
  static const uint32_t kDimensions[] = {0, 2048, 4096, 8192, 16384, 32768, 3000};
  static const float kRender[] = {1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 4.0f};
  uint32_t scaled = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    double asked = rng() % 4 ? kAsked[rng() % 9] : double(random_float(rng, 10.0f));
    if (rng() % 64 == 0) asked = std::bit_cast<double>(uint64_t(rng()));
    const uint32_t dimension = rng() % 4 ? kDimensions[rng() % 7] : uint32_t(rng());
    const float render = rng() % 4 ? kRender[rng() % 6] : std::abs(random_float(rng, 8.0f));
    float ours = -1.0f;
    const bool ours_scaled = shadow_map_scale(asked, dimension, render, ours);
    const ref_shadows::ShadowScale theirs = ref_shadows::shadow_scale(asked, dimension, render, render);
    char what[160];
    std::snprintf(what, sizeof(what), "scale: asked %.17g, largest %u, render %.9g: ours %.9g, NativeXRenderer's %s %.9g",
                  asked, dimension, double(render), double(ours), theirs.scaled ? "scaled" : "none",
                  double(theirs.scale));
    expect(theirs.scale >= 0.0f, std::string(what) + " (its targets got another scale)");
    expect(ours_scaled == theirs.scaled && (!theirs.scaled || std::bit_cast<uint32_t>(ours) ==
                                                                     std::bit_cast<uint32_t>(theirs.scale)),
           what);
    scaled += theirs.scaled;
  }
  std::printf("shadow scale: %u settings, %u scaled\n", rounds, scaled);
}

GuestSurface make_surface(Rng& rng, bool depth, uint32_t output_width, uint32_t output_height) {
  GuestSurface s;
  s.object = 0x40000000u + uint32_t(rng() % 64) * 0x40;
  s.depth = depth;
  s.surface_info = uint32_t(rng() % 4 ? 1280 : rng() % 0x4000) | uint32_t(rng() % 3) << 16;
  s.info = uint32_t(rng() % 4 ? 0 : rng() % 0x1000) | uint32_t(depth ? rng() % 2 : rng() % 16) << 16;
  switch (rng() % 4) {
    case 0:
      s.width = output_width, s.height = output_height;
      break;
    case 1:
      s.width = s.height = 1024;
      break;
    case 2:
      s.width = output_width, s.height = 1024;  // one axis of the output's
      break;
    default:
      s.width = 1 + uint32_t(rng() % 2048), s.height = 1 + uint32_t(rng() % 2048);
      break;
  }
  return s;
}

ref_shadows::Surface reference_surface(const GuestSurface& s) {
  ref_shadows::Surface r;
  r.object = s.object, r.surface_info = s.surface_info, r.info = s.info, r.width = s.width, r.height = s.height;
  r.depth = s.depth;
  return r;
}

void test_kinds(Rng& rng, uint32_t rounds) {
  uint64_t calls = 0, shadows = 0, marked = 0;
  for (uint32_t run = 0; run < 8; ++run) {
    const bool scaled = run % 4 != 3;
    const uint32_t ow = run % 2 ? 1280 : 1024, oh = run % 2 ? 720 : 1024;
    Targets targets;  // no device: kind_for and the marks need none
    targets.set_shadow_maps(scaled, ow, oh);
    ref_shadows::reset_targets(scaled, ow, oh);
    std::vector<GuestSurface> pool;
    for (uint32_t i = 0; i < 24; ++i) pool.push_back(make_surface(rng, i % 3 != 0, ow, oh));
    pool.push_back(GuestSurface{});  // none bound
    for (uint32_t i = 0; i < rounds / 8; ++i) {
      GuestSurface s = pool[rng() % pool.size()];
      if (rng() % 8 == 0) s = make_surface(rng, rng() & 1, ow, oh);
      // The callers' bindings: a draw with or without a color surface, a clear of depth alone, a resolve or a clear
      // with a color surface bound.
      const int binding = int(rng() % 3);
      const Binding ours_binding = binding == 1 ? Binding::kDepthOnly : binding == 2 ? Binding::kWithColor
                                                                                     : Binding::kUnknown;
      const TargetKind ahead = targets.kind_of(s, ours_binding);
      const size_t maps = targets.shadow_maps();
      expect(targets.kind_of(s, ours_binding) == ahead && targets.shadow_maps() == maps, "asking ahead marks nothing");
      const TargetKind ours = targets.kind_for(s, ours_binding);
      expect(ahead == ours, "the kind of a target asked ahead");
      const int theirs = ref_shadows::target_for(reference_surface(s), binding);
      char what[200];
      std::snprintf(what, sizeof(what),
                    "kind: run %u call %u, %s %ux%u base %u pitch %u msaa %u format %u, binding %d: ours %d, "
                    "NativeXRenderer's %d",
                    run, i, s.depth ? "depth" : "color", s.width, s.height, s.edram_base(), s.pitch(), s.msaa(),
                    s.format(), binding, int(ours), theirs);
      expect(int(ours) == theirs, what);
      ++calls;
      shadows += ours == TargetKind::kShadow;
    }
    marked += targets.shadow_maps();
  }
  std::printf("target kinds: %llu calls, %llu shadow maps taken, %llu surfaces marked\n", (unsigned long long)calls,
              (unsigned long long)shadows, (unsigned long long)marked);
}

// The shaders of a draw: hashes from the light table by their columns, and others.
struct Pools {
  std::vector<uint64_t> receivers;  // vertex shaders with the shadow transforms
  std::vector<uint64_t> cameras;    // pixel shaders with cameraPos
  std::vector<uint64_t> listed;     // any listed shader
};

Pools pools() {
  Pools p;
  for (const LightShader& s : kLightShaders) {
    p.listed.push_back(s.hash);
    if (!s.pixel && s.shadow != 255) p.receivers.push_back(s.hash);
    if (s.pixel && s.camera != 255) p.cameras.push_back(s.hash);
  }
  return p;
}

uint64_t pick(Rng& rng, const Pools& p, bool vertex) {
  switch (rng() % 8) {
    case 0:
      return rng();  // most likely not listed
    case 1:
      return p.listed[rng() % p.listed.size()];  // any stage
    case 2:
      return vertex ? p.cameras[rng() % p.cameras.size()] : p.receivers[rng() % p.receivers.size()];  // other stage
    default:
      return vertex ? p.receivers[rng() % p.receivers.size()] : p.cameras[rng() % p.cameras.size()];
  }
}

// The stage's constants: the shadow transforms of a cascade are rows of an orthographic projection (a few units per
// metre on x and y, a fraction on z), the camera somewhere on the map or at 0; sometimes anything.
void fill_constants(Rng& rng, uint64_t hash, uint32_t stage, uint32_t (&regs)[256 * 4]) {
  for (uint32_t& w : regs) w = rng() % 4 ? 0u : uint32_t(rng());
  const LightShader* r = light_shader(hash, stage);
  if (!r) return;
  auto put = [&](uint32_t reg, uint32_t col, float v) {
    if (reg < 256) regs[reg * 4 + col] = std::bit_cast<uint32_t>(v);
  };
  if (!stage && r->shadow < 245) {
    const bool good = rng() % 6 != 0;  // all three cascades as the game sets them, or anything
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    for (uint32_t i = 0; i < 3; ++i) {
      const float scale = 1.0f / float(1 + rng() % 400);
      for (uint32_t row = 0; row < 3; ++row) {
        for (uint32_t col = 0; col < 4; ++col) {
          float v = (row == 2 ? 0.01f : 1.0f) * scale * unit(rng);
          if (!good) v = rng() % 3 ? random_float(rng, 1.0f) : 0.0f;
          put(r->shadow + 4 * i + row, col, v);
        }
      }
    }
  }
  if (stage && r->camera < 255) {
    for (uint32_t col = 0; col < 4; ++col) put(r->camera, col, rng() % 4 ? random_float(rng, 900.0f) : random_float(rng, 0.4f));
  }
}

void fill_bitmap(Rng& rng, uint64_t hash, uint32_t stage, uint64_t (&bitmap)[4]) {
  for (uint64_t& b : bitmap) b = rng() % 3 ? ~uint64_t(0) : rng();
  const LightShader* r = light_shader(hash, stage);
  if (!r || rng() % 4) return;
  // Leave out one register the steps read.
  const uint32_t regs[] = {r->camera, r->shadow, uint32_t(r->shadow + 4), uint32_t(r->shadow + 8)};
  const uint32_t reg = regs[rng() % 4];
  if (reg < 256) bitmap[reg >> 6] &= ~(uint64_t(1) << (reg & 63));
}

bool same_values(const SoftShadows& ours, std::string& where) {
  float theirs[16], cascades[36];
  ref_shadows::soft_values(theirs);
  ref_shadows::soft_cascades(cascades);
  if (std::memcmp(theirs, ours.values(), sizeof(theirs)) != 0) {
    where = "values";
    return false;
  }
  if (std::memcmp(cascades, ours.cascades(), sizeof(cascades)) != 0) {
    where = "cascades";
    return false;
  }
  return true;
}

void test_soft(Rng& rng, uint32_t rounds) {
  const Pools p = pools();
  static const char* const kModes[] = {"off", "soft", "softer", "Soft", ""};
  uint64_t steps = 0, nonzero = 0;
  uint64_t taken = 0, updates = 0, noted = 0;
  for (uint32_t run = 0; run < 8; ++run) {
    const uint32_t fetch = run == 7 ? UINT32_MAX : 0;
    SoftShadows ours;
    ours.set_fetch_constant(fetch);
    ref_shadows::reset_soft(fetch);
    const char* mode = kModes[1 + run % 2];
    ours.set_mode(soft_shadow_mode(mode));
    ref_shadows::set_soft_mode(mode);
    uint64_t frame = rng() % 1000;
    uint32_t regs[256 * 4];
    uint64_t bitmap[4];
    for (uint32_t draw = 0; draw < rounds / 8; ++draw) {
      if (rng() % 24 == 0) ++frame;
      if (rng() % 400 == 0) {
        mode = kModes[rng() % 5];
        ours.set_mode(soft_shadow_mode(mode));
        ref_shadows::set_soft_mode(mode);
      }
      // A draw: its vertex stage when it has float constants, its pixel stage when it has a pixel shader with float
      // constants (NativeXRenderer's DrawInternal skips a stage without), then the pixel stage's bindings.
      const bool vertex = rng() % 8 != 0;
      const bool pixel = rng() % 6 != 0;
      const uint64_t vertex_hash = pick(rng, p, true), pixel_hash = pick(rng, p, false);
      std::string where;
      if (vertex) {
        fill_constants(rng, vertex_hash, 0, regs);
        fill_bitmap(rng, vertex_hash, 0, bitmap);
        ours.stage(vertex_hash, 0, regs, bitmap, frame);
        ref_shadows::soft_stage(vertex_hash, 0, regs, bitmap, frame);
        if (!same_values(ours, where)) {
          expect(false, "soft: run " + std::to_string(run) + " draw " + std::to_string(draw) + " vertex stage: " + where);
          ref_shadows::reset_soft(fetch), ours = SoftShadows(), ours.set_fetch_constant(fetch);
          continue;
        }
      }
      if (pixel) {
        fill_constants(rng, pixel_hash, 1, regs);
        fill_bitmap(rng, pixel_hash, 1, bitmap);
        ours.stage(pixel_hash, 1, regs, bitmap, frame);
        ref_shadows::soft_stage(pixel_hash, 1, regs, bitmap, frame);
        const uint32_t bindings = uint32_t(rng() % 4);
        for (uint32_t b = 0; b < bindings; ++b) {
          const uint32_t constant = rng() % 3 ? 0 : uint32_t(rng() % 32);
          ours.bound(1, constant, frame);
          ref_shadows::soft_bound(1, constant, frame);
        }
      }
      if (rng() % 16 == 0) {  // a vertex stage's binding: never notes the map
        ours.bound(0, 0, frame);
        ref_shadows::soft_bound(0, 0, frame);
      }
      const bool same = same_values(ours, where);
      expect(same, "soft: run " + std::to_string(run) + " draw " + std::to_string(draw) + ": " + where);
      if (!same) {
        ref_shadows::reset_soft(fetch), ours = SoftShadows(), ours.set_fetch_constant(fetch);
        continue;
      }
      ++steps;
      nonzero += ours.values()[1][3] != 0.0f;
    }
    taken += ours.stats().taken, updates += ours.stats().updates, noted += ours.stats().noted;
  }
  std::printf("soft shadows: %llu draws compared bit for bit (%llu with numbers), cascades taken %llu, numbers worked "
              "out %llu, shadow maps noted %llu\n",
              (unsigned long long)steps, (unsigned long long)nonzero, (unsigned long long)taken,
              (unsigned long long)updates, (unsigned long long)noted);
  expect(updates > 0 && noted > 0 && nonzero > 0, "soft: the runs reached every step");
}

void test_rows(Rng& rng, uint32_t rounds) {
  HostDraw primitives;
  Viewport viewport{};
  SystemDraw draw;
  draw.primitives = &primitives;
  draw.viewport = &viewport;
  TextureConstants textures;
  SystemConstants c{};
  uint32_t zeroed = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    SystemRegisters regs;
    regs.color_control = uint32_t(rng());
    SystemOptions options;
    options.soft_shadow_alpha_tested = rng() & 1;
    float soft[16];
    for (float& v : soft) v = random_float(rng, 100.0f);
    std::memcpy(options.soft_shadow, soft, sizeof(soft));
    fill_system_constants(regs, draw, textures, options, c);
    float theirs[16];
    ref_shadows::fill_soft_rows((regs.color_control >> 3) & 1, options.soft_shadow_alpha_tested, soft, theirs);
    expect(std::memcmp(theirs, c.soft_shadow, sizeof(theirs)) == 0,
           "rows: color control " + std::to_string(regs.color_control) + ", alpha tested " +
               std::to_string(options.soft_shadow_alpha_tested));
    zeroed += std::memcmp(soft, c.soft_shadow, sizeof(soft)) != 0;
  }
  std::printf("soft shadow rows: %u draws, %u with the rows left 0 (D258)\n", rounds, zeroed);
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 100000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    else if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
  }
  Rng rng(seed);
  std::printf("test_shadows: seed %llu\n", (unsigned long long)seed);
  test_scale(rng, rounds / 10);
  test_kinds(rng, rounds);
  test_soft(rng, rounds);
  test_rows(rng, rounds / 10);
  std::printf("test_shadows: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
