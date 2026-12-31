#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // getenv, tmpfile
#endif
// The test of the frame's hooks of task T-0224 and of the AO and GI feature on them (ao_glue.cpp),
// without the game.
//
// Part 1, no GPU, random sequences of draws, Resolves, HUD settings and Presents told to two frames with the same
// inputs: one with Frame::resolve, one with resolve_before, a mark where our Resolve would be recorded, then
// resolve_after. Checks: the outcomes and the counts are the same; both frames tell the listeners the same calls in the
// same order; before_resolve comes first for every Resolve and before the mark, with the points, ao_main and view_end
// it gives after; every drawn draw is told to drawn (with its surfaces), and draw only for a classed one; hud_left_out
// holds exactly while the HUD is hidden and the phase is 2.
//
// And the vote for the scene's projection (../../src/projection_vote.h), on random draws: each draw's answer and each
// frame's projection equal those of the plain way (find_camera, projection_from_matrix, Projection's planes), to the
// bit, for listed and other shaders, cameras of the game's kind, matrices that are none, and bits missing.
//
// Part 2, on the GPU (with --frames): a session made as the glue makes it, the list of game features attached as the glue
// attaches them ("ao", then this file's "zz_test"), and frames driven as the glue drives them: five depth writing draws
// of the output's size with a perspective (the view starts at the first, the next four vote), an unclassed draw, the AO
// Resolve in two steps, the scene copy (a real clear and resolve on the session) in two steps, the composite, a HUD
// draw, the frame's end and Present. Checks: the AO and GI ran at every AO point (the report's counts), the session's
// commands were submitted there (HostSession::flush) before the next listener heard the Resolve, no listener saw an
// open render pass, the report's Resolve timer counted only the Resolves the session recorded, and the hidden HUD
// follows the cvar from the next Present.
//
//   test_hooks [--seed N] [--rounds N] [--frames N] [--device N]
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <rex/cvar.h>

#include "../../../../draw/src/session.h"
#include "../../../game/frame.h"
#include "../../../game/kept_draws.h"
#include "../../../game/matrices.h"
#include "../../src/projection_vote.h"
#include "../ao_glue.h"

using namespace bf::render;
using namespace bf::render::draw;
namespace features = bf::render::features;

namespace {

uint64_t g_checks = 0, g_failures = 0;

bool check(bool ok, uint64_t round, const char* what) {
  ++g_checks;
  if (!ok && ++g_failures <= 30) std::printf("FAIL %llu: %s\n", (unsigned long long)round, what);
  return ok;
}

void set_env(const char* name, const char* value) {
#if defined(_WIN32)
  _putenv_s(name, value);
#else
  setenv(name, value, 1);
#endif
}

constexpr uint32_t kWidth = 1280, kHeight = 720;  // Battlefield 1943's output (frame_points.h)
constexpr uint32_t kSceneCaller = 0x82586834u, kAoCaller = 0x825868A4u;

// The 256 vec4 of a vertex shader's float constants with a perspective in registers 0 to 3.
struct Constants {
  float registers[256 * 4] = {};
  uint64_t bitmap[4] = {0xF, 0, 0, 0};
  Constants() {
    const float rows[16] = {1.5f, 0, 0, 0, 0, 2.0f, 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1.0f, 0};
    std::memcpy(registers, rows, sizeof(rows));
  }
};

void fetch_of(uint32_t address, uint32_t (&fetch)[6]) {
  for (uint32_t& word : fetch) word = 0;
  fetch[1] = address | 6u;
  fetch[2] = (kWidth - 1) | (kHeight - 1) << 13;
  fetch[5] = 1u << 9;
}

// ---- Part 1 ----

// Writes every call it hears as a short line.
class Recorder final : public features::Listener {
 public:
  std::vector<std::string> log;
  uint64_t drawn_count = 0, drawn_with_surfaces = 0, classed = 0;
  const GuestSurface* expect_surfaces = nullptr;

