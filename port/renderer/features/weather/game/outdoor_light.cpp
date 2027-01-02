// See outdoor_light.h. The rules are NativeXRenderer 0.4.8.12's, D672 0.4.8.14's (draw.cpp; MIT, Copyright (c) 2026
// Gustavo Garcia).
#include "outdoor_light.h"

#include "sea_gleam.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "../../../draw/src/ground_shaders.h"
#include "../../../draw/src/session.h"
#include "../../../shaders/variants.h"
#include "../../api/api.h"
#include "../../game/frame.h"
#include "../../../device/src/state.h"
#include "../../sky/game_sky.h"
#include "../common.h"

namespace bf::render::weather {

namespace {

constexpr double kPi = 3.14159265358979;

// The vertex shaders of the effects, each of one of the eight pixel shaders (water_effects.cpp). They light the effect by
// 26 constants from here on: the eleventh to the thirteenth are the sun's colour, the sky's and the ground's, the sixteenth
// 0.4 of the last two together and the seventeenth 0.4 of the first.
constexpr uint32_t kEffectBlock = 188;
// The range in which everything one can see through fades with its distance (the game's transparentStartAndEndAndClamp): from, to, at most.
// In an effect it is the eighteenth of the block. In glass, flags and propellers it stands somewhere in front of their bones.
constexpr uint32_t kEffectRange = kEffectBlock + 17, kFirstRange = 12, kLastRange = 24;
constexpr uint64_t kEffectVertex[] = {0xF3BAC8EC053EE2F2ull, 0x350BB0DF8269D5B8ull, 0x49A32D2C43224C5Bull, 0x5275B8B9C418E55Full,
                                      0x3C832F451FBC0A46ull, 0x5E6FB2355E6FB28Bull, 0xFF4576BEA585F029ull, 0x74C2EE64938F7712ull};

float luminance(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// How much of the game's painted reflection of the sky is left at the hour.
float reflection_left(const float* painted) { return std::max(0.0f, luminance(painted)); }

// A basis whose first axis points at a light.
void light_basis(double azimuth, double elevation, double out[3][3]) {
  const double ce = std::cos(elevation), se = std::sin(elevation), ca = std::cos(azimuth), sa = std::sin(azimuth);
  const double f[3] = {ce * sa, se, ce * ca}, r[3] = {ca, 0.0, -sa}, u[3] = {-se * sa, ce, -se * ca};
  for (int i = 0; i < 3; ++i) out[i][0] = f[i], out[i][1] = r[i], out[i][2] = u[i];
}

bool invert(const double a[3][3], double inv[3][3]) {
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                     a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (std::abs(det) < 1e-30) return false;
  inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
  inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
  inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
  inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
  inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
  inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
  inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
  inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
  inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
  return true;
}

bool angles(const double d[3], double& azimuth, double& elevation) {
  const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (length < 1e-12) return false;
  elevation = std::asin(std::clamp(d[1] / length, -1.0, 1.0));
  azimuth = std::atan2(d[0], d[2]);
  return true;
}

bool reads(const bf_shaders::ShaderAnalysis& analysis, uint32_t reg) {
  return reg < 255 && (analysis.float_bitmap[reg / 64] >> (reg % 64) & 1);
}

// The game's pass into its shadow map: a depth target of its own size.
bool is_shadow_pass(const bf::device::State& state) {
  return state.view.window_scissor.value[1] == 0x04000400 && (state.targets.surface_info.value & 0x3FFF) == 0x410 &&
         state.targets.info.value[0] == 0;
}

// The time of one in 256, without what looking at the clock takes.
template <class Work>
void time_it(uint64_t& times, double& ns, Work&& work) {
  using Time = std::chrono::steady_clock;
  const Time::time_point nothing = Time::now(), start = Time::now();
  work();
  ns += std::max(0.0, std::chrono::duration<double, std::nano>((Time::now() - start) - (start - nothing)).count());
  ++times;
}

}  // namespace

uint8_t OutdoorLightHook::what_of(uint64_t ps) {
  uint8_t what = kNothing;
  if (features::is_glass_shader(ps)) what |= kGlass;
  if (features::is_sea_shader(ps)) what |= kSea;
  if (GameSky::paints_sky(ps)) what |= kPaintedSky;
  switch (ps) {
    case 0x0F79C07341B8A6DAull:
    case 0x2787E655836200FEull:
    case 0x56764E04420DC7EFull:
    case 0x66C95D39154FF344ull:
    case 0x92E4718A17BA7DE8ull:
    case 0xCB44050787464809ull:
    case 0xDE60E17F72CE8181ull:
    case 0xE20CB2628975A77Dull:
      what |= kFlash | kEffect;
      break;
    case 0x1AA831CDF5B75782ull:
    case 0xCECF4C44CCC81788ull:
      what |= kFlash;
      break;
    case 0xEE301688055DFECBull:
    case 0x3206097F1E8CC042ull:
      what |= kFoam;
      break;
    default:
      break;
  }
  return what;
}

OutdoorLightHook::Known& OutdoorLightHook::known(uint64_t hash, uint32_t stage, const bf_shaders::ShaderAnalysis& analysis) {
  // Its own place or one of the three after it: with one place each, two shaders of a frame that share it would be looked
  // up again at every draw.
  const size_t home = size_t(hash ^ (hash >> 32)) % kKnown;
  size_t at = home;
  for (size_t i = 0; i < 4; ++i) {
    const size_t place = (home + i) % kKnown;
    const uint64_t there = known_[stage][place].hash;
    if (there == hash) return known_[stage][place];
    if (!there) {
      at = place;
      break;
    }
  }
  Known& k = known_[stage][at];
  k = Known();
  k.hash = hash;
  k.row = light_constants(hash, stage != 0);
  if (stage) k.what = what_of(hash), k.ground = draw::ground_kind(hash);
  if (stage) k.effect = WaterEffects::shader(hash);
  k.lights_effects = !stage && std::find(std::begin(kEffectVertex), std::end(kEffectVertex), hash) != std::end(kEffectVertex);
  if (k.row) {
    for (const uint32_t reg : {k.row->key, k.row->specular, k.row->top, k.row->bottom, k.row->direction}) {
      k.lit |= reads(analysis, reg);
    }
  }
  return k;
}

void OutdoorLightHook::set(const OutdoorLight& light, const Switches& switches, float sea_level, bool listen) {
  light_ = light;
  switches_ = switches;
  relief_[0].kind = relief_[1].kind = 0;
  if (std::isfinite(sea_level)) sea_level_ = sea_level;
  wanted_ = light.on || listen || switches.flash_level > 0 || switches.own_sky;
  latch_turn();
}

bool OutdoorLightHook::world_camera(float eye[3], uint64_t* frame) const {
  if (!world_camera_valid_) return false;
  std::memcpy(eye, world_camera_, sizeof(world_camera_));
  if (frame) *frame = world_camera_frame_;
  return true;
}

// The frame's turn of the game's shadows from its own light to the sky's sun or moon.
void OutdoorLightHook::latch_turn() {
  turn_.on = false;
  turn_.direction[3] = 0.0f;
  const OutdoorLight& light = light_;
  const double game_light[3] = {game_light_[0], game_light_[1], game_light_[2]};
  double light_az = 0.0, light_el = 0.0;
  const bool have_light = game_light_valid_ && angles(game_light, light_az, light_el);
  api::SunSource source;
  source.valid = light.on && light.turn && have_light && switches_.sun_source;
  if (source.valid) {
    source.light_elevation = light_el, source.light_azimuth = light_az;
    source.sun_azimuth = light.azimuth, source.sun_elevation = light.elevation, source.steep = light.steep;
  }
  api::set_sun_source(source);
  if (!light.on || !light.turn) return;

  const double across = std::cos(light.elevation);
  const float direction[3] = {float(across * std::sin(light.azimuth)), float(std::sin(light.elevation)),
                              float(across * std::cos(light.azimuth))};
  const auto take_direction = [&] {
    for (int i = 0; i < 3; ++i) turn_.direction[i] = direction[i];
    turn_.direction[3] = 1.0f;
  };
  // The game itself draws its shadows from the sun's place (N05): nothing to turn.
  if (api::sun_source_fed()) {
    take_direction();
    return;
  }
  if (!seen_valid_ || !have_light) return;

  double clip[3][3][4];
  for (int i = 0; i < 3; ++i) {
    for (int c = 0; c < 4; ++c) {
      clip[i][0][c] = 2.0 * seen_shadow_[i][0][c];
      clip[i][1][c] = -2.0 * seen_shadow_[i][1][c];
      clip[i][2][c] = seen_shadow_[i][2][c];
    }
  }
  const double* x = clip[0][0];
  const double* y = clip[0][1];
  double from[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
  if (from[1] < 0.0) from[0] = -from[0], from[1] = -from[1], from[2] = -from[2];
  double shadow_az, shadow_el;
  if (!angles(from, shadow_az, shadow_el)) return;
  double turn_az = std::remainder(double(light.azimuth) - light_az, 2.0 * kPi);
  double turn_el = double(light.elevation) - light_el;
  // D218: high over the ground the shadows keep the game's way, since what is turned leaves the cascades.
  float ground = 0.0f;
  const bool sea_known = !std::isnan(sea_level_);
  const bool ground_known = sea_known && api::CameraGround(seen_camera_[0], seen_camera_[2], &ground);
  if (sea_known) {
    const float floor_height = ground_known ? std::max(sea_level_, ground) : sea_level_;
    const double t = std::clamp((double(seen_camera_[1] - floor_height) - 60.0) / 90.0, 0.0, 1.0);
    const double keep = 1.0 - t * t * (3.0 - 2.0 * t);
    turn_az *= keep, turn_el *= keep;
  }
  take_direction();
  if (std::abs(turn_az) < 0.002 && std::abs(turn_el) < 0.002) return;

  double new_el = std::clamp(shadow_el + turn_el, 40.0 * kPi / 180.0, 75.0 * kPi / 180.0);
  new_el += (80.0 * kPi / 180.0 - new_el) * std::clamp(double(light.steep), 0.0, 1.0);
  double game_basis[3][3], new_basis[3][3], rotation[3][3];
  light_basis(shadow_az, shadow_el, game_basis);
  light_basis(shadow_az + turn_az, new_el, new_basis);
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      rotation[r][c] =
          game_basis[r][0] * new_basis[c][0] + game_basis[r][1] * new_basis[c][1] + game_basis[r][2] * new_basis[c][2];
    }
  }
  const double d[3] = {0.5, -0.5, 1.0};
  // The turn's pivot: the camera's depth in the cascade, toward the ground's under a camera 20 m and more above it.
  const float floor_height = std::max(ground, sea_level_);
  const float up = seen_camera_[1] - floor_height;
  const float to_ground = std::clamp((up - 20.0f) / 20.0f, 0.0f, 1.0f);
  const float pivot_height = std::min(floor_height + 1.0f, seen_camera_[1]);
  const bool use_ground = ground_known && to_ground > 0.0f;
  for (int i = 0; i < 3; ++i) {
    double a[3][3], inv[3][3], ar[3][3], g[3][3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) a[r][c] = clip[i][r][c];
    }
    if (!invert(a, inv)) return;
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        ar[r][c] = a[r][0] * rotation[0][c] + a[r][1] * rotation[1][c] + a[r][2] * rotation[2][c];
      }
    }
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) g[r][c] = ar[r][0] * inv[0][c] + ar[r][1] * inv[1][c] + ar[r][2] * inv[2][c];
    }
    double depth = clip[i][2][0] * seen_camera_[0] + clip[i][2][1] * seen_camera_[1] +
                   clip[i][2][2] * seen_camera_[2] + clip[i][2][3];
    if (use_ground && std::abs(inv[1][2]) > 1e-9) {
      const double t0 = clip[i][0][3], t1 = clip[i][1][3], t2 = clip[i][2][3];
      const double at = t2 + (double(pivot_height) + inv[1][0] * t0 + inv[1][1] * t1) / inv[1][2];
      if (std::isfinite(at)) depth += (at - depth) * double(to_ground);
    }
    // The turned casters use half of the map's depth, so that none leaves it.
    for (int c = 0; c < 3; ++c) g[2][c] *= 0.5;
    for (int r = 0; r < 3; ++r) {
      const double move = (r == 2 ? 0.5 : 0.0) - g[r][2] * depth;
      for (int c = 0; c < 3; ++c) {
        turn_.caster[i][r][c] = float(g[r][c]);
        turn_.receiver[i][r][c] = float(g[r][c] * d[r] / d[c]);
        turn_.inverse[i][r][c] = float(inv[r][c]);
      }
      turn_.caster[i][r][3] = float(move);
      turn_.receiver[i][r][3] = float(move * d[r]);
    }
  }
  turn_.on = true;
}

