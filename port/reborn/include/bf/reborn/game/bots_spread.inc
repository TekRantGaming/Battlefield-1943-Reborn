// Ours, in bots.cpp after bots_sea.inc: the bots of Large Conquest spread over the whole map (docs/r2d/bots.md).
//
// Until 30 December 2026 every bot came back at its side's first spawn point, squads that pressed on joined one another's
// attacks, and a bot without a boat walked straight into the sea. So both sides stood in one crowd. Now a bot comes back at the
// flag of its side that is nearest to where it is needed and has the fewest of its side round it, a flag that others go for
// counts as further away, and nobody swims further than a strait. Who has no way over the water guards the flag of its island
// until a boat is there. BF_BOT_SPREAD=0 brings the old ways back, for a comparison.
bool IsPlane(const std::string& name);  // (below, in bots.cpp)
namespace sea {

constexpr float kSwim = 80;          // metres of open water that a bot swims
constexpr float kMate = 45;          // what each bot of its side that goes for a flag adds to the way there
constexpr float kSquad = 600;        // the same for a squad
constexpr float kBoatWalk = 900;     // how far it walks to a boat on its own island

bool Apart();  // (below, in bots.cpp) Rush, and the Isle of Arran

bool Spread() {
  static const bool on = [] { const char* v = std::getenv("BF_BOT_SPREAD"); return !(v && *v == '0'); }();
  return on && chart;
}

// Open water on the straight way between two places, in metres.
float Gap(const float a[3], const float b[3]) {
  const float len = Dist2D(a, b);
  const int steps = std::max(1, int(len / kCell));
  int wet = 0;
  for (int i = 0; i <= steps; ++i) {
    const float t = float(i) / float(steps);
    const int64_t c = At(CellOf(a[0] + (b[0] - a[0]) * t), CellOf(a[2] + (b[2] - a[2]) * t));
    wet += c >= 0 && chart->kind[size_t(c)] == 3;
  }
  return float(wet) * len / float(steps);
}
bool Afloat(const float p[3]) {
  const int64_t c = At(CellOf(p[0]), CellOf(p[2]));
  return c >= 0 && chart->kind[size_t(c)] == 3 && p[1] < nav.water + 1.0f;
}

// The beach nearest to a place at sea. The table is made at the first question: for each 8 m the beach it is nearest to.
bool Beach(const float p[3], float out[3]) {
  static std::weak_ptr<Chart> of;
  static std::vector<int> nearest;
  if (of.lock() != chart) {
    of = chart;
    nearest.assign(size_t(kBoats) * kBoats, -1);
    std::vector<int> now, then;
    for (int i = 0; i < kSide * kSide; ++i) {
      if (chart->kind[size_t(i)] != 1 || chart->y[size_t(i)] < nav.water - 0.9f || chart->y[size_t(i)] > nav.water + 1.5f) continue;
      const int b = i / kSide / kBoat * kBoats + i % kSide / kBoat;
      if (nearest[size_t(b)] < 0) nearest[size_t(b)] = i, now.push_back(b);
    }
    while (!now.empty()) {
      then.clear();
      for (int b : now)
        for (int k = 0; k < 8; ++k) {
          const int x = b % kBoats + kDx[k], z = b / kBoats + kDz[k];
          if (x < 0 || z < 0 || x >= kBoats || z >= kBoats || nearest[size_t(z * kBoats + x)] >= 0) continue;
          nearest[size_t(z * kBoats + x)] = nearest[size_t(b)], then.push_back(z * kBoats + x);
        }
      now.swap(then);
    }
  }
  const int x = std::clamp(int((p[0] + float(kSide)) / 8.0f), 0, kBoats - 1), z = std::clamp(int((p[2] + float(kSide)) / 8.0f), 0, kBoats - 1);
  const int i = nearest[size_t(z) * kBoats + size_t(x)];
  if (i < 0) return false;
  out[0] = CellCenter(i % kSide - kHalf), out[1] = chart->y[size_t(i)], out[2] = CellCenter(i / kSide - kHalf);
  return true;
}

// A bot whose way leads over more water than it swims: where it goes instead. To the beach when it is in the water, else to
// the flag of its island, where it stands guard, and on a deck or an island without a flag it stays.
bool Waits(const Bot& bot, const float pos[3], const float goal[3], float out[3]) {
  if (!Spread() || !Between(pos, goal) || Gap(pos, goal) <= kSwim) return false;
  if (Afloat(pos)) return !Apart() && Beach(pos, out);  // (there it goes to the shore from which its flag is nearest: rushing::Ashore)
  std::copy(pos, pos + 3, out);
  const int land = Land(pos);
  float closest = 1e9f;
  if (land)
    for (const Flag& f : g.flags)
      if (const float d = Dist2D(pos, f.pos); f.takeable && d < closest && Land(f.pos) == land) {
        // (in a wide ring round it, each at a place of its own, on ground that is about as high)
        closest = d, std::copy(f.pos, f.pos + 3, out);
        const float a = float(bot.index) * 2.4f;
        for (float r = 14.0f + float(bot.index % 7) * 9.0f; r > 6.0f; r -= 6.0f) {
          const float x = f.pos[0] + std::cos(a) * r, z = f.pos[2] + std::sin(a) * r;
          const int64_t c = At(CellOf(x), CellOf(z));
          if (c < 0 || chart->kind[size_t(c)] != 1 || std::fabs(chart->y[size_t(c)] - f.pos[1]) > 6.0f) continue;
          out[0] = x, out[1] = chart->y[size_t(c)], out[2] = z;
          break;
        }
      }
  if (Dist2D(pos, out) < 6.0f) std::copy(pos, pos + 3, out);
  return true;
}

// Whether a boat's driver has been close to its landing place for half a minute.
bool Lingers(uint32_t player, bool close, Clock::time_point now) {
  static std::map<uint32_t, Clock::time_point> since;
  if (!close) return since.erase(player), false;
  return now - since.try_emplace(player, now).first->second > std::chrono::seconds(30);
}

// How many bots of a side go for each flag.
std::vector<int> Mates(const uint8_t* base, int side, uint32_t but) {
  std::vector<int> n(g.flags.size());
  if (Spread())
    for (const Bot& b : g.bots)
      if (b.player != but && b.goal >= 0 && size_t(b.goal) < n.size() && Load32(base, b.player + 288) && int(Load32(base, b.player + 48)) == side) ++n[size_t(b.goal)];
  return n;
}

// Where a boat goes that has just got its driver. Until now that was the driver's own flag, and eight of the first twelve boats of a
// match went to Wake Island. Now a flag counts as further away for each bot of the side that is on its island or on the way there.
// The Isle of Arran is one island: there every boat went to the castle, the flag nearest to the carrier. So a flag counts as further away for
// each boat that is bound for it.
void Bound(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, const float at[3]) {
  if (!Spread()) return;
  struct Trip { int side, land, flag; Clock::time_point until; };
  static std::map<uint32_t, Trip> trips;
  static std::weak_ptr<Chart> of;
  if (of.lock() != chart) of = chart, trips.clear();
  const int side = int(Load32(base, bot.player + 48));
  std::map<int, float> there, flags;  // by the island: its side's bots, and flags that it does not hold
  std::map<int, int> boats;           // by the flag
  for (const Bot& b : g.bots) {
    float p[3];
    const uint32_t soldier = Load32(base, b.player + 288);
    if (b.player != bot.player && soldier && int(Load32(base, b.player + 48)) == side && !b.boated && CachedPosition(ctx, base, soldier, p)) ++there[Land(p)];
  }
  for (const auto& [v, trip] : trips)
    if (v != vehicle && trip.side == side && bot.ride_at < trip.until) there[trip.land] += 5, ++boats[trip.flag];
  for (const Flag& f : g.flags) flags[Land(f.pos)] += f.takeable && FlagOwner(base, f) != side ? 1 : 0;
  int best = -1;
  float least = 1e9f;
  for (size_t i = 0; i < g.flags.size(); ++i) {
    const Flag& f = g.flags[i];
    if (!f.takeable || FlagOwner(base, f) == side || !Between(at, f.pos)) continue;
    const int land = Land(f.pos);
    const float way = Dist2D(at, f.pos) + 220.0f * there[land] / flags[land] + Rand01() * 80.0f + (Apart() ? 250.0f * float(boats[int(i)]) : 0.0f);
    if (way < least) least = way, best = int(i);
  }
  if (best < 0) return;
  bot.goal = best, bot.goal_until = bot.ride_at + std::chrono::seconds(120), bot.defending = false, bot.goal_moved_off = false;
  std::copy(g.flags[size_t(best)].pos, g.flags[size_t(best)].pos + 3, bot.goal_pos);
  trips[vehicle] = {side, Land(g.flags[size_t(best)].pos), best, bot.ride_at + std::chrono::seconds(100)};
}

// Where a bot comes back: of its side's places the one from which it is needed soonest, not in a crowd.
uint32_t Spawn(PPCContext& ctx, const uint8_t* base, const Bot& bot, int side, const std::vector<uint32_t>& places) {
  const auto mates = Mates(base, side, bot.player);
  std::vector<std::array<float, 3>> there;  // its side's bots, where they are
  for (const Bot& b : g.bots) {
    std::array<float, 3> p;
    const uint32_t soldier = Load32(base, b.player + 288);
    if (soldier && b.player != bot.player && int(Load32(base, b.player + 48)) == side && CachedPosition(ctx, const_cast<uint8_t*>(base), soldier, p.data())) there.push_back(p);
  }
  const auto order = g.orders.find({side, Load32(base, bot.player + 52)});
  const int wanted = order != g.orders.end() && size_t(order->second.flag) < g.flags.size() ? order->second.flag : -1;
  // On the Isle of Arran the chart knows a carrier's deck as a land of its own. So there a place is the ship when no flag that can be taken lies
  // on its land. And nobody goes to the ship while one of its side flies already: more than one do not, and he would only lose time.
  const auto ship = [&](const float* p) {
    const int land = Land(p);
    return !land || (Apart() && std::none_of(g.flags.begin(), g.flags.end(), [&](const Flag& f) { return f.takeable && Land(f.pos) == land; }));
  };
  const auto flies = [&](const Bot& b) {
    const uint32_t in = Load32(base, b.player + 312);
    return int(Load32(base, b.player + 48)) == side && in && in != Load32(base, b.player + 288) && IsPlane(VehicleName(base, in));
  };
  // Some take a plane or a boat from their ship. Fewer on the Isle of Arran, where one side alone has a ship in Conquest and its men were missing
  // ashore: eight matches ended 82 to 105.
  const bool carrier = Rand01() < (Apart() ? 0.08f : 0.15f) && !(Apart() && std::any_of(g.bots.begin(), g.bots.end(), flies));
  uint32_t best = 0;
  float least = 1e9f;
  for (uint32_t e : places) {
    float p[3];
    if (!Position(ctx, const_cast<uint8_t*>(base), e, p)) continue;
    float way = 1e9f;
    for (size_t i = 0; i < g.flags.size(); ++i) {
      const Flag& f = g.flags[i];
      if (!f.takeable || (wanted < 0 ? FlagOwner(base, f) == side : int(i) != wanted)) continue;
      way = std::min(way, Dist2D(p, f.pos) + Far(p, f.pos) + kMate * float(mates[i]));
    }
    if (way > 1e8f) way = 0;  // (all is its side's)
    for (const auto& q : there) way += Dist2D(p, q.data()) < 130.0f ? 60.0f : 0.0f;
    if (ship(p)) way += carrier ? -5000.0f : 400.0f;
    way += Rand01() * 150.0f;
    if (way < least) least = way, best = e;
  }
  return best;
}

// Where the bots are, every 20 s in the log.
void Report(PPCContext& ctx, uint8_t* base, Clock::time_point now) {
  static Clock::time_point next{};
  if (!chart || now < next) return;
  next = now + std::chrono::seconds(20);
  for (int side = 1; side <= 2; ++side) {
    std::vector<std::array<float, 3>> all;
    std::map<int, int> lands;
    std::string wet;
    std::set<int> goals;
    static std::map<uint32_t, Clock::time_point> life;
    static std::array<int, 3> lives{};
    int swim = 0, aboard = 0, deck = 0, dead = 0;
    for (const Bot& b : g.bots) {
      if (int(Load32(base, b.player + 48)) != side) continue;
      if (auto& was = life[b.player]; was != b.life_at) was = b.life_at, ++lives[size_t(side)];
      const uint32_t soldier = Load32(base, b.player + 288), controls = Load32(base, b.player + 312);
      std::array<float, 3> p;
      if (!soldier || !CachedPosition(ctx, base, controls ? controls : soldier, p.data())) { ++dead; continue; }
      all.push_back(p);
      if (b.goal >= 0) goals.insert(b.goal);
      if (controls && controls != soldier) ++aboard;
      else if (b.standing) ++aboard;
      else if (Afloat(p.data())) {
        ++swim;
        float shore[3], off = Beach(p.data(), shore) ? Dist2D(p.data(), shore) : -1.0f;
        const bool flag = b.goal >= 0 && size_t(b.goal) < g.flags.size();
        if (swim < 9)
          wet += fmt::format(" [{} at {:.0f} {:.0f} {:.1f}, shore {:.0f} m, {} {}, goes to {:.0f} {:.0f}{}]", b.name, p[0], p[2], p[1] - nav.water, off,
                             b.boat ? "boat for" : "for", flag ? g.flags[size_t(b.goal)].name : "nothing", b.goal_pos[0], b.goal_pos[2], b.errand ? fmt::format(", errand {:.0f} {:.0f}", b.errand_at[0], b.errand_at[2]) : "");
      }
      else if (const int l = Land(p.data())) ++lands[l];
      else ++deck;
    }
    int crowd = 0;
    std::string where;
    for (auto left = all; left.size() > 2;) {  // the crowds, the largest first
      std::array<float, 3> mid{};
      int most = 0;
      for (const auto& a : left) {
        int n = 0;
        for (const auto& b : left) n += Dist2D(a.data(), b.data()) < 60.0f;
        if (n > most) most = n, mid = a;
      }
      crowd = std::max(crowd, most);
      if (most < 3) break;
      where += fmt::format(" {} at {:.0f} {:.0f},", most, mid[0], mid[2]);
      std::erase_if(left, [&](const auto& b) { return Dist2D(mid.data(), b.data()) < 60.0f; });
    }
    std::string to;
    const auto mates = Mates(base, side, 0);
    for (size_t i = 0; i < mates.size(); ++i)
      if (mates[i]) to += fmt::format(" {} for {},", mates[i], g.flags[i].name);
    std::string on;
    for (const auto& [l, n] : lands) on += fmt::format("{}{} on {}", on.empty() ? "" : ", ", n, l);
    int held = 0;
    for (const Flag& f : g.flags) held += f.takeable && FlagOwner(base, f) == side;
    REXLOG_INFO("BF bots spread: {}: {} alive, {} dead, {} lives so far, {} swim, {} aboard, {} on deck or rock; by land: {}; {} flags wanted, {} held, the largest crowd {} within 60 m; crowds:{} going:{} swimming at:{}",
                side == 1 ? "the US" : "Japan", all.size(), dead, lives[size_t(side)], swim, aboard, deck, on, goals.size(), held, crowd, where, to, wet);
  }
}

}  // namespace sea
