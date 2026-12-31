// What the event draws, without the game: garlands, firs and snowmen, the models, the things of its rounds and the ice,
// each with its real files into a picture of its own.
//
// It shows that every piece draws, and that none of them ends the program or loses the card when the driver refuses what
// is asked of it, as one does whose memory is full: the event comes on for every player at once, also for those with a
// small card.
//
//   bf_event_draws_test [--frames N] [--out FOLDER]     each piece alone and all of them (the pictures go to FOLDER)
//   bf_event_draws_test --refuse N [--frames N]         and N programs, each with a driver that refuses from 2 to 70 of a
//                                                       hundred calls, by dice
//   bf_event_draws_test --time N                        nothing of that: what each piece takes of the card in a street
//                                                       with garlands, the least and the middle of N frames, and the
//                                                       same with one pixel let through, which is what its corners take
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../../bench/stamps.h"
#include "../../weather/test/harness.h"
#include "../../weather/test/refusing.h"
#include "../boss.h"
#include "../decorations.h"
#include "../hats.h"
#include "../ice.h"
#include "../models.h"
#include "../textures.h"

namespace bf::render::event {

// A carrier of a present has no soldier near here (hats.cpp stands on the draw path).
bool ChristmasHeadNear(const float*, float, float*, float*) { return false; }
void ChristmasWantHeads() {}

}  // namespace bf::render::event

namespace {

using namespace bf::render;
using weather::test::expect;
using weather::test::g_recorded;
using weather::test::Gpu;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kWidth = 960, kHeight = 540;
constexpr float kGround = 20.0f;

// ---- A level ----

struct Vec {
  float x, y, z;
};
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec norm(Vec a) {
  const float l = std::sqrt(dot(a, a));
  return {a.x / l, a.y / l, a.z / l};
}

// The camera of a partition, its depth reversed as the game's: 1 at `from` metres, 0 at `to`, or endlessly far away.
struct Range {
  float from = 0.1f, to = 0.0f;
};
void look(event::TerrainFrame::Partition& p, Vec eye, Vec at, uint32_t width = kWidth, uint32_t height = kHeight,
          Range range = {}) {
  const Vec f = norm({at.x - eye.x, at.y - eye.y, at.z - eye.z}), r = norm(cross({0, 1, 0}, f)), u = cross(f, r);
  const float sy = 1.6f, sx = sy * float(height) / float(width);
  const float a = range.to > 0.0f ? -range.from / (range.to - range.from) : 0.0f, b = range.from * (1.0f - a);
  const float rows[4][4] = {{r.x * sx, r.y * sx, r.z * sx, -dot(r, eye) * sx},
                            {u.x * sy, u.y * sy, u.z * sy, -dot(u, eye) * sy},
                            {a * f.x, a * f.y, a * f.z, b - a * dot(f, eye)},
                            {f.x, f.y, f.z, -dot(f, eye)}};
  std::memcpy(p.wvp, rows, sizeof(rows));
  for (float& s : p.ndc_scale) s = 1.0f;
  p.viewport = gfx::Viewport(0.0f, 0.0f, float(width), float(height));
  p.viewport.MinDepth = 0.0f, p.viewport.MaxDepth = 1.0f;
  p.scissor.left = p.scissor.top = 0, p.scissor.right = int32_t(width), p.scissor.bottom = int32_t(height);
}

// Six beach houses in a row and a line of telegraph poles before them.
std::vector<api::NightRoom> rooms() {
  std::vector<api::NightRoom> out;
  for (int i = 0; i < 6; ++i) {
    api::NightRoom r;
    const float x = -50.0f + 20.0f * float(i);
    for (int k = 0; k < 3; ++k) r.to_local[k][k] = 1.0f;
    r.half[0] = 3.0f, r.half[1] = 1.5f, r.half[2] = 3.0f;
    r.centre[0] = x, r.centre[1] = kGround + 1.5f, r.centre[2] = 18.0f;
    r.slope[1] = 0.495f;
    r.building[0] = x, r.building[1] = kGround, r.building[2] = 18.0f;
    out.push_back(r);
  }
  return out;
}
std::vector<api::NightLamp> lamps() {
  std::vector<api::NightLamp> out;
  for (int i = 0; i < 8; ++i)
    for (const float side : {-0.5f, 0.5f}) {
      api::NightLamp l;
      l.position[0] = -70.0f + 20.0f * float(i) + side, l.position[1] = kGround + 6.35f, l.position[2] = 4.0f;
      out.push_back(l);
    }
  return out;
}

// A village street for --time: a pole every 25 m, garlands along it and over it, a dozen houses on either side.
std::vector<api::NightRoom> street_rooms() {
  std::vector<api::NightRoom> out;
  for (int i = 0; i < 24; ++i) {
    api::NightRoom r = rooms()[0];
    r.centre[0] = r.building[0] = i % 2 ? 18.0f : -18.0f;
    r.centre[2] = r.building[2] = -90.0f + 25.0f * float(i / 2);
    out.push_back(r);
  }
  return out;
}
std::vector<api::NightLamp> street_lamps() {
  std::vector<api::NightLamp> out;
  const auto pole = [&](float x, float z) {
    for (const float side : {-0.5f, 0.5f}) {
      api::NightLamp l;
      l.position[0] = x + side, l.position[1] = kGround + 6.35f, l.position[2] = z;
      out.push_back(l);
    }
  };
  for (int i = -4; i < 12; ++i) {
    pole(5.0f, 25.0f * float(i));
    if (i % 2 == 0) pole(-9.0f, 25.0f * float(i) + 8.0f);
  }
  return out;
}

// A round with something of every kind.
api::BossScene round(std::mt19937& dice, bool tree) {
  const auto in = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(dice); };
  api::BossScene s;
  s.on = true, s.tree = tree, s.stage = uint8_t(1 + dice() % 3);
  s.at[1] = kGround, s.at[2] = 60.0f;
  s.lean[0] = in(-5, 5), s.mouth = in(0, 1), s.hurt = in(0, 1), s.wet = in(0, 1), s.shift = in(0, 1), s.flash = in(0, 1);
  s.wake = in(0, 40), s.wake_rise = in(0, 1), s.storm = in(0, 1);
  s.storm_at[1] = kGround + 60.0f, s.storm_at[2] = 60.0f;
  for (int i = 0; i < 52; ++i) {
    api::BossScene::Thing th;
    th.kind = uint8_t(i % 26), th.colour = uint8_t(dice());
    th.pos[0] = in(-40, 40), th.pos[1] = kGround + in(0, 14), th.pos[2] = in(5, 60);
    th.size = th.kind == api::BossScene::kPile ? 12.0f : in(0.5f, 4.0f), th.turn = in(0, 6), th.amount = in(0, 1);
    for (int k = 0; k < 4; ++k) th.ground[k * 5] = 1.0f;
    s.things.push_back(th);
  }
  s.walls.push_back({{0, kGround, 40}, {0, -1}, 90.0f, 12.0f});
  s.strips.push_back({{-30, kGround + 1, 20}, {30, kGround + 1, 30}, 1.0f, 2.0f, 1});
  s.bolts.push_back({{10, kGround + 80, 60}, {5, kGround, 40}, 0.2f, uint32_t(dice())});
  return s;
}

