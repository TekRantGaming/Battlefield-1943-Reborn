// The pilot's course runner (bot_pilot_course.h): courses, spots, steps, deaths and the movement metrics.
// Build (no game, no SDK):
//   clang++ -std=c++20 -I bf/src bf/tests/bot_pilot_tests.cpp bf/src/bot_pilot_course.cpp -o bot_pilot_tests
#include "bot_pilot_course.h"
#include "bot_pilot_plan.h"

#include <cmath>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <string>
#include <vector>

using namespace bf1943::pilot;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}
bool Near(double a, double b, double tol) { return std::isfinite(a) && std::fabs(a - b) <= tol; }
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

const char* kCourse =
    "at flat                         # spawn near the flat spot\n"
    "survey\n"
    "step walk_forward move=0,1 seconds=8 measure=speed\n"
    "step jump_stand press=jump/1.5 seconds=9 measure=rise,air_time\n"
    "step crouch_walk crouch=1 move=0,1 seconds=8 measure=speed\n"
    "step stop move=0,1 seconds=6 release_after=3 measure=time_to_speed,time_to_stop\n"
    "step look_up look=0,1 seconds=3 measure=pitch_rate,pitch_max\n"
    "step edge move=0,1 seconds=12 death=expected measure=drift\n";

// Samples 0.05 s apart from t0 to t1, position from f(t).
template <typename F>
std::vector<Sample> Track(double t0, double t1, F f) {
  std::vector<Sample> out;
  for (double t = t0; t <= t1 + 1e-9; t += 0.05) {
    Sample s{};
    s.t = t, s.alive = true;
    f(t, s);
    out.push_back(s);
  }
  return out;
}

Course Parse(const char* text) {
  Course c;
  std::string error;
  Check(ParseCourse(text, &c, &error), "a test course parses");
  return c;
}
std::vector<Spot> WakeSpots() {
  std::vector<Spot> spots;
  std::string error;
  ParseSpots("Wake_Island flat 0 10 0 0\n", &spots, &error);
  return spots;
}
// A live sample standing at the spot, facing its heading.
Sample AtSpot(double t) {
  Sample s{};
  s.t = t, s.pos[1] = 10, s.yaw = 0, s.alive = true;
  return s;
}
}  // namespace

