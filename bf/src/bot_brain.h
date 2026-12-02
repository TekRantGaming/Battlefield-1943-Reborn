// The bots' senses and choices that need no game memory (TekRantGaming, 29 Nov 2026: "bots must play by the same
// fundamental rules as human players. No wallhacks. No permanent enemy tracking. No omniscient awareness").
//
// bots.cpp reads the world (positions, the game's own ray test, kits, vehicles) and asks this header what a bot
// perceives and chooses; everything here is plain arithmetic, so it is tested without the game
// (bf/tests/bot_brain_tests.cpp: clang++ -std=c++20 -I bf/src bf/tests/bot_brain_tests.cpp -o bot_brain_tests).
//
// The model (the design and its reasons: docs/BOTS-AND-CUSTOM-MATCH.md, "Perception and combat (0.4.8.6)"):
//   - Sight: a cone of focused vision (Tuning::fov_h, fov_v_up/down) around where the bot's head points, a wider
//     peripheral band that notices only movement and gunfire, a view range, and nothing at all behind. A target in
//     the cone that the game's ray test can reach builds awareness over time (VisualRate): fast near the middle of the
//     view, close, moving or firing; slow at the edge, far or still. Spotted at awareness 1, then a reaction time
//     before the first shot (ReactionDelay).
//   - Hearing: gunfire, sprinting and walking within their ranges, and vehicles' engines, give a rough place (an error
//     that grows with the distance) and raise suspicion, never past kHearCap: a bot can turn to look, never shoot from
//     a sound.
//   - Under fire: an enemy firing with its aim on the bot tells it the rough way the shots came from (as the crack of
//     the rounds does a player), and it turns to look.
//   - Memory: the last place a target was seen is kept Tuning::memory seconds after it was last seen, for looking,
//     searching and grenades; it is never shot at.
//   - Aim: an error when the target is acquired that grows with how far the bot had to turn, settling at aim_settle a
//     second to a floor, more for a moving target or a moving bot; the turn rate is limited; a moving target's aim
//     lags behind it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace bf1943::botbrain {

constexpr float kPi = 3.14159265f;
constexpr float kHearCap = 0.75f;   // awareness a sound alone can give (spotted is 1)
constexpr float kCalloutCap = 0.6f;  // a team mate's callout

inline float Wrap(float a) { return std::remainder(a, 2 * kPi); }

// The bots' settings. ForDifficulty gives a level's; the server's cvars may override single values (bots.cpp).
struct Tuning {
  int level = 1;
  // Sight.
  float fov_h = 1.75f;            // the focused cone's full horizontal angle (radians; 100 degrees)
  float fov_peripheral = 2.62f;   // the full angle in which movement and gunfire are noticed (150 degrees)
  float fov_v_up = 0.85f;         // above the view direction (radians)
  float fov_v_down = 1.0f;        // below it
  float view_range = 110.0f;      // metres: the furthest a soldier on foot is noticed
  float vehicle_range = 230.0f;   // a vehicle (big, loud)
  float detect_time = 0.5f;       // seconds to spot a still soldier in the middle of the view at close range
  float detect_falloff = 40.0f;   // metres at which spotting takes twice as long
  float awareness_decay = 0.4f;   // awareness lost a second while out of sight
  // Reaction and aim.
  float reaction_min = 0.32f, reaction_max = 0.62f;  // seconds from spotted to the first shot
  float aim_error = 0.05f;        // radians: the error when a target is first acquired
  float aim_swing = 0.06f;        // more error per radian the bot had to turn to it
  float aim_settle = 2.0f;        // the error's settling rate a second
  float aim_floor = 0.008f;       // radians: the sway that never settles
  float turn_rate = 3.0f;         // radians a second
  float track_lag = 0.2f;         // seconds the aim lags behind a moving target
  // Memory and hearing.
  float memory = 9.0f;            // seconds a target's last seen place is kept
  float hear_gunfire = 70.0f;     // metres (a vehicle's gun: twice)
  float hear_sprint = 14.0f, hear_walk = 6.0f;
  float hear_vehicle = 60.0f;     // a moving vehicle's engine
  float hear_error = 0.15f;       // a heard place's error, as a share of the distance
  // Tactics.
  float aggression = 0.5f;        // 0 careful .. 1 reckless: pursuit, cover, retreat
  float cover_use = 0.65f;        // how readily a pressed bot goes to cover
  float engage_range = 1.0f;      // the preferred range's scale
  bool use_equipment = true;      // rocket launchers, rifle grenades, grenades, explosive packs
};

