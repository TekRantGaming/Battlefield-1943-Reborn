// The test of the features' frame and the game side API (task T-0209). Random calls against NativeXRenderer's own
// rules (reference_classes.h, built by run.py from its text in local/reborn-0814), and against a model of its frame
// phases written from renderer.cpp (named at each step below), the moments of a frame (Stage) against its text and its
// order, and the API's time windows and clamps.
//
//   test_frame --seed N --rounds N
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../../api/api.h"
#include "../frame.h"
#include "../matrices.h"
#include "reference_classes.h"

namespace f = bf::render::features;
namespace api = bf::render::api;

namespace {

uint64_t g_checks = 0, g_failures = 0;

void check(bool ok, const char* what, uint64_t round) {
  ++g_checks;
  if (ok) return;
  if (++g_failures <= 20) std::printf("FAIL round %llu: %s\n", (unsigned long long)round, what);
}

bool same_bits(float a, float b) { return std::memcmp(&a, &b, 4) == 0; }

struct Rng {
  std::mt19937_64 e;
  explicit Rng(uint64_t seed) : e(seed) {}
  uint32_t u(uint32_t n) { return uint32_t(e() % n); }
  float r(float a, float b) { return std::uniform_real_distribution<float>(a, b)(e); }
  bool chance(uint32_t percent) { return u(100) < percent; }
};

// A clip from position matrix in column form: a perspective of a random field of view times a random camera, or not
// a perspective at all, or values that are not finite.
void random_matrix(Rng& g, float out[16]) {
  const uint32_t kind = g.u(10);
  if (kind == 0) {
    for (int i = 0; i < 16; ++i) out[i] = g.r(-4.0f, 4.0f);
    return;
  }
  if (kind == 1) {
    for (int i = 0; i < 16; ++i) out[i] = i % 5 == 0 ? 1.0f : 0.0f;  // the identity: no perspective
    if (g.chance(50)) out[g.u(16)] = g.chance(50) ? NAN : INFINITY;
    return;
  }
  const float fov = g.r(0.1f, 2.9f), aspect = g.r(0.5f, 2.5f), zn = g.r(0.01f, 5.0f), zf = g.r(20.0f, 20000.0f);
  const float ys = 1.0f / std::tan(fov * 0.5f), xs = ys / aspect;
  double p[16] = {xs, 0, g.r(-0.1f, 0.1f), 0, 0, ys, g.r(-0.1f, 0.1f), 0, 0, 0, zf / (zf - zn), -zn * zf / (zf - zn),
                  0, 0, 1, 0};
  if (kind == 2) std::swap(p[10], p[11]);  // a broken z row
  // A camera: a rotation about y then x, and a place.
  const double a = g.r(-3.1f, 3.1f), b = g.r(-1.5f, 1.5f);
  const double ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
  const double rot[9] = {ca, 0, -sa, sa * sb, cb, ca * sb, sa * cb, -sb, ca * cb};
  const double t[3] = {g.r(-500, 500), g.r(-50, 300), g.r(-500, 500)};
  double v[16] = {};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) v[r * 4 + c] = rot[r * 3 + c];
    v[r * 4 + 3] = -(rot[r * 3] * t[0] + rot[r * 3 + 1] * t[1] + rot[r * 3 + 2] * t[2]);
  }
  v[15] = 1;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += p[r * 4 + k] * v[k * 4 + c];
      out[r * 4 + c] = float(s);
    }
  }
  if (kind == 3) out[g.u(16)] += g.r(-1.0f, 1.0f);  // noise
}

// The vertex stage's 256 vec4 with matrices in some of them, and a bitmap of those the shader reads.
struct Constants {
  std::array<float, 1024> file{};
  uint64_t bitmap[4] = {};
};

// A random matrix at four registers, each of which the shader reads with `percent`.
void put_matrix(Rng& g, Constants& c, uint32_t at, uint32_t percent) {
  float mat[16];
  random_matrix(g, mat);
  const bool transposed = g.chance(50);
  for (int r = 0; r < 4; ++r) {
    for (int col = 0; col < 4; ++col) c.file[size_t(at) * 4 + r * 4 + col] = transposed ? mat[col * 4 + r] : mat[r * 4 + col];
  }
  for (uint32_t i = 0; i < 4; ++i) {
    if (g.chance(percent)) c.bitmap[(at + i) >> 6] |= uint64_t(1) << ((at + i) & 63);
  }
}

// A vertex shader of the table of matrices, or another.
uint64_t random_vertex_hash(Rng& g) {
  return g.chance(60) ? ref::table_hash(g.u(ref::table_size())) : g.e();
}

void random_constants(Rng& g, Constants& c) {
  for (float& v : c.file) v = g.r(-2.0f, 2.0f);
  for (uint64_t& b : c.bitmap) b = 0;
  const uint32_t matrices = g.u(4);
  for (uint32_t m = 0; m < matrices; ++m) put_matrix(g, c, g.u(252), 95);
  const uint32_t more = g.u(40);
  for (uint32_t i = 0; i < more; ++i) {
    const uint32_t r = g.u(256);
    c.bitmap[r >> 6] |= uint64_t(1) << (r & 63);
  }
}

