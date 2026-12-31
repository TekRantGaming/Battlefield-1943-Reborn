// The draws that are moved in the view, compared with NativeXRenderer's own code (run.py builds both): the packed
// constants of random draws must be the same bytes after both, moved or not.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "reference_moves.h"

#include "stand_ins/test_clock.h"

#include "../view_moves.h"

namespace ours = bf::render::features::motion;
namespace features = bf::render::features;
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

Mat product(const Mat& a, const Mat& b) { return features::multiply(a, b); }

Mat rotation(double yaw, double pitch, double roll) {
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll),
               sr = std::sin(roll);
  return {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, 0, cp * sr, cp * cr, -sp, 0,
          -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp, 0, 0, 0, 0, 1};
}

Mat translation(double x, double y, double z) { return {1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z, 0, 0, 0, 1}; }

// Clip z = a x view z + b, clip w = view z.
Mat perspective(double px, double py, double near_plane, double far_plane) {
  const double a = far_plane / (far_plane - near_plane);
  return {px, 0, 0, 0, 0, py, 0, 0, 0, 0, a, -near_plane * a, 0, 0, 1, 0};
}

// A draw's vertex constants: the 256 vec4, and those its shader reads.
struct Draw {
  uint64_t hash = 0;
  std::vector<float> file = std::vector<float>(1024);
  uint64_t bitmap[4] = {};

  void read(uint32_t reg, uint32_t count) {
    for (uint32_t i = reg; i < reg + count && i < 256; ++i) bitmap[i >> 6] |= uint64_t(1) << (i & 63);
  }
  void put(uint32_t reg, const Mat& m, bool transposed, uint32_t rows) {
    for (uint32_t r = 0; r < rows; ++r) {
      for (uint32_t c = 0; c < 4; ++c) {
        file[size_t(reg + (transposed ? c : r)) * 4 + (transposed ? r : c)] = float(m[r * 4 + c]);
      }
    }
  }
  std::vector<uint8_t> packed() const {
    std::vector<uint8_t> out;
    for (uint32_t i = 0; i < 256; ++i) {
      if (!((bitmap[i >> 6] >> (i & 63)) & 1)) continue;
      const auto* at = reinterpret_cast<const uint8_t*>(file.data() + size_t(i) * 4);
      out.insert(out.end(), at, at + 16);
    }
    return out;
  }
};

// Our change, written where DrawConstants::at has the register: at its place among those that are read.
void put(const Draw& d, uint32_t reg, const float* rows, uint32_t count, std::vector<uint8_t>& packed) {
  uint32_t place = 0;
  for (uint32_t i = 0; i < reg; ++i) place += (d.bitmap[i >> 6] >> (i & 63)) & 1;
  std::memcpy(packed.data() + size_t(place) * 16, rows, size_t(count) * 16);
}

// A shader of the table, or one it does not list; its camera matrix's register, and whether it can have one.
bool shader(Random& g, Draw& d, uint32_t& camera) {
  if (g.chance(0.25)) {
    d.hash = g.next() | 1;
    camera = g.below(200);
    return true;
  }
  const features::MatrixRegisters& row = features::kMatrixTable[g.below(uint32_t(std::size(features::kMatrixTable)))];
  d.hash = row.hash;
  camera = row.camera == features::kNoRegister ? g.below(200) : row.camera;
  return row.camera != features::kNoRegister;
}

void fill(Random& g, Draw& d) {
  for (float& v : d.file) v = float(g.real(-3, 3));
  const uint32_t more = g.below(30);
  for (uint32_t i = 0; i < more; ++i) d.read(g.below(256), 1 + g.below(4));
}

struct Counts {
  uint64_t draws = 0, weapon = 0, at_eye = 0, both = 0;
};

