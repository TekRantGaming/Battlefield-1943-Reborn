// Where the bots of Rush stand and how they get there (docs/r2d/rush.md, "The bots"). A part of bots_rush.inc, in its namespace.
//
// The walking map knows the island alone: nothing of the sandbags and boxes about a station, of a wreck or of a parked jeep. Its ways
// are the shortest ones, so everybody ran on the same line, one man behind the other, and into whatever stood on it. Here the game's
// own rays look along a way when it is planned and lead it round what they meet, and a group comes side by side, as wide as the
// ground lets it. The same rays find the places to wait at that the station does not see, and the places to defend one from.

PPCContext* tick = nullptr;  // of the server's tick that runs now

struct GroundTotals {
  int ways = 0, bent = 0, shut = 0, rays = 0, wide = 0, posts = 0, shelters = 0, others = 0, jumps = 0;
} ground_totals;

constexpr float kKnee = 0.48f, kChest = 1.25f, kShoulder = 0.3f;
const float* wary = nullptr;  // where the man stands whose way is looked at, when something has just held him: he looks at the height of his chest too

float GroundUnder(const float p[3], float or_else) {
  float g[3];
  return botnav::Nearest(p, 0.4f, g) ? g[1] : or_else;
}

// What a soldier who goes straight from a to b would walk into: a ray at knee height on each side of him. Another soldier does not
// count, nor the ground itself where it rises. `shoulder`: which side of him meets it, -1 or 1, 0 both. For who was held just now also
// what is over his knees and before his chest: a leaning trunk, a rail, the edge of a roof.
bool Meets(uint8_t* base, uint32_t soldier, const float a[3], const float b[3], float hit[3], int* shoulder = nullptr) {
  const float dx = b[0] - a[0], dz = b[2] - a[2], len = std::hypot(dx, dz);
  if (!tick || !soldier || len < 0.15f) return false;
  float nearest = 2.0f;
  bool met[2] = {};
  for (int k = 0; k < (wary && Dist2D(a, wary) < 4.5f ? 4 : 2); ++k) {
    const int i = k % 2;
    const float s = i ? kShoulder : -kShoulder, ox = -dz / len * s, oz = dx / len * s, up = k < 2 ? kKnee : kChest;
    const float from[3] = {a[0] + ox, a[1] + up, a[2] + oz}, to[3] = {b[0] + ox, b[1] + up, b[2] + oz};
    float f = 1.0f;
    ++ground_totals.rays;
    if (!Ray(*tick, base, soldier, from, to, &f) || f >= 0.995f) continue;
    const float at[3] = {from[0] + (to[0] - from[0]) * f, from[1] + (to[1] - from[1]) * f, from[2] + (to[2] - from[2]) * f};
    if (SoldierAt(at, soldier) || at[1] - GroundUnder(at, at[1] - up) < 0.22f) continue;
    met[i] = true;
    if (f < nearest) nearest = f, hit[0] = at[0] - ox, hit[1] = at[1] - up, hit[2] = at[2] - oz;
  }
  if (shoulder) *shoulder = met[0] == met[1] ? 0 : met[1] ? 1 : -1;
  return nearest < 1.5f;
}

// The first thing on the way from a to b, no further than `reach` from a. The line follows the ground in pieces of four metres.
bool FirstMet(uint8_t* base, uint32_t soldier, const float a[3], const float b[3], float reach, float hit[3], int* shoulder = nullptr) {
  const float len = Dist2D(a, b), goes = std::min(len, reach);
  if (goes < 0.2f) return false;
  const int n = std::max(1, int(std::ceil(goes / 4.0f)));
  float from[3] = {a[0], a[1], a[2]};
  for (int i = 1; i <= n; ++i) {
    const float u = goes * float(i) / float(n) / len;
    float to[3] = {a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, a[2] + (b[2] - a[2]) * u};
    to[1] = GroundUnder(to, to[1]);
    if (Meets(base, soldier, from, to, hit, shoulder)) return true;
    std::copy(to, to + 3, from);
  }
  return false;
}