void test_perspective(Rng& g, uint64_t round) {
  float m[16];
  random_matrix(g, m);
  uint8_t bytes[64];
  std::memcpy(bytes, m, 64);
  for (bool t : {false, true}) {
    check(f::looks_like_perspective(bytes, t) == ref::looks_like_perspective(bytes, t), "looks_like_perspective",
          round);
    const f::Mat4d ours = f::matrix_at(bytes, 0, t);
    const std::array<double, 16> theirs = ref::matrix_at(bytes, 0, t);
    check(std::memcmp(ours.data(), theirs.data(), sizeof(theirs)) == 0, "matrix_at", round);
    f::Projection p;
    float q[6];
    const bool a = f::projection_from_matrix(ours, p), b = ref::from_matrix(theirs, q);
    check(a == b, "projection_from_matrix result", round);
    if (a && b) {
      check(same_bits(p.px, q[0]) && same_bits(p.py, q[1]) && same_bits(p.cx, q[2]) && same_bits(p.cy, q[3]) &&
                same_bits(p.a, q[4]) && same_bits(p.b, q[5]),
            "projection_from_matrix values", round);
    }
  }
  Constants c;
  random_constants(g, c);
  f::VertexConstants packed;
  f::pack_vertex_constants(c.file.data(), c.bitmap, packed);
  uint32_t i1 = 0, i2 = 0;
  bool t1 = false, t2 = false;
  const bool a = f::find_perspective(packed.values.data(), packed.registers.data(), uint32_t(packed.registers.size()),
                                     i1, t1);
  const bool b = ref::find_matrix(packed.values.data(), packed.registers.data(), uint32_t(packed.registers.size()), i2,
                                  t2);
  check(a == b && (!a || (i1 == i2 && t1 == t2)), "find_perspective", round);

  // The table of matrices (D310): a listed shader's camera, or the search. Often the named registers hold a matrix.
  const uint64_t hash = random_vertex_hash(g);
  uint8_t row[4];
  const bool listed = ref::listed(hash, row);
  const f::MatrixRegisters* mine = f::matrix_registers(hash);
  check((mine != nullptr) == listed, "matrix_registers finds the same", round);
  if (mine && listed) {
    check(mine->camera == row[0] && mine->kind == row[1] && mine->world == row[2] && mine->bones == row[3],
          "matrix_registers' row", round);
    if (mine->camera != f::kNoRegister && g.chance(70)) put_matrix(g, c, mine->camera, 97);
  }
  f::pack_vertex_constants(c.file.data(), c.bitmap, packed);
  uint32_t index = 0, reg = 0;
  const bool theirs = !packed.registers.empty() &&
                      ref::find_camera(hash, packed.values.data(), packed.registers.data(),
                                       uint32_t(packed.registers.size()), index, t2);
  f::VertexConstants scratch;
  const bool ours = f::find_camera(hash, c.file.data(), c.bitmap, scratch, reg, t1);
  check(ours == theirs && (!ours || (reg == packed.registers[index] && t1 == t2)), "find_camera", round);

  // The product and the inverse, bit for bit.
  f::Mat4d x, y;
  for (int i = 0; i < 16; ++i) x[i] = m[i], y[i] = g.r(-3.0f, 3.0f);
  const f::Mat4d product = f::multiply(x, y);
  const std::array<double, 16> product2 = ref::multiply(x, y);
  check(std::memcmp(product.data(), product2.data(), sizeof(product2)) == 0, "multiply", round);
  f::Mat4d inverse{};
  std::array<double, 16> inverse2{};
  const bool has = f::invert(g.chance(50) ? x : y, inverse);
  (void)has;
  const bool a1 = f::invert(x, inverse), b1 = ref::invert(x, inverse2);
  check(a1 == b1 && (!a1 || std::memcmp(inverse.data(), inverse2.data(), sizeof(inverse2)) == 0), "invert", round);
}

void test_hashes(Rng& g, uint64_t round) {
  static const uint64_t known[] = {0x962547C8BB566F8Bull, 0x8DD620FF8D8BB8FAull, 0x589877255C25EA63ull,
                                   0x60BD629ABC6BFCFCull, 0xBEAD02FECCE1E2EAull, 0x2715129AEB1C7AE7ull,
                                   0xED75062BA2E66F5Dull, 0xC7F420106FAD9628ull, 0xFEFCD04010C7CA86ull,
                                   0x1139C2856EADF277ull, 0xF819F26C2C47D01Bull, 0, 1};
  auto pick = [&]() { return g.chance(70) ? known[g.u(sizeof(known) / 8)] : g.e(); };
  const uint64_t vs = pick(), ps = pick();
  check(f::is_scope_mask(vs, ps) == ref::is_scope_mask(vs, ps), "is_scope_mask", round);
  check(f::is_sea_shader(ps) == ref::is_sea_shader(ps), "is_sea_shader", round);
}

// The frame phases' model, from renderer.cpp of Reborn 96ff0b1f, with box_2d_after_composite and its condition on:
// ExecuteResolve sets g_hud_phase 1 and g_scene_copied_this_frame at the scene copy (3383); ExecuteDraw, for a draw
// whose first target has the output's size: phase 1 is the composite, phase 2 the HUD, else with no scene copy in this
// frame or the last a 2D frame's draw (1688 to 1692), and the composite sets phase 2 after the draw (1856);
// ExecutePresent sets phase 0 and moves the copy flag on (4092 to 4096). D119: the view waits while there is none and
// none reached the upscale point (SetSceneStart, 1704), and the upscale point ends it (3070), only an open one. D132:
// the AO point once a frame, inside the view.
struct Model {
  int phase = 0;
  bool copied = false, copied_last = false, view = false, done = false, ao_done = false;
};

