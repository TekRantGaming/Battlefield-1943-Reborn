// The camera vote, the matching of draws and the two together, compared with NativeXRenderer's own code (run.py builds
// both). Every answer must be the same to the bit: the matrices, which draw of the last frame is the same object (told
// by its bytes), and what is kept for a motion draw.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <string>
#include <vector>

#include "reference_draw_path.h"

#include "../../game/matrices.h"
#include "../view_motion.h"

namespace ours = bf::render::features::motion;
namespace theirs = native_x_renderer;
using Mat = std::array<double, 16>;

namespace {

uint64_t g_checks = 0;
int g_failed = 0;
#define CHECK(cond, ...)                                    \
  do {                                                      \
    ++g_checks;                                             \
    if (!(cond)) {                                          \
      if (g_failed++ < 20) {                                \
        std::printf("FAILED %s:%d: %s: ", __FILE__, __LINE__, #cond); \
        std::printf(__VA_ARGS__);                           \
        std::printf("\n");                                  \
      }                                                     \
    }                                                       \
  } while (0)

struct Random {
  uint64_t s;
  uint64_t next() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return s * 0x2545F4914F6CDD1Dull;
  }
  uint32_t below(uint32_t n) { return uint32_t((next() >> 32) * n >> 32); }
  bool chance(double p) { return double(next() >> 11) * 0x1p-53 < p; }
  double real(double a, double b) { return a + (b - a) * (double(next() >> 11) * 0x1p-53); }
};

bool same_bits(const Mat& a, const Mat& b) { return std::memcmp(a.data(), b.data(), sizeof(Mat)) == 0; }

Mat product(const Mat& a, const Mat& b) { return bf::render::features::multiply(a, b); }

Mat identity() {
  Mat m{};
  m[0] = m[5] = m[10] = m[15] = 1.0;
  return m;
}

Mat rotation(double yaw, double pitch, double roll) {
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll),
               sr = std::sin(roll);
  return {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, 0, cp * sr, cp * cr, -sp, 0,
          -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp, 0, 0, 0, 0, 1};
}

Mat translation(double x, double y, double z) {
  Mat m = identity();
  m[3] = x, m[7] = y, m[11] = z;
  return m;
}

// Clip z = a x view z + b, clip w = view z.
Mat perspective(double px, double py, double near_plane, double far_plane) {
  Mat m{};
  m[0] = px, m[5] = py;
  m[10] = far_plane / (far_plane - near_plane);
  m[11] = -near_plane * m[10];
  m[14] = 1.0;
  return m;
}

struct Camera {
  double yaw = 0.3, pitch = -0.1, roll = 0, x = 10, y = 20, z = -30, py = 1.4;
  Mat view() const { return product(rotation(-yaw, -pitch, -roll), translation(-x, -y, -z)); }
};

// ---- The vote alone ----