// Room for a man to stand there: nothing at his knees half a metre to any side. (A post inside a sandbag wall kept its man pushing at
// it for as long as he had it.)
// The walking map has the ground under these feet, not only the earth below a floor or the top of a wall beside them.
bool OnFloor(const float p[3]) {
  float g[3];
  return !botnav::Loaded() || !botnav::Nearest(p, 0.6f, g) || std::fabs(g[1] - p[1]) < 0.95f;
}
bool OffFloor(const float p[3]) { return game.on && !(sea::On() && p[1] < nav.water - 0.3f) && !OnFloor(p); }  // (who swims has his feet under it)

bool Free(uint8_t* base, uint32_t soldier, const float p[3]) {
  if (!tick || !soldier) return true;
  // (Nor under a floor, or under what lies on the ground: the walking map has the earth below some huts.)
  const float head[3] = {p[0], p[1] + 2.1f, p[2]}, foot[3] = {p[0], p[1] + 0.35f, p[2]};
  ++ground_totals.rays;
  if (float f = 1.0f; Ray(*tick, base, soldier, head, foot, &f) && f < 0.995f)
    if (const float at[3] = {p[0], head[1] + (foot[1] - head[1]) * f, p[2]}; !SoldierAt(at, soldier)) return false;
  for (int i = 0; i < 2; ++i) {
    const float dx = i ? 0.0f : 0.55f, dz = i ? 0.55f : 0.0f;
    const float from[3] = {p[0] - dx, p[1] + kKnee, p[2] - dz}, to[3] = {p[0] + dx, p[1] + kKnee, p[2] + dz};
    float f = 1.0f;
    ++ground_totals.rays;
    if (!Ray(*tick, base, soldier, from, to, &f) || f >= 0.995f) continue;
    const float at[3] = {from[0] + (to[0] - from[0]) * f, from[1], from[2] + (to[2] - from[2]) * f};
    if (!SoldierAt(at, soldier) && at[1] - GroundUnder(at, at[1] - kKnee) > 0.22f) return false;
  }
  return true;
}

// Whether somebody with his eyes there sees a man at a place.
bool InSight(uint8_t* base, uint32_t soldier, const float eye[3], const float at[3], float height = 1.1f) {
  if (!tick || !soldier) return true;
  const float to[3] = {at[0], at[1] + height, at[2]};
  float f = 1.0f;
  ++ground_totals.rays;
  return !Ray(*tick, base, soldier, eye, to, &f) || f * Dist2D(eye, to) > Dist2D(eye, to) - 0.8f;
}

