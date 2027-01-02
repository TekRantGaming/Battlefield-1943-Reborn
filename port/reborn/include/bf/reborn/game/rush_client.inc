// Rush in a player's game: what the server said of the round, and the use key at a station (bf/reborn/rush.h, docs/r2d/rush.md).
// A part of rush_server.inc, in Reborn's ctf.cpp. What is drawn of it is in rush_ui.inc.
namespace bf1943 {
bool LocalOnFoot();       // look.cpp: the player's own camera on foot runs
bool SpawnMouseActive();  // flash_mouse.cpp: the deploy screen is up
int SpawnSaid(int* squad);                     // flash_mouse.cpp: the number of the place that it last told the game, and of the squad mate
}  // namespace bf1943
namespace bf::reborn::rush {
namespace {
struct Player {
  std::mutex mutex;
  State state;
  double at = -100;
} player;
// What the overlay found that this player can do at a station (rush_ui.inc offers it with each picture), and whether they hold the
// key there.
std::atomic<int> g_offer{-1};      // the station, or -1
std::atomic<bool> g_offer_disarm{false}, g_offer_held{false};
std::atomic<double> g_offer_at{-10};
}  // namespace

// The player's own log tells each step of a round, for a report of a crash: which map, round, side and base it was.
namespace {
void LogStep(const State& now, const State& before) {
  const Plan* plan = now_played();
  const auto base_name = [&](int b) { return plan && b >= 0 && b < int(plan->bases.size()) ? plan->bases[size_t(b)].name : fmt::format("base {}", b + 1); };
  if (now.on != before.on) REXLOG_INFO("BF rush: this round is {}", now.on ? "Rush" : "another mode's");
  if (!now.on) return;
  if (!before.on || now.second != before.second || now.attackers != before.attackers || now.base < before.base)
    // (The level may still be the last round's here. "in the world on" says the map and the player's side, rush_ui.inc.)
    REXLOG_INFO("BF rush: round {} of 2: {} attacks, base {} of {}, {} tickets", now.second ? 2 : 1, now.attackers == 1 ? "the US" : "Japan", now.base + 1, now.bases, now.tickets);
  if (now.round != before.round) return;  // what was told before this round began is no news
  for (const State::Told& t : now.told) {
    if (std::any_of(before.told.begin(), before.told.end(), [&](const State::Told& had) { return had.id == t.id; })) continue;
    const char* letter = t.event.station < 0 ? "-" : t.event.station == 0 ? "A" : "B";
    const std::string who = t.event.name.empty() ? "nobody" : t.event.name;
    switch (t.event.what) {
      case What::kArmed: REXLOG_INFO("BF rush: {} armed {} of {}", who, letter, base_name(t.event.base)); break;
      case What::kDisarmed: REXLOG_INFO("BF rush: {} disarmed {} of {}", who, letter, base_name(t.event.base)); break;
      case What::kBlown: REXLOG_INFO("BF rush: {} of {} has blown up, armed by {}", letter, base_name(t.event.base), who); break;
      case What::kBaseFallen: REXLOG_INFO("BF rush: {} has fallen", base_name(t.event.base)); break;
      case What::kFewTickets: REXLOG_INFO("BF rush: the attackers have {} tickets left", now.tickets); break;
      case What::kLastTicket: REXLOG_INFO("BF rush: the attackers have no tickets left, a station is armed"); break;
      case What::kOpen: REXLOG_INFO("BF rush: {} is open", base_name(t.event.base)); break;
      case What::kAttackersWin: REXLOG_INFO("BF rush: the attackers win"); break;
      case What::kDefendersWin: REXLOG_INFO("BF rush: the defenders win"); break;
      default: break;
    }
  }
}
}  // namespace

void note_from_host(const uint8_t* body, size_t size) {
  State state;
  if (!unpack(body, size, state)) return;
  std::lock_guard lock(player.mutex);
  LogStep(state, player.state);
  player.state = std::move(state);
  player.at = Now();
}

View view() {
  View v;
  v.plan = now_played();
  std::lock_guard lock(player.mutex);
  v.age = Now() - player.at;
  if (v.age > 6) return v;
  v.state = player.state;
  const float gone = float(v.age);
  v.closed = v.state.opens > 0;
  v.state.retreat = std::max(0.0f, v.state.retreat - gone), v.state.opens = std::max(0.0f, v.state.opens - gone);
  for (State::Mark& m : v.state.station) {
    m.left = std::max(0.0f, m.left - gone);
    if (const float whole = m.is == Is::kResting ? v.state.arm : v.state.disarm; m.done > 0 && whole > 0) m.done = std::min(1.0f, m.done + gone / whole);
  }
  return v;
}

Offer offer() {
  if (Now() - g_offer_at.load(std::memory_order_relaxed) > 0.25) return {};
  return {g_offer.load(std::memory_order_relaxed), g_offer_disarm.load(std::memory_order_relaxed), g_offer_held.load(std::memory_order_relaxed)};
}
void offer_now(int station, bool disarm) {
  g_offer.store(station, std::memory_order_relaxed), g_offer_disarm.store(disarm, std::memory_order_relaxed);
  g_offer_at.store(Now(), std::memory_order_relaxed);
}

// The marks on the game's maps. The level has one at each place to start from (game/rush_level.inc); of them only the one is seen
// where the player's own side starts now. The stations are drawn beside them. While the defenders have their time to fall back
// the attackers' next ground is closed: its stations are on their maps already, weaker, so that they know where it goes on.
bool is_mark(float x, float z) {
  const Plan* plan = now_played();
  if (!plan) return false;
  const auto at = [&](const Spot& s) { return std::fabs(s.x - x) < 0.05f && std::fabs(s.z - z) < 0.05f; };
  return std::any_of(plan->bases.begin(), plan->bases.end(), [&](const Base& b) { return at(b.attack[0]) || at(b.defend[0]); });
}
MapMark map_mark(float x, float z) {
  const Plan* plan = now_played();
  if (!plan) return {};
  const auto at = [&](const Spot& s) { return std::fabs(s.x - x) < 1.5f && std::fabs(s.z - z) < 1.5f; };
  for (int b = 0; b < int(plan->bases.size()); ++b) {
    const bool attack = at(plan->bases[size_t(b)].attack[0]);
    if (!attack && !at(plan->bases[size_t(b)].defend[0])) continue;
    const View v = view();
    const int team = bf1943::comms::Team();
    const bool attacks = team == v.state.attackers;
    return {true, !v.fresh() || team == 0 || attack != attacks || start_base(*plan, v.state.base, attacks, v.state.opens <= 0) != b};
  }
  return {};
}
bool dark_beat() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 250 % 2 == 1;
}
std::vector<MapStation> map_stations(bool blown_too) {
  const View v = view();
  const int team = bf1943::comms::Team();
  std::vector<MapStation> out;
  if (!v.fresh() || team == 0 || v.state.base >= int(v.plan->bases.size())) return out;
  const bool own = team != v.state.attackers;
  const bool closed = !own && v.state.opens > 0;
  const bool dark = dark_beat();
  for (int k = 0; k < 2; ++k) {
    const Is is = v.state.station[k].is;
    if (is == Is::kBlown && !blown_too) continue;
    const Spot& s = v.plan->bases[size_t(v.state.base)].station[size_t(k)];
    const bool armed = is == Is::kArmed && !v.state.winner;
    out.push_back({s.x, s.z, k, own, is == Is::kBlown, armed, closed ? 0.5f : armed && dark ? 0.35f : 1.0f, mark_place(k, own)});
  }
  return out;
}

