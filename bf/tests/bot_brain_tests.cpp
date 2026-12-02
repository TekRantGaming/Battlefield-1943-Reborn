// The bots' senses and choices (bot_brain.h): what a bot may see, hear and do, checked without the game.
// Build (no game, no SDK): clang++ -std=c++20 -I bf/src bf/tests/bot_brain_tests.cpp -o bot_brain_tests
#include "bot_brain.h"

#include <cstdio>

using namespace bf1943::botbrain;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}
// A target `dist` metres off at `deg` degrees to the bot's side (0 straight ahead), at eye height.
Bearing At(float dist, float deg, float up_deg = 0) {
  Bearing b;
  b.dist = dist, b.off_h = std::fabs(deg) * kPi / 180, b.off_v = up_deg * kPi / 180;
  return b;
}
}  // namespace

int main() {
  for (int level = 0; level <= 3; ++level) {
    const Tuning t = ForDifficulty(level);
    Cues still, moving, firing;
    moving.moving = true;
    firing.firing = true;
    // Behind: nothing at all, whatever it does (no level sees behind itself).
    Check(VisualRate(t, At(5, 180), firing) == 0, "behind, firing, 5 m: not seen");
    Check(VisualRate(t, At(20, 120), moving) == 0, "120 degrees off, moving: not seen");
    Check(ViewZone(t, At(30, 179), false) == Zone::kNone, "behind is no zone");
    // The cone's edge: the corner of the eye sees movement, never a still soldier.
    Check(VisualRate(t, At(20, 70), still) == 0, "70 degrees off, still: not seen");
    Check(VisualRate(t, At(20, 70), moving) > 0, "70 degrees off, moving: noticed");
    // In front: seen, sooner up close, sooner moving or firing.
    const float near_rate = VisualRate(t, At(10, 0), still), far_rate = VisualRate(t, At(80, 0), still);
    Check(near_rate > 0 && far_rate > 0 && near_rate > far_rate * 2, "nearer is spotted sooner");
    Check(VisualRate(t, At(40, 0), firing) > VisualRate(t, At(40, 0), still) * 2, "gunfire draws the eye");
    Check(VisualRate(t, At(40, 0), still) > VisualRate(t, At(40, 40), still), "the middle of the view is quicker");
    // Out of range: a soldier past the view range is not seen; a vehicle further.
    Check(VisualRate(t, At(t.view_range + 5, 0), firing) == 0, "past the view range: not seen");
    Cues tank;
    tank.vehicle = true;
    Check(VisualRate(t, At(t.view_range + 5, 0), tank) > 0, "a vehicle past a soldier's range: seen");
    // Vertical: straight overhead (far) is out of the cone.
    Check(VisualRate(t, At(40, 0, 80), moving) == 0, "80 degrees up: not seen");
    // Spotting takes time: never a full spot within a quarter second at 30 m standing still in the middle.
    Check(VisualRate(t, At(30, 0), still) * 0.25f < 1.0f, "no spot in one look at 30 m");
    // Reaction: never instant; a surprise is slower than an expected enemy.
    Check(ReactionDelay(t, 1.0f, 0.0f) >= 0.15f, "a reaction of 0.15 s at the least");
    Check(ReactionDelay(t, 1.0f, 0.5f) > ReactionDelay(t, 0.0f, 0.5f), "surprise is slower");
    // Aim: the error settles but never under its floor; a moving target keeps it higher.
    float e = AcquireError(t, 1.5f);
    Check(e > t.aim_error, "turning far adds to the first error");
    for (int i = 0; i < 40; ++i) e = SettleError(t, e, 0.25f, false, false);
    Check(e >= t.aim_floor * 0.999f, "never under the floor");
    Check(SettleError(t, 0.0f, 0.25f, true, false) > SettleError(t, 0.0f, 0.25f, false, false), "a moving target's sway");
    // The sway: bigger on a moving target or while moving, never more than about 1 m at 40 m for a regular bot.
    Check(SwayFloor(t, true, true) > SwayFloor(t, false, false), "moving sways more");
    Check(level == 0 || SwayFloor(t, true, true) * 1.4f * 40.0f < 1.2f, "regular and up: the sway at 40 m under 1.2 m");
    // Hearing gives suspicion only.
    Check(HearLevel(1.0f, 70.0f) <= kHearCap && HearLevel(1.0f, 70.0f) < 1.0f, "a sound never spots");
    Check(HearLevel(80.0f, 70.0f) == 0, "out of earshot");
  }
  // Difficulty: higher levels notice and react sooner and aim better, the cone stays a soldier's.
  for (int level = 0; level < 3; ++level) {
    const Tuning a = ForDifficulty(level), b = ForDifficulty(level + 1);
    Check(b.detect_time < a.detect_time && b.reaction_min < a.reaction_min && b.aim_error < a.aim_error,
          "each level sooner and steadier");
    Check(b.fov_h < kPi * 0.75f, "no level's cone passes 135 degrees");
  }
  // Weapons.
  Kit support;  // Thompson, grenade, bazooka, wrench
  support.automatic = true, support.grenade = 1, support.at = 2, support.repair = 3;
  Kit assault;  // Garand, grenade, rifle grenade, bayonet
  assault.grenade = 1, assault.gl = 2;
  Kit specialist;  // Springfield, explosive pack, pistol, knife
  specialist.sniper = true, specialist.expack = 1, specialist.pistol = 2;
  const int full[4] = {5, 6, 3, 2}, none[4] = {0, 0, 0, 0};
  Check(ChooseWeapon(support, Kind::kArmor, 60, full, false, false, false, true).kind == 0, "a tank: the bazooka");
  Check(ChooseWeapon(assault, Kind::kArmor, 60, full, false, false, false, true).kind == 1, "a tank: the rifle grenade");
  Check(ChooseWeapon(specialist, Kind::kArmor, 60, full, false, false, false, true).slot < 0,
        "a tank far off: the specialist has nothing that hurts it");
  Check(ChooseWeapon(specialist, Kind::kArmor, 6, full, true, false, false, true).kind == 3,
        "a tank close, from behind: the explosive pack");
  Check(ChooseWeapon(support, Kind::kArmor, 60, none, false, false, false, true).slot < 0, "no rockets left: nothing");
  Check(ChooseWeapon(support, Kind::kArmor, 60, full, false, false, false, false).slot < 0, "equipment off: nothing");
  Check(ChooseWeapon(support, Kind::kInfantry, 30, full, false, false, false, true).slot == 0, "a soldier: the gun");
  Check(ChooseWeapon(specialist, Kind::kInfantry, 8, full, false, false, false, true).slot == 2, "close: the pistol");
  Check(ChooseWeapon(assault, Kind::kInfantry, 15, full, false, false, true, true).kind == 2,
        "lost behind cover close by: a grenade");
  // Plans.
  const Tuning t = ForDifficulty(1);
  Situation tank;
  tank.target = Kind::kArmor, tank.can_hurt = false, tank.dist = 40, tank.armor_sees_me = true;
  Check(ChoosePlan(t, tank, 0.5f) == Plan::kAvoid, "a tank it cannot hurt, near: out of its way");
  Situation fight;
  fight.dist = 30;
  Check(ChoosePlan(t, fight, 0.5f) == Plan::kFight, "one soldier, nothing coming its way: fight");
  Situation pressed = fight;
  pressed.under_fire = 0.9f;
  Check(ChoosePlan(t, pressed, 0.1f) == Plan::kCover, "under fire: cover");
  Situation outnumbered = fight;
  outnumbered.enemies = 3, outnumbered.friends = 0;
  Check(ChoosePlan(t, outnumbered, 0.2f) == Plan::kRetreat, "three on one: back");
  Check(!Pursue(t, 2.0f, 30.0f, 3, false, 0.0f), "no chase into several enemies");
  Check(!Pursue(t, t.memory + 1, 10.0f, 1, false, 0.0f), "no chase after the memory is gone");

  // Classes (bots2-0486): quotas per side, squads mixed, players' picks for the rest.
  {
    const double players[3] = {112, 128, 41};  // the shipped style.txt's picks
    ClassCounts none, side;
    side.n[kInfantry] = 2, side.n[kRifleman] = 2;  // four bots, no Scout: the fifth must be one
    Check(ChooseClass(side, none, players, 0.0f) == kScout, "five bots, no Scout: a Scout");
    ClassCounts heavy;
    heavy.n[kInfantry] = 4, heavy.n[kRifleman] = 3, heavy.n[kScout] = 2;  // the tenth: Infantry is at its cap (4 of 10)
    for (float u = 0; u < 1; u += 0.05f) Check(ChooseClass(heavy, none, players, u) != kInfantry, "no class above 45%");
    // Over many draws on a large side, none above 45% and Scouts at least one in five.
    ClassCounts big;
    unsigned seed = 12345;
    auto rnd = [&] { seed = seed * 1103515245u + 12345u; return float((seed >> 8) & 0xFFFF) / 65536.0f; };
    for (int b = 0; b < 30; ++b) ++big.n[ChooseClass(big, none, players, rnd())];
    Check(big.n[kScout] >= 30 / 5, "30 bots: at least 6 Scouts");
    for (int k = 0; k < 3; ++k) Check(big.n[k] <= int(0.45 * 30) + 1, "30 bots: no class above 45%");
    // A squad that has two Infantry already leans away from a third.
    ClassCounts sq;
    sq.n[kInfantry] = 2;
    ClassCounts mid;
    mid.n[kInfantry] = 3, mid.n[kRifleman] = 3, mid.n[kScout] = 2;
    int inf = 0, inf_free = 0;
    for (int i = 0; i < 400; ++i) inf += ChooseClass(mid, sq, players, rnd()) == kInfantry;
    for (int i = 0; i < 400; ++i) inf_free += ChooseClass(mid, none, players, rnd()) == kInfantry;
    Check(inf < inf_free, "squad with two Infantry: fewer Infantry picks");
  }
  // Grenades (bots2-0486): good targets only, a range window, never near a team mate, cool-downs.
  {
    GrenadeTarget g;
    g.dist = 18, g.enemies_near = 1, g.visible = true;
    Check(GrenadeScore(g) < kGrenadeThrowScore, "one enemy in the open, in sight: the gun, not a grenade");
    g.enemies_near = 2;
    Check(GrenadeScore(g) >= kGrenadeThrowScore, "two enemies together at 18 m: a grenade");
    g.friends_near = 1;
    Check(GrenadeScore(g) == 0, "a team mate by the target: never");
    g.friends_near = 0, g.dist = 6;
    Check(GrenadeScore(g) == 0, "6 m: too close to throw");
    g.dist = 40;
    Check(GrenadeScore(g) == 0, "40 m: too far");
    GrenadeTarget lost;
    lost.dist = 15, lost.enemies_near = 1, lost.lost_behind_cover = true;
    Check(GrenadeScore(lost) >= kGrenadeThrowScore, "just gone behind cover at 15 m: a grenade");
    GrenadeTarget dug;
    dug.dist = 20, dug.enemies_near = 1, dug.still = true, dug.in_flag_area = true;
    Check(GrenadeScore(dug) >= kGrenadeThrowScore, "dug in at a flag: a grenade");
    dug.arc_clear = false;
    Check(GrenadeScore(dug) == 0, "the arc blocked: no throw");
    Check(GrenadeCooldown(0) >= 30 && GrenadeCooldown(0.999f) <= 45, "a bot waits 30 to 45 s between throws");
    const float times[3] = {100.0f, 104.0f, 95.0f};
    Check(!SideMayThrow(times, 3, 106.0f), "two side throws in the last 10 s: no third");
    Check(SideMayThrow(times, 3, 114.5f), "the window passed: the side may throw again");
    Check(GrenadeAimTolerance(20) > 0.1f, "a throw's aim is looser than a rifle shot's");
  }
  // Ground steps (bots2-0486): a slope from a ledge.
  {
    Check(StepWalkable(10.0f, 10.4f, 10.2f, false), "0.4 m rise: a step");
    Check(StepWalkable(10.0f, 11.2f, 10.6f, false), "1.2 m over 2 m, ground half way at the middle: a slope");
    Check(!StepWalkable(10.0f, 11.0f, 10.0f, false), "1 m rise, half way level with the low end: a wall top");
    Check(!StepWalkable(10.0f, 11.0f, 11.0f, false), "1 m rise, half way level with the top: a ledge");
    Check(!StepWalkable(10.0f, 11.0f, NAN, false), "1 m rise, nothing half way: no step");
    Check(!StepWalkable(10.0f, 11.6f, 10.8f, false), "1.6 m over 2 m: too steep");
    Check(StepWalkable(10.0f, 11.6f, 10.8f, true), "1.6 m over a diagonal (2.8 m): a slope");
    Check(StepWalkable(11.0f, 10.0f, 11.0f, false), "1 m drop off a ledge: down is always a step");
    Check(StepWalkable(10.9f, 10.0f, NAN, false), "0.9 m drop, nothing half way: still down");
    Check(!StepWalkable(12.0f, 10.0f, 11.0f, false), "2 m drop: over the limit");
  }
  // Getting unstuck: every stage moves; it escalates.
  {
    Check(UnstickStage(1, 2) == Unstick::kSideStep, "first time: a side step");
    Check(UnstickStage(2, 4) == Unstick::kBackOff, "second: back off");
    Check(UnstickStage(4, 8) == Unstick::kReplan, "fourth: a new way");
    Check(UnstickStage(5, 13) == Unstick::kBacktrack, "12 s pinned: back along its trail");
    Check(UnstickStage(9, 21) == Unstick::kNewGoal, "20 s pinned: a new flag");
  }
  // Walking back: never up a fall.
  {
    Check(TrailClimbable(-3.0f, 2.0f), "down: always");
    Check(TrailClimbable(1.2f, 2.0f), "a slope's 1.2 m over 2 m: walked back up");
    Check(TrailClimbable(1.4f, 0.5f), "a step: under 1.5 m");
    Check(TrailClimbable(1.9f, 2.0f), "1.9 m over 2 m (44 degrees): walkable");
    Check(!TrailClimbable(3.4f, 2.3f), "f19's ledge: 3.4 m up over 2.3 m, it fell there");
    Check(!TrailClimbable(2.0f, 0.4f), "a wall 2 m high");
  }
  // A mesh route's leg: back to its line when drifted off it.
  {
    float ox = 0, oz = 0;
    Check(!LegPursuit(0, 0, 10, 0, 4, 0.3f, 0.5f, 2.0f, &ox, &oz), "on the line: aim at the leg's end");
    Check(LegPursuit(0, 0, 10, 0, 4, -2.7f, 0.5f, 2.0f, &ox, &oz) && std::fabs(ox - 6) < 1e-4f && std::fabs(oz) < 1e-4f,
          "2.7 m off: back at the line 2 m on");
    Check(LegPursuit(0, 0, 10, 0, 9.5f, 1.0f, 0.5f, 2.0f, &ox, &oz) && std::fabs(ox - 10) < 1e-4f, "near the end: no further than it");
    Check(LegPursuit(0, 0, 10, 0, -3, 1.0f, 0.5f, 2.0f, &ox, &oz) && std::fabs(ox) < 1e-4f, "behind the start: to the start");
    Check(!LegPursuit(0, 0, 0.5f, 0, 3, 3, 0.5f, 2.0f, &ox, &oz), "a leg under 1 m: aim at its end");
    // f21's slide: the leg 138.5 346.9 to 145.9 336.3, the bot at 138.7 342.8 (2.7 m downhill): it aims back uphill.
    Check(LegPursuit(138.5f, 346.9f, 145.9f, 336.3f, 138.7f, 342.8f, 0.5f, 2.0f, &ox, &oz) && ox > 140.5f,
          "f21's slide: aimed back east, up the hill");
  }
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