// The corners of a way as this man takes them: each one has a line of his own beside the others', `lane` metres from the middle one.
// At a corner all of them swing out to its open side, in the same order, so nobody crosses another's way. Where there is no room for
// that (a door, a bridge) they come closer together, and spread again after it.
void Abreast(float lane, const float pos[3], std::vector<botnav::PathPoint>& way) {
  constexpr float kHalf = 4.5f;
  const size_t n = way.size();
  if (n < 2) return;
  std::vector<botnav::PathPoint> out;
  out.reserve(n + 6);
  std::array<float, 3> last = {pos[0], pos[1], pos[2]}, last_was = last;  // the point before, as it is now and as the map had it
  float last_share = 1.0f, gone = 0;
  const auto open = [](const float a[3], const float b[3]) { return Dist2D(a, b) < 0.3f || botnav::Straight(a, b); };
  const auto lay = [&](float x, float z, const float* like, float rx, float rz, float q[3]) {
    q[0] = x, q[1] = like[1], q[2] = z;
    if (!botnav::OnMesh(q, 0.05f)) return false;
    q[1] = GroundUnder(q, q[1]);
    const float beyond[3] = {x + rx * 0.35f, q[1], z + rz * 0.35f};
    return std::fabs(q[1] - like[1]) < 2.0f && botnav::OnMesh(beyond, 0.06f);
  };
  for (size_t i = 0; i < n; ++i) {
    const float* was = way[i].p;
    const float ax = was[0] - last_was[0], az = was[2] - last_was[2], al = std::hypot(ax, az);
    const bool goal = i + 1 == n, fixed = goal || way[i].fence || way[i + 1].fence || gone > 45.0f || al < 0.4f;
    std::array<float, 3> now = {was[0], was[1], was[2]};
    float share = fixed ? 0.0f : 1.0f;
    if (!fixed) {
      const float* after = way[i + 1].p;
      const float bx = after[0] - was[0], bz = after[2] - was[2], bl = std::max(0.01f, std::hypot(bx, bz));
      const float nx = -az / al, nz = ax / al;  // to one side of the way
      float ox = ax / al - bx / bl, oz = az / al - bz / bl;
      const float turn = std::hypot(ox, oz);
      float off = lane;
      if (turn < 0.15f) ox = nx, oz = nz;
      else ox /= turn, oz /= turn, off = std::max(0.0f, ((ox * nx + oz * nz > 0 ? lane : -lane) + kHalf) * 0.8f);
      share = 0.0f;
      for (const float k : {1.0f, 0.6f, 0.3f}) {
        float q[3];
        const float s = off * k < 0 ? -1.0f : 1.0f;
        if (std::fabs(off) < 0.2f) {
          share = 1.0f;
          break;
        }
        if (!lay(was[0] + ox * off * k, was[2] + oz * off * k, was, ox * s, oz * s, q) || !open(last.data(), q) || !open(q, after)) continue;
        std::copy(q, q + 3, now.begin()), share = k;
        break;
      }
    }
    if (share == 0.0f && !open(last.data(), now.data()) && !out.empty()) last = last_was, std::copy(last.begin(), last.end(), out.back().p);
    // A long stretch between two narrow places: they spread on it.
    if (al > 14.0f && gone < 45.0f && !way[i].fence) {
      const float nx = -az / al, nz = ax / al;
      const auto between = [&](float along) {
        for (const float k : {1.0f, 0.5f}) {
          float q[3];
          const float u = along / al, like[3] = {last_was[0] + ax * u, last_was[1] + (was[1] - last_was[1]) * u, last_was[2] + az * u}, off = lane * k, s = off < 0 ? -1.0f : 1.0f;
          if (std::fabs(off) < 0.4f) return;
          if (!lay(like[0] + nx * off, like[2] + nz * off, like, nx * s, nz * s, q) || !open(last.data(), q) || !open(q, now.data())) continue;
          botnav::PathPoint p;
          std::copy(q, q + 3, p.p), out.push_back(p), std::copy(q, q + 3, last.begin());
          return;
        }
      };
      if (last_share < 0.5f && i) between(6.0f);
      if (share < 0.5f && !goal) between(al - 5.0f);
    }
    botnav::PathPoint p = way[i];
    std::copy(now.begin(), now.end(), p.p);
    out.push_back(p);
    last = now, last_was = {was[0], was[1], was[2]}, last_share = share, gone += al;
    ground_totals.wide += share > 0.5f;
  }
  way.swap(out);
}

