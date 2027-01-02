// Rush on the server (bf/reborn/rush.h, docs/r2d/rush.md). A part of Reborn's ctf.cpp, behind Capture the Flag's: what reads the
// players, their places and their texts is the same.
//
//   - each tick the rules (rush_rules.h) get where everybody is and who holds the use key, and say what happened;
//   - each base has two capture points in the level that nobody can take and nobody sees (rush_level.inc): where its attackers
//     and its defenders start. A point belongs to its side while its base is fought for and to nobody before and after, and with
//     it go its soldiers' and its vehicles' places;
//   - the attackers' tickets stand in the game's own counter, so the end of a round, its music and its screen are the game's.
//     The game itself counts nothing here but the deaths, from which the rules take the tickets;
//   - the border: the game's own check, warning, countdown, shells and end, with our ring for each side and base in it.
#include <bf/reborn/rush_station.h>
#include "xmas_boss.h"  // bots.cpp reads the world for others: every place to start from
REXCVAR_DEFINE_INT32(bf_rush_tickets, 0, "BF1943/Server",
                     "Rush: the attackers' tickets at the start and after each base (10 to 999). 0: 75, and more on a server with more than 32 places. "
                     "The defenders have no tickets");
REXCVAR_DECLARE(int32_t, bf_gm_max_players);  // gm_host.cpp: the server's places
REXCVAR_DECLARE(bool, bf_bots_play_alone);    // bots.cpp: bots play on with nobody there
REX_EXTERN(__imp__sub_82367A40);  // (area): the server asks who is outside of the combat area
REX_EXTERN(__imp__sub_8234E0A8);  // (area, player): may this one be out there (the game: only planes)
REX_EXTERN(__imp__sub_82399318);  // (player, mate): may this one start at the side of that one
REX_EXTERN(sub_82350E08);         // (point): it belongs to its first owner again, for the network and all its places
REX_EXTERN(sub_8275D0B0);         // (the network's side of an entity, bits): this has changed
REX_EXTERN(sub_823FF678);         // (-, player, label, -, kind; points in f1): the game's own points for something
REX_EXTERN(sub_82349D78);         // (): the root of the server's game
REX_EXTERN(sub_822D4AC0);         // (speakers, event, who did it, to whom, place, 1, 0): a soldier says something about it
namespace bf1943 {  // level_variants.cpp
std::string LastLevelFolder();
bool LevelStandsIn(const std::string& folder);
uint32_t LevelSum(const std::string& folder);
std::filesystem::path VariantArchive(const std::string& folder);
}  // namespace bf1943

