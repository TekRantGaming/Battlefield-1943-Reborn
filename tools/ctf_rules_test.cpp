// Checks Capture the Flag's rules (bf/src/ctf_rules.h, D322) without the game: take, drop, return by the own team
// staying near it for 10 s, return by time (30 s), taking only with the use key, capture only with the own flag at home, one flag a player, a respawn read as a drop, the drop key and a driver's seat.
// Build and run: clang++ -std=c++20 -I bf/src tools/ctf_rules_test.cpp -o ctf_rules_test && ./ctf_rules_test
#include <cstdio>
#include <cstdlib>

#include "ctf_rules.h"

using namespace bf1943::ctf;

static int failures = 0;
static void Check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++failures;
}

// A player; `key`: his game asks to take a flag within reach (the use key), as every step below but the key's own
// checks has him do.
static Who P(uint32_t id, int team, float x, float z, bool alive = true, bool key = true) {
  Who w;
  w.id = id, w.team = team, w.alive = alive, w.name = "p" + std::to_string(id), w.wants_take = key;
  w.pos[0] = x, w.pos[1] = 0, w.pos[2] = z;
  return w;
}

static bool Has(const std::vector<Event>& ev, EventKind k, int flag_team) {
  for (const Event& e : ev)
    if (e.kind == k && e.flag_team == flag_team) return true;
  return false;
}