// Round what stands on the way and the walking map does not know. As far as the man gets until his next plan. `to_station`: the way ends
// at a station, which he goes right up to, so its last two metres are not looked at.
void Bend(uint8_t* base, uint32_t soldier, int index, bool to_station, const float pos[3], std::vector<botnav::PathPoint>& way) {
  float from[3] = {pos[0], pos[1], pos[2]}, left = 30.0f, met[3];
  int put_in = 0;
  const auto open = [](const float a[3], const float b[3]) { return Dist2D(a, b) < 0.3f || botnav::Straight(a, b); };
  const auto clear = [&](const float a[3], const float b[3]) { return open(a, b) && !FirstMet(base, soldier, a, b, 1e9f, met); };
  const auto lay = [&](float x, float y, float z, float q[3]) {
    q[0] = x, q[1] = y, q[2] = z;
    if (!botnav::OnMesh(q, 0.08f)) return false;
    q[1] = GroundUnder(q, y);
    return true;
  };
  const auto insert = [&](size_t i, const float q[3]) {
    botnav::PathPoint p;
    std::copy(q, q + 3, p.p);
    way.insert(way.begin() + std::ptrdiff_t(i), p);
    left -= Dist2D(from, q), std::copy(q, q + 3, from);
  };
  for (size_t i = 0; i < way.size() && left > 0; ++i) {
    const float to[3] = {way[i].p[0], way[i].p[1], way[i].p[2]}, len = Dist2D(from, to);
    float hit[3];
    int shoulder = 0;
    const float reach = i + 1 == way.size() ? std::min(len - (to_station ? 2.0f : 0.4f), left) : std::min(len, left);
    if (way[i].fence || put_in >= 5 || !FirstMet(base, soldier, from, to, reach, hit, &shoulder)) {
      std::copy(to, to + 3, from), left -= len;
      continue;
    }
    const float dx = (to[0] - from[0]) / len, dz = (to[2] - from[2]) / len, nx = -dz, nz = dx;
    const float first = shoulder ? -float(shoulder) : index / 2 % 2 ? 1.0f : -1.0f;
    bool round = false;
    for (int k = 0; k < 8 && !round; ++k) {
      const float side = (k % 2 ? -first : first) * std::array<float, 4>{0.9f, 1.5f, 2.2f, 3.1f}[size_t(k / 2)];
      float q[3], s[3], on[3];
      if (!lay(hit[0] + dx * 0.4f + nx * side, hit[1], hit[2] + dz * 0.4f + nz * side, q)) continue;
      const float u = std::min(1.0f, 2.5f / std::max(0.1f, Dist2D(q, to)));
      for (int j = 0; j < 3; ++j) on[j] = q[j] + (to[j] - q[j]) * u;
      on[1] = GroundUnder(on, on[1]);
      if (!open(q, to) || Meets(base, soldier, q, on, met)) continue;
      if (clear(from, q)) {  // past it on that side in one go
        insert(i, q), round = true;
      } else if (lay(hit[0] - dx * 1.0f + nx * side, hit[1], hit[2] - dz * 1.0f + nz * side, s) && clear(from, s) && clear(s, q)) {
        insert(i, s), insert(++i, q), round = true;  // out to that side first: he stands right before it
      }
    }
    if (round) ++put_in, ++ground_totals.bent;
    else ++ground_totals.shut, std::copy(to, to + 3, from), left -= len;  // (what holds it is left to its own ways of getting free)
  }
}

// Something stands right before him that a ray meets: his next way goes round it, and the ground there stays open for the others.
bool Known(uint8_t* base, uint32_t soldier, const float pos[3], const float to[3]) {
  if (!game.on) return false;
  const float len = std::max(0.2f, Dist2D(pos, to)), u = std::min(1.0f, 1.6f / len), on[3] = {pos[0] + (to[0] - pos[0]) * u, pos[1] + (to[1] - pos[1]) * u, pos[2] + (to[2] - pos[2]) * u};
  float hit[3];
  wary = pos;
  const bool meets = Meets(base, soldier, pos, on, hit);
  wary = nullptr;
  return meets;
}

// A step in the ground right before a man who runs at it: up to a metre high and too steep to walk up. He jumps it, as a player does. The
// walking map takes a step of half a metre for even ground, and men were held before such steps at Wake Island's fourth base.
bool Jumps(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3]) {
  if (!game.on || bot.path.empty() || bot.ads || std::hypot(bot.forward, bot.strafe) < 0.5f || Swims(pos)) return false;
  const Actor* self = ActorOf(bot.player);
  const float len = Dist2D(pos, bot.path.front().data());
  if (!self || len < 0.4f) return false;
  const float reach = std::clamp(self->speed * 0.3f, 0.7f, 1.8f), dx = (bot.path.front()[0] - pos[0]) / len, dz = (bot.path.front()[2] - pos[2]) / len;
  const float on[3] = {pos[0] + dx * reach, pos[1] + 0.4f, pos[2] + dz * reach};
  const float past[3] = {pos[0] + dx * (reach + 0.5f), pos[1] + 0.5f, pos[2] + dz * (reach + 0.5f)};
  float g[3], h[3];
  const float up = std::max(botnav::Nearest(on, 0.3f, g) ? g[1] - pos[1] : 0.0f, botnav::Nearest(past, 0.3f, h) ? h[1] - pos[1] : 0.0f);
  if (up < 0.3f || up > 1.0f) return false;
  // How steep it is: how much farther a ray gets 24 cm higher. Up to 50 degrees a soldier walks. (Not lower: the ground rises a little
  // before most steps, and a ray 10 cm over it met that.)
  const auto gets = [&](float up) {
    const float from[3] = {pos[0], pos[1] + up, pos[2]}, to[3] = {pos[0] + dx * (reach + 0.4f), pos[1] + up, pos[2] + dz * (reach + 0.4f)};
    float f = 1.0f;
    ++ground_totals.rays;
    if (!Ray(ctx, base, soldier, from, to, &f) || f >= 0.995f) return 1e9f;
    const float at[3] = {from[0] + (to[0] - from[0]) * f, from[1], from[2] + (to[2] - from[2]) * f};
    return SoldierAt(at, soldier) ? -1.0f : f * (reach + 0.4f);
  };
  const float low = gets(0.24f), high = gets(0.48f);
  if (low < 0 || high < 0 || low > 1e8f) return false;
  if (high > 1e8f) {  // (one of less than half a metre)
    const float mid = gets(0.36f);
    if (mid < 0 || mid - low > 0.1f) return false;
  } else if (high - low > 0.2f) return false;
  if (gets(1.2f) < 1e8f) return false;  // (a wall)
  ++ground_totals.jumps;
  return true;
}