// Levels: 0 recruit, 1 regular (the default), 2 veteran, 3 elite. Higher levels notice and react sooner, aim and
// decide better, remember longer; the sight cone stays a soldier's (no level sees behind itself or through anything).
inline Tuning ForDifficulty(int level) {
  Tuning t;
  t.level = std::clamp(level, 0, 3);
  switch (t.level) {
    case 0:
      t.fov_h = 1.57f, t.view_range = 85.0f, t.vehicle_range = 180.0f, t.detect_time = 0.85f, t.detect_falloff = 30.0f;
      t.reaction_min = 0.55f, t.reaction_max = 0.95f, t.aim_error = 0.075f, t.aim_swing = 0.09f, t.aim_settle = 1.3f;
      t.aim_floor = 0.014f, t.turn_rate = 2.3f, t.track_lag = 0.32f, t.memory = 6.0f, t.hear_gunfire = 55.0f;
      t.aggression = 0.35f, t.cover_use = 0.4f;
      break;
    case 2:
      t.fov_h = 1.83f, t.view_range = 125.0f, t.vehicle_range = 260.0f, t.detect_time = 0.38f, t.detect_falloff = 50.0f;
      t.reaction_min = 0.24f, t.reaction_max = 0.46f, t.aim_error = 0.04f, t.aim_swing = 0.045f, t.aim_settle = 2.7f;
      t.aim_floor = 0.006f, t.turn_rate = 3.6f, t.track_lag = 0.14f, t.memory = 12.0f, t.hear_gunfire = 85.0f;
      t.aggression = 0.55f, t.cover_use = 0.8f;
      break;
    case 3:
      t.fov_h = 1.92f, t.view_range = 140.0f, t.vehicle_range = 280.0f, t.detect_time = 0.3f, t.detect_falloff = 60.0f;
      t.reaction_min = 0.19f, t.reaction_max = 0.36f, t.aim_error = 0.032f, t.aim_swing = 0.035f, t.aim_settle = 3.4f;
      t.aim_floor = 0.0045f, t.turn_rate = 4.2f, t.track_lag = 0.1f, t.memory = 15.0f, t.hear_gunfire = 100.0f;
      t.aggression = 0.6f, t.cover_use = 0.9f;
      break;
    default:
      break;
  }
  return t;
}

// What the bot can tell about a target it looks at (bots.cpp fills it from the game).
struct Cues {
  bool moving = false;      // over about 1 m/s
  bool sprinting = false;
  bool firing = false;      // its trigger held now
  bool vehicle = false;     // in or on a vehicle (the vehicle is what is seen)
  bool aiming_at_me = false;
  bool crouched = false;    // lower, harder to make out
};

// Where a target lies against the bot's view: the horizontal angle off its facing (absolute), and the vertical angle
// above (+) or below (-) its view's pitch.
struct Bearing {
  float off_h = 0, off_v = 0, dist = 0;
};
inline Bearing BearingTo(const float eye[3], float view_yaw, float view_pitch, const float target[3]) {
  // yaw: forward = (-sin yaw, 0, cos yaw), the bots' convention (bots.cpp YawTo).
  const float dx = target[0] - eye[0], dy = target[1] - eye[1], dz = target[2] - eye[2];
  const float flat = std::sqrt(dx * dx + dz * dz);
  Bearing b;
  b.dist = std::sqrt(flat * flat + dy * dy);
  b.off_h = std::fabs(Wrap(std::atan2(-dx, dz) - view_yaw));
  b.off_v = std::atan2(dy, std::max(flat, 0.01f)) - view_pitch;
  return b;
}