void test_vote(Random& g, int rounds) {
  for (int round = 0; round < rounds; ++round) {
    ours::CameraVote a;
    theirs::CameraVote b;
    Camera camera;
    for (int frame = 0; frame < 4; ++frame) {
      a.begin(), b.Begin();
      Camera before = camera;
      if (!g.chance(0.2)) {
        camera.yaw += g.real(-0.05, 0.05), camera.pitch += g.real(-0.02, 0.02);
        camera.x += g.real(-1, 1), camera.z += g.real(-1, 1);
        if (g.chance(0.2)) camera.py = g.real(1.0, 4.0);
      }
      Mat current{}, previous{};
      const uint32_t draws = 1 + g.below(40);
      for (uint32_t d = 0; d < draws; ++d) {
        if (!d || !g.chance(0.3)) {
          const bool weapon = g.chance(0.25);
          const double near_plane = weapon ? g.real(0.01, 0.2) : g.chance(0.5) ? 0.5 : g.real(0.1, 60);
          const double far_plane = weapon ? g.real(5, 19.5) : near_plane * g.real(30, 5000);
          const Mat p = perspective(camera.py * 0.5625, camera.py, near_plane, far_plane);
          const Mat q = perspective(before.py * 0.5625, before.py, near_plane, far_plane);
          Mat world = product(translation(g.real(-200, 200), g.real(-5, 40), g.real(-200, 200)),
                              rotation(g.real(-3, 3), g.real(-1, 1), g.real(-1, 1)));
          Mat was = world;
          if (g.chance(0.2)) was = product(translation(g.real(-1, 1), 0, g.real(-1, 1)), world);
          current = product(product(p, camera.view()), world);
          previous = product(product(q, before.view()), was);
          // As a draw's float constants hold them.
          if (g.chance(0.8)) {
            for (double& v : current) v = double(float(v));
            for (double& v : previous) v = double(float(v));
          }
          if (g.chance(0.03)) current[g.below(16)] = std::numeric_limits<double>::quiet_NaN();
          if (g.chance(0.03)) current = Mat{};
          if (g.chance(0.03)) previous[g.below(16)] = 1e30;
        }
        const Mat* x = a.offer(current, previous);
        const Mat* y = b.Offer(current, previous);
        CHECK(!x == !y, "offer %u", d);
        if (x && y) CHECK(same_bits(*x, *y), "offer %u's move", d);
        Mat m{}, n{};
        uint32_t votes = 0, offers = 0, votes2 = 0, offers2 = 0;
        const bool r = a.result(m, votes, offers), s = b.Result(n, votes2, offers2);
        CHECK(r == s && votes == votes2 && offers == offers2, "result: %u of %u, theirs %u of %u", votes, offers, votes2,
              offers2);
        if (r && s) CHECK(same_bits(m, n), "result's move");
        if (x && y && r && s) {
          const double limit = g.chance(0.5) ? 0.1 : g.real(0, 20);
          const double u = ours::CameraVote::distance_px(*x, m, 1280, 720);
          const double v = theirs::CameraVote::DistancePx(*x, m, 1280, 720);
          CHECK(std::memcmp(&u, &v, 8) == 0, "distance %g and %g", u, v);
          CHECK(ours::CameraVote::within_px(*x, m, 1280, 720, limit) ==
                    theirs::CameraVote::WithinPx(*x, m, 1280, 720, limit), "within %g", limit);
        }
      }
    }
  }
}

// ---- A made up view ----

struct Mesh {
  uint64_t key = 0, vertex_hash = 0;
  std::vector<uint8_t> registers;
  int matrix = -1;        // its position among the registers; -1: none
  bool transposed = false;
  bool combined = true;   // the matrix holds the object's own; else the view and projection, with a world matrix apart
  int world = -1;         // the world matrix's position, 3 rows
  bool weapon = false, textures = false;
  bool close = false;  // its objects are nearly the same: which one is the closest is decided by little
};
struct Object {
  uint32_t mesh = 0;
  Mat world{};
  std::vector<float> own;  // its other constants, 4 for each register
};

struct Scene {
  Random& g;
  std::vector<Mesh> meshes;
  std::vector<Object> objects;
  Camera camera;
  double time = 0;

  Scene(Random& random, uint32_t mesh_count, uint32_t object_count, bool wild) : g(random) {
    for (uint32_t i = 0; i < mesh_count; ++i) meshes.push_back(mesh(wild));
    for (uint32_t i = 0; i < object_count; ++i) objects.push_back(object());
  }