// The deploy screen's list calls a place by the name that players read, in capitals as the game's own.
// The level has the English name, and the game looks it up as one of its keys: rush_ui.inc answers with this (sub_829B26B0).
std::string shown_name(const std::string& name) {
  return bf::reborn::game_letters(REX_KERNEL_MEMORY()->virtual_membase(), bf1943::lang::Upper(TR(name.c_str())));
}
// The attackers wait for the next base's ground, and with it for the place where they start.
bool next_start_closed(const View& v) {
  return v.fresh() && v.closed && !v.state.winner && v.state.base < int(v.plan->bases.size()) && bf1943::comms::Team() == v.state.attackers &&
         !starts_at_once(*v.plan, v.state.base);
}
std::string list_name(const std::string& point) {
  bool attack = false;
  const int b = base_of_point(point, &attack);
  const Plan* plan = b < 0 ? nullptr : now_played();
  return plan && b < int(plan->bases.size()) ? plan->bases[size_t(b)].name : std::string();  // its key: the film looks the text up itself
}
std::string start_now() {
  const View v = view();
  const int team = bf1943::comms::Team();
  if (!v.fresh() || (team != 1 && team != 2) || v.state.base >= int(v.plan->bases.size())) return {};
  const bool attacks = team == v.state.attackers;
  return point_name(size_t(start_base(*v.plan, v.state.base, attacks, !v.closed)), attacks);
}

