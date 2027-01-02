// Bots play Rush (docs/r2d/rush.md, "The bots"). A part of Reborn's bots.cpp, in its nameless namespace, before bots_flag.inc, whose
// functions ask here first while the round is Rush.
//
// Once a second each side's bots on foot are dealt jobs by how the base stands. A job is a place to go to (an errand: Think walks
// there, and it sees and shoots on the way). What may be done at a station is in rush_rules.h; the bots hold the use key, as a
// player does, and the server's rules see no difference.
//
//   the attackers   arm      one for each station that is whole: goes to it and holds the key
//                   gather   short of the station, until some are together: one by one they would only die
//                   push     the others of its group: about the station, so that the one who arms lives
//                   hold     about a station that is armed, until it blows
//                   wait     at their new start, until the defenders' time to fall back is over
//   the defenders   disarm   two for a station that is armed: one holds the key, one keeps them off
//                   defend   about the stations: from places with something before them, some before it, some far out; where it is armed all
//                            who can still be there in time
//                   back     out of the ground that is lost, to the next base
//
// A real player of their side counts as one of them. They set out with him, two or three of the nearest stay about him, and what he can
// do at a station himself they leave to him for a while. Against a real player each bot is as good as the skill that was chosen; the
// word `odds` of a base counts only between bots (Among).
namespace fresh::rushing {
namespace rr = bf::reborn::rush;

enum class Job : uint8_t { kNone, kArm, kPush, kHold, kDisarm, kDefend, kBack, kWait, kGather };
constexpr const char* kJobName[] = {"", "goes to arm it", "pushes to the station", "holds the armed station", "goes to disarm it", "defends the station", "falls back",
                                    "waits for the next base", "gathers before the station"};
constexpr int kJobs = 9;
struct Task {
  Job job = Job::kNone, said = Job::kNone;
  int station = 0;
  float at[3] = {};    // where it goes now
  float spot[3] = {};  // its place about the station
  Clock::time_point spot_until{}, yield_until{}, at_it{}, use_until{}, side_until{}, beside{};
  int side = 0;  // the side it comes at the station from, another one when it is held up
  bool stands = false;
  bool goes = false;  // an attacker whose group has set out for the station: until it dies
  float faces = 0;
  int beyond = 0;  // (tests) seconds outside its side's ground, without a break
  float lane = 0;                 // its line beside the others' when a group has set out (bots_rush_ground.inc)
  Clock::time_point go_at{};      // a group does not start on one and the same moment
  bool round = false;             // it goes another way than the others, over `via`
  std::array<float, 3> via{};
  uint32_t with = 0;              // the real player it stays about
  int post = -1;                  // which of the station's places to defend it has (Posts)
  uint32_t mends = 0;             // the tank of its side that it repairs
  float mends_from = 0;           // how whole that was
  Clock::time_point mends_until{}, mends_next{};
  float hung[3] = {};             // where it has not come away from, and since when
  Clock::time_point hung_since{}, hung_looked{}, stranded{};
};
std::unordered_map<uint32_t, Task> tasks;  // by player
// The attackers of a station gather where the first of them stopped, and set out together.
struct Group {
  bool set = false;
  float at[3] = {};
  Clock::time_point since{};
  std::vector<std::array<float, 3>> places;  // to wait at, out of the station's sight where the ground has such
  std::vector<std::array<float, 3>> line;    // their way from there to the station
  bool round = false;                        // there is a second way to the station, over `via`
  std::array<float, 3> via{};
};
// How a group goes about it. A developer tries others by BF_DEV_RUSH_BOTS="ring=55,run=14,...".
struct Ways {
  float ring = 55;      // the attackers gather so far from the station, or where they start if that is nearer
  float eye = 4;        // so far before that place they stop running past everybody they see
  float run = 14;       // who set out runs on until so near the station; from there it fights as anywhere
  float stop = 0;       // of seven seconds of the run, so many are for standing still and aiming, with an enemy in sight
  float together = 6;   // so many are enough
  float rest = 14;      // nobody waits longer
  float few = 20;       // two or three men wait so long for more: that few armed it every other time, four and more five times in six
  float last = 8, last_rest = 20;  // the same for a base's last station: all the defenders are at it
  float alone = 22;     // who is alone waits so long for a second one
  float before = 4;     // of ten defenders so many stand before the station, and two more far out
  float beside = 0.75f; // so often an attacker comes back beside a squad mate
};
const Ways& How() {
  static const Ways w = [] {
    Ways o;
#if defined(BF_DEV_TOOLS)
    const char* e = std::getenv("BF_DEV_RUSH_BOTS");
    std::istringstream in(e ? e : "");
    for (std::string part; std::getline(in, part, ',');)
      for (const auto& [name, to] : {std::pair<const char*, float*>{"ring", &o.ring}, {"eye", &o.eye}, {"run", &o.run}, {"stop", &o.stop}, {"together", &o.together}, {"rest", &o.rest}, {"few", &o.few}, {"last", &o.last}, {"last_rest", &o.last_rest}, {"alone", &o.alone},
                                     {"before", &o.before}, {"beside", &o.beside}})
        if (part.rfind(std::string(name) + "=", 0) == 0) *to = float(std::atof(part.c_str() + std::strlen(name) + 1));
#endif
    return o;
  }();
  return w;
}
// A group on its way, for the tests: what became of it.
struct Wave {
  int station = 0;
  std::vector<uint32_t> men;
  Clock::time_point at{};
  float nearest = 1e4f;
};
struct Game {
  bool on = false;
  rr::ForBots now;
  int base = -1, favourite = 0;  // the station most attackers go for, for a while
  Clock::time_point read_at{}, dealt_at{}, said_at{}, favourite_until{};
  int dealt[3][kJobs] = {};
  float nearest = 1e4f;  // the attackers' nearest to a station since the last line
  int used = 0;          // ticks in which a bot held the key since then
  Group group[2];
  int waves = 0, beside = 0;  // groups that set out, and who came back beside a squad mate, since the round began
  bool touched = false;       // an attacker has been near a station of this base
  uint32_t scouted = 0;
  std::string disarmed_by;  // whose hand was on an armed station last
  bool line = false;          // the attackers' next start opens later: they wait where their old ground ends on the way there
  std::array<float, 3> line_at{};
  // A bridge or a ford on the attackers' way to a station: they gather on this side of it, and cross together.
  struct Over { bool on = false; std::array<float, 3> at{}; } over[2];
  float ring[2] = {};         // so far from each station they gather now
  std::vector<Wave> out;      // (tests)
  struct Beyond { int seconds = 0, longest = 0, dead = 0; } beyond[3];  // (tests) each side's bots on foot outside their ground
} game;

bool On() { return game.on; }
float Closed(int team, const float p[3]);
// Who counts as a real player. (A developer lets the first bots of each side stand in for some: BF_DEV_RUSH_REAL=1. Such a one goes to
// the station that the others do not go for.)
bool StandsIn([[maybe_unused]] const Bot& bot) {
#if defined(BF_DEV_TOOLS)
  static const int many = std::getenv("BF_DEV_RUSH_REAL") ? std::atoi(std::getenv("BF_DEV_RUSH_REAL")) : 0;
  return bot.index / 2 < many;
#else
  return false;
#endif
}
bool Real(const Actor& a) {
#if defined(BF_DEV_TOOLS)
  if (!a.human)
    for (const Bot& b : g.bots)
      if (b.player == a.player) return StandsIn(b);
#endif
  return a.human;
}
bool Attacks(int team) { return game.on && team == game.now.round->attackers; }
const rr::Round::Pair& Stations() { return game.now.round->bases[size_t(game.now.round->base)]; }
Task* TaskOf(const Bot& bot) {
  if (!game.on) return nullptr;
  const auto it = tasks.find(bot.player);
  return it != tasks.end() && it->second.job != Job::kNone ? &it->second : nullptr;
}
// A real team mate on foot within `r` of a station: theirs before a bot's.
bool MateAt(int team, const float at[3], float r) {
  for (const Actor& a : actors)
    if (Real(a) && a.team == team && !a.vehicle && std::fabs(a.pos[1] - at[1]) < 3.0f && Dist2D(a.pos, at) < r) return true;
  return false;
}

// Whoever arms or disarms with others of its side about leaves the shooting to them and keeps its hand at it.
bool Backed(const Bot& bot, int team, const float at[3]) {
  for (const Actor& a : actors)
    if (a.team == team && a.player != bot.player && !a.vehicle && Dist2D(a.pos, at) < 16.0f) return true;
  return false;
}

std::array<float, 3> Place(const rr::Spot& s) { return {s.x, s.y, s.z}; }
// Whether a soldier with its feet there swims, and has no weapon in its hands. A place to wait at for the others is dry.
bool Swims(const float pos[3]) { return nav.water > -1e8f && pos[1] < nav.water - 1.0f; }
bool Dry(const float pos[3]) { return nav.water < -1e8f || pos[1] > nav.water + 0.3f; }
// On a bridge or in a ford of the sea map: less than half of what lies within 12 m is dry ground.
bool Narrow(const float pos[3]) {
  int dry = 0, all = 0;
  const int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
  for (int dz = -6; dz <= 6; ++dz)
    for (int dx = -6; dx <= 6; ++dx) {
      if (dx * dx + dz * dz > 36) continue;
      const int64_t i = sea::At(cx + dx, cz + dz);
      ++all, dry += i >= 0 && sea::chart->kind[size_t(i)] == 1 && sea::chart->y[size_t(i)] > nav.water + 0.3f;
    }
  return dry * 20 < all * 9;
}
// Ground to stand on: on the sea map a post about a station on a shore may not be out in the water.
bool Footing(const float pos[3]) {
  if (!sea::On()) return true;
  const int64_t i = sea::At(CellOf(pos[0]), CellOf(pos[2]));
  return i >= 0 && sea::chart->kind[size_t(i)] == 1 && sea::chart->y[size_t(i)] > nav.water - 0.4f;
}
// How many of eight men about a station would see somebody at a place, as far as the ground goes.
int Watched(const std::array<float, 3>& at, const float station[3]) {
  int n = 0;
  for (int k = 0; k < 8; ++k) {
    const float r = k % 2 ? 7.0f : 13.0f, ex = station[0] + std::sin(kPi / 4 * float(k)) * r, ez = station[2] + std::cos(kPi / 4 * float(k)) * r;
    const int64_t e = sea::At(CellOf(ex), CellOf(ez));
    if (e < 0 || sea::chart->kind[size_t(e)] != 1) continue;
    const float ey = sea::chart->y[size_t(e)] + 1.6f, ty = at[1] + 1.4f, d = std::hypot(at[0] - ex, at[2] - ez);
    bool clear = true;
    for (float t = 4; clear && t < d - 3; t += 2) {
      const int64_t i = sea::At(CellOf(ex + (at[0] - ex) * t / d), CellOf(ez + (at[2] - ez) * t / d));
      clear = i < 0 || sea::chart->kind[size_t(i)] != 1 || sea::chart->y[size_t(i)] < ey + (ty - ey) * t / d;
    }
    n += clear;
  }
  return n;
}
// Room for a dozen men: most of what lies within 10 m is ground of about the same height.
bool Roomy(const std::array<float, 3>& at) {
  int even = 0, all = 0;
  const int cx = CellOf(at[0]), cz = CellOf(at[2]);
  for (int dz = -5; dz <= 5; ++dz)
    for (int dx = -5; dx <= 5; ++dx) {
      if (dx * dx + dz * dz > 25) continue;
      const int64_t i = sea::At(cx + dx, cz + dz);
      ++all, even += i >= 0 && sea::chart->kind[size_t(i)] == 1 && std::fabs(sea::chart->y[size_t(i)] - at[1]) < 1.6f;
    }
  return even * 4 >= all * 3;
}
#include <bf/reborn/game/bots_rush_ground.inc>

// The place on the way to a station, 28 to 60 m short of the first bridge or ford, that the other side sees least of, that has room for a
// group and that is not where a tank or a jeep of theirs sets out. False: there is no such crossing, or no way on foot.
bool Crossing(const rr::Base& base, const float to[3], std::array<float, 3>& at) {
  const std::array<float, 3> from = Place(base.attack[0]);
  std::vector<botnav::PathPoint> way;
  bool all = false;
  int miss = 0, narrow = 0;
  if (!sea::On() || !botnav::Loaded() || !botnav::FindPath(from.data(), to, [](const float*, const float*) { return 1.0f; }, &way, &all, &miss) || !all) return false;
  std::vector<std::array<float, 3>> line{from};  // a place each 2 m
  for (const botnav::PathPoint& q : way) {
    const std::array<float, 3> last = line.back();
    const int n = int(Dist2D(last.data(), q.p) / 2.0f);
    for (int i = 1; i <= n; ++i) {
      const float u = float(i) / float(n + 1);
      line.push_back({last[0] + (q.p[0] - last[0]) * u, last[1] + (q.p[1] - last[1]) * u, last[2] + (q.p[2] - last[2]) * u});
    }
    line.push_back({q.p[0], q.p[1], q.p[2]});
  }
  for (size_t i = 0; i < line.size(); ++i) {
    narrow = Narrow(line[i].data()) ? narrow + 1 : 0;
    if (narrow < 4) continue;
    float best = 1e9f;
    for (int back = 14; back <= 30; ++back) {
      const std::array<float, 3>& q = line[i > size_t(narrow + back) ? i - size_t(narrow + back) : 0];
      const bool parked = std::any_of(base.rides.begin(), base.rides.end(), [&](const rr::Ride& r) {
        const float p[3] = {r.at.x, r.at.y, r.at.z};
        return r.attack && (r.what == "tank" || r.what == "jeep") && Dist2D(p, q.data()) < 14.0f;
      });
      const float worth = 3.0f * float(Watched(q, to)) + (Roomy(q) ? 0.0f : 8.0f) + (parked ? 8.0f : 0.0f) + 0.15f * float(back);
      if (worth < best) best = worth, at = q;
    }
    return Dist2D(at.data(), to) > 60.0f;
  }
  return false;
}

struct ShotTotals { int first = 0; double wait = 0, fired = 0, on = 0; } shot_totals[2][2];  // attackers and defenders, at bots and at real players
struct RealTotals { int there = 0, with_two = 0, alone = 0, armed = 0, armed_bots = 0; } real_totals;
void WatchReal();
void FightLog();

// One of a side's bots on foot while the jobs are dealt.
struct Man {
  const Actor* a;
  Task* t;
  bool dealt = false;
};

// (Tests) Who stands in for a real player goes to the station that the others do not go for: an attacker to arm it, a defender to hold it.
void StandIn(const Bot& b, const Actor& a, Task& t) {
  static std::unordered_map<uint32_t, uint32_t> life;
  const auto& pair = Stations();
  const bool attacks = Attacks(a.team), lost = pair[size_t(t.station)].is == rr::Is::kBlown || (attacks && pair[size_t(t.station)].is == rr::Is::kArmed);
  if (life[b.player] != a.soldier || lost) {
    life[b.player] = a.soldier;
    t.station = pair[size_t(1 - game.favourite)].is == rr::Is::kResting ? 1 - game.favourite : game.favourite;
  }
  const bool armed = pair[size_t(t.station)].is == rr::Is::kArmed;
  t.job = attacks ? !game.now.round->open ? Job::kWait : armed ? Job::kHold : Job::kArm : armed ? Job::kDisarm : Job::kDefend;
  t.goes = true, t.round = false, t.with = 0;
}

// Two or three of the nearest bots stay about each real player who fights on foot near a station, his squad's before others. The rest of
// the side does its own work: never more than half of it goes along.
void Join(uint8_t* base, int team, std::vector<Man>& men, const std::vector<const Actor*>& reals) {
  std::unordered_map<const Task*, uint32_t> was;
  for (Man& m : men) was[m.t] = m.t->with, m.t->with = 0;
  const auto& pair = Stations();
  int can = int(men.size() + 1) / 2;
  for (const Actor* r : reals) {
    int k = -1;
    float at = 80.0f;
    for (int i = 0; i < 2; ++i)
      if (const float d = Dist2D(r->pos, pair[size_t(i)].at); pair[size_t(i)].is != rr::Is::kBlown && d < at) at = d, k = i;
    if (k < 0 || !game.now.round->open) continue;
    const uint32_t squad = Load32(base, r->player + 52);
    for (int i = men.size() >= 10 ? 3 : 2; i > 0 && can > 0; --i) {
      Man* next = nullptr;
      float near_d = 45.0f;
      for (Man& m : men) {
        const Job job = m.t->job;
        if (m.t->with || job == Job::kArm || job == Job::kDisarm || job == Job::kBack || job == Job::kWait) continue;
        const float d = Dist2D(m.a->pos, r->pos) - (was[m.t] == r->player ? 15.0f : 0.0f) - (squad < 24 && Load32(base, m.a->player + 52) == squad ? 12.0f : 0.0f);
        if (d < near_d) near_d = d, next = &m;
      }
      if (!next) break;
      Task& t = *next->t;
      --can, t.with = r->player, next->dealt = true;
      if (t.station != k) t.station = k, t.spot_until = {}, t.post = -1;
      const Job job = !Attacks(team) ? Job::kDefend : pair[size_t(k)].is == rr::Is::kArmed ? Job::kHold : Job::kPush;
      if (t.job != job) --game.dealt[team][int(t.job)], ++game.dealt[team][int(job)], t.job = job;
      if (Attacks(team) && at < game.ring[k] - 5.0f) t.goes = true, t.round = false;  // he is on his way in, so they are
    }
  }
}

// Nearest real mate on foot to a station, within r of it.
const Actor* RealNear(int team, const float at[3], float r) {
  const Actor* best = nullptr;
  for (const Actor& a : actors)
    if (a.team == team && !a.vehicle && Real(a) && std::fabs(a.pos[1] - at[1]) < 6.0f)
      if (const float d = Dist2D(a.pos, at); d < r) r = d, best = &a;
  return best;
}

// One of the places to defend a station from, for 20 to 40 seconds, and another one sooner where it is shot at. False: none is free.
bool TakePost(const Bot& bot, Task& t, const float pos[3], Clock::time_point now) {
  const std::vector<Post>& best = posts[t.station].best;
  if (posts[t.station].next < kLooked || best.empty()) return false;
  if (t.post >= int(best.size())) t.post = -1;
  if (t.post >= 0 && now < t.spot_until && !(bot.under_fire > 0.6f && Dist2D(pos, t.spot) < 2.0f && !bot.enemy && now + std::chrono::seconds(12) < t.spot_until)) return true;
  int pick = -1;
  float most = -1e9f;
  for (int i = 0; i < int(best.size()); ++i) {
    if (i == t.post) continue;
    const bool held = std::any_of(tasks.begin(), tasks.end(), [&](const auto& o) { return &o.second != &t && o.second.post == i && o.second.station == t.station && o.second.job == Job::kDefend && ActorOf(o.first); });
    if (const float worth = best[size_t(i)].worth + Rand01() * 2.5f - 0.04f * Dist2D(pos, best[size_t(i)].at.data()); !held && worth > most) most = worth, pick = i;
  }
  if (pick < 0 && t.post < 0) return false;
  if (pick >= 0) t.post = pick;
  std::copy(best[size_t(t.post)].at.begin(), best[size_t(t.post)].at.end(), t.spot);
  t.spot_until = now + std::chrono::milliseconds(20000 + int(Rand01() * 20000));
  return true;
}
// It has killed somebody from its place: the others know now where he is.
void Killed(uint32_t player, Clock::time_point now) {
  if (const auto it = tasks.find(player); game.on && it != tasks.end() && it->second.job == Job::kDefend) it->second.spot_until = std::min(it->second.spot_until, now + std::chrono::milliseconds(2500));
}

void ForgetGuns();
// Nobody is on, so nobody is dealt anything: what was known of the round is not looked at again.
void Rest() {
  if (game.on) tasks.clear(), game.on = false, game.base = -1;
}
void Deal(uint8_t* base, Clock::time_point now) {
  Game& f = game;
  // Over: at once, not at the next look. The round's base is one past the last one then, and there is nothing to read there.
  if (f.on && !f.now.round->running()) tasks.clear(), f.on = false, f.base = -1;
  if (now - f.read_at < std::chrono::milliseconds(100)) return;
  f.read_at = now;
  const bool was = f.on;
  f.on = fresh::On(kFlag) && rr::for_bots(&f.now) && f.now.round->running();
  if (!f.on) {
    if (was) tasks.clear(), f.base = -1, ForgetGuns();
    return;
  }
  const rr::Round& round = *f.now.round;
  const bool fell = f.base != round.base;
  if (now - f.dealt_at < std::chrono::seconds(1) && !fell) return;
  f.dealt_at = now;
  if (fell) {
    ForgetGuns();
    f.base = round.base, f.favourite = Rand01() < 0.5f ? 0 : 1, f.favourite_until = now + std::chrono::seconds(70);
    for (auto& [player, t] : tasks) t.spot_until = {}, t.yield_until = {}, t.at_it = {}, t.side = 0, t.goes = t.round = false, t.post = -1;
    f.group[0] = {}, f.group[1] = {}, posts[0] = {}, posts[1] = {}, f.touched = false;
    for (int k = 0; k < 2; ++k) {
      f.over[k].on = Crossing(f.now.plan->bases[size_t(round.base)], round.bases[size_t(round.base)][size_t(k)].at, f.over[k].at);
      if (f.over[k].on) REXLOG_INFO("BF bots rush: a crossing before {} of base {}: they gather at {:.0f} {:.0f}", k ? "B" : "A", round.base + 1, f.over[k].at[0], f.over[k].at[2]);
    }
    f.line = false;
    if (const rr::Plan& plan = *f.now.plan; round.base > 0 && !rr::starts_at_once(plan, round.base) && botnav::Loaded()) {
      const rr::Base& old = plan.bases[size_t(round.base - 1)];
      const std::array<float, 3> from = Place(old.station[1]), to = Place(plan.bases[size_t(round.base)].attack[0]);
      std::vector<botnav::PathPoint> way;
      bool all = false;
      int miss = 0;
      if (botnav::FindPath(from.data(), to.data(), [](const float*, const float*) { return 1.0f; }, &way, &all, &miss)) {
        f.line = true, f.line_at = from;
        const float* last = from.data();
        for (bool within = true; const botnav::PathPoint& q : way) {
          for (int i = 1; within && i <= 20; ++i) {
            const float u = float(i) / 20, p[3] = {last[0] + (q.p[0] - last[0]) * u, last[1] + (q.p[1] - last[1]) * u, last[2] + (q.p[2] - last[2]) * u};
            within = rr::inside(old.attack_zone, p[0], p[2]) && rr::off_ring(old.attack_zone, p[0], p[2]) > 8;
            if (within) std::copy(p, p + 3, f.line_at.begin());
          }
          if (!within) break;
          last = q.p;
        }
        REXLOG_INFO("BF bots rush: the attackers wait for base {} at {:.0f} {:.0f}", round.base + 1, f.line_at[0], f.line_at[2]);
      }
    }
    if (AuditOn() && botnav::Loaded())  // the ways of this base over the walking map
      for (int i = 0; i < 4; ++i) {
        const rr::Base& b = f.now.plan->bases[size_t(round.base)];
        const std::array<float, 3> from = Place(i < 2 ? b.attack[0] : b.defend[0]);
        std::vector<botnav::PathPoint> way;
        bool all = false;
        int miss = 0;
        const bool found = botnav::FindPath(from.data(), round.bases[size_t(round.base)][size_t(i % 2)].at, [](const float*, const float*) { return 1.0f; }, &way, &all, &miss);
        float length = 0;
        std::string points;
        const float* last = from.data();
        for (const botnav::PathPoint& q : way) length += Dist2D(last, q.p), last = q.p, points += fmt::format(" {:.0f},{:.0f}", q.p[0], q.p[2]);
        REXLOG_INFO("BF bots rush way: base {} {} to {}: {}{:.0f} m ({} points, miss {}){}", round.base + 1, i < 2 ? "attackers" : "defenders", i % 2 ? "B" : "A", !found ? "NONE " : all ? "" : "NOT ALL ", length, way.size(), miss, points);
      }
  }
  std::memset(f.dealt, 0, sizeof(f.dealt));
  const rr::Round::Pair& pair = Stations();
  const auto is = [&](int k, rr::Is what) { return pair[size_t(k)].is == what; };
  if (now >= f.favourite_until || !is(f.favourite, rr::Is::kResting)) {
    f.favourite_until = now + std::chrono::seconds(50 + int(Rand01() * 40));
    if (is(1 - f.favourite, rr::Is::kResting)) f.favourite = 1 - f.favourite;
  }
  {  // Where real players attack, the others go too.
    int by[2] = {};
    for (const Actor& a : actors)
      if (a.team == round.attackers && !a.vehicle)
        for (int k = 0; k < 2; ++k)
          if (const float d = Dist2D(a.pos, pair[size_t(k)].at); d < 60.0f && !is(k, rr::Is::kBlown)) f.touched = f.touched || d < 45.0f, by[k] += Real(a) && is(k, rr::Is::kResting);
    if (by[1 - f.favourite] > by[f.favourite]) f.favourite = 1 - f.favourite, f.favourite_until = now + std::chrono::seconds(20);
    else if (by[f.favourite]) f.favourite_until = std::max(f.favourite_until, now + std::chrono::seconds(20));
  }
  if (!g.bots.empty())  // the places to defend each station from, a few at a time
    for (const Bot& b : g.bots)
      if (const uint32_t soldier = Load32(base, b.player + 288); soldier && Readable(soldier, 0x140)) {
        Scout(base, soldier, int(++f.scouted % 2));
        break;
      }
  for (int team = 1; team <= 2; ++team) {
    std::vector<Man> men;
    std::vector<const Actor*> reals;  // real players of this side on foot
    for (const Actor& a : actors)
      if (a.team == team && !a.vehicle && Real(a)) reals.push_back(&a);
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player); a && a->team == team && !a->vehicle) {
        if (StandsIn(b)) StandIn(b, *a, tasks[b.player]);
        else men.push_back({a, &tasks[b.player]});
      }
    if (AuditOn()) {
      Game::Beyond& beyond = f.beyond[team];
      for (const Bot& b : g.bots)
        if (const auto it = tasks.find(b.player); it != tasks.end() && it->second.beyond && b.team == team && !ActorOf(b.player)) beyond.dead += it->second.beyond >= 9, it->second.beyond = 0;
      for (const Man& m : men)
        if (rr::may_be(team, m.a->pos[0], m.a->pos[2]) || (!Attacks(team) && round.retreat_left(f.now.now) > 0)) m.t->beyond = 0;  // on its way back in time
        else if (++beyond.seconds, beyond.longest = std::max(beyond.longest, ++m.t->beyond); m.t->beyond == 5 || m.t->beyond == 9)
          REXLOG_INFO("BF bots rush beyond at {:.0f},{:.0f}: base {}, {}, {} s, {} ({})", m.a->pos[0], m.a->pos[2], round.base + 1, Attacks(team) ? "attacker" : "defender", m.t->beyond,
                      kJobName[int(m.t->job)], m.t->station ? "B" : "A");
    }
    const int n = int(men.size());
    int left = n;
    // The nearest free ones to a station get the job; who has it already counts as 15 m nearer, so that nobody swaps all the time.
    const auto deal = [&](Job job, int station, int count, float reach = 1e9f) {
      for (int k = 0; k < count; ++k) {
        Man* best = nullptr;
        float best_d = reach;
        for (Man& m : men) {
          if (m.dealt) continue;
          const bool same = m.t->station == station && m.t->job != Job::kNone, on_way = same && job == Job::kPush && (m.t->job == Job::kPush || m.t->job == Job::kGather);
          const float d = Dist2D(m.a->pos, pair[size_t(station)].at) - (on_way ? 60.0f : same ? m.t->job == job ? 15.0f : 8.0f : 0.0f);
          if (d < best_d) best_d = d, best = &m;
        }
        if (!best) return;
        if (best->t->job != job || best->t->station != station) best->t->spot_until = {}, best->t->side = 0, best->t->side_until = {}, best->t->round = false, best->t->post = -1;
        best->dealt = true, best->t->job = job, best->t->station = station, --left;
        ++f.dealt[team][int(job)];
      }
    };
    if (team == round.attackers && !round.open) {
      deal(Job::kWait, f.favourite, n);
    } else if (team == round.attackers) {
      const int whole = int(is(0, rr::Is::kResting)) + int(is(1, rr::Is::kResting));
      // Who has set out for a station that still stands goes on to it, whatever the others do now: nobody turns round in mid run.
      int on_way[2] = {};
      for (Man& m : men)
        if (m.t->goes && (m.t->job == Job::kPush || m.t->job == Job::kArm) && is(m.t->station, rr::Is::kResting))
          m.dealt = true, m.t->job = Job::kPush, --left, ++on_way[m.t->station], ++f.dealt[team][int(Job::kPush)];
      for (int k = 0; k < 2; ++k)
        if (is(k, rr::Is::kArmed)) deal(Job::kHold, k, whole ? std::max(2, n / 3) : n);
      if (whole) {
        const int first = f.favourite, all = left + on_way[0] + on_way[1];
        int main = whole == 2 ? std::clamp((all * 3 + 3) / 4 - on_way[first], 0, left) : left;
        if (whole == 2) {
          // Those who run to the gathering place of a station already keep to it. Who has just come back makes the numbers right, and only
          // when they are wrong by more than two men does somebody change over.
          int had = 0, other = 0;
          for (const Man& m : men)
            if (!m.dealt && (m.t->job == Job::kPush || m.t->job == Job::kGather)) ++(m.t->station == first ? had : other);
          const int most = left - other;
          if (main < had) main = std::min(had, main + 2);
          else if (main > most) main = std::max(most, main - 2);
        }
        deal(Job::kPush, first, main);
        if (whole == 2) deal(Job::kPush, 1 - first, left);
      }
      for (int k = 0; k < 2; ++k) {
        Group& group = f.group[k];
        if (!is(k, rr::Is::kResting)) {
          group = {};
          continue;
        }
        const Game::Over& over = f.over[k];
        const float ring = f.ring[k] = over.on ? Dist2D(over.at.data(), pair[size_t(k)].at) + 12.0f
                                               : std::min(How().ring, Dist2D(Place(f.now.plan->bases[size_t(round.base)].attack[0]).data(), pair[size_t(k)].at) - 12.0f);
        int of_it = 0, here = 0;
        Man* nearest = nullptr;
        for (Man& m : men) {
          if (m.t->job != Job::kPush || m.t->station != k) continue;
          const float d = Dist2D(m.a->pos, pair[size_t(k)].at);
          ++of_it;
          if (!m.t->goes && d < ring * 0.6f) m.t->goes = true;  // through already
          if (m.t->goes && (!nearest || d < Dist2D(nearest->a->pos, pair[size_t(k)].at))) nearest = &m;
          if (m.t->goes || d > ring || !Dry(m.a->pos)) continue;
          if (!group.set && (over.on || OnFloor(m.a->pos))) {
            group.set = true, group.since = now, std::copy_n(over.on ? over.at.data() : m.a->pos, 3, group.at);
            group.places = Shelters(base, m.a->soldier, team, group.at, pair[size_t(k)].at);
            std::vector<botnav::PathPoint> way;
            const float length = WayLength(group.at, pair[size_t(k)].at, [&](const float*, const float* b) { return Closed(team, b); }, way);
            group.line.assign(1, {group.at[0], group.at[1], group.at[2]});
            for (const botnav::PathPoint& q : way) group.line.push_back({q.p[0], q.p[1], q.p[2]});
            group.round = !over.on && OtherWay(team, group.at, pair[size_t(k)].at, way, length, group.via);
          }
          ++here;
        }
        // A real player among them is one of them. One who has gone on ahead of them does not go alone.
        bool led = false;
        for (const Actor* r : reals) {
          const float d = Dist2D(r->pos, pair[size_t(k)].at);
          if (d > ring + 6.0f || !Dry(r->pos)) continue;
          if (d > ring - 10.0f) ++here, ++of_it;
          else led = true;
        }
        // Together: half of them, or enough. Nobody waits for long, and who is alone waits for a second one a little longer.
        const double waited = group.set ? std::chrono::duration<double>(now - group.since).count() : 0;
        const float enough = whole == 1 ? How().last : How().together, rest = whole == 1 ? How().last_rest : How().rest;
        const bool set_out = here >= std::clamp((of_it + 1) / 2, 2, int(enough)) || (here >= 2 && (waited > (here < 4 ? std::max(rest, How().few) : rest) || led)) || waited > std::max(rest, How().alone);
        if (set_out && AuditOn()) f.out.push_back({k, {}, now});
        std::vector<Man*> go;
        for (Man& m : men) {
          if (m.t->job != Job::kPush || m.t->station != k || m.t->goes) continue;
          const float d = Dist2D(m.a->pos, pair[size_t(k)].at);
          if (set_out && d <= ring + 12.0f) {
            m.t->goes = true, m.t->spot_until = {}, go.push_back(&m);
            if (AuditOn()) f.out.back().men.push_back(m.a->player);
          }
          else m.t->job = Job::kGather, --f.dealt[team][int(Job::kPush)], ++f.dealt[team][int(Job::kGather)];
        }
        // Side by side, in the order in which they stand, one shortly after the other; every third one round the other way.
        if (!go.empty()) {
          const float way = YawTo(group.set ? group.at : go[0]->a->pos, pair[size_t(k)].at), c = std::cos(way), s = std::sin(way);
          std::sort(go.begin(), go.end(), [&](const Man* x, const Man* y) { return x->a->pos[0] * c + x->a->pos[2] * s > y->a->pos[0] * c + y->a->pos[2] * s; });
          const float wide = std::min(2.2f, 9.0f / std::max(1.0f, float(go.size()) - 1.0f));
          for (size_t i = 0; i < go.size(); ++i) {
            Task& t = *go[i]->t;
            t.lane = (float(i) - float(go.size() - 1) * 0.5f) * wide;
            t.go_at = now + std::chrono::milliseconds(int(Rand01() * 1500.0f));
            t.round = group.round && go.size() >= 3 && i % 3 == 2, t.via = group.via;
          }
        }
        if (set_out) group = {}, ++f.waves;
        if (nearest) nearest->t->job = Job::kArm, --f.dealt[team][int(Job::kPush)], ++f.dealt[team][int(Job::kArm)];
      }
      for (Man& m : men)
        if (m.t->job == Job::kHold) m.t->goes = true, m.t->round = false;
      for (auto& [player, t] : tasks)  // who is dead starts anew
        if (t.goes && std::none_of(men.begin(), men.end(), [&](const Man& m) { return m.t == &t; })) t.goes = false;
    } else {
      // First out of the ground that is lost.
      for (Man& m : men)
        if (!rr::may_be(team, m.a->pos[0], m.a->pos[2])) {
          const int k = is(0, rr::Is::kBlown) || (!is(1, rr::Is::kBlown) && Dist2D(m.a->pos, pair[1].at) < Dist2D(m.a->pos, pair[0].at)) ? 1 : 0;
          m.dealt = true, m.t->job = Job::kBack, m.t->station = k, --left;
          ++f.dealt[team][int(Job::kBack)];
        }
      const int whole = int(is(0, rr::Is::kResting)) + int(is(1, rr::Is::kResting));
      // An armed station calls everybody who can still be there in time and has it disarmed; two stay at the one that stands.
      for (int k = 0; k < 2; ++k) {
        if (!is(k, rr::Is::kArmed)) continue;
        const float reach = std::max(12.0f, (float(pair[size_t(k)].left(f.now.now)) - 5.0f) * 5.0f);
        const int free = whole ? std::max(0, left - 2) : is(1 - k, rr::Is::kArmed) && k == 0 ? (left + 1) / 2 : left;
        deal(Job::kDisarm, k, std::min(2, free), reach), deal(Job::kDefend, k, std::max(0, free - 2), reach);
      }
      // Of two that stand each gets half. Before the first attacker is there two of three wait at the one that lies nearer to them.
      const std::array<float, 3> start = Place(f.now.plan->bases[size_t(round.base)].attack[0]);
      const float nearer = Dist2D(start.data(), pair[1].at) - Dist2D(start.data(), pair[0].at);
      const int first = f.touched || std::fabs(nearer) < 12.0f ? (left + 1) / 2 : nearer > 0 ? (left * 2 + 2) / 3 : (left + 1) / 3;
      for (int k = 0; k < 2; ++k)
        if (is(k, rr::Is::kResting)) deal(Job::kDefend, k, k == 0 && is(1, rr::Is::kResting) ? first : left);
      for (int k = 0; k < 2; ++k)
        if (is(k, rr::Is::kArmed)) deal(Job::kDefend, k, left);  // (too far off to be in time, and nothing else to do)
    }
    Join(base, team, men, reals);
    for (Man& m : men)
      if (!m.dealt) m.t->job = Job::kNone, m.t->with = 0;
  }
  for (size_t i = 0; i < f.out.size();) {
    Wave& w = f.out[i];
    int alive = 0;
    for (const uint32_t p : w.men)
      if (const Actor* a = ActorOf(p)) ++alive, w.nearest = std::min(w.nearest, Dist2D(a->pos, pair[size_t(w.station)].at));
    const double age = std::chrono::duration<double>(now - w.at).count();
    const bool armed = !is(w.station, rr::Is::kResting);
    if (!armed && alive && age < 90 && !fell) {
      ++i;
      continue;
    }
    REXLOG_INFO("BF bots rush wave: base {} {} {} of {} men, nearest {:.0f} m, {:.0f} s, {} alive", round.base + 1, w.station ? "B" : "A", armed || fell ? "armed" : alive ? "stays" : "dead", w.men.size(),
                w.nearest, age, alive);
    f.out.erase(f.out.begin() + std::ptrdiff_t(i));
  }
  if (AuditOn()) {  // where each one fell, and where those stood who had it for their enemy
    struct Seen {
      std::array<float, 3> pos;
      uint32_t soldier, enemy;
      int team;
      bool rides;
    };
    static std::unordered_map<uint32_t, Seen> seen;
    std::unordered_map<uint32_t, Seen> here;
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player)) here[b.player] = {{a->pos[0], a->pos[1], a->pos[2]}, a->soldier, b.enemy, a->team, a->vehicle != 0};
    for (const auto& [p, s] : seen) {
      if (const auto it = here.find(p); it != here.end() && it->second.soldier == s.soldier) continue;
      std::string by;
      for (const auto& [q, e] : seen)
        if (e.team != s.team && e.enemy == s.soldier) by += fmt::format(" {:.0f},{:.0f}{}", e.pos[0], e.pos[2], e.rides ? "v" : "");
      REXLOG_INFO("BF bots rush fell: base {} {} {:.0f},{:.0f}{} by{}", round.base + 1, s.team == round.attackers ? "attacker" : "defender", s.pos[0], s.pos[2], s.rides ? "v" : "", by);
    }
    seen = std::move(here);
  }