// In the focused cone (true), the peripheral band (only movement is noticed there), or out of sight.
enum class Zone { kNone, kPeripheral, kFocus };
inline Zone ViewZone(const Tuning& t, const Bearing& b, bool vehicle) {
  const float range = vehicle ? t.vehicle_range : t.view_range;
  if (b.dist > range) return Zone::kNone;
  if (b.off_v > t.fov_v_up || b.off_v < -t.fov_v_down) {
    // Right above or below: still noticed when very close (it stands on the bot, or the bot looks down at its feet).
    return b.dist < 2.5f ? Zone::kPeripheral : Zone::kNone;
  }
  if (b.off_h <= t.fov_h * 0.5f) return Zone::kFocus;
  if (b.off_h <= t.fov_peripheral * 0.5f) return Zone::kPeripheral;
  return Zone::kNone;
}

// Awareness gained a second for a target in sight (the caller has checked the line of sight). 0 out of sight.
inline float VisualRate(const Tuning& t, const Bearing& b, const Cues& c) {
  const Zone z = ViewZone(t, b, c.vehicle);
  if (z == Zone::kNone) return 0.0f;
  float angle = 1.0f;
  if (z == Zone::kFocus) {
    const float e = b.off_h / std::max(t.fov_h * 0.5f, 0.01f);
    angle = 1.0f - 0.55f * e * e;  // the edge of the cone: under half as fast
  } else {
    if (!c.moving && !c.firing && !c.vehicle && b.dist > 2.5f) return 0.0f;  // the corner of the eye sees movement only
    angle = 0.22f;
  }
  const float falloff = c.vehicle ? t.detect_falloff * 2.5f : t.detect_falloff;
  const float rel = b.dist / std::max(falloff, 1.0f);
  float cue = 1.0f;
  if (c.moving) cue *= 1.5f;
  if (c.sprinting) cue *= 1.3f;
  if (c.firing) cue *= 2.8f;
  if (c.vehicle) cue *= 2.0f;
  if (c.aiming_at_me) cue *= 1.2f;  // (a muzzle pointed this way draws the eye)
  if (c.crouched) cue *= 0.6f;
  if (b.dist < 4.0f) cue *= 3.0f;   // right in front of it
  return angle * cue / ((1.0f + rel * rel) * std::max(t.detect_time, 0.05f));
}

// A sound's place error (metres, a radius) and how much awareness it gives (never past kHearCap).
inline float HearError(const Tuning& t, float dist) { return 2.0f + t.hear_error * dist; }
inline float HearLevel(float dist, float range) {
  if (range <= 0 || dist >= range) return 0.0f;
  const float s = 1.0f - dist / range;
  return std::min(kHearCap, 0.25f + 0.6f * s);
}

// Seconds from spotted to the first shot. `surprise` 0 (the bot was already looking for it: heard, shot at, told) to
// 1 (it had no idea); `u` a random number 0..1.
inline float ReactionDelay(const Tuning& t, float surprise, float u) {
  const float base = t.reaction_min + (t.reaction_max - t.reaction_min) * std::clamp(u, 0.0f, 1.0f);
  return base * (0.65f + 0.55f * std::clamp(surprise, 0.0f, 1.0f));
}