// (The audit) What stands before a man who is held, 1.4 m on: how far a ray gets at seven heights, "-" where it meets nothing, "s" a soldier.
std::string Before(uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3], const float to[3]) {
  if (!game.on || !tick) return "";
  const float len = std::max(0.05f, Dist2D(pos, to)), dx = (to[0] - pos[0]) / len, dz = (to[2] - pos[2]) / len;
  std::string out = Known(base, soldier, pos, to) ? ", a ray meets something, before it" : ", before it";
  for (const float h : {0.12f, 0.24f, 0.36f, 0.48f, 0.8f, 1.2f, 1.6f}) {
    const float from[3] = {pos[0], pos[1] + h, pos[2]}, on[3] = {pos[0] + dx * 1.4f, pos[1] + h, pos[2] + dz * 1.4f};
    float f = 1;
    if (!Ray(*tick, base, soldier, from, on, &f) || f >= 0.995f) out += " -";
    else {
      const float at[3] = {from[0] + (on[0] - from[0]) * f, from[1], from[2] + (on[2] - from[2]) * f};
      out += SoldierAt(at, soldier) ? " s" : fmt::format(" {:.2f}", f * 1.4f);
    }
  }
  float g[3];
  const float there[3] = {pos[0] + dx * 0.8f, pos[1], pos[2] + dz * 0.8f};
  const Actor* self = ActorOf(bot.player);
  const Task* t = TaskOf(bot);
  float side = 1e9f;  // the nearest other soldier
  for (const Actor& a : actors)
    if (a.player != bot.player && !a.vehicle) side = std::min(side, Dist2D(a.pos, pos));
  out += fmt::format(" [{:.1f} m/s, forward {:.1f} strafe {:.1f} yaw {:.2f} way {:.2f}, stucks {}, {}{}{}{}, job {}{}, next man {:.1f} m, {}]", self ? self->speed : -1.0f, bot.forward, bot.strafe, bot.yaw, YawTo(pos, to),
                     bot.stucks, bot.target ? "target " : "", bot.sprint ? "sprint " : "", bot.fire ? "fire " : "", bot.weapon_slot, t ? int(t->job) : -1, t && t->stands ? " stands" : "", side, bot.steer_why);
  out += botnav::Nearest(there, 0.3f, g) ? fmt::format(", the map's ground there {:.2f} up, here {:.2f}", g[1] - pos[1], GroundUnder(pos, pos[1]) - pos[1]) : ", no map there";
  return out;
}

