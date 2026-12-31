// The matcher of the motion vectors (../moving.h) on frames made here: what stood, what moved and from where, what is
// new, the camera and its cuts. No game and no card.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../moving.h"

using bf::render::features::Mat4d;
using bf::render::features::matrix_registers;
using bf::render::features::MatrixRegisters;
using bf::render::features::temporal::Moving;

namespace {

int g_checks = 0, g_failures = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::printf("FAIL %s\n", what);
}

// A shader of the table with its own world matrix and the camera's at another place, and one with bones.
constexpr uint64_t kWorld = 0x0EDB37095CFE02A4ull, kBones = 0x04E44A3B413DFB9Full;

struct Scene {
  Moving moving;
  float file[1024] = {};
  double eye[3] = {0.0, 0.0, 0.0};
  bool turned = false;
  float near = 0.1f, far = 6000.0f;               // the planes of its slice
  float lens = 1.0f, z_min = 0.0f, z_max = 1.0f;  // how much narrower it looks than the world; its slice of depth

  static void row(float* to, float a, float b, float c, float d) { to[0] = a, to[1] = b, to[2] = c, to[3] = d; }

  // Clip from the world: x to the right, y up, z along the look, depth from 0 at 0.1 m to 1 at 6000 m, as the game's.
  void camera(uint32_t reg) {
    const float n = near, f = far, a = f / (f - n), b = -n * f / (f - n);
    const float s = turned ? -1.0f : 1.0f;
    const float x = float(eye[0]), y = float(eye[1]), z = float(eye[2]);
    row(file + reg * 4, s * lens, 0, 0, -s * lens * x);
    row(file + reg * 4 + 4, 0, 1.9f * lens, 0, -1.9f * lens * y);
    row(file + reg * 4 + 8, 0, 0, a * s, b - a * s * z);
    row(file + reg * 4 + 12, 0, 0, s, -s * z);
  }
  static void place(float* to, float x, float y, float z) {
    row(to, 1, 0, 0, x), row(to + 4, 0, 1, 0, y), row(to + 8, 0, 0, 1, z);
  }

  Moving::Found draw(uint64_t shader, uint64_t mesh, uint32_t bones, const float*& previous) {
    const MatrixRegisters& r = *matrix_registers(shader);
    camera(r.camera);
    uint64_t reads[4] = {};
    const auto read = [&](uint32_t from, uint32_t count) {
      for (uint32_t i = from; i < from + count; ++i) reads[i >> 6] |= 1ull << (i & 63);
    };
    read(r.camera, 4);
    uint64_t groups = 0;
    const auto wrote = [&](uint32_t from, uint32_t count) {
      for (uint32_t g = from / 4; g <= (from + count - 1) / 4; ++g) groups |= 1ull << (63 - g);
    };
    wrote(r.camera, 4);
    if (bones) {
      read(r.bones, 200), wrote(r.bones, bones * 3);
    } else {
      read(r.world, 3), wrote(r.world, 3);
    }
    moving.constants_written(shader, file, groups, true);
    Moving::Draw d;
    d.mesh = mesh, d.vertex_hash = shader, d.file = file, d.float_bitmap = reads;
    d.z_min = z_min, d.z_max = z_max;
    return moving.look(d, previous);
  }
  Moving::Found thing(uint64_t mesh, float x, float y, float z, const float*& previous) {
    place(file + matrix_registers(kWorld)->world * 4, x, y, z);
    return draw(kWorld, mesh, 0, previous);
  }
  Moving::Found thing(uint64_t mesh, float x, float y, float z) {
    const float* previous = nullptr;
    return thing(mesh, x, y, z, previous);
  }
};

void things() {
  Scene s;
  using F = Moving::Found;
  expect(s.thing(1, 5, 0, 20) == F::kNew, "the first frame knows nothing");
  s.thing(2, 1, 0, 30), s.thing(2, 1, 0, 33);
  s.moving.end_frame();
  // The camera goes on: what stands stands, whatever the camera does.
  s.eye[2] = 0.4;
  expect(s.thing(1, 5, 0, 20) == F::kStill, "it stood while the camera moved");
  const float* was = nullptr;
  expect(s.thing(2, 1, 0, 30.5f, was) == F::kMoved && was, "the first of two moved");
  // What it was: the world matrix of last frame and last frame's camera, packed in the order of the registers.
  const MatrixRegisters& r = *matrix_registers(kWorld);
  const uint32_t world = r.world < r.camera ? 0 : 4, camera = r.world < r.camera ? 3 : 0;
  expect(was && was[4 * (world + 2) + 3] == 30.0f, "its place in the last frame");
  expect(was && std::abs(was[4 * (camera + 3) + 3]) < 1e-6f, "with the last frame's camera");
  expect(s.thing(2, 1, 0, 33.5f, was) == F::kMoved && was && was[4 * (world + 2) + 3] == 33.0f,
         "the second goes to the second");
  expect(s.thing(2, 1, 0, 80) == F::kNew, "a third of the mesh, far from both, is new");
  s.moving.end_frame();
  expect(s.thing(1, 5.00005f, 0, 20) == F::kStill && s.moving.stats().trembled == 1, "a rounding is no motion");
  expect(s.thing(3, 5, 0, 20) == F::kNew, "another mesh at the place of the first is new");
}

