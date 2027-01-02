// Getting into a tank or a plane (docs/r2d/bots.md). A part of Reborn's bots.cpp, before its tick.
//
// Until now a bot was put into the driver's seat of a free tank from up to 20 m away and of a plane from 40 m, without a step.
// Now it picks one, walks there (Think does the walking, so it still sees and shoots on the way) and gets in within a player's
// reach. A player who is about to take it has the first go.
namespace boarding {

constexpr float kSeekTank = 45.0f, kSeekPlane = 60.0f, kSeekPlaneRaid = 160.0f;
constexpr float kSeekGun = 30.0f, kReachGun = 3.2f;
constexpr float kReachTank = 4.8f, kReachPlane = 5.5f, kReachUp = 3.5f;

bool FreeSeat(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t v, const float me[3], const float at[3], const std::vector<uint32_t>& listed) {
  const uint32_t side = Load32(base, bot.player + 48);
  if (SeatPlayer(base, v, 0) || EnemyAboard(base, v, side)) return false;
  if (const auto st = g.stranded.find(v); st != g.stranded.end() && Clock::now() < st->second) return false;  // it hangs fast
  if (const float hp = VehicleHealth(base, v); hp >= 0.0f && hp < 0.4f) return false;  // burning, or nearly
  for (uint32_t q : listed) {
    if (IsBot(q) || !Readable(q, 0x140) || Load32(base, q + 48) != side) continue;
    const uint32_t so = Load32(base, q + 288);
    float qp[3];
    if (so && Load32(base, q + 312) == so && CachedPosition(ctx, base, so, qp) && Dist2D(qp, at) < 10.0f && Dist2D(qp, at) < Dist2D(me, at) + 3.0f)
      return false;  // a player at its side
  }
  for (const Bot& o : g.bots)
    if (&o != &bot && o.mount == v) return false;  // another bot is on its way to it
  return true;
}

// True once it sits in it.
bool Board(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const std::vector<uint32_t>& listed, Clock::time_point now, bool boss_fight,
           bool air_raid) {
  float me[3] = {};
  if (boss_fight || !CachedPosition(ctx, base, soldier, me)) {
    bot.mount = 0;
    return false;
  }
  if (!bot.mount && now >= bot.next_ride && (air_raid || Rand01() < 0.25f || fresh::rushing::Quiet())) {
    int driving = 0, flying = 0, gunning = 0;
    for (const Bot& o : g.bots) {
      if (Load32(base, o.player + 48) != Load32(base, bot.player + 48)) continue;
      const uint32_t oc = Load32(base, o.player + 312), os = Load32(base, o.player + 288);
      const uint32_t in = oc && oc != os && Load32(base, o.player + 292) == 0 ? oc : o.mount;
      if (!in) continue;
      const std::string kind = VehicleName(base, in);
      ++(IsPlane(kind) ? flying : fresh::IsFixedGun(kind) ? gunning : driving);
    }
    const int tank_cap = Aggression(int(Load32(base, bot.player + 48))) >= 0.5f ? 3 : 2, plane_cap = air_raid ? 64 : 1;
    const int side = int(Load32(base, bot.player + 48)), gun_cap = air_raid ? 4 : 3;
    if (driving < tank_cap || flying < plane_cap || gunning < gun_cap) {
      std::vector<uint32_t> vs;
      {
        std::lock_guard lock(g.mutex);
        vs.assign(g.vehicles.begin(), g.vehicles.end());
      }
      float best = 1e9f;
      for (uint32_t v : vs) {
        const std::string kind = VehicleName(base, v);
        const bool tank = IsTank(kind), plane = IsPlane(kind);
        const bool gun = fresh::On(fresh::kGunner) && fresh::IsFixedGun(kind);
        if ((!tank || driving >= tank_cap) && (!plane || flying >= plane_cap) && (!gun || gunning >= gun_cap)) continue;
        if (v == bot.off_vehicle && now < bot.off_until) continue;
        float at[3];
        if (!CachedPosition(ctx, base, v, at) || std::fabs(at[1] - me[1]) > 12.0f) continue;
        const float d = Dist2D(at, me);
        if (d > (tank ? kSeekTank : gun ? fresh::rushing::On() ? fresh::rushing::GunReach() : kSeekGun : air_raid ? kSeekPlaneRaid : kSeekPlane) || d >= best) continue;
        if (gun && !(fresh::rushing::On() && kind == "HMG" ? fresh::rushing::GunWanted(ctx, base, bot, soldier, v, at) : fresh::GunWanted(ctx, base, soldier, kind, side, at, bot.was_at_flag))) continue;
        if (!FreeSeat(ctx, base, bot, v, me, at, listed)) continue;
        if (air_raid && !fresh::SameDeck(ctx, base, soldier, me, at)) continue;  // on the carrier next to its own
        if (plane && air_raid && !PlanesFirstOff() && PlaneForPlayers(v, int(Load32(base, bot.player + 48)), now)) continue;
        best = d, bot.mount = v;
      }
      if (bot.mount) {
        // On the Isle of Arran a landing craft lay nearer than the Corsair, and 34 of 39 men got into that on their way to the plane.
        if (sea::Apart() && !fresh::rushing::On() && IsPlane(VehicleName(base, bot.mount))) bot.boat = 0;
        bot.mount_until = now + std::chrono::milliseconds(8000 + int(best * 350.0f));
        REXLOG_INFO("BF bots: {} heads for the {} ({:.0f} m)", bot.name, VehicleName(base, bot.mount), best);
      }
    }
  }
  if (!bot.mount) return false;
  bool there = now < bot.mount_until;
  {
    std::lock_guard lock(g.mutex);
    there = there && g.vehicles.count(bot.mount);
  }
  float at[3] = {};
  there = there && CachedPosition(ctx, base, bot.mount, at) && FreeSeat(ctx, base, bot, bot.mount, me, at, listed);
  // A player who came into the game while it walked: the plane is kept for them after all.
  if (there && air_raid && IsPlane(VehicleName(base, bot.mount)) && !PlanesFirstOff() && PlaneForPlayers(bot.mount, int(Load32(base, bot.player + 48)), now)) there = false;
  if (!there) {
    REXLOG_INFO("BF bots: {} leaves the {} ({:.0f} m off)", bot.name, VehicleName(base, bot.mount), Dist2D(at, me));
    if (now >= bot.mount_until) bot.off_vehicle = bot.mount, bot.off_until = now + std::chrono::minutes(1);
    bot.mount = 0;
    return false;
  }
  const std::string kind = VehicleName(base, bot.mount);
  const bool plane = IsPlane(kind);
  const float d = Dist2D(at, me);
  if (d > (plane ? kReachPlane : fresh::IsFixedGun(kind) ? kReachGun : kReachTank) || std::fabs(at[1] - me[1]) > kReachUp) {
    bot.errand = true, bot.errand_vehicle = bot.mount, std::copy(at, at + 3, bot.errand_at);
    return false;
  }
  const uint32_t v = bot.mount;
  bot.mount = 0;
  bot.plane_flying = false, bot.plane_last_at = {};
  fresh::gunners.erase(bot.player), fresh::pilots.erase(bot.player);  // (nothing of the last time in the same seat)
  PPCContext call = ctx;
  call.r3.u64 = bot.player, call.r4.u64 = v, call.r5.u64 = 0;
  sub_82398B98(call, base);
  const bool seated = Load32(base, bot.player + 312) == v;
  REXLOG_INFO("BF bots: {} takes the {}'s driver's seat ({:.1f} m off): {}", bot.name, VehicleName(base, v), d, seated ? "seated" : "refused");
  if (!seated) bot.off_vehicle = v, bot.off_until = now + std::chrono::seconds(30);
  return seated;
}

}  // namespace boarding
