// The night's pass where lamps alone change the picture (features/night, Night::Apply): it draws and copies only where a
// lamp reaches, and that must give the same picture as the whole of it drawn, to the bit. Random lamps, some of them
// without colour as a level's are by day, over a random picture and a small random scene, in several sizes; then the
// Christmas event's bulbs over a street.
//
// It also prints a number made of all the pictures: the same number before and after a change of the pass's program says
// that the change kept every bit.
//
// With --time N it does nothing of that: it prints what the pass takes of the card over a street with the Christmas
// event's bulbs, the least and the middle of N rounds. With --refuse N neither: N programs run the pass, with the effects'
// own light in every second picture, each with a driver that refuses 2 to 70 of a hundred calls (refusing.h).
//
// Usage: bf_weather_lamps_test [--no-validation] [--device N] [--time N] [--refuse N]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#include "../../bench/stamps.h"
#include "../../night/night.h"
#include "harness.h"
#include "refusing.h"

using namespace bf::render;
using namespace bf::render::gfx;
using namespace bf::render::weather;
using namespace bf::render::weather::test;

namespace {

using Image = bf::render::weather::test::Picture;  // the weather has a Picture of its own

struct View {
  float axis[3][3];  // right, up, forward
  float eye[3], sx, sy;
};

RefCntAutoPtr<ITexture> made(Gpu& g, const char* name, uint32_t w, uint32_t h, TEXTURE_FORMAT format, const void* texels,
                             uint32_t bytes, bool target = false) {
  TextureDesc d;
  d.Name = name, d.Type = RESOURCE_DIM_TEX_2D, d.Width = w, d.Height = h, d.Format = format;
  d.BindFlags = target ? BIND_SHADER_RESOURCE | BIND_RENDER_TARGET : BIND_SHADER_RESOURCE;
  TextureSubResData sub(texels, uint64_t(w) * bytes);
  TextureData data(&sub, 1);
  RefCntAutoPtr<ITexture> out;
  g.gfx.CreateTexture(d, &data, &out);
  expect(out != nullptr, "a texture is made");
  return out;
}

// 0.1 over the distance along the view: the ground, a few balls, and nothing (0) in the sky.
std::vector<float> depths(const View& v, uint32_t w, uint32_t h, std::mt19937& random) {
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  float balls[6][4];
  for (auto& b : balls) {
    const float ahead = 5.0f + 50.0f * any(random), side = (any(random) - 0.5f) * ahead;
    for (int i = 0; i < 3; ++i) b[i] = v.eye[i] + v.axis[2][i] * ahead + v.axis[0][i] * side;
    b[3] = 0.5f + 3.0f * any(random);
  }
  std::vector<float> out(size_t(w) * h, 0.0f);
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const float nx = 2.0f * (float(x) + 0.5f) / float(w) - 1.0f, ny = 1.0f - 2.0f * (float(y) + 0.5f) / float(h);
      float ray[3];  // for one metre along the view
      for (int i = 0; i < 3; ++i) ray[i] = v.axis[0][i] * nx / v.sx + v.axis[1][i] * ny / v.sy + v.axis[2][i];
      float nearest = ray[1] < -1e-4f ? -v.eye[1] / ray[1] : 1e9f;
      const float a = ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2];
      for (const auto& b : balls) {
        const float o[3] = {v.eye[0] - b[0], v.eye[1] - b[1], v.eye[2] - b[2]};
        const float half = ray[0] * o[0] + ray[1] * o[1] + ray[2] * o[2];
        const float root = half * half - a * (o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - b[3] * b[3]);
        if (root > 0.0f && (-half - std::sqrt(root)) / a > 0.2f) nearest = std::min(nearest, (-half - std::sqrt(root)) / a);
      }
      if (nearest < 4000.0f) out[size_t(y) * w + x] = 0.1f / nearest;
    }
  return out;
}

// The air of NightSettings with the event's bulbs by day: it scatters alike at every height (../../event/game/event_game.cpp).
constexpr float kBulbsAir[7] = {0.0f, 500.0f, 0.0f, 8.4f, 0.0f, 0.015f, 0.25f};

