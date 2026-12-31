// See ground_field.h. The steps are NativeXRenderer 0.4.8.14's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "ground_field.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf::render::weather {

namespace {

float smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

GroundFog::Pusher pusher(const api::FogPusher& p) {
  GroundFog::Pusher out;
  out.kind = p.kind;
  std::memcpy(out.position, p.position, sizeof(out.position));
  std::memcpy(out.velocity, p.velocity, sizeof(out.velocity));
  out.radius = p.radius, out.strength = p.strength;
  std::memcpy(out.axis, p.axis, sizeof(out.axis));
  std::memcpy(out.half, p.half, sizeof(out.half));
  return out;
}

// The rooms near the eye, the nearest first, as boxes seen from above.
std::vector<GroundFog::Room> near_rooms(const std::vector<api::NightRoom>& rooms, const float eye[3]) {
  struct Near {
    float d2;
    GroundFog::Room room;
  };
  std::vector<Near> close_by;
  for (const api::NightRoom& r : rooms) {
    const float dx = r.centre[0] - eye[0], dz = r.centre[2] - eye[2];
    const float reach = GroundFog::kSize * 0.75f + std::max(r.half[0], r.half[2]);
    if (dx * dx + dz * dz > reach * reach) continue;
    const float ax = r.to_local[0][0], az = r.to_local[0][2], al = std::hypot(ax, az);
    if (al < 1e-3f) continue;
    Near e;
    e.d2 = dx * dx + dz * dz;
    e.room.centre[0] = r.centre[0], e.room.centre[1] = r.centre[2];
    e.room.axis[0] = ax / al, e.room.axis[1] = az / al;
    e.room.half[0] = r.half[0], e.room.half[1] = r.half[2];
    close_by.push_back(e);
  }
  std::sort(close_by.begin(), close_by.end(), [](const Near& a, const Near& b) { return a.d2 < b.d2; });
  std::vector<GroundFog::Room> out;
  for (const Near& e : close_by) {
    if (out.size() < size_t(GroundFog::kMaxRooms)) out.push_back(e.room);
  }
  return out;
}

}  // namespace