  void before_resolve(const features::ResolveOutcome& o) override { log.push_back("before " + text(o)); }
  void scene_copy(const features::ResolveOutcome& o) override { log.push_back("scene " + text(o)); }
  void upscale_point(const features::ResolveOutcome& o) override { log.push_back("upscale " + text(o)); }
  void ao_point(const features::ResolveOutcome& o) override { log.push_back("ao " + text(o)); }
  void after_resolve(const features::ResolveOutcome& o) override { log.push_back("after " + text(o)); }
  void view_start(const features::DrawInfo&, const features::DrawPoints&) override { log.push_back("view"); }
  void composite(const features::DrawInfo&, const features::DrawPoints&) override { log.push_back("composite"); }
  void draw(const features::DrawInfo&, const features::DrawPoints& p) override {
    ++classed;
    log.push_back("draw " + std::to_string(p.classes));
  }
  void drawn(const features::DrawInfo& d, const features::DrawPoints& p) override {
    ++drawn_count;
    if (d.surfaces && d.surfaces == expect_surfaces) ++drawn_with_surfaces;
    log.push_back("drawn " + std::to_string(p.classes));
  }
  void present() override { log.push_back("present"); }

 private:
  static std::string text(const features::ResolveOutcome& o) {
    // zeroed is left out: D165 runs in resolve_after, so before_resolve always sees 0.
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%d%d%d%d%d", int(o.points.scene_copy), int(o.points.upscale_point),
                  int(o.points.ao_point), int(o.ao_main), int(o.view_end));
    return buffer;
  }
};

struct Rng {
  std::mt19937_64 e;
  explicit Rng(uint64_t seed) : e(seed) {}
  uint32_t u(uint32_t n) { return uint32_t(e() % n); }
  bool chance(uint32_t percent) { return u(100) < percent; }
};

