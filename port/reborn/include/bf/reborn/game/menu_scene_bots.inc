// The main menu's scene, on its own server (docs/r2d/main-menu.md): one soldier stands on the beach and the others fly a
// loop past it, all of one side. Nobody thinks, nobody fights. A part of Reborn's bots.cpp, in its nameless namespace, before
// the bots' tick.
namespace menu_scene {

bool On() {
  static const bool on = REXCVAR_GET(server) && REXCVAR_GET(bf_menu_scene);
  return on;
}

// Where the soldier stands and what he looks at.
constexpr float kMark[3] = {bf::reborn::menu_scene::kSoldier[0], bf::reborn::menu_scene::kSoldier[1], bf::reborn::menu_scene::kSoldier[2]};
constexpr float kFaces[3] = {bf::reborn::menu_scene::kFaces[0], bf::reborn::menu_scene::kFaces[1], bf::reborn::menu_scene::kFaces[2]};

// The loop, closed, 3 km long: out of the picture's left edge over the beach toward the sun, then back far off over the sea.
const camera_path::Spline& Loop() {
  static const camera_path::Spline loop = [] {
    camera_path::Spline s;
    s.Build({{-150, 268, 372}, {120, 252, 330}, {400, 250, 440}, {640, 268, 570}, {760, 292, 760}, {660, 308, 960}, {400, 310, 1010},
             {90, 300, 880}, {-170, 285, 620}});
    return s;
  }();
  return loop;
}

// The place on the loop nearest to `at`.
float Along(const float at[3]) {
  const camera_path::Spline& loop = Loop();
  float best = 1e12f, s = 0;
  for (size_t i = 0; i < loop.at.size(); i += 8) {
    const float dx = loop.at[i].x - at[0], dz = loop.at[i].z - at[2], d = dx * dx + dz * dz;
    if (d < best) best = d, s = loop.dist[i];
  }
  return s;
}

struct Pilot {
  uint32_t player = 0;
  bool flies = false;
  float along = 0;
};
Pilot pilots[8];
Clock::time_point told{};

std::chrono::seconds LogEvery() {
#if defined(BF_DEV_TOOLS)
  static const bool often = std::getenv("BF_BOT_FLIGHT") != nullptr;
  if (often) return std::chrono::seconds(1);
#endif
  return std::chrono::seconds(60);
}

// Its place in the row: the second flies beside the first and a little behind, the third half the loop away, and so on.
struct Place {
  float behind, aside, up;
};
Place PlaceOf(int index) {
  const int pair = (index - 1) / 2;
  const bool wing = (index - 1) % 2 != 0;
  // The second pair keeps further out over the sea.
  return {float(pair) * Loop().Length() * 0.5f + (wing ? 38.0f : 0.0f), (wing ? 26.0f : 0.0f) - float(pair) * 120.0f,
          (wing ? 7.0f : 0.0f) + float(pair) * 22.0f};
}

void Fly(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t plane, uint32_t soldier, Clock::time_point now, double dt) {
  float at[3] = {}, hdg = 0;
  if (bot.index >= int(std::size(pilots)) || !Position(ctx, base, plane, at) || !Heading(ctx, base, plane, &hdg)) return;
  PPCContext mc = ctx;
  mc.r3.u64 = plane;
  sub_822A7BB0(mc, base);
  const uint32_t m = mc.r3.u32;
  if (!Readable(m, 64)) return;
  const float nose = LoadF(base, m + 36), bank = std::asin(std::clamp(LoadF(base, m + 4), -1.0f, 1.0f));
  if (bot.plane_last_at == Clock::time_point{}) {
    std::copy(at, at + 3, bot.plane_last);
    bot.plane_last_at = now, bot.plane_start_y = at[1];
  } else if (const double el = std::chrono::duration<double>(now - bot.plane_last_at).count(); el > 0.2) {
    const float d[3] = {at[0] - bot.plane_last[0], at[1] - bot.plane_last[1], at[2] - bot.plane_last[2]};
    bot.plane_speed = float(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / el);
    std::copy(at, at + 3, bot.plane_last);
    bot.plane_last_at = now;
  }
  float ground = at[1] - 400.0f;
  {
    const float from[3] = {at[0], at[1] - 2.0f, at[2]}, to[3] = {at[0], at[1] - 400.0f, at[2]};
    float f = 1.0f;
    if (Ray(ctx, base, soldier, from, to, &f) && f < 1.0f) ground = at[1] - 2.0f - 398.0f * f;
  }
  ground = std::max(ground, bf::reborn::menu_scene::kSea);
  const float height = at[1] - ground;
  Pilot& me = pilots[bot.index];
  me.player = bot.player, me.flies = bot.plane_flying, me.along = Along(at);
  const camera_path::Spline& loop = Loop();
  const float length = loop.Length();
  const Place place = PlaceOf(bot.index);
  float analog[8] = {};
  analog[0] = 1.0f;
  float want = hdg, nose_want = nose;
  if (!bot.plane_flying) {
    nose_want = bot.plane_speed > 25.0f ? 0.25f : nose;
    if (height > 30.0f && bot.plane_speed > 25.0f) bot.plane_flying = true;
  } else {
    // A point ahead on the loop, to the side for the one that flies beside another.
    const camera_path::V3 p = loop.At(me.along + 110.0f), q = loop.At(me.along + 130.0f);
    const camera_path::V3 dir = camera_path::Norm({q.x - p.x, 0, q.z - p.z});
    const float target[3] = {p.x + dir.z * place.aside, p.y + place.up, p.z - dir.x * place.aside};
    want = YawTo(at, target);
    nose_want = std::clamp((target[1] - at[1]) / 110.0f, -0.25f, 0.3f);
    // Its place behind the first one, by the throttle.
    if (bot.index > 1 && pilots[1].flies) {
      float gap = std::fmod(pilots[1].along - place.behind - me.along + 3.0f * length, length);
      if (gap > length * 0.5f) gap -= length;
      analog[0] = std::clamp(0.8f + gap * 0.012f, 0.35f, 1.0f);
    } else {
      analog[0] = 0.8f;
    }
    if (bot.plane_speed < 36.0f) analog[0] = 1.0f;  // no slower: it would fall
  }
  const float err = WrapAngle(want - hdg);
  // Off the deck it climbs before it turns, and near the water it keeps its wings level.
  const float most = std::clamp((height - 18.0f) / 40.0f, 0.0f, 1.0f) * 0.95f;
  const float bank_want = bot.plane_flying ? std::clamp(err * 1.5f, -most, most) : 0.0f;
  if (bot.plane_flying && height < 28.0f) nose_want = std::max(nose_want, 0.25f);
  analog[6] = std::clamp((bank_want - bank) * 2.0f, -1.0f, 1.0f);
  analog[5] = std::clamp(-(nose_want - nose) * 3.0f - std::fabs(bank) * 0.3f, -1.0f, 1.0f);
  analog[4] = bot.plane_flying ? std::clamp(err * 0.5f, -0.5f, 0.5f) : 0.0f;
  bot.yaw = hdg, bot.pitch = std::asin(std::clamp(nose, -1.0f, 1.0f));
  if (now >= bot.next_log) {
    bot.next_log = now + LogEvery();
    REXLOG_INFO("BF menu scene: {} at {:.0f} {:.0f} {:.0f}, {:.0f} m up, {:.0f} m/s, {:.0f} of {:.0f} m along, heading {:.2f} nose {:.2f} "
                "bank {:.2f}",
                bot.name, at[0], at[1], at[2], height, bot.plane_speed, me.along, length, hdg, nose, bank);
  }
  VehicleDrive(ctx, base, bot, dt, analog);
}

// The soldier, spawned on his mark as the benchmark's are (AssaultSpawn).
void SpawnOnMark(PPCContext& ctx, uint8_t* base, Bot& bot) {
  bot.kit_choice = std::clamp<int>(REXCVAR_GET(bf_menu_scene_kit), 0, 2);  // the player's own class
  if (!ChooseKit(ctx, base, bot) || !Load32(base, bot.player + 500)) return;
  const uint32_t point = SpawnFor(base, bot.team, bot.spawn_tries++);
  const uint32_t xf = point ? TransformAt(ctx, base, point) : 0;
  if (!xf || !Readable(point + 184, 40)) return;
  uint32_t was[16];
  for (int i = 0; i < 16; ++i) was[i] = Load32(base, xf + 4 * i);
  const uint32_t queue_end = Load32(base, point + 208);
  const float yaw = YawTo(kMark, kFaces), c = std::cos(yaw), sn = std::sin(yaw);
  const float m[16] = {c, 0, sn, 0, 0, 1, 0, 0, -sn, 0, c, 0, kMark[0], kMark[1], kMark[2], 1};
  for (int i = 0; i < 16; ++i) StoreF(base, xf + 4 * i, m[i]);
  Store32(base, point + 208, Load32(base, point + 192));
  PPCContext call = ctx;
  call.r3.u64 = point, call.r4.u64 = bot.player, call.r5.u64 = 1, call.r6.u64 = 1, call.r7.u64 = 0;
  sub_8236B688(call, base);
  Store32(base, point + 208, queue_end);
  for (int i = 0; i < 16; ++i) Store32(base, xf + 4 * i, was[i]);
  const uint32_t spawned = Load32(base, bot.player + 288);
  float p[3] = {};
  if (spawned) Position(ctx, base, spawned, p);
  REXLOG_INFO("BF menu scene: the soldier {} at {:.2f} {:.2f} {:.2f}", spawned ? "stands" : "was refused", p[0], p[1], p[2]);
  if (spawned) bot.yaw = bot.want_yaw = yaw, bot.pitch = bot.want_pitch = 0, bot.spawn_tries = 0;
}

void SpawnPilot(PPCContext& ctx, uint8_t* base, Bot& bot) {
  if (!ChooseKit(ctx, base, bot) || !Load32(base, bot.player + 500)) return;
  const uint32_t point = SpawnFor(base, bot.team, bot.spawn_tries++);
  if (!point) return;
  PPCContext call = ctx;
  call.r3.u64 = point, call.r4.u64 = bot.player, call.r5.u64 = 1, call.r6.u64 = 1, call.r7.u64 = 0;
  sub_8236B688(call, base);
}

// A free plane of its side, wherever it stands.
void TakePlane(PPCContext& ctx, uint8_t* base, Bot& bot) {
  std::vector<uint32_t> all;
  {
    std::lock_guard lock(g.mutex);
    all.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (uint32_t v : all) {
    float at[3];
    if (const std::string name = VehicleName(base, v); name != (bot.index <= 2 ? "Corsair" : "Zero") || SeatPlayer(base, v, 0) || !Position(ctx, base, v, at)) continue;
    if (const float hp = VehicleHealth(base, v); hp >= 0.0f && hp < 0.6f) continue;
    bot.plane_flying = false, bot.plane_last_at = {};
    PPCContext call = ctx;
    call.r3.u64 = bot.player, call.r4.u64 = v, call.r5.u64 = 0;
    sub_82398B98(call, base);
    const bool seated = Load32(base, bot.player + 312) == v;
    REXLOG_INFO("BF menu scene: {} and the plane at {:.0f} {:.0f} {:.0f}: {}", bot.name, at[0], at[1], at[2], seated ? "seated" : "refused");
    if (seated) return;
  }
}

// A bot's whole tick.
void Tick(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, Clock::time_point now, double dt) {
  if (!soldier) {
    if (bot.last_soldier) bot.died = now;
    bot.last_soldier = 0;
    if (now - bot.died < std::chrono::seconds(2)) return;
    bot.died = now;
    bot.index == 0 ? SpawnOnMark(ctx, base, bot) : SpawnPilot(ctx, base, bot);
    return;
  }
  if (soldier != bot.last_soldier) bot.last_soldier = soldier, bot.life_at = now, bot.next_ride = now + std::chrono::milliseconds(500);
  const uint32_t controls = Load32(base, bot.player + 312);
  if (controls && controls != soldier) return Fly(ctx, base, bot, controls, soldier, now, dt);
  bot.forward = bot.strafe = 0.0f, bot.fire = bot.sprint = bot.ads = false;
  if (bot.index == 0) {
    // On their feet after the drop to the sand: the menu may come.
    static bool said = false;
    if (!said && now - bot.life_at > std::chrono::milliseconds(1300))
      said = true, std::ofstream(std::filesystem::path(std::string(REXCVAR_GET(bf_menu_scene_stands)))) << "stands\n";
    // The player, who looks out of the picture; now and then his eyes go a little to one side.
    const double t = std::chrono::duration<double>(now.time_since_epoch()).count();
    const float yaw = YawTo(kMark, kFaces) + 0.07f * float(std::sin(t * 0.21)) + 0.04f * float(std::sin(t * 0.083 + 1.0));
    bot.yaw = bot.want_yaw = yaw, bot.pitch = bot.want_pitch = 0.03f * float(std::sin(t * 0.13));
  } else if (now >= bot.next_ride) {
    bot.next_ride = now + std::chrono::seconds(2);
    TakePlane(ctx, base, bot);
  }
  Drive(ctx, base, bot, soldier, dt);
}

}  // namespace menu_scene