void test_weapon(Random& g, int rounds, Counts& counts) {
  for (int round = 0; round < rounds; ++round) {
    // The move of an aim: a turn and a shift, sent as Reborn does.
    const Mat turn = product(translation(g.real(-0.1, 0.1), g.real(-0.1, 0.1), g.real(-0.2, 0.2)),
                             rotation(g.real(-0.1, 0.1), g.real(-0.1, 0.1), g.real(-0.1, 0.1)));
    float move[16];
    double kept[16];
    for (int i = 0; i < 16; ++i) kept[i] = move[i] = float(turn[i]);
    const float fov = float(g.real(20, 90));
    const float py = 1.0f / std::tan(std::clamp(fov, 1.0f, 170.0f) * 0.5f * 3.14159265f / 180.0f);
    ours::ViewMoves a;
    theirs::DrawPath b;
    const bool on = !g.chance(0.05);
    a.set_weapon(on ? kept : nullptr, py);
    theirs::RecordWeaponLayerMove(on ? move : nullptr, fov);
    CHECK(a.any() == on, "round %d", round);
    for (int n = 0; n < 40; ++n) {
      Draw d;
      uint32_t camera = 0;
      fill(g, d);
      const bool has = shader(g, d, camera);
      const bool weapon = g.chance(0.6);
      const double near_plane = g.chance(0.9) ? g.real(0.005, 0.9) : g.real(0.9, 3.0);
      const double draw_py = weapon ? py * g.real(0.993, 1.007) : py * g.real(0.5, 2.0);
      Mat p = perspective(draw_py * 0.5625, draw_py, near_plane, near_plane * g.real(20, 4000));
      if (g.chance(0.2)) p[2] = g.real(-0.02, 0.02), p[6] = g.real(-0.02, 0.02);
      const Mat view = product(rotation(g.real(-3, 3), g.real(-1, 1), g.real(-1, 1)),
                               translation(g.real(-300, 300), g.real(-300, 300), g.real(-300, 300)));
      const Mat world = product(translation(g.real(-300, 300), g.real(-300, 300), g.real(-300, 300)),
                                rotation(g.real(-3, 3), g.real(-1, 1), g.real(-1, 1)));
      const Mat clip = product(p, g.chance(0.5) ? view : product(view, world));
      if (!g.chance(0.03)) d.read(camera, 4);
      d.put(camera, clip, g.chance(0.3), 4);
      if (g.chance(0.02)) d.file[camera * 4 + g.below(16)] = std::numeric_limits<float>::quiet_NaN();
      std::vector<uint8_t> x = d.packed(), y = x;
      const std::vector<uint8_t> before = x;
      ours::MovedDraw moved;
      const bool found = a.look(d.hash, d.file.data(), d.bitmap, moved);
      CHECK(found == moved.moved(), "round %d draw %d", round, n);
      if (found) put(d, moved.camera, moved.camera_rows, 4, x);
      b.draw_vertex_shader_ = d.hash;
      b.MoveWeaponLayer(reinterpret_cast<const uint32_t*>(d.file.data()), 0, d.bitmap, y.data());
      CHECK(x == y, "round %d draw %d: shader %016llX, camera c%u, moved %d", round, n, (unsigned long long)d.hash,
            camera, found);
      CHECK(found == (y != before) || (!has && !found), "round %d draw %d: moved %d", round, n, found);
      ++counts.draws, counts.weapon += found;
    }
  }
}

// The camera records of a vehicle's view, as api.cpp keeps them and ../game/moves_game.cpp takes them: 16 places in a
// ring, those of the last half second.
struct Records {
  struct One {
    float position[3], placed[3];
    double move[16];
    int64_t at = 0;
    bool written = false;
  };
  std::array<One, 16> ring{};
  uint32_t next = 0;

  // The camera of a frame, up to a metre from the one of the game's step, and turned a little against it.
  void add(const Mat& placed, const Mat& shown) {
    One& one = ring[next++ % ring.size()];
    Mat back;
    features::invert(placed, back);
    const Mat move = product(shown, back);
    float sent[16];
    for (int i = 0; i < 16; ++i) one.move[i] = sent[i] = float(move[i]);
    for (int i = 0; i < 3; ++i) one.position[i] = float(shown[i * 4 + 3]), one.placed[i] = float(placed[i * 4 + 3]);
    one.at = bf_test_time, one.written = true;
    theirs::RecordAttachedCameraMove(one.position, sent, one.placed);
  }
  void take(ours::ViewMoves& moves) const {
    moves.clear_cameras();
    for (const One& one : ring) {
      if (one.written && bf_test_time - one.at <= 500'000'000) moves.add_camera(one.position, one.placed, one.move);
    }
  }
};

Mat placed_at(Random& g, const Mat& near_to, double metres, double turn) {
  Mat out = product(rotation(g.real(-turn, turn), g.real(-turn, turn), g.real(-turn, turn)), near_to);
  for (int i = 0; i < 3; ++i) out[i * 4 + 3] = near_to[i * 4 + 3] + g.real(-metres, metres);
  return out;
}

