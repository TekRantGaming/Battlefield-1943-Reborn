// Bots in a seat that is not the driver's (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, before
// Ride. Until now they sat still with their hands in their laps, whoever stood in front of them: a third of the time that a bot
// had an enemy in plain sight it was sitting in a boat or a tank. Now they look about, aim and fire what their seat has.
namespace fresh {

// BF_AA_BEFORE=1: the guns as they were until 30 December 2026, for a comparison.
bool Before() { static const bool v = std::getenv("BF_AA_BEFORE") != nullptr; return v; }

struct Gunner {
  Clock::time_point burst_until{}, pause_until{}, useful{};
  uint32_t gun = 0;
  uint32_t plane = 0;                       // the anti aircraft gun's target, a player
  Clock::time_point looked{}, clear{};      // when it last looked for that plane, and when it last saw it
  float drift[2] = {}, drift_to[2] = {};    // how far its aim is off now, sideways and up and down, and where that goes
  Clock::time_point drift_next{};
};
std::unordered_map<uint32_t, Gunner> gunners;

// ---- the hand on the gun
//
// TekRantGaming, 31 December 2026: "Bots can absolutely laser beam people. Their aim is just too good." On foot a bot's aim sways
// and lags behind one who runs. On a mounted gun it did neither: a second after it had found somebody it led them without a
// fault for as long as it saw them. Now its aim wanders about the target, in a circle whose size goes with the bots' skill
// (Tuning::aim_floor, 0.008 at the normal one), and it is wider while the target or the gun's own vehicle moves.
// BF_GUNS_SHARP=1: as they were, for a comparison.
bool Sharp() { static const bool v = std::getenv("BF_GUNS_SHARP") != nullptr; return v; }
constexpr float kGunDrift = 3.0f, kShellDrift = 14.0f;  // times aim_floor

void Drift(Gunner& s, float size, Clock::time_point now, double dt) {
  if (now >= s.drift_next) {
    const float way = size * std::sqrt(Rand01()), dir = Rand01() * 2 * kPi;
    s.drift_to[0] = way * std::cos(dir), s.drift_to[1] = way * 0.6f * std::sin(dir);
    s.drift_next = now + std::chrono::milliseconds(300 + int(Rand01() * 500));
  }
  const float k = 1.0f - std::exp(-5.0f * float(dt));
  for (int i = 0; i < 2; ++i) s.drift[i] += (s.drift_to[i] - s.drift[i]) * k;
}
// The wandering never brings the aim nearer than the bot's own error had it. That error stands still, more than half a metre beside a
// man 50 m away, so those shots all missed, and with a free wandering 5 to 15 in 100 of them hit (31 December 2026).
void KeepOff(float yaw, float pitch, float (&drift)[2]) {
  const float own = std::hypot(yaw, 2 * pitch), x = yaw + drift[0], y = pitch + drift[1], m = std::hypot(x, 2 * y);
  if (m >= own) return;
  const float k = m > own * 0.05f ? own / m : 0;
  drift[0] = k > 0 ? x * k - yaw : 0, drift[1] = k > 0 ? y * k - pitch : 0;
}
// BF_BOT_AUDIT=1: how long the mounted guns fired at people, and how much of that their barrel was on the body, and the same
// moments with the bot's aim as it would be without the wandering. For the anti aircraft guns the shells' way past the plane.
// Every moment is asked both ways, so the two can be compared without two matches that are never the same.
struct HandTotals {
  struct Band { double fired_s = 0, barrel_s = 0, with_s = 0, without_s = 0; } band[3];  // under 25 m, under 50 m, further
  double shell_s = 0, near_with_s = 0, near_without_s = 0, past_with = 0, past_without = 0;
} hand_totals;
// Whether a line from `from` goes through one who stands at `feet`: 0.3 m to each side, 1.8 m up.
bool OnBody(const float from[3], float yaw, float pitch, const float feet[3]) {
  const float flat = Dist2D(from, feet), up = from[1] + std::tan(pitch) * flat - feet[1];
  return std::fabs(WrapAngle(yaw - YawTo(from, feet))) * flat < 0.3f && up > 0.0f && up < 1.8f;
}

// ---- the barrel
//
// A gun on a vehicle turns by the inputs 5 (up and down) and 6 (sideways), as a player's stick or mouse gives them. The bots
// sent only the direction that they look in, which turns a soldier and no gun. So until 30 December 2026 every gun of theirs
// stood as it was parked, whatever they aimed at. Here the bot's view stays the wish, and the inputs bring the barrel to it.
constexpr float kTurnsAtMost = 1.4f, kTiltsAtMost = 0.95f;  // radians a second with the whole input, measured on the anti aircraft gun

bool BarrelOf(uint8_t* base, const Bot& bot, bf::reborn::Barrel& b) {
  static const bool begun = (bf::reborn::keep_barrels(), true);
  (void)begun;
  return bf::reborn::barrel_of(Load32(base, bot.player + 288), bot.player, b);
}
void Steer(uint8_t* base, const Bot& bot, double dt, float (&in)[8]) {
  struct Wish { float yaw = 0, pitch = 0; Clock::time_point at{}; };
  static std::unordered_map<uint32_t, Wish> wishes;
  bf::reborn::Barrel b;
  if (Before() || dt <= 0 || !BarrelOf(base, bot, b)) return;
  const auto now = Clock::now();
  Wish& w = wishes[bot.player];
  const bool goes_on = now - w.at < std::chrono::milliseconds(200);
  const float yaw = std::atan2(-b.to[0], b.to[2]), pitch = std::asin(std::clamp(b.to[1], -1.0f, 1.0f));
  const float turns = goes_on ? WrapAngle(bot.yaw - w.yaw) / float(dt) : 0, tilts = goes_on ? (bot.pitch - w.pitch) / float(dt) : 0;
  in[6] = std::clamp((WrapAngle(bot.yaw - yaw) * 25.0f + turns) / kTurnsAtMost, -1.0f, 1.0f);
  in[5] = std::clamp(((bot.pitch - pitch) * 25.0f + tilts) / kTiltsAtMost, -1.0f, 1.0f);
  w = {bot.yaw, bot.pitch, now};
}
// How far its barrel, not the bot's wish, points past a place, or -1 when that is not known.
float BarrelOff(uint8_t* base, const Bot& bot, const float to[3]) {
  bf::reborn::Barrel b;
  if (!BarrelOf(base, bot, b)) return -1;
  const float d[3] = {to[0] - b.at[0], to[1] - b.at[1], to[2] - b.at[2]}, l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (l < 0.1f) return 0;
  return std::acos(std::clamp((d[0] * b.to[0] + d[1] * b.to[1] + d[2] * b.to[2]) / l, -1.0f, 1.0f));
}

bool OnIt(uint8_t* base, const Bot& bot, const float to[3], float within) {
  return Before() || BarrelOff(base, bot, to) < within;
}

// Aims the bot's view at the enemy it has seen, else looks about. True: the trigger.
bool Gun(PPCContext& ctx, uint8_t* base, Bot& bot, const float at[3], float hull_yaw, Clock::time_point now, double dt, float reach = 160.0f, bool planes = false) {
  const uint32_t soldier = Load32(base, bot.player + 288);
  if (!soldier || !Readable(soldier, 0x140)) return false;
  const float eye[3] = {at[0], at[1] + 2.3f, at[2]};
  if (now - bot.perceived_at >= std::chrono::milliseconds(250)) Perceive(ctx, base, bot, soldier, eye, bot.yaw, bot.pitch, now, 1.3f, planes ? 3.0f : 1.1f, 3.5f);
  Gunner& s = gunners[bot.player];
  bool trigger = false;
  const Bot::Contact* c = PickTarget(bot, at, false);
  if (planes)  // the nearest plane before all else
    for (const Bot::Contact& k : bot.contacts)
      if (const Actor* p = k.spotted && k.visible ? ActorOf(k.player) : nullptr; p && p->kind == brain::Kind::kPlane)
        if (const Actor* o = c ? ActorOf(c->player) : nullptr; !o || o->kind != brain::Kind::kPlane || Dist2D(at, p->pos) < Dist2D(at, o->pos)) c = &k;
  const Actor* a = c ? ActorOf(c->player) : nullptr;
  if (a && a->kind != brain::Kind::kArmor) {
    const float d = std::hypot(Dist2D(at, a->pos), a->pos[1] - at[1]);
    if (c->player != bot.target) {
      bot.target = c->player;
      const float e = brain::AcquireError(rushing::For(bot, c->player), WrapAngle(YawTo(at, a->pos) - bot.yaw)), dir = Rand01() * 2 * kPi;
      bot.aim_err_yaw = e * std::cos(dir), bot.aim_err_pitch = e * 0.5f * std::sin(dir);
    } else {
      const float e = std::hypot(bot.aim_err_yaw, bot.aim_err_pitch);
      const float k = e > 1e-6f ? brain::SettleError(rushing::For(bot, c->player), e, float(dt), a->speed > 1.0f, true) / e : 1.0f;
      bot.aim_err_yaw *= k, bot.aim_err_pitch *= k;
    }
    const float lead = std::min(d / 500.0f, planes ? 1.5f : 0.5f);
    const float mid[3] = {a->pos[0] + a->vel[0] * lead, a->pos[1] + 1.0f + a->vel[1] * lead, a->pos[2] + a->vel[2] * lead};
    float from[3] = {eye[0], eye[1], eye[2]};  // where its shots begin: the muzzle, or its eye with a weapon of its own
    bf::reborn::Barrel barrel;
    const bool mounted = !Before() && BarrelOf(base, bot, barrel);
    if (mounted) std::copy(barrel.at, barrel.at + 3, from);
    if (mounted && !Sharp()) {
      const Actor* self = ActorOf(bot.player);
      const float moves = std::max(a->speed, self ? self->speed : 0.0f);
      Drift(s, rushing::For(bot, c->player).aim_floor * kGunDrift * (1.0f + std::min(moves / 8.0f, 1.0f)), now, dt);
    } else {
      s.drift[0] = s.drift[1] = 0;
    }
    float drift[2] = {s.drift[0], s.drift[1]};
    KeepOff(bot.aim_err_yaw, bot.aim_err_pitch, drift);
    bot.want_yaw = YawTo(from, mid) + bot.aim_err_yaw + drift[0], bot.want_pitch = PitchTo(from, mid) + bot.aim_err_pitch + drift[1];
    const float tol = std::atan2(a->kind == brain::Kind::kPlane ? 6.0f : a->vehicle ? 2.0f : 0.6f, std::max(d, 1.0f)) + 0.01f;
    // On it: the barrel itself, sideways and up and down (30 December 2026: the wish alone was asked, and only sideways, so a
    // gun fired while it still turned, or into the ground before a man on a hill). The bot's own error of aim stays in it.
    const float aim[3] = {from[0] - std::sin(bot.want_yaw) * std::cos(bot.want_pitch) * d, from[1] + std::sin(bot.want_pitch) * d, from[2] + std::cos(bot.want_yaw) * std::cos(bot.want_pitch) * d};
    const float off = Before() ? -1 : BarrelOff(base, bot, aim);
    const bool on_it = off >= 0 ? off < tol + 0.02f : std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < tol && (Before() || std::fabs(bot.want_pitch - bot.pitch) < tol);
    if (now >= c->react_at && d < reach && on_it && (Before() || c->visible) && now >= s.pause_until) {
      if (now >= s.burst_until && s.burst_until <= s.pause_until) s.burst_until = now + std::chrono::milliseconds(500 + int(Rand01() * 900));
      trigger = now < s.burst_until;
      if (!trigger) s.pause_until = now + std::chrono::milliseconds((Sharp() ? 250 : 400) + int(Rand01() * (Sharp() ? 450 : 700)));
    }
    if (trigger && mounted && a->kind == brain::Kind::kInfantry) {
      const float feet[3] = {mid[0], mid[1] - 1.0f, mid[2]};  // where it is when the shots get there
      HandTotals::Band& h = hand_totals.band[d < 25.0f ? 0 : d < 50.0f ? 1 : 2];
      h.fired_s += dt;
      h.barrel_s += OnBody(from, std::atan2(-barrel.to[0], barrel.to[2]), std::asin(std::clamp(barrel.to[1], -1.0f, 1.0f)), feet) ? dt : 0;
      h.with_s += OnBody(from, bot.want_yaw, bot.want_pitch, feet) ? dt : 0;
      h.without_s += OnBody(from, bot.want_yaw - drift[0], bot.want_pitch - drift[1], feet) ? dt : 0;
    }
  } else {
    bot.target = 0;
    // The strongest thing it only heard, or half saw; else a slow look round the way it goes.
    const Bot::Contact* heard = nullptr;
    for (const Bot::Contact& k : bot.contacts)
      if (k.awareness > 0.3f && (!heard || k.awareness > heard->awareness)) heard = &k;
    if (heard) bot.want_yaw = YawTo(at, heard->visible ? heard->seen_pos : heard->heard_pos), bot.want_pitch = 0;
    else {
      const float t = std::chrono::duration<float>(now.time_since_epoch() % std::chrono::hours(1)).count();
      bot.want_yaw = WrapAngle(hull_yaw + 1.3f * std::sin(0.35f * t + 2.0f * float(bot.index))), bot.want_pitch = 0;
    }
  }
  const float step = float(rushing::For(bot, bot.target).turn_rate * 0.8 * dt);
  bot.yaw = WrapAngle(bot.yaw + std::clamp(WrapAngle(bot.want_yaw - bot.yaw), -step, step));
  bot.pitch = std::clamp(bot.pitch + std::clamp(bot.want_pitch - bot.pitch, -step, step), -1.0f, 1.4f);
  if (trigger) bot.fired_at = now;
  return trigger;
}

// An enemy on foot close by whom it knows of, while its vehicle stands: it gets off and fights.
bool CloseCall(const Bot& bot, const float at[3], Clock::time_point now) {
  for (const Bot::Contact& c : bot.contacts)
    if (c.spotted && brain::Kind(c.kind) == brain::Kind::kInfantry && now - c.seen_at < std::chrono::seconds(2) && Dist2D(at, c.seen_pos) < 35.0f)
      return true;
  return false;
}

// The guns that stand on the ground and on the decks.
bool IsFixedGun(const std::string& name) {
  return name == "HMG" || name == "Bofors";
}

// ---- the anti aircraft gun
//
// Its shell flies 500 m a second and bursts by itself after 0.59 s (0.49 to 0.69), within 12 m of a plane before that. So it
// reaches about 295 m, and its burst 13 m more. The barrel goes from the horizon up to 65 degrees.
constexpr float kShellSpeed = 500.0f, kShellReach = 300.0f, kShellSees = 550.0f, kShellHighest = 1.12f;

// Where a shell fired now would meet this plane.
void ShellMeets(const float gun[3], const Actor& p, float out[3]) {
  std::copy(p.pos, p.pos + 3, out);
  for (int k = 0; k < 4; ++k) {
    const float t = std::hypot(Dist2D(gun, out), out[1] - gun[1]) / kShellSpeed;
    for (int i = 0; i < 3; ++i) out[i] = p.pos[i] + p.vel[i] * t;
  }
}
// How well it suits: the distance, or -1 for a plane that this gun cannot shoot. One that stands or lies is none.
float ShellSuits(const float gun[3], const Actor& p) {
  if (p.kind != brain::Kind::kPlane || p.speed < 15.0f) return -1;
  float meet[3];
  ShellMeets(gun, p, meet);
  const float flat = Dist2D(gun, meet), up = std::atan2(meet[1] - gun[1], std::max(flat, 0.1f)), d = std::hypot(flat, meet[1] - gun[1]);
  return d > kShellSees || up < 0.01f || up > kShellHighest ? -1 : d;
}
// Nothing solid stands between the gun and the plane. The ray begins before the shield and the barrel of the gun itself.
bool ShellClear(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float gun[3], const Actor& p) {
  return SightOf(ctx, base, soldier, gun, p, 5.0f, true) > 0;
}

struct GunTotals {
  int manned = 0;
  double manned_s = 0, firing_s = 0, reach_s = 0, clear_s = 0, on_s = 0;  // (the last three of the anti aircraft guns)
} gun_totals;

bool Shell(PPCContext& ctx, uint8_t* base, Bot& bot, Gunner& s, const float at[3], Clock::time_point now, double dt) {
  const uint32_t soldier = Load32(base, bot.player + 288);
  if (!soldier || !Readable(soldier, 0x140)) return false;
  const float gun[3] = {at[0], at[1] + 1.55f, at[2]};
  const int team = int(Load32(base, bot.player + 48));
  const Actor* p = s.plane ? ActorOf(s.plane) : nullptr;
  // Twice a second it looks which is the nearest that it sees. The one it has it keeps, unless another is much nearer.
  if (!p || ShellSuits(gun, *p) < 0 || now - s.looked >= std::chrono::milliseconds(400)) {
    s.looked = now;
    std::vector<std::pair<float, const Actor*>> near_by;
    for (const Actor& a : actors)
      if (Hostile(bot.player, team, a))
        if (const float d = ShellSuits(gun, a); d >= 0) near_by.push_back({&a == p ? d * 0.6f : d, &a});
    std::sort(near_by.begin(), near_by.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    const Actor* found = nullptr;
    for (size_t k = 0; k < near_by.size() && k < 3 && !found; ++k)
      if (ShellClear(ctx, base, soldier, gun, *near_by[k].second)) found = near_by[k].second;
    if (found) s.clear = now;
    if (found || now - s.clear > std::chrono::milliseconds(1500)) {
      if (found && found->player != s.plane) {  // a new one: the first guess is off, and gets better
        float meet[3];
        ShellMeets(gun, *found, meet);
        const float e = brain::AcquireError(rushing::For(bot, bot.target), WrapAngle(YawTo(gun, meet) - bot.yaw)), dir = Rand01() * 2 * kPi;
        bot.aim_err_yaw = e * std::cos(dir), bot.aim_err_pitch = e * 0.5f * std::sin(dir);
      }
      p = found, s.plane = found ? found->player : 0;
    }
  }
  bot.target = p ? p->player : 0;
  bool trigger = false;
  const float turn = float(rushing::For(bot, bot.target).turn_rate * 0.8 * dt);
  if (p) {
    s.useful = now;
    float meet[3];
    ShellMeets(gun, *p, meet);
    const float d = std::hypot(Dist2D(gun, meet), meet[1] - gun[1]), e = std::hypot(bot.aim_err_yaw, bot.aim_err_pitch);
    const float k = e > 1e-6f ? brain::SettleError(rushing::For(bot, bot.target), e, float(dt), true, true) / e : 1.0f;
    bot.aim_err_yaw *= k, bot.aim_err_pitch *= k;
    if (Sharp()) s.drift[0] = s.drift[1] = 0;
    else Drift(s, rushing::For(bot, bot.target).aim_floor * kShellDrift, now, dt);
    bot.want_yaw = YawTo(gun, meet) + bot.aim_err_yaw + s.drift[0], bot.want_pitch = PitchTo(gun, meet) + bot.aim_err_pitch + s.drift[1];
    // It fires while the barrel is on the place where it takes the shell to meet the plane, by less than the burst's own size, and
    // what it saw last was the open sky between them. (Its own aim, with the error in it: asked for the true place, it would
    // hold its fire through every error and send good shots alone.)
    const float flat = std::cos(bot.want_pitch) * d;
    const float aim[3] = {gun[0] - std::sin(bot.want_yaw) * flat, gun[1] + std::sin(bot.want_pitch) * d, gun[2] + std::cos(bot.want_yaw) * flat};
    const float off = BarrelOff(base, bot, Sharp() ? meet : aim);
    const bool in_reach = d < kShellReach, clear = now - s.clear < std::chrono::milliseconds(700), on = off >= 0 && off < std::atan2(9.0f, std::max(d, 20.0f));
    gun_totals.reach_s += in_reach ? dt : 0, gun_totals.clear_s += in_reach && clear ? dt : 0, gun_totals.on_s += in_reach && clear && on ? dt : 0;
    if (in_reach && clear && on && now >= s.pause_until) {
      if (now >= s.burst_until && s.burst_until <= s.pause_until) s.burst_until = now + std::chrono::milliseconds(1200 + int(Rand01() * 1400));
      trigger = now < s.burst_until;
      if (!trigger) s.pause_until = now + std::chrono::milliseconds((Sharp() ? 400 : 700) + int(Rand01() * (Sharp() ? 500 : 900)));
    }
    if (trigger) {
      const float with = std::hypot(bot.aim_err_yaw + s.drift[0], bot.aim_err_pitch + s.drift[1]) * d, without = std::hypot(bot.aim_err_yaw, bot.aim_err_pitch) * d;
      hand_totals.shell_s += dt, hand_totals.past_with += with * dt, hand_totals.past_without += without * dt;
      hand_totals.near_with_s += with < 6.0f ? dt : 0, hand_totals.near_without_s += without < 6.0f ? dt : 0;
    }
  } else {  // it looks about over the horizon
    const float t = std::chrono::duration<float>(now.time_since_epoch() % std::chrono::hours(1)).count();
    bot.want_yaw = WrapAngle(bot.yaw + 0.35f * std::sin(0.4f * t + 2.0f * float(bot.index)) * float(dt)), bot.want_pitch = 0.25f;
  }
  bot.yaw = WrapAngle(bot.yaw + std::clamp(WrapAngle(bot.want_yaw - bot.yaw), -turn, turn));
  bot.pitch = std::clamp(bot.pitch + std::clamp(bot.want_pitch - bot.pitch, -turn, turn), -0.05f, 1.2f);
  if (trigger) bot.fired_at = now;
  return trigger;
}

// Worth manning now: the anti aircraft gun with an enemy plane that it can see and nearly reach, the machine gun by a flag it
// holds with enemies about.
bool GunWanted(PPCContext& ctx, uint8_t* base, uint32_t soldier, const std::string& name, int team, const float at[3], bool at_flag) {
  if (name == "Bofors" && !Before()) {
    const float gun[3] = {at[0], at[1] + 1.55f, at[2]};
    for (const Actor& a : actors)
      if (a.team != team)
        if (const float d = ShellSuits(gun, a); d >= 0 && d < 450.0f && ShellClear(ctx, base, soldier, gun, a)) return true;
    return false;
  }
  for (const Actor& a : actors) {
    if (a.team == team) continue;
    const float d = Dist2D(a.pos, at);
    if (name == "Bofors" ? a.kind == brain::Kind::kPlane && a.speed > 15.0f && d < 600.0f : at_flag && a.kind == brain::Kind::kInfantry && d > 12.0f && d < 120.0f)
      return true;
  }
  return false;
}

// A bot at a fixed gun, every tick. It gets off when there has been nothing to shoot for a while, or somebody is at its throat.
void GunTick(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t gun, const std::string& name, Clock::time_point now, double dt) {
  float at[3] = {}, yaw = 0;
  if (!CachedPosition(ctx, base, gun, at)) return;
  Heading(ctx, base, gun, &yaw);
  Gunner& s = gunners[bot.player];
  if (s.gun != gun) s = {}, s.gun = gun, s.useful = now, bot.yaw = yaw, bot.pitch = 0, ++gun_totals.manned;
  const bool aa = name == "Bofors";
  float analog[8] = {};
  const bool fires = aa && !Before() ? Shell(ctx, base, bot, s, at, now, dt) : Gun(ctx, base, bot, at, yaw, now, dt, aa ? 700.0f : 140.0f, aa);
  analog[7] = fires ? 1.0f : 0.0f;
  if (bot.target) s.useful = now;
  const char* why = nullptr;
  if (!aa && rushing::On()) why = rushing::GunLeft(base, bot, at, std::chrono::duration<double>(now - s.useful).count());
  else if (now - s.useful > std::chrono::seconds(aa ? Before() ? 25 : 8 : 15)) why = "nothing to shoot at";
  for (const Bot::Contact& c : bot.contacts)
    if (c.spotted && brain::Kind(c.kind) == brain::Kind::kInfantry && c.visible && Dist2D(at, c.seen_pos) < (aa ? 35.0f : 9.0f)) why = "an enemy is close";
  if (const float hp = VehicleHealth(base, gun); hp >= 0.0f && hp < 0.35f) why = "it is nearly gone";
  if (why && now >= bot.next_press) {
    bot.press_until = now + std::chrono::milliseconds(250), bot.next_press = now + std::chrono::milliseconds(1500);
    bot.off_vehicle = gun, bot.off_until = now + std::chrono::seconds(40);
    REXLOG_INFO("BF bots: {} leaves the {}: {}", bot.name, name, why);
  }
  gun_totals.manned_s += dt, gun_totals.firing_s += fires ? dt : 0;
  bot.doing = "mans a gun";
  VehicleDrive(ctx, base, bot, dt, analog);
}
// BF_BOT_AUDIT=1: every shot of the anti aircraft guns, followed until its shell bursts.
struct ShellSeen {
  float at[3], to[3], nearest = 1e9f;
  double fired;
  int team;
};
std::vector<ShellSeen> shells;
struct ShellTotals {
  int shots = 0, in_reach = 0, in_sight = 0, no_plane = 0, close_by = 0, other = 0, aimed = 0, followed = 0;
  double plane_health = 0, plane_s = 0;
} shell_totals;
std::unordered_map<uint32_t, float> plane_health;
void WatchShells(uint8_t* base, Clock::time_point now) {
  static const bool begun = (bf::reborn::keep_barrels(), true);
  (void)begun;
  const double t = bf::reborn::guns_clock();
  static double last = t;
  const double el = std::min(t - last, 0.2);
  last = t;
  for (const bf::reborn::Barrel& b : bf::reborn::shots_since_last()) {
    if (b.rate < 100.0f || b.rate > 200.0f) { ++shell_totals.other; continue; }
    ShellSeen s{{b.at[0], b.at[1], b.at[2]}, {b.to[0], b.to[1], b.to[2]}};
    s.fired = b.fired, s.team = 0;
    float best = 6.0f;
    for (const Actor& a : actors)
      if (a.vehicle && a.kind != brain::Kind::kPlane)
        if (const float d = Dist2D(a.pos, b.at); d < best) best = d, s.team = a.team;
    ++shell_totals.shots;
    float nearest = 1e9f;
    for (const Actor& a : actors)
      if (a.kind == brain::Kind::kPlane && a.speed > 15.0f && a.team != s.team) nearest = std::min(nearest, std::hypot(Dist2D(a.pos, b.at), a.pos[1] - b.at[1]));
    ++(nearest < 320.0f ? shell_totals.in_reach : nearest < 700.0f ? shell_totals.in_sight : shell_totals.no_plane);
    shells.push_back(s);
  }
  if (static double looked = 0; t - looked > 1.0) {  // how many of the guns point where their bot aims
    looked = t;
    for (const Bot& o : g.bots) {
      const uint32_t v = Load32(base, o.player + 312);
      bf::reborn::Barrel b;
      if (!v || v == Load32(base, o.player + 288) || !o.target || IsPlane(VehicleName(base, v)) || !BarrelOf(base, o, b)) continue;
      ++shell_totals.aimed;
      if (std::fabs(WrapAngle(o.yaw - std::atan2(-b.to[0], b.to[2]))) < 0.1f && std::fabs(o.pitch - std::asin(std::clamp(b.to[1], -1.0f, 1.0f))) < 0.15f) ++shell_totals.followed;
    }
  }
  std::unordered_map<uint32_t, bool> near_shell;
  for (ShellSeen& s : shells) {
    const float way = float(t - s.fired) * 500.0f;
    for (const Actor& a : actors)
      if (a.kind == brain::Kind::kPlane && a.team != s.team) {
        const float d[3] = {s.at[0] + s.to[0] * way - a.pos[0], s.at[1] + s.to[1] * way - a.pos[1] - 1.0f, s.at[2] + s.to[2] * way - a.pos[2]};
        const float off = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        s.nearest = std::min(s.nearest, off);
        if (off < 30.0f) near_shell[a.vehicle] = true;
      }
  }
  std::erase_if(shells, [&](const ShellSeen& s) {
    if (t - s.fired < 0.7) return false;
    if (s.nearest < 16.0f) ++shell_totals.close_by;
    return true;
  });
  bool any = false;
  for (const Actor& a : actors)
    if (a.kind == brain::Kind::kPlane && a.speed > 15.0f) {
      any = true;
      const float h = VehicleHealth(base, a.vehicle);
      const auto was = plane_health.find(a.vehicle);
      if (was != plane_health.end() && h >= 0 && was->second > h && near_shell.count(a.vehicle)) shell_totals.plane_health += was->second - h;
      plane_health[a.vehicle] = h;
    }
  if (any) shell_totals.plane_s += el;
}
void GunLog() {
  const ShellTotals& t = shell_totals;
  REXLOG_INFO("BF bots watch: anti aircraft shots {}: {} with an enemy plane within 320 m, {} within 700 m, {} with none; {} shells came within 16 m of a plane and took {:.2f} planes' health; planes up for {:.0f} s; other guns' shots {}; the barrel was on the aim in {} of {} looks",
              t.shots, t.in_reach, t.in_sight, t.no_plane, t.close_by, t.plane_health, t.plane_s, t.other, t.followed, t.aimed);
  static const char* const kBands[3] = {"under 25 m", "25 to 50 m", "over 50 m"};
  for (int i = 0; i < 3; ++i)
    if (const HandTotals::Band& h = hand_totals.band[i]; h.fired_s > 0)
      REXLOG_INFO("BF bots watch: mounted guns at people, {}: fired {:.1f} s, on the body: barrel {:.0f}%, aim {:.0f}%, aim without the wandering {:.0f}%", kBands[i], h.fired_s,
                  100 * h.barrel_s / h.fired_s, 100 * h.with_s / h.fired_s, 100 * h.without_s / h.fired_s);
  if (const HandTotals& h = hand_totals; h.shell_s > 0)
    REXLOG_INFO("BF bots watch: anti aircraft guns fired {:.1f} s: past the plane by {:.1f} m, without the wandering {:.1f} m; within 6 m {:.0f}%, without {:.0f}%", h.shell_s,
                h.past_with / h.shell_s, h.past_without / h.shell_s, 100 * h.near_with_s / h.shell_s, 100 * h.near_without_s / h.shell_s);
  if (gun_totals.manned)
    REXLOG_INFO("BF bots watch: fixed guns manned {} times, {:.0f} s in all, firing {:.1f} s; an enemy plane in reach of the anti aircraft gun {:.1f} s, in sight {:.1f} s, the barrel on it {:.1f} s", gun_totals.manned, gun_totals.manned_s, gun_totals.firing_s,
                gun_totals.reach_s, gun_totals.clear_s, gun_totals.on_s);
}

}  // namespace fresh