// The front of a group: how dear the ground is for this man. Each has a line of his own beside the group's way, up to nine metres off it,
// and the ground there costs him less than the middle: between trees and rocks the ways part by that, where Abreast finds no room.
struct Lane {
  const std::vector<std::array<float, 3>>* line = nullptr;
  float want = 0;
  float Cost(const float p[3]) const {
    if (!line || line->size() < 2) return 1.0f;
    float best = 1e9f, off = 0;
    for (size_t i = 1; i < line->size(); ++i) {
      const float *a = (*line)[i - 1].data(), *b = (*line)[i].data();
      const float dx = b[0] - a[0], dz = b[2] - a[2], ll = dx * dx + dz * dz, x = p[0] - a[0], z = p[2] - a[2];
      const float u = ll > 0.01f ? std::clamp((x * dx + z * dz) / ll, 0.0f, 1.0f) : 0.0f, ex = x - dx * u, ez = z - dz * u, d = ex * ex + ez * ez;
      if (d < best) best = d, off = (dx * ez - dz * ex > 0 ? 1.0f : -1.0f) * std::sqrt(d);
    }
    const float taper = std::clamp((Dist2D(p, line->back().data()) - 8.0f) / 20.0f, 0.0f, 1.0f);
    return 1.0f + std::min(0.9f, std::fabs(off - want * taper) * 0.07f);
  }
};
Lane LaneOf(const Bot& bot) {
  const Task* t = game.on ? TaskOf(bot) : nullptr;
  if (!t || !t->goes || t->round || !bot.errand || bot.errand_vehicle || bot.plan_move || (t->job != Job::kPush && t->job != Job::kArm)) return {};
  return {&game.group[size_t(t->station)].line, t->lane * 2.0f};
}

// A way as the man walks it (Think, when it has been planned over the walking map).
void Walks(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3], std::vector<botnav::PathPoint>& way) {
  if (!game.on || way.empty()) return;
  tick = &ctx;
  ++ground_totals.ways;
  if (const Task* t = TaskOf(bot); t && bot.errand && !bot.errand_vehicle && !bot.plan_move && Dist2D(pos, way.back().p) > 12.0f) Abreast(t->goes ? t->lane : float(bot.index / 2 % 5 - 2) * 1.6f, pos, way);
  const Task* t = TaskOf(bot);
  wary = bot.stucks > 0 ? pos : nullptr;
  Bend(base, soldier, bot.index, t && (t->job == Job::kArm || t->job == Job::kDisarm), pos, way);
  wary = nullptr;
}

// The way from here to there over the walking map, and how long it is. 0: none.
float WayLength(const float from[3], const float to[3], const botnav::CostFn& cost, std::vector<botnav::PathPoint>& way) {
  bool all = false;
  int miss = 0;
  way.clear();
  if (!botnav::Loaded() || !botnav::FindPath(from, to, cost, &way, &all, &miss) || !all) return 0;
  float length = 0;
  const float* last = from;
  for (const botnav::PathPoint& q : way) length += Dist2D(last, q.p), last = q.p;
  return length;
}

// A second way from a place to a station that keeps off the first one and is not a quarter longer: `via` is where the two lie furthest
// apart. Every third man of a group goes there first.
bool OtherWay(int team, const float from[3], const float to[3], const std::vector<botnav::PathPoint>& one, float direct, std::array<float, 3>& via) {
  std::vector<botnav::PathPoint> two;
  if (direct < 30.0f) return false;
  std::vector<std::array<float, 3>> line;
  const float* last = from;
  for (const botnav::PathPoint& q : one) {
    const int n = std::max(1, int(Dist2D(last, q.p) / 4.0f));
    for (int i = 1; i <= n; ++i) line.push_back({last[0] + (q.p[0] - last[0]) * float(i) / float(n), q.p[1], last[2] + (q.p[2] - last[2]) * float(i) / float(n)});
    last = q.p;
  }
  const auto off = [&](const float p[3]) {
    float d = 1e9f;
    for (const auto& q : line) d = std::min(d, Dist2D(q.data(), p));
    return d;
  };
  const float length = WayLength(from, to, [&](const float*, const float* b) { return Closed(team, b) * (Dist2D(b, from) > 10.0f && Dist2D(b, to) > 12.0f && off(b) < 9.0f ? 3.0f : 1.0f); }, two);
  if (length <= 0 || length > direct * 1.25f) return false;
  float best = 10.0f;
  last = from;
  for (const botnav::PathPoint& q : two) {
    const int n = std::max(1, int(Dist2D(last, q.p) / 4.0f));
    for (int i = 1; i <= n; ++i) {
      const float u = float(i) / float(n), p[3] = {last[0] + (q.p[0] - last[0]) * u, last[1] + (q.p[1] - last[1]) * u, last[2] + (q.p[2] - last[2]) * u};
      if (const float d = off(p); d > best) best = d, via = {p[0], p[1], p[2]};
    }
    last = q.p;
  }
  if (best <= 10.0f) return false;
  ++ground_totals.others;
  return true;
}