void give_ice(int step) {
  constexpr uint32_t kSize = 64;
  std::vector<uint8_t> field(kSize * kSize * 2);
  for (uint32_t z = 0; z < kSize; ++z)
    for (uint32_t x = 0; x < kSize; ++x) {
      const float d = 24.0f + float(step % 5) - std::hypot(float(x) - 32.0f, float(z) - 32.0f);  // a round floe
      uint8_t* const to = &field[(z * kSize + x) * 2];
      to[0] = uint8_t(std::clamp(128.0f + 8.0f * d * 2.0f, 0.0f, 255.0f)), to[1] = d < 2.0f && x > 32 ? 255 : 0;
    }
  api::SetFrozenIce(field.data(), kSize, kSize, -64.0f, -34.0f, 2.0f, kGround);
}

struct Stage {
  gfx::RefCntAutoPtr<gfx::ITexture> color, depth, heights, map, map_depth;
  bool make(Gpu& gpu, uint32_t width = kWidth, uint32_t height = kHeight) {
    using namespace gfx;
    TextureDesc d;
    d.Name = "the picture", d.Type = RESOURCE_DIM_TEX_2D, d.Width = width, d.Height = height;
    d.Format = TEX_FORMAT_RGBA16_FLOAT, d.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
    gpu.gfx.CreateTexture(d, nullptr, &color);
    d.Name = "its depth", d.Format = TEX_FORMAT_D32_FLOAT_S8X24_UINT, d.BindFlags = BIND_DEPTH_STENCIL;
    gpu.gfx.CreateTexture(d, nullptr, &depth);
    d.Name = "the blocker map", d.Width = d.Height = 256, d.Format = TEX_FORMAT_R8_UNORM, d.BindFlags = BIND_RENDER_TARGET;
    gpu.gfx.CreateTexture(d, nullptr, &map);
    d.Name = "its heights", d.Format = TEX_FORMAT_D32_FLOAT, d.BindFlags = BIND_DEPTH_STENCIL;
    gpu.gfx.CreateTexture(d, nullptr, &map_depth);
    TextureDesc h;
    h.Name = "the ground", h.Type = RESOURCE_DIM_TEX_2D_ARRAY, h.Width = h.Height = 64;
    h.Format = TEX_FORMAT_R16_UNORM, h.BindFlags = BIND_SHADER_RESOURCE, h.Usage = USAGE_IMMUTABLE;
    const std::vector<uint16_t> flat(64 * 64, uint16_t(kGround / 100.0f * 65535.0f));
    const TextureSubResData part{flat.data(), 128};
    const TextureData data{&part, 1};
    gpu.gfx.CreateTexture(h, &data, &heights);
    return color && depth && map && map_depth && heights;
  }
};

