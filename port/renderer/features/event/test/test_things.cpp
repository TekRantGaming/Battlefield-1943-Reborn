// The things of the event's rounds (event/things.h) against the original's: every vertex float for float.
//
// The original is NativeXRenderer 0.4.8.14's own text (xmas_boss.cpp, MIT), cut out of the source tree by the test's
// CMakeLists.txt when it is built. Rounds of many frames are drawn by lot: things that stay, move, come and go, with waves,
// strips, the tree's sea and storm. After each frame ours must hold the same bytes, and so must a copy that only ever takes
// the ranges that ours says have changed, as the graphics card's buffer does.
//
// It also times both ways on three scenes like those of real rounds.
//
// Usage: bf_event_things_test [rounds]
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../hats.h"
#include "../things.h"

namespace bf::render::event {

// Every other carrier has a soldier drawn near.
bool ChristmasHeadNear(const float at[3], float reach, float top[3], float front[2]) {
  uint32_t bits;
  std::memcpy(&bits, at, 4);
  if ((bits >> 7 & 1) || !(reach > 0.0f)) return false;
  top[0] = at[0] + 0.21f, top[1] = at[1] + 1.71f, top[2] = at[2] - 0.13f;
  front[0] = std::sin(at[2]), front[1] = std::cos(at[2]);
  return true;
}
void ChristmasWantHeads() {}

}  // namespace bf::render::event

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
namespace original {
using bf::render::api::BossScene;
using bf::render::event::ChristmasHeadNear;
using bf::render::event::ChristmasWantHeads;
namespace {
#include "original_things.inc"
}
std::vector<float> tree() { return BuildTree(); }
void world(const BossScene& s, double t, const float eye[3], std::vector<float>& solid, std::vector<float>& effects) {
  BuildWorld(s, t, {eye[0], eye[1], eye[2]}, solid, effects);
}
}  // namespace original
#pragma clang diagnostic pop

namespace {

using bf::render::api::BossScene;
using bf::render::event::Things;
using bf::render::event::ThingVertex;
using bf::render::event::ThingVertices;

int failures = 0;

// The first vertex that differs, or -1.
long differs(const ThingVertices& ours, const std::vector<float>& theirs) {
  if (ours.size() * 12 != theirs.size()) return long(std::min(ours.size(), theirs.size() / 12));
  if (!ours.size() || !std::memcmp(ours.data(), theirs.data(), theirs.size() * 4)) return -1;
  for (size_t i = 0; i < ours.size(); ++i)
    if (std::memcmp(ours.data() + i, theirs.data() + i * 12, 48)) return long(i);
  return -1;
}

struct Lot {
  std::mt19937 random;
  float in(float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); }
  int up_to(int most) { return int(random() % uint32_t(most + 1)); }
  bool one_in(int n) { return random() % uint32_t(n) == 0; }

  BossScene::Thing thing(int kind) {
    BossScene::Thing th;
    th.kind = uint8_t(kind), th.colour = uint8_t(random());
    th.pos[0] = in(-600, 600), th.pos[1] = in(150, 420), th.pos[2] = in(-600, 600);
    th.size = one_in(12) ? 0.0f : kind == BossScene::kPile ? float(up_to(33)) : in(0.1f, 24.0f);
    th.turn = one_in(3) ? in(0, 1) : in(-40, 400);
    th.fwd[0] = in(-1, 1), th.fwd[1] = one_in(6) ? 1.0f : in(-1, 1), th.fwd[2] = in(-1, 1);
    th.amount = one_in(9) ? std::nanf("") : one_in(2) ? 0.0f : in(-0.2f, 1.2f);
    for (float& g : th.ground) g = in(-1.5f, 1.5f);
    return th;
  }
  void around(BossScene& s) {
    s.walls.resize(size_t(one_in(3) ? up_to(2) : 0));
    for (auto& w : s.walls) {
      for (float& x : w.at) x = in(-300, 300);
      w.dir[0] = in(-1, 1), w.dir[1] = in(-1, 1), w.width = in(20, 300), w.height = in(0, 40);
    }
    s.strips.resize(size_t(one_in(3) ? up_to(6) : 0));
    for (auto& st : s.strips) {
      for (float& x : st.from) x = in(-300, 300);
      for (float& x : st.to) x = in(-300, 300);
      st.width = in(0, 3), st.glow = in(0, 4), st.colour = uint8_t(up_to(4));
    }
    s.on = !one_in(8), s.tree = one_in(3), s.stage = uint8_t(1 + up_to(2));
    s.at[0] = in(-100, 100), s.at[1] = in(180, 220), s.at[2] = in(-100, 100);
    s.yaw = in(-4, 4), s.lean[0] = in(-20, 20), s.lean[1] = in(-20, 20), s.squash = in(0, 2), s.scale = in(0.1f, 2);
    s.wake = one_in(2) ? -1.0f : in(0, 60), s.wake_rise = in(0, 1), s.wet = in(-0.2f, 1.2f);
    s.storm = one_in(2) ? 0.0f : in(0, 1.1f), s.storm_radius = in(40, 200);
    for (float& x : s.storm_at) x = in(-100, 400);
    s.bolts.resize(size_t(one_in(2) ? up_to(3) : 0));
    for (auto& b : s.bolts) {
      for (float& x : b.from) x = in(-100, 500);
      for (float& x : b.to) x = in(-100, 300);
      if (one_in(2)) b.to[1] = s.on ? 215.0f : 0.0f;
      b.age = in(0, 1.05f), b.seed = random();
    }
  }
  // The next frame: most things stay, some change one of their numbers, some go, some come.
  void next(BossScene& s) {
    for (auto& th : s.things) {
      if (!one_in(7)) continue;
      const BossScene::Thing other = thing(th.kind);
      switch (up_to(6)) {
        case 0: th.pos[up_to(2)] = other.pos[0]; break;
        case 1: th.size = other.size; break;
        case 2: th.turn = other.turn; break;
        case 3: th.colour = other.colour; break;
        case 4: th.amount = other.amount; break;
        case 5: th.ground[up_to(15)] = other.ground[0]; break;
        default: th = other;
      }
    }
    if (one_in(4) && !s.things.empty()) s.things.erase(s.things.begin() + up_to(int(s.things.size()) - 1));
    if (one_in(4)) s.things.insert(s.things.begin() + up_to(int(s.things.size())), thing(up_to(25)));
    if (one_in(5)) around(s);
  }
};