// Models in a vehicle's view, some of them at the eye, with a weapon's move in some rounds.
void test_at_eye(Random& g, int rounds, Counts& counts, Records& records) {
  ours::ViewMoves a;
  theirs::DrawPath b;
  for (int round = 0; round < rounds; ++round) {
    // The vehicle: at rest, on its way, or another one; the frame's camera at rest or not.
    static Mat step = translation(0, 0, 0), shown = step;
    if (round == 0 || g.chance(0.1)) {
      step = product(translation(g.real(-400, 400), g.real(0, 300), g.real(-400, 400)),
                     rotation(g.real(-3, 3), g.real(-1, 1), g.real(-1, 1)));
    }
    const uint32_t frames = g.below(5);
    for (uint32_t i = 0; i < frames; ++i) {
      bf_test_time += int64_t(g.real(1e6, 60e6));
      if (!g.chance(0.3)) step = placed_at(g, step, 0.4, 0.02);
      if (!i || !g.chance(0.2)) shown = g.chance(0.2) ? step : placed_at(g, step, 0.4, 0.02);
      records.add(step, shown);
    }
    if (g.chance(0.1)) bf_test_time += int64_t(g.real(100e6, 700e6));  // no frame, or on foot
    records.take(a);
    const float fov = float(g.real(20, 90));
    const float py = 1.0f / std::tan(std::clamp(fov, 1.0f, 170.0f) * 0.5f * 3.14159265f / 180.0f);
    const bool aims = g.chance(0.2);
    const Mat turn = product(translation(0.01, -0.03, 0.02), rotation(0.02, -0.01, 0.03));
    float move[16];
    double kept[16];
    for (int i = 0; i < 16; ++i) kept[i] = move[i] = float(turn[i]);
    a.set_weapon(aims ? kept : nullptr, py);
    theirs::RecordWeaponLayerMove(aims ? move : nullptr, fov);
    for (int n = 0; n < 40; ++n) {
      Draw d;
      uint32_t camera = 0;
      fill(g, d);
      const bool has = shader(g, d, camera);
      const features::MatrixRegisters* row = features::matrix_registers(d.hash);
      // The camera of a recorded frame, or near one, or another; and the model placed from its game's step.
      const Records::One& of = records.ring[g.below(16)];
      Mat eye = placed_at(g, translation(of.position[0], of.position[1], of.position[2]), 0.0, 3.0);
      const double off = g.chance(0.7) ? 0.0 : g.real(0, 0.006);
      for (int i = 0; i < 3; ++i) eye[i * 4 + 3] += g.chance(0.05) ? g.real(-30, 30) : off;
      Mat view;
      features::invert(eye, view);
      const double size = g.chance(0.6) ? 1.0 : g.chance(0.6) ? g.real(0.2, 5) : g.chance(0.6) ? g.real(0.01, 0.04)
                                                                                               : g.real(0.005, 120);
      Mat world = placed_at(g, translation(of.placed[0], of.placed[1], of.placed[2]),
                            size * (g.chance(0.7) ? 0.2 : g.chance(0.8) ? 0.6 : 40), 3.0);
      for (int i = 0; i < 12; ++i) {
        if (i % 4 != 3) world[i] *= size;
      }
      if (g.chance(0.05)) world[g.below(3) * 4 + g.below(3)] += size * g.real(-0.3, 0.3);
      const double draw_py = aims && g.chance(0.5) ? py * g.real(0.993, 1.007) : g.real(0.8, 3.0);
      const double near_plane = g.chance(0.9) ? g.real(0.005, 0.45) : g.real(0.4, 0.6);
      const Mat p = perspective(draw_py * 0.5625, draw_py, near_plane, near_plane * g.real(20, 4000));
      // A shader of the table holds its matrices where the table says, any other where it likes.
      const bool views = row ? row->kind == 2 : g.chance(0.2);
      const bool holds = row ? row->world != features::kNoRegister : g.chance(0.9);
      uint32_t at = row && holds ? row->world : g.below(253);
      if (!row && at + 2 >= camera && at <= camera + 3) at = camera >= 3 ? camera - 3 : camera + 4;
      const bool transposed = g.chance(0.3);
      if (holds) {
        if (!g.chance(0.03)) d.read(at, 3);
        d.put(at, world, false, 3);
      }
      if (!g.chance(0.03)) d.read(camera, 4);
      d.put(camera, product(p, views ? view : product(view, world)), transposed, 4);
      std::vector<uint8_t> x = d.packed(), y = x;
      const std::vector<uint8_t> before = x;
      ours::MovedDraw moved;
      const bool found = a.look(d.hash, d.file.data(), d.bitmap, moved);
      CHECK(found == moved.moved(), "round %d draw %d", round, n);
      if (found) put(d, moved.camera, moved.camera_rows, 4, x);
      if (found && moved.world != features::kNoRegister) put(d, moved.world, moved.world_rows, 3, x);
      b.draw_vertex_shader_ = d.hash;
      const auto* registers = reinterpret_cast<const uint32_t*>(d.file.data());
      const uint64_t at_eye = b.attached_moved_;
      b.MoveAttached(registers, 0, d.bitmap, y.data());
      const bool attached = b.attached_moved_ == at_eye + 1;
      const std::vector<uint8_t> between = y;
      b.MoveWeaponLayer(registers, 0, d.bitmap, y.data());
      CHECK(x == y, "round %d draw %d: shader %016llX, camera c%u, world c%u, moved %d", round, n,
            (unsigned long long)d.hash, camera, at, found);
      CHECK(attached == (found && moved.world != features::kNoRegister), "round %d draw %d: at the eye %d", round, n,
            attached);
      CHECK(has || !found, "round %d draw %d: no camera", round, n);
      ++counts.draws, counts.at_eye += attached, counts.weapon += y != between, counts.both += attached && y != between;
      b.attached_moved_ = 0;
    }
  }
}