enum Piece { kDecorations, kModels, kRound, kRoundEffects, kIce, kPatches, kIceCover, kPieces };
constexpr const char* kNames[kPieces] = {"decorations", "models", "round", "round_effects", "ice", "cleared_snow", "ice_cover"};
constexpr bool on_map(int piece) { return piece == kPatches || piece == kIceCover; }  // (the snow's blocker map, from above)

struct Event {
  event::ChristmasDecorations decorations;
  event::XmasBossDraw boss;
  event::ChristmasIce ice;
  event::Recipes recipes;
  uint64_t drawn[kPieces] = {}, level = 1;
  int models[6] = {};
  bool street = false;  // --time's level

  void begin(Gpu& gpu) {
    const event::Into scene{gfx::TEX_FORMAT_RGBA16_FLOAT, gfx::TEX_FORMAT_D32_FLOAT_S8X24_UINT,
                            uint8_t(gfx::COMPARISON_FUNC_GREATER_EQUAL), 1};
    // As game/event_game.cpp does it: everything's pipelines by threads, before the first frame.
    decorations.Ahead(&gpu.gfx, scene, recipes);
    event::XmasModels().Ahead(&gpu.gfx, scene, recipes);
    boss.Ahead(&gpu.gfx, scene, recipes);
    ice.Ahead(&gpu.gfx, scene, recipes);
    // (The program's workers are the draw path's: here two threads stand in for them, for as long as there is work.)
    using Turn = backend::Pool::Turn;
    backend::Pool& makers = *gpu.device->pool;
    makers.set_workers({[] {}, [](bool) {}});
    gpu.gfx.make_ahead(recipes, recipes.size(), [&gpu](const char* name) { return weather::MakeShader(&gpu.gfx, name); },
                       Turn::kFirst);
    std::thread workers[2];
    for (std::thread& w : workers) w = std::thread([&makers] { while (makers.work(Turn::kFirst)) {} });
    for (std::thread& w : workers) w.join();
    expect(gpu.gfx.ahead_there(true), "the event is not kept waiting for a pipeline");
    makers.end_workers();
    makers.tell(0);  // from here on what a frame makes itself is counted
    event::XmasPhotosAhead(&gpu.gfx);
    event::IcePhotosAhead(&gpu.gfx);
    const char* const names[6] = {"gift_box.glb", "gumdrop.glb", "santa_hat.glb", "santa_sleigh.glb", "reindeer.glb", "red_nose.glb"};
    for (int i = 0; i < 6; ++i) models[i] = event::XmasModels().Find(names[i]);
    const float at[3] = {2.0f, kGround, 6.0f};
    event::ChristmasBlast(at, 5.0f);
  }