namespace bf1943 {
std::string RotationNextTitle();  // server_rotation.cpp: the map after this round
std::string RotationNextLevel();  // ... and its level's folder
bool RequestMapSkip(const std::string& who);  // match_rules.cpp
}
namespace bf::reborn::rush {
namespace {
namespace ctf = bf1943::ctf;
constexpr uint32_t kDeathCall = 0x82337FE8;  // the game takes a dead soldier's ticket: the way back of that call

struct Point {
  uint32_t entity = 0;
  int base = 0;
  bool attack = false;
};
struct Server {
  std::mutex mutex;  // what the host's thread reads: body, version
  std::string body;
  uint32_t version = 0;
  // The rest is the server's thread's alone.
  uint8_t* base = nullptr;
  const Plan* plan = nullptr;
  Round round;
  uint32_t round_seen = 0;
  bool second = false, running = false, time_is_up = false, skipped = false;
  double step_at = 0, sent_at = 0, levels_at = 0, changed_at = 0, began_at = 0, base_at = 0, said_at = 0;
  int armed = 0, disarmed = 0, tickets_before = 0;  // for the log
  std::vector<Point> points;
  size_t given = 0;  // how many of them there were when they last went to their sides: some are made after the round has begun
  bool starts_kept = false;  // a small match: every side is down to its first places to start
  std::vector<State::Told> told;
  uint16_t told_id = 0;
  int written_tickets = -1;
  bool ours = false;  // the ticket change on its way is ours
  uint8_t rounds = 0;
  uint32_t hands[2] = {};             // who was at the two stations when the players were told last
  std::map<std::string, double> paid;  // who had points for what at which station, and when
  double person_at = 0;               // when a real player was there last
  struct Blast {
    double at = -1e9;
    std::array<double, 3> place{};
  } blasts[2];                                        // the last of each letter
  std::map<uint32_t, std::array<double, 3>> stood;  // where each player was alive last
  double told_at = 0;
} s;

double Now() { return ctf::NowS(); }
const char* Side(int team) { return team == s.round.attackers ? "an attacker" : "a defender"; }
constexpr const char* kLetter[2] = {"A", "B"};

void SetTickets(PPCContext& ctx, uint8_t* base, int team, float tickets) {
  for (const auto& c : bf1943::match_rules::round_counters(base)) {
    if (c.team != team || c.out || c.tickets == tickets) continue;
    PPCContext call = ctx;
    call.r3.u64 = c.counter, call.f1.f64 = tickets;
    s.ours = true;
    sub_82335388(call, base);
    s.ours = false;
  }
}

// A base's places go to a side, or to nobody. The point takes its first owner's team anew, so the game does the rest: the
// network, the soldiers' and the vehicles' places in its list.
void Give(PPCContext& ctx, uint8_t* base, const Point& p, int team) {
  if (!ctf::Readable(p.entity, 176)) return;
  const uint32_t data = ctf::Load32(base, p.entity + 20);
  if (!ctf::Plausible(data) || ctf::Load32(base, data) != ctf::kPointDataVtable) return;
  // A side that the level names from the start does not hold the point yet: its players would see a white flag and could not start there.
  if (int(ctf::Load32(base, data + 0x128)) == team && base[p.entity + 172] == (team != 0)) return;
  ctf::Store32(base, data + 0x128, uint32_t(team));
  PPCContext call = ctx;
  call.r3.u64 = p.entity;
  sub_82350E08(call, base);
  base[p.entity + 172] = team != 0;  // held, as by whoever took it
  call = ctx;
  call.r3.u64 = p.entity + 116, call.r4.u64 = 4;
  sub_8275D0B0(call, base);
  REXLOG_INFO("BF rush: {} belongs to {}", point_name(size_t(p.base), p.attack), ctf::TeamName(team));
}
void GivePlaces(PPCContext& ctx, uint8_t* base) {
  s.given = s.points.size();
  const int attack = start_base(*s.plan, s.round.base, true, s.round.open);
  const auto of = [&](const Point& p) { return p.base != (p.attack ? attack : s.round.base) ? 0 : p.attack ? s.round.attackers : s.round.defenders(); };
  for (const Point& p : s.points)
    if (of(p) == 0) Give(ctx, base, p, 0);  // first away, then given: a vehicle's place may stand in the lists of two bases
  for (const Point& p : s.points)
    if (of(p) != 0) Give(ctx, base, p, of(p));
}

// A side has up to twelve places to start at a base (rush_layout.h). The first of the text is the spawn's own. The others stand in a
// queue of the spawn, mixed when the game makes the level: a soldier starts at the first free one, which then goes to the back, and
// at the spawn's own place when none is free. With 32 places or fewer only the first six of the text stay, so that nobody starts at
// one that is only meant for a crowd: five in the queue. The spawns are made some ticks after the round has begun, so each step tries
// again until every side is done.
void KeepStarts(PPCContext& ctx, uint8_t* base, double now) {
  if (s.starts_kept || REXCVAR_GET(bf_gm_max_players) > 32) return;
  int sides = 0, done = 0;
  for (const Base& b : s.plan->bases) sides += int(b.attack.size() > kStartsFor32) + int(b.defend.size() > kStartsFor32);
  for (const bf1943::xmas_boss::WorldSpawn& w : bf1943::xmas_boss::WorldSpawns(ctx, base)) {
    const std::vector<Spot>* starts = nullptr;
    for (const Base& b : s.plan->bases)
      for (const std::vector<Spot>* side : {&b.attack, &b.defend})
        if (std::hypot(w.pos[0] - side->front().x, w.pos[2] - side->front().z) < 1) starts = side;
    if (w.vehicle || !starts || starts->size() <= kStartsFor32) continue;
    // An eastl deque of pointers to the places, in pieces of 64. It begins at +192 (the slot, its piece's first and end, the piece's
    // node) and ends before the slot at +208. A place's position stands at +96.
    std::vector<uint32_t> slots, keep;
    uint32_t at = ctf::Load32(base, w.entity + 192), end = ctf::Load32(base, w.entity + 200), node = ctf::Load32(base, w.entity + 204);
    while (at != ctf::Load32(base, w.entity + 208) && slots.size() < 64) {
      const uint32_t place = ctf::Load32(base, at);
      if (!ctf::Readable(place, 112)) break;
      const float x = std::bit_cast<float>(ctf::Load32(base, place + 96)), z = std::bit_cast<float>(ctf::Load32(base, place + 104));
      slots.push_back(at);
      if (std::any_of(starts->begin(), starts->begin() + kStartsFor32, [&](const Spot& p) { return std::hypot(x - p.x, z - p.z) < 0.5; })) keep.push_back(place);
      if ((at += 4) == end) at = ctf::Load32(base, node += 4), end = at + 256;
    }
    if (keep.size() + 1 != kStartsFor32) continue;  // not all there yet
    if (slots.size() == keep.size()) {  // done before
      ++done;
      continue;
    }
    // Those that stay take the last slots, and the queue begins there, as if the others had been taken out at its front.
    const uint32_t begin = slots[slots.size() - keep.size()];
    if (begin < ctf::Load32(base, w.entity + 196) || begin >= ctf::Load32(base, w.entity + 200)) continue;
    for (size_t i = 0; i < keep.size(); ++i) ctf::Store32(base, slots[slots.size() - keep.size() + i], keep[i]);
    ctf::Store32(base, w.entity + 192, begin), ++done;
  }
  if (done < sides && now - s.began_at < 20) return;
  REXLOG_INFO("BF rush: {} of {} sides start at the first {} places of their base, as there are no more than 32 players", done, sides, kStartsFor32);
  s.starts_kept = true;
}

void Tell(const Event& e) {
  s.told_id = uint16_t(s.told_id % 0xFFFF + 1);
  s.told.push_back({s.told_id, e});
  if (s.told.size() > size_t(kToldMost)) s.told.erase(s.told.begin());
}

// Whoever arms a station calls it out, with the game's own line for explosives that were just set: those near by hear it.
void CallOut(uint8_t* base, PPCContext& ctx, const Event& e, const std::vector<Who>& players) {
  constexpr uint64_t kPlacedExplosive = 7;  // ETPlacedExplosive of the game's list
  static uint32_t place = 0;
  if (e.what != What::kArmed || (!place && !(place = REX_KERNEL_MEMORY()->SystemHeapAlloc(16, 16)))) return;
  for (const Who& w : players) {
    if (w.id != e.id || w.name != e.name || !w.alive) continue;
    PPCContext call = ctx;
    sub_82349D78(call, base);
    const uint32_t speakers = ctf::Plausible(call.r3.u32) ? ctf::Load32(base, call.r3.u32 + 80) : 0;
    if (!ctf::Plausible(speakers)) return;
    for (uint32_t i = 0; i < 4; ++i) ctf::Store32(base, place + i * 4, i < 3 ? std::bit_cast<uint32_t>(w.at[i]) : 0);
    call = ctx;
    call.r3.u64 = speakers, call.r4.u64 = kPlacedExplosive, call.r5.u64 = w.id, call.r6.u64 = 0, call.r7.u64 = place, call.r8.u64 = 1, call.r9.u64 = 0;
    sub_822D4AC0(call, base);
    return;
  }
}

// The game's own points, with a name of its own list (awards/pointsystemparams), which its screen has words for.
void Points(PPCContext& ctx, uint8_t* base, uint32_t player, float points, const char* label) {
  static std::map<std::string, uint32_t> names;  // an eastl string each: begin, end, end of its room, then the text
  uint32_t& at = names[label];
  const uint32_t size = uint32_t(std::strlen(label));
  if (!at) {
    if (!(at = REX_KERNEL_MEMORY()->SystemHeapAlloc(16 + 64))) return;
    std::memset(base + at, 0, 16 + 64);
    std::memcpy(base + at + 16, label, size);
    ctf::Store32(base, at, at + 16), ctf::Store32(base, at + 4, at + 16 + size), ctf::Store32(base, at + 8, at + 16 + size + 1);
  }
  PPCContext call = ctx;
  call.r4.u64 = player, call.r5.u64 = at, call.r7.u64 = 0, call.f1.f64 = points;
  sub_823FF678(call, base);
}
// For what a player does at a station. The game's own list has 10 for a kill, 30 for a flag and 30 for an objective destroyed; Bad
// Company 2 gives a kill's worth for arming and five for the station. Here arming is a kill's worth, a disarm two, and the station
// that blows up the 30, for who armed it. In the careers a station counts as a flag that was taken, a disarm as one that was defended.
// Two who arm and disarm in turns earn nothing by it: the same thing at the same station pays once a minute.
void Reward(PPCContext& ctx, uint8_t* base, const Event& e, const std::vector<Who>& players) {
  if (e.what != What::kArmed && e.what != What::kDisarmed && e.what != What::kBlown) return;
  for (const Who& w : players)
    if (w.id == e.id && w.name == e.name && w.team == e.team && !w.bot) {
      if (e.what != What::kBlown) {
        const auto [it, first] = s.paid.try_emplace(fmt::format("{} {} {}", int(e.what), e.base * 2 + e.station, w.name), Now());
        if (!first && Now() - it->second < 60) return;
        it->second = Now();
      }
      Points(ctx, base, w.id, e.what == What::kArmed ? 10.0f : e.what == What::kDisarmed ? 20.0f : 30.0f,
             e.what == What::kArmed ? "PE_STRINGFOROBJECTIVEDAMAGE" : e.what == What::kDisarmed ? "PE_STRINGFORDISARMOBJECTIVE" : "PE_STRINGFOROBJECTIVEDESTRUCTION");
      if (e.what != What::kArmed) bf1943::server_stats::Add(w.name, e.what == What::kBlown ? "captures" : "defends");
      return;
    }
}

// To the players' host, which reads it here (host_body). Where it is a program of its own (gmhost.py), the same through a file.
void Tell(const std::string& body, double now, bool changed) {
  {
    std::lock_guard lock(s.mutex);
    if (changed) ++s.version;
    s.body = body;
  }
  const std::filesystem::path dir = ctf::EventDir();
  if (dir.empty() || !REXCVAR_GET(bf_gm_backend).empty()) return;
  static uint32_t written = 0;
  if (written == s.version && now - s.sent_at < 0.5) return;
  written = s.version, s.sent_at = now;
  bf::reborn::tick_files::write_bytes(dir / "rush_state.bin", body);
}

// A round of another mode is none of ours, but the players' PCs may make its level as the server does. So they hear what the server's is made
// of, and which level comes next if it is one that is made: they make it while the result shows (made_maps.inc). The sum is said of the Isle of
// Arran alone. The recipes of the others hold the program's version: two versions would part where nothing else differs.
void TellLevels(double now) {
  if (now - s.levels_at < 1) return;
  s.levels_at = now;
  // At a change the rotation has gone on already: its next level is the one after the next, and what comes now the players have heard
  // (round_change). So nothing more is said until the new level runs.
  if (s.changed_at > 0 && now - s.changed_at < 120 && bf1943::match_rules::round_counters(s.base).empty()) return;
  s.changed_at = 0;
  State t;
  t.level_is = bf1943::LastLevelFolder();
  if (arran::way_of(t.level_is)) t.level = bf1943::LevelSum(t.level_is);
  if (const std::string next = bf1943::RotationNextLevel(); !bf1943::VariantArchive(next).empty()) t.next_level = next;
  const std::string body = pack(t);
  if (body.size() > 1 || !s.body.empty()) Tell(body, now, body != s.body);  // (a server that has never had anything to say stays silent)
}

void Rebuild(double now, bool changed) {
  State t;
  t.on = true, t.second = s.second, t.skipped = s.skipped, t.attackers = s.round.attackers;
  t.bases = int(s.round.bases.size()), t.base = std::min(s.round.base, t.bases - 1);
  t.tickets = s.round.tickets, t.full = s.round.numbers.tickets, t.winner = s.round.winner;
  t.retreat = float(s.round.retreat_left(now)), t.opens = float(s.round.open_left(now));
  t.arm = float(s.round.numbers.arm), t.disarm = float(s.round.numbers.disarm), t.fuse = float(s.round.numbers.fuse);
  t.respawn = float(s.round.numbers.respawn);
  if (t.bases > 0)
    for (size_t k = 0; k < 2; ++k) {
      const Station& f = s.round.bases[size_t(t.base)][k];
      State::Mark& m = t.station[k];
      m.is = f.is, m.held = f.held, m.bot = f.hand_bot, m.left = float(f.left(now)), m.done = f.done, m.hand = f.hand_name, m.armed_by = f.armed_name;
      changed = changed || f.hand != s.hands[k];  // a bar that begins or ends: how it fills, the players' games count themselves
      s.hands[k] = f.hand;
    }
  t.told = s.told, t.round = s.rounds;
  t.level = bf1943::LevelSum(bf1943::LastLevelFolder());
  if (t.winner) t.next = bf1943::RotationNextTitle(), t.next_level = bf1943::RotationNextLevel();
  const std::string body = pack(t);
  Tell(body, now, changed || s.body.size() != body.size());
}

// How long a killed player waits is a number of the level (10 s, at +144 of the data of the entity that keeps the list of who waits).
// The server counts by it, and tells it to the player's game with each death: the clock on their scoreboard and the moment at which
// their deploy screen opens follow it. So the wait of this mode is put in its place, and everybody counts the same.
void KeepWait(uint8_t* base) {
  constexpr uint32_t kWaits = 0x82AF5420, kWaitsVtable = 0x82016238;
  const uint32_t waits = ctf::Load32(base, kWaits);
  if (!ctf::Readable(waits, 76) || ctf::Load32(base, waits) != kWaitsVtable) return;
  const uint32_t data = ctf::Load32(base, waits + 20);
  if (!ctf::Readable(data, 148)) return;
  const float now = ctf::LoadF(base, data + 144), want = float(s.round.numbers.respawn);
  if (now == want || !(now >= 0 && now <= 120)) return;
  REXLOG_INFO("BF rush: who is killed waits {:.0f} s, not the level's {:.0f}", want, now);
  uint32_t bits;
  std::memcpy(&bits, &want, 4);
  ctf::Store32(base, data + 144, bits);
}

// The round begins: all stations whole, the first base open.
void Begin(PPCContext& ctx, uint8_t* base, double now) {
  Round& r = s.round;
  r = {};
  r.attackers = s.plan->map->attackers;
  r.numbers.tickets = tickets_setting();
  for (const Base& b : s.plan->bases) {
    Round::Pair pair;
    for (size_t k = 0; k < 2; ++k) pair[k].at[0] = b.station[k].x, pair[k].at[1] = b.station[k].y, pair[k].at[2] = b.station[k].z;
    r.bases.push_back(pair);
    r.fall_back.push_back(b.retreat);
  }
  r.begin(now);
#if defined(BF_DEV_TOOLS)
  if (const char* e = std::getenv("BF_DEV_RUSH_BASE")) r.base = std::clamp(std::atoi(e) - 1, 0, int(r.bases.size()) - 1);  // begin at this base
#endif
  s.time_is_up = s.skipped = false, s.running = true, s.changed_at = 0, s.told.clear(), s.written_tickets = -1;
  s.began_at = s.base_at = s.said_at = s.person_at = now, s.armed = s.disarmed = 0, ++s.rounds, s.paid.clear();
  s.starts_kept = false;
  GivePlaces(ctx, base);
  REXLOG_INFO("BF rush: {}, round {} of 2: {} attacks {} bases with {} tickets", s.plan->map->title, s.second ? 2 : 1, ctf::TeamName(r.attackers), r.bases.size(),
              r.tickets);
}

// Once a minute, for the log: how the round stands and who is where.
void SayWhere(double now, const std::vector<Who>& players) {
  const auto& pair = s.round.bases[size_t(s.round.base)];
  int alive[2] = {}, near_to[2][2] = {};
  for (const Who& w : players) {
    if (!w.alive || (w.team != 1 && w.team != 2)) continue;
    const int side = w.team == s.round.attackers ? 0 : 1;
    ++alive[side];
    for (size_t k = 0; k < 2; ++k) near_to[side][k] += std::hypot(w.at[0] - pair[k].at[0], w.at[2] - pair[k].at[2]) < 30;
  }
  const auto is = [](const Station& f) { return f.is == Is::kArmed ? "armed" : f.is == Is::kBlown ? "gone" : "whole"; };
  REXLOG_INFO("BF rush: {:.0f} s: base {}, {} tickets, A {}, B {}; attackers alive {}, by A {}, by B {}; defenders alive {}, by A {}, by B {}", now - s.began_at, s.round.base + 1,
              s.round.tickets, is(pair[0]), is(pair[1]), alive[0], near_to[0][0], near_to[0][1], alive[1], near_to[1][0], near_to[1][1]);
}

void Said(const Event& e) {
  const std::string base = e.base < int(s.plan->bases.size()) ? s.plan->bases[size_t(e.base)].name : "?";
  const char* letter = e.station >= 0 ? kLetter[e.station] : "";
  switch (e.what) {
    case What::kArmed: ++s.armed; REXLOG_INFO("BF rush: {} armed {} of base {} ({})", e.name, letter, e.base + 1, base); break;
    case What::kDisarmed: ++s.disarmed; REXLOG_INFO("BF rush: {} disarmed {} of base {} ({})", e.name, letter, e.base + 1, base); break;
    case What::kBlown: REXLOG_INFO("BF rush: {} of base {} ({}) blew up, armed by {}", letter, e.base + 1, base, e.name); break;
    case What::kBaseFallen:
      REXLOG_INFO("BF rush: base {} ({}) has fallen after {:.0f} s, {} tickets were left", e.base + 1, base, Now() - s.base_at, s.tickets_before);
      s.base_at = Now();
      break;
    case What::kFewTickets: REXLOG_INFO("BF rush: the attackers have {} tickets left", s.round.tickets); break;
    case What::kOpen: REXLOG_INFO("BF rush: base {} ({}) is open to the attackers", e.base + 1, base); break;
    case What::kLastTicket: REXLOG_INFO("BF rush: the last ticket is gone while a station is armed: the round goes on until it is quiet"); break;
    case What::kAttackersWin:
      REXLOG_INFO("BF rush: the attackers have won after {:.0f} s: all {} bases have fallen; armed {} times, disarmed {} times", Now() - s.began_at, s.round.bases.size(),
                  s.armed, s.disarmed);
      break;
    case What::kDefendersWin:
      REXLOG_INFO("BF rush: the defenders have won after {:.0f} s at base {} ({}), {:.0f} s after it began; armed {} times, disarmed {} times", Now() - s.began_at,
                  e.base + 1, base, Now() - s.base_at, s.armed, s.disarmed);
      break;
    case What::kNone: break;
  }
}
}  // namespace

const Plan* now_played() {
  // Asked for in every tick and picture, on several threads: the folder's plan is looked up once for each level.
  static std::mutex mutex;
  static std::string seen;
  static const Plan* plan = nullptr;
  std::string folder = bf1943::LastLevelFolder();
  if (bf1943::LevelStandsIn(folder)) folder.clear();  // the level could not be made, and what is loaded is another one (level_variants.h)
  std::lock_guard lock(mutex);
  if (folder != seen) {
    seen = folder, plan = nullptr;
    try {
      plan = plan_of(folder);
    } catch (const std::exception& e) {
      REXLOG_ERROR("BF rush: the text of {} is wrong: {}", folder, e.what());
    }
  }
  return plan;
}

int tickets_setting() {
#if defined(BF_DEV_TOOLS)
  if (const char* e = std::getenv("BF_DEV_RUSH_TICKETS")) return std::max(1, std::atoi(e));  // a round that ends soon
#endif
  // Its own number: 75 with 32 places, as Bad Company 2 has it, and with more of them as many more deaths in the same time.
  if (const int own = int(REXCVAR_GET(bf_rush_tickets)); own > 0) return std::clamp(own, 10, 999);
  return 75 * std::clamp(int(REXCVAR_GET(bf_gm_max_players)), 32, 128) / 32;
}
float round_left() {
  const float all = float(s.round.bases.size());
  return all > 0 ? std::clamp(1.0f - (float(s.round.base) + (s.round.tickets < s.round.numbers.tickets / 2 ? 0.5f : 0.0f)) / all, 0.0f, 1.0f) : 1.0f;
}
bool time_up() {
  s.time_is_up = true;
  return s.running;
}
bool skip_round() {
  s.skipped = true;
  return s.running;
}

void point_made(uint8_t* base, uint32_t flag, uint32_t data) {
  if (!REXCVAR_GET(server) || !on()) return;
  Point p;
  p.entity = flag;
  p.base = base_of_point(ctf::GuestText(base, ctf::Load32(base, data + 0x11C), ctf::Load32(base, data + 0x120)), &p.attack);
  if (p.base < 0) return;
  std::erase_if(s.points, [&](const Point& had) { return had.entity == flag || (had.base == p.base && had.attack == p.attack); });
  s.points.push_back(p);
}

static bool sparing = false, was_spared = false;
bool spare_ticket(bool spare) {
  const bool was = was_spared;
  sparing = spare, was_spared = false;
  return was;
}
bool holds_ticket_change(uint8_t* base, uint32_t counter, uint32_t from) {
  if (s.ours || !on()) return false;
  if (from == kDeathCall && sparing) was_spared = true;
  else if (from == kDeathCall)
    if (const uint32_t data = ctf::Load32(base, counter + 20); ctf::Plausible(data)) s.round.lose_ticket(int(ctf::Load32(base, data + 0x9C)));
  return true;
}

// A kill at a station that still stands: the game's own 3 points for it, as at a flag. Its own rule goes by the points of the
// level, which are only the places to start here. For the defenders within its 35 m of the one killed, for the attackers within 15.
void killed(PPCContext& ctx, uint8_t* base, uint32_t killer, uint32_t victim) {
  if (!REXCVAR_GET(server) || !on() || !s.running || !s.round.running() || !killer || killer == victim) return;
  const int side = int(ctf::Load32(base, killer + 48));
  if (side == int(ctf::Load32(base, victim + 48))) return;
  const bool attacks = side == s.round.attackers;
  for (const ctf::Who& w : ctf::ReadPlayers(ctx, base))
    if (w.id == killer && w.bot)
      return;  // a bot has no score record
    else if (w.id == victim)
      for (const Station& f : s.round.bases[size_t(s.round.base)])
        if (f.is != Is::kBlown && std::hypot(w.pos[0] - f.at[0], w.pos[2] - f.at[2]) < (attacks ? 15.0 : 35.0)) {
          Points(ctx, base, killer, 3.0f, attacks ? "PE_STRINGFOROFFENSICEKILLBONUS" : "PE_STRINGFORDEFENSIVEKILLBONUS");  // (its own spelling)
          return;
        }
}

bool in_a_blast(uint32_t player) {
  if (!s.running && !s.round.winner) return false;
  const auto it = s.stood.find(player);
  if (it == s.stood.end()) return false;
  const double now = Now();
  return std::any_of(std::begin(s.blasts), std::end(s.blasts), [&](const auto& b) {
    return now - b.at < 1.5 && std::hypot(it->second[0] - b.place[0], it->second[1] - b.place[1], it->second[2] - b.place[2]) < 20;
  });
}

std::string host_body(uint32_t* version) {
  std::lock_guard lock(s.mutex);
  if (version) *version = s.version;
  return s.body;
}

void server_tick(PPCContext& ctx, uint8_t* base, uint32_t server_object) {
  if (!REXCVAR_GET(server)) return;
  s.base = base;
  sides_tick(ctx, base, server_object);
  const Plan* plan = now_played();
  const double now = Now();
  if (!plan) {
    s.running = false;
    return TellLevels(now);
  }
  // The end of a round is told on until the next begins: for who joins in the pause, and because a host of its own drops what is old. Not
  // from the change on, though the old level is still there for some seconds: what comes has been said (round_change), and is said again.
  if (!s.running && plan == s.plan && (s.changed_at > 0 ? !s.body.empty() : s.round.winner != 0) && now - s.told_at >= 0.4) {
    s.told_at = now;
    if (s.changed_at > 0) Tell(std::string(s.body), now, false);
    else Rebuild(now, false);
  }
  if (plan != s.plan) s.plan = plan, s.round_seen = 0;
  const uint32_t round = bf1943::CurrentMatchClock().round;
  if (bf1943::match_rules::round_counters(base).empty()) return;  // the level is not up yet, or the round is over
  if (round != s.round_seen) s.round_seen = round, s.step_at = now, Begin(ctx, base, now);
  if (!s.running || now - s.step_at < 0.1) return;
  if (s.given != s.points.size()) GivePlaces(ctx, base);
  KeepStarts(ctx, base, now);
  KeepWait(base);
  const double dt = now - s.step_at;
  s.step_at = now;
  std::vector<Who> players;
  for (const ctf::Who& w : ctf::ReadPlayers(ctx, base)) {
    Who p;
    p.id = w.id, p.name = w.name, p.team = w.team, p.alive = w.alive, p.on_foot = !w.seated && !w.driving, p.bot = w.bot;
    std::copy(w.pos, w.pos + 3, p.at);
    // The use key: Interact (16), and what a player's game puts in its place at a station (27, which means nothing on foot), so
    // that the key does nothing else there (rush_client.inc).
    const uint32_t in = ctf::Load32(base, w.id + 280), state = ctf::Readable(in, 360) ? ctf::Load32(base, in + 352) : 0;
    p.uses = ctf::Readable(state, 176) && ((base[state + 125] & 0x01) != 0 || (base[state + 124] & 0x08) != 0);
    if (p.uses && !p.bot && ctf::LoadF(base, state + 8 + 4 * 7) > 0.5f) p.uses = false;  // no shot while the hands are at it (a player's game sends none)
    if (p.alive) s.stood[p.id] = {p.at[0], p.at[1], p.at[2]};
    players.push_back(std::move(p));
  }
  const int before = s.tickets_before = s.round.tickets;
  std::vector<Event> events = s.round.step(now, dt, players);
#if defined(BF_DEV_TOOLS)
  // BF_DEV_RUSH_ARM=<seconds>: once a real player has started in this round, a station of the running base is armed by nobody that
  // long after the last thing that happened there, A and then B. So a whole round plays by itself. With a second number, "5,20", it
  // waits no longer than that for a real player: whoever joins then finds a station armed. With a third, "5,20,3", the base's other
  // station is armed that long after the first, so that both alarms run at once. A minus before the first number: B goes before A.
  static const auto [arm_after, wait_most, both_after, first] = [] {
    std::array<double, 4> n{0, 1e9, 0, 0};
    if (const char* v = std::getenv("BF_DEV_RUSH_ARM")) std::sscanf(v, "%lf,%lf,%lf", &n[0], &n[1], &n[2]);
    if (n[0] < 0) n[0] = -n[0], n[3] = 1;
    return n;
  }();
  static double quiet_since = 0;
  static bool watched = false;
  if (quiet_since < s.began_at) quiet_since = now, watched = false;
  watched = watched || now - s.began_at > wait_most || std::any_of(players.begin(), players.end(), [](const Who& p) { return p.alive && !p.bot; });
  if (!watched || !events.empty() || s.round.any_armed() || !s.round.open) quiet_since = now;
  for (const int k : {int(first), 1 - int(first)}) {
    if (arm_after <= 0 || !s.round.running()) break;
    Station &f = s.round.bases[size_t(s.round.base)][size_t(k)], &other = s.round.bases[size_t(s.round.base)][size_t(1 - k)];
    const bool with_other = both_after > 0 && other.is == Is::kArmed && now >= other.blows_at - s.round.numbers.fuse + both_after;
    if (f.is != Is::kResting || (now - quiet_since < arm_after && !with_other)) continue;
    f.is = Is::kArmed, f.blows_at = now + s.round.numbers.fuse, quiet_since = now;
    events.push_back({What::kArmed, s.round.base, k, {}, 0, s.round.attackers});
  }
#endif
  if (s.skipped && s.round.running()) {
    s.round.winner = s.round.defenders();
    events.push_back({What::kDefendersWin, s.round.base, -1, {}, 0, s.round.winner});
  } else if (s.time_is_up) {
    for (const Event& e : s.round.time_is_over(now)) events.push_back(e);
  }
  // With nobody on, the bots stand still, and the round would wait for hours as it was left: whoever comes next would find the last base
  // with three tickets. So the map is left after two minutes, and a fresh round waits.
  if (std::any_of(players.begin(), players.end(), [](const Who& p) { return !p.bot; })) s.person_at = now;
  if (s.round.running() && !s.skipped && now - s.person_at > 120 && !REXCVAR_GET(bf_bots_play_alone) &&
      (s.round.base > 0 || s.round.tickets < s.round.numbers.tickets || s.round.any_armed() || s.round.bases[0][0].is == Is::kBlown || s.round.bases[0][1].is == Is::kBlown) &&
      bf1943::RequestMapSkip("nobody"))
    REXLOG_INFO("BF rush: nobody has been on for two minutes: this round ends, and the next map waits");
  bool moved = false;
  for (const Event& e : events)
    if (e.what == What::kBlown && e.station >= 0) {
      const auto& where = s.round.bases[size_t(e.base)][size_t(e.station)].at;
      s.blasts[size_t(e.station) & 1] = {now, {double(where[0]), double(where[1]), double(where[2])}};
    }
  for (const Event& e : events) Said(e), Tell(e), CallOut(base, ctx, e, players), Reward(ctx, base, e, players), moved = moved || e.what == What::kBaseFallen || e.what == What::kOpen;
  if (moved && s.round.running()) GivePlaces(ctx, base);
  station::keep(ctx, base, *s.plan, s.round, players);
  if (s.round.over()) {
    s.running = false;
    SetTickets(ctx, base, 3 - s.round.winner, 0);  // the game ends the round
    if (s.skipped) SetTickets(ctx, base, s.round.winner, 0);  // a round that an admin ends nobody has lost: a draw, as in the other modes
  } else if (const int tickets = std::max(1, s.round.tickets); tickets != s.written_tickets) {
    // Never the counter's last one: it would end the round, and that is for the rules to say.
    s.written_tickets = tickets;
    SetTickets(ctx, base, s.round.attackers, float(tickets));
  }
  Rebuild(now, !events.empty() || before != s.round.tickets);
  if (s.running && now - s.said_at >= 60) s.said_at = now, SayWhere(now, players);
}

bool for_bots(ForBots* out) {
  if (!s.running || !s.plan || s.plan != now_played()) return false;
  if (out) out->plan = s.plan, out->round = &s.round, out->now = Now();
  return true;
}

bool may_come_back(uint32_t player) {
  if (!s.running || !s.plan || s.round.over()) return true;
  // Their next place to start is not open yet: the old one would be far behind.
  if (!s.round.open && !starts_at_once(*s.plan, s.round.base) && s.base && int(ctf::Load32(s.base, player + 48)) == s.round.attackers) return false;
  return true;
}

bool may_be(int team, float x, float z, float room) {
  if (!s.running || !s.plan || s.round.over() || (team != 1 && team != 2)) return true;
  const auto in = [&](const Ring& ring) { return ring.size() > 2 && inside(ring, x, z) && (room <= 0 || off_ring(ring, x, z) >= room); };
  // The attackers keep to their old ground until the defenders have had their time to leave it.
  const bool attacks = team == s.round.attackers;
  const Base& b = s.plan->bases[size_t(s.round.base - (attacks && !s.round.open && s.round.base > 0 ? 1 : 0))];
  const Ring& own = attacks ? b.attack_zone : b.defend_zone;
  return own.size() < 3 || in(own);
}
}  // namespace bf::reborn::rush