void test_frame_hooks(uint64_t seed, uint64_t rounds) {
  Rng g(seed);
  const Constants constants;
  GuestSurface surfaces[5];
  surfaces[0] = read_surface(0x3000, false, kWidth, 0, (kWidth - 1) << 18 | (kHeight - 1) << 3);
  for (uint64_t round = 0; round < rounds; ++round) {
    features::Frame one, two;
    Recorder a, b;
    a.expect_surfaces = b.expect_surfaces = surfaces;
    one.add(&a);
    two.add(&b);
    bool hidden = false;
    uint64_t draws = 0, classed = 0;
    const uint32_t steps = 20 + g.u(200);
    for (uint32_t s = 0; s < steps; ++s) {
      const uint32_t what = g.u(100);
      if (what < 6) {
        one.present();
        two.present();
        continue;
      }
      if (what < 10) {
        hidden = g.chance(50);
        one.set_hud_hidden(hidden);
        two.set_hud_hidden(hidden);
        continue;
      }
      if (what < 35) {
        features::ResolveCall call;
        call.caller = g.chance(40) ? kSceneCaller : g.chance(60) ? kAoCaller : 0x82000000u + g.u(0x100000);
        call.surface_bound = g.chance(90);
        call.surface_depth = g.chance(40);
        call.surface_width = g.chance(70) ? kWidth : 640;
        call.surface_height = call.surface_width == kWidth ? kHeight : 360;
        call.has_texture = g.chance(90);
        fetch_of(g.chance(70) ? 0x1E000000u : 0x1D000000u, call.fetch);
        if (g.chance(20)) call.fetch[1] = (call.fetch[1] & ~0x3Fu) | g.u(64);
        if (g.chance(10)) call.slice = 1;
        const features::ResolveOutcome whole = one.resolve(call, nullptr, 0);
        const size_t mark = b.log.size();
        features::ResolveOutcome split = two.resolve_before(call);
        b.log.push_back("copy");
        two.resolve_after(split, call, nullptr, 0);
        check(whole.points.scene_copy == split.points.scene_copy && whole.points.upscale_point == split.points.upscale_point &&
                  whole.points.ao_point == split.points.ao_point && whole.ao_main == split.ao_main &&
                  whole.view_end == split.view_end && whole.zeroed == split.zeroed,
              round, "the outcome of the two steps is that of resolve");
        check(b.log.size() >= mark + 3 && b.log[mark].rfind("before ", 0) == 0 && b.log[mark + 1] == "copy" &&
                  b.log.back().rfind("after ", 0) == 0 && b.log[mark].substr(7) == b.log.back().substr(6),
              round, "before_resolve first, before the copy, with the outcome after_resolve has");
        continue;
      }
      // A draw: of the output's size or not, sometimes with the perspective (the view starts), with the surfaces.
      features::DrawInfo d;
      const bool output = g.chance(75);
      d.color_count = g.chance(85) ? 1 : 0;
      d.color0_width = d.color_count ? (output ? kWidth : 512) : 0;
      d.color0_height = d.color_count ? (output ? kHeight : 256) : 0;
      d.sized_width = d.color_count ? d.color0_width : (output ? kWidth : 1024);
      d.sized_height = d.color_count ? d.color0_height : (output ? kHeight : 1024);
      d.pixel_shader = g.chance(90);
      if (g.chance(10)) d.pixel_hash = features::kSkyDomePixel;
      d.depth_enable = g.chance(70);
      d.depth_write = g.chance(60);
      if (g.chance(40)) {
        d.vertex_registers = constants.registers;
        for (int i = 0; i < 4; ++i) d.vertex_float_bitmap[i] = constants.bitmap[i];
      }
      d.surfaces = surfaces;
      d.main_view = one.scene_view();
      const bool left_one = one.hud_left_out(), left_two = two.hud_left_out();
      check(left_one == (hidden && one.hud_phase() == 2) && left_two == left_one, round,
            "hud_left_out while hidden and in the HUD phase");
      const features::DrawPoints p1 = one.draw(d);
      const features::DrawPoints p2 = two.draw(d);
      ++draws;
      if (p1.classes != features::kClassNone && p1.classes != features::kClassOutputSized) ++classed;
      check(p1.classes == p2.classes && p1.view_start == p2.view_start && p1.composite == p2.composite, round,
            "the draws' points are the same");
    }
    std::vector<std::string> without_mark;
    for (const std::string& line : b.log) {
      if (line != "copy") without_mark.push_back(line);
    }
    check(a.log == without_mark, round, "both frames tell the same calls in the same order");
    check(a.drawn_count == draws && b.drawn_count == draws && a.drawn_with_surfaces == draws, round,
          "every draw told to drawn, with its surfaces");
    check(a.classed == classed && b.classed == classed, round, "draw told for the classed draws only");
    const features::Frame::Counts& c1 = one.counts();
    const features::Frame::Counts& c2 = two.counts();
    check(c1.scene_copies == c2.scene_copies && c1.upscale_points == c2.upscale_points && c1.ao_points == c2.ao_points &&
              c1.ao_main == c2.ao_main && c1.zeroed_resolves == c2.zeroed_resolves && c1.view_starts == c2.view_starts &&
              c1.composites == c2.composites && c1.hud_draws == c2.hud_draws,
          round, "the counts are the same");
  }
}

// ---- Part 2 ----

// After "ao" in the list: what the session showed when this listener heard each Resolve.
// The vote the plain way: DrawPath::Draw with SetProjectionVote and TakeProjection, on the frame's own functions.
struct PlainVote {
  std::vector<std::pair<features::Projection, uint32_t>> projections;
  std::vector<std::pair<float, float>> ranges;
  features::VertexConstants scratch;
  bool offer(uint64_t hash, const float* file, const uint64_t (&bitmap)[4], float z_min, float z_max) {
    uint32_t reg = 0;
    bool transposed = false;
    features::Projection p;
    if (!features::find_camera(hash, file, bitmap, scratch, reg, transposed) ||
        !features::projection_from_matrix(
            features::matrix_at(reinterpret_cast<const uint8_t*>(file), reg, transposed), p)) {
      return false;
    }
    auto close = [](float a, float b) { return std::abs(a - b) <= 0.01f * std::max(std::abs(a), std::abs(b)); };
    for (auto& [q, n] : projections) {
      if (close(q.px, p.px) && close(q.py, p.py) && close(q.near_plane(), p.near_plane()) &&
          close(q.far_plane(), p.far_plane())) {
        ++n;
        return true;
      }
    }
    projections.push_back({p, 1});
    ranges.push_back({z_min, z_max});
    return true;
  }
  bool take(features::Projection& out, float& z_min, float& z_max) {
    uint32_t best = 0;
    for (size_t i = 0; i < projections.size(); ++i) {
      if (projections[i].second > best) {
        best = projections[i].second, out = projections[i].first;
        z_min = ranges[i].first, z_max = ranges[i].second;
      }
    }
    projections.clear(), ranges.clear();
    return best >= 3;
  }
};

