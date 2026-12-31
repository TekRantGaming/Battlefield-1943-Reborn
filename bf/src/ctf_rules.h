// Capture the Flag's rules, as BF1942 played them (decision D322; ctf.cpp runs them on the server). No game memory
// here: the server hands in the players' places each tick, and gets back what happened, so the rules can be checked
// on their own (tools/ctf_rules_test.cpp).
//
// BF1942's mode (its manual and the community's wikis; behaviour only, nothing of its code or data):
//   - a team's flag stands at its base; a player takes the other team's flag by running over it. Here, as the user
//     chose (14 Dec 2026: "we need a prompt with the use key to take or pickup the flag"), he takes it, at its base or
//     where it lies, by pressing the use key (Interact) within reach of it, as his game's prompt says (take_by_key);
//   - he scores by carrying it to his own team's flag, which must be at home;
//   - a carrier who dies (or leaves, or changes team) drops it where he was; his team mates may take it up again by
//     running over it. Here, as the user chose (12 Dec 2026: "the flag returns automatically in 1min instead of 30sec,
//     and the team that owns that flag has to be present within a 3m zone for 10sec to successfully return it to
//     their base"), the flag's own team sends it home by staying within 3 m of it for 10 s on end (BF1942 sent it
//     home at a touch), and left alone it goes home by itself after 30 s (60 s until the user, 14 Dec 2026: "reduce the auto-return timer
//     back down to 30sec"). Since 13 Dec 2026 the zone is 2 m around
//     it, and each more of its team there speeds the return (return_speedup, up to return_most players); since
//     14 Dec, while one of its team stands in that zone the other team cannot take it;
//   - the carrier (the user's choices, 12 and 13 Dec 2026, as Halo plays its flag: "the capturer can't use a weapon
//     while holding the flag"): he has no weapon and cannot sprint (his own game, ctf.cpp CarrierInput); he drops the
//     flag with the weapon switch, tossed `toss` in front of him (his game asks the host: the drop key), and he may ride in a
//     vehicle's other seats but not drive it (the user, 14 Dec 2026: "players with the flag can get in passenger or
//     gunner seats, but cannot drive"): its first seat (the driver's or pilot's) drops the flag where he got in; a
//     stationary gun's one seat is a gunner's (ctf.cpp tells them by the vehicle's class). A player in a first seat takes no flag, and the one who dropped a flag cannot take it again for
//     kRetakeSeconds (he stands on it);
//   - the team with more captures wins (here: the captures to win, or the time limit, match_rules.cpp);
//   - bots play it too (TekRantGaming, 28 Dec 2026): a bot may take a flag at any time, but "if a real player goes up to
//     that bot carrying the flag, they should be able to take the flag off of the bot": a real team mate within
//     hand_reach of a bot that carries it gets it with the use key, at once and without it touching the ground. No bot
//     gets a flag that a real player carries, and where a bot and a real player ask for a flag in one tick the player
//     has it.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace bf1943::ctf {

enum State : uint8_t { kHome = 0, kCarried = 1, kDropped = 2 };
enum EventKind : uint8_t { kTaken = 1, kDrop = 2, kReturned = 3, kReturnedByTime = 4, kCaptured = 5 };

struct Who {
  uint32_t id = 0;   // the server's player object
  std::string name;  // as players see it
  int team = 0;      // 1 US, 2 Japan
  bool alive = false;
  float pos[3] = {};  // his soldier's (or his vehicle's) place
  float fwd[3] = {0, 0, 1};  // the way he faces (his soldier's, or his vehicle's)
  bool driving = false;     // in a vehicle's first seat (the driver's or pilot's; not a stationary gun's)
  bool seated = false;      // in any seat of a vehicle or a gun
  bool wants_drop = false;  // his game asked to drop the flag he carries (the drop key)
  bool wants_take = false;  // his game asked to take a flag within reach (the use key, Interact), a moment ago
  bool bot = false;         // the server's own player (bots.cpp)
};

struct Flag {
  int team = 0;  // the team the flag belongs to (1 US, 2 Japan)
  float home[3] = {};
  State state = kHome;
  float pos[3] = {};  // where it is now: home, the carrier's place, or where it lies
  uint32_t carrier = 0;
  std::string carrier_name;
  bool carrier_seated = false;  // its carrier sits in a vehicle or a gun (his game shows the flag on his back)
  bool carrier_bot = false;     // its carrier is a bot: a real team mate may take it off it
  double dropped_at = 0;  // seconds (the caller's clock)
  float return_progress = 0;    // how far its own team has returned it, 0 to 1 (0 again when the zone is left empty)
  double return_at = -1;        // the tick that last added to it (-1: no one of its team in the zone)
  int returners = 0;            // its team in the zone now
  uint32_t dropped_by = 0;      // who last dropped it by the key or a vehicle's first seat (he may not take it again
  double retake_after = 0;      // before this)
  // How far its return is, 0 to 1 (0 while no one of its team is in the zone).
  float ReturnProgress() const {
    if (state != kDropped) return 0;
    return return_progress < 0 ? 0 : return_progress > 1 ? 1 : return_progress;
  }
  void ClearReturn() { return_progress = 0, return_at = -1, returners = 0; }
};