int main() {
  Rules r;
  r.flags[0].team = 1, r.flags[1].team = 2;
  r.flags[0].home[0] = 0, r.flags[0].home[2] = 0;     // the US flag at (0, 0)
  r.flags[1].home[0] = 100, r.flags[1].home[2] = 0;   // Japan's at (100, 0)
  r.Reset();
  r.jump = 1.0e6f;  // these steps jump the players about; the respawn rule is checked on its own below
  r.return_reach = 3.0f;  // the 3 m zone these steps were written for (the 0.5 m one is checked below)

  // The use key (the user, 14 Dec 2026): a US player (1) on Japan's flag without pressing it takes nothing.
  auto ev = r.Step(0, {P(1, 1, 99, 0, true, false)});
  Check(!Has(ev, kTaken, 2) && r.flags[1].state == kHome, "standing on the enemy's flag without the use key: not taken");
  // Pressing it out of reach takes nothing either.
  ev = r.Step(0, {P(1, 1, 95, 0)});
  Check(!Has(ev, kTaken, 2) && r.flags[1].state == kHome, "the use key out of reach: not taken");
  // On it with the key pressed: taken.
  ev = r.Step(0, {P(1, 1, 99, 0)});
  Check(Has(ev, kTaken, 2) && r.flags[1].state == kCarried && r.flags[1].carrier == 1, "the US takes Japan's flag");
  // His own flag is not his to take.
  ev = r.Step(0.1, {P(1, 1, 0.5f, 0), P(2, 1, 0, 0.5f)});
  Check(r.flags[0].state == kHome, "a team never takes its own flag at home");
  // He reached his own flag with it at home: captured, Japan's flag home again.
  Check(Has(ev, kCaptured, 2) && r.flags[1].state == kHome, "carried home with the own flag there: captured");

  // Again, but this time Japan holds the US flag: no capture until it is back.
  r.Step(1, {P(1, 1, 100, 0), P(3, 2, 0, 0)});
  Check(r.flags[1].state == kCarried && r.flags[0].state == kCarried, "both flags taken");
  ev = r.Step(2, {P(1, 1, 0, 0), P(3, 2, 50, 0)});
  Check(!Has(ev, kCaptured, 2) && r.flags[1].state == kCarried, "no capture while the own flag is away");
  // Japan's carrier dies: the US flag drops where he was.
  ev = r.Step(3, {P(1, 1, 0, 0), P(3, 2, 50, 0, false)});
  Check(Has(ev, kDrop, 1) && r.flags[0].state == kDropped && r.flags[0].pos[0] == 50, "the carrier dies: dropped there");
  // A Japanese team mate runs over it without the use key: it stays where it lies.
  ev = r.Step(3.5, {P(1, 1, 0, 0), P(4, 2, 50, 1, true, false)});
  Check(!Has(ev, kTaken, 1) && r.flags[0].state == kDropped, "a lying flag is not picked up without the use key");
  // With it: taken again.
  ev = r.Step(4, {P(1, 1, 0, 0), P(4, 2, 50, 1)});
  Check(Has(ev, kTaken, 1) && r.flags[0].carrier == 4, "his team mate takes it up again");
  // He drops it (dies) and a US player stands by it: home after 10 s on end in the 3 m zone, not at a touch.
  r.Step(5, {P(1, 1, 0, 0), P(4, 2, 60, 0, false)});
  ev = r.Step(6, {P(1, 1, 0, 0), P(5, 1, 50, 3.5f)});  // where he was last seen alive (50, 1); 2.5 m from it
  Check(!Has(ev, kReturned, 1) && r.flags[0].state == kDropped, "the own team's touch alone does not return it");
  r.Step(10, {P(1, 1, 0, 0), P(5, 1, 50, 3.5f)});
  Check(r.flags[0].ReturnProgress() > 0.39f && r.flags[0].ReturnProgress() < 0.41f,
        "4 s of 10 in the zone: 40 % returned");
  r.Step(11, {P(1, 1, 0, 0), P(5, 1, 50, 4.5f)});  // stepped out (3.5 m from it)
  Check(r.flags[0].ReturnProgress() == 0, "out of the zone: the return starts over");
  r.Step(12, {P(1, 1, 0, 0), P(5, 1, 50, 1)});
  ev = r.Step(21.9, {P(1, 1, 0, 0), P(5, 1, 50, 1)});
  Check(r.flags[0].state == kDropped, "9.9 s back in the zone: still lying");
  ev = r.Step(22, {P(1, 1, 0, 0), P(5, 1, 50, 1)});
  Check(Has(ev, kReturned, 1) && r.flags[0].state == kHome, "10 s on end in the zone: home");
  // The US carrier waiting at home captures in that same tick.
  Check(Has(ev, kCaptured, 2), "with the own flag back, the carrier waiting at home captures");
  // An enemy reaching a flag being returned cannot take it while its team holds the zone; once they leave, he can.
  r.Step(23, {P(1, 1, 100, 0)});
  r.Step(23.5, {P(1, 1, 40, 0)});
  r.Step(24, {P(1, 1, 40, 0, false)});  // dropped at 40
  r.Step(25, {P(6, 2, 41, 0)});
  ev = r.Step(26, {P(6, 2, 41, 0), P(7, 1, 40, 0)});
  Check(!Has(ev, kTaken, 2) && r.flags[1].state == kDropped && r.flags[1].returners == 1,
        "an enemy at a flag being returned cannot take it");
  ev = r.Step(27, {P(6, 2, 45, 0), P(7, 1, 40, 0)});  // the returner stepped out (5 m)
  Check(Has(ev, kTaken, 2) && r.flags[1].carrier == 7, "its team gone from the zone: the enemy takes it");
  // A flag at home is not held by its team standing at it.
  r.Reset();
  ev = r.Step(28, {P(6, 2, 100, 0), P(7, 1, 100, 0)});
  Check(Has(ev, kTaken, 2) && r.flags[1].carrier == 7, "a flag at home is taken with its team beside it");
  r.Reset();

  // A dropped flag left alone goes home after 30 s, not before.
  r.Step(8, {P(1, 1, 100, 0)});
  r.Step(9, {P(1, 1, 40, 0, false)});
  ev = r.Step(38.9, {});
  Check(r.flags[1].state == kDropped, "still lying at 29.9 s");
  ev = r.Step(39.0, {});
  Check(Has(ev, kReturnedByTime, 2) && r.flags[1].state == kHome, "home by itself at 30 s");

  // A carrier seen 300 m away the next tick (a respawn): dropped where he was.
  r.jump = 40.0f;
  r.Step(70, {P(1, 1, 100, 0)});
  ev = r.Step(70.1, {P(1, 1, 400, 0)});
  Check(Has(ev, kDrop, 2) && r.flags[1].pos[0] == 100, "a respawn far away drops it where he was");
  // A carrier who leaves the server, or changes team: dropped.
  r.Reset();
  r.Step(80, {P(1, 1, 100, 0)});
  ev = r.Step(81, {});
  Check(Has(ev, kDrop, 2), "a carrier gone from the server drops it");
  r.Reset();
  r.Step(90, {P(1, 1, 100, 0)});
  ev = r.Step(91, {P(1, 2, 100, 0)});
  Check(Has(ev, kDrop, 2), "a carrier who changes team drops it");
  // The dead take nothing; a player out of reach (4 m across, or 5 m up) neither.
  r.Reset();
  r.Step(100, {P(1, 1, 100, 0, false), P(2, 1, 104, 0)});
  Who high = P(3, 1, 100, 0);
  high.pos[1] = 5;
  r.Step(101, {high});
  Check(r.flags[1].state == kHome, "the dead, the far and the high take nothing");

  // The drop key: the flag lies where he stands; he cannot take it again for 3 s, a team mate can.
  r.Reset();
  r.Step(110, {P(1, 1, 100, 0)});
  Who drop = P(1, 1, 101, 0);
  drop.wants_drop = true;
  ev = r.Step(110.1, {drop});
  Check(Has(ev, kDrop, 2) && r.flags[1].state == kDropped && r.flags[1].pos[0] == 101 &&
            std::fabs(r.flags[1].pos[2] - 0.75f) < 1e-4f && r.flags[1].dropped_at == 110.1,
        "the drop key tosses it 0.75 m in front of him");
  r.Step(111, {P(1, 1, 101, 0)});
  Check(r.flags[1].state == kDropped, "the one who dropped it cannot take it again at once");
  ev = r.Step(113.2, {P(1, 1, 101, 0)});
  Check(Has(ev, kTaken, 2) && r.flags[1].carrier == 1, "he takes it again after 3 s");
  r.Reset();
  r.Step(114, {P(1, 1, 100, 0)});
  r.Step(114.1, {drop});
  ev = r.Step(114.2, {P(1, 1, 101, 0), P(2, 1, 101, 1)});
  Check(Has(ev, kTaken, 2) && r.flags[1].carrier == 2, "a team mate takes it up at once");
  // A first seat (the driver's): the flag drops where he got in; a driver takes no flag.
  r.Reset();
  r.Step(120, {P(1, 1, 100, 0)});
  Who driver = P(1, 1, 100, 2);
  driver.driving = true;
  ev = r.Step(120.1, {driver});
  Check(Has(ev, kDrop, 2) && r.flags[1].pos[2] == 2, "a carrier in a driver's seat drops it where he got in");
  r.Reset();
  driver.pos[2] = 0;
  r.Step(121, {driver});
  Check(r.flags[1].state == kHome, "a driver takes no flag");
  Who rider = P(3, 1, 100, 0);  // a passenger (not driving) takes it
  ev = r.Step(122, {rider});
  Check(Has(ev, kTaken, 2), "a passenger takes it");
  // A gunner's or a passenger's seat (or a stationary gun's): he keeps it, and it is marked as seated (on his back).
  rider.seated = true, rider.pos[0] = 90;
  ev = r.Step(123, {rider});
  Check(!Has(ev, kDrop, 2) && r.flags[1].state == kCarried && r.flags[1].carrier_seated,
        "a carrier in a gunner's seat keeps it, seated");
  rider.seated = false, rider.pos[0] = 88;
  r.Step(124, {rider});
  Check(r.flags[1].state == kCarried && !r.flags[1].carrier_seated, "out of the seat: carried on foot again");

  // The 2 m zone, and team mates in it speeding the return (each counted whole, up to 3: 1, 2, 3 s of the 10 a second).
  Rules z;
  z.flags[0].team = 1, z.flags[1].team = 2;
  z.flags[1].home[0] = 100;
  z.jump = 1.0e6f;
  z.Reset();
  z.Step(200, {P(1, 1, 100, 0)});
  z.Step(200.05, {P(1, 1, 50, 0)});
  z.Step(200.1, {P(1, 1, 50, 0, false)});  // dropped at 50
  z.Step(201, {P(2, 2, 52.1f, 0)});
  z.Step(205, {P(2, 2, 52.1f, 0)});
  Check(z.flags[1].ReturnProgress() == 0, "2.1 m from it: outside the 2 m zone");
  z.Step(206, {P(2, 2, 51.9f, 0)});
  z.Step(208, {P(2, 2, 51.9f, 0)});
  Check(std::fabs(z.flags[1].ReturnProgress() - 0.2f) < 1e-3f && z.flags[1].returners == 1, "one in the zone: 2 s of 10");
  z.Step(210, {P(2, 2, 51.9f, 0), P(3, 2, 50, 1.5f)});
  Check(std::fabs(z.flags[1].ReturnProgress() - 0.6f) < 1e-3f && z.flags[1].returners == 2,
        "two in the zone: 2 s at 200 %");
  std::vector<Who> seven;
  for (uint32_t i = 0; i < 7; ++i) seven.push_back(P(10 + i, 2, 50, 0.3f * float(i)));
  z.Step(211, seven);
  Check(std::fabs(z.flags[1].ReturnProgress() - 0.9f) < 1e-3f && z.flags[1].returners == 7,
        "seven in the zone: counted as three, 1 s at 300 %");
  ev = z.Step(211.3, seven);
  Check(!Has(ev, kReturned, 2) && z.flags[1].state == kDropped, "not yet at 99 %");
  ev = z.Step(211.34, seven);
  Check(Has(ev, kReturned, 2) && z.flags[1].state == kHome, "returned once it reaches 100 %");

  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