#if defined(BF_DEV_TOOLS)
  if (static const bool trace = std::getenv("BF_DEV_RUSH_TRACE") != nullptr; trace) {
    std::string all;
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player); a && !a->vehicle)
        if (const Task* t = TaskOf(b)) all += fmt::format(" {}:{}:{:.1f},{:.1f}:{}{}{}{}{}{:.0f}", b.index, a->team == round.attackers ? "a" : "d", a->pos[0], a->pos[2], int(t->job), t->station ? "B" : "A", t->goes ? "!" : "", b.enemy ? "*" : "",
                                                       t->stands || b.mount ? "_" : "~", Dist2D(a->pos, t->at));
    REXLOG_INFO("BF bots rush trace: base {}{}", round.base + 1, all);
  }
#endif
  if (AuditOn()) WatchReal();
  if (now - f.said_at > std::chrono::seconds(30) && AuditOn()) {
    FightLog();
    std::string where;
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player); a && a->team == round.attackers && !a->vehicle)
        where += fmt::format(" {:.0f},{:.0f}{}{}", a->pos[0], a->pos[2], TaskOf(b) && TaskOf(b)->goes ? "!" : "", b.enemy ? "*" : "");
    REXLOG_INFO("BF bots rush where:{}", where);
    std::map<std::string, int> why;  // what they do who stand although they should be on their way
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player); a && a->team == round.attackers && !a->vehicle && a->speed < 1.5f && TaskOf(b) && !TaskOf(b)->stands)
        ++why[fmt::format("{}{}", b.steer_why ? b.steer_why : "?", b.enemy ? " (an enemy)" : "")];
    std::string all;
    for (const auto& [w, k] : why) all += fmt::format(" {} x {};", k, w);
    REXLOG_INFO("BF bots rush stand:{}", all);
  }
  if (now - f.said_at > std::chrono::seconds(30) && (AuditOn() || REXCVAR_GET(bf_bots_log_detail))) {
    f.said_at = now;
    const int a = round.attackers, d = round.defenders();
    REXLOG_INFO("BF bots rush: base {}, {} tickets; attackers {} arm, {} push, {} hold, {} wait, {} gather, {} groups set out, {} came back beside a mate ({:.0f} m from a station at the nearest, the key held for {} ticks); defenders {} "
                "disarm, {} defend, {} fall back", round.base + 1, round.tickets, f.dealt[a][1], f.dealt[a][2], f.dealt[a][3], f.dealt[a][7], f.dealt[a][8], f.waves, f.beside, f.nearest, f.used, f.dealt[d][4], f.dealt[d][5],
                f.dealt[d][6]);
    if (AuditOn()) {
      REXLOG_INFO("BF bots rush beyond the border: base {}: attackers {} s, the longest {} s, {} dead of it; defenders {} s, the longest {} s, {} dead of it", round.base + 1, f.beyond[a].seconds, f.beyond[a].longest,
                  f.beyond[a].dead, f.beyond[d].seconds, f.beyond[d].longest, f.beyond[d].dead);
      f.beyond[1] = f.beyond[2] = {};
    }
    f.nearest = 1e4f, f.used = 0;
  }
}

