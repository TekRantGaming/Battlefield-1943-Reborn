// NativeXRenderer - Community Night 1 and Wake Island's show (community_show.h): TekRantGaming and contributors' code
// (3 and 4 Dec 2026), under this project's LICENSE (MIT, Copyright (c) 2026 Gustavo Garcia). Moved here from sky.cpp
// unchanged (layout plan step 7), each part called at its old place in Sky::Fill through WeatherSphere's extension
// points: the palette (Fill's kPalette), the beats' light, the theme's and the show's values (kLightning), the bar's
// bolt (Bolt), the sea's far band in the show's colours (SeaGrey). The shaders get the same constants as before.

#include "community_show.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <type_traits>

#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>  // Disco
#include "community_show_glsl.h"  // the show's GLSL (shaders/community_show.glsl)
#include "sky.h"
#include "sky_block.h"
#include "weathersphere/extension.h"

namespace native_x_renderer {

bool SkyLightningOn();  // sky.cpp: the player's own lightning setting

static_assert(offsetof(::WsSkyConstants, disco) == 7648 && offsetof(::WsSkyConstants, disco_b) == 7664 &&
                  offsetof(::WsSkyConstants, show_a) == 7680 && offsetof(::WsSkyConstants, show_d) == 7728,
              "the show's fields at their places in the sky block's ext_3 slot");

namespace {
float Lerp(float a, float b, float t) { return a + (b - a) * t; }  // (sky.cpp's)
}  // namespace

// Community Night 1 (native_x_renderer.h SetDisco): set by the game's sound thread, read by Fill.
namespace {
std::mutex g_disco_mutex;
Disco g_disco;
}  // namespace
void SetSkyDisco(const Disco& disco) {
  std::lock_guard lock(g_disco_mutex);
  g_disco = disco;
}
static Disco SkyDisco() {
  std::lock_guard lock(g_disco_mutex);
  Disco d = g_disco;
  // The player's own "no lightning" (the storm's flashes off): the colours stay, without the beats' light.
  if (!SkyLightningOn()) d.pulse = d.bolt = 0.0f;
  // (Never a NaN into the sky's constants: one poisons the clouds' march and the exposure.)
  for (float* v : {&d.amount, &d.theme_amount, &d.show_amount, &d.song_time, &d.pulse, &d.bass, &d.high, &d.bolt, d.color, d.color + 1, d.color + 2, d.color2,
                   d.color2 + 1, d.color2 + 2})
    if (!std::isfinite(*v)) *v = 0.0f;
  return d;
}
Disco DiscoNow() { return SkyDisco(); }
// NXR_DISCO_OFF=<bits> (tests): parts of the disco left out, to find one's cost: 1 the palette, 2 the beats' light in
// the clouds, 4 the bars' bolts, 8 the lightning's colour in the shaders.
static int DiscoOff() {
  static const int off = [] {
    const char* v = std::getenv("NXR_DISCO_OFF");
    const int bits = v ? std::atoi(v) : 0;
    if (bits) REXLOG_INFO("[native_x_renderer] sky: NXR_DISCO_OFF {}: the disco without those parts", bits);
    return bits;
  }();
  return off;
}
// A bar's bolt (Disco::bolt): ahead of the eye, within about 35 degrees of the view's middle, 1.6 to 3 km off, each bar
// somewhere else.
static bool DiscoBolt(const Sky::Inputs& in, const Disco& d, float* x, float* z) {
  if (d.amount <= 0.001f || d.bolt <= 0.0f) return false;
  const float ax = in.inverse[0][2], az = in.inverse[2][2];  // the view's middle, flat (as NXR_BOLT's)
  const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
  const float yaw = std::atan2(ax / al, az / al) + (float((d.bar * 5u) % 7u) / 6.0f - 0.5f) * 1.2f;
  const float far = 1600.0f + 1400.0f * float((d.bar * 3u) % 4u) / 3.0f;
  *x = in.eye[0] + std::sin(yaw) * far, *z = in.eye[2] + std::cos(yaw) * far;
  return true;
}

namespace {

class CommunityShow final : public ws::Extension {
 public:
  const char* Name() const override { return "Community Night show"; }
  const char* Credit() const override { return "TekRantGaming and contributors (LICENSE, MIT)"; }
  uint32_t Slots() const override { return 1u << 2; }  // ext_3
  // Wake Island's show (TekRantGaming, 4 Dec 2026; Disco::show): searchlights and laser fans from a ring round the
  // level, a mirror ball turning over its middle, and the ball's spots on the sky and on the world; the first song
  // white and yellow, the second and the storm's in every colour to the beat. Drawn by the fog pass over all else
  // (kFogPS's end): the beams as light in the air (each the glow round its line, nearest the ray, hidden by what is
  // nearer), the ball as a solid. Its values: show_a to show_d (Fill).
  const char* Glsl(const char* point) const override {
    return std::strcmp(point, "sky.fog_ps.functions") == 0 ? ::nxr_glsl::sky::kShowGlsl : nullptr;
  }
  void Fill(ws::FillPoint point, const ws::FillContext& ctx, void* block, size_t size) override {
    if (size != sizeof(SkyConstantBlock) || !ctx.frame) return;
    SkyConstantBlock& k = *static_cast<SkyConstantBlock*>(block);
    const Sky::Inputs& in = *static_cast<const Sky::Inputs*>(ctx.frame);
    if (point == ws::FillPoint::kPalette) Palette(k);
    else if (point == ws::FillPoint::kLightning) Lightning(in, k, ctx.sea, ctx.ground_fog);
  }
  bool Bolt(const ws::FillContext& ctx, float* x, float* z, float* light, uint64_t* seed) override {
    if (!ctx.frame) return false;
    const Sky::Inputs& in = *static_cast<const Sky::Inputs*>(ctx.frame);
    const Disco disco = SkyDisco();
    if (!(!(DiscoOff() & 4) && ctx.lightning && DiscoBolt(in, disco, x, z))) return false;
    // Community Night 1: the bar's bolt, in its colour (the bolt's tint takes the disco's)
    *light = disco.bolt * std::clamp(disco.amount, 0.0f, 1.0f), *seed = 0xD15C0000ull + disco.bar;
    return true;
  }
  // (Community Night 1: the sea's far band in the disco's colours, not greyed under the storm's cover; times 1 at none.)
  float SeaGrey(const void* block, size_t size) const override {
    if (size != sizeof(SkyConstantBlock)) return 1.0f;
    return 1.0f - std::clamp(static_cast<const SkyConstantBlock*>(block)->disco[3], 0.0f, 1.0f);
  }