// Three rows of a transform from c`reg` on, `by` times them.
void OutdoorLightHook::turn_rows(draw::DrawConstants& c, uint32_t reg, const float by[3][4]) const {
  const float* rows = c.registers + size_t(reg) * 4;
  for (uint32_t r = 0; r < 3; ++r) {
    float* const out = c.at(reg + r);  // null when the shader does not read it
    if (!out) continue;
    for (int k = 0; k < 4; ++k) out[k] = by[r][0] * rows[k] + by[r][1] * rows[4 + k] + by[r][2] * rows[8 + k];
    out[3] += by[r][3];
  }
}

// D241 to D244: the ground's shaders light their bumps by the sun's direction alone. Under a high sun they look flat,
// so their light comes from lower, as bright on level ground as before.
void OutdoorLightHook::ground_relief(draw::DrawConstants& c, const LightConstants& row, float v[4], uint8_t kind) const {
  if (!kind) return;
  // A frame has hundreds of such draws under one light.
  Relief& relief = relief_[kind & 1];
  const float asked[7] = {v[0], v[1], v[2], game_light_[0], game_light_[1], game_light_[2], game_light_valid_ ? 1.0f : 0.0f};
  if (relief.kind != kind || std::memcmp(relief.asked, asked, sizeof(asked))) {
    std::memcpy(relief.asked, asked, sizeof(asked));
    std::memcpy(relief.v, v, sizeof(relief.v));
    relief.kind = kind, relief.on = lower_light(kind, relief.v, relief.more);
  }
  if (!relief.on) return;
  std::memcpy(v, relief.v, sizeof(relief.v));
  float* const key = c.at(row.key);
  key[0] *= relief.more, key[1] *= relief.more, key[2] *= relief.more;
}