  Mesh mesh(bool wild) {
    Mesh m;
    m.key = g.next();
    if (wild && g.chance(0.05)) m.key = g.below(4);
    const size_t table = std::size(bf::render::features::kMatrixTable);
    const auto* row = g.chance(0.7) ? &bf::render::features::kMatrixTable[g.below(uint32_t(table))] : nullptr;
    m.vertex_hash = row ? row->hash : g.next();
    bool used[256] = {};
    uint32_t at = 255;
    if (row && row->camera != 255 && !g.chance(0.05)) at = row->camera;
    else if (!row && !g.chance(0.3)) at = g.below(200);
    if (at != 255) for (uint32_t i = 0; i < 4; ++i) used[(at + i) & 255] = true;
    uint32_t world = 255;
    m.combined = !g.chance(0.4);
    if (!m.combined && at != 255) {
      world = (at + 4 + g.below(8)) & 255;
      if (world > 250) world = 200;
      for (uint32_t i = 0; i < 3; ++i) used[world + i] = true;
    }
    const uint32_t more = g.chance(0.15) ? g.below(200) : g.below(16);
    for (uint32_t i = 0; i < more; ++i) used[g.chance(0.5) ? g.below(32) : g.below(256)] = true;
    if (wild && g.chance(0.03)) std::memset(used, 0, sizeof(used));
    for (uint32_t r = 0; r < 256; ++r) {
      if (!used[r]) continue;
      if (r == at && at + 3 < 256) m.matrix = int(m.registers.size());
      if (r == world && world != 255) m.world = int(m.registers.size());
      m.registers.push_back(uint8_t(r));
    }
    m.transposed = g.chance(0.4);
    m.weapon = g.chance(0.1);
    m.textures = g.chance(0.1);
    m.close = g.chance(0.4);
    return m;
  }
  Object object() {
    Object o;
    // Some meshes many times over, most once or twice.
    o.mesh = g.chance(0.5) ? g.below(uint32_t(meshes.size())) : g.below(1 + uint32_t(meshes.size()) / 12);
    o.world = product(translation(g.real(-300, 300), g.real(-5, 60), g.real(-300, 300)),
                      rotation(g.real(-3, 3), g.real(-1, 1), g.real(-1, 1)));
    o.own.resize(meshes[o.mesh].registers.size() * 4);
    for (float& v : o.own) v = float(g.real(-4, 4));
    if (meshes[o.mesh].close) {
      o.world = translation(g.chance(0.5) ? 0.0 : g.real(-0.1, 0.1), 0, 0);
      std::fill(o.own.begin(), o.own.end(), 0.5f);
      const uint32_t n = o.own.empty() ? 0 : g.below(6);
      for (uint32_t i = 0; i < n; ++i) o.own[g.below(uint32_t(o.own.size()))] += float(g.real(0.0, 0.1));
    }
    return o;
  }

  void step(bool wild) {
    time += 1.0 / 60;
    if (!g.chance(0.2)) {
      camera.yaw += g.real(-0.05, 0.05), camera.pitch += g.real(-0.02, 0.02);
      camera.x += g.real(-1, 1), camera.z += g.real(-1, 1);
    }
    if (g.chance(0.05)) camera.py = g.real(1.0, 4.0);
    for (Object& o : objects) {
      const double what = g.real(0, 1);
      if (what < 0.1) {
        o.world = product(translation(g.real(-1, 1), g.real(-0.1, 0.1), g.real(-1, 1)), o.world);
      } else if (what < 0.15) {
        o.world = product(o.world, rotation(g.real(-0.1, 0.1), 0, 0));
      } else if (what < 0.25 && !o.own.empty()) {
        const uint32_t n = 1 + g.below(3);
        for (uint32_t i = 0; i < n; ++i) o.own[g.below(uint32_t(o.own.size()))] += float(g.real(-0.2, 0.2));
      } else if (what < 0.3) {
        for (float& v : o.own) v += v * float(g.real(-3e-6, 3e-6));  // the noise of the last bits
      } else if (what < 0.32) {
        for (float& v : o.own) v += float(g.real(-0.05, 0.05));
      } else if (wild && what < 0.34 && !o.own.empty()) {
        const float odd[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity(), 1e35f, -3e7f, 0.0f, -0.0f};
        o.own[g.below(uint32_t(o.own.size()))] = odd[g.below(7)];
      }
    }
    for (uint32_t i = 0; i < 3 && !objects.empty(); ++i) {
      if (g.chance(0.3)) objects[g.below(uint32_t(objects.size()))] = object();
      if (g.chance(0.3)) std::swap(objects[g.below(uint32_t(objects.size()))], objects[g.below(uint32_t(objects.size()))]);
    }
  }

  void constants(const Object& o, std::vector<uint8_t>& out) const {
    const Mesh& m = meshes[o.mesh];
    std::vector<float> v = o.own;
    const Mat p = m.weapon ? perspective(1.1, 1.9, 0.02, 7.5) : perspective(camera.py * 0.5625, camera.py, 0.5, 4000);
    Mat clip = product(p, camera.view());
    if (m.combined) clip = product(clip, o.world);
    for (int r = 0; r < 4 && m.matrix >= 0; ++r) {
      for (int c = 0; c < 4; ++c) v[size_t(m.matrix + r) * 4 + c] = float(m.transposed ? clip[c * 4 + r] : clip[r * 4 + c]);
    }
    for (int r = 0; r < 3 && m.world >= 0; ++r) {
      for (int c = 0; c < 4; ++c) v[size_t(m.world + r) * 4 + c] = float(o.world[r * 4 + c]);
    }
    out.resize(v.size() * 4);
    if (!v.empty()) std::memcpy(out.data(), v.data(), out.size());
  }
};