// The aim error (radians) when a target is first acquired: the base, more the further the bot had to turn to it.
inline float AcquireError(const Tuning& t, float swing) { return t.aim_error + t.aim_swing * std::fabs(swing); }
// The error after `dt` seconds of tracking, never under the floor (more for a moving target or a moving bot).
inline float SettleError(const Tuning& t, float error, float dt, bool target_moving, bool self_moving) {
  float floor = t.aim_floor;
  // (29 Nov 2026, 62 bots: at 2.2 and 1.8 a strafing bot on a moving target swayed 0.032 rad, about 1 m at 30 m,
  // and hit almost nothing: 13 kills in 6 minutes against the old bots' 40.)
  if (target_moving) floor *= 1.6f;
  if (self_moving) floor *= 1.3f;
  const float e = error * std::exp(-t.aim_settle * dt);
  return std::max(e, floor);
}
// The sway that never settles (radians): the most a settled aim wanders from its point. Think adds a fresh random
// sway up to 1.4 times this each look, round a settling error that decays toward nothing (29 Nov 2026: with the error
// held at the floor itself every shot missed by exactly that much, about 0.7 m at 40 m on a moving target).
inline float SwayFloor(const Tuning& t, bool target_moving, bool self_moving) {
  float floor = t.aim_floor;
  if (target_moving) floor *= 1.6f;
  if (self_moving) floor *= 1.3f;
  return floor;
}
// Whether to pull the trigger: the aim within the target's size at that range (a soldier is about 0.5 m wide, a
// vehicle about 3 m), a little looser for automatic fire up close.
inline bool OnTarget(float aim_off, float dist, bool vehicle, bool automatic) {
  const float half = vehicle ? 1.6f : 0.35f;
  float tol = std::atan2(half, std::max(dist, 1.0f));
  if (automatic && dist < 25.0f) tol *= 1.6f;
  return std::fabs(aim_off) <= std::max(tol, 0.006f);
}

// What a target is (bots.cpp tells vehicles apart by name; see bots.cpp TargetKindOf).
enum class Kind : uint8_t { kInfantry, kLight, kArmor, kPlane };
inline const char* KindName(Kind k) {
  switch (k) {
    case Kind::kLight: return "a light vehicle";
    case Kind::kArmor: return "a tank";
    case Kind::kPlane: return "a plane";
    default: return "infantry";
  }
}

// A kit's weapons by slot (-1: none), from their names (bots.cpp WeaponsOf).
struct Kit {
  int primary = 0;
  bool sniper = false, automatic = false;  // the primary: a bolt-action rifle; a sub-machine gun or machine gun
  int pistol = -1, at = -1, gl = -1, grenade = -1, expack = -1, repair = -1;
};
inline bool CanHurtArmor(const Kit& k, const int left[4]) {
  return (k.at >= 0 && left[0] > 0) || (k.gl >= 0 && left[1] > 0) || (k.expack >= 0 && left[3] > 0);
}

// The weapon for a target (a slot, or -1: nothing the bot has can hurt it), and why (for the log).
// left: shots left this life by kind: 0 anti-tank, 1 rifle grenade, 2 grenade, 3 explosive pack.
// behind: the bot is out of the target vehicle's front arc. still: the target vehicle has not moved for a while.
struct Choice {
  int slot = 0;
  int kind = -1;  // -1 the gun in hand (primary or pistol), 0 anti-tank, 1 rifle grenade, 2 grenade, 3 explosive pack
  const char* why = "its gun";
};
inline Choice ChooseWeapon(const Kit& k, Kind target, float dist, const int left[4], bool behind, bool still,
                           bool in_cover_lost, bool use_equipment) {
  Choice c;
  c.slot = k.primary;
  if (target == Kind::kArmor) {
    if (use_equipment && k.expack >= 0 && left[3] > 0 && dist < 10.0f && (behind || still)) return {k.expack, 3, "explosive pack, close to a tank"};
    // (Run dmg5_guad24, 30 Nov 2026: the rockets that hit a tank came from 21 to 31 m; one at 125 m and rifle grenades
    // from 57 to 74 m all missed. A player rarely tries a tank past 90 m.)
    if (use_equipment && k.at >= 0 && left[0] > 0 && dist >= 8.0f && dist <= 90.0f) return {k.at, 0, "anti-tank weapon at a tank"};
    if (use_equipment && k.gl >= 0 && left[1] > 0 && dist >= 15.0f && dist <= 60.0f) return {k.gl, 1, "rifle grenade at a tank"};
    return {-1, -1, "nothing that hurts a tank"};
  }
  if (target == Kind::kLight) {
    if (use_equipment && k.at >= 0 && left[0] > 0 && dist >= 8.0f && dist <= 90.0f) return {k.at, 0, "anti-tank weapon at a vehicle"};
    if (use_equipment && k.gl >= 0 && left[1] > 0 && dist >= 15.0f && dist <= 70.0f) return {k.gl, 1, "rifle grenade at a vehicle"};
    return c;  // a jeep's or a boat's crew is open to rifle fire
  }
  if (target == Kind::kPlane) {
    if (use_equipment && k.at >= 0 && left[0] > 0 && dist <= 110.0f) return {k.at, 0, "anti-tank weapon at a low plane"};
    return {-1, -1, "a plane out of reach"};
  }
  // Infantry.
  if (use_equipment && in_cover_lost && k.grenade >= 0 && left[2] > 0 && dist >= 8.0f && dist <= 26.0f)
    return {k.grenade, 2, "grenade at an enemy behind cover"};
  if (use_equipment && k.gl >= 0 && left[1] > 0 && dist >= 40.0f && dist <= 130.0f && still)
    return {k.gl, 1, "rifle grenade at a still enemy far off"};
  if (k.sniper && k.pistol >= 0 && dist < 12.0f) return {k.pistol, -1, "pistol, too close for its rifle"};
  return c;
}