// The direction `v` from lower, and by how much more it shines then. False: it stays.
bool OutdoorLightHook::lower_light(uint8_t kind, float v[3], float& more) const {
  constexpr float kDegree = 0.0174532925f;
  const float up = std::clamp(v[1], -1.0f, 1.0f), across = std::sqrt(v[0] * v[0] + v[2] * v[2]);
  float cap = 35.0f * kDegree;
  if (game_light_valid_) {
    cap = std::clamp(std::asin(std::clamp(game_light_[1], -1.0f, 1.0f)), 25.0f * kDegree, 50.0f * kDegree);
  }
  const float elevation = std::asin(up);
  const float strength = std::clamp(switches_.ground_relief_strength, 0.0f, 1.0f);
  if (switches_.ground_relief_game_sun && game_light_valid_ && elevation > cap) {
    const float w = std::clamp((elevation - cap) / (15.0f * kDegree), 0.0f, 1.0f) *
                    std::clamp(kind == 2 ? switches_.ground_relief_game_sun_weight : switches_.ground_relief_terrain_weight,
                               0.0f, 1.0f);
    const float* g = game_light_;
    const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    if (gl > 1e-4f && g[1] / gl > 0.05f) {
      float d[3];
      for (int i = 0; i < 3; ++i) d[i] = v[i] + (g[i] / gl - v[i]) * w;
      const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      if (dl > 1e-4f && d[1] / dl > 0.05f) {
        for (int i = 0; i < 3; ++i) v[i] = d[i] / dl;
        more = up / v[1];
        return true;
      }
    }
  } else if (elevation > cap && across > 1e-4f && strength > 0.0f) {
    const float lit = elevation - strength * (elevation - cap);
    v[0] = v[0] / across * std::cos(lit), v[1] = std::sin(lit), v[2] = v[2] / across * std::cos(lit);
    more = up / std::sin(lit);
    return true;
  }
  return false;
}