void test_vote(uint64_t seed, uint64_t frames) {
  Rng g(seed * 7919 + 1);
  auto real = [&](double lo, double hi) { return lo + (hi - lo) * double(g.u(1u << 30)) / double(1u << 30); };
  features::ao::ProjectionVote vote;
  PlainVote plain;
  uint64_t voted = 0, refused = 0, taken = 0, draws = 0;
  std::vector<float> file(256 * 4);
  float kept[16] = {};
  for (uint64_t frame = 0; frame < frames; ++frame) {
    // The frame's cameras: the world's, the weapon's, one near the first (about the 1% the vote allows), and any.
    struct Camera {
      double px, py, cx, cy, near_plane, far_plane;
    } cameras[4];
    for (Camera& c : cameras) {
      c = {real(0.3, 3.5), real(0.3, 3.5), g.chance(70) ? 0.0 : real(-0.2, 0.2), g.chance(70) ? 0.0 : real(-0.2, 0.2),
           real(0.02, 2.0), 0.0};
      c.far_plane = c.near_plane * real(5.0, 20000.0);
    }
    cameras[2] = cameras[0];
    cameras[2].px *= 1.0 + real(-0.021, 0.021), cameras[2].far_plane *= 1.0 + real(-0.021, 0.021);
    const uint32_t count = g.chance(5) ? 300 : 1 + g.u(40);
    for (uint32_t d = 0; d < count; ++d, ++draws) {
      const features::MatrixRegisters& row = features::kMatrixTable[g.u(uint32_t(std::size(features::kMatrixTable)))];
      const bool listed = !g.chance(10);
      const uint64_t hash = listed ? row.hash : row.hash ^ (uint64_t(1) << g.u(64));
      const uint32_t reg = listed && row.camera != features::kNoRegister ? row.camera : g.u(60);
      float m[16];
      if (g.chance(30)) {
        std::memcpy(m, kept, sizeof(m));  // the matrix of the draw before
      } else if (g.chance(6)) {
        for (float& v : m) v = float(real(-3.0, 3.0));
        if (g.chance(20)) m[g.u(16)] = std::nanf("");
        if (g.chance(20)) m[g.u(16)] = INFINITY;
      } else {
        // clip = projection x view x world: a turn, a scale and a place for each object.
        const Camera& c = cameras[g.chance(70) ? 0 : g.u(4)];
        const double yaw = real(-3.2, 3.2), pitch = real(-1.5, 1.5), s = g.chance(80) ? 1.0 : real(0.01, 30.0);
        const double r[3][3] = {
            {std::cos(yaw), 0.0, std::sin(yaw)},
            {std::sin(pitch) * std::sin(yaw), std::cos(pitch), -std::sin(pitch) * std::cos(yaw)},
            {-std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)}};
        const double at[3] = {real(-900.0, 900.0), real(-50.0, 50.0), real(-900.0, 900.0)};
        const double a = c.far_plane / (c.far_plane - c.near_plane), b = -c.near_plane * a;
        double rows[4][4];
        for (int k = 0; k < 4; ++k) {
          const double x = k < 3 ? s * r[0][k] : at[0], y = k < 3 ? s * r[1][k] : at[1], z = k < 3 ? s * r[2][k] : at[2];
          rows[0][k] = c.px * x + c.cx * z, rows[1][k] = c.py * y + c.cy * z;
          rows[2][k] = a * z + (k == 3 ? b : 0.0), rows[3][k] = z;
        }
        const bool columns = g.chance(40);
        for (int i = 0; i < 4; ++i) {
          for (int k = 0; k < 4; ++k) m[columns ? k * 4 + i : i * 4 + k] = float(rows[i][k]);
        }
        if (g.chance(3)) m[g.u(16)] *= float(real(0.5, 1.5));
      }
      std::memcpy(kept, m, sizeof(kept));
      std::memcpy(&file[size_t(reg) * 4], m, sizeof(m));
      uint64_t bitmap[4] = {};
      for (uint32_t i = reg; i < reg + 4; ++i) bitmap[i >> 6] |= uint64_t(1) << (i & 63);
      if (g.chance(20)) bitmap[g.u(4)] |= uint64_t(1) << g.u(64);
      if (g.chance(3)) bitmap[(reg + 1) >> 6] &= ~(uint64_t(1) << ((reg + 1) & 63));
      const float z_min = float(real(0.0, 1.0)), z_max = float(real(0.0, 1.0));
      const bool full = plain.projections.size() >= 64;
      check(full == vote.full(), frame, "the vote: full");
      if (full) break;
      const bool ours = vote.offer(hash, file.data(), bitmap, z_min, z_max);
      check(ours == plain.offer(hash, file.data(), bitmap, z_min, z_max), frame, "the vote: a draw's answer");
      ++(ours ? voted : refused);
    }
    features::Projection a, b;
    float za[2] = {}, zb[2] = {};
    const bool got = vote.take(a, za[0], za[1]);
    check(got == plain.take(b, zb[0], zb[1]), frame, "the vote: three agree");
    check(!std::memcmp(&a, &b, sizeof(a)) && !std::memcmp(za, zb, sizeof(za)), frame, "the vote: the projection");
    taken += got;
  }
  check(voted * 10 > draws && refused * 100 > draws && taken * 4 > frames, 0, "the vote: draws of every kind");
  std::printf("the projection's vote: %llu draws, %llu voted, %llu refused, %llu of %llu frames with a projection\n",
              (unsigned long long)draws, (unsigned long long)voted, (unsigned long long)refused,
              (unsigned long long)taken, (unsigned long long)frames);
}