// ---- The matching alone ----

void test_match(Random& g, int rounds) {
  uint64_t limited = 0, crowded = 0, moved = 0, still = 0, ruled_out = 0;
  for (int round = 0; round < rounds; ++round) {
    const bool wild = round % 3 == 0;
    Scene scene(g, 1 + g.below(40), g.below(120), wild);
    ours::ObjectMotion a;
    theirs::ObjectMotion b;
    // Some rounds spend the frame's two milliseconds early.
    bf_test_step = round % 2 ? 1000 : int64_t(g.below(400000));
    std::vector<uint8_t> now;
    for (int frame = 0; frame < 6; ++frame) {
      for (const Object& o : scene.objects) {
        const Mesh& m = scene.meshes[o.mesh];
        const uint32_t count = uint32_t(m.registers.size());
        scene.constants(o, now);
        CHECK(a.crowded(m.key) == b.Crowded(m.key), "crowded");
        if (g.chance(0.5) && b.Crowded(m.key)) {
          a.match_crowded(m.key), b.MatchCrowded(m.key);
          continue;
        }
        const uint8_t *x_last = nullptr, *y_last = nullptr;
        const uint8_t* x = a.match(m.key, now.data(), m.registers.data(), count, &x_last);
        const uint8_t* y = b.Match(m.key, now.data(), m.registers.data(), count, &y_last);
        a.spend(uint64_t(bf_test_step));
        CHECK(!x == !y && !x_last == !y_last, "match: ours %d %d, theirs %d %d", !!x, !!x_last, !!y, !!y_last);
        const size_t bytes = size_t(count) * 16;
        if (x && y) CHECK(std::memcmp(x, y, bytes) == 0, "another draw moved");
        if (x_last && y_last) CHECK(std::memcmp(x_last, y_last, bytes) == 0, "another draw matched");
        if (x && y) {
          const uint32_t from = g.below(count + 1), to = from + g.below(6);
          const int u = a.first_changed_outside(now.data(), x, from, to);
          const int v = b.FirstChangedOutside(now.data(), y, from, to);
          // The reference answers with the register or the position; ProcessMotion only asks for its sign.
          CHECK((u >= 0) == (v >= 0), "changed outside %u to %u: %d, theirs %d", from, to, u, v);
          CHECK(a.changed_like_a_camera_value(now.data(), x) == b.ChangedLikeACameraValue(now.data(), y),
                "changed like a camera value");
        }
      }
      if (!g.chance(0.02)) scene.step(wild);
      a.end_frame(), b.EndFrame();
    }
    const auto s = a.stats();
    const auto t = b.TakeStats();
    CHECK(s.moved == t.moved && s.crowded == t.crowded && s.limited == t.limited, "stats: moved %llu, theirs %u",
          (unsigned long long)s.moved, t.moved);
    limited += s.limited, crowded += s.crowded, moved += s.moved, still += s.still, ruled_out += s.ruled_out;
  }
  std::printf("matching: %llu moved, %llu still, %llu crowded, %llu past the time, %llu ruled out by their bounds\n",
              (unsigned long long)moved, (unsigned long long)still, (unsigned long long)crowded,
              (unsigned long long)limited, (unsigned long long)ruled_out);
}

// ---- The two together: each draw through ProcessMotion ----