void test_frame_sequence(Rng& g, uint64_t round) {
  f::Frame frame;
  ref::Weapon weapon;
  Model m;
  const uint32_t steps = 50 + g.u(200);
  for (uint32_t s = 0; s < steps; ++s) {
    const uint32_t what = g.u(100);
    if (what < 8) {
      frame.present();
      weapon.present();
      m.phase = 0;
      m.copied_last = m.copied;
      m.copied = false;
      m.view = m.done = m.ao_done = false;
      continue;
    }
    if (what < 30) {
      // A Resolve.
      f::ResolveCall call;
      call.caller = g.chance(50) ? 0x82586834u : g.chance(50) ? 0x825868A4u : 0x82000000u + g.u(0x100000);
      call.surface_bound = g.chance(90);
      call.surface_depth = g.chance(40);
      call.surface_width = g.chance(60) ? 1280 : 640;
      call.surface_height = g.chance(60) ? 720 : 360;
      call.has_texture = g.chance(90);
      // A 2D texture's fetch constant of 1280 x 720 or another size, format 6 or another.
      const uint32_t w = g.chance(60) ? 1280 : g.chance(50) ? 64 : 640, h = w == 1280 ? 720 : w == 64 ? 64 : 360;
      call.fetch[0] = 2 | (g.u(8) << 22);
      call.fetch[1] = (g.chance(50) ? 6 : g.u(64)) | (0x10000u << 12);
      call.fetch[2] = (w - 1) | ((h - 1) << 13);
      call.fetch[5] = (g.chance(85) ? 1u : g.u(4)) << 9;
      call.level = g.chance(85) ? 0 : 1;
      call.slice = g.chance(85) ? 0 : 1;
      const f::ResolveOutcome out = frame.resolve(call, nullptr, 0);
      const f::ResolvePoints& p = out.points;
      bool view_end = false, ao = false;
      if (p.upscale_point && m.view) {
        view_end = true;
        m.done = true;
        m.view = false;
      }
      if (p.ao_point && m.view && !m.ao_done) ao = m.ao_done = true;
      if (p.scene_copy) m.phase = 1, m.copied = true;
      check(out.view_end == view_end, "the upscale point ends the view", round);
      check(out.ao_main == ao, "the AO point once a frame in the view", round);
      check(frame.hud_phase() == m.phase && frame.scene_copied_this_frame() == m.copied, "the scene copy's phase",
            round);
      continue;
    }
    // A draw.
    Constants c;
    random_constants(g, c);
    f::DrawInfo d;
    d.vertex_hash = random_vertex_hash(g);
    if (const f::MatrixRegisters* row = f::matrix_registers(d.vertex_hash)) {
      if (row->camera != f::kNoRegister && g.chance(60)) put_matrix(g, c, row->camera, 98);
    }
    d.pixel_hash = g.e();
    d.pixel_shader = g.chance(90);
    const bool output = g.chance(70);
    d.color_count = g.chance(85) ? 1 + g.u(3) : 0;
    d.color0_width = d.color_count ? (output ? 1280 : 512) : 0;
    d.color0_height = d.color_count ? (output ? 720 : 256) : 0;
    d.sized_width = d.color_count ? d.color0_width : (output ? 1280 : 1024);
    d.sized_height = d.color_count ? d.color0_height : (output ? 720 : 1024);
    d.depth_enable = g.chance(70);
    d.depth_write = g.chance(60);
    static const float z[][2] = {{0.995f, 0.01f}, {0.0f, 1.0f}, {1.0f, 0.0f}, {0.04f, 0.0f}, {0.03f, 0.001f},
                                 {0.999f, 0.06f}, {0.0f, 0.5f}};
    const uint32_t zi = g.u(7);
    d.z_min = z[zi][0];
    d.z_max = z[zi][1];
    const bool constants = g.chance(90);
    if (constants) {
      d.vertex_registers = c.file.data();
      std::memcpy(d.vertex_float_bitmap, c.bitmap, sizeof(c.bitmap));
    }
    // The model of D119 and the phases, before the draw.
    bool view_start = false;
    f::VertexConstants packed;
    if (constants) f::pack_vertex_constants(c.file.data(), c.bitmap, packed);
    const bool output_sized = d.sized_width == 1280 && d.sized_height == 720;
    if (!m.view && !m.done && output_sized && d.depth_write && constants && !packed.registers.empty()) {
      uint32_t index = 0;
      bool t = false;
      if (ref::find_camera(d.vertex_hash, packed.values.data(), packed.registers.data(),
                           uint32_t(packed.registers.size()), index, t)) {
        view_start = m.view = true;
      }
    }
    bool composite = false, hud = false, frame_2d = false;
    if (d.color_count && d.color0_width == 1280 && d.color0_height == 720) {
      if (m.phase == 1) {
        composite = true;
      } else if (m.phase == 2) {
        hud = true;
      } else if (!m.copied && !m.copied_last) {
        frame_2d = true;
      }
    }
    ref::WeaponResult w;
    if (constants) {
      w = weapon.classify(d.vertex_hash, reinterpret_cast<const uint32_t*>(c.file.data()), c.bitmap, d.z_min, d.z_max);
    }
    const f::DrawPoints before = frame.preview(d), again = frame.preview(d);
    const f::DrawPoints out = frame.draw(d, g.chance(50));  // with the preview's answer, or decided again
    check(before.classes == out.classes && before.view_start == out.view_start && before.composite == out.composite &&
              before.hud == out.hud && before.frame_2d == out.frame_2d && before.scene_color == out.scene_color &&
              before.scene_depth == out.scene_depth && again.classes == out.classes,
          "a preview answers as the draw does and changes nothing", round);
    if (composite) m.phase = 2;
    check(out.view_start == view_start, "D119 view start", round);
    check(out.composite == composite && out.hud == hud && out.frame_2d == frame_2d, "composite, HUD, 2D frame", round);
    check(frame.hud_phase() == m.phase, "the phase after the draw", round);
    check(((out.classes & f::kClassWeapon) != 0) == (constants && w.weapon), "ClassifyWeapon: the weapon", round);
    check(((out.classes & f::kClassWeaponWorld) != 0) == (constants && w.world), "ClassifyWeapon: the world's py",
          round);
  }
}

