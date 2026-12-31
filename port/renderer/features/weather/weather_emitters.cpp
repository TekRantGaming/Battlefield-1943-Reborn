// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// See weather_emitters.h. The kinds: 3 the rain, 4 a drop's crown, 5 its droplets, 6 its ring, 7 a puddle's jet, 8 to
// 10 the drips and run off of the eaves, 11 the near snow, 12 the far, 13 the snow the wind lifts, 14 sleet, 15 the
// openings' drips, 16 the flakes that stuck. An emitter's numbers are rows of four: 0 its life, 1 its size and
// opacity, 2 its speed, 3 its forces, 4 its shape, 5 its growth, 6 its look, 7 and 8 where it spawns, 9 how it is
// drawn, 10 its bubble, 11 its fade, 12 its motion.

#include "weather_emitters.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "weathersphere.h"

namespace bf::render::weather {

ParticleEmitters particle_emitters(const ParticleWeather& weather, double seconds, const ParticleSettings& settings) {
  ParticleEmitters out;
  for (int k = 0; k < ParticleEmitters::kBolts; ++k) {
    const WsEmitter e = ws_particle_emitter(2, uint32_t(k), 1, 0.0f);
    std::memcpy(out.numbers[k], e.numbers, sizeof(e.numbers));
    out.slots[k] = 64;
  }
  out.count = ParticleEmitters::kBolts;
  if (!weather.known || !(settings.rain || settings.drips || settings.snow || settings.sleet) ||
      !(weather.rain > 0.001f || weather.snow > 0.001f || weather.wet > 0.01f))
    return out;
  out.gust = ws_particle_gust(seconds, 0.25f, 0.5f);
  out.wind_speed = weather.wind_speed * out.gust;
  const float share = ws_particle_drift_share(out.wind_speed);
  float way[2] = {weather.wind_way[0], weather.wind_way[1]};
  const float length = std::sqrt(way[0] * way[0] + way[1] * way[1]);
  if (length > 1e-4f) way[0] /= length, way[1] /= length;
  out.drift[0] = way[0] * share, out.drift[1] = way[1] * share;

  const double quality = std::clamp(settings.quality, 0.1, 1.5);
  WsWeatherNow now;
  now.rain = weather.rain, now.snow = weather.snow, now.wet = weather.wet;
  now.wind_mps = out.wind_speed;
  now.quality = float(quality);
  const bool one_event = settings.splash_one_event && settings.splash_crisp && settings.splash_dense;
  // The crowns' rate and reach: the droplets come from the same drops.
  float crown_rate = 0.0f, crown_r = 1.0f, kit_crown_rate = 0.0f, kit_crown_r = 1.0f;
  for (int k = 0; k < ParticleEmitters::kKinds; ++k) {
    const int kind = 3 + k, at = out.count;
    float& rate = out.rates[at];
    uint32_t slots = 64;
    const WsEmitter e = ws_particle_weather_emitter(kind, now, &rate, &slots);
    float(&n)[13][4] = out.numbers[at];
    static_assert(sizeof(n) == sizeof(e.numbers));
    std::memcpy(n, e.numbers, sizeof(n));
    const bool on = kind == 3    ? settings.rain
                    : kind <= 7  ? settings.rain && settings.splashes
                    : kind <= 10 ? settings.drips
                    : kind <= 12 ? settings.snow
                    : kind == 13 ? settings.snow && settings.snow_blowing
                    : kind == 14 ? settings.sleet
                    : kind == 16 ? settings.snow && settings.snow_stuck
                                 : settings.drips && settings.opening_drips;
    if (!on) rate = 0.0f, n[12][0] = 0.0f;
    if ((kind == 4 || kind == 5) && !settings.splash_soft && n[10][3] > 1.5f) {
      n[0][0] = kind == 4 ? 0.06f : 0.08f, n[0][1] = 0.12f;
      n[1][2] = 0.4f, n[1][3] = 0.6f;
    }
    if ((kind == 4 || kind == 5 || kind == 7) && !settings.splash_presence && n[10][3] - std::floor(n[10][3]) > 0.1f) {
      n[10][3] = std::floor(n[10][3]);
      n[1][0] /= 1.25f, n[1][1] /= 1.25f;
    }
    if (kind >= 8 && kind <= 10 && !settings.eave_drips_seen) {
      n[11][2] = 0.0f, n[10][3] = 0.0f;
      if (kind == 8) {
        n[1][2] = 0.06f, n[1][3] = 0.125f, n[7][1] = 20.0f, n[9][2] = 1.5f;
        rate *= 4000.0f / 3000.0f;
      } else if (kind == 9) {
        n[7][1] = 20.0f;
      }
    }
    if ((kind == 8 || kind == 15 || kind == 10) && settings.clear_water && settings.eave_drips_seen) {
      if (kind != 10) n[9][2] = 1.5f;
      n[1][2] *= 0.7f, n[1][3] *= 0.7f;
    }
    if (kind == 4) {
      crown_rate = rate, crown_r = std::max(n[7][1], 0.1f);
      if (!one_event && n[10][3] > 2.5f) n[10][3] = 2.0f;
    } else if (kind == 5 && !one_event && rate <= 0.0f && on) {
      rate = crown_rate * (n[7][1] * n[7][1] * 4.5f) / (crown_r * crown_r);
    }
    if ((kind == 4 || kind == 5 || kind == 7) && (!settings.splash_crisp || !settings.splash_dense)) {
      if (kind == 4) {
        n[0][0] = 0.1f, n[0][1] = 0.2f;
        n[1][0] = 0.03f, n[1][1] = 0.12f, n[1][2] = 0.55f, n[1][3] = 0.9f;
        n[5][0] = 0.6f, n[5][1] = 1.583f, n[5][2] = 0.0f, n[5][3] = 1.0f;
      } else if (kind == 5) {
        if (n[10][3] > 1.5f) rate *= (20.0f * 20.0f * 1.8f) / (n[7][1] * n[7][1] * 4.5f);
        n[0][0] = 0.12f, n[0][1] = 0.16f;
        n[1][0] = 0.0075f, n[1][1] = 0.018f, n[1][2] = 0.25f, n[1][3] = 0.75f;
        n[2][0] = 1.2f, n[2][1] = 2.0f, n[2][2] = 1.3f;
        n[4][0] = 1.5f, n[4][1] = 2.0f, n[4][2] = 4.0f, n[4][3] = 3.0f;
        n[7][1] = 20.0f, n[9][0] = 40.0f;
      } else {
        n[0][0] = 0.15f, n[0][1] = 0.3f;
        n[1][0] = 0.04f, n[1][1] = 0.1f, n[1][2] = 0.4f, n[1][3] = 0.7f;
        n[10][3] = 0.0f;
      }
      if (n[10][3] > 1.5f) n[10][3] = 1.0f;
    }
    if (kind >= 4 && kind <= 7 && !settings.splash_dense) {
      const float r = n[7][1];
      rate *= 600.0f / (30000.0f / (25.0f * 25.0f) * r * r * (kind <= 5 ? 4.0f : 1.0f));
      n[7][1] = 10.0f, n[10][3] = 0.0f;
      if (kind == 4) n[1][2] = 0.26f, n[1][3] = 0.55f;
      n[10][2] = 0.0f;
    }
    if (kind >= 4 && kind <= 7 && on && settings.splash_kit && settings.splash_dense) {
      if (kind == 4) {
        n[0][0] = 0.1f, n[0][1] = 0.2f;
        n[1][0] = 0.075f * 0.4f, n[1][1] = 0.075f * 1.6f, n[1][2] = n[1][3] = 0.4f;
        n[5][0] = 0.6f, n[5][1] = 1.583f, n[5][2] = 0.0f, n[5][3] = 1.0f;
        n[8][1] = 0.01f;
        n[10][3] = 2.0f;
        kit_crown_rate = rate, kit_crown_r = std::max(n[7][1], 0.1f);
      } else if (kind == 5) {
        n[0][0] = 0.12f, n[0][1] = 0.16f;
        n[1][0] = 0.01275f * 0.59f, n[1][1] = 0.01275f * 1.41f, n[1][2] = n[1][3] = 0.5f;
        n[2][0] = 1.2f, n[2][1] = 2.0f, n[2][2] = 1.3f;
        n[3][0] = 9.81f, n[3][1] = 0.0f, n[3][3] = 10.0f;
        n[5][0] = n[5][1] = 1.0f, n[5][2] = 0.0f, n[5][3] = 0.3f;
        n[8][1] = 0.0f;
        n[10][3] = 2.0f;
        const float r = n[7][1] = n[9][0] = 8.0f;
        rate = kit_crown_rate * 3.0f * (r * r) / (kit_crown_r * kit_crown_r);
      } else if (kind == 6) {
        n[1][2] = n[1][3];
        n[8][1] = 0.004f;
      } else {
        rate = 0.0f;
      }
    }
    if (kind == 3 && settings.rain_width_measured) n[9][2] = 1.0f;
    if (settings.rain_kit_volume && on) {
      if (kind == 3) {
        n[0][0] = 1.5f, n[0][1] = 2.5f;
        n[1][2] = n[1][3] = 0.5f;
        n[2][0] = 7.0f * 0.85f, n[2][1] = 7.0f * 1.15f;
        n[10][0] = 25.0f, n[10][1] = 15.0f, n[10][2] = -2.0f, n[10][3] = 18.0f;
        n[7][3] = 1.0f;
        slots = uint32_t(double(slots) * 60000.0 / 64000.0);
      } else if (kind == 4 || kind == 6) {
        n[7][1] = 10.0f;
        rate = 600.0f * std::clamp(weather.rain, 0.0f, 1.0f);
        if (kind == 4) kit_crown_rate = rate, kit_crown_r = 10.0f;
      } else if (kind == 5 && settings.splash_kit) {
        const float r = n[7][1];
        rate = kit_crown_rate * 3.0f * (r * r) / (kit_crown_r * kit_crown_r);
      }
    }
    if (kind == 13 && !on) slots = 64;
    if ((kind == 11 || kind == 12) && settings.snow_measured) {
      const float s = std::clamp(weather.snow, 0.0f, 1.0f);
      const float fall = 1.41f + (3.6f - 1.41f) * s;
      n[2][0] = fall * 0.85f, n[2][1] = fall * 1.15f;
      n[1][0] = 0.015f, n[1][1] = 0.036f;
      n[1][2] = n[1][3] = 0.26f + (0.19f - 0.26f) * s;
      if (settings.snow_look_measured) n[1][2] = n[1][3] = 0.5f * 0.2f;
      n[4][0] = 1.0f, n[4][1] = 1.0f, n[4][2] = 12.0f, n[4][3] = 7.0f;
      n[9][2] = 1.0f;
      n[10][3] = 6.5f;
      if (kind == 11) {
        n[10][0] = 4.0f, n[10][1] = 4.0f, n[10][2] = 3.0f;
        slots = uint32_t(4500.0 * quality);
      } else {
        n[10][0] = 25.0f, n[10][1] = 12.0f, n[10][2] = 5.0f;
        slots = uint32_t(42500.0 * quality);
      }
      const bool dense = settings.snow_dense && settings.snow_one_look;
      if ((settings.snow_count_measured || dense) && settings.snow_look_measured) {
        if (kind == 11) n[10][0] = 9.6f, n[10][1] = 6.0f, n[10][2] = 3.0f, slots = uint32_t(102000.0 * quality);
        else n[10][0] = 25.0f, n[10][1] = 12.0f, n[10][2] = 5.0f, slots = uint32_t(15400.0 * quality);
        if (n[12][0] > 0.0f) n[12][0] = std::clamp(s / 0.65f, 0.0f, 1.0f);
        const float count_scale = float(std::clamp(settings.snow_count_scale, 0.0, 1.0));
        if (dense && settings.snow_to_ground) {
          // Down to the ground under the eye: the slots for the deepest it can be, the share of them that falls now.
          const float top = n[10][1], least = n[10][2], reach = kind == 11 ? 9.6f : 30.0f;
          const float bottom = weather.ground_known ? std::clamp(weather.eye_above_ground + 1.0f, least, reach) : least;
          n[10][2] = bottom;
          slots = uint32_t(double(slots) * count_scale * (top + reach) / (top + least));
          n[12][0] *= (top + bottom) / (top + reach);
        } else if (dense) {
          n[12][0] *= count_scale;
        }
      }
    }
    out.slots[at] = slots;
    ++out.count;
  }
  return out;
}

}  // namespace bf::render::weather
