// See night_lamps.h. The rules are NativeXRenderer 0.4.8.12's (renderer.cpp, draw.cpp; MIT, Copyright (c) 2026 Gustavo
// Garcia).
#include "night_lamps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../common.h"
#include "model_rows.h"

namespace bf::render::weather {

namespace {

constexpr uint32_t kLampMissing = 20, kRoomMissing = 180;  // frames
constexpr size_t kMostModelDraws = 48;

constexpr float kNear = 0.75f, kLook = 0.8f;  // metres: a part stands there, and how far along x to look for it

bool stands_at(const float (&place)[3], const float at[3]) {
  const float dx = place[0] - at[0], dy = place[1] - at[1], dz = place[2] - at[2];
  return dx * dx + dy * dy + dz * dz < kNear * kNear;
}

bool either(const uint32_t (&counts)[2], uint32_t index_count) {
  return counts[0] == index_count || counts[1] == index_count;
}

// Whether the top of a room is in the view: thirteen places on its roof, the edges of the walls with them.
bool top_in_view(const api::NightRoom& r, const Sky::Inputs& view) {
  if (std::abs(view.to_ndc[0]) < 1e-6f || std::abs(view.to_ndc[1]) < 1e-6f) return false;
  static constexpr float kAt[13][3] = {{0.0f, 0.0f, 0},  {0.8f, 0.8f, 0},   {-0.8f, 0.8f, 0}, {0.8f, -0.8f, 0},
                                       {-0.8f, -0.8f, 0}, {1.0f, 1.0f, 1},   {-1.0f, 1.0f, 1}, {1.0f, -1.0f, 1},
                                       {-1.0f, -1.0f, 1}, {0.0f, 1.0f, 1},   {0.0f, -1.0f, 1}, {1.0f, 0.0f, 1},
                                       {-1.0f, 0.0f, 1}};
  for (const float(&at)[3] : kAt) {
    const float x = at[0] * r.half[0], z = at[1] * r.half[2];
    const float l[3] = {x, r.half[1] - r.slope[0] * std::abs(x) - r.slope[1] * std::abs(z) + (at[2] > 0.5f ? 0.0f : 0.3f), z};
    float d[3], clip[3];
    for (int a = 0; a < 3; ++a) {
      d[a] = r.centre[a] + r.to_local[0][a] * l[0] + r.to_local[1][a] * l[1] + r.to_local[2][a] * l[2] - view.eye[a];
    }
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 200.0f * 200.0f) continue;
    for (int row = 0; row < 3; ++row) {
      clip[row] = view.forward[row][0] * d[0] + view.forward[row][1] * d[1] + view.forward[row][2] * d[2];
    }
    if (clip[2] < 1.0f) continue;
    const float u = (clip[0] / clip[2] - view.to_ndc[2]) / view.to_ndc[0];
    const float v = (clip[1] / clip[2] - view.to_ndc[3]) / view.to_ndc[1];
    if (u > 0.05f && u < 0.95f && v > 0.05f && v < 0.95f) return true;
  }
  return false;
}

}  // namespace

const api::NightModelLamps* NightLamps::model_of(uint32_t index_count) const {
  for (size_t i = model_counts_.size(); i-- > 0;) {
    if (model_counts_[i] == index_count) return &models_[i];
  }
  return nullptr;
}

void NightLamps::look(const features::DrawInfo& info) {
  if (want_models_ && draws_.size() < kMostModelDraws) {
    const api::NightModelLamps* const model = model_of(info.index_count);
    ModelDraw draw{info.index_count, {}};
    if (model && (model->lamp_count || unlit_) && model->matrix_register <= 253 &&
        place_rows(info.vertex_registers, model->matrix_register, draw.rows)) {
      draws_.push_back(draw);
      ++counts_.model_draws;
    }
  }
  const auto part_at = want_parts_ ? std::lower_bound(parts_.begin(), parts_.end(), info.index_count) : parts_.end();
  if (part_at != parts_.end() && *part_at == info.index_count) {
    // Where the part stands: the shaders keep an object's rows somewhere in c16 to c48.
    float places[4][3], rows[3][4];
    uint32_t count = 0;
    for (uint32_t first = 16; first + 3 <= 48 && count < 4; ++first) {
      if (!place_rows(info.vertex_registers, first, rows)) continue;
      for (int r = 0; r < 3; ++r) places[count][r] = rows[r][3];
      ++count;
      first += 2;
    }
    if (count) part(size_t(part_at - parts_.begin()), places, count);
  }
}