void bones() {
  Scene s;
  using F = Moving::Found;
  const uint32_t first = matrix_registers(kBones)->bones;
  float* const at = s.file + first * 4;
  const auto pose = [&](uint32_t count, float x) {
    for (uint32_t i = 0; i < count; ++i) Scene::place(at + i * 12, x + float(i), 0, 25);
  };
  const float* was = nullptr;
  pose(12, 0);
  s.draw(kBones, 7, 12, was);
  pose(4, 3);
  s.draw(kBones, 8, 4, was);
  s.moving.end_frame();
  // The other way round: behind the four bones of the second now lie other bones of the first.
  pose(4, 3);
  expect(s.draw(kBones, 8, 4, was) == F::kStill, "it stands, whatever lies behind its bones");
  pose(12, 0.25f);
  expect(s.draw(kBones, 7, 12, was) == F::kMoved, "a bone moved");
  const uint32_t before = matrix_registers(kBones)->camera < first ? 4 : 0;
  expect(was && was[4 * before + 3] == 0.0f && was[4 * (before + 33) + 3] == 11.0f,
         "the first and the last bone's places");
  expect(was && was[4 * (before + 36) + 3] == at[4 * 36 + 3], "behind them lies what lies there now");
}

void cuts() {
  Scene s;
  Mat4d m;
  s.thing(1, 0, 0, 20);
  expect(!s.moving.camera(m), "no camera of the last frame");
  s.moving.end_frame();
  s.eye[0] = 1.0;
  s.thing(1, 0, 0, 20);
  expect(s.moving.camera(m) && !s.moving.cut(), "the camera moved by a metre");
  // A point 10 m before the eye: 1 m to the left now, straight ahead before.
  const double w = 10.0, clip[4] = {-1.0, 0.0, (w - 0.1) * 6000.0 / 5999.9, w};
  double x = 0.0, last_w = 0.0;
  for (int i = 0; i < 4; ++i) x += m[i] * clip[i], last_w += m[12 + i] * clip[i];
  expect(std::abs(x) < 1e-3 && std::abs(last_w - w) < 1e-2, "where a point of the picture was");
  s.moving.end_frame();
  s.eye[0] = 40.0;
  s.thing(1, 0, 0, 20);
  expect(s.moving.cut() && !s.moving.camera(m), "39 m within a frame are a cut");
  s.moving.end_frame();
  s.turned = true;
  s.thing(1, 0, 0, 20);
  expect(s.moving.cut(), "a look behind within a frame is one too");
  s.moving.forget();
  s.thing(1, 0, 0, 20);
  expect(!s.moving.camera(m), "forgotten");
}

// Between 7.5 m and 21 m the game draws with planes that make another matrix. What moves there has last frame's camera.
void middle_slice() {
  Scene s;
  const float* was = nullptr;
  const auto frame = [&](float x) {
    s.near = 0.1f, s.far = 6000.0f, s.z_max = 0.0f;
    s.thing(3, 0, 0, 50);
    s.near = 7.5f, s.far = 21.34f, s.z_max = 0.0047f;
    return s.thing(4, x, 0, 12, was);
  };
  frame(0.0f);
  s.moving.end_frame();
  s.eye[0] = 0.5;
  const bool moved = frame(0.25f) == Moving::Found::kMoved && was;
  const MatrixRegisters& r = *matrix_registers(kWorld);
  const float* const m = was + 4 * (r.world < r.camera ? 3 : 0);
  expect(moved && m[0] == 1.0f && m[3] == 0.0f && std::abs(m[5] - 1.9f) < 1e-6f && m[14] == 1.0f && m[12] == 0.0f,
         "last frame's camera lies as this one's");
}