bool OutdoorLightHook::changes_constants(const draw::DrawHookInfo& info, uint32_t stage, uint64_t hash) {
  // After a yes of any hook all are asked again, right before `constants`.
  if (change_.kinds && change_.stage == stage && change_.hash == hash) return true;
  if (++counts_.asked & 255) {
    change_ = look(info, stage, hash);
  } else {
    time_it(asking_.times, asking_.ns, [&] { change_ = look(info, stage, hash); });
  }
  change_.stage = stage, change_.hash = hash;
  return change_.kinds != Change::kNothingToDo;
}

int OutdoorLightHook::cascade_of(const float* rows) const {
  int best = -1;
  float best_error = 0.05f;
  for (int i = 0; i < 3; ++i) {
    float w[3][3], scale = 0.0f, error = 0.0f;
    for (int r = 0; r < 3; ++r) {
      for (int col = 0; col < 3; ++col) {
        w[r][col] = turn_.inverse[i][r][0] * rows[col] + turn_.inverse[i][r][1] * rows[4 + col] +
                    turn_.inverse[i][r][2] * rows[8 + col];
        scale += w[r][col] * w[r][col];
      }
    }
    scale /= 3.0f;
    if (scale < 1e-12f) continue;
    for (int r = 0; r < 3; ++r) {
      for (int col = r; col < 3; ++col) {
        const float dot = (w[r][0] * w[col][0] + w[r][1] * w[col][1] + w[r][2] * w[col][2]) / scale;
        error = std::max(error, std::abs(dot - (r == col ? 1.0f : 0.0f)));
      }
    }
    if (error < best_error) best_error = error, best = i;
  }
  return best;
}