// Places for a group to wait at, about where its first man stopped: out of the station's sight if there are any, a few steps apart, and
// no nearer to the station than he is.
std::vector<std::array<float, 3>> Shelters(uint8_t* base, uint32_t soldier, int team, const float at[3], const float station[3]) {
  struct Found { std::array<float, 3> p; float worth; };
  std::vector<Found> found;
  const float whole = Dist2D(at, station), eye[3] = {station[0], station[1] + 1.7f, station[2]};
  for (int k = 0; k < 26; ++k) {
    const float r = 2.5f + 14.0f * std::sqrt((float(k) + 0.5f) / 26.0f), a = 2.39996f * float(k);  // evenly over a round place
    float p[3] = {at[0] + std::cos(a) * r, at[1], at[2] + std::sin(a) * r}, on[3];
    if (!botnav::Nearest(p, 1.2f, on) || Dist2D(on, station) < whole - 4.0f || std::fabs(on[1] - at[1]) > 4.0f || !Dry(on) || !Footing(on) || !rr::may_be(team, on[0], on[2], 3.0f)) continue;
    if (!botnav::Straight(at, on) || !Free(base, soldier, on)) continue;
    found.push_back({{on[0], on[1], on[2]}, (InSight(base, soldier, eye, on) ? 0.0f : 4.0f) - 0.08f * r + Rand01()});
  }
  std::sort(found.begin(), found.end(), [](const Found& x, const Found& y) { return x.worth > y.worth; });
  std::vector<std::array<float, 3>> out;
  for (const Found& f : found)
    if (out.size() < 14 && std::none_of(out.begin(), out.end(), [&](const auto& q) { return Dist2D(q.data(), f.p.data()) < 3.2f; })) out.push_back(f.p);
  ground_totals.shelters += int(out.size());
  return out;
}

// The places to defend a station from, worked out once for each base, a few of them a second: behind the sandbags and wherever else a
// man has something before his knees and sees where the others come in; some of them see the station itself.
struct Post {
  std::array<float, 3> at{};
  float faces = 0, worth = 0;
  bool station = false;
};
struct Posts {
  std::vector<Post> best;
  std::vector<std::array<float, 3>> ways;  // where the attackers come in, 25 to 45 m from the station
  int next = 0;
} posts[2];
constexpr int kPostsWanted = 10, kLooked = 60;

