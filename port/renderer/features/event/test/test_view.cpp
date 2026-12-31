// The camera the event's boss, ice and models are drawn with (event/view.h), against the original's own text: float for
// float.
//
// The original is NativeXRenderer 0.4.8.14's CaptureXmasView and what follows it in draw.cpp, and ChristmasView in
// renderer.cpp (MIT, LICENSE-NativeXRenderer in the folder above), cut out of the source tree by the test's CMakeLists.txt
// when it is built.
//
// First the votes alone: a few cameras, objects drawn with their world in one matrix or beside it, shaders without a
// matrix (a level has all of them), cameras very near each other, and worlds that squeeze an axis or cannot be inverted.
// Ours counts them without the inverse of every object's world, and must come to the same votes. That is timed too.
//
// Then whole levels, frame after frame: two carriers of one model, whose own things are drawn in the carrier's space, a
// plane that flies, a mirror's camera, a soldier who looks down at the ground or up at the sky, where no terrain is drawn,
// who dies and begins elsewhere, and the game's own word for the soldier's eye or none. Both must name the same cameras
// for each depth range, or none. The test counts how often there was no terrain and how the camera was found, and how far
// it stood from the soldier's eye, so that one sees that those ways were gone at all.
//
// Usage: bf_event_view_test [frames of the levels]
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../../api/api.h"
#include "../../game/matrices.h"
#include "../view.h"

using bf::render::event::ChristmasView;
namespace api = bf::render::api;
namespace features = bf::render::features;
namespace gfx = bf::render::gfx;
namespace weather = bf::render::weather;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#pragma push_macro("REXLOG_INFO")
#undef REXLOG_INFO
#define REXLOG_INFO(...) ((void)0)
namespace original {
namespace Diligent = bf::render::gfx;
using namespace bf::render::gfx;
namespace fmt {
template <class... A>
std::string format(A&&...) {
  return {};
}
}  // namespace fmt
namespace native_x_renderer {
bool MainCameraEyeNow(double eye[3]) { return api::main_camera_eye(eye); }  // (one word for both)
}  // namespace native_x_renderer
namespace rg {
enum { XE_GPU_REG_SHADER_CONSTANT_000_X };
struct RegisterFile {
  const float* values;
  const float& operator[](int) const { return *values; }
};
}  // namespace rg
using Mat4d = features::Mat4d;
bool Mat4dInvert(const Mat4d& m, Mat4d& out) { return features::invert(m, out); }
struct CameraVote {
  static bool ListedMatrices(uint64_t shader, uint8_t& camera, uint8_t& kind, uint8_t& world, uint8_t&) {
    const features::MatrixRegisters* const row = features::matrix_registers(shader);
    if (row) camera = row->camera, kind = row->kind, world = row->world;
    return row;
  }
};
struct PipelineState {
  uint8_t depth_func = 0;
};
struct Device {
  uint64_t frame = 0;
  uint64_t frames_presented() const { return frame; }
};
struct TerrainFrame {  // terrain.h
  struct Partition {
    float wvp[4][4] = {};
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    float ndc_scale[3] = {}, ndc_offset[3] = {};
    uint32_t draws = 0;
    int only_model = -1;
  };
  bool valid = false;
  uint8_t depth_func = 0;
  bool depth_clip = true;
  std::array<Partition, 4> partitions;
  uint32_t partition_count = 0;
};
struct DrawPath {  // draw.h
  using XmasPick = std::function<bool(const float (*cam)[4], float (*use)[4])>;
  bool XmasViewNow(TerrainFrame* out, uint64_t frame, const XmasPick& pick = {}) const;
  uint32_t XmasViewCameras(uint64_t frame, std::array<float, 16>* out, uint32_t max) const;
  struct XmasViewBand {
    TerrainFrame::Partition part;
    std::array<uint32_t, 6> votes{};
    std::array<std::array<float, 16>, 6> cams{};
    uint32_t count = 0;
  };
  struct XmasViewFrame {
    uint64_t frame = ~0ull;
    std::array<XmasViewBand, 4> bands;
    uint32_t band_count = 0;
    uint8_t depth_func = 0;
  };
  void CaptureXmasView(const rg::RegisterFile& regs, const Viewport& viewport, const Rect& scissor, const PipelineState& state);
  XmasViewFrame xmas_view_now_, xmas_view_last_;
  const XmasViewFrame* XmasViewFrameAt(uint64_t frame) const;
  uint64_t draw_vertex_shader_ = 0;
  Device* device_ = nullptr;
  struct {
    float ndc_scale[3], ndc_offset[3];
  } system_constants_;
};
#include "original_votes.inc"
DrawPath* g_draw = nullptr;
TerrainFrame g_terrain;
#include "original_view.inc"
}  // namespace original
#pragma pop_macro("REXLOG_INFO")
#pragma clang diagnostic pop