// The wait after a death: the game's own count (rush_server.inc, KeepWait), which the server starts and the player's game counts down.
namespace {
std::atomic<float> g_killed_wait{0};  // seconds left of it
std::atomic<bool> g_alive{false};
std::atomic<bool> g_deploy_kept{false};
}  // namespace
// Where the player's soldier stands: the server goes by that place, and the camera is as far over it as they stand, crouch or lie.
struct {
  std::mutex mutex;
  float at[3] = {};
  double when = -10;
} g_feet;
bool own_feet(float out[3]) {
  std::lock_guard lock(g_feet.mutex);
  std::copy(g_feet.at, g_feet.at + 3, out);
  return Now() - g_feet.when < 0.5;
}
void note_player(const uint8_t* base, bool seated) {
  namespace ctf = bf1943::ctf;
  constexpr uint32_t kManager = 0x82AF3AE4, kSoldierVtable = 0x82007518;
  const uint32_t manager = on() ? ctf::Load32(base, kManager) : 0, player = ctf::Readable(manager, 0xBC) ? ctf::Load32(base, manager + 0xB8) : 0;
  const bool there = ctf::Readable(player, 0x13C);
  // Whether they live, neither the player's soldier at +0x138 nor the seat says: after a death that memory is soon another soldier's,
  // and the dead one counted as seated in their vehicle. So: dead from the moment the game counts a wait or the deploy screen talks, and
  // alive again when their own eyes on foot see something (everybody comes in on foot).
  static bool dead = false;
  static float before = 0;
  const float count = there ? ctf::LoadF(base, player + 88) : 0, wait = count > 0 && count < 120 ? count : 0;
  if ((wait > 0 && before <= 0) || bf1943::SpawnMouseActive()) dead = true;
  if (bf1943::LocalOnFoot() || !on()) dead = false;
  before = wait;
  const bool alive = on() && !dead && bf1943::comms::InWorld();
  g_killed_wait.store(alive ? 0 : wait);
  g_alive.store(alive);
  const uint32_t soldier = there && alive && !seated ? ctf::Load32(base, player + 0x138) : 0;
  if (ctf::Readable(soldier, 0x3E0) && ctf::Load32(base, soldier) == kSoldierVtable) {
    std::lock_guard lock(g_feet.mutex);
    for (int i = 0; i < 3; ++i) g_feet.at[i] = ctf::LoadF(base, soldier + 0x3D0 + 4 * i);
    g_feet.when = Now();
  }
  if (alive || !on()) g_deploy_kept.store(false);  // (on the deploy screen there may be no player at all in the game's list)
}
float deploy_wait() {
  if (g_alive.load()) return 0;
  const View v = view();
  if (!v.fresh() || v.state.winner) return 0;
  const float dead = g_killed_wait.load();
  // The attackers' next place to start opens with its ground, and that is when the server says so: a press that was sent at the end of
  // the player's own count came 33 ms too early once, and they stood at the last base's start.
  return next_start_closed(v) ? std::max({dead, v.state.opens, 0.05f}) : dead;
}
// A press on Deploy holds until the player stands in the world: it is sent when the wait is over and then each half second. The server's
// count may end a moment after the player's own, and a base that falls closes the place where they wanted to start.
namespace {
std::atomic<double> g_deploy_sent{-10};
std::atomic<int> g_deploy_times{0};
std::atomic<double> g_deploy_passes{-10};  // until then the next one on its way is ours
struct Place {
  std::mutex mutex;
  std::string start;
  int number = -1;
  double at = -10;
} g_place;
// The screen tells the game its place each second and a half. Right after a ground has opened that was still the last base's start, and the
// player came in there: 362 m away. This is the number of the right one, -1 when the screen has said it itself or starts them beside a
// mate, or -2 as long as nobody knows it.
int place_to_say() {
  const std::string start = start_now();
  int squad = -1;
  const int said = bf1943::SpawnSaid(&squad);
  if (start.empty() || squad >= 0) return -1;
  std::lock_guard lock(g_place.mutex);
  return g_place.start != start || Now() - g_place.at > 1.5 ? -2 : g_place.number == said ? -1 : g_place.number;
}
}  // namespace
void place_number(const std::string& start, int number) {
  std::lock_guard lock(g_place.mutex);
  if (g_place.start != start || g_place.number != number) REXLOG_INFO("BF rush: the deploy screen's place is {}, number {}", start, number);
  g_place.start = start, g_place.number = number, g_place.at = Now();
}
bool keeps_deploy() {
  if (!on() || g_alive.load()) return false;
  const float wait = deploy_wait();
  if (!g_deploy_kept.exchange(true)) {
    g_deploy_times.store(0);
    if (wait > 0) REXLOG_INFO("BF rush: Deploy is pressed {:.1f} s too early: kept until then", wait);
  }
  if (Now() > g_deploy_passes.exchange(-10) && (wait > 0 || place_to_say() != -1)) return true;  // (then the next pad reads send both)
  g_deploy_sent.store(Now());
  return false;
}
bool kept_deploy() { return g_deploy_kept.load(); }
bool deploy_now(int* place) {
  constexpr int kTimes = 20;
  static double queued = -10, due = 0;  // both commands go out with the next pad reads: not once more before that
  if (!g_deploy_kept.load() || deploy_wait() > 0) return due = 0, false;
  if (due == 0) due = Now();
  if (Now() - std::max(g_deploy_sent.load(), queued) < 0.5) return false;
  *place = place_to_say();
  if (*place == -2 && Now() - due < 1.7) return false;  // (then where the screen says: it has told its place once more by then)
  *place = std::max(*place, -1);
  queued = Now();
  g_deploy_passes.store(Now() + 1);
  const int nth = g_deploy_times.fetch_add(1) + 1;
  if (nth > 1) REXLOG_INFO("BF rush: Deploy is sent again, the player is not in the world yet ({} of {})", nth, kTimes);
  if (nth >= kTimes) g_deploy_kept.store(false);
  return true;
}