uint8_t OutdoorLightHook::own_of(uint8_t what, const draw::DrawHookInfo& info, bool& before_sky) const {
  const uint32_t blend = info.call->state->blend.target0.value, source = blend & 0x1F, destination = (blend >> 8) & 0x1F;
  const bool adds = destination == 1;
  // D672: our sky is about three times as bright as the game's, and smoke made white against that one was lost
  // against ours. Not into a target of the output's size: the boats' wakes (D311) share E20CB2628975A77D.
  before_sky = switches_.own_sky && !(info.classes & features::kClassOutputSized);
  if (light_.on && (what & kGlass)) return kGlass;
  if (light_.on && light_.game_sky && (what & kPaintedSky)) return kPaintedSky;
  if ((what & kFlash) && switches_.flash_level > 0 && adds) return kFlash;
  // An effect that adds its light, or covers what is behind it, keeps its colour.
  if ((light_.on || before_sky) && (what & kEffect)) return adds || (source == 1 && destination == 0) ? kNothing : kEffect;
  return light_.on && (what & kFoam) ? kFoam : kNothing;
}

// Whether an effect's own sun and sky take what the clouds leave of them (effect_light.h): smoke and dust, and with them the
// foam in the same draw.
bool OutdoorLightHook::smoke_takes(const draw::DrawHookInfo& info, const WaterEffects::Shader* effect) {
  bool before_sky = false;
  if (!effect || !light_.effect_smoke || own_of(what_of(effect->hash), info, before_sky) != kEffect) return false;
  ++counts_.smoke;
  return true;
}

// As long as the pipeline with that shader is not there, the draw is the game's own.
void OutdoorLightHook::choose(const draw::DrawHookInfo& info, draw::DrawChoice& choice) {
  foam_in_ = nullptr;
  if (!info.call || !info.call->state || !choice.pixel || choice.pixel->variant) return;
  const WaterEffects::Shader* const effect = WaterEffects::shader(info.call->pixel_hash);
  const WaterEffects::Picture* const picture = effect ? water_.picture_of(*effect, info.fetch) : nullptr;
  if (!picture) return;
  const float* const registers = reinterpret_cast<const float*>(info.call->state->sent.constants.data());
  bool before_sky = false;
  if (!WaterEffects::has_water(*picture, registers + 4 * WaterEffects::kEmitters)) return;
  if (own_of(what_of(effect->hash), info, before_sky) != kEffect) return;
  draw::HostDraws& draws = session_.draws();
  draw::Pipelines* const pipelines = draws.pipelines();
  bool known = false;
  const draw::Pipelines::Shader* made = pipelines->variant(*choice.pixel, draw::kVariantWater, &known);
  if (!known) {
    const std::vector<uint32_t> words = draws.words(*choice.pixel);
    const std::vector<uint32_t> changed = bf_shaders::MakeWaterPixelShader(words.data(), words.size(), effect->place);
    std::string error;
    made = pipelines->add_variant(*choice.pixel, draw::kVariantWater, changed.data(), changed.size(), &error);
    if (!made) warn("sea: the foam of pixel shader {:016X} keeps the game's light: {}", effect->hash, error);
  }
  if (!made) return;
  choice.pixel = made;
  foam_in_ = picture;
}

