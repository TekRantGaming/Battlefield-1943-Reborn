// Bots play Capture the Flag (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, before Think.
//
// Once a second each side's bots on foot are dealt jobs by where both flags are; a job is a place to go to (an errand: Think
// walks there, and it sees and shoots on the way). What the rules are and who may take what is in ctf_rules.h; the bots only
// ask (ctf::BotWantsTake), as a player does with the use key.
//
//   carry    the flag to its own flag's place; stops for a real team mate who comes for it
//   escort   the two nearest to a team mate who carries it, bot or player, one ahead and one behind
//   fetch    the enemy's flag from its base, or from where it lies
//   chase    whoever carries off its own flag: to where they will be, not to where they are
//   mend     its own flag where it lies: stands by it until it is home
//   guard    its own flag at home: spots about it, looking outward
//   (none)   the points between, as in Conquest: they bring soldiers and vehicles
namespace fresh {

enum class Job : uint8_t { kNone, kCarry, kEscort, kFetch, kChase, kMend, kGuard };
constexpr const char* kJobName[] = {"", "carries the flag home", "goes with the carrier", "goes for the flag", "after the flag's carrier", "brings its flag back",
                                    "guards its flag"};
struct Task {
  Job job = Job::kNone, said = Job::kNone;
  uint32_t mate = 0;             // kEscort: whom
  float spot[3] = {};            // kGuard: where it stands now
  Clock::time_point spot_until{}, yield_until{}, yield_again{};
  float at[3] = {};
  bool stands = false;
  float faces = 0;
  int side = 0;                  // the side it comes at a flag from (Reach), another one when it is held
  Clock::time_point side_until{};
  Clock::time_point beside{};    // since when its tank stands at the enemy's flag
};
std::unordered_map<uint32_t, Task> tasks;  // by player
struct FlagGame {
  bool on = false;
  bf1943::ctf::BotRound round;
  Clock::time_point read_at{}, dealt_at{}, said_at{};
  int dealt[3][7] = {};
  float nearest[3] = {};  // the furthest that side's fetchers came since the last line: metres to the enemy's flag
} flag_game;

const Actor* ActorAt(uint32_t player) {
  return player ? ActorOf(player) : nullptr;
}

// A real team mate on foot within `r` of a place (a flag, a carrier): theirs before a bot's.
const Actor* MateNear(int team, const float at[3], float r) {
  const Actor* best = nullptr;
  for (const Actor& a : actors)
    if (a.human && a.team == team && !a.vehicle && std::fabs(a.pos[1] - at[1]) < 4.0f && Dist2D(a.pos, at) < r) r = Dist2D(a.pos, at), best = &a;
  return best;
}

void DealJobs(uint8_t* base, Clock::time_point now) {
  rushing::Deal(base, now);  // (another mode's jobs, bots_rush.inc: each function below asks there first)
  FlagGame& f = flag_game;
  if (now - f.read_at < std::chrono::milliseconds(100)) return;
  f.read_at = now;
  const bool was = f.on;
  f.on = On(kFlag) && bf1943::ctf::ForBots(&f.round);
  if (!f.on) {
    if (was) tasks.clear();
    return;
  }
  if (now - f.dealt_at < std::chrono::seconds(1)) return;
  f.dealt_at = now;
  std::memset(f.dealt, 0, sizeof(f.dealt));
  bool between = false;
  for (const Flag& c : g.flags) between = between || c.takeable;
  for (int team = 1; team <= 2; ++team) {
    const auto& own = f.round.flags[team - 1];
    const auto& other = f.round.flags[2 - team];
    struct Man {
      const Actor* a;
      Task* t;
      int index;
      bool dealt = false;
    };
    std::vector<Man> men;
    for (const Bot& b : g.bots)
      if (const Actor* a = ActorOf(b.player); a && a->team == team && !a->vehicle) men.push_back({a, &tasks[b.player], int(b.index)});
    const int n = int(men.size());
    // The nearest free one to a place gets the job; who has it already counts as 15 m nearer, so that nobody swaps all the time.
    const auto deal = [&](Job job, const float at[3], int count, uint32_t mate, float reach) {
      for (int k = 0; k < count; ++k) {
        Man* best = nullptr;
        float best_d = reach;
        for (Man& m : men) {
          if (m.dealt || m.a->player == mate) continue;
          const float d = Dist2D(m.a->pos, at) - (m.t->job == job ? 15.0f : 0.0f);
          if (d < best_d) best_d = d, best = &m;
        }
        if (!best) return;
        best->dealt = true;
        if (best->t->job != job) best->t->spot_until = {};
        best->t->job = job, best->t->mate = mate;
        ++f.dealt[team][int(job)];
      }
    };
    if (other.state == bf1943::ctf::kCarried) {
      for (Man& m : men)
        if (m.a->player == other.carrier) m.dealt = true, m.t->job = Job::kCarry, ++f.dealt[team][int(Job::kCarry)];
      deal(Job::kEscort, other.pos, n >= 6 ? 2 : n >= 3 ? 1 : 0, other.carrier, 120.0f);
    }
    if (own.state == bf1943::ctf::kDropped) deal(Job::kMend, own.pos, std::max(1, n / 5 + 1), 0, 1e9f);
    if (own.state == bf1943::ctf::kCarried) deal(Job::kChase, own.pos, std::max(1, n / 2), 0, 1e9f);
    if (own.state == bf1943::ctf::kHome) deal(Job::kGuard, own.home, n >= 3 ? std::max(1, n / 5) : 0, 0, 1e9f);
    if (other.state != bf1943::ctf::kCarried) deal(Job::kFetch, other.pos, std::max(1, (n * 2 + 2) / 5), 0, 1e9f);
    for (Man& m : men)
      if (!m.dealt) {
        const Job job = between ? Job::kNone : m.index % 3 ? Job::kFetch : Job::kGuard;  // no points to take between the bases
        if (m.t->job != job) m.t->spot_until = {};
        m.t->job = job, ++f.dealt[team][int(job)];
      }
  }
  if (now - f.said_at > std::chrono::seconds(30) && (AuditOn() || REXCVAR_GET(bf_bots_log_detail))) {
    f.said_at = now;
    for (int t = 1; t <= 2; ++t)
      REXLOG_INFO("BF bots flag: {}: {} carry, {} escort, {} fetch ({:.0f} m from it at the nearest), {} chase, {} mend, {} guard; its flag {}, {} captures", t == 1 ? "the US" : "Japan",
                  f.dealt[t][1], f.dealt[t][2], f.dealt[t][3], f.nearest[t], f.dealt[t][4], f.dealt[t][5], f.dealt[t][6],
                  f.round.flags[t - 1].state == bf1943::ctf::kHome ? "home" : f.round.flags[t - 1].state == bf1943::ctf::kCarried ? "carried off" : "on the ground",
                  f.round.captured[t - 1]);
    f.nearest[1] = f.nearest[2] = 1e4f;
  }
}

bool Hurries(const Bot& bot);
bool GoesOn(const Bot& bot);

bool Carries(const Bot& bot) {
  if (rushing::On()) return rushing::Busy(bot);
  if (!flag_game.on) return false;
  const auto it = tasks.find(bot.player);
  return it != tasks.end() && it->second.job == Job::kCarry;
}

// Who has the flag, or is nearly at it, does not turn back into cover: it goes on, shooting as it runs.
bool Presses(const Bot& bot, const float pos[3]) {
  if (rushing::On()) return rushing::Presses(bot, pos);
  if (!flag_game.on || !bot.errand || bot.errand_vehicle) return false;
  const auto it = tasks.find(bot.player);
  return it != tasks.end() && (it->second.job == Job::kCarry || ((it->second.job == Job::kFetch || it->second.job == Job::kMend) && Dist2D(pos, it->second.at) < 14.0f));
}
// Whether it goes on with its way although it has an enemy in sight: 0 no, 1 shooting as it walks, 2 it runs and lets them be,
// 3 it stands and aims for a moment.
// Two sides that both stand and shoot meet in the middle of the island and never get to a flag (runs f1 to f3, no flag taken in
// 13 minutes). So a team goes on in bounds: 4 s forward and 3 s of standing and aiming, each man at another time, so that
// some always shoot while others run.
int RunsOn(const Bot& bot, const float pos[3], const float enemy[3], float dist, Clock::time_point now) {
  if (rushing::On()) return rushing::RunsOn(bot, pos, enemy, dist, now);
  if (!Hurries(bot)) return 0;
  const Task& t = tasks.find(bot.player)->second;
  if (t.stands) return 0;
  const float off = std::fabs(WrapAngle(YawTo(pos, enemy) - YawTo(pos, t.at)));  // the enemy against its way
  if (t.job == Job::kCarry) return dist > 35.0f || off > 1.2f ? 2 : 1;
  const float left = Dist2D(pos, t.at);
  if (t.job != Job::kEscort && left < 14.0f) return 1;
  if (dist < 14.0f && left > 14.0f) return 0;  // face to face: first this
  if (off > 1.9f && dist > 30.0f) return 2;  // left behind
  const double clock = std::chrono::duration<double>(now.time_since_epoch() % std::chrono::hours(1)).count() + bot.index * 2.6;
  // (In the pause it stands. It went back to cover before, and lost in three seconds what it had won in four: run g2-wake, two men
  // at each other for 90 s on ten metres.)
  return std::fmod(clock, 7.0) < 4.0 ? 1 : 3;
}

// With nobody in sight it goes on at once: no watching the place where an enemy was, no creeping after them, no way back.
bool GoesOn(const Bot& bot) {
  if (rushing::On()) return rushing::GoesOn(bot);
  if (!Hurries(bot)) return false;
  return !tasks.find(bot.player)->second.stands;
}

bool Hurries(const Bot& bot) {
  if (rushing::On()) return rushing::Hurries(bot);
  if (!flag_game.on || !bot.errand || bot.errand_vehicle) return false;
  const auto it = tasks.find(bot.player);
  return it != tasks.end() && it->second.job != Job::kNone && it->second.job != Job::kGuard;
}

// This tick's errand for the bot's job. Before the boats and after the vehicles of its own choice.
void PlayFlag(uint8_t* base, Bot& bot, const float pos[3], Clock::time_point now) {
  if (rushing::On()) return rushing::Play(base, bot, pos, now);
  if (!flag_game.on) return;
  const auto it = tasks.find(bot.player);
  if (it == tasks.end() || it->second.job == Job::kNone) return;
  Task& t = it->second;
  const int team = int(Load32(base, bot.player + 48));
  if (t.job != t.said) {
    t.said = t.job;
    if (AuditOn()) REXLOG_INFO("BF bots flag: {} {}, at {:.0f} {:.0f} {:.0f}", bot.name, kJobName[int(t.job)], pos[0], pos[1], pos[2]);
  }
  if (team != 1 && team != 2) return;
  const auto& own = flag_game.round.flags[team - 1];
  const auto& other = flag_game.round.flags[2 - team];
  t.stands = false;
  const auto to = [&](const float at[3]) {
    std::copy(at, at + 3, t.at);
    bot.errand = true, bot.errand_vehicle = 0;
    std::copy(at, at + 3, bot.errand_at);
  };
  // To a flag, or to its place: a pole has a base, sandbags or a crate about it, so who is held 3 m short of it tries another
  // side (run f4: a bot stood 3.3 m from the US flag for a minute, and 3.0 m is the reach).
  const auto up_to = [&](const float at[3], float reach) {
    const float d = Dist2D(pos, at);
    if (d > 9.0f || d < reach - 0.4f || std::fabs(pos[1] - at[1]) > 2.2f) {  // (or it is a floor under it)
      t.side = 0, t.side_until = {};
      to(at);
      return;
    }
    if (t.side_until == Clock::time_point{}) t.side_until = now + std::chrono::seconds(3);
    if (now >= t.side_until) ++t.side, t.side_until = now + std::chrono::milliseconds(3500);
    if (!t.side) {
      to(at);
      return;
    }
    // Round it by turns, 2 m from it: 60 degrees to the left of where it stands, to the right, 120, ...
    const float base_yaw = YawTo(at, pos);
    for (int k = t.side; k < t.side + 6; ++k) {
      const float a = base_yaw + (k % 2 ? 1.0f : -1.0f) * float((k + 1) / 2 % 4) * (kPi / 3);
      const float p[3] = {at[0] - std::sin(a) * 2.0f, at[1], at[2] + std::cos(a) * 2.0f};
      if (botnav::Loaded() && !botnav::OnMesh(p, 0.5f)) continue;
      to(p);
      return;
    }
    to(at);
  };
  // Spots round a place, 5 to 12 s each, looking outward.
  const auto post = [&](const float at[3], float from, float till) {
    if (now >= t.spot_until || Dist2D(t.spot, at) > till + 2.0f) {
      for (int tries = 0; tries < 4; ++tries) {
        const float a = Rand01() * 2 * kPi, r = from + Rand01() * (till - from);
        t.spot[0] = at[0] - std::sin(a) * r, t.spot[1] = at[1], t.spot[2] = at[2] + std::cos(a) * r;
        if (!botnav::Loaded() || botnav::OnMesh(t.spot, 1.0f)) break;
      }
      t.spot_until = now + std::chrono::milliseconds(6000 + int(Rand01() * 8000));
    }
    to(t.spot);
    if (Dist2D(pos, t.spot) < 1.5f) t.stands = true, t.faces = YawTo(at, t.spot);
  };
  switch (t.job) {
    case Job::kCarry: {
      // A real team mate comes for it: it waits for them, three seconds at a time.
      if (const Actor* mate = MateNear(team, pos, 7.0f); mate && now >= t.yield_again)
        t.yield_until = now + std::chrono::seconds(3), t.yield_again = now + std::chrono::seconds(12);
      if (now < t.yield_until) {
        const Actor* mate = MateNear(team, pos, 9.0f);
        if (mate) {
          to(pos), t.stands = true, t.faces = YawTo(pos, mate->pos);
          break;
        }
        t.yield_until = now;
      }
      if (own.state == bf1943::ctf::kHome || Dist2D(pos, own.home) > 25.0f) up_to(own.home, flag_game.round.reach);
      else post(own.home, 4.0f, 12.0f);  // its own flag is away: it cannot score, and waits by its place
      break;
    }
    case Job::kEscort: {
      const Actor* mate = ActorAt(t.mate);
      if (!mate) return;
      const float home = YawTo(mate->pos, own.home), side = bot.index % 2 ? 1.0f : -1.0f;
      const float ahead = side > 0 ? 7.0f : -5.0f;
      const float at[3] = {mate->pos[0] - std::sin(home) * ahead + std::cos(home) * side * 3.0f, mate->pos[1],
                           mate->pos[2] + std::cos(home) * ahead + std::sin(home) * side * 3.0f};
      to(at);
      if (Dist2D(pos, at) < 3.0f) t.stands = true, t.faces = side > 0 ? home : WrapAngle(home + kPi);
      break;
    }
    case Job::kFetch: {
      // With enemies standing in the zone of a flag on the ground it cannot be taken: it still goes there, and fights.
      const Actor* mate = MateNear(team, other.pos, 10.0f);
      if (mate && Dist2D(pos, other.pos) < 14.0f && t.yield_until == Clock::time_point{}) t.yield_until = now + std::chrono::seconds(6);
      if (mate && now < t.yield_until) {
        post(other.pos, 5.0f, 9.0f);  // a real player is at it: theirs first
        break;
      }
      if (!mate && now > t.yield_until + std::chrono::seconds(20)) t.yield_until = {};
      flag_game.nearest[team] = std::min(flag_game.nearest[team], std::hypot(Dist2D(pos, other.pos), pos[1] - other.pos[1]));
      up_to(other.pos, flag_game.round.reach);
      if (Dist2D(pos, other.pos) < flag_game.round.reach + 2.0f) bf1943::ctf::BotWantsTake(bot.player);
      break;
    }
    case Job::kChase: {
      const Actor* thief = ActorAt(own.carrier);
      float at[3] = {own.pos[0], own.pos[1], own.pos[2]};
      // To where they will pass on their way home, by how far it is itself.
      const float d = Dist2D(pos, own.pos);
      const float left = Dist2D(own.pos, other.home);
      if (d > 25.0f && left > 1.0f) {
        const float k = std::min(d * 0.8f, left) / left;
        for (int i = 0; i < 3; ++i) at[i] = own.pos[i] + (other.home[i] - own.pos[i]) * k;
        // Not a point off the ground it knows: their place, or their goal.
        if (botnav::Loaded() && !botnav::OnMesh(at, 2.0f)) std::copy(d < left ? own.pos : other.home, (d < left ? own.pos : other.home) + 3, at);
      }
      (void)thief;
      to(at);
      break;
    }
    case Job::kMend:
      if (Dist2D(pos, own.pos) > flag_game.round.return_radius * 0.7f) up_to(own.pos, flag_game.round.return_radius);
      else to(pos), t.stands = true, t.faces = bot.under_fire > 0.3f ? YawTo(pos, bot.fire_from) : WrapAngle(bot.yaw);
      break;
    case Job::kGuard:
      post(own.home, 4.0f, 16.0f);
      break;
    default:
      break;
  }
}

// Where its job has it stand and look about.
bool Posted(const Bot& bot, float* faces) {
  if (rushing::On()) return rushing::Posted(bot, faces);
  if (!flag_game.on || !bot.errand || bot.errand_vehicle) return false;
  const auto it = tasks.find(bot.player);
  if (it == tasks.end() || !it->second.stands) return false;
  *faces = it->second.faces;
  return true;
}

// A tank's driver at the enemy's flag with none of its side on foot about it: it gets out and takes it (who drives cannot).
bool TankerGoes(const Bot& bot, int team, const float at[3], Clock::time_point now) {
  if (rushing::On()) return rushing::TankerGoes(bot, team, at, now);
  if (!flag_game.on || (team != 1 && team != 2)) return false;
  Task& t = tasks[bot.player];
  const auto& other = flag_game.round.flags[2 - team];
  const float d = Dist2D(at, other.pos);
  if (other.state == bf1943::ctf::kCarried || d > 24.0f || std::fabs(at[1] - other.pos[1]) > 6.0f) {
    t.beside = {};
    return false;
  }
  if (t.beside == Clock::time_point{}) t.beside = now;
  if (now - t.beside < std::chrono::seconds(5)) return false;  // its gun first
  for (const Actor& a : actors)
    if (a.team == team && !a.vehicle && a.player != bot.player && Dist2D(a.pos, other.pos) < 40.0f) return false;
  t.beside = now;
  return true;
}

// A tank's place in this game: the enemy's base, or whoever carries off its own flag.
bool TankPlace(int team, float at[3]) {
  if (rushing::On()) return rushing::TankPlace(team, at);
  if (!flag_game.on || (team != 1 && team != 2)) return false;
  const auto& own = flag_game.round.flags[team - 1];
  const auto& other = flag_game.round.flags[2 - team];
  const float* p = own.state != bf1943::ctf::kHome ? own.pos : other.state == bf1943::ctf::kHome ? other.home : other.pos;
  std::copy(p, p + 3, at);
  return true;
}

}  // namespace fresh
