// What the bots miss (docs/r2d/bots.md): a check of its own, by rays of its own, that changes nothing in what a bot does. A
// part of Reborn's bots.cpp, in its nameless namespace. BF_BOT_AUDIT=1 or bf_bots_audit; a report every 30 s.
//
// One bot a tick: which enemies on foot within 60 m stand in plain sight of its eyes, whatever way it looks, for how long, and
// what kept it from shooting. And its way: how much of the time it goes round in circles, or stands about.
namespace fresh {

struct Watched {
  Clock::time_point since{}, last{};
  float dist = 0;
  bool in_view = false, spotted = false, fired = false;
  double spot_s = 0, fire_s = 0;
  std::string held;  // what held it back when last looked at
};
struct WayWatch {
  std::deque<std::array<float, 3>> at;  // x, z, seconds
  double next = 0;
  bool circling = false;
};
struct WatchTotals {
  std::map<std::string, std::array<double, 3>> held;  // seconds in plain sight by reason, by distance: 15, 30, 60 m
  int seen[3] = {}, spotted[3] = {}, fired[3] = {}, never[3] = {};  // sightings of 1.5 s and more
  double spot_s[3] = {}, fire_s[3] = {};
  std::map<std::string, int> never_why;
  double on_foot = 0, circling = 0, standing = 0, walking = 0;
  std::map<std::string, double> circle_why;
  int boards = 0, circles = 0;
  double board_far = 0;
} watch_totals;
std::map<std::pair<uint32_t, uint32_t>, Watched> watched;
std::unordered_map<uint32_t, WayWatch> ways;
std::unordered_map<uint32_t, Clock::time_point> watched_at;

int Ring(float d) { return d < 15 ? 0 : d < 30 ? 1 : 2; }

void EndSighting(const Watched& w) {
  const double lasted = std::chrono::duration<double>(w.last - w.since).count();
  if (lasted < 1.5) return;
  const int k = Ring(w.dist);
  WatchTotals& t = watch_totals;
  ++t.seen[k];
  if (w.spotted) ++t.spotted[k], t.spot_s[k] += w.spot_s;
  if (w.fired) ++t.fired[k], t.fire_s[k] += w.fire_s;
  else ++t.never[k], ++t.never_why[w.held];
}

std::string HeldBack(const uint8_t* base, const Bot& bot, const Actor& a, const float eye[3], Clock::time_point now) {
  const uint32_t ctl = Load32(base, bot.player + 312), so = Load32(base, bot.player + 288);
  if (ctl && ctl != so) {
    if (now - bot.fired_at < std::chrono::milliseconds(700)) return "firing";
    return "sits in the " + VehicleName(base, ctl) + (Load32(base, bot.player + 292) == 0 ? ", driving" : ", another seat");
  }
  if (bot.standing) return "stands in a boat";
  if (now < bot.gren_until) return "throws a grenade";
  if (*bot.doing) return bot.doing;
  const brain::Tuning& t = Tune();
  const float off = std::fabs(WrapAngle(YawTo(eye, a.pos) - bot.yaw));
  const Bot::Contact* c = nullptr;
  for (const Bot::Contact& k : bot.contacts)
    if (k.player == a.player) c = &k;
  if (!c || !c->spotted) {
    if (off > t.fov_peripheral * 0.5f) return c ? "behind it, heard" : "behind it";
    if (off > t.fov_h * 0.5f) return c ? "corner of its eye, noticing" : "corner of its eye";
    return c ? (c->visible ? "in view, noticing" : "in view, heard only") : "in view, not noticed";
  }
  if (bot.target != a.player) return bot.target ? "fights another" : "spotted, not taken on";
  if (now < c->react_at) return "reacting";
  if (now - bot.fired_at < std::chrono::milliseconds(700)) return "firing";
  if (!bot.held_ok || now < bot.switch_done) return "changes its weapon";
  if (bot.fire) return "aim not on it";
  if (now < bot.burst_pause_until) return "between bursts";
  return "holds its fire";
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_BOT_TRACE=1 (with BF_BOT_AUDIT=1): every two seconds who holds which flag, and of each bot its side, its place, what it sits in and
// the flag it goes for, in one line. scripts/r2d/conquest_rounds.py draws them on the map.
void Trace(const uint8_t* base, Clock::time_point now) {
  static const bool on = std::getenv("BF_DEV_BOT_TRACE") != nullptr;
  static Clock::time_point next{};
  if (!on || now < next || g.flags.empty()) return;
  next = now + std::chrono::seconds(2);
  std::string all;
  for (size_t i = 0; i < g.flags.size(); ++i)
    if (const Flag& f = g.flags[i]; f.takeable) all += fmt::format(" {}@{:.0f},{:.0f}={}", i, f.pos[0], f.pos[2], FlagOwner(base, f));
  all += " |";
  for (const Bot& b : g.bots) {
    const Actor* a = ActorOf(b.player);
    if (!a) continue;
    std::string rides = a->vehicle ? VehicleName(base, a->vehicle) : "-";
    std::replace(rides.begin(), rides.end(), ' ', '_');
    all += fmt::format(" {}:{}:{:.0f},{:.0f},{:.0f}:{}:{}{}{}", b.index, a->team, a->pos[0], a->pos[2], a->pos[1], rides, b.goal, b.enemy ? "*" : "", b.stucks >= 2 ? "!" : "");
  }
  REXLOG_INFO("BF bots trace:{}", all);
}
#endif

void Watch(PPCContext& ctx, uint8_t* base, Clock::time_point now) {
#if defined(BF_DEV_TOOLS)
  Trace(base, now);
#endif
  WatchShells(base, now);
  if (g.bots.empty() || actors.empty()) return;
  static size_t turn = 0;
  const Bot& bot = g.bots[turn++ % g.bots.size()];
  const auto was = watched_at.find(bot.player);
  const double el = was == watched_at.end() ? 0.0 : std::min(1.0, std::chrono::duration<double>(now - was->second).count());
  watched_at[bot.player] = now;
  const uint32_t so = Readable(bot.player, 0x140) ? Load32(base, bot.player + 288) : 0;
  float pos[3];
  const Actor* self = ActorOf(bot.player);
  const bool there = so && self && Readable(so, 0x140) && CachedPosition(ctx, base, so, pos);
  // Its way: a place each half second, 12 s of them. In a circle: 20 m or more walked, two whole turns the same way round, and
  // all of it within 9 m.
  WayWatch& way = ways[bot.player];
  const double t = std::chrono::duration<double>(now.time_since_epoch()).count();
  if (!there || self->vehicle) way.at.clear(), way.circling = false;
  else if (t >= way.next) {
    way.next = t + 0.5;
    static const double t0 = t;
    way.at.push_back({pos[0], pos[2], float(t - t0)});
    if (way.at.size() > 25) way.at.pop_front();
    float walked = 0, turned = 0, last = 0, lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    bool have = false;
    for (size_t i = 0; i < way.at.size(); ++i) {
      for (int k = 0; k < 2; ++k) lo[k] = std::min(lo[k], way.at[i][size_t(k)]), hi[k] = std::max(hi[k], way.at[i][size_t(k)]);
      if (!i) continue;
      const float dx = way.at[i][0] - way.at[i - 1][0], dz = way.at[i][1] - way.at[i - 1][1], d = std::sqrt(dx * dx + dz * dz);
      walked += d;
      if (d < 0.4f) continue;
      const float h = std::atan2(-dx, dz);
      if (have) turned += WrapAngle(h - last);
      last = h, have = true;
    }
    const bool round = way.at.size() >= 20 && walked > 20.0f && std::fabs(turned) > 4 * kPi && std::max(hi[0] - lo[0], hi[1] - lo[1]) < 9.0f;
    if (round && !way.circling) {
      ++watch_totals.circles;
      REXLOG_INFO("BF bots watch: {} goes in circles at {:.0f} {:.0f} {:.0f} ({:.0f} m walked, {:.1f} turns in 12 s): {}{}", bot.name, pos[0],
                  pos[1], pos[2], walked, std::fabs(turned) / (2 * kPi), *bot.doing ? bot.doing : bot.steer_why, bot.was_at_flag ? ", at its flag" : "");
    }
    way.circling = round;
    watch_totals.on_foot += 0.5;
    if (round) watch_totals.circling += 0.5, watch_totals.circle_why[std::string(*bot.doing ? bot.doing : bot.steer_why) + (bot.was_at_flag ? ", at its flag" : "")] += 0.5;
    if (way.at.size() >= 13) {
      const auto& a = way.at[way.at.size() - 13];
      const float dx = pos[0] - a[0], dz = pos[2] - a[1];
      if (dx * dx + dz * dz < 1.0f) watch_totals.standing += 0.5;
    }
  }
  // Who is in plain sight of it.
  std::vector<std::pair<float, const Actor*>> close_by;
  if (there && self->kind != brain::Kind::kPlane)
    for (const Actor& a : actors)
      if (a.team != self->team && !a.vehicle)
        if (const float d = Dist2D(pos, a.pos); d < 60.0f) close_by.push_back({d, &a});
  std::sort(close_by.begin(), close_by.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  if (close_by.size() > 5) close_by.resize(5);
  const float eye[3] = {pos[0], pos[1] + 1.6f, pos[2]};
  for (const auto& [d, a] : close_by) {
    if (!AuditSees(ctx, base, so, eye, a->pos, false)) continue;
    Watched& w = watched[{bot.player, a->player}];
    if (w.since == Clock::time_point{} || now - w.last > std::chrono::milliseconds(1500)) {
      if (w.since != Clock::time_point{}) EndSighting(w);
      w = {}, w.since = w.last = now;
    }
    const double in_sight = std::chrono::duration<double>(now - w.since).count();
    w.last = now, w.dist = d, w.held = HeldBack(base, bot, *a, eye, now);
    if (in_sight > 0) watch_totals.held[w.held][size_t(Ring(d))] += el;
    for (const Bot::Contact& c : bot.contacts)
      if (c.player == a->player && c.spotted && !w.spotted) w.spotted = true, w.spot_s = in_sight;
    if (bot.target == a->player && now - bot.fired_at < std::chrono::milliseconds(700) && !w.fired) w.fired = true, w.fire_s = in_sight;
  }
  for (auto it = watched.begin(); it != watched.end();)
    if (now - it->second.last > std::chrono::milliseconds(1500)) EndSighting(it->second), it = watched.erase(it);
    else ++it;
}

void WatchLog() {
  const WatchTotals& t = watch_totals;
  if (!AuditOn()) return;
  FlyLog(), GunLog();
  if (t.on_foot <= 0) return;
  static constexpr const char* kRing[3] = {"under 15 m", "15 to 30 m", "30 to 60 m"};
  for (int k = 0; k < 3; ++k)
    if (t.seen[k])
      REXLOG_INFO("BF bots watch: {}: {} enemies in plain sight 1.5 s or more; {:.0f}% spotted ({:.2f} s), {:.0f}% shot at ({:.2f} s), {} never",
                  kRing[k], t.seen[k], 100.0 * t.spotted[k] / t.seen[k], t.spotted[k] ? t.spot_s[k] / t.spotted[k] : 0.0,
                  100.0 * t.fired[k] / t.seen[k], t.fired[k] ? t.fire_s[k] / t.fired[k] : 0.0, t.never[k]);
  double all[3] = {};
  for (const auto& [why, s] : t.held)
    for (size_t k = 0; k < 3; ++k) all[k] += s[k];
  std::vector<std::pair<double, std::string>> rows;
  for (const auto& [why, s] : t.held)
    rows.push_back({s[0] + s[1] + s[2], fmt::format("{} {:.0f}/{:.0f}/{:.0f}%", why, all[0] ? 100 * s[0] / all[0] : 0, all[1] ? 100 * s[1] / all[1] : 0,
                                                    all[2] ? 100 * s[2] / all[2] : 0)});
  std::sort(rows.rbegin(), rows.rend());
  std::string text;
  for (const auto& r : rows) text += (text.empty() ? "" : "; ") + r.second;
  REXLOG_INFO("BF bots watch: the time in plain sight, by what the bot did (under 15 m/15 to 30/30 to 60; {:.0f}/{:.0f}/{:.0f} s): {}", all[0], all[1],
              all[2], text);
  std::string never, circles;
  for (const auto& [why, n] : t.never_why) never += fmt::format(" {} {};", n, why);
  for (const auto& [why, s] : t.circle_why) circles += fmt::format(" {:.0f} s {};", s, why);
  REXLOG_INFO("BF bots watch: never shot at, the last reason:{}", never.empty() ? " none" : never);
  REXLOG_INFO("BF bots watch: {:.0f} s on foot: {:.2f}% in circles ({} times:{}), {:.1f}% within 1 m for 6 s", t.on_foot, 100 * t.circling / t.on_foot,
              t.circles, circles.empty() ? " none" : circles, 100 * t.standing / t.on_foot);
}

}  // namespace fresh