namespace {

using Random = std::mt19937;
float any(Random& random, float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); }
bool chance(Random& random, float part) { return any(random, 0.0f, 1.0f) < part; }

struct Matrix {
  float at[4][4];
};
Matrix times(const Matrix& a, const Matrix& b) {  // in floats, as the game makes its constants
  Matrix out{};
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      for (int k = 0; k < 4; ++k) out.at[r][c] += a.at[r][k] * b.at[k][c];
  return out;
}
Matrix turned(float a, float b) {
  const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
  return {{{ca, 0.0f, -sa, 0.0f}, {sa * sb, cb, ca * sb, 0.0f}, {sa * cb, -sb, ca * cb, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}};
}
Matrix turned(Random& random, bool upright) {
  const float a = any(random, 0.0f, 6.28f);
  return turned(a, upright ? 0.0f : any(random, -0.7f, 0.7f));
}
Matrix camera(Matrix view, const float* eye, float wide) {
  for (int r = 0; r < 3; ++r) view.at[r][3] = -(view.at[r][0] * eye[0] + view.at[r][1] * eye[1] + view.at[r][2] * eye[2]);
  const Matrix projection = {{{wide, 0.0f, 0.0f, 0.0f}, {0.0f, wide * 1.7778f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.1f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
  return times(projection, view);
}

struct Shaders {
  std::vector<uint64_t> whole, apart, other;  // by what they hold at c12
  Shaders() {
    for (const features::MatrixRegisters& row : features::kMatrixTable) {
      if (row.camera == 12 && row.kind == 1 && row.world == 16) whole.push_back(row.hash);
      else if (row.camera == 12 && row.kind == 2) apart.push_back(row.hash);
      else other.push_back(row.hash);
    }
  }
};

struct Draw {
  features::DrawInfo info;
  std::array<float, 20 * 4> registers{};  // as far as the camera and the world go
  Draw() { info.vertex_registers = registers.data(); }
  Draw(const Draw& o) : info(o.info), registers(o.registers) { info.vertex_registers = registers.data(); }
  // What it is drawn with: a view and projection beside its world, or all three in one.
  void take(Random& random, const Shaders& shaders, const Matrix& view, const Matrix& world, bool in_one) {
    const std::vector<uint64_t>& from = in_one ? shaders.whole : shaders.apart;
    info.vertex_hash = from[random() % std::min<size_t>(from.size(), 12)];
    const Matrix all = in_one ? times(view, world) : view;
    std::memcpy(&registers[12 * 4], all.at, 64);
    std::memcpy(&registers[16 * 4], world.at, 48);
  }
};

// The same draw for the original.
void theirs(original::DrawPath& path, const Draw& d) {
  const features::HostViewport& v = d.info.host_viewport;
  const features::HostScissor& s = d.info.host_scissor;
  path.draw_vertex_shader_ = d.info.vertex_hash;
  std::memcpy(path.system_constants_.ndc_scale, d.info.ndc_scale, sizeof(d.info.ndc_scale));
  std::memcpy(path.system_constants_.ndc_offset, d.info.ndc_offset, sizeof(d.info.ndc_offset));
  // (Its viewport has the sign of its height the other way round: weather/game/scene_view.cpp.)
  path.CaptureXmasView({d.info.vertex_registers}, {v.x, v.y + v.height, v.width, -v.height, v.min_depth, v.max_depth},
                       {s.x, s.y, s.x + int32_t(s.width), s.y + int32_t(s.height)}, {d.info.depth_compare});
}

bool same_votes(const ChristmasView::Votes& ours, const original::DrawPath::XmasViewFrame& theirs, uint64_t& votes) {
  if (ours.band_count != theirs.band_count || (ours.band_count && ours.depth_func != theirs.depth_func)) return false;
  for (uint32_t p = 0; p < ours.band_count; ++p) {
    const auto& x = ours.bands[p];
    const auto& y = theirs.bands[p];
    if (x.count != y.count) return false;
    for (uint32_t k = 0; k < x.count; ++k) {
      if (x.votes[k] != y.votes[k] || std::memcmp(x.cams[k].data(), y.cams[k].data(), 64)) return false;
      votes += x.votes[k];
    }
  }
  return true;
}

int the_votes(Random& random, const Shaders& shaders) {
  constexpr int kFrames = 400, kDraws = 1200;
  std::vector<Draw> draws(kDraws);
  ChristmasView ours;
  original::Device device;
  original::DrawPath path;
  path.device_ = &device;
  double ours_ns = 0.0, theirs_ns = 0.0;
  int failed = 0;
  uint64_t votes = 0;
  for (int frame = 1; frame <= kFrames; ++frame) {
    const int cameras = 1 + int(random() % 3);
    std::vector<Matrix> views;
    for (int i = 0; i < cameras; ++i) {
      const float eye[3] = {any(random, -600.0f, 600.0f), any(random, 0.0f, 300.0f), any(random, -600.0f, 600.0f)};
      views.push_back(camera(turned(random, false), eye, any(random, 0.8f, 3.0f)));
      if (i && frame % 7 == 0) {  // one that is nearly the first
        views[i] = views[0];
        for (float& v : views[i].at[random() % 4]) v *= 1.0f + any(random, -4e-3f, 4e-3f);
      }
    }
    for (Draw& d : draws) {
      const Matrix& view = views[chance(random, 0.85f) ? 0 : random() % views.size()];
      const uint32_t kind = random() % 100;
      const bool near_part = random() % 5 == 0;
      d.info.host_viewport = {0.0f, 0.0f, 2560.0f, 1440.0f, near_part ? 0.9f : 0.0f, near_part ? 1.0f : 0.9f};
      d.info.depth_compare = gfx::COMPARISON_FUNC_GREATER_EQUAL;
      Matrix world = turned(random, random() % 3 != 0);
      const uint32_t shape = random() % 200;
      if (shape < 20) {
        const float size = std::exp(any(random, -3.0f, 3.0f));
        for (auto& row : world.at)
          for (int c = 0; c < 3; ++c) row[c] *= size;
      }
      if (shape == 20)
        for (auto& row : world.at) row[1] *= 0.01f;
      if (shape == 21)
        for (auto& row : world.at) row[1] = 0.0f;
      if (shape == 22) world.at[1][2] = NAN;
      world.at[0][3] = any(random, -800.0f, 800.0f), world.at[1][3] = any(random, -5.0f, 250.0f), world.at[2][3] = any(random, -800.0f, 800.0f);
      world.at[3][0] = world.at[3][1] = world.at[3][2] = 0.0f, world.at[3][3] = 1.0f;
      d.take(random, shaders, view, world, kind < 70);
      if (kind >= 95) d.info.vertex_hash = random() % 2 ? 0x123456789ull + random() % 9 : shaders.other[random() % shaders.other.size()];
    }
    device.frame = uint64_t(frame);
    const auto a = std::chrono::steady_clock::now();
    for (const Draw& d : draws) theirs(path, d);
    const auto b = std::chrono::steady_clock::now();
    for (const Draw& d : draws) ours.capture(d.info, uint64_t(frame));
    const auto c = std::chrono::steady_clock::now();
    theirs_ns += std::chrono::duration<double, std::nano>(b - a).count(), ours_ns += std::chrono::duration<double, std::nano>(c - b).count();
    if (!same_votes(ours.votes(), path.xmas_view_now_, votes) && ++failed <= 3) {
      std::printf("frame %d: other votes\n", frame);
      for (uint32_t p = 0; p < ours.votes().band_count; ++p)
        for (uint32_t k = 0; k < std::max(ours.votes().bands[p].count, path.xmas_view_now_.bands[p].count); ++k)
          std::printf("  part %u camera %u: %u votes here, %u there, first value %g and %g\n", p, k, ours.votes().bands[p].votes[k],
                      path.xmas_view_now_.bands[p].votes[k], ours.votes().bands[p].cams[k][0], path.xmas_view_now_.bands[p].cams[k][0]);
    }
  }
  const double count = double(kFrames) * kDraws;
  std::printf("%d frames of %d draws, %llu votes: %d frames with other votes\n", kFrames, kDraws, (unsigned long long)votes, failed);
  std::printf("a draw: %.0f ns with every inverse, %.0f ns now\n", theirs_ns / count, ours_ns / count);
  return failed;
}

// The move out of a space of its own into the world's: world = r p + t.
struct Space {
  double r[3][3], t[3];
  Matrix camera_in(const Matrix& cam) const {  // the world's camera for places of this space
    Matrix out;
    for (int row = 0; row < 4; ++row) {
      double last = cam.at[row][3];
      for (int j = 0; j < 3; ++j) {
        out.at[row][j] = float(cam.at[row][0] * r[0][j] + cam.at[row][1] * r[1][j] + cam.at[row][2] * r[2][j]);
        last += cam.at[row][j] * t[j];
      }
      out.at[row][3] = float(last);
    }
    return out;
  }
  void place(const float* local, float* world) const {
    for (int i = 0; i < 3; ++i) world[i] = float(r[i][0] * local[0] + r[i][1] * local[1] + r[i][2] * local[2] + t[i]);
  }
};
Space space(float turn, float x, float y, float z) {
  const double c = std::cos(double(turn)), s = std::sin(double(turn));
  return {{{c, 0.0, -s}, {0.0, 1.0, 0.0}, {s, 0.0, c}}, {x, y, z}};
}

struct Range {  // a depth range of the main view: z = a w + b
  float min_depth, max_depth, a, b, ndc_scale, ndc_offset;
};

int whole_levels(Random& random, const Shaders& shaders, int frames) {
  ChristmasView ours;
  original::Device device;
  original::DrawPath path;
  path.device_ = &device;
  original::g_draw = &path;
  const Range ranges[3] = {{1.0f, 0.0133f, -0.0133f, 0.1f, 1.0f, 0.0f}, {0.0133f, 0.0047f, -0.0047f, 0.1f, 0.98f, 0.01f}, {0.0047f, 0.0f, 0.0f, 0.1f, 1.02f, -0.02f}};
  int failed = 0, bare = 0, right = 0, wrong = 0, none = 0, moved = 0, cuts = 0, unlike = 0;
  uint64_t frame = 1;
  uint64_t votes = 0;
  std::vector<Space> carriers;
  Space plane = space(0.0f, 0.0f, 0.0f, 0.0f);
  float eye[3] = {}, turn = 0.0f, tilt = 0.0f, wide = 1.0f;
  int on = 0, left = 0;               // where the soldier is (0, 1 a carrier, 2 the island), and for how many frames
  float terrain_part = 1.0f;          // how often the frame has terrain
  bool told = false, mirror = false;  // whether the game says where the eye is; whether a mirror is drawn
  std::vector<Draw> draws;
  for (int n = 0; n < frames; ++n) {
    if (n % 6000 == 0) {  // another level
      carriers = {space(any(random, 0.0f, 6.28f), any(random, -650.0f, -500.0f), 215.5f, any(random, -100.0f, 100.0f)),
                  space(any(random, 0.0f, 6.28f), any(random, -250.0f, 450.0f), 214.1f, any(random, -750.0f, -550.0f))};
      left = 0;
    }
    if (left-- <= 0) {
      left = 20 + int(random() % 260);
      terrain_part = random() % 3 ? (random() % 2 ? 0.0f : 1.0f) : 0.5f;
      mirror = chance(random, 0.3f);
      if (chance(random, 0.35f)) {  // a new life, or a cut
        ++cuts;
        on = int(random() % 3);
        const float local[3] = {any(random, -14.0f, 14.0f), any(random, 14.0f, 30.0f), any(random, -110.0f, 110.0f)};
        if (on < 2) carriers[on].place(local, eye);
        else eye[0] = any(random, -200.0f, 300.0f), eye[1] = any(random, 216.0f, 240.0f), eye[2] = any(random, -200.0f, 300.0f);
        turn = any(random, 0.0f, 6.28f), wide = any(random, 0.8f, 3.0f);
      }
      const bool tells = chance(random, 0.4f);
      if (told && !tells) std::this_thread::sleep_for(std::chrono::milliseconds(260));  // its last word grows old
      told = tells;
    }
    turn += any(random, -0.05f, 0.05f), tilt = std::clamp(tilt + any(random, -0.05f, 0.05f), -1.3f, 1.3f);
    eye[0] += any(random, -0.2f, 0.2f), eye[1] += any(random, -0.05f, 0.05f), eye[2] += any(random, -0.2f, 0.2f);
    const Matrix world_camera = camera(turned(turn, tilt), eye, wide);
    plane.t[0] += 1.1, plane.t[1] = 260.0, plane.t[2] += 0.4;
    if (plane.t[0] > 700.0) plane = space(any(random, 0.0f, 6.28f), -700.0f, 260.0f, any(random, -500.0f, 100.0f));
    float below[3] = {eye[0], 430.0f - eye[1], eye[2]};
    const Matrix cameras[5] = {world_camera, carriers[0].camera_in(world_camera), carriers[1].camera_in(world_camera),
                               plane.camera_in(world_camera), camera(turned(turn, -tilt), below, wide)};
    // Its draws: on a deck most are the carrier's own; none at all in one frame of 30.
    draws.resize(chance(random, 0.033f) ? 0 : 1 + random() % 60);
    for (Draw& d : draws) {
      const float lot = any(random, 0.0f, 1.0f);
      const int from = mirror && lot > 0.93f ? 4 : lot > 0.88f ? 3 : on < 2 && lot < 0.6f ? 1 + on : on < 2 && lot < 0.65f ? 2 - on : 0;
      const Range& range = ranges[random() % 3];
      const float off = random() % 9 ? 0.0f : any(random, 0.0f, 2e-4f);  // (the terrain's far range and a model's differ a little)
      d.info.host_viewport = {0.0f, 0.0f, 2560.0f, 1440.0f, range.min_depth + off, range.max_depth};
      d.info.host_scissor = {0, 0, 2560, 1440};
      for (int i = 0; i < 3; ++i) d.info.ndc_scale[i] = range.ndc_scale, d.info.ndc_offset[i] = range.ndc_offset;
      d.info.depth_compare = random() % 12 ? gfx::COMPARISON_FUNC_GREATER_EQUAL : gfx::COMPARISON_FUNC_EQUAL;
      Matrix view = cameras[from];
      for (int j = 0; j < 4; ++j) view.at[2][j] = range.a * view.at[3][j] + (j == 3 ? range.b : 0.0f);
      Matrix world = turned(random, random() % 3 != 0);
      world.at[0][3] = any(random, -100.0f, 100.0f), world.at[1][3] = any(random, 0.0f, 40.0f), world.at[2][3] = any(random, -100.0f, 100.0f);
      if (!from) world.at[0][3] += eye[0], world.at[1][3] += 215.0f, world.at[2][3] += eye[2];
      d.take(random, shaders, view, world, random() % 100 < 70);
    }
    frame += chance(random, 0.02f) ? 2 + random() % 200 : 1;
    device.frame = frame;
    for (const Draw& d : draws) ours.capture(d.info, frame), theirs(path, d);

    // Its terrain: in some of the depth ranges.
    weather::SceneTerrain ground;
    original::TerrainFrame& other = original::g_terrain;
    other = original::TerrainFrame{};
    if (chance(random, terrain_part)) {
      ground.valid = other.valid = true;
      ground.depth_compare = other.depth_func = gfx::COMPARISON_FUNC_GREATER_EQUAL;
      const uint32_t kept = 1 + random() % 7;  // (one bit for each range)
      for (int i = 0; i < 3; ++i) {
        if (!(kept >> i & 1)) continue;
        auto& p = ground.partitions[ground.partition_count++];
        auto& q = other.partitions[other.partition_count++];
        std::memcpy(p.wvp, world_camera.at, sizeof(p.wvp));
        for (int j = 0; j < 4; ++j) p.wvp[2][j] = ranges[i].a * p.wvp[3][j] + (j == 3 ? ranges[i].b : 0.0f);
        p.viewport = {0.0f, 1440.0f, 2560.0f, -1440.0f, ranges[i].min_depth, ranges[i].max_depth};
        p.scissor = {0, 0, 2560, 1440};
        for (int k = 0; k < 3; ++k) p.ndc_scale[k] = ranges[i].ndc_scale, p.ndc_offset[k] = ranges[i].ndc_offset;
        p.draws = 1 + random() % 9;
        std::memcpy(q.wvp, p.wvp, sizeof(q.wvp));
        q.viewport = p.viewport, q.scissor = p.scissor, q.draws = p.draws;
        std::copy(p.ndc_scale, p.ndc_scale + 3, q.ndc_scale), std::copy(p.ndc_offset, p.ndc_offset + 3, q.ndc_offset);
      }
    }
    // Asked for once by each part of the event that draws.
    for (int ask = 1 + int(random() % 3); ask > 0; --ask) {
      if (told) api::SetMainCameraEye(eye);
      bf::render::event::TerrainFrame view;
      const bool found = ours.make(ground.valid ? &ground : nullptr, frame, view);
      const original::TerrainFrame* const want = original::ChristmasView(frame);
      const bool same_word = found == (want && want->valid);
      bool same = same_word && same_votes(ours.votes(), path.xmas_view_now_, votes);
      if (same && found) {
        same = view.partition_count == want->partition_count && view.depth_func == want->depth_func;
        for (uint32_t p = 0; same && p < view.partition_count; ++p) {
          const auto& x = view.partitions[p];
          const auto& y = want->partitions[p];
          same = !std::memcmp(x.wvp, y.wvp, sizeof(x.wvp)) && !std::memcmp(&x.viewport, &y.viewport, sizeof(x.viewport)) &&
                 !std::memcmp(&x.scissor, &y.scissor, sizeof(x.scissor)) && !std::memcmp(x.ndc_scale, y.ndc_scale, 12) &&
                 !std::memcmp(x.ndc_offset, y.ndc_offset, 12) && x.only_model == y.only_model;
        }
      }
      if (!same && ++failed <= 5)
        std::printf("frame %llu (%s terrain): ours %d with %u ranges, the original's %d with %u\n", (unsigned long long)frame,
                    ground.valid ? "with" : "without", found, view.partition_count, want && want->valid, want ? want->partition_count : 0);
      if (ground.valid || ask > 1) continue;
      ++bare;
      if (!found) {
        ++none;
        continue;
      }
      // How far from the eye it looks from, and whether it is a camera that nothing was drawn with: one moved.
      double at[3] = {};
      if (!original::XmasCameraEye(view.partitions[0].wvp, at)) ++unlike;
      const double far = std::hypot(at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]);
      ++(far < 1.0 ? right : wrong);
      bool drawn = false;
      for (uint32_t p = 0; p < ours.votes().band_count; ++p)
        for (uint32_t k = 0; k < ours.votes().bands[p].count; ++k)
          drawn |= !std::memcmp(ours.votes().bands[p].cams[k].data(), view.partitions[0].wvp, 32);
      moved += !drawn;
    }
  }
  std::printf("%d frames of whole levels, %d cuts: %d without terrain: the camera at the soldier's eye in %d (moved out of a "
              "carrier's space in %d), elsewhere in %d, none in %d: %d frames otherwise than the original\n",
              frames, cuts, bare, right, moved, wrong, none, failed);
  if (!right || !moved || !none || unlike) std::printf("a way was never gone\n"), ++failed;
  return failed;
}

}  // namespace

int main(int argc, char** argv) {
  const int frames = argc > 1 && std::isdigit(uint8_t(argv[1][0])) ? std::atoi(argv[1]) : 24000;
  const Shaders shaders;
  std::printf("shaders: %zu with the world in the matrix, %zu with it beside, %zu others\n", shaders.whole.size(), shaders.apart.size(), shaders.other.size());
  Random random(1943);
  int failed = the_votes(random, shaders);
  failed += whole_levels(random, shaders, frames);
  std::printf(failed ? "FAILED\n" : "PASSED\n");
  return failed ? 1 : 0;
}