class TestListener final : public features::Listener {
 public:
  explicit TestListener(HostSession* session) : session_(session) {}
  uint64_t befores = 0, afters = 0, ao_befores = 0, submits_at_ao = 0, open_passes = 0;
  void before_resolve(const features::ResolveOutcome& o) override {
    ++befores;
    if (o.ao_main) {
      ++ao_befores;
      submits_at_ao = session_->stats().submits;
    }
    if (session_->draws().pass_open()) ++open_passes;
  }
  void after_resolve(const features::ResolveOutcome&) override { ++afters; }

 private:
  HostSession* session_;
};

TestListener* g_test = nullptr;

void test_attach(const features::FeatureHost& host) {
  if (g_test || !host.frame || !host.session) return;
  g_test = new TestListener(host.session);
  host.frame->add(g_test);
}

features::GameFeature g_test_feature{"zz_test", &test_attach, nullptr};
const bool g_test_added = features::add_game_feature(g_test_feature);

// The value of a "feature ao\t<name>\t<value>" line of the report, -1 when there is none.
long long report_value(const std::string& report, const char* name) {
  const std::string key = std::string("feature ao\t") + name + "\t";
  const size_t at = report.find(key);
  return at == std::string::npos ? -1 : std::atoll(report.c_str() + at + key.size());
}

std::string ao_report() {
  FILE* f = std::tmpfile();
  if (!f) return std::string();
  features::ao::game_feature().report(f);
  std::string text;
  std::rewind(f);
  char buffer[512];
  while (std::fgets(buffer, sizeof(buffer), f)) text += buffer;
  std::fclose(f);
  return text;
}