void check(int rounds) {
  uint64_t frames = 0, vertices = 0, changed = 0;
  for (int round = 0; round < rounds; ++round) {
    Lot lot{std::mt19937(uint32_t(round) * 7919u + 17u)};
    BossScene scene;
    for (int i = lot.up_to(24); i > 0; --i) scene.things.push_back(lot.thing(lot.one_in(2) ? 22 + lot.up_to(3) : lot.up_to(25)));
    lot.around(scene);
    Things things;
    std::vector<ThingVertex> card;
    std::vector<float> solid, effects;
    double now = lot.in(0, 90000);
    for (int frame = 0; frame < 16; ++frame, ++frames, now += lot.in(0.002f, 0.05f)) {
      if (frame) lot.next(scene);
      const float eye[3] = {lot.in(-600, 600), lot.in(150, 420), lot.in(-600, 600)};
      const bool anew = lot.one_in(20);
      things.build(scene, now, eye, anew);
      original::world(scene, now, eye, solid, effects);
      card.resize(std::max(card.size(), things.solid().size()));
      for (const Things::Range& r : things.changed()) {
        std::copy_n(things.solid().data() + r.first, r.count, card.data() + r.first);
        changed += r.count;
      }
      vertices += things.solid().size();
      const long a = differs(things.solid(), solid), b = differs(things.effects(), effects);
      const bool c = things.solid().size() && std::memcmp(card.data(), things.solid().data(), things.solid().size() * 48);
      if (a >= 0 || b >= 0 || c) {
        if (++failures <= 12)
          std::printf("round %d frame %d: vertex %ld of %zu (theirs %zu), effect %ld of %zu (theirs %zu)%s\n", round, frame, a,
                      things.solid().size(), solid.size() / 12, b, things.effects().size(), effects.size() / 12,
                      c ? ", the card's copy is another" : "");
        break;
      }
    }
  }
  std::printf("%llu frames, %llu vertices, %.0f%% of them written again\n", (unsigned long long)frames,
              (unsigned long long)vertices, vertices ? 100.0 * double(changed) / double(vertices) : 0.0);
}

double ms_since(std::chrono::steady_clock::time_point begin) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
}

// `move` makes the scene of a frame. The least of the frames' times counts, and the mean of all.
template <class Move>
void time(const char* name, Move move) {
  BossScene scene;
  Things things;
  std::vector<float> solid, effects;
  double least[2] = {1e9, 1e9}, all[2] = {};
  size_t written = 0;
  constexpr int kFrames = 400;
  for (int frame = 0; frame < kFrames; ++frame) {
    const double now = 5000.0 + frame / 144.0;
    move(scene, frame, now);
    const float eye[3] = {20.0f, 215.0f, 10.0f};
    auto begin = std::chrono::steady_clock::now();
    original::world(scene, now, eye, solid, effects);
    const double theirs = ms_since(begin);
    begin = std::chrono::steady_clock::now();
    things.build(scene, now, eye);
    const double ours = ms_since(begin);
    if (frame < 5) continue;
    least[0] = std::min(least[0], theirs), least[1] = std::min(least[1], ours), all[0] += theirs, all[1] += ours;
    for (const Things::Range& r : things.changed()) written += r.count;
    if (differs(things.solid(), solid) >= 0 || differs(things.effects(), effects) >= 0) ++failures;
  }
  std::printf("%-20s %6zu vertices, %4zu of effects: the original %.3f ms (least %.3f), ours %.3f ms (least %.3f), %zu KB a frame for the card, not %zu\n",
              name, things.solid().size(), things.effects().size(), all[0] / (kFrames - 5), least[0], all[1] / (kFrames - 5),
              least[1], written * 48 / 1024 / (kFrames - 5), solid.size() * 4 / 1024);
}

}  // namespace