// What a listener heard, in order.
struct Heard : f::Listener {
  std::vector<std::string> said;
  bool leave_out = false;
  uint32_t starts = 0;
  void stage(f::Stage s, const f::StageInfo& info) override {
    check(info.stage == s, "a stage's own name", 0);
    said.push_back(std::string(f::stage_name(s)) + (s == f::Stage::kFog && info.dome ? " at the dome" : "") +
                   (info.clear ? " clear" : "") + (info.draw ? " draw" : "") + (info.resolve ? " resolve" : "") +
                   (info.drawn ? " drawn" : ""));
  }
  bool draw_start(const f::DrawStart&) override {
    ++starts;
    return !leave_out;
  }
  void before_depth_clear(const f::StageInfo& info) override {
    check(info.clear, "a depth clear's own call", 0);
    said.push_back("depth clear");
  }
};

// The moments of a frame. The fog, the late sky and the colour before the effects against ExecuteDraw's own blocks
// and FogBeforeDepthClear (reference_classes.h Moments); the sea (draw.cpp 3181, 4100, 5226 and 8128: due after a sea
// shader drew into an output sized colour, taken before the next draw of another pixel shader or by the fog), the
// order of the opaque end (ApplyOpaqueEffects) and of the upscale point (ExecuteResolve, UpscaleScene) against a model.
void test_moments(Rng& g, uint64_t round) {
  f::Frame frame;
  Heard heard;
  frame.add(&heard);
  const bool temporal = g.chance(50);
  const bool fog_first = g.chance(30);  // ours alone: the fog before the first draw one can see through
  frame.set_fog_first(fog_first);
  frame.set_temporal(temporal);
  ref::Moments theirs;
  static uint64_t presents = 0;  // never the same frame twice: the blocks keep theirs in statics
  ++presents;
  bool view = false, done = false, ao_done = false, color = false, depth = false, terrain = false, sea = false;
  bool over = false;  // kOverFog is still to come in this frame (ours alone: theirs draws it in ApplyFog, at the dome)
  theirs.begin(presents);
  auto tell_view = [&] { theirs.view(view, color, depth); };
  tell_view();
  uint32_t color_word = 1, depth_word = 1;
  std::vector<std::string> want;
  auto take = [&](const char* suffix) {
    for (ref::Moment m : theirs.said) {
      if (m == ref::Moment::kFog || m == ref::Moment::kFogAtDome) {
        if (sea) want.push_back(std::string("after sea") + suffix);
        sea = false;
      }
      want.push_back(std::string(m == ref::Moment::kEffects   ? "effects"
                                 : m == ref::Moment::kLateSky ? "late sky"
                                 : m == ref::Moment::kFog     ? "fog"
                                                              : "fog at the dome") +
                     suffix);
      if (over && (m == ref::Moment::kFog || m == ref::Moment::kFogAtDome)) {
        want.push_back(std::string("over fog") + suffix);
        over = false;
      }
    }
    theirs.said.clear();
  };
  // Without a fog in the frame: before the depth's clear or at the upscale point, whichever comes first.
  auto take_over = [&](const char* suffix) {
    if (over) want.push_back(std::string("over fog") + suffix);
    over = false;
  };
  auto compare = [&](const char* what) {
    if (heard.said != want && g_failures < 5) {
      std::string a, b;
      for (const std::string& s : heard.said) a += "[" + s + "]";
      for (const std::string& s : want) b += "[" + s + "]";
      std::printf("  ours   %s\n  theirs %s\n", a.c_str(), b.c_str());
    }
    check(heard.said == want, what, round);
    heard.said.clear();
    want.clear();
  };
  Constants c;
  float perspective[16] = {1.2f, 0, 0, 0, 0, 2.1f, 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1, 0};
  std::memcpy(&c.file[0], perspective, sizeof(perspective));
  bool dome_camera = false;
  const uint32_t steps = 60 + g.u(200);
  for (uint32_t s = 0; s < steps; ++s) {
    const uint32_t what = g.u(100);
    if (what < 4) {
      frame.present();
      theirs.begin(++presents);
      view = done = ao_done = color = depth = terrain = sea = over = dome_camera = false;
      tell_view();
      compare("nothing is said at a Present");
      continue;
    }
    if (what < 10) {
      const bool scene = g.chance(60), by_resolve = g.chance(50);
      frame.depth_clear(scene, by_resolve);
      // FogBeforeDepthClear compares with g_scene_depth, which is none outside the view.
      theirs.clear(scene && depth);
      take(" clear");
      if (scene) take_over(" clear");
      if (scene) want.push_back("depth clear");
      if (scene && !depth) {
        // The driver never calls the scene's depth its own while there is none: not compared.
        heard.said.clear();
        want.clear();
        // The flag stays in the reference, ours is gone: the same state again from a Present.
        frame.present();
        theirs.begin(++presents);
        view = done = ao_done = color = depth = terrain = sea = over = dome_camera = false;
        tell_view();
      }
      compare("before a depth clear");
      continue;
    }
    if (what < 20) {
      // The Resolve of the AO point or of the upscale point.
      f::ResolveCall call;
      const bool ao = g.chance(60);
      call.caller = ao ? 0x825868A4u : 0x82586834u;
      call.surface_bound = true;
      call.surface_depth = ao;
      call.surface_width = 1280;
      call.surface_height = 720;
      call.has_texture = true;
      call.fetch[0] = 2;
      call.fetch[1] = 6 | (0x10000u << 12);
      call.fetch[2] = 1279 | (719u << 13);
      call.fetch[5] = 1u << 9;
      call.level = 1;  // not the scene copy: the phases stay
      const f::ResolveOutcome out = frame.resolve_before(call);
      check(out.points.ao_point == ao && out.points.upscale_point == !ao, "the test's own points", round);
      if (ao) {
        if (view && !ao_done) {
          ao_done = true;
          if (color && depth) {
            for (const char* n : {"opaque start", "models", "ground decals", "late models", "ground rings",
                                  "opaque sky", "surface mask", "occlusion", "light"}) {
              want.push_back(std::string(n) + " resolve");
            }
            theirs.opaque_end(terrain);
            over = true;
          }
          if (color) want.push_back("opaque end resolve");
        }
      } else {
        want.push_back("reactive resolve");
        theirs.upscale();
        take(" resolve");
        take_over(" resolve");
        want.push_back("particles resolve");
        if (!(temporal && view)) want.push_back("lens resolve");
        want.push_back("scene end resolve");
        if (view) {
          want.push_back("upscale resolve");
          if (temporal) want.push_back("lens resolve");
          for (const char* n : {"motion blur", "depth of field", "sun rays", "skin bloom", "view end"}) {
            want.push_back(std::string(n) + " resolve");
          }
          view = color = depth = false;
          done = true;
          tell_view();
        }
      }
      compare("a Resolve's moments");
      continue;
    }
    // A draw. The dome, an effect, the sea, the terrain, one of the world's, a quad over the screen, any other.
    static const uint64_t effect[] = {0x0F79C07341B8A6DAull, 0x2787E655836200FEull, 0x56764E04420DC7EFull,
                                      0x66C95D39154FF344ull, 0x92E4718A17BA7DE8ull, 0xCB44050787464809ull,
                                      0xDE60E17F72CE8181ull, 0xE20CB2628975A77Dull, 0x1AA831CDF5B75782ull,
                                      0xCECF4C44CCC81788ull};
    static const uint64_t sea_shader[] = {0x589877255C25EA63ull, 0x60BD629ABC6BFCFCull, 0xBEAD02FECCE1E2EAull,
                                          0x2715129AEB1C7AE7ull, 0xED75062BA2E66F5Dull, 0xC7F420106FAD9628ull,
                                          0xFEFCD04010C7CA86ull, 0x1139C2856EADF277ull, 0xF819F26C2C47D01Bull};
    f::DrawInfo d;
    f::DrawStart start;
    const uint32_t kind = g.u(10);
    d.pixel_shader = g.chance(94);
    d.vertex_hash = kind == 0 ? f::kSkyDomeVertex : 0x1111111111111111ull;
    d.pixel_hash = kind == 0   ? (g.chance(80) ? f::kSkyDomePixel : f::kSkyDomeHalfPixel)
                   : kind == 1 ? effect[g.u(10)]
                   : kind == 2 ? sea_shader[g.u(9)]
                               : g.e();
    const bool output = g.chance(85);
    d.color_count = g.chance(90) ? 1 : 0;
    d.color0_width = d.color_count ? (output ? 1280 : 640) : 0;
    d.color0_height = d.color_count ? (output ? 720 : 360) : 0;
    d.depth_bound = g.chance(85);
    if (!d.color_count) d.depth_bound = true;
    d.sized_width = d.color_count ? d.color0_width : 1280;
    d.sized_height = d.color_count ? d.color0_height : 720;
    d.depth_enable = g.chance(75);
    d.depth_write = d.depth_enable && g.chance(75);
    uint32_t fetch[32][6] = {};
    if (kind == 3) {
      d.vertex_textures.push_back({0, false});
      fetch[0][0] = 2;
      fetch[0][1] = 24;  // k_16
      fetch[0][2] = 2047 | (2047u << 13);
      fetch[0][5] = 1u << 9;
      d.fetch = fetch;
    }
    const bool constants = g.chance(35);
    if (constants) {
      d.vertex_registers = c.file.data();
      d.vertex_float_bitmap[0] = 0xF;
    }
    d.z_min = 0.0f;
    d.z_max = 1.0f;
    if (g.chance(8)) color_word = g.u(3);
    if (g.chance(8)) depth_word = g.u(3);
    start.vertex_hash = d.vertex_hash;
    start.pixel_hash = d.pixel_hash;
    start.pixel_shader = d.pixel_shader;
    start.initiator = ((g.chance(40) ? 6u : g.u(5000)) << 16) | ((g.chance(60) ? 2u : g.u(3)) << 6) | 4;
    start.color_info = color_word;
    start.depth_info = depth_word;
    start.depth_control = (d.depth_enable ? 2 : 0) | (d.depth_write ? 4 : 0);
    start.blend_control = 0x00010000u | (g.chance(50) ? 1u : g.u(0x2000));
    start.first_width = d.sized_width;
    start.first_height = d.sized_height;
    start.color0_width = d.color0_width;
    start.color0_height = d.color0_height;
    heard.leave_out = g.chance(8);
    const uint32_t starts = heard.starts;
    const bool drawn = frame.draw_start(start);
    check(drawn == !heard.leave_out && heard.starts == starts + 1, "draw_start asks and answers", round);
    ref::MomentDraw r;
    r.pixel_shader = start.pixel_shader;
    r.pixel_hash = start.pixel_hash;
    r.initiator = start.initiator;
    r.color_info = start.color_info;
    r.depth_info = start.depth_info;
    // (What is not tested against the depth is none of the world's for theirs, so that stands for a draw one can see through.)
    r.depth_control = fog_first && (start.blend_control & 0x1FFF) != 1 ? start.depth_control & ~2u : start.depth_control;
    r.first_width = start.first_width;
    r.first_height = start.first_height;
    theirs.draw(r);
    take(" draw");
    if (d.vertex_hash == f::kSkyDomeVertex && !dome_camera) {
      dome_camera = true;
      theirs.dome_camera(presents);
      want.push_back("before dome draw");
    }
    const bool is_sea = d.pixel_shader && ref::is_sea_shader(d.pixel_hash);
    if (drawn && sea && !is_sea) {
      sea = false;
      want.push_back("after sea draw");
    }
    compare("a draw's moments");
    const bool asked = g.chance(50);
    if (asked) frame.preview(d);
    compare("a preview says nothing");
    if (!drawn) continue;
    const f::DrawPoints out = frame.draw(d, asked);
    // (The dome's shader names c0 for its matrix in the table, the others are searched: c0 holds one for both.)
    const bool starts_view = !view && !done && d.sized_width == 1280 && d.depth_write && constants;
    check(out.view_start == starts_view, "the view's start of the test's own matrix", round);
    if ((out.classes & f::kClassTerrain) && view && !ao_done) terrain = true;
    if (starts_view) view = true, color = depth = terrain = false;
    if (view && d.color_count && output) {
      color = true;
      if (d.depth_bound) depth = true;
    }
    check(out.scene_color == (view && d.color_count && output) &&
              out.scene_depth == (view && d.color_count && output && d.depth_bound),
          "the scene's targets", round);
    if (is_sea && d.color_count && output) sea = true;
    tell_view();
    compare("nothing is said after a draw outside the composite");
  }
  // The composite's moments and the hidden HUD.
  f::ResolveCall copy;
  copy.caller = 0x82586834u;
  copy.surface_bound = true;
  copy.surface_width = 1280;
  copy.surface_height = 720;
  copy.has_texture = true;
  copy.fetch[0] = 2;
  copy.fetch[1] = 6 | (0x10000u << 12);
  copy.fetch[2] = 1279 | (719u << 13);
  copy.fetch[5] = 1u << 9;
  frame.present();
  heard.said.clear();
  frame.set_hud_hidden(true);
  if (frame.resolve(copy, nullptr, 0).points.scene_copy) {
    heard.said.clear();
    f::DrawStart start;
    f::DrawInfo d;
    d.color_count = 1;
    d.color0_width = d.sized_width = start.first_width = 1280;
    d.color0_height = d.sized_height = start.first_height = 720;
    heard.leave_out = false;
    check(frame.draw_start(start), "the composite is drawn with the HUD hidden", round);
    check(frame.draw(d).composite, "the composite", round);
    want = {"night drawn", "skin overlay drawn", "scope drawn"};
    compare("the composite's moments");
    check(!frame.draw_start(start), "a hidden HUD's draw is left out", round);
    frame.set_hud_hidden(false);
    check(frame.draw_start(start) && frame.draw(d).hud, "the HUD's draw", round);
    compare("nothing is said at the HUD's draws");
  } else {
    check(false, "the test's own scene copy", round);
  }
}