// On its way there it does not stop for everybody it sees; about the station it fights as anywhere.
bool Hurries(const Bot& bot, const float pos[3] = nullptr) {
  const Task* t = bot.errand && !bot.errand_vehicle ? TaskOf(bot) : nullptr;
  if (!t || t->stands || t->job == Job::kWait || t->with) return false;
  if (t->job == Job::kArm || t->job == Job::kDisarm || t->job == Job::kBack) return true;
  float here[3];
  if (!pos) {
    const Actor* a = ActorOf(bot.player);
    if (!a) return false;
    std::copy(a->pos, a->pos + 3, here), pos = here;
  }
  // Whoever comes to hold an armed station has little time. A group fights its way over the last stretch.
  return Dist2D(pos, Stations()[size_t(t->station)].at) > (t->job == Job::kPush ? How().run : t->job == Job::kGather ? std::max(How().ring, game.ring[size_t(t->station)]) + How().eye : 20.0f);
}
bool GoesOn(const Bot& bot) {
  const Task* t = TaskOf(bot);
  return t && !t->stands && Hurries(bot);
}
// At the station itself it goes on, shooting as it runs, and does not turn back into cover. Who swims has no gun in his hands: he waits for
// no enemy whom he lost from sight.
bool Presses(const Bot& bot, const float pos[3]) {
  if (Swims(pos) && TaskOf(bot)) return true;
  const Task* t = bot.errand && !bot.errand_vehicle ? TaskOf(bot) : nullptr;
  return t && (t->job == Job::kArm || t->job == Job::kDisarm) && Dist2D(pos, Stations()[size_t(t->station)].at) < 14.0f;
}
// Whether it goes on with its way although it has an enemy in sight: as in Capture the Flag (bots_flag.inc, RunsOn).
int RunsOn(const Bot& bot, const float pos[3], const float enemy[3], float dist, Clock::time_point now) {
  if (Swims(pos) && TaskOf(bot)) return 2;  // to the shore first
  if (const Task* t = TaskOf(bot); t && t->job != Job::kWait && !t->stands && dist > 20.0f && sea::On() && sea::Between(pos, Stations()[size_t(t->station)].at))
    return 1;  // its station lies over the sea: to the boat
  if (!Hurries(bot, pos)) return 0;
  const Task& t = *TaskOf(bot);
  const float off = std::fabs(WrapAngle(YawTo(pos, enemy) - YawTo(pos, t.at))), left = Dist2D(pos, Stations()[size_t(t.station)].at);
  if (t.job == Job::kBack) return off > 1.2f || dist > 30.0f ? 2 : 1;
  if (left < 14.0f) {
    const int team = t.job == Job::kDisarm || t.job == Job::kDefend ? game.now.round->defenders() : game.now.round->attackers;
    return dist < (Backed(bot, team, Stations()[size_t(t.station)].at) ? 3.0f : 9.0f) ? 0 : 1;
  }
  if (dist < 14.0f) return 0;             // face to face: first this
  if (off > 1.9f && dist > 30.0f) return 2;  // left behind
  const double clock = std::chrono::duration<double>(now.time_since_epoch() % std::chrono::hours(1)).count() + bot.index * 2.6;
  return std::fmod(clock, 7.0) >= How().stop ? 1 : 3;
}
// What a way costs over ground that is closed to its side: a stretch of it is worth a long way round.
float Closed(int team, const float p[3]) { return game.on && !rr::may_be(team, p[0], p[2]) ? 8.0f : 1.0f; }
// It has no hands free and no eyes for vehicles.
bool Busy(const Bot& bot) {
  const Task* t = TaskOf(bot);
  if (!t) return false;
  if (t->job == Job::kBack) return true;
  const Actor* a = t->job == Job::kArm || t->job == Job::kDisarm ? ActorOf(bot.player) : nullptr;
  return a && Dist2D(a->pos, Stations()[size_t(t->station)].at) < 25.0f;
}
bool Uses(const Bot& bot, Clock::time_point now) {
  const Task* t = TaskOf(bot);
  return t && now < t->use_until;
}
bool Posted(const Bot& bot, float* faces) {
  const Task* t = bot.errand && !bot.errand_vehicle ? TaskOf(bot) : nullptr;
  if (!t || !t->stands) return false;
  *faces = t->faces;
  return true;
}