int test_session(uint32_t frames, int32_t index) {
  set_env("BF_FEATURES_AO", "1");
  set_env("BF_FEATURES_AO_SETTINGS", "native_ao_mode=1,native_ao_samples=3,native_gi_mode=1,native_gi_quality=3");
  set_env("BF_FEATURES_AO_HIDE_HUD", "1");
  set_env("BF_FEATURES_AO_TIMES", "1");
  std::string error;
  std::vector<uint8_t> memory(size_t(64) << 20);
  SessionConfig config;
  config.device_index = index;
  config.validation = true;  // when the PC has the layer; its absence is no error
  HostSession session;
  if (!session.create(config, {memory.data(), memory.size()}, &error)) {
    std::printf("FAIL session: %s\n", error.c_str());
    return 2;
  }
  std::printf("device: %s\n", session.device_name());

  check(g_test_added, 0, "the test feature is added to the list");
  std::vector<std::string> names;
  for (const features::GameFeature* f = features::game_features(); f; f = f->next) names.push_back(f->name);
  check(names.size() == 2 && names[0] == "ao" && names[1] == "zz_test", 0, "the list is ao, then zz_test");
  features::Frame frame;
  features::KeptDraws kept;
  features::FeatureHost host;
  host.frame = &frame;
  host.kept = &kept;
  host.session = &session;
  for (features::GameFeature* f = features::game_features(); f; f = f->next) {
    if (f->attach) f->attach(host);
  }
  if (!check(g_test != nullptr, 0, "the test feature is attached")) return 1;

  const Constants constants;
  GuestSurface surfaces[5];
  surfaces[0] = read_surface(0x3000, false, kWidth, 0, (kWidth - 1) << 18 | (kHeight - 1) << 3);
  surfaces[4] = read_surface(0x3100, true, kWidth, 720, (kWidth - 1) << 18 | (kHeight - 1) << 3);
  uint32_t scene_fetch[6], ao_fetch[6];
  fetch_of(0x1E000000u, scene_fetch);
  fetch_of(0x1EC00000u, ao_fetch);
  uint64_t recorded_resolves = 0;
  for (uint32_t f = 0; f < frames; ++f) {
    // The cvar the free camera sets, read at Present: hidden from the frame after the second Present.
    rex::cvar::test_hide_hud() = f >= 2 ? "true" : "false";
    // Five depth writing draws of the output's size with the perspective: the first starts the view, the rest vote.
    for (int i = 0; i < 5; ++i) {
      features::DrawInfo view;
      view.pixel_shader = true;
      view.sized_width = view.color0_width = kWidth;
      view.sized_height = view.color0_height = kHeight;
      view.color_count = 1;
      view.depth_enable = view.depth_write = view.depth_bound = true;
      view.z_min = 0.0f;
      view.z_max = 1.0f;
      view.vertex_registers = constants.registers;
      for (int k = 0; k < 4; ++k) view.vertex_float_bitmap[k] = constants.bitmap[k];
      view.surfaces = surfaces;
      view.main_view = frame.scene_view();
      const features::DrawPoints p = frame.draw(view);
      check(p.view_start == (i == 0), f, "the first draw starts the view");
    }
    // A draw of no class but the output's size (draw is not told; drawn is).
    features::DrawInfo plain;
    plain.sized_width = plain.color0_width = kWidth;
    plain.sized_height = plain.color0_height = kHeight;
    plain.color_count = 1;
    plain.surfaces = surfaces;
    plain.main_view = frame.scene_view();
    check(frame.draw(plain).classes == features::kClassOutputSized, f, "an unclassed draw of the output's size");

    // The AO Resolve, as the glue tells it: before, then (no copy of ours here), after.
    features::ResolveCall ao;
    ao.caller = kAoCaller;
    ao.surface_bound = ao.surface_depth = true;
    ao.surface_width = kWidth;
    ao.surface_height = kHeight;
    ao.has_texture = true;
    std::memcpy(ao.fetch, ao_fetch, sizeof(ao_fetch));
    const uint64_t submits = session.stats().submits;
    features::ResolveOutcome out = frame.resolve_before(ao);
    check(out.ao_main, f, "the AO point in the view");
    check(session.stats().submits == submits + 1 && g_test->submits_at_ao == submits + 1, f,
          "the effects' commands submitted before the next listener heard the Resolve");
    frame.resolve_after(out, ao, nullptr, 0);

    // The scene copy: a clear and a real resolve on the session between the two steps.
    features::ResolveCall copy;
    copy.caller = kSceneCaller;
    copy.surface_bound = true;
    copy.surface_width = kWidth;
    copy.surface_height = kHeight;
    copy.has_texture = true;
    std::memcpy(copy.fetch, scene_fetch, sizeof(scene_fetch));
    features::ResolveOutcome scene = frame.resolve_before(copy);
    ClearPlan grey;
    for (float& v : grey.color) v = 0.5f;
    ClearOp whole;
    whole.target = 0;
    whole.color = true;
    whole.rect = {0, 0, int32_t(kWidth), int32_t(kHeight)};
    grey.ops.push_back(whole);
    session.clear(grey, surfaces);
    HostResolveCall resolve;
    resolve.has_texture = true;
    fetch_of(0x1E000000u, resolve.fetch);
    resolve.dest_info = 6u << 7;
    const ResolvePlan plan;
    const auto resolved = session.resolve(plan, resolve, surfaces);
    check(resolved.copies + resolved.given == 1, f, "the scene copy is resolved, by a copy or with the target's own picture");
    ++recorded_resolves;
    frame.resolve_after(scene, copy, nullptr, 0);
    check(scene.points.scene_copy && scene.points.upscale_point, f, "the scene copy and the upscale point");

    // The composite, then a HUD draw: left out from the third frame (the cvar read at the second Present).
    features::DrawInfo flat;
    flat.sized_width = flat.color0_width = kWidth;
    flat.sized_height = flat.color0_height = kHeight;
    flat.color_count = 1;
    flat.surfaces = surfaces;
    check(frame.draw(flat).composite, f, "the composite");
    check(frame.hud_left_out() == (f >= 3), f, "the HUD left out from the frame after the cvar was read");
    frame.draw(flat);

    session.end_frame();
    frame.present();
  }
  session.device().wait_idle();

  const std::string report = ao_report();
  check(report_value(report, "on") == 1 && report_value(report, "ready") == 1, 0, "the effects are on and made");
  check(report_value(report, "points") == frames && report_value(report, "ran") == frames, 0,
        "the effects ran at every AO point");
  check(report_value(report, "gtao applied") == frames && report_value(report, "ssgi applied") == frames, 0,
        "GTAO and the GI applied every frame");
  check(report_value(report, "ssgi beside the picture") == (session.targets().beside() ? frames : 0), 0,
        "the light drew beside the picture where that is this card's way, and nowhere else");
  check(report_value(report, "draws") == 8 * frames && report_value(report, "draws without surfaces") == 0, 0,
        "every drawn draw heard, with its surfaces");
  check(report_value(report, "votes") == 4 * frames, 0, "the four draws after the first voted");
  check(report_value(report, "no command buffer") == 0 && report_value(report, "no projection") == 0 &&
            report_value(report, "no targets") == 0,
        0, "no refusal");
  check(report_value(report, "hud hidden frames") == frames - 2, 0, "the HUD hidden from the second Present");
  const std::string resolves = "frames, " + std::to_string(recorded_resolves) + " resolves:";
  check(report.find(resolves) != std::string::npos, 0, "the timer counted only the Resolves the session recorded");
  check(g_test->befores == 2 * frames && g_test->afters == 2 * frames && g_test->ao_befores == frames, 0,
        "the test listener heard every Resolve before and after");
  check(g_test->open_passes == 0, 0, "no render pass open after the effects");
  check(session.stats().failed_submits == 0 && !session.lost(), 0, "no submit failed");
  // The effects say that they draw into the scene. Nothing else does here between one frame's scene copy and the clear, so
  // without that word the copy would have the target's own picture (`given` above) and they would draw into it.
  check(!session.targets().shown_written(), 0, "the effects draw into no picture that a texture shows");
  std::printf("%s", report.c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 2000;
  uint32_t frames = 0;  // of the part on the GPU: none
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = std::atoi(argv[++i]);
  }
  test_frame_hooks(seed, rounds);
  test_vote(seed, rounds * 5);
  std::printf("frame hooks: seed %llu, %llu rounds, %llu checks, %llu failures\n", (unsigned long long)seed,
              (unsigned long long)rounds, (unsigned long long)g_checks, (unsigned long long)g_failures);
  int code = 0;
  if (frames >= 3) {
    const uint64_t before = g_checks;
    code = test_session(frames, index);
    std::printf("ao on the hooks: %u frames, %llu checks\n", frames, (unsigned long long)(g_checks - before));
  }
  std::printf("%llu checks, %llu failures\n", (unsigned long long)g_checks, (unsigned long long)g_failures);
  return g_failures ? 1 : code;
}