void GroundField::step(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Sky& sky, const Settings& settings,
                       Sky::Inputs& in) {
  in.ground = nullptr, in.ground_amount = nullptr, in.ground_size = 0.0f;
  if (!settings.on) return;
  const bool ground_on = in.ground_fog > 0.001f;
  float real_wind[3] = {};
  const bool wind_fog_on = settings.wind_fog && sky.WindNow(real_wind) && (in.weather > 0.01f || in.wind > 0.01f);
  in.wind_fog_shift[0] = float(wind_shift_[0]), in.wind_fog_shift[1] = float(wind_shift_[1]);
  if (!ground_on && !wind_fog_on) return;
  if (state_ == 0) state_ = fog_.Initialize(&device) ? 1 : -1;
  if (state_ < 0) return;
  const auto now = std::chrono::steady_clock::now();
  const double frame = last_.time_since_epoch().count() ? std::chrono::duration<double>(now - last_).count() : 0.0;
  last_ = now;
  owed_ += frame < 0.5 ? frame : 0.0;
  constexpr double kStep = 1.0 / 60.0;
  std::vector<GroundFog::Room> rooms;
  if (owed_ >= kStep) {
    if (const uint32_t version = api::set_versions().night_rooms; version != rooms_version_) {
      rooms_version_ = version, rooms_ = api::night_rooms().rooms;
    }
    rooms = near_rooms(rooms_, in.eye);
  }
  for (int steps = 0; owed_ >= kStep && steps < 3; ++steps) {
    owed_ -= kStep;
    GroundFog::Step step;
    step.rooms = rooms.data(), step.room_count = int(rooms.size());
    std::memcpy(step.eye, in.eye, sizeof(step.eye));
    step.dt = float(kStep), step.seconds = in.seconds;
    // What stands in the fog is read from the view and the terrain once a frame.
    if (steps == 0) {
      step.depth = in.depth_srv;
      std::memcpy(step.to_ndc, in.to_ndc, sizeof(step.to_ndc));
      std::memcpy(step.inverse, in.inverse, sizeof(step.inverse));
      step.depth_near = in.depth_near, step.width = in.width, step.height = in.height;
      step.terrain = in.terrain;
      std::memcpy(step.terrain_scale, in.terrain_scale, sizeof(step.terrain_scale));
      std::memcpy(step.terrain_offset, in.terrain_offset, sizeof(step.terrain_offset));
      std::memcpy(step.terrain_uv, in.terrain_uv, sizeof(step.terrain_uv));
      step.terrain_size = in.terrain_size, step.terrain_decode = in.terrain_decode;
      float sea = 0.0f;
      if (sky.SeaLevel(&sea)) step.sea_floor = sea;
    }
    const float carried = 0.05f + 0.15f * smooth(0.75f, 1.0f, in.weather);
    step.wind[0] = -6.0f * carried, step.wind[1] = -3.0f * carried;
    if (!ground_on) step.wind[0] = real_wind[0], step.wind[1] = real_wind[2];
    if (wind_fog_on) {
      // The wind fog's billows go with the real wind, beyond the fluid's drift, in their noise's turned frame.
      const double dx = (real_wind[0] - step.wind[0]) * kStep, dz = (real_wind[2] - step.wind[1]) * kStep;
      wind_shift_[0] = std::fmod(wind_shift_[0] + 0.8 * dx - 0.6 * dz, 8.75);
      wind_shift_[1] = std::fmod(wind_shift_[1] + 0.6 * dx + 0.8 * dz, 8.75);
      in.wind_fog_shift[0] = float(wind_shift_[0]), in.wind_fog_shift[1] = float(wind_shift_[1]);
    }
    step.gust = 0.2f + 1.2f * std::clamp(in.wind, 0.0f, 1.0f);
    step.rain = smooth(0.45f, 1.0f, in.weather);
    step.layer_known = false;
    std::vector<GroundFog::Pusher> pushers;
    double age = 0.0;
    const float since = [&] {
      for (const api::FogPusher& p : api::fog_movers(&age)) pushers.push_back(pusher(p));
      return std::min(float(age), 0.1f);
    }();
    for (GroundFog::Pusher& p : pushers) {
      for (int c = 0; c < 3; ++c) p.position[c] += p.velocity[c] * since;
    }
    for (const api::FogPusher& p : api::take_fog_once()) pushers.push_back(pusher(p));
    if (pushers.size() > size_t(GroundFog::kMaxPushers)) {
      const auto away = [&](const GroundFog::Pusher& p) {
        const float dx = p.position[0] - step.eye[0], dz = p.position[2] - step.eye[2];
        return dx * dx + dz * dz;
      };
      std::sort(pushers.begin(), pushers.end(), [&](const auto& l, const auto& r) { return away(l) < away(r); });
      pushers.resize(GroundFog::kMaxPushers);
    }
    fog_.Advance(&context, step, pushers.data(), int(pushers.size()));
    ++steps_;
  }
  if (owed_ > kStep) owed_ = 0.0;
  if (!fog_.View()) return;
  in.ground = fog_.View();
  in.ground_amount = fog_.AmountView();
  const GroundFog::Flow& f = fog_.flow();
  const float flow[10] = {f.age[0],      f.age[1],      f.weight0, f.shift[0][0], f.shift[0][1],
                          f.shift[1][0], f.shift[1][1], f.wind[0], f.wind[1],     1.0f};
  std::memcpy(in.ground_flow, flow, sizeof(flow));
  in.ground_origin[0] = fog_.origin()[0], in.ground_origin[1] = fog_.origin()[1];
  in.ground_size = GroundFog::kSize;
}

void GroundField::release() {
  fog_ = GroundFog();
  state_ = 0;
  rooms_.clear(), rooms_version_ = 0;
}

}  // namespace bf::render::weather