// A row of posts: the view turns, and the next one comes in beside those that stand.
void posts() {
  Scene s;
  using F = Moving::Found;
  s.thing(5, 0, 0, 20), s.thing(5, 2, 0, 20);
  s.moving.end_frame();
  const float* was = nullptr;
  expect(s.thing(5, 4, 0, 20, was) == F::kMoved, "the next post looks as if one of the others had moved");
  const uint32_t which = s.moving.was();
  expect(!s.moving.stands(which), "as long as that one was not seen");
  s.thing(5, 0, 0, 20), s.thing(5, 2, 0, 20);
  expect(s.moving.stands(which), "but that one stands: the post is new");
  s.moving.end_frame();
  expect(s.thing(5, 0.5f, 0, 20, was) == F::kMoved && !s.moving.stands(s.moving.was()), "one that moved, moved");
}

// A mesh without bones in a shader for bones: colours lie at the bones' registers, others in every frame.
void no_bones() {
  Scene s;
  using F = Moving::Found;
  float* const at = s.file + matrix_registers(kBones)->bones * 4;
  const float* was = nullptr;
  std::fill(at, at + 24, 1.0f);
  const F first = s.draw(kBones, 9, 2, was);
  s.moving.end_frame();
  std::fill(at, at + 24, 0.5f);
  expect(first == F::kNothing && s.draw(kBones, 9, 2, was) == F::kNothing, "colours are no bones");
  // The first bone hidden, the second in its place.
  std::fill(at, at + 12, 0.0f), Scene::place(at + 12, 3, 0, 25);
  expect(s.draw(kBones, 9, 2, was) != F::kNothing, "a hidden bone and a real one are bones");
}

// On foot the held weapon's draw is the first of the view, with a narrower lens. The world's camera is not that one.
void weapon_first() {
  Scene s;
  Mat4d m;
  const float* was = nullptr;
  const auto frame = [&](float x) {
    s.lens = 1.94f, s.z_min = 1.0f, s.z_max = 0.0134f;
    s.thing(1, 0, 0, 1);
    s.lens = 1.0f;
    s.thing(2, 0, 0, 5);
    s.z_min = 0.0047f, s.z_max = 0.0f;
    s.thing(3, 0, 0, 50);
    return s.thing(4, x, 0, 60, was);
  };
  frame(0.0f);
  s.moving.end_frame();
  s.eye[0] = 1.0;
  const bool moved = frame(0.5f) == Moving::Found::kMoved && was;
  expect(s.moving.camera(m) && std::abs(m[0] - 1.0) < 1e-6 && std::abs(s.moving.world().projection.py - 1.9f) < 1e-3f,
         "the world's camera is the slice's that reaches farthest");
  const MatrixRegisters& r = *matrix_registers(kWorld);
  expect(moved && std::abs(was[4 * (r.world < r.camera ? 3 : 0)] - 1.0f) < 1e-6f, "and so is what moved drawn with it");
}

// A slow motion near the eye is one, and what stood does not jump to where another of its mesh comes into view.
void slow_and_new() {
  Scene s;
  using F = Moving::Found;
  const auto frame = [&](float x) {
    const F near = s.thing(1, x, 0, 1), far = s.thing(2, x, 0, 40);
    s.thing(3, 0, 0, 30);
    s.moving.end_frame();
    return std::pair(near, far);
  };
  frame(0.0f);
  const auto slow = frame(0.00005f);
  expect(slow.first == F::kMoved, "0.00005 m at 1 m is a motion");
  expect(slow.second == F::kStill, "and none at 40 m");
  expect(s.thing(3, 4, 0, 30) == F::kNew, "what stood is not the one that came into view 4 m beside it");
  expect(s.thing(3, 0.2f, 0, 30) == F::kMoved, "it may begin to move");
}

// Not all draws of the farthest slice have the same planes: the world's are those of the most.
void slices() {
  Scene s;
  const auto draws = [&](uint64_t mesh, float near, float from, int count) {
    s.near = near, s.z_min = from, s.z_max = 0.0f;
    for (int i = 0; i < count; ++i) s.thing(mesh, float(i), 0, 50);
  };
  draws(1, 21.34f, 0.0046927752f, 3);
  draws(2, 21.35f, 0.0046694279f, 1);
  expect(s.moving.world().z_min == 0.0046927752f, "the first is the world's while no other has more draws");
  draws(2, 21.35f, 0.0046694279f, 5);
  expect(s.moving.world().known && s.moving.world().z_min == 0.0046694279f, "that of the most draws");
  s.near = 0.1f, s.z_min = 1.0f, s.z_max = 0.0133f;
  for (int i = 0; i < 20; ++i) s.thing(3, float(i), 0, 3);
  expect(s.moving.world().z_min == 0.0046694279f, "never a nearer slice");
}

}  // namespace

int main() {
  things();
  bones();
  cuts();
  weapon_first();
  slow_and_new();
  slices();
  middle_slice();
  posts();
  no_bones();
  std::printf("test_moving: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