int main(int argc, char** argv) {
  const ThingVertices tree = bf::render::event::BuildTree();
  const std::vector<float> theirs = original::tree();
  const long at = differs(tree, theirs);
  std::printf("the boss's tree: %zu vertices, %s\n", tree.size(), at < 0 ? "the same" : "NOT the same");
  failures += at >= 0;
  int rounds = 600;
  for (int i = 1; i < argc; ++i)  // (run.py hands its own options on, which are no number)
    if (std::isdigit(uint8_t(argv[i][0]))) rounds = std::atoi(argv[i]);
  check(rounds);

  // Seven trees with their piles, 24 presents at their sites, one dropped, the golden one, eight carriers, the sleigh.
  time("Present Run", [](BossScene& s, int, double now) {
    Lot lot{std::mt19937(5)};
    s = {}, s.on = true, s.tree = false;
    const auto add = [&](int kind, float size, float turn, int colour) -> BossScene::Thing& {
      BossScene::Thing th = lot.thing(kind);
      th.size = size, th.turn = turn, th.colour = uint8_t(colour), th.amount = 0.0f;
      s.things.push_back(th);
      return s.things.back();
    };
    for (int i = 0; i < 7; ++i) add(BossScene::kFirTree, 9.0f, 1.7f * float(i), i % 3), add(BossScene::kPile, float(10 + 3 * i), 0, i);
    for (int i = 0; i < 24; ++i) add(BossScene::kParcel, 0.8f, 1.3f * float(i), i % 4);
    add(BossScene::kParcel, 0.8f, 3.0f, 2).amount = 0.6f, add(BossScene::kParcel, 1.0f, 4.0f, 4);
    for (int i = 0; i < 8; ++i) add(BossScene::kCarried, float(1 + i % 3), float(i), i == 3 ? 4 : 0).pos[0] += float(std::sin(now));
    add(BossScene::kSleigh, 1.0f, float(now), 0);
  });
  // Forty gifts on their balloons, three depots under their beams, crackers and the sleigh, all in motion.
  time("Santa's Air Raid", [](BossScene& s, int, double now) {
    Lot lot{std::mt19937(6)};
    s = {}, s.on = true, s.tree = false;
    const auto add = [&](int kind, float size, int colour) {
      BossScene::Thing th = lot.thing(kind);
      th.size = size, th.turn = float(now) + float(s.things.size()), th.colour = uint8_t(colour), th.amount = 1.0f;
      th.pos[1] += float(std::sin(now + th.pos[0]));
      s.things.push_back(th);
    };
    for (int i = 0; i < 40; ++i) add(BossScene::kGift, 4.5f, i % 5);
    for (int i = 0; i < 3; ++i) add(BossScene::kDepot, 9.0f, 0), add(BossScene::kBeam, 300.0f, i % 2);
    for (int i = 0; i < 6; ++i) add(BossScene::kCracker, 6.0f, i % 4);
    add(BossScene::kSleigh, 1.0f, 0);
  });
  // The third stage: the storm, the waves, the soaked tree, minions, presents in the air and lightning.
  time("the boss's stage 3", [](BossScene& s, int frame, double now) {
    Lot lot{std::mt19937(7)};
    s = {}, s.on = s.tree = true, s.stage = 3, s.scale = 1.65f, s.at[1] = 215.0f, s.wet = 0.6f, s.wake = 12.0f, s.wake_rise = 1.0f;
    s.storm = 1.0f, s.storm_at[1] = 420.0f, s.storm_radius = 150.0f;
    for (int kind : {0, 1, 2, 3, 4, 14, 14, 15, 16, 17, 18, 18, 18, 19, 19, 19, 19, 19, 20, 20, 21}) {
      BossScene::Thing th = lot.thing(kind);
      th.size = lot.in(1, 8), th.turn = float(std::fmod(now, 1.0)), th.amount = 0.5f;
      s.things.push_back(th);
    }
    s.walls.resize(2);
    for (auto& w : s.walls) w.at[0] = lot.in(-200, 200), w.at[1] = 215.0f, w.at[2] = float(frame);
    s.bolts.resize(1), s.bolts[0].from[1] = 400.0f, s.bolts[0].to[1] = 215.0f, s.bolts[0].seed = 77;
  });
  std::printf("%s, %d failures\n", failures ? "FAILED" : "PASSED", failures);
  return failures ? 1 : 0;
}
