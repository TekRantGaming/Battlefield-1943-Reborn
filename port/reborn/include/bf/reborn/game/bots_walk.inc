// A bot's walk between its thoughts (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, after Think.
//
// Think runs 4 times a second. At a run a bot covers 1.2 to 1.8 m in that time, and a point of its way counted as reached
// only within 0.8 m of it: a bot ran past the point, turned round for it, ran past it again, and so on: a circle. It also ran
// only the way it faced, so each turn was an arc of 2 m and more. Here the way is followed every tick, a point that was passed
// is done, and the legs go where the way goes while the body still turns.
namespace fresh {

bool Passed(const float from[3], const float to[3], const float pos[3], float reach) {
  if (std::fabs(pos[1] - to[1]) > 2.5f) return false;
  if (Dist2D(pos, to) < reach) return true;
  const float dx = to[0] - from[0], dz = to[2] - from[2], len = std::sqrt(dx * dx + dz * dz);
  if (len < 0.3f) return false;
  const float px = pos[0] - from[0], pz = pos[2] - from[2];
  const float along = (px * dx + pz * dz) / len, aside = std::fabs(px * dz - pz * dx) / len;
  return along >= len - 0.15f && along < len + 3.0f && aside < 1.2f;
}

// Open ground from here to a vehicle it wants, 20 m at most: at knee and chest height, up to where its hull begins. (The mesh
// keeps ways clear of vehicles, so a route to one ends some metres short of it, or on its other side.)
bool OpenTo(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float pos[3], const float to[3]) {
  const float d = Dist2D(pos, to);
  if (d > 20.0f || std::fabs(to[1] - pos[1]) > 2.0f) return false;
  const float k = std::max(0.0f, d - 4.0f) / d;
  for (const float h : {0.6f, 1.4f}) {
    const float a[3] = {pos[0], pos[1] + h, pos[2]}, b[3] = {pos[0] + (to[0] - pos[0]) * k, pos[1] + (to[1] - pos[1]) * k + h, pos[2] + (to[2] - pos[2]) * k};
    float f = 1.0f;
    if (Ray(ctx, base, soldier, a, b, &f) && f < 0.99f) return false;
  }
  return true;
}

// A way over the mesh turns at the corners themselves, 0.4 m from the wall, and a soldier that runs is wider than that: he hangs
// on sandbags, posts and door frames. The next corners are taken 0.35 m further out where there is room for it.
void RoundCorners(const float pos[3], std::vector<botnav::PathPoint>& way) {
  const float* before = pos;
  for (size_t i = 0; i + 1 < way.size() && i < 6; before = way[i].p, ++i) {
    if (way[i].fence || way[i + 1].fence) continue;
    float* p = way[i].p;
    const float* after = way[i + 1].p;
    const float ax = p[0] - before[0], az = p[2] - before[2], bx = after[0] - p[0], bz = after[2] - p[2];
    const float al = std::hypot(ax, az), bl = std::hypot(bx, bz);
    if (al < 0.3f || bl < 0.3f) continue;
    const float ox = ax / al - bx / bl, oz = az / al - bz / bl, ol = std::hypot(ox, oz);
    if (ol < 0.15f) continue;  // nearly straight on
    for (const float out : {0.35f, 0.18f}) {
      const float q[3] = {p[0] + ox / ol * out, p[1], p[2] + oz / ol * out};
      if (!botnav::OnMesh(q, 0.05f) || !botnav::Straight(before, q) || !botnav::Straight(q, after)) continue;
      p[0] = q[0], p[2] = q[2];
      break;
    }
  }
}

// Spots that hold bots fast: the second one held within 3 m of an earlier one says that it is the place and not the moment.
std::vector<std::array<float, 3>> held_places;  // of this level: BotsLevelChange empties it
bool Trap(const float pos[3]) {
  for (const auto& h : held_places)
    if (Dist2D(h.data(), pos) < 3.0f && std::fabs(h[1] - pos[1]) < 3.0f) return true;
  if (held_places.size() < 512) held_places.push_back({pos[0], pos[1], pos[2]});
  return false;
}

// Over a sandbag wall or out of a trench with a jump. `ahead` is how far off the thing is that holds the bot at the waist. Only with
// free air over it from the chest up, and ground that the walking map knows behind it. A spot that failed is not tried again.
std::unordered_set<uint64_t> no_vault;  // of this level: BotsLevelChange empties it
struct VaultTotals {
  int tried = 0, over = 0;
} vault_totals;
bool CanVault(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float pos[3], float fx, float fz, float ahead) {
  if (!On(kWalk) || !botnav::Loaded() || no_vault.count(CellKey(CellOf(pos[0] + fx), CellOf(pos[2] + fz)))) return false;
  const float past = ahead + 1.4f;
  for (const float y : {1.2f, 1.7f, 2.4f}) {
    const float from[3] = {pos[0], pos[1] + y, pos[2]}, to[3] = {pos[0] + fx * past, pos[1] + y, pos[2] + fz * past};
    float f = 1.0f;
    if (Ray(ctx, base, soldier, from, to, &f) && f < 0.99f) return false;
  }
  const float top[3] = {pos[0] + fx * past, pos[1] + 1.6f, pos[2] + fz * past}, down[3] = {top[0], pos[1] - 1.2f, top[2]};
  float f = 1.0f;
  if (!Ray(ctx, base, soldier, top, down, &f) || f > 0.99f) return false;
  const float land[3] = {top[0], top[1] + (down[1] - top[1]) * f, top[2]};
  return land[1] - pos[1] < 1.1f && botnav::OnMesh(land, 0.3f);
}

// Arrived: over the place, not under it. (Under the flag on Iwo Jima's tower a bot stood for a minute, two floors too low.)
bool There(const float pos[3], const float goal[3]) {
  return Dist2D(pos, goal) < 1.5f && (!On(kWalk) || std::fabs(pos[1] - goal[1]) < 2.2f);
}

// Where a bot falls although its way leads on at the same height, the map has a floor that is none. Told for the builder
// (scripts/r2d/bot_holes.txt), which cannot see it: its rays are stopped there.
void Falls(Bot& bot, const float pos[3], Clock::time_point now) {
  if (!AuditOn()) return;
  struct Last {
    float at[3], y;
    Clock::time_point when;
    bool level;
  };
  static std::unordered_map<uint32_t, Last> last;
  Last& l = last[bot.player];
  if (std::fabs(pos[1] - l.y) < 0.03f) std::copy(pos, pos + 3, l.at), l.when = now, l.level = bot.path_mesh && !bot.path.empty() && std::fabs(bot.path.front()[1] - pos[1]) < 1.2f && now >= bot.detour_until;
  l.y = pos[1];
  if (!l.level || l.at[1] - pos[1] < 2.5f) return;
  l.level = false;
  if (now - l.when < std::chrono::milliseconds(1500) && Dist2D(l.at, pos) < 6.0f && botnav::OnMesh(l.at, 0.3f))
    REXLOG_INFO("BF bots walk: {} fell at {:.1f} {:.1f} {:.1f}, down to {:.1f} {:.1f} {:.1f}", bot.name, l.at[0], l.at[1], l.at[2], pos[0], pos[1], pos[2]);
}

void DropPassed(Bot& bot, const float pos[3]) {
  bot.walk_tight = false;
  while (!bot.path.empty() && Passed(bot.path_from, bot.path.front().data(), pos, bot.path_mesh ? 0.8f : 1.4f)) {
    // (A corner is done when the next leg is open from here: a bot that cut a doorway's corner pushed at the wall beside it.)
    if (bot.path_mesh && bot.path.size() > 1 && Dist2D(pos, bot.path.front().data()) > 0.25f && !botnav::Straight(pos, bot.path[1].data())) {
      bot.walk_tight = true;
      break;
    }
    std::copy(bot.path.front().begin(), bot.path.front().end(), bot.path_from);
    bot.path.erase(bot.path.begin());
    if (!bot.path_fence.empty()) bot.path_fence.erase(bot.path_fence.begin());
  }
}

void Steer(Bot& bot, const float pos[3], Clock::time_point now) {
  if (!bot.walk) return;
  float want = bot.detour_yaw;
  if (now >= bot.detour_until) {
    DropPassed(bot, pos);
    const float* to = bot.path.empty() ? bot.goal_pos : bot.path.front().data();
    want = YawTo(pos, to);
    float aim[3] = {0.0f, pos[1], 0.0f};
    if (bot.path_mesh && !bot.path.empty() &&
        brain::LegPursuit(bot.path_from[0], bot.path_from[2], to[0], to[2], pos[0], pos[2], 0.5f, 2.0f, &aim[0], &aim[2]))
      want = YawTo(pos, aim);
    want = WrapAngle(want + bot.walk_dodge);
    if (bot.path.empty() && Dist2D(pos, bot.goal_pos) < 0.8f && There(pos, bot.goal_pos)) {
      bot.forward = bot.strafe = 0;
      return;
    }
  }
  if (!bot.walk_faces) {
    // It looks a little ahead on its way: round the corner before it is there.
    bot.want_yaw = want;
    if (now >= bot.detour_until && bot.path.size() > 1) {
      const float left = Dist2D(pos, bot.path.front().data());
      if (left < 3.0f) {
        const float next = YawTo(bot.path.front().data(), bot.path[1].data());
        bot.want_yaw = WrapAngle(want + std::clamp(WrapAngle(next - want), -1.2f, 1.2f) * (1.0f - left / 3.0f));
      }
    }
    if (now >= bot.detour_until) bot.want_yaw = WrapAngle(bot.want_yaw + Glance(bot, now));
  }
  const float rel = WrapAngle(want - bot.yaw);
  bot.forward = bot.walk_speed * std::cos(rel);
  bot.strafe = bot.walk_speed * std::sin(rel);
  if (std::fabs(rel) > 0.7f) bot.sprint = false;
  if (bot.walk_tight) bot.forward *= 0.6f, bot.strafe *= 0.6f, bot.sprint = false;
}

}  // namespace fresh