struct Lamps {
  std::vector<NightLight> lights;
  std::vector<NightSprite> shown;
};
Lamps lamps(const View& v, uint32_t count, bool beam, std::mt19937& random) {
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  Lamps out;
  for (uint32_t i = 0; i < count; ++i) {
    NightLight l;
    const float ahead = -8.0f + 70.0f * any(random), side = (any(random) - 0.5f) * 1.6f * (std::fabs(ahead) + 4.0f);
    for (int k = 0; k < 3; ++k) l.position[k] = v.eye[k] + v.axis[2][k] * ahead + v.axis[0][k] * side;
    l.position[1] = 0.3f + 7.0f * any(random);
    const bool without = any(random) < 0.3f;
    for (float& c : l.color) c = without ? 0.0f : 8.0f * any(random) * any(random);
    l.range = 3.0f + 9.0f * any(random);
    if (any(random) < 0.2f) l.direction[1] = -1.0f, l.cos_outer = 0.4f, l.cos_inner = 0.8f;
    if (beam && i == count / 2) {
      l.direction[0] = 0.6f, l.direction[2] = 0.8f, l.range = 400.0f, l.cos_outer = 0.99f, l.cos_inner = 0.995f;
      for (float& c : l.color) c = 40.0f;
    }
    out.lights.push_back(l);
    float at[3] = {};
    for (int r = 0; r < 3; ++r)
      for (int k = 0; k < 3; ++k) at[r] += v.axis[r][k] * (l.position[k] - v.eye[k]);
    if (!(at[2] > 0.2f) || out.shown.size() >= Night::kMaxSprites) continue;
    NightSprite s;
    s.uv[0] = 0.5f + 0.5f * at[0] * v.sx / at[2], s.uv[1] = 0.5f - 0.5f * at[1] * v.sy / at[2];
    s.radius[0] = std::max(0.36f * v.sx / at[2], 0.003f), s.radius[1] = std::max(0.36f * v.sy / at[2], 0.005f);
    s.depth = 0.1f / at[2];
    for (int k = 0; k < 3; ++k) s.color[k] = l.color[k] * 0.35f, s.world[k] = l.position[k];
    s.bulb = 0.06f;
    out.shown.push_back(s);
  }
  return out;
}

View facing(float yaw, float pitch) {
  View v{};
  v.axis[2][0] = std::sin(yaw) * std::cos(pitch), v.axis[2][1] = std::sin(pitch), v.axis[2][2] = std::cos(yaw) * std::cos(pitch);
  v.axis[0][0] = std::cos(yaw), v.axis[0][2] = -std::sin(yaw);
  for (int i = 0; i < 3; ++i) {
    const int a = (i + 1) % 3, b = (i + 2) % 3;
    v.axis[1][i] = v.axis[2][a] * v.axis[0][b] - v.axis[2][b] * v.axis[0][a];
  }
  return v;
}

NightFrame frame(const View& v, ITexture* depth, const Lamps& have) {
  NightFrame f;
  f.world = depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  f.camera = true;
  f.to_ndc[0] = 2.0f, f.to_ndc[1] = -2.0f, f.to_ndc[2] = -1.0f, f.to_ndc[3] = 1.0f;
  for (int r = 0; r < 3; ++r) {
    f.inverse[r][0] = v.axis[0][r] / v.sx, f.inverse[r][1] = v.axis[1][r] / v.sy, f.inverse[r][2] = v.axis[2][r];
    f.eye[r] = v.eye[r];
    f.inverse_t[0] -= v.sx * v.axis[0][r] * v.eye[r], f.inverse_t[1] -= v.sy * v.axis[1][r] * v.eye[r];
    f.inverse_t[2] -= v.axis[2][r] * v.eye[r];
  }
  f.lights = have.lights.data(), f.light_count = uint32_t(have.lights.size());
  f.sprites = have.shown.data(), f.sprite_count = uint32_t(have.shown.size());
  return f;
}