OutdoorLightHook::Change OutdoorLightHook::look(const draw::DrawHookInfo& info, uint32_t stage, uint64_t hash) {
  Change out;
  const bf_shaders::ShaderAnalysis* const analysis = stage ? info.pixel_analysis : info.vertex_analysis;
  if (!info.call || !info.call->state || !analysis) return out;
  const bf::device::State& state = *info.call->state;
  // The stage's 256 vec4 as the game set them.
  const float* const registers =
      reinterpret_cast<const float*>(state.sent.constants.data()) + size_t(stage) * 4 * bf::device::kShaderConstants;
  const auto used = [&](uint32_t reg) { return reads(*analysis, reg); };
  const auto given = [&](uint32_t reg) { return registers + size_t(reg) * 4; };
  Known& k = known(hash, stage, *analysis);
  out.shader = &k;

  if (!stage) {
    draw_shadow_valid_ = false;
    if (turn_.on && used(0) && used(1) && used(2) && is_shadow_pass(state)) {
      const int cascade = cascade_of(given(0));
      if (cascade >= 0) {
        out.kinds = Change::kCaster, out.cascade = uint8_t(cascade);
        ++counts_.casters;
      } else {
        ++counts_.casters_unknown;
      }
      return out;
    }
    if (light_.fog_a_metre > 0.0f && (state.blend.target0.value & 0x1FFF) != 1) {
      // The numbers are the map's, the same in every program: the effects, which no map is without, tell them.
      if (k.lights_effects) std::memcpy(range_, given(kEffectRange), sizeof(range_)), out.range = kEffectRange;
      for (uint32_t reg = kFirstRange; !out.range && reg <= kLastRange; ++reg) {
        if (range_[1] > 0.0f && used(reg) && !std::memcmp(given(reg), range_, sizeof(range_))) out.range = uint8_t(reg);
      }
      if (out.range) out.kinds |= Change::kInFog;
    }
    if (k.lights_effects && info.call->pixel_loaded && smoke_takes(info, WaterEffects::shader(info.call->pixel_hash))) {
      const uint32_t at = kEffectBlock + 10;
      out.kinds |= Change::kEffectLight;
      out.effect = {uint8_t(at), uint8_t(at + 1), uint8_t(at + 2), uint8_t(at + 5), uint8_t(at + 6)};
    }
  } else if (k.what && used(0)) {
    out.own = own_of(k.what, info, out.before_sky);
    if (!out.own && (k.what & kEffect)) return out;
    if (out.own) {
      out.kinds = Change::kOwn;
      if (out.own == kEffect && foam_in_) out.kinds |= Change::kWaterLight;
      if (out.own == kEffect && smoke_takes(info, k.effect)) {
        // Three of the eight light their bumps themselves: they have the vertex shader's three colours again.
        const float* const light = registers - 4 * bf::device::kShaderConstants + 4 * (kEffectBlock + 10);
        uint8_t* const at[3] = {&out.effect.key, &out.effect.top, &out.effect.bottom};
        for (uint32_t reg = 4; reg < 12; ++reg) {
          for (uint32_t i = 0; i < 3; ++i) {
            if (*at[i] == 255 && used(reg) && !std::memcmp(given(reg), light + 4 * i, 12)) {
              *at[i] = uint8_t(reg);
              break;
            }
          }
        }
        if (out.effect.key < 255 || out.effect.top < 255 || out.effect.bottom < 255) out.kinds |= Change::kEffectLight;
      }
      counts_.effects += out.own == kEffect;
      return out;
    }
  }

  const LightConstants* const row = k.row;
  // D218: a receiver the table does not list has the same transforms somewhere in its constants.
  if (!stage && turn_.on && !(row && row->shadow < 245)) {
    if (k.receiver == 255 && k.tries < 200 && frame_shadow_frame_ == frame_) {
      ++k.tries;
      for (uint32_t block = 0; block < 4 && k.receiver == 255; ++block) {
        for (uint64_t left = analysis->float_bitmap[block]; left; left &= left - 1) {
          const uint32_t q = 64 * block + uint32_t(std::countr_zero(left));
          if (q + 10 >= 255) break;
          bool all = true;
          for (uint32_t i = 0; i < 3 && all; ++i) {
            for (uint32_t r = 0; r < 3 && all; ++r) {
              all = used(q + 4 * i + r) && !std::memcmp(given(q + 4 * i + r), frame_shadow_[i][r], 16);
            }
          }
          if (all) {
            k.receiver = uint8_t(q);
            ++counts_.found_receivers;
            break;
          }
        }
      }
    }
    if (k.receiver != 255 && used(k.receiver) && used(k.receiver + 8u)) {
      out.kinds |= Change::kReceiver, out.receiver = k.receiver;
      ++counts_.receivers;
    }
  }
  if (!row) return out;

  if (stage && used(row->direction)) {
    std::memcpy(game_light_, given(row->direction), sizeof(game_light_));
    game_light_valid_ = true;
  }
  if (stage && used(row->camera)) {
    const float* eye = given(row->camera);
    const float far = std::abs(eye[0]) + std::abs(eye[1]) + std::abs(eye[2]);
    if (far > 1.0f && std::isfinite(far)) {
      std::memcpy(world_camera_, eye, sizeof(world_camera_));
      world_camera_frame_ = frame_, world_camera_valid_ = true;
    }
    if (draw_shadow_valid_) {
      std::memcpy(seen_camera_, eye, sizeof(seen_camera_));
      std::memcpy(seen_shadow_, draw_shadow_, sizeof(seen_shadow_));
      seen_valid_ = true;
    }
  }
  if (!stage && row->shadow < 245 && used(row->shadow) && used(row->shadow + 4u) && used(row->shadow + 8u)) {
    for (uint32_t i = 0; i < 3; ++i) std::memcpy(draw_shadow_[i], given(row->shadow + 4 * i), sizeof(draw_shadow_[i]));
    draw_shadow_valid_ = true;
    std::memcpy(frame_shadow_, draw_shadow_, sizeof(frame_shadow_));
    frame_shadow_frame_ = frame_;
    if (turn_.on) {
      out.kinds |= Change::kReceiver, out.receiver = row->shadow;
      ++counts_.receivers;
    }
  }
  if (light_.on && k.lit) {
    out.kinds |= Change::kLight;
    ++counts_.lit;
  }
  return out;
}