// The API's windows and clamps (native_x_renderer.cpp, dof.cpp, weapon_skin.cpp, draw.cpp, grass.cpp, sky.cpp).
// Who is told what (Tell). The same frames for two sets of listeners: one takes every call, the other only some, which
// it changes at its Presents or is told to change between the frames. Each must hear exactly the calls it asked for,
// and all of them together in the same order.
struct Line {
  uint32_t who = 0, tell = 0;  // the listener and the Tell bit of the call
  std::string call;
  bool operator==(const Line&) const = default;
};
struct Teller : f::Listener {
  uint32_t who = 0;
  std::vector<Line>* log = nullptr;
  f::Frame* frame = nullptr;
  uint32_t ask = 0;  // what present() asks for, kTellAll + 1: nothing new
  void say(uint32_t tell, std::string call) { log->push_back({who, tell, std::move(call)}); }
  void stage(f::Stage s, const f::StageInfo&) override { say(f::kTellStage, f::stage_name(s)); }
  bool draw_start(const f::DrawStart&) override { return say(f::kTellDrawStart, "draw start"), true; }
  void before_depth_clear(const f::StageInfo&) override { say(f::kTellDepthClear, "depth clear"); }
  void before_resolve(const f::ResolveOutcome&) override { say(f::kTellResolve, "before Resolve"); }
  void scene_copy(const f::ResolveOutcome&) override { say(f::kTellResolve, "scene copy"); }
  void upscale_point(const f::ResolveOutcome&) override { say(f::kTellResolve, "upscale point"); }
  void ao_point(const f::ResolveOutcome&) override { say(f::kTellResolve, "AO point"); }
  void after_resolve(const f::ResolveOutcome&) override { say(f::kTellResolve, "after Resolve"); }
  void view_start(const f::DrawInfo&, const f::DrawPoints&) override { say(f::kTellDraw, "view start"); }
  void composite(const f::DrawInfo&, const f::DrawPoints&) override { say(f::kTellDraw, "composite"); }
  void draw(const f::DrawInfo&, const f::DrawPoints&) override { say(f::kTellDraw, "draw"); }
  void drawn(const f::DrawInfo&, const f::DrawPoints&) override { say(f::kTellDrawn, "drawn"); }
  void present() override {
    say(f::kTellPresent, "present");
    if (ask <= f::kTellAll) frame->want(this, ask);
  }
};