// The bulbs of the Christmas event in a street (../../event/decorations.cpp): garlands from pole to pole, 6.85 m up, a
// bulb every 1.5 m; the nearest that the view can show, as the game's frame gives them (../game/night_view.cpp).
Lamps street(const View& v) {
  constexpr float kColours[4][3] = {{1.0f, 0.10f, 0.07f}, {1.0f, 0.70f, 0.16f}, {0.18f, 0.38f, 1.0f}, {0.12f, 1.0f, 0.22f}};
  struct Bulb {
    float at[3], away;
    int colour;
  };
  std::vector<Bulb> bulbs;
  const auto garland = [&](float x0, float z0, float x1, float z1) {
    const float length = std::hypot(x1 - x0, z1 - z0);
    const int count = int(length / 1.5f);
    for (int i = 1; i < count; ++i) {
      const float s = float(i) / float(count);
      Bulb b{{x0 + (x1 - x0) * s, 6.73f - 0.24f * length * s * (1.0f - s), z0 + (z1 - z0) * s}, 0.0f, int(bulbs.size() % 4)};
      b.away = std::hypot(b.at[0] - v.eye[0], b.at[1] - v.eye[1], b.at[2] - v.eye[2]);
      bulbs.push_back(b);
    }
  };
  for (int i = -4; i < 8; ++i) {
    garland(5.0f, 25.0f * float(i), 5.0f, 25.0f * float(i + 1));  // along the street, and some over it
    if (i % 2 == 0) garland(5.0f, 25.0f * float(i), -9.0f, 25.0f * float(i) + 8.0f);
  }
  std::sort(bulbs.begin(), bulbs.end(), [](const Bulb& a, const Bulb& b) { return a.away < b.away; });
  Lamps out;
  for (const Bulb& b : bulbs) {
    float at[3] = {};
    for (int r = 0; r < 3; ++r)
      for (int k = 0; k < 3; ++k) at[r] += v.axis[r][k] * (b.at[k] - v.eye[k]);
    const float side_x = at[2] / v.sx, side_y = at[2] / v.sy;
    if (at[2] < -10.0f || std::fabs(at[0]) > side_x + 14.0f || std::fabs(at[1]) > side_y + 14.0f) continue;
    if (out.lights.size() < Night::kMaxLights) {
      NightLight l;
      for (int k = 0; k < 3; ++k) l.position[k] = b.at[k], l.color[k] = 6.0f * 0.7f * kColours[b.colour][k];
      l.range = 10.0f;
      out.lights.push_back(l);
    }
    if (!(at[2] > 0.05f) || std::fabs(at[0]) > side_x || std::fabs(at[1]) > side_y || out.shown.size() >= Night::kMaxSprites) continue;
    NightSprite s;
    s.uv[0] = 0.5f + 0.5f * at[0] * v.sx / at[2], s.uv[1] = 0.5f - 0.5f * at[1] * v.sy / at[2];
    s.radius[0] = std::max(0.18f * v.sx / at[2], 0.003f), s.radius[1] = std::max(0.18f * v.sy / at[2], 0.0055f);
    s.depth = 0.1f / at[2], s.bulb = 0.06f;
    for (int k = 0; k < 3; ++k) s.color[k] = 6.0f * 0.7f * 0.35f * kColours[b.colour][k], s.world[k] = b.at[k];
    out.shown.push_back(s);
  }
  return out;
}

int time_it(Gpu& g, int rounds) {
  features::Stamps stamps;
  if (!stamps.create(*g.device)) {
    std::printf("this card has no time stamps\n");
    return 1;
  }
  std::mt19937 random(24);
  struct Spot {
    const char* name;
    float eye[3], yaw, pitch;
  };
  const Spot spots[3] = {{"down the street", {2.0f, 1.7f, -8.0f}, 0.0f, 0.06f},
                         {"up at a garland", {2.0f, 1.7f, -8.0f}, 0.5f, 0.55f},
                         {"from 60 m away", {-55.0f, 3.0f, 20.0f}, 1.4f, 0.0f}};
  const uint32_t sizes[2][2] = {{1280, 720}, {1920, 1080}};
  for (const auto& size : sizes)
    for (const Spot& at : spots) {
      const uint32_t w = size[0], h = size[1];
      View v = facing(at.yaw, at.pitch);
      std::memcpy(v.eye, at.eye, sizeof(v.eye));
      v.sx = 1.05f, v.sy = v.sx * float(w) / float(h);
      std::vector<uint32_t> texels(size_t(w) * h);
      for (uint32_t& t : texels) t = random();
      const std::vector<float> depth = depths(v, w, h, random);
      const auto depth_texture = made(g, "the scene's depth", w, h, TEX_FORMAT_R32_FLOAT, depth.data(), 4);
      const auto picture = made(g, "the picture", w, h, TEX_FORMAT_RGB10A2_UNORM, texels.data(), 4, true);
      const Lamps have = street(v);
      const NightFrame f = frame(v, depth_texture, have);
      NightSettings s;
      s.glow = 0.0f, s.flare = 0.0f;
      std::memcpy(s.air, kBulbsAir, sizeof(s.air));
      Night night;
      std::vector<std::vector<double>> pieces;
      std::vector<features::Stamps::Piece> names;
      std::vector<double> ms;
      for (int round = -3; round < rounds; ++round) {
        stamps.set_on(true);
        stamps.reset(g.pool);
        g.frame([&](IDeviceContext& c) {
          night.Apply(&g.gfx, &c, picture, picture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), f, s);
        });
        stamps.read(ms);
        if (round < 0) continue;
        names = stamps.pieces();
        pieces.resize(ms.size());
        for (size_t i = 0; i < ms.size(); ++i) pieces[i].push_back(ms[i]);
      }
      std::printf("%4u x %-4u %s, %zu lights, %zu glows:", w, h, at.name, have.lights.size(), have.shown.size());
      for (size_t i = 0; i < pieces.size(); ++i) {
        std::sort(pieces[i].begin(), pieces[i].end());
        if (names[i].kind != features::Stamps::Kind::kPass && names[i].kind != features::Stamps::Kind::kCopy) continue;
        std::printf("  %s %.3f (%.3f)", names[i].what.c_str(), pieces[i].front(), pieces[i][pieces[i].size() / 2]);
      }
      std::printf("  ms\n");
      if (g.device->lost()) break;
    }
  g.device->wait_idle();
  stamps.destroy();
  return 0;
}