// Who does not come away from a spot in half a minute although it wants to, on the sea map between hulls and rocks, and who stands on a
// carrier's deck with no plane to take, comes back at the base. That is no kill of the other side's: it costs no ticket (BotsTick).
void Unhang(uint8_t* base, Bot& bot, Task& t, const float pos[3], Clock::time_point now) {
  if (now - t.hung_looked < std::chrono::seconds(1)) return;
  const bool slept = now - t.hung_looked > std::chrono::seconds(3);
  t.hung_looked = now;
  if (slept || t.stands || Dist2D(pos, t.at) < 5.0f || bot.target || now - bot.enemy_seen_at < std::chrono::seconds(8) || Dist2D(pos, t.hung) > 3.0f) std::copy(pos, pos + 3, t.hung), t.hung_since = now;
  bool deck = false;
  if (const rr::Plan& plan = *game.now.plan; Attacks(bot.team) ? plan.has_ship : plan.has_their_ship) {
    const std::array<float, 3> ship = Place(Attacks(bot.team) ? plan.ship : plan.their_ship);
    deck = nav.water > -1e8f && pos[1] > nav.water + 9.0f && Dist2D(pos, ship.data()) < 170.0f && !bot.mount;
    if (deck) {
      std::lock_guard lock(g.mutex);
      for (uint32_t v : g.vehicles)
        if (float p[3]; deck && tick && IsPlane(VehicleName(base, v)) && !SeatPlayer(base, v, 0) && CachedPosition(*tick, base, v, p) && Dist2D(p, pos) < 60.0f && std::fabs(p[1] - pos[1]) < 6.0f) deck = false;
    }
  }
  if (!deck || slept) t.stranded = now;
  const bool hung = now - t.hung_since > std::chrono::seconds(30), stranded = now - t.stranded > std::chrono::seconds(10);
  if ((!hung && !stranded) || StandsIn(bot)) return;
  REXLOG_INFO("BF bots rush: {} is back at the base: {} at {:.1f} {:.1f} {:.1f} ({})", bot.name, stranded ? "no plane left on the deck" : "it did not come away for half a minute", pos[0], pos[1], pos[2], kJobName[int(t.job)]);
  bot.wedged = true, t.hung_since = t.stranded = now, std::copy(pos, pos + 3, bot.pin_at);
}