// How a fight looks to the bot, and what it does about it.
enum class Plan : uint8_t { kFight, kCover, kRetreat, kAvoid };
inline const char* PlanName(Plan p) {
  switch (p) {
    case Plan::kCover: return "cover";
    case Plan::kRetreat: return "retreat";
    case Plan::kAvoid: return "avoid";
    default: return "fight";
  }
}
struct Situation {
  Kind target = Kind::kInfantry;
  bool can_hurt = true;      // ChooseWeapon found something
  float dist = 0;
  int enemies = 0;           // spotted enemies within 50 m
  int friends = 0;           // its side's soldiers within 30 m
  float under_fire = 0;      // 0..1: how much fire comes its way (fades)
  bool armor_sees_me = false;  // a tank whose front arc holds the bot, within its gun's reach
  bool exposed_long = false; // fought in the open for a while without a kill
  bool defending = false;    // at its own side's flag
};
inline Plan ChoosePlan(const Tuning& t, const Situation& s, float u) {
  if (s.target == Kind::kArmor && !s.can_hurt) return s.dist < 70.0f || s.armor_sees_me ? Plan::kAvoid : Plan::kFight;
  if (s.target == Kind::kPlane && !s.can_hurt) return Plan::kFight;  // (ignored: the caller goes on with its flag)
  if (s.target == Kind::kArmor && s.dist < 12.0f && s.armor_sees_me) return Plan::kRetreat;  // too close in front of it
  // Outnumbered with nobody beside it: back to its side, more readily the more careful it is.
  const int odds = s.enemies - s.friends;
  if (odds >= 2 && !s.defending && u < 0.9f - 0.5f * t.aggression) return Plan::kRetreat;
  if (odds >= 3 && u < 0.55f - 0.3f * t.aggression) return Plan::kRetreat;
  // Pressed (fire coming in, a long exchange, a tank's gun): cover, as often as its settings say.
  const float press = std::max(s.under_fire, s.exposed_long ? 0.6f : 0.0f) + (s.target == Kind::kArmor ? 0.5f : 0.0f);
  if (press > 0.45f && u < t.cover_use) return Plan::kCover;
  return Plan::kFight;
}

// Whether to go after a target lost from sight (to its last seen place) rather than hold and watch that place.
inline bool Pursue(const Tuning& t, float lost_for, float dist, int enemies_known, bool defending, float u) {
  if (lost_for > t.memory || dist > 45.0f || enemies_known > 1 || defending) return false;
  return u < 0.25f + 0.6f * t.aggression - dist / 120.0f;
}