// The pass with a driver whose memory is full: every player's picture goes through it while the event is on, also on a
// small card. It may leave the picture as it was, to the bit, and never draws without its things.
void refuse_it(Gpu& g, uint32_t seed) {
  watch(g.device->fn, seed);
  const uint32_t part = g_refuse;
  g_refuse = 0;  // (what the test itself makes is there)
  std::mt19937 random(seed);
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  Night night;
  int lit = 0, left = 0;
  for (int turn = 0; turn < 32 && !g.device->lost(); ++turn) {
    if (turn % 16 == 0) night.Release();
    const uint32_t w = turn % 8 < 4 ? 640 : 333, h = turn % 8 < 4 ? 360 : 187;
    View v = facing(6.2831853f * any(random), -0.3f + 0.5f * any(random));
    v.eye[0] = 5.0f * any(random), v.eye[1] = 1.7f, v.eye[2] = 60.0f * any(random);
    v.sx = 1.05f, v.sy = v.sx * float(w) / float(h);
    std::vector<uint32_t> texels(size_t(w) * h);
    for (uint32_t& t : texels) t = random();
    const std::vector<float> depth = depths(v, w, h, random);
    const auto depth_texture = made(g, "the scene's depth", w, h, TEX_FORMAT_R32_FLOAT, depth.data(), 4);
    const auto picture = made(g, "the picture", w, h, TEX_FORMAT_RGBA8_UNORM, texels.data(), 4, true);
    const auto effects = made(g, "the effects' layer", w, h, TEX_FORMAT_RGBA8_UNORM, texels.data(), 4);
    const auto less = made(g, "the layer less another", w, h, TEX_FORMAT_RGBA8_UNORM, texels.data(), 4, true);
    Image before, after;
    expect(read(g, picture, before), "the picture is read before the pass");
    const Lamps have = turn % 4 < 2 ? street(v) : lamps(v, 40, false, random);
    NightFrame f = frame(v, depth_texture, have);
    NightSettings s;
    std::memcpy(s.air, kBulbsAir, sizeof(s.air));
    if (turn & 1) f.glow = effects->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    else s.glow = 0.0f, s.flare = 0.0f;
    bool changed = false;
    g_refuse = part;
    const bool good = g.frame([&](IDeviceContext& c) {
      if (turn & 1) {
        night.Subtract(&g.gfx, &c, f.glow, picture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE),
                       less->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET));
      }
      changed = night.Apply(&g.gfx, &c, picture, picture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), f, s);
    });
    g_refuse = 0;
    expect(good, "every submit is taken, and the card is there after it");
    if (!good || !read(g, picture, after)) break;
    ++(changed ? lit : left);
    const Difference same = compare(before, after, 15, 0.0f);
    expect(changed || !same.over, "a picture that the pass leaves is as it was, but " + std::to_string(same.over) + " texels differ");
  }
  std::printf("%d pictures lit, %d left as they were, %llu calls refused, %llu draws\n", lit, left,
              (unsigned long long)g_refused, (unsigned long long)g_recorded.draws);
  expect(!g_recorded.without, "no draw runs without its things (" + std::to_string(g_recorded.without) + " did)");
}

uint64_t folded(uint64_t so_far, const Image& p) {
  for (float f : p.texels) {
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    so_far = (so_far ^ bits) * 1099511628211ull;
  }
  return so_far;
}

}  // namespace