// A man with a wrench beside a damaged tank of his side, with nobody to fight and no station that calls: he goes up to it and works on it
// for some seconds, as a player does. True while he is at it; `out`: where he stands for that.
bool Repairs(uint8_t* base, const Bot& bot, Task& t, const float pos[3], Clock::time_point now, float out[3], float* faces) {
  const bool fights = bot.target || now - bot.enemy_seen_at < std::chrono::seconds(t.mends ? 2 : 5) || bot.under_fire > 0.4f;
  const auto speed_of = [&](uint32_t v) {
    for (const Actor& a : actors)
      if (a.vehicle == v) return a.speed;
    return 0.0f;
  };
  const auto driver_of = [&](uint32_t v) -> Bot* {
    const uint32_t who = SeatPlayer(base, v, 0);
    for (Bot& b : g.bots)
      if (who && b.player == who) return &b;
    return nullptr;
  };
  if (t.mends) {
    const float hp = VehicleHealth(base, t.mends);
    float at[3], yaw = 0;
    Bot* const driver = driver_of(t.mends);
    // (Its driver has seen him and lets him: for 3 s it may still roll out.)
    const bool rolls = speed_of(t.mends) > 2.0f && (!driver || now > t.mends_until - std::chrono::seconds(11));
    if (hp < 0 || hp > 0.97f || fights || now > t.mends_until || t.job == Job::kArm || t.job == Job::kDisarm || t.job == Job::kBack || !tick || !CachedPosition(*tick, base, t.mends, at) ||
        !Heading(*tick, base, t.mends, &yaw) || Dist2D(at, pos) > 22.0f || rolls || (driver && driver->target)) {
      if (hp > t.mends_from + 0.01f) REXLOG_INFO("BF bots rush: {} repairs a tank: {:.0f}% to {:.0f}%", bot.name, 100 * t.mends_from, 100 * hp);
      t.mends = 0, t.mends_next = now + std::chrono::seconds(15);
      return false;
    }
    if (driver) driver->tank_rest_until = std::max(driver->tank_rest_until, now + std::chrono::milliseconds(1200));
    // Beside its hull (3 m wide, 6 m long), on the side that he comes from.
    const float way = YawTo(at, pos), rel = way - yaw, side = std::fabs(std::sin(rel)), front = std::fabs(std::cos(rel));
    const float r = std::min(side > 0.01f ? 1.5f / side : 1e9f, front > 0.01f ? 3.1f / front : 1e9f) + 0.8f;
    out[0] = at[0] - std::sin(way) * r, out[1] = at[1], out[2] = at[2] + std::cos(way) * r, *faces = YawTo(pos, at);
    return true;
  }
  if (now < t.mends_next || fights || !tick || t.goes || t.with || (t.job != Job::kDefend && t.job != Job::kWait && t.job != Job::kGather)) return false;
  t.mends_next = now + std::chrono::milliseconds(1500);
  if (t.job == Job::kDefend && Stations()[size_t(t.station)].is != rr::Is::kResting) return false;
  if (WeaponsOf(base, Load32(base, bot.player + 500)).repair < 0) return false;
  const uint32_t side = Load32(base, bot.player + 48);
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (uint32_t v : vs) {
    float at[3];
    if (!CachedPosition(*tick, base, v, at) || Dist2D(at, pos) > 15.0f || std::fabs(at[1] - pos[1]) > 3.0f || !IsTank(VehicleName(base, v))) continue;
    const float hp = VehicleHealth(base, v);
    if (hp < 0.05f || hp > 0.8f || EnemyAboard(base, v, side)) continue;
    // One that moves stops for him when it is badly hit and its driver, a bot, has nobody to shoot at.
    if (const Bot* driver = driver_of(v); speed_of(v) > 1.0f && (hp > 0.6f || !driver || driver->target || now - driver->enemy_seen_at < std::chrono::seconds(4))) continue;
    if (std::any_of(tasks.begin(), tasks.end(), [&](const auto& o) { return o.second.mends == v; })) continue;
    t.mends = v, t.mends_from = hp, t.mends_until = now + std::chrono::seconds(14);
    return Repairs(base, bot, t, pos, now, out, faces);
  }
  return false;
}
// The tank that the bot is working on now, and stands beside.
uint32_t Mends(const Bot& bot, const float pos[3]) {
  const Task* t = game.on ? TaskOf(bot) : nullptr;
  return t && t->mends && bot.errand && !bot.errand_vehicle && Dist2D(pos, t->at) < 1.6f ? t->mends : 0;
}

// This tick's errand for the bot's job.
void Play(uint8_t* base, Bot& bot, const float pos[3], Clock::time_point now) {
  Task* task = TaskOf(bot);
  if (!task) return;
  Task& t = *task;
  const int team = int(Load32(base, bot.player + 48));
  if (team != 1 && team != 2) return;
  const float* at = Stations()[size_t(t.station)].at;
  if (t.job != t.said) {
    t.said = t.job;
    if (AuditOn()) REXLOG_INFO("BF bots rush: {} {} ({}), at {:.0f} {:.0f} {:.0f}", bot.name, kJobName[int(t.job)], t.station ? "B" : "A", pos[0], pos[1], pos[2]);
  }
  Unhang(base, bot, t, pos, now);
  t.stands = false;
  const uint32_t soldier = Load32(base, bot.player + 288);
  const auto to = [&](const float p[3]) {
    std::copy(p, p + 3, t.at), std::copy(p, p + 3, bot.errand_at);
    bot.errand = true, bot.errand_vehicle = 0;
  };
  const float d = Dist2D(pos, at), reach = float(game.now.round->numbers.reach);
  // Spots about the station, 6 to 14 s each, looking outward, more of them on the side that the others come from.
  const rr::Base& b = game.now.plan->bases[size_t(game.now.round->base)];
  const auto post_about = [&](const float at[3], const float there[3], float from, float till, float wide = kPi) {
    if (now >= t.spot_until || Dist2D(t.spot, at) > till + 2.0f) {
      const float way = YawTo(at, there);
      bool found = false;
      for (int tries = 0; tries < (sea::On() ? 16 : 9) && !found; ++tries) {
        const float a = way + (Rand01() + Rand01() - 1.0f) * wide, r = from + Rand01() * (till - from);
        float p[3] = {at[0] - std::sin(a) * r, at[1], at[2] + std::cos(a) * r}, on[3];
        if (!rr::may_be(team, p[0], p[2], 4.0f) || !Footing(p)) continue;
        if (botnav::Loaded()) {
          if (!botnav::Nearest(p, 1.0f, on)) continue;
          std::copy(on, on + 3, p);
        }
        found = Free(base, soldier, p);  // (no sandbag, no box and no wall there)
        if (found || tries == 0) std::copy(p, p + 3, t.spot);
      }
      t.post = -1, t.spot_until = now + std::chrono::milliseconds(6000 + int(Rand01() * 8000));
    }
    to(t.spot);
    if (Dist2D(pos, t.spot) < 1.5f) t.stands = true, t.faces = YawTo(at, t.spot);
  };
  const auto post = [&](float from, float till, float wide = kPi) {
    const rr::Spot& other = Attacks(team) ? b.defend[0] : b.attack[0];
    const float there[3] = {other.x, other.y, other.z};
    post_about(at, there, from, till, wide);
  };
  // To the station itself. Who is held up short of it tries another side.
  const auto up_to = [&] {
    if (d > 7.0f || std::fabs(pos[1] - at[1]) > 2.2f) {
      t.side = 0, t.side_until = {};
      to(at);
      return;
    }
    if (t.side_until == Clock::time_point{}) t.side_until = now + std::chrono::seconds(3);
    if (now >= t.side_until) ++t.side, t.side_until = now + std::chrono::milliseconds(3000);
    if (t.side) {
      const float from = YawTo(at, pos);
      for (int k = t.side; k < t.side + 6; ++k) {
        const float a = from + (k % 2 ? 1.0f : -1.0f) * float((k + 1) / 2 % 4) * (kPi / 3);
        const float p[3] = {at[0] - std::sin(a) * 1.7f, at[1], at[2] + std::cos(a) * 1.7f};
        if (botnav::Loaded() && !botnav::OnMesh(p, 0.5f)) continue;
        to(p);
        return;
      }
    }
    to(at);
  };
  if (float p[3], way = 0; Repairs(base, bot, t, pos, now, p, &way)) {
    to(p), t.stands = Dist2D(pos, p) < 1.2f, t.faces = way;
    return;
  }
  // Beside a real player: some steps from him, on the side that he goes to; round about him and looking outward while he holds the key.
  if (const Actor* real = t.with ? ActorOf(t.with) : nullptr; real && !real->vehicle && (t.job == Job::kPush || t.job == Job::kGather || t.job == Job::kHold || t.job == Job::kDefend)) {
    const bool at_work = Stations()[size_t(t.station)].hand == t.with;
    const rr::Spot& other = Attacks(team) ? b.defend[0] : b.attack[0];
    const float there[3] = {other.x, other.y, other.z};
    post_about(real->pos, at_work || !Attacks(team) || Dist2D(real->pos, at) < 9.0f ? there : at, 3.5f, at_work ? 7.0f : 8.0f, at_work ? kPi : kPi * 0.6f);
    return;
  }
  if (t.round && (t.job != Job::kPush || Dist2D(pos, t.via.data()) < 9.0f || d < 25.0f)) t.round = false;
  if ((t.job == Job::kPush || t.job == Job::kArm) && now < t.go_at) {  // not all on one and the same moment
    to(t.at), t.stands = Dist2D(pos, t.at) < 2.0f, t.faces = YawTo(pos, at);
    return;
  }
  switch (t.job) {
    case Job::kArm:
    case Job::kDisarm: {
      if (t.job == Job::kArm) game.nearest = std::min(game.nearest, d);
      // A real player who holds the key has the station, and one who is on his way to it gets the time to take it: the others keep the
      // enemy off meanwhile. A bot that is at it already stays there: its work goes over to whoever presses the key, and comes back to
      // it when they only tried it. An armed station does not wait for long.
      const rr::Station& station = Stations()[size_t(t.station)];
      const bool arms = t.job == Job::kArm;
      if (station.hand == bot.player) t.at_it = now;
      if (!RealNear(team, at, arms ? 20.0f : 8.0f) || StandsIn(bot)) {
        if (now > t.yield_until + std::chrono::seconds(10)) t.yield_until = {};
      } else if (t.yield_until == Clock::time_point{}) {
        t.yield_until = now + std::chrono::seconds(arms ? 9 : station.left(game.now.now) > 13.0 ? 3 : 0);
      }
      const bool his = !StandsIn(bot) && (now < t.yield_until || (arms && now < t.yield_until + std::chrono::seconds(5) && MateAt(team, at, 3.5f)));
      if (now - t.at_it > std::chrono::seconds(3) && ((station.hand != 0 && !station.hand_bot) || (station.hand != 0 && station.hand != bot.player && !StandsIn(bot) && RealNear(team, at, 3.0f)) || his)) {
        post(3.5f, 8.0f);
        break;
      }
      if (d > reach - 0.35f || std::fabs(pos[1] - at[1]) > 1.6f) {
        up_to();
        break;
      }
      to(pos), t.stands = true, t.faces = YawTo(pos, at), t.side_until = {};
      const bool close = bot.enemy && !Backed(bot, team, at) && std::any_of(actors.begin(), actors.end(), [&](const Actor& a) { return a.soldier == bot.enemy && Dist2D(a.pos, pos) < 11.0f; });
      if (!close) t.use_until = now + std::chrono::milliseconds(150), ++game.used;
      break;
    }
    case Job::kGather: {
      const Group& group = game.group[size_t(t.station)];
      if (!group.set) {
        to(game.over[size_t(t.station)].on ? game.over[size_t(t.station)].at.data() : at);
        break;
      }
      // Its own place among the others, the nearest free one that the station does not see; it stays there and has its eyes on the way in.
      if (now >= t.spot_until || Dist2D(t.spot, group.at) > 20.0f) {
        const std::array<float, 3>* best = nullptr;
        for (const auto& p : group.places) {
          const bool taken = std::any_of(tasks.begin(), tasks.end(), [&](const auto& o) { return &o.second != &t && o.second.job == Job::kGather && o.second.station == t.station && Dist2D(o.second.spot, p.data()) < 1.5f && ActorOf(o.first); });
          if (!taken && (!best || Dist2D(p.data(), pos) < Dist2D(best->data(), pos))) best = &p;
        }
        if (best) std::copy(best->begin(), best->end(), t.spot), t.spot_until = now + std::chrono::seconds(45);
        else {
          post_about(group.at, at, 1.0f, 12.0f);
          break;
        }
      }
      to(t.spot);
      if (Dist2D(pos, t.spot) < 1.5f) t.stands = true, t.faces = YawTo(pos, at);
      break;
    }
    case Job::kPush:
      if (t.round) to(t.via.data());
      else post(4.0f, 13.0f);
      break;
    case Job::kHold: post(5.0f, 16.0f); break;
    case Job::kDefend: {
      // Of ten: four at the station, four before it, two far out towards the others. At a base's last one, where all of them are, one
      // of the first four stands far out too. All come in when it is armed.
      const bool last = Stations()[size_t(1 - t.station)].is == rr::Is::kBlown;
      const int k = last && bot.index % 10 == 0 ? 9 : bot.index % 10, at_it = 8 - int(How().before);
      if (Stations()[size_t(t.station)].is == rr::Is::kArmed) post(4.0f, 9.0f);
      else if (k < 8 && TakePost(bot, t, pos, now)) {  // behind the sandbags, or wherever else it has something before it and sees them come
        to(t.spot);
        if (Dist2D(pos, t.spot) < 1.0f) t.stands = true, t.faces = posts[t.station].best[size_t(t.post)].faces;
      } else if (k < at_it) post(4.0f, 14.0f);
      else post(k < 8 ? 16.0f : 34.0f, k < 8 ? 32.0f : 52.0f, kPi * 0.45f);
      break;
    }
    case Job::kBack: to(at); break;
    case Job::kWait: {
      const rr::Spot& start = b.attack[size_t(bot.index) % b.attack.size()];
      const std::array<float, 3> here = game.line && !game.now.round->open ? game.line_at : Place(start);
      post_about(here.data(), at, 1.0f, 12.0f);
      break;
    }
    default: break;
  }
}