void OutdoorLightHook::constants(const draw::DrawHookInfo& info, draw::DrawConstants& c) {
  const Change change = std::exchange(change_, Change());
  if (!change.kinds || !c.registers) return;
  const auto run = [&] {
    if (change.kinds & Change::kCaster) turn_rows(c, 0, turn_.caster[change.cascade]);
    if (change.kinds & Change::kOwn) change_own(c, change.own, change.before_sky);
    if (change.kinds & Change::kReceiver) {
      for (uint32_t i = 0; i < 3; ++i) turn_rows(c, change.receiver + 4 * i, turn_.receiver[i]);
    }
    if (change.kinds & Change::kLight) change_light(c, *change.shader);
    if (change.kinds & Change::kEffectLight) change_effect(c, change.effect);
    if (change.kinds & Change::kInFog) change_range(c, change.range);
    if (change.kinds & Change::kWaterLight) change_water(info, c);
  };
  if (counts_.changed++ & 255) return run();
  time_it(changing_.times, changing_.ns, run);
}

// The glass, the painted sky, a flash, smoke and foam: the first register is their colour.
void OutdoorLightHook::change_own(draw::DrawConstants& c, uint8_t own, bool before_sky) const {
  float* const colour = c.at(0);
  if (!colour) return;
  float by[3] = {1.0f, 1.0f, 1.0f};
  const auto mixed = [&](int i) { return effect_factor(light_.key[i], light_.sky[i]); };
  switch (own) {
    case kGlass:
      by[0] = switches_.own_glass_reflection ? 0.0f : reflection_left(light_.painted);
      break;
    case kPaintedSky:
      std::memcpy(by, light_.painted, sizeof(by));
      break;
    case kFlash:
      by[0] = by[1] = by[2] = switches_.flash_level == 2 ? 0.30f : 0.55f;
      break;
    case kEffect: {
      if (light_.on) by[0] = mixed(0), by[1] = mixed(1), by[2] = mixed(2);
      if (!before_sky) break;
      // Whole from a third of the day's light up, none by night, when our sky is dark too.
      const float gain = 1.0f + (switches_.effects_sky_light - 1.0f) * std::clamp(luminance(by) * 3.0f, 0.0f, 1.0f);
      by[0] *= gain, by[1] *= gain, by[2] *= gain;
      break;
    }
    default:
      for (int i = 0; i < 3; ++i) {
        by[i] = !switches_.sea_game_light ? mixed(i)
                : light_.sea >= 0.0f      ? std::min(light_.sea, 1.0f)
                                          : std::clamp(luminance(light_.key), 0.0f, 1.0f);
      }
      break;
  }
  for (int i = 0; i < 3; ++i) colour[i] = c.registers[i] * by[i];
}

// The foam of a draw with the shader for it: what the clouds leave of the light all sides of an effect get (0.4 of the sun, the
// sky and the ground together, the vertex shader's own sums) goes to its pixels alone. A particle's own part of the sun is not
// known here: foam in a ship's shadow gets less light than it should.
void OutdoorLightHook::change_water(const draw::DrawHookInfo& info, draw::DrawConstants& c) {
  const WaterEffects::Picture* const picture = std::exchange(foam_in_, nullptr);
  if (!picture || !c.system || !info.last || !info.call || !info.call->state) return;
  if (!info.last->chosen) {
    ++counts_.water_waiting;
    return;
  }
  const float* const light = reinterpret_cast<const float*>(info.call->state->sent.constants.data()) + 4 * (kEffectBlock + 10);
  const EffectLight& by = light_.effect;
  float(&rows)[4][4] = c.system->soft_shadow;
  for (int i = 0; i < 3; ++i) {
    const float sun = 0.4f * light[i], sky = 0.4f * light[4 + i], ground = 0.4f * light[8 + i], all = sun + sky + ground;
    rows[1][i] = all > 1e-6f ? (sun * by.sun[i] + sky * by.sky[i] + ground * by.ground[i]) / all : 1.0f;
  }
  rows[1][3] = 0.0f;
  for (uint32_t i = 0; i < 4; ++i) {
    // (A place that is not there takes the first one's numbers.)
    const float* const own = picture->places[std::min(i, WaterEffects::kPlaces - 1)];
    const float* const place = own[2] ? own : picture->places[0];
    const bf_shaders::WaterPlace at{place[0] * 2048.0f + place[2], place[1] * 2048.0f + place[3]};
    rows[2 + i / 2][i % 2 * 2] = at.across, rows[2 + i / 2][i % 2 * 2 + 1] = at.down;
  }
  ++counts_.water;
}