int main(int argc, char** argv) {
  const Options o = options(argc, argv);
  const auto asked = [&](const char* name) {
    for (size_t i = 0; i + 1 < o.rest.size(); ++i)
      if (o.rest[i] == name) return std::max(1, std::atoi(o.rest[i + 1].c_str()));
    return 0;
  };
  if (const int programs = asked("--refuse")) return with_refusing_drivers(argv[0], uint32_t(programs)) != 0;
  Gpu g;
  if (!g.create(o)) return 2;
  if (const int rounds = asked("--time")) return time_it(g, rounds);
  if (const int seed = asked("--seed")) return refuse_it(g, uint32_t(seed)), g.finish();
  std::mt19937 random(1943);
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  const uint32_t sizes[4][2] = {{1280, 720}, {1279, 719}, {333, 187}, {960, 540}};
  uint64_t all = 14695981039346656037ull;
  double drawn = 0.0, changed = 0.0;
  uint32_t scenes = 0;
  for (int turn = 0; turn < 144; ++turn) {
    const bool bulbs = turn >= 96;  // the last ones: the Christmas event's street by day
    const uint32_t w = sizes[turn % 4][0], h = sizes[turn % 4][1];
    const float yaw = 6.2831853f * any(random), pitch = -0.5f + 0.7f * any(random);
    View v = facing(yaw, pitch);
    v.eye[0] = 300.0f * any(random), v.eye[1] = 1.7f + 10.0f * any(random), v.eye[2] = -200.0f * any(random);
    v.sx = 0.9f + any(random), v.sy = v.sx * float(w) / float(h);
    if (bulbs) v.eye[0] = 5.0f + 0.06f * (v.eye[0] - 150.0f), v.eye[2] *= -0.5f;

    const bool ten = turn % 6 == 5;
    std::vector<uint32_t> texels(size_t(w) * h);
    for (uint32_t& t : texels) t = random();
    const std::vector<float> depth = depths(v, w, h, random);
    const auto depth_texture = made(g, "the scene's depth", w, h, TEX_FORMAT_R32_FLOAT, depth.data(), 4);
    const Lamps have = bulbs ? street(v) : lamps(v, 1 + uint32_t(std::pow(any(random), 3.0f) * 90.0f), turn % 12 == 11, random);

    NightSettings s;
    s.glow = 0.0f, s.flare = 0.0f;
    const float air[7] = {0.0011f, 500.0f, 0.012f, 12.0f, 0.0f, 0.002f, 0.5f};
    if (bulbs) std::memcpy(s.air, kBulbsAir, sizeof(s.air));
    else if (turn % 3 != 2) std::memcpy(s.air, air, sizeof(air));
    const NightFrame f = frame(v, depth_texture, have);

    Image pictures[3];
    size_t areas = 0;
    for (int part = 0; part < 2; ++part) {
      Night night;
      s.whole = part == 0;
      const auto picture = made(g, "the picture", w, h, ten ? TEX_FORMAT_RGB10A2_UNORM : TEX_FORMAT_RGBA8_UNORM, texels.data(), 4, true);
      if (part == 0) expect(read(g, picture, pictures[2]), "the picture is read before the pass");
      const uint64_t draws = g.gfx.stats.draws;
      g.frame([&](IDeviceContext& c) {
        night.Apply(&g.gfx, &c, picture, picture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), f, s);
      });
      areas = size_t(g.gfx.stats.draws - draws);
      expect(read(g, picture, pictures[part]), "the picture is read");
      if (part == 1)
        for (const Rect& r : night.areas()) drawn += double(r.right - r.left) * double(r.bottom - r.top) / (double(w) * h);
    }
    const Difference same = compare(pictures[0], pictures[1], 15, 0.0f), lit = compare(pictures[2], pictures[0], 15, 0.0f);
    char what[200];
    std::snprintf(what, sizeof(what), "turn %d, %u x %u, %zu lights, %zu draws: %llu texels differ, the worst by %g at %u, %u", turn, w, h,
                  have.lights.size(), areas, (unsigned long long)same.over, same.worst, same.worst_x, same.worst_y);
    expect(!same.over, what);
    changed += double(lit.over) / double(lit.texels), ++scenes;
    all = folded(all, pictures[0]);
  }
  std::printf("%u scenes: the lamps change %.1f%% of the picture, the pass draws %.1f%% of it; all pictures: %016llx\n", scenes,
              100.0 * changed / scenes, 100.0 * drawn / scenes, (unsigned long long)all);
  return g.finish();
}