// What a bot's way leads to, for the boats of the sea map: its job's station. nullptr: it has no job.
const float* Aim(const Bot& bot) {
  const Task* t = TaskOf(bot);
  return t ? Stations()[size_t(t->station)].at : nullptr;
}

// Whether a bot goes over the sea to its station: the station lies on other land, or there is a bridge or a ford on the way, which one
// half of the attackers leaves to the other while it is still before it and a boat waits.
bool Sails(const Bot& bot, const float pos[3]) {
  const Task* t = TaskOf(bot);
  if (!t || !sea::On()) return false;
  const float* at = Stations()[size_t(t->station)].at;
  if (sea::Between(pos, at)) return true;
  const Game::Over& over = game.over[size_t(t->station)];
  return over.on && bot.index / 2 % 2 && Attacks(bot.team) && !t->goes && (t->job == Job::kGather || t->job == Job::kPush) && Dist2D(pos, at) > Dist2D(over.at.data(), at) - 8.0f;
}

// A tank's place in this game: about the station that is fought for.
// All the stations of the plan: where the ways for tanks lead to.
std::vector<std::array<float, 3>> Places() {
  std::vector<std::array<float, 3>> out;
  if (game.on)
    for (const rr::Base& b : game.now.plan->bases)
      for (const rr::Spot& s : b.station) out.push_back(Place(s));
  return out;
}
bool TankPlace(int team, float at[3]) {
  if (!game.on || (team != 1 && team != 2)) return false;
  int k = game.favourite;
  for (int i = 0; i < 2; ++i)
    if (Stations()[size_t(i)].is == rr::Is::kArmed) k = i;
  if (Stations()[size_t(k)].is == rr::Is::kBlown) k = 1 - k;
  std::copy(Stations()[size_t(k)].at, Stations()[size_t(k)].at + 3, at);
  return true;
}
// Where a plane fights: over the station that the ground fights for.
bool PlanePlace(int team, float at[3]) { return TankPlace(team, at); }
// A tank's driver at a station that its side could use, with nobody of it on foot about: it gets out and does it.
bool TankerGoes(const Bot& bot, int team, const float at[3], Clock::time_point now) {
  if (!game.on || (team != 1 && team != 2)) return false;
  Task& t = tasks[bot.player];
  float place[3];
  TankPlace(team, place);
  const auto wanted = Attacks(team) ? rr::Is::kResting : rr::Is::kArmed;
  bool useful = false;
  for (const rr::Station& s : Stations()) useful = useful || (s.is == wanted && Dist2D(s.at, place) < 1.0f);
  if (!useful || Dist2D(at, place) > 26.0f || std::fabs(at[1] - place[1]) > 6.0f) {
    t.beside = {};
    return false;
  }
  if (t.beside == Clock::time_point{}) t.beside = now;
  if (now - t.beside < std::chrono::seconds(6)) return false;  // its gun first
  for (const Actor& a : actors)
    if (a.team == team && !a.vehicle && a.player != bot.player && Dist2D(a.pos, place) < 40.0f) return false;
  t.beside = now;
  return true;
}

// An attacker comes back beside a squad mate who is nearer to the fight, as a player picks one on the deploy screen: three times of
// four, and only where no enemy is about. The place is behind the mate, seen from the station.
bool BesideMate(uint8_t* base, const Bot& bot, int team, float mark[3], float* yaw) {
  if (!Attacks(team) || !game.now.round->open || Rand01() > How().beside || !botnav::Loaded()) return false;
  const uint32_t squad = Load32(base, bot.player + 52);
  if (squad >= 24) return false;
  const std::array<float, 3> start = Place(game.now.plan->bases[size_t(game.now.round->base)].attack[0]);
  const Actor* mate = nullptr;
  float best = 1e9f;
  const float* to = nullptr;
  for (const rr::Station& st : Stations()) {
    if (st.is == rr::Is::kBlown) continue;
    const float whole_way = Dist2D(start.data(), st.at);
    for (const Actor& a : actors) {
      if (a.team != team || a.vehicle || a.player == bot.player || Load32(base, a.player + 52) != squad) continue;
      const float d = Dist2D(a.pos, st.at);
      if (d < 16.0f || d > 80.0f || d > whole_way - 25.0f || d > best || !botnav::OnMesh(a.pos, 0.6f) || !rr::may_be(team, a.pos[0], a.pos[2], 2.0f)) continue;
      if (std::any_of(actors.begin(), actors.end(), [&](const Actor& e) { return e.team != team && e.soldier && Dist2D(e.pos, a.pos) < 15.0f; })) continue;
      if (std::any_of(g.bots.begin(), g.bots.end(), [&](const Bot& b) { return b.player == a.player && b.under_fire > 0.4f; })) continue;
      best = d, mate = &a, to = st.at;
    }
  }
  if (!mate) return false;
  const float away = YawTo(to, mate->pos);
  for (int k = 0; k < 9; ++k) {
    const float a = away + (k % 2 ? 1.0f : -1.0f) * float((k + 1) / 2) * 0.6f, r = 1.8f + Rand01() * 1.4f;
    mark[0] = mate->pos[0] - std::sin(a) * r, mark[1] = mate->pos[1], mark[2] = mate->pos[2] + std::cos(a) * r;
    if (!botnav::OnMesh(mark, 0.4f)) continue;
    *yaw = YawTo(mark, to), ++game.beside;
    return true;
  }
  return false;
}

// What a grenade would do for the side: 2 this one has his hands on a station, 1 he is beside one that still stands (at `at`), 0 neither.
// `key` names this one try of his at it.
int HandNear(const float at[3], uint32_t player, uint64_t* key) {
  if (!game.on) return 0;
  int beside = 0;
  for (int k = 0; k < 2; ++k) {
    const rr::Station& s = Stations()[size_t(k)];
    if (s.is == rr::Is::kBlown) continue;
    if (s.hand == player && player) {
      if (key) *key = (uint64_t(player) << 24) ^ (uint64_t(game.now.round->base * 2 + k) << 56) ^ uint64_t(game.now.now / 15.0);
      return 2;
    }
    if (at && Dist2D(at, s.at) < 6.0f && std::fabs(at[1] - s.at[1]) < 4.0f) beside = 1;
  }
  return beside;
}

// ---- the machine guns
//
// A defender whose station stands mans one that looks at the ways in, and an attacker who holds an armed station too: one for each
// station. It leaves it again when the station is armed or gone.
struct GunSees {
  int base = -1;
  bool sees = false;
};
std::unordered_map<uint32_t, GunSees> gun_sees;  // by gun
void ForgetGuns() { gun_sees.clear(); }  // (a gun of the next base or map can lie at the same address)
constexpr float kGunArc = 1.0f;
// Nobody of the attackers has been near a station of this base yet: the time to man the guns. Once it is fought for only who is close by
// goes to one: of those who set out for a gun 30 to 50 m off in the middle of a fight one in ten got there.
bool Quiet() { return game.on && !game.touched; }
float GunReach() { return Quiet() ? 70.0f : 22.0f; }
bool GunWanted(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, uint32_t gun, const float at[3]) {
  if (!game.on || bot.target || StandsIn(bot) || Clock::now() - bot.enemy_seen_at < std::chrono::seconds(4) || bot.under_fire > 0.3f) return false;
  const Task* t = TaskOf(bot);
  if (!t || (t->job != Job::kDefend && t->job != Job::kHold) || t->with) return false;
  const rr::Station& s = Stations()[size_t(t->station)];
  if ((t->job == Job::kDefend) != (s.is == rr::Is::kResting) || Dist2D(at, s.at) > 58.0f || !rr::may_be(int(Load32(base, bot.player + 48)), at[0], at[2], 0.0f)) return false;
  const uint32_t side = Load32(base, bot.player + 48);
  for (const Actor& a : actors)  // one gunner a station
    if (uint32_t(a.team) == side && a.vehicle && a.vehicle != gun && Dist2D(a.pos, s.at) < 60.0f && VehicleName(base, a.vehicle) == "HMG") return false;
  for (const Bot& o : g.bots)
    if (&o != &bot && o.mount && o.mount != gun && Load32(base, o.player + 48) == side && VehicleName(base, o.mount) == "HMG") {
      const Task* ot = TaskOf(o);
      if (ot && ot->station == t->station) return false;
    }
  float yaw = 0;
  if (!Heading(ctx, base, gun, &yaw)) return false;
  const auto in_arc = [&](const float p[3], float from, float to) {
    const float d = Dist2D(at, p);
    return d > from && d < to && std::fabs(WrapAngle(YawTo(at, p) - yaw)) < kGunArc;
  };
  for (const Actor& a : actors)
    if (uint32_t(a.team) != side && a.kind == brain::Kind::kInfantry && in_arc(a.pos, 12.0f, 110.0f)) return true;
  GunSees& known = gun_sees[gun];
  if (known.base != game.now.round->base && !posts[t->station].ways.empty()) {
    known.base = game.now.round->base, known.sees = false;
    const float eye[3] = {at[0], at[1] + 1.5f, at[2]};
    for (const auto& w : posts[t->station].ways) known.sees = known.sees || (in_arc(w.data(), 10.0f, 110.0f) && InSight(base, soldier, eye, w.data()));
  }
  return known.base == game.now.round->base && known.sees && t->job == Job::kDefend;
}
// Why a gunner gets off now; nullptr: he stays. `idle`: seconds without a target.
const char* GunLeft(uint8_t* base, const Bot& bot, const float at[3], double idle) {
  const int team = int(Load32(base, bot.player + 48));
  if (!rr::may_be(team, at[0], at[2], 0.0f)) return "its base has fallen";
  const rr::Station* s = nullptr;
  for (const rr::Station& k : Stations())
    if (!s || Dist2D(k.at, at) < Dist2D(s->at, at)) s = &k;
  if (Dist2D(s->at, at) > 60.0f) return "the fight has moved on";
  const bool works = Attacks(team) ? s->is == rr::Is::kArmed : s->is == rr::Is::kResting;
  if (!works && idle > 2.0) return s->is == rr::Is::kBlown ? "its station is gone" : Attacks(team) ? "its station is not armed" : "its station is armed";
  return idle > 40.0 ? "nothing to shoot at" : nullptr;
}