void NightLamps::part(size_t which, const float (*places)[3], uint32_t count) {
  ++counts_.parts;
  const Use* const begin = uses_.data() + uses_from_[which];
  const Use* const end = uses_.data() + uses_from_[which + 1];
  for (uint32_t k = 0; k < count; ++k) {
    const float from = places[k][0] - kLook, to = places[k][0] + kLook;
    const Use* use = std::partition_point(begin, end, [from](const Use& u) { return u.at[0] < from; });
    for (; use != end && use->at[0] <= to; ++use) {
      if (!stands_at(places[k], use->at)) continue;
      if (use->room) {
        rooms_[use->index].standing = frame_;
        continue;
      }
      if (use->standing) lamps_[use->index].standing = frame_;
      if (use->base) lamps_[use->index].base = frame_;
    }
  }
}

// Which rooms and lamps each part is of, along x. A level has hundreds of both, and a frame hundreds of draws of such parts.
void NightLamps::list_uses() {
  uses_.clear();
  uses_from_.assign(1, 0);
  for (const uint32_t index_count : parts_) {
    for (size_t i = 0; i < rooms_.size(); ++i) {
      const api::NightRoom& r = rooms_[i].room;
      if (either(r.intact, index_count)) uses_.push_back({{r.building[0], r.building[1], r.building[2]}, uint32_t(i), true, false, false});
    }
    for (size_t i = 0; i < lamps_.size(); ++i) {
      const api::NightLamp& l = lamps_[i].lamp;
      const bool standing = either(l.intact, index_count), base = either(l.base, index_count);
      if (standing || base) uses_.push_back({{l.object[0], l.object[1], l.object[2]}, uint32_t(i), false, standing, base});
    }
    const auto mine = uses_.begin() + std::ptrdiff_t(uses_from_.back());
    // A place that is no number is near nothing, and cannot be put in order.
    uses_.erase(std::remove_if(mine, uses_.end(), [](const Use& u) { return !std::isfinite(u.at[0]); }), uses_.end());
    std::sort(uses_.begin() + std::ptrdiff_t(uses_from_.back()), uses_.end(), [](const Use& a, const Use& b) { return a.at[0] < b.at[0]; });
    uses_from_.push_back(uint32_t(uses_.size()));
  }
}

void NightLamps::present(bool unlit) {
  draws_.clear();
  unlit_ = unlit;
  const api::SetVersions versions = api::set_versions();
  if (versions.night_models != models_version_) {
    models_version_ = versions.night_models;
    models_ = api::night_models().models;
    model_counts_.clear();
    for (const api::NightModelLamps& m : models_) model_counts_.push_back(m.index_count);
  }
  const bool new_rooms = versions.night_rooms != rooms_version_, new_lamps = versions.night_lamps != lamps_version_;
  if (new_rooms) {
    rooms_version_ = versions.night_rooms;
    rooms_.clear();
    for (const api::NightRoom& r : api::night_rooms().rooms) rooms_.push_back({r, 0, kRoomMissing, 0.0f});
  }
  if (new_lamps) {
    lamps_version_ = versions.night_lamps;
    lamps_.clear();
    for (const api::NightLamp& l : api::night_lamps()) lamps_.push_back({l});
  }
  if (new_rooms || new_lamps) {
    parts_.clear();
    const auto add = [&](const uint32_t(&counts)[2]) {
      for (uint32_t c : counts) {
        if (c) parts_.push_back(c);
      }
    };
    for (const Room& r : rooms_) add(r.room.intact);
    for (const Lamp& l : lamps_) add(l.lamp.intact), add(l.lamp.base);
    std::sort(parts_.begin(), parts_.end());
    parts_.erase(std::unique(parts_.begin(), parts_.end()), parts_.end());
    list_uses();
  }
  counts_.lamps = uint32_t(lamps_.size()), counts_.rooms = uint32_t(rooms_.size());
  counts_.lamps_out = 0;
  for (Lamp& l : lamps_) {
    if (!l.lamp.intact[0] && !l.lamp.intact[1]) continue;
    // A lamp goes out when its object's base is drawn on some frames without the part that carries it.
    if (l.standing == frame_) {
      l.missing = 0;
    } else if (l.base == frame_ && l.missing < kLampMissing) {
      ++l.missing;
    }
    const bool live = l.missing < kLampMissing;
    l.weight = std::clamp(l.weight + (live ? 1.0f / 8.0f : -1.0f / 15.0f), 0.0f, 1.0f);
    counts_.lamps_out += !live;
  }
  ++frame_;
}