 private:
  void Palette(SkyConstantBlock& k) {
    // Community Night 1: the sky's palette in the beat's colours (the low sky and the fog the beat's, the top the
    // second), as bright as it was and brighter on the beat. The fog's colour is the distance fog's, the ground fog's
    // (its light is the haze's), the storm's mist's and the clouds' light from below; the palette lights the clouds.
    disco_ = SkyDisco();  // (taken once a fill: the lightning's point below uses the same)
    const Disco& disco = disco_;
    const float disco_on = std::clamp(disco.amount, 0.0f, 1.0f);
    // Community Night 1's Iwo Jima, the neon80s theme (TekRantGaming, 3 Dec 2026: "80s retro Far Cry Blood Dragon kind
    // of mood with the neon colours, you know, the purple ... the fog colour, the ambient colours, like everything"):
    // the night's palette in neon, glowing over a night's own darkness: a hot pink horizon, a purple haze and fog, the
    // sky violet to a deep indigo top, and a pinker moon. The beats' disco (a storm song's) over it.
    const float theme_on = disco.theme == 1 ? std::clamp(disco.theme_amount, 0.0f, 1.0f) : 0.0f;
    if (theme_on > 0.001f) {
      auto neon = [&](float* c, const float* col, float floor, float times) {
        const float l = std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], floor) * times;
        const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
        for (int i = 0; i < 3; ++i) c[i] = Lerp(c[i], col[i] / own * l, theme_on);
      };
      // (Softer and brighter so they do not grey: TekRantGaming on run cn1_t14, "a little too dark and too intense";
      // the fog a quarter toward white, the sky's horizon, middle and top an eighth (run cn1_t16: a quarter made the
      // clear sky a brownish maroon).)
      static constexpr float kHorizon[3] = {1.0f, 0.19f, 0.6f}, kFogNeon[3] = {0.663f, 0.28f, 0.812f},
                             kMidNeon[3] = {0.49f, 0.14f, 0.91f}, kTop[3] = {0.23f, 0.14f, 0.52f},
                             kMoonNeon[3] = {1.0f, 0.65f, 1.0f};
      neon(k.horizon, kHorizon, 0.014f, 2.9f);
      neon(k.fog, kFogNeon, 0.013f, 2.8f);
      neon(k.mid, kMidNeon, 0.010f, 2.4f);
      neon(k.zenith, kTop, 0.005f, 1.9f);
      for (int i = 0; i < 3; ++i) {
        k.moon_color[i] = Lerp(k.moon_color[i], k.moon_color[i] * kMoonNeon[i], theme_on);
        k.moon_light[i] = Lerp(k.moon_light[i], k.moon_light[i] * kMoonNeon[i], theme_on);  // (its light on the clouds)
      }
    }
    if (disco_on > 0.001f && !(DiscoOff() & 1)) {
      // Each colour as bright as the sky there was (a little more, more on the beat): a blue's or a magenta's own
      // darkness made up for by half (by its square root), so they show as strongly as a yellow without a blue's
      // fourteen times (run cn1_t8: the blues and purples a muddy wash).
      // On the neon80s map the beats colour its neon sky, not replace it (run cn1_t13: a cyan beat made the whole sky
      // cyan, a blue one a plain night's navy): the horizon keeps most of its hot pink, the top most of its indigo.
      auto tint = [&](float* c, const float* col, float lift, float themed) {
        const float l = std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], 0.006f) * (1.8f + lift);
        const float own = std::sqrt(std::max(0.2126f * col[0] + 0.7152f * col[1] + 0.0722f * col[2], 0.05f));
        const float w = Lerp(0.95f, themed, theme_on) * disco_on;
        for (int i = 0; i < 3; ++i) c[i] = Lerp(c[i], col[i] / own * l, w);
      };
      float both[3];
      for (int i = 0; i < 3; ++i) both[i] = 0.5f * (disco.color[i] + disco.color2[i]);
      tint(k.fog, disco.color, 3.0f * disco.pulse + 1.0f * disco.bass, 0.6f);
      tint(k.horizon, disco.color, 3.5f * disco.pulse + 1.0f * disco.bass, 0.45f);
      tint(k.mid, both, 2.5f * disco.pulse + 0.5f * disco.bass, 0.6f);
      tint(k.zenith, disco.color2, 2.0f * disco.pulse + 0.5f * disco.high, 0.5f);
    }
  }
  void Lightning(const Sky::Inputs& in, SkyConstantBlock& k, float sea, float ground) {
    const Disco& disco = disco_;
    const float disco_on = std::clamp(disco.amount, 0.0f, 1.0f);
    const float theme_on = disco.theme == 1 ? std::clamp(disco.theme_amount, 0.0f, 1.0f) : 0.0f;
    // Community Night 1: a light in the clouds on each beat, in its colour, each beat in another part of the sky round
    // the eye (the golden angle on, 1.2 to 2.1 km off), unless the storm's own lightning is brighter.
    float disco_x, disco_z;
    if (disco_on > 0.001f && !(DiscoOff() & 4) && DiscoBolt(in, disco, &disco_x, &disco_z) && 0.8f * disco.bolt * disco_on > k.flash[3]) {
      k.flash[0] = disco_x, k.flash[2] = disco_z, k.flash[3] = 0.8f * disco.bolt * disco_on;  // the bar's bolt lights its cloud
    }
    if (disco_on > 0.001f) {
      const float light = (DiscoOff() & 2) ? 0.0f : 0.6f * disco.pulse * disco_on;
      if (light > k.flash[3]) {
        const float angle = float(disco.beat % 1000u) * 2.39996f;
        const float far = 1200.0f + 900.0f * float((disco.beat * 7u) % 5u) / 4.0f;
        k.flash[0] = in.eye[0] + std::sin(angle) * far;
        k.flash[2] = in.eye[2] + std::cos(angle) * far;
        k.flash[3] = light;
      }
      // (On the neon80s map the storm's clouds, the sea and the far scene keep a third of its purple under the beat.)
      static constexpr float kThemePurple[3] = {0.775f, 0.287f, 1.0f};
      for (int i = 0; i < 3; ++i) k.disco[i] = Lerp(disco.color[i], kThemePurple[i], 0.35f * theme_on);
      k.disco[3] = (DiscoOff() & 8) ? 0.0f : disco_on;
      k.disco_b[0] = disco.pulse, k.disco_b[1] = disco.bass, k.disco_b[2] = disco.high;
    }
    // (The neon80s theme without the beats: its clouds' dark, the lightning, the sea and the far scene in its purple.)
    if (theme_on > 0.001f && k.disco[3] < 0.8f * theme_on) {
      static constexpr float kNeonPurple[3] = {0.775f, 0.287f, 1.0f};
      for (int i = 0; i < 3; ++i) k.disco[i] = Lerp(kNeonPurple[i], k.disco[i], k.disco[3] / (0.8f * theme_on));
      k.disco[3] = 0.8f * theme_on;
    }
    // Wake Island's show (Disco::show; kShowGlsl draws it): its look, the level's middle, the beat's colours (each as
    // bright as a white: a blue's darkness made up for). The club's songs (2, 3): the ground in a club's smoke, deeper,
    // everywhere and over higher ground than the ground fog's own, coloured by the shader to the beat.
    {
      const float amount = disco.show ? std::clamp(disco.show_amount, 0.0f, 1.0f) : 0.0f;
      k.show_a[0] = amount > 0.001f ? float(std::min(disco.show, 4u)) : 0.0f;
      // Its clock (TekRantGaming, 4 Dec 2026: the lights "play their animation, then snap back into their position and
      // replay the animation ... better if the animation was a continuous loop"): the song's time moved the lights, so
      // a song played again (the storm's loops) or the next one put every light back where it began. The show's own
      // clock goes on by the song's steps forward and never back: a song from its start carries on from where the
      // lights are.
      static double show_clock = 0.0;
      static float last_song_time = 0.0f;
      if (const float st = std::isfinite(disco.song_time) ? disco.song_time : 0.0f; st != last_song_time) {
        if (const float step = st - last_song_time; step > 0.0f && step < 0.5f) show_clock += step;
        else if (step < -0.5f && amount > 0.001f)
          REXLOG_INFO("[native_x_renderer] sky: Wake Island's show: the song went back from {:.1f} s to {:.1f} s; the "
                      "lights carry on at {:.1f} s of the show's clock", last_song_time, st, show_clock);
        last_song_time = st;
      }
      k.show_a[1] = amount, k.show_a[2] = float(show_clock), k.show_a[3] = disco.pulse;
      k.show_b[0] = in.map_area[0], k.show_b[1] = sea, k.show_b[2] = in.map_area[1], k.show_b[3] = in.map_area[2];
      auto bright = [](float* out, const float* c) {
        const float l = std::sqrt(std::max(0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2], 0.04f));
        for (int i = 0; i < 3; ++i) out[i] = std::min(c[i] / l, 3.0f);
      };
      bright(k.show_c, disco.color), bright(k.show_d, disco.color2);
      k.show_c[3] = disco.bass, k.show_d[3] = float(disco.song_beat);
      // D611: the Christmas show's lights move with the song: its beat as a smooth count (the last beat's number and
      // the share of a beat since it, by the song's clock and the beats' own spacing), so a sway is in step with it.
      {
        static uint32_t beat_seen = 0;
        static float beat_at = 0.0f, period = 0.43f;
        const float st = std::isfinite(disco.song_time) ? disco.song_time : 0.0f;
        if (disco.song_beat != beat_seen) {
          if (disco.song_beat == beat_seen + 1 && st > beat_at)
            if (const float p = st - beat_at; p > 0.25f && p < 1.5f) period = 0.8f * period + 0.2f * p;
          beat_seen = disco.song_beat, beat_at = st;
        }
        if (disco.show == 4) k.show_d[3] = float(beat_seen) + std::clamp((st - beat_at) / period, 0.0f, 0.999f);
      }
      static uint32_t said_show = 0;
      if (amount > 0.001f && disco.show != said_show) {
        said_show = disco.show;
        REXLOG_INFO("[native_x_renderer] sky: Wake Island's show, look {}: the level's middle {:.0f} {:.0f}, its reach {:.0f} m, "
                    "the sea {:.1f}; the eye {:.0f} {:.0f} {:.0f}", disco.show, in.map_area[0], in.map_area[1],
                    in.map_area[2], sea, in.eye[0], in.eye[1], in.eye[2]);
      }
      if ((disco.show == 2 || disco.show == 3) && amount > 0.001f) {
        // (run show2: 0.8 and 1.6 m deep hid the level under a white blanket)
        const float g = std::max(ground, 0.5f * amount);
        const float deep = std::max(std::clamp(in.ground_fog_height, 0.2f, 5.0f), Lerp(0.5f, 1.0f, amount));
        const float sparse = k.surf[3] > 0.5f ? k.surf[2] : 0.72f;
        k.surf[0] = 3.2f * g * g / deep, k.surf[1] = deep;
        k.surf_b[0] = std::max(std::clamp(in.ground_fog_reach, 1.0f, 500.0f), 60.0f * amount);
        k.surf[2] = Lerp(sparse, 0.42f, amount), k.surf[3] = 1.0f;
      }
    }
  }
  Disco disco_{};  // the look this fill (Palette's)
};

}  // namespace

ws::Extension* CommunityShowExtension() {
  static CommunityShow show;
  return &show;
}

}  // namespace native_x_renderer