void test_tell(Rng& g, uint64_t round) {
  constexpr uint32_t kListeners = 4;
  f::Frame every, some;
  std::vector<Line> heard_every, heard_some;
  Teller a[kListeners], b[kListeners];
  uint32_t calls[kListeners];
  std::vector<uint32_t> order;
  for (uint32_t i = 0; i < kListeners; ++i) {
    a[i].who = b[i].who = i;
    a[i].log = &heard_every, b[i].log = &heard_some;
    a[i].frame = &every, b[i].frame = &some;
    a[i].ask = f::kTellAll + 1;
    calls[i] = g.chance(30) ? uint32_t(f::kTellPresent) : g.u(f::kTellAll + 1);
    if (g.chance(20)) {
      every.add_first(&a[i]), some.add_first(&b[i], calls[i]);
      order.insert(order.begin(), i);
    } else {
      every.add(&a[i]), some.add(&b[i], calls[i]);
      order.push_back(i);
    }
  }
  Constants c;
  float perspective[16] = {1.2f, 0, 0, 0, 0, 2.1f, 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1, 0};
  std::memcpy(&c.file[0], perspective, sizeof(perspective));
  c.bitmap[0] = 15;
  for (uint32_t s = 0; s < 120; ++s) {
    uint32_t wanted = 0;
    for (uint32_t i = 0; i < kListeners; ++i) wanted |= calls[i];
    check(some.wants_draws() == ((wanted & ~uint32_t(f::kTellResolve | f::kTellPresent)) != 0),
          "whether the draws are asked for", round);
    const uint32_t what = g.u(100);
    uint32_t next[kListeners];
    std::copy(std::begin(calls), std::end(calls), next);
    if (what < 8) {
      for (uint32_t i = 0; i < kListeners; ++i) {
        const uint32_t asked = g.chance(50) ? uint32_t(f::kTellAll) + 1 : g.u(f::kTellAll + 1);
        b[i].ask = f::kTellAll + 1;
        if (asked > f::kTellAll) continue;
        if (calls[i] & f::kTellPresent) {
          b[i].ask = asked;
        } else {
          some.want(&b[i], asked);  // from outside: heard from this Present's end on as well
        }
        next[i] = asked;
      }
      every.present(), some.present();
    } else if (what < 25) {
      f::ResolveCall call;
      call.caller = g.chance(50) ? 0x82586834u : 0x825868A4u;
      call.surface_bound = true;
      call.surface_depth = g.chance(50);
      call.surface_width = 1280, call.surface_height = 720;
      call.has_texture = true;
      call.fetch[0] = 2, call.fetch[1] = 6 | (0x10000u << 12), call.fetch[2] = 1279 | (719u << 13), call.fetch[5] = 1u << 9;
      call.level = g.chance(50);
      every.resolve(call, nullptr, 0), some.resolve(call, nullptr, 0);
    } else if (what < 30) {
      const bool scene = g.chance(70);
      every.depth_clear(scene, false), some.depth_clear(scene, false);
    } else {
      f::DrawStart d;
      f::DrawInfo i;
      d.vertex_hash = i.vertex_hash = g.chance(20) ? f::kSkyDomeVertex : g.e();
      d.pixel_hash = i.pixel_hash = g.chance(20) ? f::kSkyDomePixel : g.chance(20) ? f::kSkyDomeHalfPixel : g.e();
      d.pixel_shader = i.pixel_shader = g.chance(90);
      d.first_width = i.color0_width = i.sized_width = g.chance(80) ? 1280 : 640;
      d.first_height = i.color0_height = i.sized_height = 720;
      i.color_count = 1;
      i.depth_bound = i.depth_enable = i.depth_write = g.chance(80);
      i.vertex_registers = c.file.data();
      std::memcpy(i.vertex_float_bitmap, c.bitmap, sizeof(c.bitmap));
      check(every.draw_start(d) == some.draw_start(d), "the same draws are left out", round);
      check(every.draw(i).classes == some.draw(i).classes, "the same classes", round);
    }
    std::vector<Line> wanted_lines;
    for (const Line& line : heard_every) {
      if (line.tell & calls[line.who]) wanted_lines.push_back(line);
    }
    check(heard_some == wanted_lines, "each listener hears what it asked for, in the same order", round);
    heard_every.clear(), heard_some.clear();
    std::copy(std::begin(next), std::end(next), calls);
  }
}