// ---- Classes (bots2-0486, 1 Dec 2026) ----------------------------------------------------------------------------
// TekRantGaming, 1 Dec 2026: "make sure that they're actually varied in what class they're selecting when they spawn
// in", and his pick of the quotas: at least one Scout for every five bots of a side, no class above 45% of a side's
// bots, squads preferring the classes they lack, the rest by the human players' picks. Before, each bot drew its class
// from the players' picks alone, with nothing to balance a side (run obs_guad30: 14 of the US side's 26 spawns were
// Infantry, the bazooka class). The pattern is RCBot2's (a weight per class, times 0.6 for each squad mate already in
// it) with TFBot's rosters (a minimum and a maximum per class).
// Classes in the level's kit order: 0 Infantry (Support: SMG, bazooka), 1 Rifleman (Assault: rifle, rifle grenade),
// 2 Scout (Specialist: sniper rifle, pistol, explosive pack).
constexpr int kInfantry = 0, kRifleman = 1, kScout = 2;
struct ClassCounts {
  int n[3] = {0, 0, 0};
  int total() const { return n[0] + n[1] + n[2]; }
};
// The class for a bot's next life. side: the other bots of its side by class (not the bot itself), squad: its squad
// mates (bots and humans) by class, human_w: the players' picks as weights (each at least a little above 0), u: a
// random number in [0, 1).
inline int ChooseClass(const ClassCounts& side, const ClassCounts& squad, const double human_w[3], float u) {
  const int bots = side.total() + 1;  // with this one
  // At least one Scout for every five bots: short of that, a Scout.
  if (side.n[kScout] < bots / 5) return kScout;
  // No class above 45% of the side's bots (always room for one of each on a small side).
  const int cap = std::max(1, int(std::floor(0.45 * bots)));
  double w[3], total = 0;
  for (int k = 0; k < 3; ++k) {
    w[k] = std::max(human_w[k], 0.05);
    if (side.n[k] + 1 > cap) w[k] = 0;
    for (int m = 0; m < squad.n[k]; ++m) w[k] *= 0.6;
    total += w[k];
  }
  if (total <= 0) {  // (every class at its cap: the one the side has fewest of)
    int best = 0;
    for (int k = 1; k < 3; ++k)
      if (side.n[k] < side.n[best]) best = k;
    return best;
  }
  double r = double(u) * total;
  for (int k = 0; k < 3; ++k)
    if ((r -= w[k]) < 0) return k;
  return w[2] > 0 ? 2 : w[1] > 0 ? 1 : 0;
}

