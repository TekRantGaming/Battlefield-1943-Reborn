// Capture the Flag's rules as our patches leave them (ctf_rules.h, patches 0160 and later): bots, and the flag that a real
// player takes off one. Reborn's own test of the rules (tools/ctf_rules_test.cpp) is built and run beside it, by
// ctf_rules.py. No game and no window.
#include <cstdio>
#include <string>
#include <vector>

#include "ctf_rules.h"

using namespace bf1943::ctf;

static int failures = 0, checks = 0;
static void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) ++failures, std::printf("FAIL  %s\n", what);
}

static Who Player(uint32_t id, int team, float x, bool asks = false) {
  Who w;
  w.id = id, w.team = team, w.alive = true, w.name = "p" + std::to_string(id), w.wants_take = asks;
  w.pos[0] = x;
  return w;
}
static Who Bot(uint32_t id, int team, float x, bool asks = false) {
  Who w = Player(id, team, x, asks);
  w.bot = true;
  return w;
}

// The US flag at 0, Japan's at 100.
static Rules Fresh() {
  Rules r;
  r.flags[0].team = 1, r.flags[1].team = 2;
  r.flags[1].home[0] = 100;
  r.Reset();
  return r;
}

int main() {
  // A bot takes a flag when it asks, and not by walking over it.
  Rules r = Fresh();
  r.Step(0, {Bot(7, 1, 100)});
  Check(r.flags[1].state == kHome, "a bot that does not ask takes nothing");
  auto events = r.Step(0.1, {Bot(7, 1, 100, true)});
  Check(events.size() == 1 && events[0].kind == kTaken && events[0].from.empty() && r.flags[1].carrier == 7 &&
            r.flags[1].carrier_bot,
        "a bot that asks takes it, and the flag knows that a bot has it");

  // A real team mate beside it: nothing without the key, the flag at once with it.
  events = r.Step(0.2, {Bot(7, 1, 90), Player(1, 1, 91)});
  Check(events.empty() && r.flags[1].carrier == 7, "a player beside the bot without the use key: the bot keeps it");
  events = r.Step(0.3, {Bot(7, 1, 90), Player(1, 1, 95, true)});
  Check(events.empty() && r.flags[1].carrier == 7, "the key from 5 m away: the bot keeps it");
  events = r.Step(0.4, {Bot(7, 1, 90), Player(9, 2, 90, true)});
  Check(events.empty() && r.flags[1].carrier == 7, "a player of the flag's own team takes nothing off the bot");
  events = r.Step(0.5, {Bot(7, 1, 90), Bot(8, 1, 90, true)});
  Check(events.empty() && r.flags[1].carrier == 7, "a bot takes nothing off a bot");
  events = r.Step(0.6, {Bot(7, 1, 90), Player(1, 1, 93, true), Player(2, 1, 91, true)});
  Check(events.size() == 1 && events[0].kind == kTaken && events[0].name == "p2" && events[0].from == "p7" &&
            events[0].flag_team == 2 && r.flags[1].state == kCarried && r.flags[1].carrier == 2 && !r.flags[1].carrier_bot &&
            r.flags[1].pos[0] == 91,
        "with the key: the nearest player who asks has it at once, never on the ground");

  // A real player keeps it, whoever asks.
  events = r.Step(0.7, {Bot(7, 1, 91, true), Player(1, 1, 91, true), Player(2, 1, 91)});
  Check(events.empty() && r.flags[1].carrier == 2, "nobody takes the flag off a real player");
  events = r.Step(0.8, {Player(2, 1, 60)});
  events = r.Step(0.9, {Player(2, 1, 30)});
  events = r.Step(1.0, {Player(2, 1, 1)});
  Check(events.size() == 1 && events[0].kind == kCaptured && r.flags[1].state == kHome, "and he scores with it");

  // A driver takes nothing off a bot; one who is dead neither; one who carries a flag has no hand free.
  r = Fresh();
  r.Step(0, {Bot(7, 1, 100, true)});
  Who driver = Player(1, 1, 100, true);
  driver.driving = true;
  Who dead = Player(2, 1, 100, true);
  dead.alive = false;
  events = r.Step(0.1, {Bot(7, 1, 100), driver, dead});
  Check(events.empty() && r.flags[1].carrier == 7, "not from a driver's seat, and not dead");

  // Both ask for a flag in the same tick: the real player has it, whoever comes first in the list.
  r = Fresh();
  events = r.Step(0, {Bot(7, 1, 100, true), Player(1, 1, 101, true)});
  Check(events.size() == 1 && r.flags[1].carrier == 1 && !r.flags[1].carrier_bot, "a player before a bot at a flag");

  // The bot dies, or lets it go: the flag lies there, and nothing says any more that a bot has it.
  r = Fresh();
  r.Step(0, {Bot(7, 1, 100, true)});
  Who fallen = Bot(7, 1, 90);
  r.Step(0.1, {fallen});
  fallen.alive = false;
  events = r.Step(0.2, {fallen});
  Check(events.size() == 1 && events[0].kind == kDrop && r.flags[1].state == kDropped && !r.flags[1].carrier_bot,
        "a bot that dies drops it");
  Who again = Bot(7, 1, 90, true);
  r.Step(0.3, {again});
  Check(r.flags[1].carrier == 7, "a bot takes it up again from the ground");
  again.wants_take = false, again.wants_drop = true;
  r.Step(0.4, {again});
  again.wants_take = true, again.wants_drop = false;
  r.Step(0.5, {again});
  Check(r.flags[1].state == kDropped, "a bot that let it go waits its 3 seconds as everybody does");

  // A bot that carries it in a gunner's seat gives it up too.
  r = Fresh();
  r.Step(0, {Bot(7, 1, 100, true)});
  Who gunner = Bot(7, 1, 95);
  gunner.seated = true;
  events = r.Step(0.1, {gunner, Player(1, 1, 96, true)});
  Check(events.size() == 1 && r.flags[1].carrier == 1 && !r.flags[1].carrier_seated, "off a bot in a seat");

  // An empty server, and only bots.
  events = r.Step(5, {});
  Check(events.size() == 1 && events[0].kind == kDrop, "nobody left: dropped");

  std::printf("Capture the Flag's rules with bots: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