void test_view(Random& g, int rounds) {
  uint64_t kept = 0, drawn = 0, camera_moves = 0;
  for (int round = 0; round < rounds; ++round) {
    const bool wild = round % 4 == 0;
    // A round in four: one draw a frame, as the game's views without an upscaler.
    const bool single = round % 4 == 1;
    Scene scene(g, single ? 1 : 1 + g.below(40), single ? 1 : g.below(120), wild);
    ours::ViewMotion a;
    theirs::DrawPath b;
    bf_test_step = g.below(60000);
    for (int frame = 0; frame < 6; ++frame) {
      std::deque<theirs::DrawPath::MotionBatch> batches;
      std::vector<ours::ViewMotion::Moved> moved;
      const bool objects = !g.chance(0.2);
      b.object_motion_on_ = objects;
      for (const Object& o : scene.objects) {
        const Mesh& m = scene.meshes[o.mesh];
        std::vector<uint8_t> now;
        scene.constants(o, now);
        batches.emplace_back();
        theirs::DrawPath::MotionBatch& batch = batches.back();
        theirs::DrawPath::MotionJob job;
        job.key = m.key, job.shader_hash = m.vertex_hash;
        job.count = uint32_t(m.registers.size());
        job.no_textures = !m.textures;
        job.z_min = m.weapon ? 0.0f : 0.02f, job.z_max = m.weapon ? 0.02f : 1.0f;
        batch.data = now;
        batch.data.insert(batch.data.end(), m.registers.begin(), m.registers.end());
        batch.jobs.push_back(job);
        const size_t before = b.motion_kept_.size();
        b.ProcessMotion(batch, 0);

        ours::ViewMotion::Draw d;
        d.key = m.key, d.vertex_hash = m.vertex_hash;
        d.constants = now.data(), d.registers = m.registers.data(), d.count = job.count;
        d.textures = m.textures;
        d.z_min = job.z_min, d.z_max = job.z_max;
        ours::ViewMotion::Moved own;
        const bool keep = a.draw(d, objects, own);
        a.objects().spend(uint64_t(bf_test_step));
        ++drawn;
        CHECK(keep == (b.motion_kept_.size() > before), "kept: ours %d", keep);
        if (keep && b.motion_kept_.size() > before) {
          const auto& k = b.motion_kept_.back();
          CHECK(k.has_reprojection == own.has_move, "with its own move: ours %d", own.has_move);
          if (own.has_move && k.has_reprojection) CHECK(same_bits(k.reprojection, own.move), "its own move");
          CHECK(std::memcmp(k.previous, own.previous, size_t(job.count) * 16) == 0, "its last constants");
          moved.push_back(own);
          ++kept;
        } else {
          CHECK(b.motion_kept_.size() == moved.size(), "the kept draws");
        }
      }
      CHECK(std::memcmp(b.vote_z_, &a.world().z_min, 8) == 0 && std::memcmp(b.vote_projection_, &a.world().a, 16) == 0,
            "the world's depth range and projection");
      CHECK(std::memcmp(b.weapon_vote_z_, &a.weapon().z_min, 8) == 0 &&
                std::memcmp(b.weapon_projection_, &a.weapon().a, 16) == 0, "the weapon's");
      Mat x{}, y{};
      uint32_t votes = 0, offers = 0, votes2 = 0, offers2 = 0;
      const bool u = a.take(x, votes, offers), v = b.TakeCameraVote(y, votes2, offers2);
      CHECK(u == v && votes == votes2 && offers == offers2, "the vote: %u of %u, theirs %u of %u", votes, offers, votes2,
            offers2);
      if (u && v) {
        CHECK(same_bits(x, y), "the camera's motion");
        ++camera_moves;
      }
      // DrawObjectMotion: a kept draw that went with the camera is not drawn.
      for (size_t i = 0; i < moved.size() && i < b.motion_kept_.size(); ++i) {
        const auto& k = b.motion_kept_[i];
        const bool with = k.has_reprojection && b.camera_winner_valid_ &&
                          theirs::CameraVote::WithinPx(k.reprojection, b.camera_winner_, 1280, 720, 0.1);
        CHECK(with == a.with_camera(moved[i]), "with the camera");
      }
      b.motion_kept_.clear();
      scene.step(wild);
      a.end_frame(), b.object_motion_.EndFrame();
    }
    const auto& c = a.counts();
    const auto& d = b.motion_counts_;
    CHECK(c.with_camera == d.camera && c.no_matrix == d.no_matrix && c.others_changed == d.other_registers &&
              c.apart == d.not_camera && c.small_change == d.small_change, "the counts");
  }
  std::printf("views: %llu draws, %llu kept, %llu views with a camera's motion\n", (unsigned long long)drawn,
              (unsigned long long)kept, (unsigned long long)camera_moves);
}

// ---- The camera matrix's place ----