// The combat area. The level's own ring counts for nobody here, so who is outside is said by the rule for each player below.
REX_HOOK_RAW(sub_82367A40) {
  namespace rush = bf::reborn::rush;
  namespace ctf = bf1943::ctf;
  const uint32_t data = rush::on() ? ctf::Load32(base, ctx.r3.u32 + 20) : 0;
  if (!ctf::Plausible(data)) return __imp__sub_82367A40(ctx, base);
  const uint32_t rings = ctf::Load32(base, data + 0x11C), seconds = ctf::Load32(base, data + 0x12C);
  ctf::Store32(base, data + 0x11C, 0);
  __imp__sub_82367A40(ctx, base);
  ctf::Store32(base, data + 0x11C, rings), ctf::Store32(base, data + 0x12C, seconds);
}
REX_HOOK_RAW(sub_8234E0A8) {
  namespace rush = bf::reborn::rush;
  namespace ctf = bf1943::ctf;
  const uint32_t area = ctx.r3.u32, player = ctx.r4.u32;
  __imp__sub_8234E0A8(ctx, base);
  if (ctx.r3.u32 != 0 || !rush::on()) return;
  const int team = int(ctf::Load32(base, player + 48));
  const uint32_t soldier = ctf::Load32(base, player + 288);
  float at[3];
  if (!ctf::Readable(soldier, 0x140) || !ctf::Position(ctx, base, soldier, at) || rush::may_be(team, at[0], at[2])) {
    ctx.r3.u64 = 1;
    return;
  }
  // How long they may stay: the game's own seconds, or for the defenders what is left to leave a base that has fallen.
  double seconds = 10;
  if (rush::ForBots r; rush::for_bots(&r) && team == r.round->defenders()) seconds = std::max(seconds, r.round->retreat_left(r.now));
  const float f = float(seconds);
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  if (const uint32_t data = ctf::Load32(base, area + 20); ctf::Plausible(data)) ctf::Store32(base, data + 0x12C, bits);
  ctx.r3.u64 = 0;
}
// May this player come back now? The game has a list of its own for it (KeepWait); a ground that is not open yet comes on top.
REX_EXTERN(__imp__sub_82321138);
REX_HOOK_RAW(sub_82321138) {
  const uint32_t player = ctx.r4.u32;
  __imp__sub_82321138(ctx, base);
  if ((ctx.r3.u32 & 0xFF) != 0 && REXCVAR_GET(server) && bf::reborn::rush::on() && !bf::reborn::rush::may_come_back(player)) ctx.r3.u64 = 0;
}
// Nobody starts at the side of a squad mate who is out of bounds.
REX_HOOK_RAW(sub_82399318) {
  namespace rush = bf::reborn::rush;
  namespace ctf = bf1943::ctf;
  const uint32_t mate = ctx.r4.u32;
  if (rush::on() && ctf::Readable(mate, 0x140)) {
    const uint32_t soldier = ctf::Load32(base, mate + 288);
    float at[3];
    if (ctf::Readable(soldier, 0x140) && ctf::Position(ctx, base, soldier, at) && !rush::may_be(int(ctf::Load32(base, mate + 48)), at[0], at[2])) {
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82399318(ctx, base);
}
#include <bf/reborn/game/rush_sides.inc>
#include <bf/reborn/game/rush_client.inc>
#include <bf/reborn/game/rush_border.inc>
#include <bf/reborn/game/rush_sound.inc>