// ---- what they say of the stations (bot_chat.cpp), once a second
//
namespace botchat = bf1943::botchat;
// A bot's station as a squad leader names it: where he goes with at least one of his squad.
std::string GoalName(const uint8_t* base, const Bot& bot) {
  const Task* t = TaskOf(bot);
  if (!game.on || !t || (t->job != Job::kGather && t->job != Job::kPush && t->job != Job::kDefend) || !game.now.round->open) return "";
  const uint32_t squad = Load32(base, bot.player + 52), side = Load32(base, bot.player + 48);
  int with = 0, others = 0;
  for (const Bot& b : g.bots)
    if (const Task* o = b.player != bot.player && Load32(base, b.player + 52) == squad && Load32(base, b.player + 48) == side && ActorOf(b.player) ? TaskOf(b) : nullptr; o)
      ++(o->station == t->station ? with : others);
  return squad < 24 && with > others ? t->station ? "B" : "A" : "";
}
void Speak(const uint8_t* base, const std::vector<botchat::Who>& bots) {
  using W = botchat::StationWord;
  static int was_base = -1;
  static rr::Is was[2] = {};
  static uint32_t covered[2] = {};
  if (!game.on || !game.now.round->running()) {
    was_base = -1;
    return;
  }
  const rr::Round& round = *game.now.round;
  const auto& pair = Stations();
  if (was_base != round.base) was_base = round.base, was[0] = pair[0].is, was[1] = pair[1].is, covered[0] = covered[1] = 0;
  const int ours = round.attackers, theirs = round.defenders();
  for (int k = 0; k < 2; ++k) {
    const rr::Station& s = pair[size_t(k)];
    const std::string letter = k ? "B" : "A", other = k ? "A" : "B";
    const bool other_left = pair[size_t(1 - k)].is != rr::Is::kBlown;
    if (s.is != was[k]) {
      const rr::Is before = was[k];
      was[k] = s.is, covered[k] = 0;
      if (s.is == rr::Is::kArmed) botchat::Station(ours, W::kOursArmed, letter, other, "", "", bots), botchat::Station(theirs, W::kTheirsArmed, letter, other, "", "", bots);
      else if (s.is == rr::Is::kResting && before == rr::Is::kArmed) botchat::Station(theirs, W::kSaved, letter, other, "", game.disarmed_by, bots), botchat::Station(ours, W::kUndone, letter, other, "", "", bots);
      else if (s.is == rr::Is::kBlown && other_left) botchat::Station(ours, W::kOursGone, letter, other, "", "", bots), botchat::Station(theirs, W::kTheirsGone, letter, other, "", "", bots);
      continue;
    }
    if (s.is == rr::Is::kArmed && !s.hand_name.empty()) game.disarmed_by = s.hand_name;
    if (s.is != rr::Is::kResting) continue;
    if (s.hand && s.hand_bot && covered[k] != s.hand && s.done < 0.5f) covered[k] = s.hand, botchat::Station(ours, W::kCover, letter, other, s.hand_name, "", bots);
    // Many of them at one station, and whoever says so has seen them himself or knows it from those who have.
    std::vector<uint32_t> seen;
    for (const Bot& b : g.bots)
      if (int(Load32(base, b.player + 48)) == theirs)
        for (const Bot::Contact& c : b.contacts)
          if (c.spotted && brain::Kind(c.kind) == brain::Kind::kInfantry && Dist2D(c.seen_pos, s.at) < 35.0f && Clock::now() - c.seen_at < std::chrono::seconds(4) &&
              std::find(seen.begin(), seen.end(), c.player) == seen.end())
            seen.push_back(c.player);
    if (seen.size() >= 5) botchat::Station(theirs, W::kMany, letter, other, "", "", bots);
  }
}

// How well a bot sees, reacts and aims against another bot. Not by the skill that was chosen: with good bots on both sides no base was
// ever taken, with bad ones each. They all are Regular ones among themselves, so that the skill says how hard the enemy is on a player
// and not who wins. And one side is better than the other, by the base (its word `odds`, 0 even): who defends stands and shoots first
// at who comes running, so with the same skill on both sides every base would be held. A real player meets nothing of this: each bot
// has the chosen skill against him, on both sides and at every base. False: this round is not Rush, and nothing was changed.
bool Among(brain::Tuning& t, int team) {
  if (!game.on || (team != 1 && team != 2)) return false;
  t = EvenTune();
  Sharpen(t);
  float odds = game.now.plan->bases[size_t(game.now.round->base)].odds;
#if defined(BF_DEV_TOOLS)
  static const std::vector<float> tried = [] {  // one for all bases, or one for each: "0.2,0.9,0.7,0.9,0.6"
    std::vector<float> out;
    for (const char* e = std::getenv("BF_DEV_RUSH_ODDS"); e && *e;) {
      char* end = nullptr;
      out.push_back(std::strtof(e, &end));
      e = *end == ',' ? end + 1 : nullptr;
    }
    return out;
  }();
  if (!tried.empty()) odds = tried[std::min(size_t(game.now.round->base), tried.size() - 1)];
#endif
  const float k = Attacks(team) ? 1.0f / (1.0f + odds) : 1.0f + odds;  // longer times and wider errors for who has the better place
  t.detect_time *= k, t.reaction_min *= k, t.reaction_max *= k, t.aim_error *= k, t.aim_swing *= k, t.aim_settle /= k, t.track_lag *= k;
  return true;
}
// The values for what it does now: with this enemy, and with whoever it fights or looks for.
const brain::Tuning& For(const Bot&, uint32_t enemy) {
  const Actor* a = game.on && enemy ? ActorOf(enemy) : nullptr;
  return !game.on || (a && Real(*a)) ? Tune() : EvenTune();
}
const brain::Tuning& For(const Bot& bot) { return !game.on || bot.meets_real ? Tune() : EvenTune(); }

// ---- the audit (BF_BOT_AUDIT=1)
//
// How long until a bot fires at somebody it has just come to see, and how much of its fire has the aim on his body: by side, at bots and at
// real players. And how often a real player near a station has two of his side with him, and who arms.
void WatchShot(const Bot& bot, Clock::time_point now, double dt) {
  if (!game.on || !bot.target || bot.weapon_slot != 0 || !AuditOn()) return;
  const Actor *a = ActorOf(bot.target), *self = ActorOf(bot.player);
  if (!a || !self || a->kind != brain::Kind::kInfantry || self->vehicle) return;
  const Bot::Contact* c = nullptr;
  for (const Bot::Contact& k : bot.contacts)
    if (k.player == bot.target && k.visible) c = &k;
  if (!c) return;
  static std::unordered_map<uint32_t, Clock::time_point> counted;  // by bot: the sighting that was counted
  ShotTotals& s = shot_totals[Attacks(bot.team) ? 0 : 1][Real(*a) ? 1 : 0];
  if (Clock::time_point& last = counted[bot.player]; last != c->first_in_sight) last = c->first_in_sight, ++s.first, s.wait += std::chrono::duration<double>(now - c->first_in_sight).count();
  const float eye[3] = {self->pos[0], self->pos[1] + 1.6f, self->pos[2]}, mid[3] = {a->pos[0], a->pos[1] + 0.9f, a->pos[2]}, d = Dist2D(eye, mid);
  s.fired += dt, s.on += std::fabs(WrapAngle(bot.yaw - YawTo(eye, mid))) * d < 0.35f && std::fabs(bot.pitch - PitchTo(eye, mid)) * d < 0.9f ? dt : 0;
}
void WatchReal() {
  const auto& pair = Stations();
  static rr::Is was[2] = {};
  static int was_base = -1;
  if (was_base != game.now.round->base) was_base = game.now.round->base, was[0] = pair[0].is, was[1] = pair[1].is;
  for (int k = 0; k < 2; ++k) {
    if (was[k] != pair[size_t(k)].is && pair[size_t(k)].is == rr::Is::kArmed)
      for (const Actor& a : actors)
        if (a.player == pair[size_t(k)].armed_by) ++(Real(a) ? real_totals.armed : real_totals.armed_bots);
    was[k] = pair[size_t(k)].is;
  }
  if (!game.now.round->open) return;
  for (const Actor& r : actors) {
    if (!Real(r) || r.vehicle || std::none_of(pair.begin(), pair.end(), [&](const rr::Station& s) { return s.is != rr::Is::kBlown && Dist2D(s.at, r.pos) < 80.0f; })) continue;
    int with = 0;
    for (const Actor& a : actors) with += a.team == r.team && a.player != r.player && !a.vehicle && !Real(a) && Dist2D(a.pos, r.pos) < 15.0f;
    ++real_totals.there, real_totals.with_two += with >= 2, real_totals.alone += with == 0;
  }
}
void FightLog() {
  std::string all;
  for (int i = 0; i < 2; ++i)
    for (int k = 0; k < 2; ++k)
      if (const ShotTotals& s = shot_totals[i][k]; s.first) all += fmt::format(" {} at {}: {} times, first shot after {:.3f} s, {:.0f} s of fire, {:.1f}% on the body;", i ? "defenders" : "attackers", k ? "players" : "bots", s.first, s.wait / s.first, s.fired, 100 * s.on / std::max(s.fired, 0.01));
  REXLOG_INFO("BF bots rush fights:{}", all);
  if (real_totals.there) REXLOG_INFO("BF bots rush real: near a station for {} s, {:.0f}% of it with two mates within 15 m, {:.0f}% alone; {} stations armed by them, {} by bots", real_totals.there, 100.0 * real_totals.with_two / real_totals.there, 100.0 * real_totals.alone / real_totals.there, real_totals.armed, real_totals.armed_bots);
  const GroundTotals& t = ground_totals;
  REXLOG_INFO("BF bots rush ways: {} planned, {} corners apart, {} bent round something, {} times there was no way round it, {} rays; {} second ways, {} sheltered places, {} posts, {} steps jumped", t.ways, t.wide, t.bent, t.shut, t.rays, t.others, t.shelters, t.posts, t.jumps);
}