void test_api(Rng& g, uint64_t round) {
  api::reset_for_test();
  const float x = g.r(-100.0f, 1400.0f), y = g.r(-100.0f, 800.0f);
  api::NoteHudMarker(x, y);
  double mx = 0;
  check(api::NearHudMarker(x + 1.0, y, 2.0, &mx) && mx == x, "a HUD marker is found", round);
  api::advance_clock_for_test(0.21);
  check(!api::NearHudMarker(x, y, 2.0), "a HUD marker goes after 0.2 s", round);

  const float v[3] = {1, 0, 0};
  float r[3], u[3], b[3], t = 0, zoom = 0;
  const float z = g.r(-1.0f, 3.0f);
  api::NoteScopeView(true, v, v, v, g.chance(20) ? NAN : g.r(0.0f, 5.0f), z);
  check(api::ScopeView(r, u, b, t, zoom) && zoom == std::clamp(z, 0.0f, 2.0f) && t >= 0.05f && t <= 4.0f,
        "the scope view, clamped", round);
  api::advance_clock_for_test(0.26);
  check(!api::ScopeView(r, u, b, t, zoom), "the scope view goes after 0.25 s", round);

  const float blend = g.r(-1.0f, 2.0f);
  api::SetAdsBlend(blend);
  check(api::ads_blend() == std::clamp(blend, 0.0f, 1.0f), "the ADS blend, clamped", round);
  api::advance_clock_for_test(0.26);
  check(api::ads_blend() == 0.0f, "the ADS blend goes after 0.25 s", round);

  api::SetWeaponSkin(1);
  api::HideCrosshair();
  api::SetObjectMotionBlurPaused();
  check(api::weapon_skin() == 1 && api::crosshair_hidden() && api::object_motion_blur_paused(), "the quarter seconds",
        round);
  api::advance_clock_for_test(0.26);
  check(api::weapon_skin() == 0 && !api::crosshair_hidden() && !api::object_motion_blur_paused(),
        "the quarter seconds end", round);

  api::NoteGameMenu();
  api::advance_clock_for_test(1.4);
  check(api::GameMenuRecently(), "the game menu within 1.5 s", round);
  api::advance_clock_for_test(0.2);
  check(!api::GameMenuRecently(), "the game menu after 1.5 s", round);

  float groups[20];
  for (float& q : groups) q = g.r(-10, 10);
  const uint32_t n = g.u(11);
  api::SetPlayerGroups(groups, n);
  check(api::player_groups().size() == 2 * std::min<uint32_t>(n, 8), "at most 8 player groups", round);

  // The grass probe: a camera ask while the slot is free, an answer kept within 40 m.
  float ground = 0;
  check(!api::GrassCameraGround(10, 10, &ground), "no camera ground before an answer", round);
  api::Probe probe;
  check(api::grass_probe_asked(&probe) && probe.id >= api::kCameraProbeBase, "the camera's probe asked", round);
  api::answer_grass_probe(probe.id, 12.5f);
  check(api::GrassCameraGround(30, 10, &ground) && ground == 12.5f, "the camera ground within 40 m", round);
  check(!api::GrassCameraGround(60, 10, &ground), "no camera ground beyond 40 m", round);
  api::GrassProbe(1, 2, 7);
  uint32_t id = 0;
  check(!api::GrassProbeResult(&id, &ground), "no probe result before its answer", round);
  api::answer_grass_probe(7, 3.0f);
  check(api::GrassProbeResult(&id, &ground) && id == 7 && ground == 3.0f, "the probe's answer", round);

  // Before the layer runs, as NativeXRenderer before its renderer: no box, no benchmark, factor 1.
  api::SetGameAspectBox(true);
  check(!api::game_aspect_box() && api::AspectFactor() == 1.0, "nothing before the layer runs", round);
  api::set_renders(true);
  api::set_aspect_factor(1.25);
  api::SetGameAspectBox(true);
  check(api::game_aspect_box() && api::AspectFactor() == 1.25, "the box and the factor once it runs", round);
  bool a1, a2, a3, a4;
  check(!api::TemporalSupport(&a1, &a2, &a3, &a4), "no temporal support before it is known", round);
  api::set_temporal_support(false, true, false, true);
  check(api::TemporalSupport(&a1, &a2, &a3, &a4) && !a1 && a2 && !a3 && a4, "the temporal support", round);
  api::reset_for_test();
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 20000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  Rng g(seed);
  for (uint64_t round = 0; round < rounds; ++round) {
    test_perspective(g, round);
    test_hashes(g, round);
    if (round % 50 == 0) test_frame_sequence(g, round);
    if (round % 20 == 0) test_moments(g, round);
    if (round % 20 == 0) test_tell(g, round);
    if (round % 200 == 0) test_api(g, round);
  }
  std::printf("seed %llu: %llu checks, %llu failures\n", (unsigned long long)seed, (unsigned long long)g_checks,
              (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