// At a station the use key is for the station alone: the server gets it as "gear down" (27), which means nothing on foot, so no
// kit is taken up, no knife drawn and no jeep entered with the same button. While it is held the hands are busy: no fire, no
// aiming, no other weapon and no sprint. Whoever lets go or walks off has their weapon back at once.
void player_input(uint8_t* base, uint32_t state, bool on_foot) {
  static bool kept = false;
  const auto digital = [&](int c) -> uint8_t& { return base[state + 120 + 7 - c / 8]; };
  const auto down = [&](int c) { return (digital(c) >> (c % 8) & 1) != 0; };
  const auto clear = [&](int c) {
    digital(c) &= uint8_t(~(1u << (c % 8)));
    base[state + 40 + 2 * c] = base[state + 40 + 2 * c + 1] = 0;  // how long held
  };
  const Offer o = on() && on_foot ? offer() : Offer{};
  const bool use = down(16);
  if (!use) kept = false;
  if (o.station >= 0 && use) kept = true;  // and kept from the game until it is released, also when the station is done
  g_offer_held.store(kept && o.station >= 0, std::memory_order_relaxed);
  if (!kept) return;
  clear(16), clear(13);
  if (o.station < 0) return;
  digital(27) |= uint8_t(1u << (27 % 8));
  std::memset(base + state + 8 + 4 * 7, 0, 4);  // fire
  base[state + 40 + 14] = base[state + 40 + 15] = 0;
  for (const int c : {9, 11, 12, 17, 18, 19, 20, 22, 29, 30, 31, 32, 33}) clear(c);
}
}  // namespace bf::reborn::rush