// The boats that lie at a shore or are on their way to one, for whoever steers another: it lands beside them.
void Moored(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t own) {
  sea::moored.clear();
  std::lock_guard lock(g.mutex);
  for (uint32_t v : g.vehicles) {
    float p[3];
    if (v == own || !IsBoat(base, v)) continue;
    const uint32_t driver = SeatPlayer(base, v, 0);
    if (!driver && CachedPosition(ctx, base, v, p)) sea::moored.push_back({p[0], p[2]});
    if (driver)
      for (const Bot& b : g.bots)
        if (b.player == driver && b.player != bot.player && !b.boat_path.empty()) sea::moored.push_back({b.boat_path.back()[0], b.boat_path.back()[2]});
  }
}

// How long a boat's driver waits for mates. One that has to fall back takes who is there: a crew that waited died when the time was over.
int Waits(const Bot& bot) {
  const Task* t = TaskOf(bot);
  return t && t->job == Job::kBack ? 3 : 10;
}
// How many metres nearer a boat seems because of those who take it already. Who lands alone dies alone, so a boat with a few is better than
// an empty one. With four it is a crew: more of them only keep it at the shore, while the boats beside it lie there.
float Company(uint32_t taken) { return !taken ? 0.0f : taken < 4 ? 45.0f : -20.0f; }
// Whether a boat's driver need not wait any longer: three are aboard and nobody else is on the way to it.
bool Sets(uint32_t boat, uint32_t aboard) {
  return game.on && aboard >= 3 && std::none_of(g.bots.begin(), g.bots.end(), [&](const Bot& b) { return b.boat == boat; });
}

// ---- The hulls in the water ----
//
// A landing boat is 11 m long and 3.5 m wide. Who swims goes straight, so a boat that lay in his way held him for half a minute. And who
// wanted to get in came to its bow or its stern, 6 m from its middle, where he did not count as being at it: one man in three gave up.
constexpr float kHullLong = 5.6f, kHullWide = 1.8f;  // half of it
struct Hull {
  float x = 0, z = 0, fx = 0, fz = 1;  // its middle, and the way it points
  // A place as the hull has it: along it, and across it.
  std::array<float, 2> Of(const float p[3]) const { return {(p[0] - x) * fx + (p[2] - z) * fz, (p[0] - x) * fz - (p[2] - z) * fx}; }
  bool Has(const float p[3], float more) const {
    const auto q = Of(p);
    return std::fabs(q[0]) < kHullLong + more && std::fabs(q[1]) < kHullWide + more;
  }
  // Whether the straight way from a to b goes through it, or nearer to it than `more`.
  bool Bars(const float a[3], const float b[3], float more) const {
    const auto p = Of(a), q = Of(b);
    float from = 0, to = 1;
    for (size_t i = 0; i < 2; ++i) {
      const float half = (i ? kHullWide : kHullLong) + more, d = q[i] - p[i];
      if (std::fabs(d) < 1e-4f) {
        if (std::fabs(p[i]) >= half) return false;
        continue;
      }
      const float u = (-half - p[i]) / d, v = (half - p[i]) / d;
      from = std::max(from, std::min(u, v)), to = std::min(to, std::max(u, v));
    }
    return to > from;
  }
};
// The boats that lie still about a place, but for one.
std::vector<Hull> Hulls(PPCContext& ctx, uint8_t* base, const float pos[3], uint32_t but) {
  std::vector<Hull> out;
  std::lock_guard lock(g.mutex);
  for (uint32_t v : g.vehicles) {
    float p[3], yaw = 0;
    if (v == but || !IsBoat(base, v) || !CachedPosition(ctx, base, v, p) || Dist2D(p, pos) > 60.0f || !Heading(ctx, base, v, &yaw)) continue;
    if (std::any_of(actors.begin(), actors.end(), [&](const Actor& a) { return a.vehicle == v && a.speed > 1.5f; })) continue;
    out.push_back({p[0], p[2], -std::sin(yaw), std::cos(yaw)});
  }
  return out;
}
// The corners of the shortest way from a to b round them. None: straight on.
std::vector<std::array<float, 3>> PastHulls(const std::vector<Hull>& hulls, const float a[3], const float b[3]) {
  constexpr float kOff = 1.1f, kCorner = 1.6f;
  // (For who is at a hull already, or goes to a place beside one, only its planks count.)
  const auto shut = [&](const float* p, const float* q, bool first, bool last) {
    return std::any_of(hulls.begin(), hulls.end(), [&](const Hull& h) {
      if ((first && h.Has(p, 0.1f)) || (last && h.Has(q, 0.1f))) return false;
      return h.Bars(p, q, (first && h.Has(p, kOff)) || (last && h.Has(q, kOff)) ? 0.1f : kOff);
    });
  };
  if (!shut(a, b, true, true)) return {};
  std::vector<std::array<float, 3>> at = {{a[0], a[1], a[2]}, {b[0], b[1], b[2]}};
  for (const Hull& h : hulls)
    for (int k = 0; k < 4; ++k) {
      const float u = (k & 1 ? 1.0f : -1.0f) * (kHullLong + kCorner), w = (k & 2 ? 1.0f : -1.0f) * (kHullWide + kCorner);
      const std::array<float, 3> c = {h.x + h.fx * u + h.fz * w, a[1], h.z + h.fz * u - h.fx * w};
      if (std::none_of(hulls.begin(), hulls.end(), [&](const Hull& o) { return o.Has(c.data(), 0.6f); })) at.push_back(c);
    }
  const size_t n = at.size();
  std::vector<float> far_off(n, 1e9f);
  std::vector<size_t> by(n, 0);
  std::vector<bool> done(n, false);
  far_off[0] = 0;
  for (;;) {
    size_t i = n;
    for (size_t k = 0; k < n; ++k)
      if (!done[k] && far_off[k] < 1e8f && (i == n || far_off[k] < far_off[i])) i = k;
    if (i == n) return {};
    if (i == 1) break;
    done[i] = true;
    for (size_t k = 1; k < n; ++k)
      if (const float d = far_off[i] + Dist2D(at[i].data(), at[k].data()); !done[k] && d < far_off[k] && !shut(at[i].data(), at[k].data(), i == 0, k == 1)) far_off[k] = d, by[k] = i;
  }
  std::vector<std::array<float, 3>> out;
  for (size_t k = by[1]; k > 0; k = by[k]) out.insert(out.begin(), at[k]);
  return out;
}
// The way of who swims or wades, led round the boats that lie in it. The one that he wants to get into may be touched.
void RoundHulls(PPCContext& ctx, uint8_t* base, Bot& bot, const float pos[3]) {
  if (!game.on || !sea::On() || bot.path.empty() || pos[1] > nav.water + 0.5f) return;
  const std::vector<Hull> hulls = Hulls(ctx, base, pos, bot.errand ? bot.errand_vehicle : 0);
  if (hulls.empty()) return;
  std::array<float, 3> from = {pos[0], pos[1], pos[2]};
  for (size_t i = 0; i < bot.path.size() && Dist2D(pos, from.data()) < 40.0f; ++i) {
    const std::array<float, 3> to = bot.path[i];
    for (const auto& c : PastHulls(hulls, from.data(), to.data())) {
      bot.path.insert(bot.path.begin() + std::ptrdiff_t(i), c);
      if (bot.path_fence.size() >= i) bot.path_fence.insert(bot.path_fence.begin() + std::ptrdiff_t(i), uint8_t(0));
      ++i;
    }
    from = to;
  }
}
// Whether a man is near enough to a boat to get in: at its bow, its stern or its side.
bool Beside(PPCContext& ctx, uint8_t* base, uint32_t boat, const float at[3], const float pos[3]) {
  float yaw = 0;
  if (!game.on || !Heading(ctx, base, boat, &yaw)) return false;
  return Hull{at[0], at[2], -std::sin(yaw), std::cos(yaw)}.Has(pos, 2.0f);
}
// Whether a man comes no nearer to the boat that he wants, for 7 s in the water or 12 s on land, with nobody to fight. He goes on without it.
// Or it has left: when a base had fallen, most of a side ran after a boat that two had taken, for 40 s, while two others lay there.
bool Hangs(const Bot& bot, const float at[3], const float pos[3], Clock::time_point now) {
  struct Try {
    uint32_t boat = 0;
    float nearest = 0;
    Clock::time_point since{}, seen{};
    std::array<float, 3> lay{};  // where it lay when he chose it
  };
  static std::unordered_map<uint32_t, Try> tries;
  if (!game.on) return false;
  Try& t = tries[bot.player];
  const float d = Dist2D(at, pos);
  if (t.boat != bot.boat || now - t.seen > std::chrono::milliseconds(1500)) t.lay = {at[0], at[1], at[2]};
  const auto lay = t.lay;
  if (d > 9.0f && Dist2D(at, lay.data()) > 7.0f) return t = {}, true;
  if (t.boat != bot.boat || d < t.nearest - 1.0f || bot.target || now - t.seen > std::chrono::milliseconds(1500)) t = {bot.boat, d, now, now, lay};
  t.seen = now;
  return now - t.since > std::chrono::seconds(Swims(pos) ? 7 : 12);
}

// Where who swims goes on land for what it wants. On the Isle of Arran in Conquest too: a crew that got out beside its boat swam across the
// castle's whole bay, along a way over the open sea or straight for its flag, and was two minutes in the water.
bool Ashore(PPCContext& ctx, uint8_t* base, const Bot& bot, const float pos[3], const float* aim, float shore[3]) {
  if (!sea::Apart() || !aim || !Swims(pos)) return false;
  if (bot.errand && bot.errand_vehicle && !bot.plan_move) return std::copy(bot.goal_pos, bot.goal_pos + 3, shore), true;  // (to its boat)
  Moored(ctx, base, bot, 0);
  return sea::Ashore(pos, aim, shore);
}
// In water in which only a hull, a pier or a rock can hold it. A short step to the side only comes back to the same hull: it goes along it, for
// longer than half a boat takes, and to the other side when that is closed as well.
bool Along(Bot& bot, const float pos[3], float yaw, Clock::time_point now) {
  if (!sea::Apart() || pos[1] > nav.water - 0.4f) return false;
  if (!bot.errand_vehicle && bot.stucks >= 2 && !bot.path.empty() && Dist2D(pos, bot.path.back().data()) < 6.0f && Swims(pos)) sea::Steep(bot.path.back().data());
  bot.detour_yaw = WrapAngle(yaw + ((bot.index / 2 + bot.stucks) % 2 ? 1.75f : -1.75f));
  bot.detour_until = now + std::chrono::milliseconds(2600);
  return true;
}

// Where it comes back. A carrier's deck is for the one who takes a plane there; everybody else comes back at the base.
uint32_t Spawn(PPCContext& ctx, const uint8_t* base, const Bot& bot, int team, const std::vector<uint32_t>& places) {
  if (!game.on || !(Attacks(team) ? game.now.plan->has_ship : game.now.plan->has_their_ship)) return 0;
  const rr::Spot& s = Attacks(team) ? game.now.plan->ship : game.now.plan->their_ship;
  const float ship[3] = {s.x, s.y, s.z};
  std::vector<uint32_t> deck, land;
  for (uint32_t e : places)
    if (float p[3]; Position(ctx, const_cast<uint8_t*>(base), e, p)) (Dist2D(p, ship) < 170.0f ? deck : land).push_back(e);
  if (land.empty() || deck.empty()) return 0;
  bool pilot = false, plane = false;
  for (const Bot& b : g.bots)
    if (b.player != bot.player)
      if (const Actor* a = ActorOf(b.player); a && a->team == team) pilot = pilot || a->kind == brain::Kind::kPlane || Dist2D(a->pos, ship) < 170.0f;
  {
    std::lock_guard lock(g.mutex);
    for (uint32_t v : g.vehicles)
      if (float p[3]; !plane && IsPlane(VehicleName(base, v)) && !SeatPlayer(const_cast<uint8_t*>(base), v, 0) && CachedPosition(ctx, const_cast<uint8_t*>(base), v, p))
        plane = Dist2D(p, ship) < 170.0f;
  }
  const std::vector<uint32_t>& from = plane && !pilot ? deck : land;
  return from[size_t(Rand01() * float(from.size())) % from.size()];
}
}  // namespace fresh::rushing