void Scout(uint8_t* base, uint32_t soldier, int k) {
  Posts& all = posts[k];
  const rr::Base& b = game.now.plan->bases[size_t(game.now.round->base)];
  const float* at = Stations()[size_t(k)].at;
  const int side = game.now.round->defenders();
  std::vector<std::array<float, 3>> bags;
  for (const rr::Put& p : b.puts)
    if (p.what == "bag")
      if (const float q[3] = {p.at.x, p.at.y, p.at.z}; Dist2D(q, at) < 12.0f) bags.push_back({q[0], q[1], q[2]});
  const int whole = int(bags.size()) + kLooked;
  if (all.next >= whole || !soldier || !botnav::Loaded()) return;
  if (all.ways.empty()) {
    for (const rr::Spot* s : {&b.attack.front(), &b.attack.back()}) {
      std::vector<botnav::PathPoint> way;
      const std::array<float, 3> from = Place(*s);
      if (WayLength(from.data(), at, [&](const float*, const float* q) { return Closed(game.now.round->attackers, q); }, way) <= 0) continue;
      const float* last = from.data();
      for (const botnav::PathPoint& q : way) {
        for (int i = 1; i <= 24; ++i) {
          const float u = float(i) / 24.0f;
          const std::array<float, 3> p = {last[0] + (q.p[0] - last[0]) * u, last[1] + (q.p[1] - last[1]) * u, last[2] + (q.p[2] - last[2]) * u};
          if (const float d = Dist2D(p.data(), at); d < 24.0f || d > 46.0f || std::any_of(all.ways.begin(), all.ways.end(), [&](const auto& w) { return Dist2D(w.data(), p.data()) < 9.0f; })) continue;
          all.ways.push_back({p[0], GroundUnder(p.data(), p[1]), p[2]});
        }
        last = q.p;
      }
    }
    if (all.ways.empty()) all.ways.push_back({at[0] + (b.attack[0].x - at[0]) * 0.4f, at[1], at[2] + (b.attack[0].z - at[2]) * 0.4f});
    if (all.ways.size() > 5) all.ways.resize(5);
  }
  for (int tries = 0; tries < 6 && all.next < whole; ++tries) {
    const int i = all.next++;
    float p[3], on[3];
    if (i < int(bags.size())) {  // behind a sandbag, on the station's side of it
      const float d = std::max(0.5f, Dist2D(bags[size_t(i)].data(), at));
      for (int j = 0; j < 3; ++j) p[j] = bags[size_t(i)][size_t(j)] + (at[j] - bags[size_t(i)][size_t(j)]) * std::min(1.0f, 1.25f / d);
    } else {
      const int c = i - int(bags.size());
      const float r = std::array<float, 5>{6.0f, 10.0f, 14.0f, 19.0f, 24.0f}[size_t(c / 12)] + Rand01() * 2.0f, a = kPi / 6 * float(c % 12) + Rand01() * 0.4f;
      p[0] = at[0] - std::sin(a) * r, p[1] = at[1], p[2] = at[2] + std::cos(a) * r;
    }
    if (!botnav::Nearest(p, 1.2f, on) || std::fabs(on[1] - at[1]) > 6.0f || !rr::may_be(side, on[0], on[2], 2.0f) || !Footing(on) || !Free(base, soldier, on)) continue;
    const float eye[3] = {on[0], on[1] + 1.55f, on[2]};
    const std::array<float, 3>* sees = nullptr;
    int in_view = 0;
    for (const auto& w : all.ways)
      if (InSight(base, soldier, eye, w.data())) {
        ++in_view;
        if (!sees || Dist2D(w.data(), on) < Dist2D(sees->data(), on)) sees = &w;
      }
    if (!sees) continue;
    Post post;
    post.at = {on[0], on[1], on[2]}, post.faces = YawTo(on, sees->data());
    const float before[3] = {on[0] - std::sin(post.faces) * 1.8f, on[1], on[2] + std::cos(post.faces) * 1.8f};
    float hit[3];
    const bool cover = Meets(base, soldier, on, before, hit);  // (it sees over it: `sees`)
    post.station = InSight(base, soldier, eye, at, 0.9f);
    post.worth = float(std::min(in_view, 3)) + (cover ? 2.5f : 0.0f) + (post.station ? 0.8f : 0.0f) - 0.03f * Dist2D(on, at);
    if (Post* had = [&]() -> Post* { for (Post& q : all.best) if (Dist2D(q.at.data(), on) < 3.6f) return &q; return nullptr; }(); had) {
      if (had->worth < post.worth) *had = post;
      continue;
    }
    all.best.push_back(post);
    if (int(all.best.size()) > kPostsWanted) {  // the worst goes, but four that see the station stay
      const int seeing = int(std::count_if(all.best.begin(), all.best.end(), [](const Post& q) { return q.station; }));
      size_t worst = all.best.size();
      for (size_t q = 0; q < all.best.size(); ++q)
        if ((!all.best[q].station || seeing > 4) && (worst == all.best.size() || all.best[q].worth < all.best[worst].worth)) worst = q;
      if (worst < all.best.size()) all.best.erase(all.best.begin() + std::ptrdiff_t(worst));
    }
  }
  if (all.next >= whole) {
    ground_totals.posts += int(all.best.size());
    if (AuditOn()) {
      std::string places;
      for (const Post& q : all.best) places += fmt::format(" {:.0f},{:.0f}{}", q.at[0], q.at[2], q.station ? "*" : "");
      REXLOG_INFO("BF bots rush posts: base {} {}: {} of {} places looked at, {} ways in:{}", game.now.round->base + 1, k ? "B" : "A", all.best.size(), whole, all.ways.size(), places);
    }
  }
}