// ---- Grenades (bots2-0486) --------------------------------------------------------------------------------------
// TekRantGaming, 1 Dec 2026: "I don't want the bots to constantly throw grenades, as that would be annoying, I think it
// would be nice to have that behaviour in there where they can throw grenades", and his pick: occasional, one per bot
// every 30 to 45 s at most, at most two a side in any 10 s, at good targets only. Before, one rule threw them (an enemy
// lost behind cover 8 to 26 m off, under 3 s ago), and half the bots that took a grenade never threw it (their aim did
// not settle in the 3 s, run obs_guad30: 28 taken, 12 thrown). The scoring follows YaPB's CheckGrenadesThrow (a
// distance window, never with a team mate near the target, never at an enemy just seen up close) and the utility
// pattern of Game AI Pro 3 ch. 13 (considerations multiplied, a cool-down that holds it near zero).
struct GrenadeTarget {
  float dist = 0;           // metres from the bot to where it would land
  int enemies_near = 0;     // spotted enemies within 4 m of that place (the target counted)
  int friends_near = 0;     // the bot's side within 6 m of that place
  bool lost_behind_cover = false;  // the target went out of sight there under 5 s ago
  bool still = false;       // the target has hardly moved for 3 s (dug in, a sniper)
  bool in_flag_area = false;  // the target is in a flag's capture area the bot's side wants to hold or take
  bool visible = false;     // the target is in sight now
  bool arc_clear = true;    // the throw's arc is clear (two rays)
};
constexpr float kGrenadeMin = 9.0f, kGrenadeMax = 30.0f;  // metres: under 9 the bot would be in its own blast
inline float GrenadeScore(const GrenadeTarget& g) {
  if (g.dist < kGrenadeMin || g.dist > kGrenadeMax || g.friends_near > 0 || !g.arc_clear) return 0;
  // Something worth a grenade: a group, a dug-in enemy, one in a flag's area, or one just gone behind cover.
  float worth = 0;
  if (g.enemies_near >= 2) worth = std::max(worth, 0.55f + 0.15f * float(std::min(g.enemies_near, 4) - 2));
  if (g.lost_behind_cover) worth = std::max(worth, 0.6f);
  if (g.still && !g.visible) worth = std::max(worth, 0.55f);  // a still enemy in sight is a target for the gun
  if (g.in_flag_area) worth = std::max(worth, g.visible ? 0.5f : 0.6f);
  if (g.still && g.in_flag_area) worth += 0.15f;
  // The range: best at 14 to 24 m, fading toward the window's ends.
  const float range = g.dist < 14.0f ? 0.6f + 0.4f * (g.dist - kGrenadeMin) / (14.0f - kGrenadeMin)
                      : g.dist > 24.0f ? 1.0f - 0.4f * (g.dist - 24.0f) / (kGrenadeMax - 24.0f)
                                       : 1.0f;
  return std::clamp(worth * range, 0.0f, 1.0f);
}
constexpr float kGrenadeThrowScore = 0.45f;   // at or over this: thrown (when the cool-downs allow)
constexpr float kGrenadeCooldownMin = 30.0f, kGrenadeCooldownMax = 45.0f;  // seconds a bot waits between throws
constexpr int kGrenadesPerSide = 2;           // at most this many a side ...
constexpr float kGrenadeSideWindow = 10.0f;   // ... in this many seconds
// The bot's own wait after a throw (u: a random number in [0, 1)).
inline float GrenadeCooldown(float u) { return kGrenadeCooldownMin + (kGrenadeCooldownMax - kGrenadeCooldownMin) * u; }
// Whether the side may throw now: its throws' times (seconds, any clock).
inline bool SideMayThrow(const float* times, int count, float now) {
  int recent = 0;
  for (int i = 0; i < count; ++i)
    if (now - times[i] < kGrenadeSideWindow) ++recent;
  return recent < kGrenadesPerSide;
}
// The aim a throw needs (radians): a grenade lands in a few metres' circle, so a rifle's tolerance is far too tight
// (half the bots that took a grenade before never threw it): 2.5 m at the target's distance, at least 0.05 rad.
inline float GrenadeAimTolerance(float dist) { return std::max(0.05f, std::atan2(2.5f, std::max(dist, 1.0f))); }

// ---- Ground steps (bots2-0486) ----------------------------------------------------------------------------------
// The grid's step between two 2 m cells (bots.cpp Step). Before, any rise up to 1.4 m was a step (1.4 m over 2 m is a
// 35 degree hillside, which is why it was that high), so a ray that landed on a sandbag wall's or a fence's top made
// that obstacle a "step" the soldier could not climb (study bot-research-0486, cause D: 31 of 139 pinned bots blocked
// low, clear at 1.5 m). Now the ground half way between the two cells tells a slope from a ledge: on a slope it lies
// near the middle of the two heights; at a ledge it is level with one end. A ledge is a step only up to what a soldier
// climbs (kClimb).
constexpr float kClimb = 0.55f;      // metres a soldier steps up without a jump
constexpr float kMaxRise = 1.4f;     // the most a 2 m step may rise on a slope (35 degrees; diagonals x1.3)
// ya, yb: the two cells' ground (from a to b); ymid: the ground half way (NAN: none found there); diagonal: a diagonal
// step. Only a climb is tested: a soldier drops down any ledge within the limit (run p1_guad30, 1 Dec 2026: with the
// test both ways, bots that had hopped onto a 0.9 m ledge at Guadalcanal's Japanese pier found every way down closed
// and stayed there all match).
inline bool StepWalkable(float ya, float yb, float ymid, bool diagonal) {
  const float up = yb - ya;
  if (std::fabs(up) > (diagonal ? kMaxRise * 1.3f : kMaxRise)) return false;
  if (up <= kClimb) return true;  // level, a small step up, or a drop
  if (!std::isfinite(ymid)) return false;  // (no ground half way: a gap, or something over it)
  const float dev = std::fabs(ymid - 0.5f * (ya + yb));
  return dev <= 0.25f * up + 0.05f;
}