// Smoke, dust, spray and splashes, that the game's own sun and sky light (effect_light.h).
void OutdoorLightHook::change_effect(draw::DrawConstants& c, const EffectRegisters& at) const {
  const auto scale = [&](uint8_t reg, const float* by) {
    float* const out = reg < 255 ? c.at(reg) : nullptr;
    for (int i = 0; out && i < 3; ++i) out[i] = c.registers[size_t(reg) * 4 + i] * by[i];
  };
  const EffectLight& by = light_.effect;
  scale(at.key, by.sun), scale(at.part_of_key, by.sun);
  scale(at.top, by.sky), scale(at.bottom, by.ground);
  if (at.part_of_both == 255) return;
  // (Of the sky's and the ground's light together: each takes its own.)
  float both[3];
  const float *top = c.registers + size_t(at.top) * 4, *bottom = c.registers + size_t(at.bottom) * 4;
  for (int i = 0; i < 3; ++i) {
    const float sum = top[i] + bottom[i];
    both[i] = sum > 1e-6f ? (top[i] * by.sky[i] + bottom[i] * by.ground[i]) / sum : 1.0f;
  }
  scale(at.part_of_both, both);
}

// The game's range is for the haze of its map. Over the fog it is all the fog that the thing gets, so there it is the weather's when that is
// thicker. A column of smoke is many puffs, one behind the other: each has to fade sooner than the fog hides one thing, or the column would
// stay black behind grey houses. (1.7: eight puffs that each hide a half then leave about what the fog would.)
void OutdoorLightHook::change_range(draw::DrawConstants& c, uint32_t at) const {
  float* const out = c.at(at);
  const float* const own = c.registers + size_t(at) * 4;
  const float to = 1.7f / light_.fog_a_metre;
  if (!out || (own[1] > own[0] && own[1] < to)) return;
  out[0] = -0.4f / light_.fog_a_metre, out[1] = to, out[2] = 1.0f;
}

void OutdoorLightHook::change_light(draw::DrawConstants& c, const Known& k) const {
  const LightConstants& row = *k.row;
  const auto given = [&](uint32_t reg) { return c.registers + size_t(reg) * 4; };
  const auto scale = [&](uint8_t reg, const float* by) -> float* {
    float* const out = reg < 255 ? c.at(reg) : nullptr;  // null when the shader does not read it
    if (out) {
      const float* const in = given(reg);
      for (int i = 0; i < 3; ++i) out[i] = in[i] * by[i];
    }
    return out;
  };
  // D245: the sea keeps the game's own colours, as bright as the hour.
  const bool sea = c.stage && (k.what & kSea), sea_game = sea && switches_.sea_game_light;
  float sea_by[3] = {1.0f, 1.0f, 1.0f};
  if (sea_game) {
    const float g = light_.sea >= 0.0f ? std::min(light_.sea, 1.0f) : std::clamp(luminance(light_.key), 0.0f, 1.0f);
    sea_by[0] = sea_by[1] = sea_by[2] = g;
  }
  scale(row.key, sea_game ? sea_by : light_.key);
  // Its gleam is the sun's alone (sea_gleam.h).
  const float gleam = light_.sea_gleam >= 0.0f ? std::min(light_.sea_gleam, sea_by[0]) : sea_by[0];
  const bool hour_sun = sea_game && turn_.direction[3] != 0.0f && row.direction < 255 && sea_hour_sun();
  const float there = hour_sun ? gleam * painted_sun_stands(given(row.direction), turn_.direction) : gleam;
  const float gleam_by[3] = {there, there, there};
  float* const specular = scale(row.specular, sea_game ? gleam_by : light_.key);
  // The game's reflection of its painted sky, whose strength is the specular's fourth value.
  if (row.envmap && specular) {
    specular[3] *= sea && switches_.own_sea_reflection ? 0.0f
                   : sea && !sea_game && switches_.own_sea_sky ? 0.6f
                                                               : reflection_left(light_.painted);
  }
  scale(row.top, sea_game ? sea_by : light_.sky);
  scale(row.bottom, sea_game ? sea_by : light_.ground);
  float* const direction = row.direction < 255 ? c.at(row.direction) : nullptr;
  if (turn_.direction[3] != 0.0f && direction && !sea_game) {
    float v[4] = {turn_.direction[0], turn_.direction[1], turn_.direction[2], given(row.direction)[3]};
    if (c.stage && row.key < 255 && c.used(row.key) && switches_.ground_relief) ground_relief(c, row, v, k.ground);
    std::memcpy(direction, v, sizeof(v));
  }
}

}  // namespace bf::render::weather