void test_find(Random& g, int rounds) {
  uint64_t found = 0;
  for (int round = 0; round < rounds * 10; ++round) {
    Scene scene(g, 4, 8, true);
    std::vector<uint8_t> now;
    for (const Object& o : scene.objects) {
      const Mesh& m = scene.meshes[o.mesh];
      scene.constants(o, now);
      uint32_t x = 0, y = 0;
      bool p = false, q = false;
      const bool u = ours::find_camera_among(m.vertex_hash, now.data(), m.registers.data(), uint32_t(m.registers.size()), x, p);
      const bool v = theirs::CameraVote::FindCameraMatrix(m.vertex_hash, now.data(), m.registers.data(),
                                                          uint32_t(m.registers.size()), y, q);
      CHECK(u == v && (!u || (x == y && p == q)), "camera matrix: %d at %u, theirs %d at %u", u, x, v, y);
      found += u;
    }
  }
  std::printf("camera matrices: %llu found\n", (unsigned long long)found);
}

// ---- The cost ----

double median(std::vector<double>& v) {
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

void bench() {
  using Clock = std::chrono::high_resolution_clock;
  auto us = [](Clock::duration d) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()) / 1000; };
  Random g{0x9E3779B97F4A7C15ull};
  for (uint32_t objects : {1u, 600u, 3000u}) {
    Scene scene(g, objects == 1 ? 1 : objects / 2, objects, false);
    ours::ViewMotion a;
    theirs::DrawPath b;
    bf_test_step = 0;
    std::vector<double> times[2];
    const int frames = objects == 1 ? 20000 : 200;
    std::vector<theirs::DrawPath::MotionBatch> batches(scene.objects.size());
    uint64_t sum = 0;
    for (int frame = 0; frame < frames; ++frame) {
      for (size_t i = 0; i < scene.objects.size(); ++i) {
        const Object& o = scene.objects[i];
        const Mesh& m = scene.meshes[o.mesh];
        theirs::DrawPath::MotionJob job;
        job.key = m.key, job.shader_hash = m.vertex_hash, job.count = uint32_t(m.registers.size());
        job.no_textures = !m.textures;
        batches[i].jobs.assign(1, job);
        scene.constants(o, batches[i].data);
        batches[i].data.insert(batches[i].data.end(), m.registers.begin(), m.registers.end());
      }
      for (int k = 0; k < 2; ++k) {
        const int side = (k + frame) & 1;  // each side first in every other frame
        const auto start = Clock::now();
        Mat m;
        uint32_t votes = 0, offers = 0;
        if (side == 0) {
          for (size_t i = 0; i < batches.size(); ++i) {
            const auto& job = batches[i].jobs[0];
            ours::ViewMotion::Draw d;
            d.key = job.key, d.vertex_hash = job.shader_hash;
            d.constants = batches[i].data.data(), d.registers = d.constants + 16 * size_t(job.count), d.count = job.count;
            d.textures = !job.no_textures;
            ours::ViewMotion::Moved moved;
            sum += a.draw(d, true, moved);
          }
          sum += a.take(m, votes, offers);
          a.end_frame();
        } else {
          for (size_t i = 0; i < batches.size(); ++i) b.ProcessMotion(batches[i], 0);
          sum += b.TakeCameraVote(m, votes, offers);
          sum += b.motion_kept_.size();
          b.motion_kept_.clear();
          b.object_motion_.EndFrame();
        }
        if (frame >= 4) times[side].push_back(us(Clock::now() - start));
      }
      scene.step(false);
    }
    const double x = median(times[0]), y = median(times[1]);
    std::printf("bench: %u draws a frame, the median: ours %.2f us, NativeXRenderer's %.2f us (%.2f) [%llu]\n", objects, x,
                y, x / y, (unsigned long long)sum);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  uint64_t seed = 1;
  int rounds = 400;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--bench") {
      bench();
      return 0;
    }
    if (arg == "--seed" && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    if (arg == "--rounds" && i + 1 < argc) rounds = std::atoi(argv[++i]);
  }
  Random g{seed * 0x9E3779B97F4A7C15ull + 1};
  test_vote(g, rounds);
  test_find(g, rounds);
  test_match(g, rounds);
  test_view(g, rounds);
  std::printf("seed %llu: %llu checks, %d failed\n", (unsigned long long)seed, (unsigned long long)g_checks, g_failed);
  return g_failed ? 1 : 0;
}