// ---- Getting unstuck (bots2-0486) -------------------------------------------------------------------------------
// TekRantGaming, 1 Dec 2026: "still quite often found bots stuck in certain locations or just standing still as if
// they'd given up". They had: a pinned bot (under 3 m in 20 s) gave its flag up and, still pinned 25 s on, stopped
// pushing for 20 s (30 such lines in a 62-bot match). Now every stage moves (the escalation of YaPB, Valve's NextBot,
// Unvanquished and Red Eclipse: probe, back off, re-plan, give the goal up, never stand still).
enum class Unstick : uint8_t {
  kSideStep,   // a side step (and a jump every second time), as a player wriggles past a corner
  kBackOff,    // 2 to 3 m straight back from what holds it, then a new way
  kReplan,     // the steps in front closed and a new way planned
  kBacktrack,  // back along its own trail 10 to 15 m (where it last walked freely), then a new way
  kNewGoal,    // its flag given up for 2 minutes, and the trail walk again
};
inline const char* UnstickName(Unstick u) {
  switch (u) {
    case Unstick::kBackOff: return "backs off";
    case Unstick::kReplan: return "plans a new way";
    case Unstick::kBacktrack: return "walks back along its trail";
    case Unstick::kNewGoal: return "gives its flag up and walks back";
    default: return "side steps";
  }
}
// The stage for a bot stuck `stucks` times in a row (each a 2 s check without progress) and `pinned_s` seconds without
// coming 3 m (its pin timer).
inline Unstick UnstickStage(int stucks, float pinned_s) {
  if (pinned_s >= 20.0f) return Unstick::kNewGoal;
  if (pinned_s >= 12.0f) return Unstick::kBacktrack;
  if (stucks >= 4) return Unstick::kReplan;
  if (stucks >= 2) return Unstick::kBackOff;
  return Unstick::kSideStep;
}

// Walking back along its trail: can a soldier go from a trail point to the one before it, `rise` metres up over `dist`
// metres across? Not when it is over 1.5 m up and steeper than 45 degrees: the bot came that way by falling (a ledge,
// a slope it slid down), and its trail climbs a wall. (2 Dec 2026, f19_guadalcanal_mesh: a bot slid off a ledge into
// a pocket behind the Japanese base's fence and walked back at the ledge 3 m above it, every target on its trail up
// there, for six minutes; the mesh's floor was 0.4 m away.)
inline bool TrailClimbable(float rise, float dist) { return rise <= 1.5f || rise <= dist; }

// Following a mesh route's leg from (ax, az) to (bx, bz), standing at (px, pz): drifted `off` metres or more off the
// leg's line, it aims back at the line `ahead` metres past the point nearest it (no further than b), written to
// (*ox, *oz), and true; on the line (or a leg under 1 m), false: it aims at b as before. (2 Dec 2026,
// f21_guadalcanal_mesh: bots crossing the Japanese base's steep hillside at a slant slid 2.7 m downhill off their
// leg, aiming at its end all the while, and dropped 2 m off the mesh into the pocket below; 52 of 65 drops off the
// mesh were on mesh routes.)
inline bool LegPursuit(float ax, float az, float bx, float bz, float px, float pz, float off, float ahead, float* ox,
                       float* oz) {
  const float dx = bx - ax, dz = bz - az;
  const float len = std::sqrt(dx * dx + dz * dz);
  if (len < 1.0f) return false;
  const float ux = dx / len, uz = dz / len;
  const float t = (px - ax) * ux + (pz - az) * uz;                // along the leg
  const float side = std::fabs((px - ax) * uz - (pz - az) * ux);  // off its line
  if (side < off) return false;
  const float at = std::clamp(t + ahead, 0.0f, len);
  *ox = ax + ux * at, *oz = az + uz * at;
  return true;
}

}  // namespace bf1943::botbrain
