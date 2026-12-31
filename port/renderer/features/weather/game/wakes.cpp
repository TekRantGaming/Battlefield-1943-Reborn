// See wakes.h. NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "wakes.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "../../api/api.h"

namespace bf::render::weather {

void Wakes::give(const Sky& sky, Sky::Inputs& in) {
  in.wake_count = 0;
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  constexpr double kKeep = 45.0;
  constexpr float kPiece = 150.0f;
  // Only what is near the clouds' layer is of use to the march.
  float sea = 0.0f;
  if (!sky.SeaLevel(&sea)) sea = in.eye[1] - 30.0f;
  const float base = sea + std::clamp(in.cloud_height, 100.0f, 3000.0f);
  float top = (base - sea) * (1.0f + 3200.0f / 1500.0f);
  sky.CloudTop(&top);
  const float lo = base - 150.0f, hi = sea + top + 150.0f;
  const auto in_band = [&](const float* p) { return p[1] > lo && p[1] < hi; };
  const auto close = [&](Source& s) {
    const float d = std::hypot(s.at[0] - s.from[0], s.at[1] - s.from[1], s.at[2] - s.from[2]);
    if (d > 5.0f && (in_band(s.at) || in_band(s.from))) {
      Segment g;
      std::memcpy(g.a, s.from, sizeof(g.a)), std::memcpy(g.b, s.at, sizeof(g.b));
      g.at_a = s.from_t, g.at_b = s.seen;
      done_.push_back(g);
    }
    std::memcpy(s.from, s.at, sizeof(s.from));
    s.from_t = s.seen;
  };
  struct Seen {
    float p[3];
    bool camera;
  };
  std::vector<Seen> seen;
  // The player's own plane: the eye, while it goes as fast as one.
  if (eye_t_ < 0.0 || now - eye_t_ > 1.0) {
    std::memcpy(eye_, in.eye, sizeof(eye_)), eye_t_ = now, eye_moving_ = false;
  } else if (now - eye_t_ >= 0.1) {
    const float dist = std::hypot(in.eye[0] - eye_[0], in.eye[1] - eye_[1], in.eye[2] - eye_[2]);
    const float speed = dist / float(now - eye_t_);
    eye_moving_ = speed > 35.0f && speed < 400.0f;
    std::memcpy(eye_, in.eye, sizeof(eye_)), eye_t_ = now;
  }
  if (eye_moving_) seen.push_back({{in.eye[0], in.eye[1], in.eye[2]}, true});
  double age = 0.0;
  for (const api::FogPusher& p : api::fog_movers(&age)) {
    const float v = std::hypot(p.velocity[0], p.velocity[1], p.velocity[2]);
    if (p.kind != 0 || p.radius < 2.0f || v < 35.0f || v > 400.0f) continue;
    if (std::hypot(p.position[0] - in.eye[0], p.position[1] - in.eye[1], p.position[2] - in.eye[2]) < 25.0f) continue;
    seen.push_back({{p.position[0], p.position[1], p.position[2]}, false});
  }
  for (const Seen& s : seen) {
    Source* best = nullptr;
    float best_d = 0.0f;
    for (Source& src : sources_) {
      if (src.seen >= now) continue;
      const float d = std::hypot(s.p[0] - src.at[0], s.p[1] - src.at[1], s.p[2] - src.at[2]);
      const float most = 60.0f + 400.0f * float(now - src.seen);
      if (s.camera == src.camera && d < most && (!best || d < best_d)) best = &src, best_d = d;
    }
    if (!best) {
      Source src;
      std::memcpy(src.at, s.p, sizeof(src.at)), std::memcpy(src.from, s.p, sizeof(src.from));
      src.from_t = src.seen = now, src.camera = s.camera;
      sources_.push_back(src);
      continue;
    }
    std::memcpy(best->at, s.p, sizeof(best->at));
    best->seen = now;
    if (std::hypot(best->at[0] - best->from[0], best->at[1] - best->from[1], best->at[2] - best->from[2]) > kPiece) {
      close(*best);
    }
  }
  for (size_t i = 0; i < sources_.size();) {
    if (now - sources_[i].seen > 1.0) {
      close(sources_[i]);
      sources_.erase(sources_.begin() + ptrdiff_t(i));
    } else {
      ++i;
    }
  }
  done_.erase(std::remove_if(done_.begin(), done_.end(), [&](const Segment& g) { return now - g.at_b > kKeep; }),
              done_.end());
  int n = 0;
  const auto put = [&](const float* a, double at_a, const float* b, double at_b) {
    if (n >= Sky::Inputs::kWakeSegments) return;
    float* o = in.wake[n++];
    o[0] = a[0], o[1] = a[1], o[2] = a[2], o[3] = float(now - at_a);
    o[4] = b[0], o[5] = b[1], o[6] = b[2], o[7] = float(now - at_b);
  };
  for (const Source& s : sources_) {
    if ((in_band(s.at) || in_band(s.from)) &&
        std::hypot(s.at[0] - s.from[0], s.at[1] - s.from[1], s.at[2] - s.from[2]) > 1.0f) {
      put(s.from, s.from_t, s.at, s.seen);
    }
  }
  for (auto it = done_.rbegin(); it != done_.rend(); ++it) put(it->a, it->at_a, it->b, it->at_b);
  in.wake_count = n;
}

}  // namespace bf::render::weather