struct Event {
  EventKind kind;
  int flag_team;     // whose flag
  std::string name;  // the player who did it ("" for a return by time)
  int team;          // that player's team (0 for a return by time)
  std::string from = {};  // kTaken: the bot he took it off ("" from its base or the ground)
};

struct Rules {
  float reach = 3.0f;          // metres across the ground a player must come to a flag
  float reach_up = 4.0f;       // and up or down
  float hand_reach = 4.0f;     // to a bot that carries it: more, for the bot runs on while the ask is under way
  bool take_by_key = true;     // a flag is taken only by a player whose game asked (the use key); false: by a touch
  float jump = 40.0f;          // a carrier's place moving farther in a tick: a respawn, not a run
  double return_seconds = 30;  // a dropped flag left alone goes home after this
  float return_reach = 2.0f;   // the zone around a dropped flag where its own team returns it (metres from it; the
                               // user, 13 Dec 2026, first 0.5 m, then "Widen to 2 m" so five can stand in it)
  double return_hold = 10;     // seconds one player of its team must stay in that zone, on end
  // Each more of its team in the zone returns it faster (the user, 13 Dec 2026: "1 player in zone = normal time, with
  // an increase of % return time speedup per additional team mate in circle with them, up to a max of 5 players"):
  // the rate is 1 + return_speedup x (players - 1), the players counted up to return_most (5 until the user, 14 Dec
  // 2026: "with an increase with up to 3 players instead").
  // Since 14 Dec 2026 each player counts whole (the user: "1 player = 1sec at a time, 2 player = 2sec at a time, 3
  // player = 3sec at a time"): the rate is the players in the zone, up to three.
  float return_speedup = 1.0f;
  int return_most = 3;
  double retake_seconds = 3;   // a player who let a flag go (the key, a first seat) may not take it again so soon
  float toss = 0.75f;          // the drop key tosses the flag this far in front of him (the user, 13 Dec 2026: "about
                               // 0.5-1m in front of the carrier, which is roughly how Halo does it")
  Flag flags[2];               // [0] the US's, [1] Japan's

  static bool Near(const float a[3], const float b[3], float across, float up) {
    const float dx = a[0] - b[0], dz = a[2] - b[2];
    return dx * dx + dz * dz <= across * across && std::fabs(a[1] - b[1]) <= up;
  }

  void Reset() {
    for (Flag& f : flags) {
      f.state = kHome, f.carrier = 0, f.carrier_name.clear(), f.carrier_seated = false, f.dropped_at = 0;
      f.carrier_bot = false;
      f.ClearReturn();
      f.dropped_by = 0, f.retake_after = 0;
      for (int i = 0; i < 3; ++i) f.pos[i] = f.home[i];
    }
  }
  Flag& Of(int team) { return flags[team == 2 ? 1 : 0]; }