int main() {
  // Plan v2, as the server sends it and the player's game reads it.
  Check(sizeof(PilotPlanV2) == 40, "plan v2 is 40 bytes (a kit byte and its padding)");
  Check(PilotPlanV2{}.version == 2, "plan v2 says so");
  // Courses.
  {
    Course c;
    std::string error;
    Check(ParseCourse(kCourse, &c, &error), "the sample course parses");
    Check(c.steps.size() == 8, "8 steps (at, survey, 6 acts)");
    if (c.steps.size() == 8) {
      Check(c.steps[0].kind == Step::kAt && c.steps[0].spot == "flat", "at flat");
      Check(c.steps[1].kind == Step::kSurvey, "survey");
      Check(c.steps[3].press == kJump && c.steps[3].press_every == 1.5f, "jump_stand presses jump every 1.5 s");
      Check(c.steps[4].crouch, "crouch_walk crouches");
      Check(c.steps[5].release_after == 3.0f, "stop releases after 3 s");
      Check(c.steps[7].death_expected, "edge expects a death");
      Check(c.steps[2].spot == "flat", "an act step is at the last spot");
      Check(c.steps[2].line == 3, "line numbers kept");
    }
    Check(!ParseCourse("step a speeed=1\n", &c, &error) && Has(error, "line 1") && Has(error, "speeed"),
          "an unknown key names its line");
    Check(!ParseCourse("step a seconds=x\n", &c, &error) && Has(error, "line 1"), "a bad number names its line");
    Check(!ParseCourse("step a hold=jumpp\n", &c, &error) && Has(error, "jumpp"), "an unknown button is named");
    Check(!ParseCourse("step a measure=speedd\n", &c, &error) && Has(error, "speedd"), "an unknown metric is named");
  }
  // Spots.
  {
    std::vector<Spot> spots;
    std::string error;
    Check(ParseSpots("# comment\nWake_Island flat 1 2 3 0.5\nGuadalcanal flat 4 5 6 1\n", &spots, &error),
          "spots parse");
    Check(spots.size() == 2, "two spots");
    const Spot* g = FindSpot(spots, "Guadalcanal", "flat");
    Check(g && g->pos[0] == 4 && g->heading == 1.0f, "FindSpot by map and name");
    Check(!FindSpot(spots, "Iwo_Jima", "flat"), "no spot: null");
    Check(g && g->team == 0, "no team given: either");
    Check(ParseSpots("Wake_Island flat 1 2 3 0.5 2\n", &spots, &error) && spots.size() == 1 && spots[0].team == 2,
          "a spot's team (2: Japan, whose island it is at the start)");
    Check(!ParseSpots("Wake_Island flat 1 2 3 0.5 3\n", &spots, &error), "a team other than 1 or 2 is an error");
    Check(!ParseSpots("Wake_Island flat 1 2\n", &spots, &error) && Has(error, "line 1"), "a short spot line names its line");
  }
  // Metrics.
  {
    auto walk = Track(0, 5, [](double t, Sample& s) { s.pos[0] = float(4.0 * t); });
    Check(Near(GroundSpeed(walk), 4.0, 0.01), "GroundSpeed 4 m/s");
    auto gappy = walk;
    gappy.insert(gappy.begin() + 30, gappy[30]);  // time standing still: dt 0
    for (auto& s : gappy)
      if (s.t > 2.5) s.t += 2.0;  // a 2 s hole in the stream (position goes on from where it was)
    Check(Near(GroundSpeed(gappy), 4.0, 0.05), "GroundSpeed with dt 0 and a 2 s gap: still 4, finite");
    // Regress course-v2: a 4.5 m/s strafe read 4.58-4.65 (31 ticks' movement in a 1 s window's 30): a stale sample
    // repeats the last position and the next catches up, and a 1 s window holding only the catch-up reads a tick fast.
    std::vector<Sample> stale;
    for (int i = 0; i <= 150; ++i) {
      Sample s{};
      s.t = i / 30.0, s.alive = true, s.pos[0] = float(4.5 * (i == 30 || i == 120 ? i - 1 : i) / 30.0);
      stale.push_back(s);
    }
    Check(Near(GroundSpeed(stale), 4.5, 0.02), "GroundSpeed 4.5 m/s through stale ticks at the windows' edges");
    Check(Near(Drift(walk), 20.0, 0.01), "Drift 20 m");
    auto jumps = Track(0, 4.5, [](double t, Sample& s) {
      const double c = std::fmod(t, 1.5);
      s.pos[1] = float(10 + (c < 0.6 ? 0.4 * std::sin(3.14159265 * c / 0.6) : 0.0));
    });
    Check(Near(Rise(jumps), 0.4, 0.01), "Rise 0.4 m");
    Check(Near(AirTime(jumps), 0.6, 0.12), "AirTime about 0.6 s");
    auto turn = Track(0, 4, [](double t, Sample& s) { s.yaw = float(std::remainder(2.5 + 2.0 * t, 2 * 3.14159265)); });
    Check(Near(YawRate(turn), 2.0, 0.01), "YawRate 2 rad/s across the wrap");
    // Runs pilot-rate60/100-*: at 60 and 100 ticks most samples repeat the last yaw (a per-tick median read 0).
    auto steppy = Track(0, 4, [](double t, Sample& s) {
      s.yaw = float(std::remainder(4.0 * std::floor(t / 0.1 + 1e-9) * 0.1, 2 * 3.14159265));
    });
    Check(Near(YawRate(steppy), 4.0, 0.15), "YawRate 4 rad/s when the yaw moves every other sample");
    auto look = Track(0, 2, [](double t, Sample& s) { s.pitch = float(std::min(1.2, 0.8 * t)); });
    Check(Near(PitchMax(look), 1.2, 0.001) && Near(PitchMin(look), 0.0, 0.001), "PitchMin and PitchMax");
    // Wake run pilot-move-wake5: the pitch reached its limit within 0.5 s, so the rate is over the moving part only.
    auto quick = Track(0, 3, [](double t, Sample& s) { s.pitch = float(std::min(1.484, 4.0 * t)); });
    Check(Near(PitchRate(quick), 4.0, 0.05), "PitchRate 4 rad/s, at the limit within 0.4 s");
    auto stop = Track(0, 6, [](double t, Sample& s) {
      s.pos[0] = float(t < 3 ? 4 * t : t < 3.2 ? 12 + 4 * (t - 3) - 10 * (t - 3) * (t - 3) : 12.4);
    });
    Check(Near(TimeToStop(stop, 3.0), 0.2, 0.06), "TimeToStop 0.2 s");
    auto start = Track(0, 3, [](double t, Sample& s) { s.pos[0] = float(t < 0.5 ? 4 * t * t : 1.0 + 4 * (t - 0.5)); });
    Check(Near(TimeToSpeed(start, 0), 0.45, 0.1), "TimeToSpeed about 0.45 s");
    // Uneven server positions (final review, Important 2): one stale or long tick decides neither.
    auto stale_stop = Track(0, 6, [](double t, Sample& s) {
      const double u = (t > 3.09 && t < 3.11) ? t - 0.05 : t;
      s.pos[0] = float(u < 3 ? 4 * u : u < 3.2 ? 12 + 4 * (u - 3) - 10 * (u - 3) * (u - 3) : 12.4);
    });
    Check(Near(TimeToStop(stale_stop, 3.0), 0.2, 0.07), "TimeToStop 0.2 s through a stale tick");
    auto spike_start = Track(0, 3, [](double t, Sample& s) {
      s.pos[0] = float(t > 0.04 && t < 0.06 ? 0.4 : t < 0.5 ? 4 * t * t : 1.0 + 4 * (t - 0.5));
    });
    Check(Near(TimeToSpeed(spike_start, 0), 0.45, 0.1), "TimeToSpeed about 0.45 s through a long tick");
    // Reference runs pilot-ref-*: the aim moved every other tick (3.75 rad/s read for 1.875), and a 4.5 m/s walk's
    // ticks alternated short and long, so its time to speed read up to the step's end (3.0 s for under 0.6 s).
    auto halting = Track(0, 3, [](double t, Sample& s) {
      s.pitch = float(std::min(1.484, 1.875 * std::floor(t / 0.1 + 1e-9) * 0.1));
    });
    Check(Near(PitchRate(halting), 1.875, 0.1), "PitchRate 1.875 rad/s when the aim moves every other tick");
    auto uneven_start = Track(0, 3, [](double t, Sample& s) {
      const int i = int(std::lround(t / 0.05));
      s.pos[0] = float((t < 0.5 ? 4.5 * t * t : 1.125 + 4.5 * (t - 0.5)) + (i % 2 ? 0.075 : 0.0));
    });
    Check(Near(TimeToSpeed(uneven_start, 0), 0.45, 0.15), "TimeToSpeed about 0.45 s through uneven ticks");
    auto uneven_stop = Track(0, 6, [](double t, Sample& s) {
      const int i = int(std::lround(t / 0.05));
      s.pos[0] = float((t < 3 ? 4.5 * t : 13.5) + (t < 3 && i % 2 ? 0.075 : 0.0));
    });
    Check(Near(TimeToStop(uneven_stop, 3.0), 0.0, 0.1), "TimeToStop at once through uneven ticks");
    auto frozen = Track(0, 5, [](double, Sample& s) { s.pos[0] = 3; });
    Check(std::isnan(TimeToSpeed(frozen, 0)) && std::isnan(TimeToStop(frozen, 3.0)),
          "a soldier that never moved: no start or stop time");
    auto sprint = Track(0, 8, [](double t, Sample& s) { s.pos[0] = float(t < 5 ? 6 * t : 30 + 4 * (t - 5)); });
    Check(Near(SprintTime(sprint), 5.0, 0.15), "SprintTime 5 s over the walk");
    // The server's positions come unevenly (a tick moves 0.1 m, the next 0.3 m): a sprint at 6 m/s still reads whole.
    auto jitter = Track(0, 4, [](double t, Sample& s) {
      const int i = int(std::lround(t / 0.05));
      s.pos[0] = float(6 * t + (i % 2 ? 0.1 : 0.0));
    });
    Check(Near(SprintTime(jitter), 4.0, 0.3), "SprintTime over uneven ticks: the whole 4 s");
    // Draw speed (the user, 5 Dec 2026): a switch's press at the step's start to another weapon in hand.
    auto draw = Track(0, 2, [](double t, Sample& s) { s.held = t < 0.62 ? "Thompson" : "M18_US"; });
    Check(Near(DrawTime(draw), 0.65, 0.051), "DrawTime: from the step's start to the first sample of another weapon");
    auto blank = Track(0, 2, [](double t, Sample& s) { s.held = t < 0.3 ? "" : t < 0.9 ? "Thompson" : "M18_US"; });
    Check(Near(DrawTime(blank), 0.9, 0.051), "DrawTime: an empty name first (a life's start) is not a weapon");
    auto same = Track(0, 2, [](double, Sample& s) { s.held = "Thompson"; });
    Check(std::isnan(DrawTime(same)), "DrawTime: no change, no time");
  }
  // The runner: a missing spot (Review Focus 1).
  {
    Runner r(Parse("at flat\nstep a seconds=1 measure=speed\n"), WakeSpots(), "Iwo_Jima");
    Action a{};
    for (int i = 0; i < 5 && a.kind != Action::kDone; ++i) a = r.Tick(AtSpot(i * 0.05));
    auto res = r.TakeResults();
    Check(a.kind == Action::kDone, "a course with a missing spot finishes");
    Check(res.size() == 1 && res[0].step == "a" && res[0].status == "skipped" &&
              Has(res[0].note, "no spot flat on Iwo_Jima"),
          "the missing spot's steps are skipped, named");
  }
  // The runner: spawn, walk to the spot, act, measure.
  {
    Runner r(Parse("at flat\nstep walk move=0,1 seconds=3 measure=speed\n"), WakeSpots(), "Wake_Island");
    Sample dead{};
    dead.t = 0;
    Action a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt && a.spot.name == "flat", "dead at the start: spawn near the spot");
    Sample far = AtSpot(1);
    far.pos[0] = 50;
    a = r.Tick(far);
    Check(a.kind == Action::kGoto, "alive and over 35 m from the spot: the brain's way there");
    Sample turned = AtSpot(2);
    turned.yaw = 1.0f;
    a = r.Tick(turned);
    Check(a.kind == Action::kInput && !a.input.raw_look && a.input.look[0] < 0, "at the spot: turn to its heading (the aim error, as the brain steers)");
    double t = 3;
    a = r.Tick(AtSpot(t));
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f, "facing it: the step's input");
    for (int i = 1; i <= 70; ++i) {
      Sample s = AtSpot(t + i * 0.05);
      s.pos[2] = float(4.0 * i * 0.05);
      a = r.Tick(s);
    }
    auto res = r.TakeResults();
    Check(a.kind == Action::kDone, "the course is done after the step");
    Check(res.size() == 1 && res[0].step == "walk" && res[0].metric == "speed" && res[0].status == "ok" &&
              Near(res[0].value, 4.0, 0.05),
          "walk.speed 4 m/s ok");
  }
  // The runner: a strafe faces across the spot, so the movement runs along its length; then back to its start.
  {
    Runner r(Parse("at flat\nstep right move=1,0 seconds=2\nstep fwd move=0,1 seconds=1\n"), WakeSpots(), "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    Check(a.kind == Action::kInput && !a.input.raw_look && Near(a.input.look[0], kStrafeSign * 1.5708, 0.01),
          "strafing right: turn a quarter first");
    // The game's (Wake run pilot-move-wake3): facing pi, a left strafe moved -x; so a right strafe along a spot
    // heading -pi/2 (+x) faces pi, a quarter turn to the left (a negative yaw error).
    Check(Near(a.input.look[0], -1.5708, 0.01), "strafing right faces a quarter left of the spot's heading");
    Sample s = AtSpot(0.5);
    s.yaw = float(kStrafeSign * 1.5708);
    a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[0] == 1.0f, "turned: the strafe");
    Sample away = AtSpot(3);
    away.pos[0] = 8;
    a = r.Tick(away);
    Check(a.kind == Action::kInput && a.input.move[1] == 0 && a.input.move[0] == 0,
          "the next step walks back to the spot's start (straight: turned toward it first)");
  }
  // The runner: within 35 m of its spot the pilot walks straight there itself, turned toward it first (runs
  // pilot-rate2/3-100-guadalcanal: the brain's walk back from the strip's end stuck, 20 and 27 steps skipped); no metre
  // nearer in 5 s: the brain's way.
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.pos[2] = 20, s.yaw = 0;  // 20 m along +z, facing +z: away from it
    Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[1] == 0 && std::fabs(a.input.look[0]) > 3.0,
          "20 m off, facing away: turn to the spot first");
    s.t = 0.5, s.yaw = 3.14159265f;
    a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f && std::fabs(a.input.look[0]) < 0.05,
          "facing it: straight there");
    s.pos[2] = 10, s.t = 2;
    a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f, "getting nearer: still straight");
    for (double t = 2.5; t <= 7.6; t += 0.5) s.t = t, a = r.Tick(s);
    Check(a.kind == Action::kGoto, "no metre nearer in 5 s: the brain's way");
    s.t = 8, s.pos[2] = 5;
    a = r.Tick(s);
    Check(a.kind == Action::kGoto, "once the brain's way, it stays so for this walk");
    Sample dead{};
    dead.t = 9;
    r.Tick(dead);
    s.t = 19, s.pos[2] = 20;
    a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f, "a new life 10 s later: straight again");
  }
  // A new life starts its own count of getting nearer (runs pilot-ads-wake, pilot-ads-crouch1: the last life's best,
  // about 1.5 m, held against a life spawned 11 m off, and the time since the last death counted as time without
  // getting nearer: each new life went the brain's way at once and was given up within seconds, four lives running).
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.yaw = 3.14159265f;
    Action a{};
    for (double t = 0; t <= 3; t += 0.25) s.t = t, s.pos[2] = float(std::max(0.0, 10 - 4 * t)), a = r.Tick(s);
    s.pos[2] = 0, s.yaw = 0.3f;  // there, 0.3 rad off its heading and never turning
    for (double t = 3; t <= 40 && a.kind != Action::kRespawn; t += 0.5) s.t = t, a = r.Tick(s);
    Check(a.kind == Action::kRespawn, "stuck 0.3 rad off for 20 s: a new life");
    Sample dead{};
    for (double t = s.t + 0.5; t < s.t + 10; t += 0.5) dead.t = t, r.Tick(dead);  // 10 s on the deploy screen
    Sample born = AtSpot(dead.t + 0.5);
    born.pos[2] = 11, born.yaw = 3.14159265f;  // 11 m off, facing it
    a = r.Tick(born);
    Check(a.kind == Action::kInput && a.input.move[1] > 0, "the new life, 11 m off: straight there, not the brain's way");
    born.t += 1, born.pos[2] = 7;
    a = r.Tick(born);
    Check(a.kind == Action::kInput && a.input.move[1] > 0, "and getting nearer: still on its way, no new life");
  }
  // A class for the steps after it (`kit <n>`: the deploy screen's) and the game's weapon actions: every
  // weapon of every class (the user, 5 Dec 2026).
  {
    Course c = Parse("kit 1\nat flat\nstep a press=next_weapon/1 seconds=1\nkit 2\n"
                     "step b press=previous_weapon+quick_switch+melee/1 seconds=1\n");
    Check(c.steps.size() == 3 && c.steps[0].kit == 1 && c.steps[1].kit == 1 && c.steps[2].kit == 2,
          "kit applies to the lines after it");
    Check(c.steps[1].press == kNextWeapon && c.steps[2].press == (kPreviousWeapon | kQuickSwitch | kMelee),
          "the weapon actions and melee, by the game's actions (the pad's buttons are the game's bindings')");
    std::string bad;
    Check(!ParseCourse("at flat\nstep a press=y/1 seconds=1\n", &c, &bad) && Has(bad, "unknown button 'y'"),
          "a pad button by name is not an action");
    // A seat's view (first and third person: the d-pad's up, the user, 5 Dec 2026).
    Course seat = Parse("at flat\nstep v press=view/2 seconds=1\n");
    Check(seat.steps[1].press == kView, "view");
    // alt_fire: concept 8, a tank's machine gun held (RB in its bindings; the user, 6 Dec 2026).
    Course mg = Parse("at flat\nstep mg hold=alt_fire seconds=1\n");
    Check(mg.steps[1].hold == kAltFire, "alt_fire");
    // aim=mouse: the step's look is the mouse's movement, not the right stick (the user, 5 Dec 2026: mouse and stick
    // aiming both tested); a bit of the step's buttons the player's game reads.
    {
      Runner r(Parse("at flat\nstep m look=0.5,0 aim=mouse seconds=1\n"), WakeSpots(), "Wake_Island");
      r.Tick(AtSpot(0));
      const Action a = r.Tick(AtSpot(0.1));
      Check(a.kind == Action::kInput && (a.input.buttons & kMouseAim) && a.input.look[0] == 0.5f,
            "aim=mouse: the look with the mouse bit");
      std::string e;
      Course c2;
      Check(!ParseCourse("step a aim=pad\n", &c2, &e), "aim wants 'mouse'");
    }
    Course none = Parse("at flat\nstep a seconds=1\n");
    Check(none.steps[1].kit == -1, "no kit line: any kit");
    std::string error;
    Check(!ParseCourse("kit 3\n", &c, &error) && Has(error, "line 1"), "kit 0 to 2 only");
  }
  {
    Runner r(Parse("kit 1\nat flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    Check(a.kind == Action::kRespawn && a.kit == 1, "alive at the spot in a life of no known kit: a new life, kit 1");
    Sample dead{};
    dead.t = 2;
    a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt && a.kit == 1, "dead: deploy with kit 1");
    a = r.Tick(AtSpot(2));
    Check(a.kind == Action::kInput && a.step == 1, "the new life is kit 1's: the step runs");
  }
  // A life deployed with another class than asked (run pilot-charges2-wake: the menu driver's A on the deploy screen
  // made a Rifleman for a Scout course): its primary's name tells, and the runner asks a new life again.
  {
    Runner r(Parse("kit 2\nat flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample dead{};
    dead.t = 1;
    r.Tick(dead);
    Sample s = AtSpot(2);
    s.held = "Garand";
    Action a = r.Tick(s);
    Check(a.kind == Action::kRespawn && a.kit_change && a.kit == 2, "a Rifleman's Garand in a Scout's life: a new life");
    Runner ok(Parse("kit 2\nat flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    ok.Tick(AtSpot(0));
    ok.Tick(dead);
    s.held = "K98";
    Check(ok.Tick(s).kind == Action::kInput, "the Scout's own rifle (Japan's K98): the step runs");
    Check(KitOfPrimary("thompson") == 0 && KitOfPrimary("Type5") == 1 && KitOfPrimary("M18_US") == -1,
          "KitOfPrimary: each class's primary on both sides, any case; anything else -1");
  }
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Check(r.Tick(AtSpot(0)).kind == Action::kInput, "no kit asked: any life will do");
  }
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample s = AtSpot(0.5);
    s.held = "Thompson";
    r.Tick(s);
    s.t = 0.9, s.held = "M18_US";
    r.Tick(s);
    s.t = 1.2;
    r.Tick(s);
    auto res = r.TakeResults();
    Check(!res.empty() && Has(res[0].note, "held Thompson>M18_US"), "a step's note lists the weapons it held");
  }
  // until=held: a step that presses a switch over and over ends once the weapon in hand changes (it would switch back
  // at the next press), so the next step starts with a known weapon; its draw_time is the wait to that change.
  {
    Runner r(Parse("at flat\nstep wait press=next_weapon/0.3 seconds=20 until=held measure=draw_time\nstep b seconds=1\n"),
             WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample s = AtSpot(0.5);
    s.held = "Thompson";
    for (; s.t < 4.0; s.t += 1.0 / 30) r.Tick(s);
    s.held = "M18_US";
    const Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.step == 2, "until=held: the weapon changed, the next step starts");
    auto res = r.TakeResults();
    Check(!res.empty() && res[0].metric == "draw_time" && Near(res[0].value, 4.03, 0.05),
          "until=held: its draw_time is the step's start to the change");
  }
  // until=vehicle: a step that presses enter (B, the melee button on foot) ends once the pilot's seat changes (on a
  // gun, or off it); its seat_time is the wait to that change.
  {
    Runner r(Parse("at flat\nstep enter press=melee/1 seconds=10 until=vehicle measure=seat_time\nstep b seconds=1\n"),
             WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample s = AtSpot(0.5);
    for (; s.t < 1.7; s.t += 1.0 / 30) r.Tick(s);
    s.vehicle = "aa_bofors";
    const Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.step == 2, "until=vehicle: seated, the next step starts");
    auto res = r.TakeResults();
    Check(!res.empty() && res[0].metric == "seat_time" && Near(res[0].value, 1.70, 0.05),
          "until=vehicle: its seat_time is the step's start to the change");
    Check(!res.empty() && Has(res[0].note, "seat ->aa_bofors"), "a step's note lists its seats (on foot: -)");
  }
  // Seated (a gun beside its spot, aimed anywhere): the next step starts where it is, no walk back to the spot and no
  // turn to its heading (run pilot-aa2-wake: 2.5 m off and aim 3.1 rad off, the walk pressed B to get out).
  {
    Runner r(Parse("at flat\nstep enter press=melee/1 seconds=10 until=vehicle\nstep sweep look=1,0 seconds=2\n"),
             WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample s = AtSpot(0.5);
    r.Tick(s);
    s.t = 1.0, s.vehicle = "Bofors", s.pos[0] += 2.5f, s.yaw = 3.1f;
    r.Tick(s);
    s.t = 1.1;
    const Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.step == 2 && a.input.look[0] == 1.0f && a.input.raw_look,
          "seated: the next step runs where it is");
  }
  // `at <spot> spawn` (the user, 5 Dec 2026: a testing course spawns at its place, never walks there): the steps after
  // it are placed by a life there; one alive elsewhere takes a new life, one dead deploys there.
  {
    Course c = Parse("at flat spawn\nstep a seconds=1\nat flat\nstep b seconds=1\n");
    Check(c.steps[0].spawn_at && c.steps[1].spawn_at && !c.steps[2].spawn_at && !c.steps[3].spawn_at,
          "spawn: the at line's steps, not the next at's");
    std::string e;
    Course bad;
    Check(!ParseCourse("at flat walk\n", &bad, &e), "at <spot> takes only spawn after it");
    Runner r(c, WakeSpots(), "Wake_Island");
    Sample far = AtSpot(0);
    far.pos[0] = 100;
    Action a = r.Tick(far);
    Check(a.kind == Action::kRespawn && a.spawn_at, "spawn: alive 100 m off, a new life (no walk)");
    for (int i = 0; i < 20; ++i) far.t += 1.0 / 30, a = r.Tick(far);  // asked each tick: not 20 failed asks (run pilot-tripod3)
    Check(a.kind == Action::kRespawn && a.spawn_at, "spawn: still asked while the life goes on");
    Sample dead{};
    dead.t = 1;
    a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt && a.spawn_at && a.spot.name == "flat", "spawn: dead, deployed at the spot");
    a = r.Tick(AtSpot(3));
    Check(a.kind == Action::kInput && a.step == 1, "spawn: alive at the spot, the step runs");
  }
  {
    Course c;
    std::string e;
    Check(!ParseCourse("step a until=x\n", &c, &e), "until wants 'held' or 'vehicle'");
  }
  // The runner: out of the surveyed strip (25 m along the heading, 5 m either side) a step stops moving (a sprint
  // that turns ran Wake's off the deck in run pilot-move-wake4); its time still runs.
  {
    Runner r(Parse("at flat\nstep run hold=sprint move=0,1 look=0.6,0 seconds=5\n"), WakeSpots(), "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    Sample in = AtSpot(1);
    in.pos[0] = 1, in.pos[2] = 10;
    a = r.Tick(in);
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f && (a.input.buttons & kSprint), "inside the strip: moving");
    Sample side = AtSpot(2);
    side.pos[0] = 6, side.pos[2] = 12;
    a = r.Tick(side);
    Check(a.kind == Action::kInput && a.input.move[0] == 0 && a.input.move[1] == 0 && !(a.input.buttons & kSprint),
          "6 m to the side: standing");
    Sample far = AtSpot(3);
    far.pos[2] = 26;
    a = r.Tick(far);
    Check(a.kind == Action::kInput && a.input.move[1] == 0, "26 m along: standing");
  }
  // In a seat the strip does not hold (a vehicle leaves 25 m in a second): driving 200 m along, still driving, and its
  // samples all kept. throttle and brake: the game's concepts 0 and 2 (docs/input-concepts.md).
  {
    Course c = Parse("at flat\nstep drive hold=throttle move=0.5,0 seconds=10 measure=speed\nstep stop hold=brake seconds=1\n");
    Check(c.steps[1].hold == kThrottle && c.steps[2].hold == kBrake, "throttle and brake");
    Runner r(c, WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.vehicle = "Kurogane";
    r.Tick(s);
    for (int i = 1; i <= 60; ++i) s.t = i / 30.0, s.pos[2] = float(i) * 4.0f, r.Tick(s);  // 120 m/s: 240 m in 2 s
    const Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.move[0] == 0.5f && (a.input.buttons & kThrottle), "seated: no strip");
  }
  // A vehicle's metrics (the spec's jeep tests): top_speed, time_to_8 (0 to 8 m/s), and from a brake, stop_time and
  // stop_distance. 2 m/s/s from a stop for 10 s (8 m/s at 4 s, 20 at 10), then 20 m/s braked at 5 m/s/s (4 s, 40 m).
  {
    Runner r(Parse("at flat\nstep go hold=throttle seconds=10 measure=top_speed,time_to_8\n"
                   "step stop hold=brake seconds=6 measure=stop_time,stop_distance\n"),
             WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.vehicle = "Kurogane";
    r.Tick(s);
    const double t0 = 1.0 / 30;
    for (int i = 1; i <= 300; ++i) {
      const double t = i / 30.0;
      s.t = t0 + t, s.pos[2] = float(t * t);
      r.Tick(s);
    }
    for (int i = 1; i <= 181; ++i) {
      const double t = i / 30.0, tt = std::min(t, 4.0);
      s.t = t0 + 10 + t, s.pos[2] = float(100 + 20 * tt - 2.5 * tt * tt);
      r.Tick(s);
    }
    double top = -1, to8 = -1, stop_t = -1, stop_d = -1;
    for (const Result& x : r.TakeResults()) {
      if (x.metric == "top_speed") top = x.value;
      if (x.metric == "time_to_8") to8 = x.value;
      if (x.metric == "stop_time") stop_t = x.value;
      if (x.metric == "stop_distance") stop_d = x.value;
    }
    Check(Near(top, 19.8, 0.4), "top_speed: the fastest span");
    Check(Near(to8, 4.0, 0.15), "time_to_8: 0 to 8 m/s");
    Check(Near(stop_t, 4.0, 0.25), "stop_time: the brake to a stop");
    Check(Near(stop_d, 40.0, 1.5), "stop_distance: the way it took");
  }
  // The runner: a step's samples end where it left the strip (sprint_turn's speed read 2.5 to 6.07 m/s in the reference
  // runs, by how long it stood at the edge).
  {
    Runner r(Parse("at flat\nstep run move=0,1 seconds=6 measure=speed\n"), WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    for (double t = 0.05; t < 6.2; t += 0.05) {
      Sample s = AtSpot(t);
      s.pos[2] = float(t < 2.5 ? 6 * t : 15), s.pos[0] = float(t < 2.5 ? 0 : 6);
      r.Tick(s);
    }
    double speed = -1;
    std::string note;
    for (const Result& res : r.TakeResults())
      if (res.step == "run" && res.metric == "speed") speed = res.value, note = res.note;
    Check(Near(speed, 6.0, 0.1), "out of the strip: the speed is the moving part's");
    Check(note.find("left the strip") != std::string::npos, "out of the strip: noted");
  }
  // The runner: a small heading error still turns (a push under the right stick's dead zone never would).
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.yaw = -0.14f;
    Action a = r.Tick(s);
    Check(a.kind == Action::kInput && a.input.look[0] >= 0.3f, "0.14 rad off: turned at least as hard as 0.3 rad");
  }
  // tap=<s>: how long each press is held (0.2 s by default), so a semi-automatic can be tapped faster than every 0.3 s
  // (run pilot-weapons4-wake: the Garand's 0.30 s between shots was the course's).
  {
    Runner r(Parse("at flat\nstep t press=fire/0.1 tap=0.04 seconds=1\n"), WakeSpots(), "Wake_Island");
    Check(r.Tick(AtSpot(0)).input.buttons & kFire, "tap=0.04: pressed at t=0");
    Check(!(r.Tick(AtSpot(1.0 / 15)).input.buttons & kFire), "tap=0.04: released two ticks on");
    Check(r.Tick(AtSpot(0.1)).input.buttons & kFire, "tap=0.04: pressed again at t=0.1");
    Course c;
    std::string e;
    Check(!ParseCourse("step a press=fire/0.1 tap=0.2\n", &c, &e), "tap no shorter than the press's period: refused");
  }
  // The runner: a press every 1.5 s, held 0.2 s. The pose by the soldier's (Sample::crouched): crouch pressed while it
  // differs from the step's, 0.6 s apart (a toggle; walking back to a spot sprints, which stands it up).
  {
    Runner r(Parse("at flat\nstep j crouch=1 press=jump/1.5 seconds=3\nstep up seconds=1\n"), WakeSpots(),
             "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    Check(a.kind == Action::kInput && (a.input.buttons & kJump) && (a.input.buttons & kCrouch), "t=0: jump and crouch");
    a = r.Tick(AtSpot(0.5));
    Check(a.kind == Action::kInput && !(a.input.buttons & (kJump | kCrouch)), "t=0.5: nothing pressed");
    a = r.Tick(AtSpot(0.7));
    Check(a.kind == Action::kInput && (a.input.buttons & kCrouch), "t=0.7, still standing: crouch again");
    Sample down = AtSpot(1.55);
    down.crouched = true;
    a = r.Tick(down);
    Check(a.kind == Action::kInput && (a.input.buttons & kJump) && !(a.input.buttons & kCrouch),
          "t=1.55, crouched: jump, no crouch");
    down.t = 2.9;
    a = r.Tick(down);
    Check(a.kind == Action::kInput && !(a.input.buttons & kCrouch), "the step's end, crouched: no press");
    down.t = 3.05;
    a = r.Tick(down);
    down.t = 3.1;
    a = r.Tick(down);
    Check(a.kind == Action::kInput && (a.input.buttons & kCrouch), "the next step, crouched: crouch to stand up");
  }
  // A sprint stands the soldier up (the game's): a crouched sprint presses crouch at its start only.
  {
    Runner r(Parse("at flat\nstep cs crouch=1 hold=sprint move=0,1 seconds=3\n"), WakeSpots(), "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    Check(a.kind == Action::kInput && (a.input.buttons & kCrouch), "crouched sprint: crouch at its start");
    a = r.Tick(AtSpot(1.0));
    Check(a.kind == Action::kInput && !(a.input.buttons & kCrouch), "crouched sprint, standing at 1 s: no press");
  }
  // A standing sprint that starts crouched stands up first, then sprints (run pilot-ads-crouch2: the sprint's click with
  // the stand's crouch at once, the stand cancelled the sprint, 4.48 m/s; and both sticks' clicks at once opened the
  // graphics panel before 0.4.8.8).
  {
    Runner r(Parse("at flat\nstep s hold=sprint move=0,1 seconds=3\n"), WakeSpots(), "Wake_Island");
    Sample down = AtSpot(0);
    down.crouched = true;
    Action a = r.Tick(down);
    Check(a.kind == Action::kInput && (a.input.buttons & kCrouch) && !(a.input.buttons & kSprint),
          "a sprint from a crouch: stand up first, no sprint yet");
    down.t = 0.4;
    a = r.Tick(down);
    Check(a.kind == Action::kInput && !(a.input.buttons & kSprint), "still crouched: no sprint");
    Sample up = AtSpot(0.7);
    a = r.Tick(up);
    Check(a.kind == Action::kInput && (a.input.buttons & kSprint) && !(a.input.buttons & kCrouch),
          "standing: the sprint");
  }
  // The runner: a death mid-step, a rerun, a second death fails.
  {
    Runner r(Parse("at flat\nstep s move=0,1 seconds=5 measure=speed\nstep t seconds=1 measure=drift\n"), WakeSpots(),
             "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    a = r.Tick(AtSpot(1));
    Sample dead{};
    dead.t = 2;
    a = r.Tick(dead);
    auto res = r.TakeResults();
    Check(res.size() == 1 && res[0].step == "s" && res[0].status == "interrupted", "a death interrupts the step");
    Check(a.kind == Action::kSpawnAt, "then the pilot is spawned again");
    a = r.Tick(AtSpot(3));
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f, "back at the spot: the step again");
    dead.t = 4;
    a = r.Tick(dead);
    res = r.TakeResults();
    Check(res.size() == 1 && res[0].step == "s" && res[0].status == "failed", "a second death fails the step");
    a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt, "and the course goes on to the next step (spawn first)");
  }
  // The runner: the pilot falls off the platform (the user, 6 Dec 2026: redeploy and go on; run sweep weapons-60-30:
  // knocked into the sea below Wake's carrier, 17 m under the spot, every later weapon step failed).
  {
    Runner r(Parse("at flat\nstep s move=0,1 seconds=5 measure=speed\nstep t seconds=1 measure=drift\n"), WakeSpots(),
             "Wake_Island");
    Action a = r.Tick(AtSpot(0));
    a = r.Tick(AtSpot(1));
    Sample fell = AtSpot(2);
    fell.pos[1] = -6;
    a = r.Tick(fell);
    auto res = r.TakeResults();
    Check(res.size() == 1 && res[0].step == "s" && res[0].status == "interrupted", "a fall interrupts the step");
    Check(a.kind == Action::kRespawn, "then the pilot redeploys");
    fell.t = 2.5;
    a = r.Tick(fell);
    Check(a.kind == Action::kRespawn, "and keeps asking while it is still down there");
    Sample dead{};
    dead.t = 3;
    a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt, "dead: spawned again");
    a = r.Tick(AtSpot(4));
    Check(a.kind == Action::kInput && a.input.move[1] == 1.0f, "back at the spot: the step again");
    Sample low = AtSpot(5);
    low.pos[1] = 7;  // 3 m down: a slope or a jump's landing, not a fall
    a = r.Tick(low);
    Check(a.kind == Action::kInput && r.TakeResults().empty(), "3 m below the spot is not a fall");
  }
  // The runner: cannot reach the spot (Review Focus 3).
  {
    Runner r(Parse("at flat\nstep a seconds=1\nstep b seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample dead{}, far = AtSpot(0);
    far.pos[0] = 50;
    Action a{};
    double t = 0;
    for (int death = 0; death < 4; ++death) {
      far.t = t += 1, a = r.Tick(far);  // alive, walking there
      dead.t = t += 1, a = r.Tick(dead);
    }
    for (int i = 0; i < 3 && a.kind != Action::kDone; ++i) dead.t = t += 1, a = r.Tick(dead);
    auto res = r.TakeResults();
    Check(res.size() == 2 && res[0].status == "skipped" && Has(res[0].note, "could not reach") && res[1].status == "skipped",
          "4 deaths on the way: the spot's steps are skipped");
  }
  // The runner: stuck on the way (boxed in a landing craft): a respawn, then on.
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample stuck = AtSpot(0);
    stuck.pos[0] = 100;
    Action a{};
    int respawns = 0;
    for (double t = 0; t < 30; t += 0.5) {
      stuck.t = t;
      a = r.Tick(stuck);
      respawns += a.kind == Action::kRespawn;
    }
    Check(respawns == 1, "no progress toward the spot for 20 s: one respawn asked");
    Sample dead{};
    dead.t = 31;
    a = r.Tick(dead);
    Check(a.kind == Action::kSpawnAt, "then spawned near the spot");
  }
  // The runner: at the spot but the turn to its heading never comes (run pilot-move-wake2: 5 minutes, then the game's
  // idle kick): a respawn too.
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample s = AtSpot(0);
    s.yaw = -1.32f;
    int respawns = 0;
    for (double t = 0; t < 30; t += 0.5) {
      s.t = t;
      respawns += r.Tick(s).kind == Action::kRespawn;
    }
    Check(respawns == 1, "no turn for 20 s: one respawn asked");
  }
  // The runner: stuck and alive, and the asked-for death never comes (final review, Important 1): after 4 respawns
  // asked the spot is given up, its steps skipped, the course done (never asking forever).
  {
    Runner r(Parse("at flat\nstep a seconds=1\n"), WakeSpots(), "Wake_Island");
    Sample stuck = AtSpot(0);
    stuck.pos[0] = 100;
    Action a{};
    int respawns = 0;
    for (double t = 0; t < 200 && a.kind != Action::kDone; t += 0.5) {
      stuck.t = t;
      a = r.Tick(stuck);
      respawns += a.kind == Action::kRespawn;
    }
    auto res = r.TakeResults();
    Check(a.kind == Action::kDone && respawns == 4, "never dies: 4 respawns asked, then the course goes on");
    Check(res.size() == 1 && res[0].status == "skipped", "never dies: the spot's step skipped");
  }
  // The runner: a metric with no value (a soldier that never moved) is failed, not ok 0.
  {
    Runner r(Parse("at flat\nstep ss move=0,1 seconds=2 release_after=1 measure=time_to_speed\n"), WakeSpots(),
             "Wake_Island");
    for (int i = 0; i <= 50; ++i) r.Tick(AtSpot(i * 0.05));
    auto res = r.TakeResults();
    Check(res.size() == 1 && res[0].status == "failed" && res[0].value == 0, "never moved: time_to_speed failed");
  }
  // The runner: no live samples (Review Focus 4).
  {
    Runner r(Parse("at flat\nstep a seconds=2 measure=speed\n"), WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Action a{};
    Sample dead{};
    for (double t = 0.1; t < 40 && a.kind != Action::kDone; t += 0.5) {
      dead.t = t;
      a = r.Tick(dead);
      if (a.kind == Action::kSpawnAt) {
      }  // the director's spawn never takes
    }
    auto res = r.TakeResults();
    bool failed = false;
    for (auto& x : res) failed |= x.status == "failed" && Has(x.note, "no samples");
    Check(failed, "no live samples for seconds + 30: failed, no samples");
  }
  // The runner: an expected death is the step's result.
  {
    Runner r(Parse("at flat\nstep edge move=0,1 seconds=12 death=expected measure=drift\nstep next seconds=1\n"),
             WakeSpots(), "Wake_Island");
    r.Tick(AtSpot(0));
    Sample dead{};
    dead.t = 4;
    Action a = r.Tick(dead);
    auto res = r.TakeResults();
    Check(res.size() == 1 && res[0].status == "death" && Near(res[0].value, 4.0, 0.01), "the death at 4 s is the result");
    Check(a.kind == Action::kSpawnAt, "and the next step goes on");
  }
  // The courses in tools/pilot_courses (run from the repository's root).
  for (const char* file : {"tools/pilot_courses/movement.course", "tools/pilot_courses/quick.course"}) {
    std::ifstream f(file);
    std::stringstream ss;
    ss << f.rdbuf();
    Course c;
    std::string error;
    const bool ok = ParseCourse(ss.str(), &c, &error);
    if (!ok) std::printf("  %s: %s\n", file, error.c_str());
    Check(ok && !c.steps.empty(), file);
    if (std::string(file).find("movement") != std::string::npos) {
      int acts = 0;
      for (const Step& st : c.steps) acts += st.kind == Step::kAct;
      Check(acts >= 30, "the movement course has at least 30 steps");
    }
  }
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures;
}