  // `only`: that piece alone, kPieces for all of them.
  void draw(Gpu& gpu, gfx::IDeviceContext& c, Stage& to, const event::TerrainFrame& t, uint64_t frame, int only) {
    using namespace gfx;
    ITextureView* const color = to.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    ITextureView* const depth = to.depth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    ITextureView* target = color;
    c.SetRenderTargets(1, &target, depth, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    const float none[4] = {};
    c.ClearRenderTarget(color, none, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    c.ClearDepthStencil(depth, CLEAR_DEPTH_FLAG, 0.0f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    const auto wanted = [&](Piece p) { return only == kPieces || only == p; };
    const std::vector<api::NightRoom> houses = street ? street_rooms() : rooms();
    // (Another level now and then; its garlands are laid out by a thread.)
    if (only == kPieces && !street) level = 1 + frame / 40;
    decorations.Level(&gpu.gfx, houses, level, street ? street_lamps() : lamps());
    if (wanted(kDecorations)) drawn[kDecorations] += decorations.Draw(&gpu.gfx, &c, t, 15.0, 0.2f, 0.0f, color, depth);
    if (wanted(kRound) || wanted(kRoundEffects)) drawn[kRound] += boss.Draw(&gpu.gfx, &c, t, 15.0, 0.6f, 0.0f, color, depth, frame);
    if (wanted(kIce)) {
      const float cascades[3][3][4] = {};
      drawn[kIce] += ice.Draw(&gpu.gfx, &c, t, 15.0, 0.2f, 0.0f, nullptr, cascades, color, depth);
    }
    if (wanted(kModels)) {
      event::ChristmasModels& all = event::XmasModels();
      decorations.AddPresents(all);
      decorations.AddSweets(all, houses, std::vector<uint64_t>(houses.size(), frame), frame);
      for (int i = 0; i < 6; ++i) {
        const float rows[12] = {1, 0, 0, -15.0f + 6.0f * float(i), 0, 1, 0, kGround + 1.0f, 0, 0, 1, 2.0f};
        all.Add(models[i], rows);
      }
      drawn[kModels] += all.Draw(&gpu.gfx, &c, t, 15.0, 0.2f, 0.0f, color, depth);
    }
    if (wanted(kRoundEffects)) drawn[kRoundEffects] += boss.DrawFx(&gpu.gfx, &c, frame, color, depth);
    if (wanted(kPatches) || wanted(kIceCover)) {
      ITextureView* const map = to.map->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
      ITextureView* const high = to.map_depth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
      target = map;
      c.SetRenderTargets(1, &target, high, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      c.ClearRenderTarget(map, none, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      c.ClearDepthStencil(high, CLEAR_DEPTH_FLAG, 0.0f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      const double from_above[16] = {1.0 / 40, 0, 0, 0, 0, 0, 1.0 / 40, 0, 0, 1.0 / 200, 0, 0, 0, 0, 0, 1};
      if (wanted(kPatches)) drawn[kPatches] += decorations.DrawCraters(&gpu.gfx, &c, t, map, high, from_above, 256);
      if (wanted(kIceCover)) drawn[kIceCover] += ice.DrawCover(&gpu.gfx, &c, map, high, from_above, 256);
    }
  }
};

event::TerrainFrame ground(Stage& stage) {
  event::TerrainFrame t;
  t.valid = true;
  t.depth_func = uint8_t(gfx::COMPARISON_FUNC_GREATER_EQUAL);
  t.scale[0] = t.scale[2] = 1024.0f, t.scale[1] = 100.0f;
  t.offset[0] = t.offset[2] = -512.0f;
  t.uv[0] = t.uv[1] = 1.0f;
  t.height_size = 64;
  t.height = stage.heights->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
  t.partition_count = 2;  // the near and the far part of a view, each with all of the depth here
  return t;
}

int time_it(Gpu& gpu, Event& event, features::Stamps& stamps, int rounds) {
  struct Spot {
    const char* name;
    Vec eye, at;
  };
  const Spot spots[5] = {{"down the street", {2.0f, kGround + 1.7f, -8.0f}, {2.0f, kGround + 3.0f, 40.0f}},
                         {"up at a garland", {2.0f, kGround + 1.7f, -8.0f}, {5.5f, kGround + 6.0f, -1.0f}},
                         {"from 60 m away", {-55.0f, kGround + 3.0f, 20.0f}, {0.0f, kGround + 3.0f, 30.0f}},
                         {"the tree, 100 m", {15.0f, kGround + 14.0f, -40.0f}, {0.0f, kGround + 45.0f, 60.0f}},
                         {"the tree, 370 m", {30.0f, kGround + 14.0f, -310.0f}, {0.0f, kGround + 60.0f, 60.0f}}};
  const uint32_t sizes[3][2] = {{853, 480}, {1280, 720}, {1920, 1080}};  // (the first: preset Low in 1280 x 720)
  std::mt19937 dice(24);
  api::BossScene scene = round(dice, true);
  scene.scale = 1.65f;  // (as in the fight, where the nearer deck is 370 m from the tree)
  give_ice(0);
  event.street = true;
  uint64_t frame = 1;
  for (const auto& size : sizes) {
    Stage stage;
    if (!stage.make(gpu, size[0], size[1])) return 1;
    event::TerrainFrame t = ground(stage);
    // The files' threads and the level's, before anything is timed.
    const auto until = Clock::now() + std::chrono::milliseconds(frame == 1 ? 4000 : 100);
    look(t.partitions[0], spots[0].eye, spots[0].at, size[0], size[1]), t.partitions[1] = t.partitions[0];
    for (; Clock::now() < until; ++frame) {
      api::SetBoss(scene);
      if (!gpu.frame([&](gfx::IDeviceContext& c) { event.draw(gpu, c, stage, t, frame, kPieces); })) return 1;
    }
    for (const Spot& at : spots)
      for (int piece = 0; piece < kPatches; ++piece) {
        // The near and the far part of the view, as the game draws it.
        look(t.partitions[0], at.eye, at.at, size[0], size[1], {0.1f, 25.0f});
        look(t.partitions[1], at.eye, at.at, size[0], size[1], {25.0f, 4000.0f});
        t.partitions[0].viewport.MinDepth = 0.5f, t.partitions[1].viewport.MaxDepth = 0.5f;
        const uint64_t corners = event.decorations.drawn_vertices() + event::XmasModels().drawn();
        std::vector<double> took[2], ms;
        for (int part = 0; part < 2; ++part) {
          if (part)
            for (uint32_t p = 0; p < t.partition_count; ++p)
              t.partitions[p].scissor.right = t.partitions[p].scissor.bottom = 1;
          for (int i = -3; i < rounds; ++i, ++frame) {
            api::SetBoss(scene);
            stamps.set_on(true);
            stamps.reset(gpu.pool);
            if (!gpu.frame([&](gfx::IDeviceContext& c) { event.draw(gpu, c, stage, t, frame, piece); })) return 1;
            stamps.read(ms);
            double all = 0.0;
            for (size_t k = 0; k < ms.size(); ++k)
              if (stamps.pieces()[k].kind == features::Stamps::Kind::kPass && stamps.pieces()[k].draws) all += ms[k];
            if (i >= 0) took[part].push_back(all);
          }
          std::sort(took[part].begin(), took[part].end());
        }
        const uint64_t each =
            (event.decorations.drawn_vertices() + event::XmasModels().drawn() - corners) / uint64_t(2 * (rounds + 3));
        std::printf("%4u x %-4u %-15s  %-13s  %.3f (%.3f) ms, its corners %.3f (%.3f)", size[0], size[1], at.name,
                    kNames[piece], took[0].front(), took[0][took[0].size() / 2], took[1].front(), took[1][took[1].size() / 2]);
        if (piece <= kModels) std::printf("  %llu %s", (unsigned long long)each, piece ? "models" : "corners");
        std::printf("\n");
      }
  }
  gpu.device->wait_idle();
  stamps.destroy();
  return 0;
}

// Everything in a program of its own, for the event keeps what it could not make as gone for good.
int play(const weather::test::Options& options, uint32_t seed, int frames, const std::string& out, int time) {
  static Gpu gpu;
  if (!gpu.create(options)) return 2;
  static features::Stamps stamps;
  if (time && !stamps.create(*gpu.device)) {
    std::printf("this card has no time stamps\n");
    return 1;
  }
  static Stage stage;
  if (!stage.make(gpu)) {
    std::printf("FAIL no targets\n");
    return 2;
  }
  gpu.frame([](gfx::IDeviceContext&) {});
  static Event event;
  if (time) {
    event.begin(gpu);
    return time_it(gpu, event, stamps, time);
  }
  weather::test::watch(gpu.device->fn, seed);
  event.begin(gpu);
  event::TerrainFrame t = ground(stage);
  std::mt19937 dice(seed);
  const auto until = Clock::now() + std::chrono::milliseconds(seed ? 1500 : 4000);
  uint64_t frame = 1;
  const auto one = [&](int only) {
    const float a = 0.05f * float(frame);
    for (uint32_t p = 0; p < t.partition_count; ++p)
      look(t.partitions[p], {6.0f * std::sin(a), kGround + 6.0f, -22.0f}, {0.0f, kGround + 4.0f, 20.0f});
    api::SetBoss(round(dice, frame % 90 < 60));
    if (frame % 16 == 1) give_ice(int(frame / 16));
    return gpu.frame([&](gfx::IDeviceContext& c) { event.draw(gpu, c, stage, t, frame, only); });
  };
  // Until the files are read, and as many frames as are asked for.
  bool good = true;
  for (int i = 0; good && (i < frames || Clock::now() < until); ++i, ++frame) good = one(kPieces);
  expect(good, "every submit is taken, and the card is there after it");
  expect(!g_recorded.without, "no draw runs without its things (" + std::to_string(g_recorded.without) + " of " +
                                  std::to_string(g_recorded.draws) + " did)");
  if (!seed) {
    const backend::Pool::Stats made = gpu.device->pool->stats();
    std::printf("pipelines: %u made by the workers, %u found by a frame, %u made in one\n", made.by_workers, made.found, made.here);
    expect(made.found && !made.here, "no frame makes a pipeline itself");
    for (int p = 0; p < kPieces && good; ++p) {
      const uint64_t before = event.drawn[p];
      for (int i = 0; i < 4; ++i, ++frame) one(p);
      expect(event.drawn[p] - before == 4, std::string(kNames[p]) + ": drawn in each of four frames");
      weather::test::Picture picture;
      expect(weather::test::read(gpu, on_map(p) ? stage.map : stage.color, picture), std::string(kNames[p]) + ": its picture");
      uint64_t lit = 0, wrong = 0;
      for (size_t i = 0; i + 3 < picture.texels.size(); i += 4) {
        const float* const v = &picture.texels[i];
        lit += v[0] > 0.0f || v[1] > 0.0f || v[2] > 0.0f;
        wrong += !(std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]));
      }
      std::printf("%-14s %6.2f%% of its picture\n", kNames[p], 100.0 * double(lit) / double(picture.texels.size() / 4));
      expect(lit > 200, std::string(kNames[p]) + ": something is to be seen");
      expect(!wrong, std::string(kNames[p]) + ": every colour is a number");
      if (!out.empty()) weather::test::write_ppm(out + "/" + kNames[p] + ".ppm", picture, on_map(p) ? 1.0f : 0.6f, !on_map(p));
    }
    if (!out.empty()) {
      one(kPieces);
      weather::test::Picture picture;
      if (weather::test::read(gpu, stage.color, picture)) weather::test::write_ppm(out + "/all.ppm", picture, 0.6f, true);
    }
  }
  std::printf("%llu frames, %llu draws, %llu calls refused\n", (unsigned long long)frame, (unsigned long long)g_recorded.draws,
              (unsigned long long)weather::test::g_refused);
  weather::test::g_refuse = 0;
  return gpu.finish();
}

}  // namespace

int main(int argc, char** argv) {
  const weather::test::Options options = weather::test::options(argc, argv);
  uint32_t refuse = 0, seed = 0;
  int frames = 60, time = 0;
  std::string out;
  for (size_t i = 0; i < options.rest.size(); ++i) {
    const std::string& what = options.rest[i];
    const std::string next = i + 1 < options.rest.size() ? options.rest[i + 1] : "";
    if (what == "--refuse") refuse = uint32_t(std::atoi(next.c_str())), ++i;
    else if (what == "--seed") seed = uint32_t(std::atoi(next.c_str())), ++i;
    else if (what == "--frames") frames = std::atoi(next.c_str()), ++i;
    else if (what == "--out") out = next, ++i;
    else if (what == "--time") time = std::max(1, std::atoi(next.c_str())), ++i;
    else return std::printf("unknown: %s\n", what.c_str()), 2;
  }
  int code = play(options, seed, frames, out, time);
  if (!seed) code |= weather::test::with_refusing_drivers(argv[0], refuse, "--frames", std::to_string(frames)) != 0;
  // The files' threads may still be at work: nothing is taken down (the checking layer writes every four seconds).
  if (std::getenv("VK_INSTANCE_LAYERS")) std::this_thread::sleep_for(std::chrono::milliseconds(5000));
  std::fflush(stdout);
  std::_Exit(code);
}