  // One tick: what happened, in order. A capture's event carries the scoring player's team; the caller takes a
  // ticket from the flag's team for it.
  std::vector<Event> Step(double now, const std::vector<Who>& players) {
    std::vector<Event> out;
    auto find = [&](uint32_t id) -> const Who* {
      for (const Who& w : players)
        if (w.id == id) return &w;
      return nullptr;
    };
    auto send_home = [&](Flag& f) {
      f.state = kHome, f.carrier = 0, f.carrier_name.clear(), f.carrier_seated = false, f.carrier_bot = false;
      f.ClearReturn();
      for (int i = 0; i < 3; ++i) f.pos[i] = f.home[i];
    };
    auto carries = [&](uint32_t id) {
      for (const Flag& g : flags)
        if (g.state == kCarried && g.carrier == id) return true;
      return false;
    };
    // Carriers first: still carrying, or the flag dropped where he was.
    for (Flag& f : flags) {
      if (f.state != kCarried) continue;
      const Who* c = find(f.carrier);
      const bool moved_far = c && c->alive && !Near(c->pos, f.pos, jump, 1.0e6f);
      const bool let_go = c && c->alive && !moved_far && (c->wants_drop || c->driving);
      if (!c || !c->alive || c->team == f.team || c->team == 0 || moved_far || let_go) {
        out.push_back({kDrop, f.team, f.carrier_name, 3 - f.team});
        f.state = kDropped, f.dropped_at = now, f.carrier = 0, f.carrier_seated = false, f.carrier_bot = false;
        f.ClearReturn();
        f.carrier_name.clear();
        if (let_go) {
          for (int i = 0; i < 3; ++i) f.pos[i] = c->pos[i];  // where he got in, or in front of him (the key)
          const float len = std::sqrt(c->fwd[0] * c->fwd[0] + c->fwd[2] * c->fwd[2]);
          if (c->wants_drop && !c->driving && len > 1e-3f)
            f.pos[0] += c->fwd[0] / len * toss, f.pos[2] += c->fwd[2] / len * toss;
          f.dropped_by = c->id, f.retake_after = now + retake_seconds;
        }
        continue;  // (it lies at its last place, f.pos)
      }
      for (int i = 0; i < 3; ++i) f.pos[i] = c->pos[i];
      f.carrier_seated = c->seated;
      f.carrier_bot = c->bot;
      if (!c->bot) continue;
      // A real team mate beside a bot that carries it takes it over: the nearest who asks.
      const Who* next = nullptr;
      float nearest = 0;
      for (const Who& w : players) {
        if (w.bot || !w.wants_take || !w.alive || w.driving || w.team != c->team || carries(w.id)) continue;
        if (!Near(w.pos, f.pos, hand_reach, reach_up)) continue;
        const float dx = w.pos[0] - f.pos[0], dz = w.pos[2] - f.pos[2], d = dx * dx + dz * dz;
        if (!next || d < nearest) next = &w, nearest = d;
      }
      if (!next) continue;
      out.push_back({kTaken, f.team, next->name, next->team, f.carrier_name});
      f.carrier = next->id, f.carrier_name = next->name, f.carrier_seated = next->seated, f.carrier_bot = false;
      for (int i = 0; i < 3; ++i) f.pos[i] = next->pos[i];
    }
    // A dropped flag left alone too long goes home.
    for (Flag& f : flags)
      if (f.state == kDropped && now - f.dropped_at >= return_seconds) {
        send_home(f);
        out.push_back({kReturnedByTime, f.team, "", 0});
      }
    // Touches: a flag at home or lying taken by the other team; a lying one sent home by its own team staying near
    // it long enough. While one of its team stands in its zone, the other team cannot take it (the user, 14 Dec
    // 2026: "If any team member of their own flag's circle, which would put it into it's returning state, an
    // opposing team's player cannot pick it up").
    for (Flag& f : flags) {
      if (f.state == kCarried) continue;
      const float* at = f.state == kHome ? f.home : f.pos;
      const Who* returner = nullptr;  // the first of its team in the return zone
      int in_zone = 0;
      if (f.state == kDropped)
        for (const Who& w : players)
          if (w.alive && w.team == f.team && Near(w.pos, at, return_reach, reach_up)) {
            if (!returner) returner = &w;
            ++in_zone;
          }
      bool taken = false;
      for (size_t n = 0; n < players.size() * 2; ++n) {  // the real players first, then the bots
        const Who& w = players[n % players.size()];
        if (w.bot != (n >= players.size())) continue;
        if (in_zone > 0) break;  // held by its team
        if (!w.alive || (w.team != 1 && w.team != 2) || w.team == f.team) continue;
        if (!Near(w.pos, at, reach, reach_up) || w.driving) continue;
        if (take_by_key && !w.wants_take) continue;  // within reach, but no use key pressed
        if (w.id == f.dropped_by && now < f.retake_after) continue;
        if (carries(w.id)) continue;  // one flag a player (the only other one is his own team's)
        f.state = kCarried, f.carrier = w.id, f.carrier_name = w.name, f.carrier_seated = w.seated, f.carrier_bot = w.bot;
        f.ClearReturn();
        for (int i = 0; i < 3; ++i) f.pos[i] = w.pos[i];
        out.push_back({kTaken, f.team, w.name, w.team});
        taken = true;
        break;
      }
      if (taken || f.state != kDropped) continue;
      if (!returner) {
        f.ClearReturn();  // the zone left empty: the return starts over
        continue;
      }
      f.returners = in_zone;
      if (f.return_at >= 0 && return_hold > 0) {
        const int counted = in_zone < return_most ? in_zone : return_most;
        f.return_progress += float((now - f.return_at) / return_hold * (1.0 + return_speedup * (counted - 1)));
      }
      f.return_at = now;
      if (f.return_progress >= 1.0f - 1e-5f) {
        send_home(f);
        out.push_back({kReturned, f.team, returner->name, returner->team});
      }
    }
    // Captures: a carrier at his own flag, while it is at home.
    for (Flag& f : flags) {
      if (f.state != kCarried) continue;
      const Flag& own = Of(3 - f.team);
      if (own.state != kHome || !Near(f.pos, own.home, reach, reach_up)) continue;
      out.push_back({kCaptured, f.team, f.carrier_name, 3 - f.team});
      send_home(f);
    }
    return out;
  }
};

}  // namespace bf1943::ctf
