// The bots' flying (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, before its own pilot (PlaneTick),
// which stays for the Christmas raid and as the way back (BF_BOTS_OLD=fly).
//
// The old pilot held a heading by its bank and its nose apart: a wide, slow turn, and the guns fired with the nose up to 8
// degrees off. On the event's server (19 to 26 December 2026) four planes were lost against the sea and the ships for each
// one shot down. This one flies as a person does: it rolls until its target lies over the canopy and pulls, looks where it
// will be in three seconds and climbs in time, leads its shots, and shakes off who is behind it.
//
// What the stick does (Reborn's own runs plane1, plane2): 0 throttle, 4 rudder, +1 to the left, 5 pitch, +1 the nose down, 6
// roll, +1 to the left, 7 the guns.
namespace fresh {

struct Pilot {
  uint32_t plane = 0, prey = 0;
  Clock::time_point prey_until{}, away_until{}, break_until{}, next_look{}, next_log{};
  Clock::time_point tailed{}, trail_look{};
  float side = 1.0f;      // which way it breaks and circles
  float reach = 0;        // how far from the flags it goes: past the edge of the battle its pilot dies
  float ground = -1e9f, ahead = -1e9f;  // the ground under it, and where it will be in 3 seconds
  bool ground_known = false;
};
std::unordered_map<uint32_t, Pilot> pilots;
struct FlyTotals {
  double fly = 0, on_prey = 0, firing = 0;
  int takeoffs = 0, breaks = 0, saves = 0;
} fly_totals;

float Dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

void FlyTick(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t plane, uint32_t soldier, Clock::time_point now, double dt) {
  float at[3] = {}, hdg = 0;
  if (!Position(ctx, base, plane, at) || !Heading(ctx, base, plane, &hdg)) return;
  PPCContext mc = ctx;
  mc.r3.u64 = plane;
  sub_822A7BB0(mc, base);
  const uint32_t m = mc.r3.u32;
  if (!Readable(m, 64)) return;
  float right[3], up[3], fwd[3];
  for (int i = 0; i < 3; ++i) right[i] = LoadF(base, m + 4 * i), up[i] = LoadF(base, m + 16 + 4 * i), fwd[i] = LoadF(base, m + 32 + 4 * i);
  Pilot& p = pilots[bot.player];
  if (p.plane != plane) p = {}, p.plane = plane, p.side = Rand01() < 0.5f ? -1.0f : 1.0f;
  if (bot.plane_last_at == Clock::time_point{}) {
    std::copy(at, at + 3, bot.plane_last), bot.plane_last_at = now, bot.plane_start_y = at[1], bot.plane_speed = 0;
    ++fly_totals.takeoffs;
  } else if (const double el = std::chrono::duration<double>(now - bot.plane_last_at).count(); el > 0.2) {
    const float d[3] = {at[0] - bot.plane_last[0], at[1] - bot.plane_last[1], at[2] - bot.plane_last[2]};
    bot.plane_speed = float(std::sqrt(Dot3(d, d)) / el);
    std::copy(at, at + 3, bot.plane_last), bot.plane_last_at = now;
  }
  const float speed = std::max(bot.plane_speed, 5.0f);
  const int team = int(Load32(base, bot.player + 48));
  // Five times a second: what lies under it and on its way.
  if (now >= p.next_look) {
    p.next_look = now + std::chrono::milliseconds(200);
    const auto below = [&](const float from[3], float* y) {
      const float to[3] = {from[0], from[1] - 500.0f, from[2]};
      float f = 1.0f;
      if (!Ray(ctx, base, soldier, from, to, &f) || f >= 1.0f) return false;
      *y = from[1] - 500.0f * f;
      return true;
    };
    const float sea = nav.water > -1e8f ? nav.water : -1e9f;
    const float under[3] = {at[0], at[1] - 3.0f, at[2]};
    p.ground = sea, p.ahead = sea;
    float y = 0;
    p.ground_known = below(under, &y) || sea > -1e8f;
    if (below(under, &y)) p.ground = std::max(sea, y);
    p.ahead = p.ground;
    for (const float s : {1.5f, 3.0f}) {
      const float there[3] = {at[0] + fwd[0] * speed * s, at[1] + std::max(0.0f, fwd[1] * speed * s) + 60.0f, at[2] + fwd[2] * speed * s};
      if (below(there, &y)) p.ahead = std::max(p.ahead, y);
    }
  }
  const float height = p.ground_known ? at[1] - p.ground : std::max(0.0f, at[1] - bot.plane_start_y);
  if (now - bot.perceived_at >= std::chrono::milliseconds(250))
    Perceive(ctx, base, bot, soldier, at, hdg, std::asin(std::clamp(fwd[1], -1.0f, 1.0f)) - 0.1f, now, 2.0f, g.sit_out ? 3.5f : 2.5f, 6.0f);

  // Where it wants to be when nothing calls: over the nearest flag its side does not hold (on Coral Sea the middle of the
  // sky), going round it.
  int flag = -1;
  float flag_d = 1e9f, top = -1e9f;
  // (The last pass takes any: in Capture the Flag on Guadalcanal none can be taken, and the plane flew straight off the map.)
  for (int pass = 0; pass < 3 && flag < 0; ++pass)
    for (size_t i = 0; i < g.flags.size(); ++i) {
      top = std::max(top, g.flags[i].pos[1]);
      if ((pass < 2 && !g.flags[i].takeable) || (!pass && !g.sit_out && FlagOwner(base, g.flags[i]) == team)) continue;
      if (const float d = Dist2D(at, g.flags[i].pos); d < flag_d) flag_d = d, flag = int(i);
    }
  // In Rush: over the station that is fought for. It flies over it, some way on, turns hard and comes back, for as long as it flies.
  float fight[3] = {};
  const bool rush = !g.sit_out && rushing::PlanePlace(team, fight);
  if (rush) flag = -1, flag_d = Dist2D(at, fight), top = fight[1];
  float aim[3] = {at[0] + fwd[0] * 300.0f, at[1], at[2] + fwd[2] * 300.0f};
  const float cruise = g.sit_out && flag >= 0 ? std::max(g.flags[size_t(flag)].pos[1] + 30.0f, p.ground + 120.0f) : (top > -1e8f ? top : at[1]) + 110.0f;
  if (flag >= 0) {
    const float* f = g.flags[size_t(flag)].pos;
    const float ring = g.sit_out ? 110.0f : 180.0f;
    const float a = YawTo(f, at) + p.side * (flag_d < ring * 2.5f ? 0.9f : 0.0f);
    aim[0] = f[0] - std::sin(a) * ring, aim[2] = f[2] + std::cos(a) * ring;
  }
  if (rush) aim[0] = fight[0], aim[2] = fight[2];
  aim[1] = cruise + 15.0f * std::sin(0.3f * float(bot.index));
  const float* middle = rush ? fight : flag >= 0 ? g.flags[size_t(flag)].pos : nullptr;
  // (A turn back takes ten seconds and 400 m. The carriers of Coral Sea lie 1100 m out, the edge some 1500 m.)
  if (middle && p.reach <= 0) p.reach = std::clamp(0.9f * Dist2D(at, middle), 600.0f, 980.0f);
  const float soon_at[3] = {at[0] + fwd[0] * speed * 2.0f, at[1], at[2] + fwd[2] * speed * 2.0f};
  const bool strayed = middle && bot.plane_flying && std::max(Dist2D(at, middle), Dist2D(soon_at, middle)) > p.reach;

  // Its prey: a plane it has seen, the one in front and near first; it stays on one for a while. Else, over land, an enemy on the
  // ground near the flag.
  const char* what = "flag";
  const Actor* prey = nullptr;
  bool air = false;
  float best = 1e9f;
  if (bot.plane_flying)
    for (const Bot::Contact& c : bot.contacts) {
      if (!c.spotted || now < c.react_at || (!c.visible && now - c.seen_at > std::chrono::seconds(3))) continue;
      const Actor* a = ActorOf(c.player);
      if (!a || a->team == team || strayed || (middle && Dist2D(a->pos, middle) > p.reach - 60.0f)) continue;
      const bool plane_there = a->kind == brain::Kind::kPlane && a->speed > 15.0f;
      const float d[3] = {a->pos[0] - at[0], a->pos[1] - at[1], a->pos[2] - at[2]};
      const float dist = std::max(std::sqrt(Dot3(d, d)), 1.0f);
      if (plane_there ? dist > 800.0f : dist > 420.0f) continue;
      if (!plane_there && (a->kind == brain::Kind::kPlane || (!c.visible) || (middle && Dist2D(a->pos, middle) > 140.0f && !a->firing)))
        continue;
      const float off = std::acos(std::clamp(Dot3(d, fwd) / dist, -1.0f, 1.0f));
      float score = dist * (1.0f + 0.8f * off) * (plane_there ? 1.0f : 2.0f);
      if (rush) score *= rushing::Attacks(team) ? plane_there ? 1.3f : Dist2D(a->pos, fight) < 60.0f ? 0.5f : 0.8f : plane_there ? 0.8f : 0.9f;
      if (c.player == p.prey && now < p.prey_until) score *= 0.5f;
      if (score < best) best = score, prey = a, air = plane_there;
    }
  if (prey) {
    if (prey->player != p.prey) p.prey = prey->player, p.prey_until = now + std::chrono::seconds(12);
  } else {
    p.prey = 0;
  }
  float range = 1e9f;
  if (prey) {
    const float d[3] = {prey->pos[0] - at[0], prey->pos[1] - at[1], prey->pos[2] - at[2]};
    range = std::sqrt(Dot3(d, d));
    const float lead = air ? std::min(range / 320.0f, 1.6f) : std::min(range / 500.0f, 0.6f);
    for (int i = 0; i < 3; ++i) aim[i] = prey->pos[i] + prey->vel[i] * lead;
    aim[1] += air ? 0.5f : 0.8f;
    what = air ? "enemy plane" : "enemy";
  }

  // In Rush: round first, at the height it has, and down on him once he lies before the nose. (It rolled and dived from its turn, had to
  // pull up, and was 700 m off before it pointed back.)
  if (rush && !air)
    if (const float x = aim[0] - at[0], z = aim[2] - at[2]; x * fwd[0] + z * fwd[2] < 0.55f * std::hypot(x, z) * std::hypot(fwd[0], fwd[2])) aim[1] = std::max(aim[1], std::min(at[1] + 12.0f, cruise + 25.0f));
  float to[3] = {aim[0] - at[0], aim[1] - at[1], aim[2] - at[2]};
  float len = std::max(std::sqrt(Dot3(to, to)), 1.0f);
  const float off = std::acos(std::clamp(Dot3(to, fwd) / len, -1.0f, 1.0f));
  // Too near to turn onto it: out first, then round. And from a dive on the ground: up in time.
  if (prey && now >= p.away_until && ((range < 160.0f && off > 1.1f) || (air && range < 35.0f) || (!air && (range < 110.0f || height < 45.0f))))
    p.away_until = now + std::chrono::milliseconds(air ? 2200 : rush ? 1600 : 3500);
  if (rush && !prey && now >= p.away_until && flag_d < 70.0f) p.away_until = now + std::chrono::milliseconds(1000);  // (over it: on, and round)
  // Someone behind it who points at it: noticed after a moment, at once when they fire. Then a hard turn, up or down.
  if (bot.plane_flying && now >= p.trail_look) {
    p.trail_look = now + std::chrono::milliseconds(200);
    bool tail = false, fired = false;
    for (const Actor& a : actors) {
      if (a.team == team || a.kind != brain::Kind::kPlane || a.speed < 15.0f) continue;
      const float b[3] = {at[0] - a.pos[0], at[1] - a.pos[1], at[2] - a.pos[2]};
      const float d = std::max(std::sqrt(Dot3(b, b)), 1.0f);
      if (d > 330.0f || Dot3(b, fwd) < 0.3f * d || Dot3(b, a.vel) < 0.96f * d * a.speed) continue;
      tail = true, fired = fired || a.firing;
    }
    if (!tail) p.tailed = {};
    else if (p.tailed == Clock::time_point{}) p.tailed = now;
    const auto wait = std::chrono::milliseconds(int(1000.0f * (fired ? rushing::For(bot).reaction_max : 3.2f - 0.7f * float(rushing::For(bot).level))));
    if (tail && now - p.tailed > wait && now >= p.break_until + std::chrono::milliseconds(1500) && !(prey && off < 0.25f && range < 250.0f))
      p.break_until = now + std::chrono::milliseconds(2200 + int(Rand01() * 1400)), p.side = Rand01() < 0.5f ? -1.0f : 1.0f, p.tailed = {}, ++fly_totals.breaks;
  }
  if (strayed) {
    what = "turns back to the battle, flag";
  } else if (now < p.break_until) {
    what = "breaks away";
    for (int i = 0; i < 3; ++i) to[i] = fwd[i] * 0.35f + right[i] * p.side;
    to[1] = height > 140.0f && p.side > 0 ? -0.35f : 0.35f;
  } else if (now < p.away_until) {
    what = "goes out";
    to[0] = fwd[0], to[2] = fwd[2], to[1] = air ? 0.12f : rush ? height > 70.0f ? 0.1f : 0.3f : 0.35f;
  }
  len = std::max(std::sqrt(Dot3(to, to)), 0.01f);
  for (float& v : to) v /= len;

  float analog[8] = {};
  analog[0] = 1.0f;
  const float bank = std::asin(std::clamp(right[1], -1.0f, 1.0f));  // + the right wing up: banked to the left
  bool save = false;
  if (!bot.plane_flying) {
    // The run: straight on, the wings level, the nose up once it is fast enough.
    analog[6] = std::clamp(-bank * 2.0f, -1.0f, 1.0f);
    analog[5] = bot.plane_speed > 25.0f ? std::clamp(-(0.25f - fwd[1]) * 3.0f, -1.0f, 1.0f) : 0.0f;
    if ((height > 25.0f || at[1] - bot.plane_start_y > 20.0f) && bot.plane_speed > 25.0f) bot.plane_flying = true;
  } else {
    // The ground and the sea: the height it has in 2.5 seconds, and what stands on its way.
    const float floor = std::max(p.ground, p.ahead) + 28.0f + 80.0f * std::max(0.0f, -fwd[1] - 0.15f);
    const float soon = at[1] + fwd[1] * speed * (fwd[1] < -0.3f ? 3.0f : 2.2f);
    save = soon < floor;
    if (save) {
      ++fly_totals.saves;
      what = "pulls up";
      analog[6] = std::clamp(-bank * 2.5f, -1.0f, 1.0f);
      if (up[1] > 0.2f) analog[5] = -1.0f;
      else analog[6] = right[1] >= 0 ? -1.0f : 1.0f;  // on its back: round first
    } else {
      const float x = Dot3(to, right), y = Dot3(to, up), z = Dot3(to, fwd);
      const float angle = std::acos(std::clamp(z, -1.0f, 1.0f));
      if (angle > 0.16f) {
        // Rolls until the target lies over the canopy, and pulls. (Nothing calls for more than a level turn while it cruises.)
        float turn = std::atan2(x, y);  // + the target to the right of straight up
        if (!prey && (strayed || (rush && now >= p.away_until) ? angle < 0.6f : now >= p.break_until)) {
          const float want_bank = std::clamp(std::atan2(-(to[0] * right[0] + to[2] * right[2]), std::max(0.05f, z)) * 1.6f, -0.9f, 0.9f);
          turn = bank - want_bank;
          analog[6] = std::clamp(-turn * 2.0f, -1.0f, 1.0f);
          analog[5] = std::clamp(-(to[1] - fwd[1]) * 2.5f - std::fabs(bank) * 0.45f, -1.0f, 1.0f);
        } else {
          analog[6] = std::clamp(-turn * 1.6f, -1.0f, 1.0f);
          analog[5] = std::fabs(turn) < 0.9f ? -std::clamp(angle * 2.2f, 0.0f, 1.0f) : -0.15f;
        }
        analog[4] = std::clamp(-x * 0.8f, -0.6f, 0.6f);
      } else {
        // Nearly there: the nose laid on it with the stick and the rudder, the wings held as they are.
        analog[5] = std::clamp(-y * 9.0f, -1.0f, 1.0f);
        analog[4] = std::clamp(-x * 7.0f, -1.0f, 1.0f);
        analog[6] = std::clamp(-x * 6.0f - (prey ? 0.0f : bank) * 1.2f, -1.0f, 1.0f);
      }
      if (prey && now >= p.away_until && now >= p.break_until) {
        const float reach = air ? 380.0f : 330.0f;
        const float tol = std::atan2(air ? 7.0f : 4.0f, range) + 0.012f;
        if (range < reach && angle < tol) analog[7] = 1.0f;
      }
    }
  }
  if (bot.plane_flying) fly_totals.fly += dt, fly_totals.on_prey += prey ? dt : 0, fly_totals.firing += analog[7] > 0 ? dt : 0;
  if (now >= p.next_log && (REXCVAR_GET(bf_bots_log_detail) || AuditOn())) {
    p.next_log = now + std::chrono::seconds(2);
    REXLOG_INFO("BF bots: {} flies at {:.0f} {:.0f} {:.0f} ({:.0f} m up, {:.0f} m/s), heading {:.2f} nose {:.2f} bank {:.2f}, {} {:.0f} m{}", bot.name,
                at[0], at[1], at[2], height, bot.plane_speed, hdg, fwd[1], bank, what, prey ? range : flag_d, analog[7] > 0 ? ", firing" : "");
  }
  bot.yaw = hdg, bot.pitch = std::asin(std::clamp(fwd[1], -1.0f, 1.0f));
  VehicleDrive(ctx, base, bot, dt, analog);
}

void FlyLog() {
  const FlyTotals& t = fly_totals;
  if (t.takeoffs)
    REXLOG_INFO("BF bots watch: {} planes taken, {:.0f} s in the air, {:.0f}% of it after an enemy, {:.1f}% firing; {} broke away, {:.1f} s pulled up", t.takeoffs,
                t.fly, t.fly > 0 ? 100 * t.on_prey / t.fly : 0.0, t.fly > 0 ? 100 * t.firing / t.fly : 0.0, t.breaks, t.saves / 60.0);
}

}  // namespace fresh