double bench(ours::ViewMoves& moves, const std::vector<Draw>& draws, uint64_t& moved) {
  const auto begun = std::chrono::high_resolution_clock::now();
  constexpr int kTurns = 20000;
  for (int turn = 0; turn < kTurns; ++turn) {
    for (const Draw& d : draws) {
      ours::MovedDraw out;
      moved += moves.look(d.hash, d.file.data(), d.bitmap, out);
    }
  }
  return std::chrono::duration<double, std::nano>(std::chrono::high_resolution_clock::now() - begun).count() /
         double(kTurns * draws.size());
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  int rounds = 400;
  bool time = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--seed" && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    if (a == "--rounds" && i + 1 < argc) rounds = std::atoi(argv[++i]);
    if (a == "--bench") time = true;
  }
  Random g{seed * 0x9E3779B97F4A7C15ull + 1};
  if (time) {
    // Draws of the world, none of them moved: what a frame pays while the player aims, or sits in a vehicle. They are
    // few, since the game has one register file, which lies in the cache.
    std::vector<Draw> draws(32);
    for (Draw& d : draws) {
      uint32_t camera = 0;
      const features::MatrixRegisters* row = nullptr;
      do {
        d = Draw();
        fill(g, d);
      } while (!shader(g, d, camera) || !(row = features::matrix_registers(d.hash)));
      const Mat view = product(rotation(g.real(-3, 3), 0, 0), translation(-120, -20, 35));
      const Mat world = product(translation(g.real(-300, 300), 20, g.real(-300, 300)), rotation(g.real(-3, 3), 0, 0));
      d.read(camera, 4);
      d.put(camera, product(perspective(0.9, 1.6, 0.1, 1000), row->kind == 2 ? view : product(view, world)), false, 4);
      if (row->world != features::kNoRegister) d.read(row->world, 3), d.put(row->world, world, false, 3);
    }
    ours::ViewMoves aiming, driving;
    const Mat still = translation(0, 0, 0);
    aiming.set_weapon(still.data(), 2.4f);
    const float at[3] = {120, 20, -35}, placed[3] = {120.1f, 20, -35};
    double move[16];
    std::copy(still.begin(), still.end(), move);
    for (int i = 0; i < 16; ++i) driving.add_camera(at, placed, move);
    uint64_t moved = 0;
    std::printf("moves: a draw of the world asked for the weapon's move: %.1f ns\n", bench(aiming, draws, moved));
    std::printf("moves: a draw of the world asked for a model at the eye: %.1f ns\n", bench(driving, draws, moved));
    return moved != 0;
  }
  Counts counts, vehicle;
  test_weapon(g, rounds, counts);
  CHECK(counts.weapon > counts.draws / 10, "only %llu of %llu draws were the weapon's",
        (unsigned long long)counts.weapon, (unsigned long long)counts.draws);
  Records records;
  bf_test_time = 10'000'000'000;  // a PC's clock is past the places that were never written
  test_at_eye(g, rounds, vehicle, records);
  CHECK(vehicle.at_eye > vehicle.draws / 20 && vehicle.both > 0, "only %llu of %llu draws were at the eye, %llu both",
        (unsigned long long)vehicle.at_eye, (unsigned long long)vehicle.draws, (unsigned long long)vehicle.both);
  std::printf("moves seed %llu: %llu checks, %d failed (%llu draws, %llu of them the weapon's; %llu in a vehicle, %llu "
              "of them models at the eye, %llu the weapon's, %llu both)\n",
              (unsigned long long)seed, (unsigned long long)g_checks, g_failed, (unsigned long long)counts.draws,
              (unsigned long long)counts.weapon, (unsigned long long)vehicle.draws, (unsigned long long)vehicle.at_eye,
              (unsigned long long)vehicle.weapon, (unsigned long long)vehicle.both);
  return g_failed ? 1 : 0;
}