// The lights of a car or a boat are on while it moves and for six seconds after, and while the player sits in it.
bool NightLamps::lights_on(const ModelDraw& draw, const float eye[3], double now) {
  const double at[3] = {draw.rows[0][3], draw.rows[1][3], draw.rows[2][3]};
  Track* track = nullptr;
  double best = 9.0;
  for (Track& t : tracks_) {
    const double dx = t.at[0] - at[0], dy = t.at[1] - at[1], dz = t.at[2] - at[2];
    const double d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < best && t.seen < now) best = d2, track = &t;
  }
  if (!track) {
    tracks_.push_back({{at[0], at[1], at[2]}, now, -1e9});
    track = &tracks_.back();
  } else {
    const double dt = now - track->seen;
    if (dt > 1e-4 && dt < 0.5 && std::sqrt(best) / dt > 0.5) track->moved = now;
    std::copy(at, at + 3, track->at);
    track->seen = now;
  }
  if (now - track->moved < 6.0) return true;
  if (!api::night_vehicle_seated()) return false;
  // The one the player sits in is the nearest of the listed models, within 14 m of the eye.
  const auto distance2 = [&](const ModelDraw& d) {
    const double x = d.rows[0][3] - eye[0], y = d.rows[1][3] - eye[1], z = d.rows[2][3] - eye[2];
    return x * x + y * y + z * z;
  };
  const double mine = distance2(draw);
  return mine < 14.0 * 14.0 && std::none_of(draws_.begin(), draws_.end(), [&](const ModelDraw& d) {
    return distance2(d) < mine - 0.01;
  });
}

void NightLamps::lit(const float eye[3], std::vector<api::NightLamp>& out) {
  out.clear();
  for (const Lamp& l : lamps_) {
    if (!(l.weight > 0.0f)) continue;
    out.push_back(l.lamp);
    if (l.weight < 1.0f) {
      for (float& c : out.back().color) c *= l.weight;
    }
  }
  const auto time = Clock::now();
  if (start_.time_since_epoch().count() == 0) start_ = time;
  const double now = std::chrono::duration<double>(time - start_).count();
  std::erase_if(tracks_, [now](const Track& t) { return now - t.seen > 3.0; });
  for (size_t d = 0; d < draws_.size(); ++d) {
    const ModelDraw& draw = draws_[d];
    const api::NightModelLamps* const model = model_of(draw.index_count);
    if (!model) continue;
    // Drawn twice at one place (its parts, its shadow): once.
    const bool again = std::any_of(draws_.begin(), draws_.begin() + ptrdiff_t(d), [&](const ModelDraw& o) {
      return o.index_count == draw.index_count && std::abs(o.rows[0][3] - draw.rows[0][3]) < 0.05f &&
             std::abs(o.rows[1][3] - draw.rows[1][3]) < 0.05f && std::abs(o.rows[2][3] - draw.rows[2][3]) < 0.05f;
    });
    if (again || !lights_on(draw, eye, now)) continue;
    ++counts_.models_lit;
    for (uint32_t i = 0; i < model->lamp_count && i < std::size(model->lamps); ++i) {
      const api::NightLamp& own = model->lamps[i];
      api::NightLamp w = own;
      for (int r = 0; r < 3; ++r) {
        const double m[4] = {draw.rows[r][0], draw.rows[r][1], draw.rows[r][2], draw.rows[r][3]};
        w.position[r] = float(m[0] * own.position[0] + m[1] * own.position[1] + m[2] * own.position[2] + m[3]);
        w.direction[r] = float(m[0] * own.direction[0] + m[1] * own.direction[1] + m[2] * own.direction[2]);
      }
      const float n = std::sqrt(w.direction[0] * w.direction[0] + w.direction[1] * w.direction[1] +
                                w.direction[2] * w.direction[2]);
      for (float& v : w.direction) v = n > 1e-4f ? v / n : 0.0f;
      out.push_back(w);
    }
  }
}

const std::vector<api::NightRoom>& NightLamps::rooms(const Sky::Inputs& view) {
  lit_rooms_.clear();
  for (Room& r : rooms_) {
    bool live = !r.room.intact[0] && !r.room.intact[1];
    if (!live) {
      if (r.standing && frame_ - r.standing <= 1) {
        r.missing = 0;
      } else if (r.missing < kRoomMissing && top_in_view(r.room, view)) {
        ++r.missing;
      }
      live = r.missing < kRoomMissing;
    }
    r.weight = std::clamp(r.weight + (live ? 1.0f / 8.0f : -1.0f / 30.0f), 0.0f, 1.0f);
    if (!(r.weight > 0.0f)) continue;
    const float w = r.weight;
    lit_rooms_.push_back(r.room);
    lit_rooms_.back().lift = 1.0f + (std::max(r.room.lift, 1.0f) - 1.0f) * w * w * (3.0f - 2.0f * w);
  }
  counts_.rooms_lit = uint32_t(lit_rooms_.size());
  return lit_rooms_;
}

}  // namespace bf::render::weather
