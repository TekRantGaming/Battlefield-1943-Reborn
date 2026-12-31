// The test of the fences, the refresh of the screen with the game's frame limit, the gamma table, and when a frame begins.
// No game is needed.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "bf/reborn/frame_beat.h"
#include "platform/core/threads/host_sleep.h"

#include "../src/fences.h"
#include "../src/gamma.h"
#include "../src/late_begin.h"
#include "../src/moment_wait.h"
#include "../src/refresh.h"
#include "../src/screen_clock.h"

// Nothing waits here: Reborn's part of the rule is only asked for its numbers.
void bf::platform::threads::host_sleep_for_us(std::uint64_t) {}

namespace {

using namespace bf::sync;
using State = Fences::State;

int g_checks = 0, g_failed = 0;

void check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failed;
  std::printf("FAILED: %s\n", what.c_str());
}

void test_numbers() {
  Fences f;
  check(f.next() == 3 && f.done() == 1, "the first number is 3");
  check(f.look(0).state == State::kPassed && f.look(1).state == State::kPassed, "a resource never used waits for nothing");
  check(f.look(3).state == State::kNext, "the next number is known as that");
  check(f.make(100) == 3 && f.make(100) == 5 && f.make(250) == 7 && f.next() == 9, "each is 2 above the one before");
  check(f.look(3).state == State::kMade && f.look(3).place == 100, "a number names its place");
  check(f.look(7).state == State::kMade && f.look(7).place == 250, "the newest too");
  check(f.look(9).state == State::kNext, "and the next is still open");
  f.reached(5);
  check(f.done() == 5 && f.look(3).state == State::kPassed && f.look(5).state == State::kPassed,
        "with one, all before it have passed");
  check(f.look(7).state == State::kMade, "but not the one after it");
  f.reached(3);
  check(f.done() == 5, "it never goes back");
  f.reached(9);
  check(f.done() == 5 && f.look(9).state == State::kNext, "what nobody made does not pass");
  f.reached(11);
  check(f.done() == 5, "nor what is further ahead");
}

// The library's own words for it: next - fence >= next - done.
void test_old_numbers() {
  Fences f;
  constexpr uint32_t kMade = 3 * Fences::kKept;
  for (uint32_t i = 0; i < kMade; ++i) f.make(1000 + i);
  const uint32_t oldest = f.next() - Fences::kKept * kFenceStep;
  check(f.look(oldest).place == 1000 + kMade - Fences::kKept, "the oldest that is kept has its own place");
  check(f.look(3).state == State::kMade && f.look(3).place == f.look(oldest).place,
        "one older than all kept gets the oldest's place, which lies behind its own");
  bool right = true;
  for (uint32_t i = 0; i < Fences::kKept; ++i) right &= f.look(oldest + i * kFenceStep).place == 1000 + kMade - Fences::kKept + i;
  check(right, "all kept have their own");
  f.reached(f.next() - kFenceStep);
  check(f.look(3).state == State::kPassed && f.done() == f.next() - kFenceStep, "the newest passed, so all did");
}

void test_threads() {
  Fences f;
  constexpr uint32_t kEach = 20000;
  std::atomic<bool> back{false}, wrong{false}, over{false};
  std::vector<std::thread> threads;
  for (uint32_t t = 0; t < 3; ++t) {
    threads.emplace_back([&] {
      uint32_t before = 0;
      while (!over) {
        const uint32_t done = f.done(), next = f.next();
        if (done < before || next < done) back = true;
        before = done;
        const Fences::Look look = f.look(done + kFenceStep);
        if (look.state == State::kMade) {
          if (look.place < (done - 1) / kFenceStep) wrong = true;
          f.reached(done + kFenceStep);
        }
      }
    });
  }
  std::vector<std::thread> makers;
  std::atomic<uint64_t> place{0};
  std::mutex order;
  for (uint32_t t = 0; t < 2; ++t) {
    makers.emplace_back([&] {
      for (uint32_t i = 0; i < kEach; ++i) {
        std::lock_guard<std::mutex> hold(order);
        f.make(place++);
      }
    });
  }
  for (std::thread& t : makers) t.join();
  over = true;
  for (std::thread& t : threads) t.join();
  check(f.next() == kFirstFence + 2 * kEach * kFenceStep, "two threads made all their numbers");
  check(!back, "the last that passed never went back");
  check(!wrong, "a number never has a place of an older one");
}

void test_settings() {
  check(swap_interval(0) == 1 && swap_interval(1) == 1, "the default and ONE: every refresh");
  check(swap_interval(2) == 2 && swap_interval(4) == 3, "TWO and THREE");
  check(swap_interval(0x80000000u) == 0, "IMMEDIATE: at once");
  check(swap_threshold(100u << 23) == 100 && swap_threshold(0x807FFFFFu) == 0, "the threshold is bits 23 to 29");
}

void test_refresh() {
  constexpr uint64_t kMs = 1'000'000, k60 = 16'666'667, k120 = 8'333'333;
  Refresh r;
  r.rate(k60, 5 * kMs);
  check(r.at(5 * kMs).count == 0 && r.at(5 * kMs).percent == 1, "it begins with the first call");
  check(r.at(0).count == 0, "a time before it is no trouble");
  check(r.at(5 * kMs + k60 - 1).count == 0 && r.at(5 * kMs + k60 - 1).percent == 100, "the end of the first");
  check(r.at(5 * kMs + k60).count == 1 && r.at(5 * kMs + 60 * k60).count == 60, "60 in a second");
  check(r.time_of(3) == 5 * kMs + 3 * k60 && r.at(r.time_of(3)).count == 3, "and back again");
  const uint64_t then = r.time_of(10) + 3 * kMs;
  r.rate(k120, then);
  check(r.at(then).count == 10, "a new rate keeps the count");
  check(r.time_of(12) == r.time_of(10) + 2 * k120, "and counts on with its own");
  r.rate(k120, then + kMs);
  check(r.time_of(12) == r.time_of(10) + 2 * k120, "the same rate again changes nothing");
}

// The game's lock at 30: each frame stays two refreshes, whatever it took, as long as it is in time.
void test_pace() {
  constexpr uint32_t kThreshold = 100;
  Pace p;
  check(p.target({7, 50}, 2, kThreshold) == 7 && p.at_once(), "the first frame does not wait");
  check(p.target({8, 20}, 2, kThreshold) == 9 && !p.at_once(), "the next stays until its second refresh");
  check(p.target({9, 90}, 2, kThreshold) == 11 && !p.at_once(), "and so on");
  check(p.target({14, 30}, 2, kThreshold) == 14 && p.at_once(), "a late one is shown at once");
  check(p.target({15, 1}, 2, kThreshold) == 16, "and the count goes on from there");
  Pace strict;
  strict.target({7, 50}, 2, 0);
  check(strict.target({20, 30}, 2, 0) == 21 && !strict.at_once(),
        "with a threshold of 0 a late one waits for the next refresh");
  Pace none;
  none.target({3, 1}, 0, 0);
  bool at_once = true;
  for (uint64_t i = 0; i < 50; ++i) at_once &= none.target({3 + i / 7, uint32_t(1 + i)}, 0, 0) == 3 + i / 7 && none.at_once();
  check(at_once, "without a lock no frame waits");
}

void test_gamma() {
  uint32_t table[256];
  game_gamma(table);
  check(table[0] == 0 && table[255] == (1023u << 20 | 1023u << 10 | 1023u), "black and white stay as they are");
  bool gray = true, rising = true;
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t level = table[i] & 1023;
    gray &= table[i] == (level << 20 | level << 10 | level);
    rising &= i == 0 || level >= (table[i - 1] & 1023);
  }
  check(gray, "the three colors are alike");
  check(rising, "it never falls");
  // What the library's own code gave.
  check(table[64] == 0x0C1304C1 && table[128] == 0x1CE739CE && table[192] == 0x2E5B96E5, "three of its values");
}

// ---- when a frame begins ----

// The three that work at a frame one behind the other: the game, our drawing thread, the graphics card. Milliseconds.
struct Scene {
  double first = 0;  // from the frame's beginning to its first draw
  double game = 0, ours = 0, card = 0;
  double unrest = 0.05;   // how much each of them differs from frame to frame
  double hitches = 0;     // the part of the frames in which the game takes 5 to 25 ms more
};
struct Pace3 {
  double fps = 0, answer = 0, slowest = 0;  // from a frame's beginning to its picture: the middle, and the slowest 1%
  double gap = 0;                           // the slowest 1% of the times between two pictures
  double repeated = 0;                      // with V-Sync: so many of a hundred pictures stand longer than a refresh
  double uneven = 0;                        // and so many for another number of refreshes than most of them do
  double hurried = 0;                       // of a hundred frames so many begin well before their turn or behind it
  std::vector<double> ends;                 // when each picture came
};

// With V-Sync: the time between two refreshes of the screen, how many pictures the driver holds in line beside the three
// that are drawn into (NVIDIA's for Windows holds four more), and how long before its refresh a picture must be done.
struct Screen {
  double refresh = 0;  // 0: without V-Sync
  int line = 4;
  double guard = 1.0;
  double late_word = 0;  // the part of the pictures of which the word comes 3 to 12 ms late, as on a PC that is full
  std::function<double(int)> limit = {};  // Reborn's frame limit at a frame: its time for one, 0 without
  bool follows = false;  // it shows each picture when it is done, but no sooner than a refresh after the one before
  double longest = 0;    // and when none came for so long it shows the last one again, and the next has to wait for that. 0: never
  bool silent = false;   // the driver has no word of the pictures. The system tells when the screen refreshes
  bool left_out = false;  // the driver leaves V-Sync out, as a player can set there: a picture is shown when it is done
  bool hasty = false;     // with a word that comes late the driver gives the next picture's too, before the card is through with it
  double stalls = 0;      // the part of the pictures that the driver hands to the screen 3 to 7 ms late
  double stall_most = 7;  // or up to this
  bool kept = true;       // LateBegin::keep, and its `more`
  bool more = true;
  uint32_t least = 0;
  // Where the limit's own clock counts it waits in front of the frame (Reborn's frame_beat::Work), with the rule or, for a card
  // that has no rule, without it.
  bool front = false, front_alone = false;
};
template <typename SceneOf>
Pace3 play(SceneOf scene_of, bool late, const Screen& screen = {}, int frames = 6000) {
  const double refresh = screen.refresh;
  std::mt19937 random(7);
  std::normal_distribution<double> normal(0, 1);
  std::uniform_real_distribution<double> even(0, 1);
  struct Seen {
    double begun = 0, swapped = 0, submitted = 0, done = 0, shown = 0, played = 0, held = 0, held_to = 0;
    double asked = 0, asked_to = 0;  // our thread waited for a picture to draw into
    double worked = 0, drew = 0;     // what the card worked on it, without its waits, and what our thread did
    double heard = 0;                // when the rule hears of the picture
    bool told_submit = false, told_done = false, told_worked = false, told_shown = false;
  };
  std::map<int, Seen> all;
  LateBegin rule;
  if (refresh > 0) rule.screen_rate(std::floor(1000 / refresh + 0.02));  // as Windows has it, 59 for 59.94
  std::vector<double> answers, ends, begins;
  double now = 0, ours_free = 0, card_free = 0;
  double due = 0;  // the limit's own clock
  bf::reborn::frame_beat::Work work, others;
  std::mt19937 wakes(11);
  double refreshed = 1, refresh_heard = refresh + 0.2;  // the number of the next refresh that is told, and when
  if (screen.silent) rule.line(8);
  rule.keep(screen.kept, screen.least, screen.more ? LateBegin::kMoreMost : screen.least);
  std::mt19937 stops(5);
  for (int k = 1; k <= frames; ++k) {
    const Scene s = scene_of(k);
    const auto about = [&](double ms) { return std::max(0.05, ms * (1 + s.unrest * normal(random))); };
    Seen& f = all[k];
    f.begun = now;
    rule.begun(uint64_t(k), now);
    const double first = about(s.first), ours = about(s.ours), card = about(s.card);
    const double game = about(s.game) + (even(random) < s.hitches ? 5 + 20 * even(random) : 0);
    f.swapped = now + std::max(game, first);
    work.add(f.swapped - now);
    if (k > 3 && all[k - 3].worked > 0) others.add(std::max(all[k - 3].worked, all[k - 3].drew));
    double in_front = 0;  // no sooner than this the limit lets the next frame begin
    if (const double limit = screen.limit ? screen.limit(k) : 0; limit > 0) {
      if (f.swapped > due + limit) due = f.swapped;
      const double at = late ? rule.limited(uint64_t(k), f.swapped, limit) : 0;
      if (at > 0) due = at;
      f.swapped = std::max(f.swapped, due);
      due += limit;
      if ((late ? screen.front : screen.front_alone) && at <= 0 && work.lead() > 0) in_front = due - std::max(work.lead(), others.lead());
    }
    // Our thread gives the card a frame in nine parts. The last cannot come before the game ended the frame.
    constexpr int kParts = 9;
    const double from = std::max(ours_free, now + first);
    f.asked = std::max(from + ours, f.swapped + 0.2);
    // The screen has three pictures. One is free once the picture before the last one is on it, or in the driver's line.
    const int free = k - 2 - screen.line;
    f.asked_to = refresh > 0 && free > 0 ? std::max(f.asked, all[free].shown) : f.asked;
    const double to = f.asked_to;
    for (int i = 1; i <= kParts; ++i) card_free = std::max(card_free, from + (to - from) * i / kParts) + card / kParts;
    f.submitted = to;
    f.done = f.shown = card_free;
    if (refresh > 0) {
      const double soonest = f.done + screen.guard + (even(stops) < screen.stalls ? 3 + (screen.stall_most - 3) * even(stops) : 0);
      f.shown = std::max(screen.follows ? soonest : std::ceil(soonest / refresh) * refresh, k > 1 ? all[k - 1].shown + refresh : 0);
      for (double again = k > 1 && screen.follows && screen.longest > 0 ? all[k - 1].shown + screen.longest : 1e300; again < f.shown; again += screen.longest)
        f.shown = std::max(f.shown, again + refresh);
      if (screen.left_out) f.shown = soonest;
    }
    if (f.heard = f.shown; even(random) < screen.late_word) f.heard += (3 + 9 * even(random)) * (screen.hasty ? 0.25 : 1);
    if (screen.hasty && k > 1 && all[k - 1].heard > all[k - 1].shown && f.submitted < all[k - 1].heard)
      f.heard = std::min(f.heard, all[k - 1].heard);
    // Then it waits until the card is through with the frame two back, and with V-Sync until a picture is free again.
    const double two_back = k > 2 ? std::max(all[k - 2].done, refresh > 0 && free > 0 ? all[free].shown : 0) : 0;
    f.held = to;
    f.held_to = std::max(to, two_back);
    ours_free = f.played = f.held_to + 0.05;
    // The game goes on when the frame before this one was drawn.
    now = std::max(f.swapped, k > 1 ? all[k - 1].played : 0);
    f.worked = card, f.drew = ours;
    // Tells the rule all that has happened until now, and gives back when the next thing will.
    const auto tell = [&] {
      double next = 1e300;
      const auto once = [&](bool& told, double at, auto&& say) {
        if (told) return;
        if (at > now) next = std::min(next, at);
        else told = true, say();
      };
      for (int j = std::max(1, k - 12); j <= k; ++j) {
        Seen& g = all[j];
        once(g.told_submit, g.submitted, [&] {
          rule.held(uint64_t(j), g.asked, g.asked_to);
          rule.submitted(uint64_t(j), g.submitted);
          rule.held(uint64_t(j) + 1, g.held, g.held_to);
        });
        once(g.told_done, g.done, [&] { rule.done(uint64_t(j), g.done); });
        // The card's own word for a frame is read when our thread is through with the next one.
        once(g.told_worked, j < k ? std::max(g.done, all[j + 1].played) : 1e300, [&] { rule.worked(g.worked); });
        if (refresh > 0 && (!screen.silent || screen.follows))
          once(g.told_shown, std::max(g.heard, g.done), [&] {
            // As the program does: a word that came before the card was through is not the picture's own.
            const double at = g.heard < g.done ? rule.refresh_after(g.done) : g.heard;
            screen.silent ? rule.refreshed(g.heard) : rule.shown(uint64_t(j), at);
          });
      }
      for (; screen.silent && !screen.follows && refresh_heard <= now; ++refreshed) {
        rule.refreshed(refresh_heard);
        // The thread that waits for them is woken a little late, now and then by milliseconds.
        refresh_heard = (refreshed + 1) * refresh + (even(wakes) < screen.late_word ? 3 + 3 * even(wakes) : 0.1 + 0.3 * even(wakes));
      }
      return screen.silent && !screen.follows ? std::min(next, refresh_heard) : next;
    };
    double next = tell();
    // As the program waits (begin_wait): whatever the rule hears ends the wait when the frame should begin sooner.
    for (double at; (at = std::max(late ? rule.begins(uint64_t(k) + 1, now) : 0, in_front)) > now; next = tell()) now = std::min(at, next);
    all.erase(k - 16);
    if (k > 600) answers.push_back(f.shown - f.begun), ends.push_back(f.shown), begins.push_back(f.begun);
  }
  std::vector<double> gaps;
  for (size_t i = 1; i < ends.size(); ++i) gaps.push_back(ends[i] - ends[i - 1]);
  const auto slowest = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    double sum = 0;
    const size_t n = v.size() / 100;
    for (size_t i = v.size() - n; i < v.size(); ++i) sum += v[i];
    return sum / double(n);
  };
  Pace3 p;
  p.fps = 1000.0 * double(gaps.size()) / (ends.back() - ends.front());
  p.slowest = slowest(answers), p.gap = slowest(gaps);
  for (const double g : gaps) p.repeated += g > 1.5 * refresh ? 100.0 / double(gaps.size()) : 0;
  std::vector<double> middle = gaps;
  std::nth_element(middle.begin(), middle.begin() + middle.size() / 2, middle.end());
  for (const double g : gaps) p.uneven += std::abs(g - middle[middle.size() / 2]) > 0.4 * refresh ? 100.0 / double(gaps.size()) : 0;
  for (size_t i = 1; i < begins.size(); ++i)
    p.hurried += std::abs(begins[i] - begins[i - 1] - middle[middle.size() / 2]) > 0.4 * refresh ? 100.0 / double(gaps.size()) : 0;
  std::nth_element(answers.begin(), answers.begin() + answers.size() / 2, answers.end());
  p.answer = answers[answers.size() / 2];
  p.ends = std::move(ends);
  return p;
}

// Of a thousand pictures, so many stand so many milliseconds longer than the same ones do in the other run.
double later(const Pace3& now, const Pace3& before, double ms) {
  uint32_t n = 0;
  for (size_t i = 1; i < now.ends.size(); ++i)
    n += (now.ends[i] - now.ends[i - 1]) - (before.ends[i] - before.ends[i - 1]) > ms;
  return 1000.0 * n / double(now.ends.size());
}

void test_late_begin() {
  LateBegin none;
  check(none.begins(5, 100.0) == 100.0, "nothing waits while nothing is known");
  none.begun(4, 90), none.submitted(4, 95), none.done(4, 99);
  check(none.begins(5, 100.0) == 100.0 && none.known().lead == 0 && none.known().cost == 0, "nor while too little is known");
  {
    LateBegin steady;
    double at = 1000;
    for (uint64_t k = 1; k <= 40; ++k, at += 10) {
      steady.begun(k, at), steady.submitted(k, at + 4), steady.done(k, at + 14), steady.worked(10);
    }
    // Frame 40 began at 1390 and was done at 1404. The card has 41 from then on, if it had begun.
    check(std::abs(steady.known().lead - 4) < 1e-4 && std::abs(steady.known().cost - 10) < 1e-4,
          "it knows what the frames took");
    check(std::abs(steady.begins(41, 1395) - (1404 - 4 - 0.8)) < 1e-3, "a frame begins so that it comes just before the card is through");
    check(steady.begins(41, 1450) == 1450, "and at once when that moment is over");
    check(steady.begins(60, 1395) == 1395, "and when the newest frame that is done is too old");
    steady.held(41, 0, 5000);
    check(std::abs(steady.begins(41, 1395) - 1399.2) < 1e-3, "a wait for the card tells nothing about a frame that has not begun");
  }
  const auto same = [](Scene s) { return [s](int) { return s; }; };
  struct Case {
    const char* what;
    Scene scene;
    double answer, fps;  // at most so much of the time before, at least so much of the frame rate
  };
  const Case cases[] = {
      {"a fast PC, the card a little behind", {1.0, 2.1, 2.3, 4.2}, 0.55, 0.995},
      {"a weak card and a good processor", {1.5, 4.0, 3.0, 16.7}, 0.40, 0.99},
      {"a weak card, more unrest", {1.5, 4.0, 3.0, 16.7, 0.15}, 0.45, 0.985},
      {"a weak card and a slow processor", {4.0, 11.0, 8.0, 16.7}, 0.55, 0.99},
      {"all of them nearly even", {2.0, 5.0, 4.5, 5.5}, 0.70, 0.99},
      {"a weak card, now and then a long frame of the game", {1.5, 4.0, 3.0, 16.7, 0.05, 0.02}, 0.45, 0.985},
  };
  for (const Case& c : cases) {
    const Pace3 before = play(same(c.scene), false), after = play(same(c.scene), true);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, between two %5.1f  ->  %6.1f fps, %5.1f ms, %5.1f, %5.1f\n", c.what,
                before.fps, before.answer, before.slowest, before.gap, after.fps, after.answer, after.slowest, after.gap);
    check(after.answer <= before.answer * c.answer, std::string(c.what) + ": the picture answers sooner");
    check(after.fps >= before.fps * c.fps, std::string(c.what) + ": the frame rate stays");
  }
  {
    const Scene slow_game{3.0, 8.0, 5.0, 4.0};
    const Pace3 before = play(same(slow_game), false), after = play(same(slow_game), true);
    check(after.fps >= before.fps * 0.999 && after.answer <= before.answer * 1.001, "with the game as the limit nothing changes");
  }
  {
    // The scene changes every hundred frames.
    const auto turns = [](int k) { return Scene{1.5, 4.0, 3.0, k / 100 % 2 ? 16.7 : 9.0}; };
    const Pace3 before = play(turns, false), after = play(turns, true);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, between two %5.1f  ->  %6.1f fps, %5.1f ms, %5.1f, %5.1f\n",
                "a scene that changes", before.fps, before.answer, before.slowest, before.gap, after.fps, after.answer,
                after.slowest, after.gap);
    check(after.answer <= before.answer * 0.45 && after.fps >= before.fps * 0.99, "a scene that changes");
  }
  {
    // A shadow that is drawn in every second frame alone.
    const auto turns = [](int k) { return Scene{1.0, 2.1, 2.3, k % 2 ? 5.0 : 3.6}; };
    const Pace3 before = play(turns, false), after = play(turns, true);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, between two %5.1f  ->  %6.1f fps, %5.1f ms, %5.1f, %5.1f\n",
                "every second frame is heavier", before.fps, before.answer, before.slowest, before.gap, after.fps,
                after.answer, after.slowest, after.gap);
    check(after.answer <= before.answer * 0.65 && after.fps >= before.fps * 0.995, "every second frame is heavier");
  }
  {
    // With V-Sync the player looks from the sky down to the base again and again: the time to spare grows until the pictures
    // are in time.
    const auto turns = [](int k) { return k / 150 % 2 ? Scene{1.4, 4.0, 2.6, 6.5, 0.08} : Scene{0.7, 2.0, 1.2, 4.0, 0.08}; };
    const Pace3 before = play(turns, false, {1000.0 / 120}, 20000), after = play(turns, true, {1000.0 / 120}, 20000);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, twice %5.2f%%  ->  %6.1f fps, %5.1f ms, %5.1f, %5.2f%%\n",
                "V-Sync at 120, the sky and the base", before.fps, before.answer, before.slowest, before.repeated, after.fps,
                after.answer, after.slowest, after.repeated);
    check(after.answer <= before.answer * 0.33 && after.repeated <= before.repeated, "V-Sync at 120, the sky and the base");
  }
  {
    // Something holds the game at 60 pictures a second for a while, as a frame limit or a loading page does, and then lets
    // go. Each picture stood for two refreshes, and the rule must not go on as if that were one: it would hold the game at 60.
    const auto lets_go = [](int k) { return k / 600 % 2 ? Scene{1.0, 2.1, 2.3, 4.2} : Scene{0.1, 1000.0 / 60 - 0.3, 0.1, 4.2, 0.002}; };
    const Pace3 before = play(lets_go, false, {1000.0 / 120}, 12000), after = play(lets_go, true, {1000.0 / 120}, 12000);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, twice %5.2f%%  ->  %6.1f fps, %5.1f ms, %5.1f, %5.2f%%\n",
                "V-Sync at 120, held at 60 now and then", before.fps, before.answer, before.slowest, before.repeated, after.fps,
                after.answer, after.slowest, after.repeated);
    check(after.fps >= before.fps * 0.98, "V-Sync at 120, held at 60 now and then");
  }
  // With V-Sync and a frame limit there are two clocks. When the limit's time is a whole number of refreshes the pictures
  // keep to the screen's beat, and when it is not, or when the screen follows the pictures, the limit's own clock holds.
  const struct {
    const char* what;
    double hertz, limit;
    bool follows;
    double answer;  // at most this part of the time without the rule
    double fps, uneven;
    bool left_out = false;
  } limits[] = {
      {"a limit of 60 on a screen of 60", 60, 60, false, 0.55, 60, 0},
      {"a limit of 60 on a screen of 59.94", 59.94, 60, false, 0.15, 59.94, 0},
      {"a limit of 60 on a screen of 60.02", 60.02, 60, false, 0.70, 60.02, 0},
      {"a limit of 60 on a screen of 120", 120, 60, false, 0.50, 60, 0},
      {"a limit of 60 on a screen of 119.88", 119.88, 60, false, 0.55, 59.94, 0},
      {"a limit of 60 on a screen of 240", 240, 60, false, 0.55, 60, 0.1},
      {"a limit of 120 on a screen of 60", 60, 120, false, 0.15, 60, 0},
      {"a limit of 60 on a screen of 144", 144, 60, false, 0.60, 60, 100},
      {"a limit of 60 on a screen of 165", 165, 60, false, 0.60, 60, 100},
      {"a limit of 60 on a screen of 100", 100, 60, false, 0.60, 60, 100},
      {"a limit of 60 on a screen of 75", 75, 60, false, 0.63, 60, 100},
      {"a limit of 60, a screen of 120 that follows", 120, 60, true, 0.45, 60, 100},
      {"a limit of 60, a screen of 144 that follows", 144, 60, true, 0.45, 60, 100},
      {"a limit of 60, the driver leaves V-Sync out", 60, 60, false, 0.45, 60, 100, true},
      {"a limit of 60, the same on a screen of 120", 120, 60, false, 0.45, 60, 100, true},
      {"a limit of 120, the same on a screen of 60", 60, 120, false, 0.85, 120, 100, true},
  };
  for (const auto& l : limits) {
    Screen screen{1000 / l.hertz};
    screen.limit = [&](int) { return 1000 / l.limit; };
    screen.follows = l.follows, screen.left_out = l.left_out, screen.front = true;
    const auto scene = [](int) { return Scene{1.0, 2.1, 2.3, 4.2}; };
    const Pace3 before = play(scene, false, screen, 12000), after = play(scene, true, screen, 12000);
    std::printf("%-52s %6.2f fps, %5.1f ms, slowest 1%% %5.1f, uneven %5.2f%%  ->  %6.2f fps, %5.1f ms, %5.1f, %5.2f%%\n", l.what,
                before.fps, before.answer, before.slowest, before.uneven, after.fps, after.answer, after.slowest, after.uneven);
    check(after.answer <= before.answer * l.answer && std::abs(after.fps - l.fps) < 0.1 && after.uneven <= l.uneven, l.what);
  }
  // The same as a match has it: no two frames are the same, some words of the screen come late, and now and then the driver is.
  for (const char* const way : {"", ", hasty", ", no word"})
    for (const auto& l : limits) {
      if (l.follows || l.left_out) continue;
      Screen screen{1000 / l.hertz, 4, 1.0, 0.01};
      screen.limit = [&](int) { return 1000 / l.limit; };
      screen.front = true, screen.stalls = 0.004, screen.hasty = way[0] && way[2] == 'h', screen.silent = way[0] && way[2] == 'n';
      const auto scene = [](int) { return Scene{1.0, 2.1, 2.3, 4.2, 0.1}; };
      const Pace3 before = play(scene, false, screen, 12000), after = play(scene, true, screen, 12000);
      const std::string what = std::string(l.what) + way + ", unrest";
      std::printf("%-52s %6.2f fps, %5.1f ms, slowest 1%% %5.1f, uneven %5.2f%%  ->  %6.2f fps, %5.1f ms, %5.1f, %5.2f%%\n", what.c_str(),
                  before.fps, before.answer, before.slowest, before.uneven, after.fps, after.answer, after.slowest, after.uneven);
      check(after.answer <= before.answer * (l.answer + 0.05), what + ": the picture answers sooner");
      check(after.slowest <= before.slowest * 1.02, what + ": the slowest hundredth too");
      check(std::abs(after.fps - l.fps) < 0.2 && after.uneven <= before.uneven + 0.4, what + ": and moves as evenly");
    }
  // The limit in front of the frame with V-Sync, on a card that has no rule for the screen. The pictures come when they came.
  for (const auto& l : limits)
    if (l.limit == 60) {
      Screen behind{1000 / l.hertz, 4, 1.0, 0.01};
      behind.limit = [&](int) { return 1000 / l.limit; };
      behind.follows = l.follows, behind.left_out = l.left_out, behind.stalls = 0.004;
      Screen front = behind;
      front.front_alone = true;
      const auto scene = [](int) { return Scene{1.0, 2.1, 2.3, 4.2, 0.1, 0.001}; };
      const Pace3 before = play(scene, false, behind, 12000), after = play(scene, false, front, 12000);
      const std::string what = std::string(l.what) + ", in front";
      std::printf("%-52s %6.2f fps, %5.1f ms, slowest 1%% %5.1f, uneven %5.2f%%  ->  %6.2f fps, %5.1f ms, %5.1f, %5.2f%%; later by 2 ms %.1f of 1000\n", what.c_str(),
                  before.fps, before.answer, before.slowest, before.uneven, after.fps, after.answer, after.slowest, after.uneven, later(after, before, 2));
      check(after.answer <= before.answer - 5 && after.slowest <= before.slowest, what + ": the picture answers sooner");
      check(after.fps >= before.fps - 0.05 && after.uneven <= before.uneven + 0.3 && later(after, before, 2) <= 4, what + ": and moves as evenly");
    }
  // A PC that only just reaches its limit, and one whose frames become longer at once. A wait in front of a frame that is guessed too
  // long costs pictures: with the limit in front no more of them may come late than with the limit behind the frame.
  const struct {
    const char* what;
    double limit;
    Scene calm, heavy;
    int each = 0;  // so many frames of the one, then of the other; 0: the calm one alone
  } edges[] = {
      {"60, the card can do 65", 60, {1.0, 3.0, 3.0, 15.4, 0.05}},
      {"60, the card can do 62, with unrest", 60, {1.0, 3.0, 3.0, 16.1, 0.12}},
      {"60, the game can do 65", 60, {3.0, 15.2, 6.0, 6.0, 0.05}},
      {"60, the game can do 62, with unrest", 60, {3.0, 16.0, 6.0, 6.0, 0.12}},
      {"60, our thread can do 65", 60, {1.0, 5.0, 14.4, 6.0, 0.05}},
      {"60, our thread can do 62, with unrest", 60, {1.0, 5.0, 15.0, 6.0, 0.12}},
      {"60, all three can do 70", 60, {3.0, 14.0, 11.2, 14.2, 0.05}},
      {"60, all three can do 65, with unrest", 60, {3.0, 15.0, 12.2, 15.3, 0.12}},
      {"60, a scene of 4 ms and one of 13", 60, {1.0, 4.0, 3.0, 5.0, 0.08}, {2.5, 13.0, 9.0, 13.0, 0.08}, 600},
      {"60, the same every second", 60, {1.0, 4.0, 3.0, 5.0, 0.08}, {2.5, 13.0, 9.0, 13.0, 0.08}, 60},
      {"60, the card's work jumps from 4 to 15 ms", 60, {1.0, 3.0, 2.0, 4.0, 0.08}, {1.0, 3.0, 2.0, 15.0, 0.08}, 600},
      {"60, a long frame of the game in fifty", 60, {1.0, 4.0, 3.0, 5.0, 0.08, 0.02}},
      {"60, a long frame of the game in a thousand", 60, {1.0, 4.0, 3.0, 5.0, 0.08, 0.001}},
      {"30, the card can do 32", 30, {2.0, 8.0, 7.0, 31.0, 0.08}},
      {"120, the game can do 126", 120, {1.5, 7.7, 3.0, 4.0, 0.08}},
  };
  for (const auto& e : edges)
    for (const int kind : {0, 1, 2, 3}) {  // with the rule or without it; and with V-Sync, whose driver holds every picture
      const bool rule = kind & 1;
      Screen behind{kind & 2 ? 1000.0 / 144 : 0.0}, front = behind;
      behind.limit = front.limit = [&](int) { return 1000 / e.limit; };
      front.front = front.front_alone = true;
      const auto of = [&](int k) { return e.each && k / e.each % 2 ? e.heavy : e.calm; };
      const Pace3 before = play(of, rule, behind, 12000), after = play(of, rule, front, 12000);
      std::printf("%-46s%s %6.2f fps, %5.1f ms, slowest 1%% %5.1f, between two %5.1f  ->  %6.2f fps, %5.1f ms, %5.1f, %5.1f; of 1000 pictures %.1f come 2 ms later, %.1f 8 ms\n",
                  e.what, kind == 0 ? "       " : kind == 1 ? ", rule " : kind == 2 ? ", V    " : ", V, r ", before.fps, before.answer, before.slowest, before.gap, after.fps, after.answer, after.slowest, after.gap,
                  later(after, before, 2), later(after, before, 8));
      const std::string what = std::string("the limit in front, ") + e.what + (rule ? ", with the rule" : "") + (kind & 2 ? ", with V-Sync" : "");
      check(after.fps >= before.fps - 0.02, what + ": as many pictures");
      check(after.answer <= before.answer + 0.05 && after.slowest <= before.slowest * 1.02, what + ": none answers later");
      // With V-Sync the two stand at other refreshes, and the same picture cannot be compared.
      check(after.gap <= before.gap + 2.0 && (kind & 2 || later(after, before, 2) <= 4), what + ": as even");
    }
  {
    // The limit of 60 goes and comes. Nothing of it stays behind.
    Screen screen{1000.0 / 120};
    screen.limit = [](int k) { return k / 600 % 2 ? 0 : 1000.0 / 60; };
    const auto scene = [](int) { return Scene{1.0, 2.1, 2.3, 4.2}; };
    const Pace3 before = play(scene, false, screen, 12000), after = play(scene, true, screen, 12000);
    std::printf("%-52s %6.2f fps, %5.1f ms  ->  %6.2f fps, %5.1f ms\n", "a limit of 60 on a screen of 120 that goes and comes", before.fps,
                before.answer, after.fps, after.answer);
    check(after.fps >= before.fps * 0.99 && after.answer < before.answer * 0.4, "a limit that goes and comes");
  }
  // The player looks up to the sky and down again, runs into a fight, or the limit goes over from the card to the
  // processor and back: no picture may come much later than it does without all this.
  const struct {
    const char* what;
    int each;  // so many frames of the one, then of the other
    Scene one, other;
    double answer, later;  // at most so many of a thousand pictures come more than 2 ms later
  } jumps[] = {
      {"a fast PC, the sky and the base", 150, {0.7, 2.0, 1.2, 4.0, 0.08}, {1.4, 4.0, 2.6, 6.5, 0.08}, 0.60, 0.3},
      {"a weak card, the sky and the base", 40, {0.7, 2.0, 1.2, 11.0, 0.08}, {1.4, 4.5, 3.0, 26.0, 0.08}, 0.45, 0.3},
      {"a weak card and a slow processor, the same", 40, {2.0, 5.0, 4.0, 11.0, 0.1}, {4.0, 12.0, 9.0, 18.0, 0.1}, 0.65, 0.5},
      {"the card is the limit, then the processor", 150, {1.0, 2.6, 1.8, 5.0, 0.08}, {2.0, 7.0, 4.0, 5.5, 0.08}, 0.75, 7.0},
      {"a fight: ten frames of sixty are heavier", 0, {0.7, 2.0, 1.2, 4.0, 0.08}, {0.7, 5.0, 2.2, 6.0, 0.08}, 0.70, 0.3},
  };
  for (const auto& c : jumps) {
    const auto of = [&](int k) { return (c.each ? k / c.each % 2 == 1 : k % 60 < 10) ? c.other : c.one; };
    const Pace3 before = play(of, false, {}, 20000), after = play(of, true, {}, 20000);
    const double lost = (after.ends.back() - after.ends.front()) / (before.ends.back() - before.ends.front()) - 1;
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, between two %5.1f  ->  %6.1f fps, %5.1f ms, %5.1f, %5.1f; of "
                "1000 pictures %.1f come 0.5 ms later, %.1f 2 ms, %.1f 8 ms\n", c.what, before.fps, before.answer,
                before.slowest, before.gap, after.fps, after.answer, after.slowest, after.gap, later(after, before, 0.5),
                later(after, before, 2), later(after, before, 8));
    check(after.answer <= before.answer * c.answer, std::string(c.what) + ": the picture answers sooner");
    check(lost < 0.007, std::string(c.what) + ": the frame rate stays");
    check(later(after, before, 2) <= c.later, std::string(c.what) + ": hardly a picture comes later");
  }
  const auto left_out = [](double hertz) {
    Screen screen{1000 / hertz};
    screen.left_out = true;
    return screen;
  };
  const auto hasty = [](double hertz) {
    Screen screen{1000 / hertz, 4, 1.0, 0.01};
    screen.hasty = true;
    return screen;
  };
  // What was seen on this PC: now and then the driver is late with a picture that was ready 4 ms before its refresh.
  const auto stalls = [](double hertz, bool kept) {
    Screen screen{1000 / hertz, 4, 1.0, 0.01};
    screen.stalls = 0.004, screen.kept = kept;
    return screen;
  };
  // A PC that is full: the system lets a thread or a picture wait for up to two refreshes, again and again.
  const auto full = [](double hertz, double part, double most, bool more = true, uint32_t least = 0) {
    Screen screen{1000 / hertz, 4, 1.0, 0.03};
    screen.stalls = part, screen.stall_most = most, screen.more = more, screen.least = least;
    return screen;
  };
  const auto silent = [](double hertz, int line, bool follows = false) {
    Screen screen{1000 / hertz, line, 1.0, 0.01};
    screen.silent = true, screen.follows = follows;
    return screen;
  };
  const auto follows = [](double hertz) {
    Screen screen{1000 / hertz, 4, 1.0, 0.01};
    screen.follows = true;
    return screen;
  };
  const struct {
    const char* what;
    Scene scene;
    Screen screen;
    double answer, repeated;  // at most so much of the time before, and so many more pictures in a hundred that stand twice
  } screens[] = {
      {"V-Sync at 60, a fast PC", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 60}, 0.15, 0},
      {"V-Sync at 60, a middling PC", {2.0, 5.0, 4.0, 8.0}, {1000.0 / 60}, 0.20, 0},
      {"V-Sync at 60, a middling PC with unrest", {2.0, 5.0, 4.0, 8.0, 0.15}, {1000.0 / 60}, 0.22, 0},
      {"V-Sync at 60, a weak card", {1.5, 4.0, 3.0, 14.0}, {1000.0 / 60}, 0.25, 0},
      {"V-Sync at 60, a slow processor", {4.0, 11.0, 8.0, 8.0}, {1000.0 / 60}, 0.25, 0},
      {"V-Sync at 144, a fast PC", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 144}, 0.32, 0},
      {"V-Sync at 144, a PC that is too slow for it", {2.0, 5.0, 4.0, 8.0}, {1000.0 / 144}, 1.01, 0.3},
      {"V-Sync at 60, now and then a long frame", {1.0, 2.1, 2.3, 4.2, 0.05, 0.005}, {1000.0 / 60}, 0.30, 0.4},
      {"V-Sync at 60, a driver without a line", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 60, 0}, 0.30, 0},
      {"V-Sync at 120, pictures taken 3 ms before", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 120, 4, 3.0}, 0.30, 0},
      {"V-Sync at 120, pictures taken a refresh before", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 120, 4, 9.0}, 0.30, 0},
      {"V-Sync at 120, the word of a picture comes late", {1.0, 2.1, 2.3, 4.2}, {1000.0 / 120, 4, 1.0, 0.02}, 0.30, 0},
      {"V-Sync at 60, the word of a picture comes late", {2.0, 5.0, 4.0, 8.0}, {1000.0 / 60, 4, 1.0, 0.02}, 0.20, 0},
      {"V-Sync at 120, a late word brings the next with it", {1.0, 2.1, 2.3, 4.2}, hasty(120), 0.30, 0},
      {"V-Sync at 60, a late word brings the next with it", {2.0, 5.0, 4.0, 8.0}, hasty(60), 0.20, 0},
      {"a screen of 144 that follows, a fast PC", {1.0, 2.1, 2.3, 4.2}, follows(144), 0.32, 0.05},
      {"a screen of 144 that follows, a PC about as fast", {2.0, 4.0, 3.0, 6.9, 0.10}, follows(144), 0.75, 0.3},
      {"a screen of 144 that follows, a middling PC", {2.0, 5.0, 4.0, 10.0, 0.10}, follows(144), 0.60, 0.3},
      {"a screen of 144 that follows, a weak card", {1.5, 4.0, 3.0, 16.7, 0.10}, follows(144), 0.45, 0.3},
      {"a screen of 144 that follows, a slow processor", {4.0, 14.0, 8.0, 6.0, 0.10}, follows(144), 1.01, 0.3},
      {"V-Sync at 120, a driver that is late now and then", {1.0, 2.1, 2.3, 4.2}, stalls(120, true), 0.30, 0},
      {"the same, and a picture is ready just in time", {1.0, 2.1, 2.3, 4.2}, stalls(120, false), 0.20, 0.6},  // Linux' chances: 0.5
      {"V-Sync at 60, a driver that is late now and then", {2.0, 5.0, 4.0, 8.0}, stalls(60, true), 0.20, 0},
      {"V-Sync at 60, the same with unrest", {2.0, 5.0, 4.0, 8.0, 0.15}, stalls(60, true), 0.22, 0},
      {"V-Sync at 120, a full PC", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.05, 16), 0.60, 0.1},
      {"V-Sync at 120, a very full PC", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.10, 25), 0.80, 0.2},
      {"V-Sync at 120, next to other games on the card", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.20, 50), 1.02, 0.6},
      {"the same, no refresh kept in hand", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.10, 25, false), 0.60, 5.0},
      {"the same, one always", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.10, 25, false, 1), 0.60, 2.0},
      {"the same, two always", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.10, 25, false, 2), 0.60, 0.1},
      {"the same, one always and more when it takes them", {1.0, 2.1, 2.3, 4.2, 0.15}, full(120, 0.10, 25, true, 1), 0.60, 0.1},
      {"V-Sync at 60, a full PC", {2.0, 5.0, 4.0, 8.0, 0.15}, full(60, 0.05, 25), 0.45, 0.1},
      {"V-Sync at 144, a full PC", {1.0, 2.1, 2.3, 4.2, 0.15}, full(144, 0.05, 16), 0.70, 0.1},
      {"no word of the pictures: V-Sync at 60, a fast PC", {1.0, 2.1, 2.3, 4.2}, silent(60, 0), 0.30, 0},
      {"the same with a line in the driver", {1.0, 2.1, 2.3, 4.2}, silent(60, 4), 0.15, 0},
      {"no word: V-Sync at 60, a middling PC with unrest", {2.0, 5.0, 4.0, 8.0, 0.15}, silent(60, 0), 0.42, 0},
      {"no word: V-Sync at 60, a slow processor", {4.0, 11.0, 8.0, 8.0}, silent(60, 0), 0.50, 0},
      {"no word: V-Sync at 144, a fast PC", {1.0, 2.1, 2.3, 4.2}, silent(144, 0), 0.50, 0},
      {"no word: V-Sync at 144, a PC that is too slow for it", {2.0, 5.0, 4.0, 8.0}, silent(144, 0), 1.01, 0.3},
      {"no word: V-Sync at 60, now and then a long frame", {1.0, 2.1, 2.3, 4.2, 0.05, 0.005}, silent(60, 0), 0.40, 0.4},
      {"no word: a screen of 144 that follows, a weak card", {1.5, 4.0, 3.0, 14.0}, silent(144, 0, true), 0.60, 100},
      // At the screen's highest rate one picture stays in line, and nobody hears of it.
      {"no word: a screen of 144 that follows, a fast PC", {1.0, 2.1, 2.3, 4.2}, silent(144, 0, true), 0.70, 0.1},
      {"the driver leaves V-Sync at 60 out, a fast PC", {1.0, 2.1, 2.3, 4.2}, left_out(60), 0.65, 0},
      {"the driver leaves V-Sync at 60 out, a weak card", {1.5, 4.0, 3.0, 18.0}, left_out(60), 0.45, 0},
      {"the driver leaves V-Sync at 144 out, 20 ms of game", {2.0, 20.0, 6.0, 5.0}, left_out(144), 1.01, 1},
  };
  for (const auto& c : screens) {
    const Pace3 before = play(same(c.scene), false, c.screen), after = play(same(c.scene), true, c.screen);
    std::printf("%-52s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, twice %5.2f%%  ->  %6.1f fps, %5.1f ms, %5.1f, %5.2f%%\n", c.what,
                before.fps, before.answer, before.slowest, before.repeated, after.fps, after.answer, after.slowest,
                after.repeated);
    check(after.answer <= before.answer * c.answer, std::string(c.what) + ": the picture answers sooner");
    check(after.repeated <= before.repeated + c.repeated, std::string(c.what) + ": no more pictures stand twice");
    if (c.screen.hasty)
      check(after.hurried <= 0.1, std::string(c.what) + ": of a hundred frames " + std::to_string(after.hurried) +
                                      " begin out of their turn");
    if (c.screen.left_out || (c.screen.follows && !c.screen.silent)) {
      check(after.fps >= before.fps * 0.99, std::string(c.what) + ": the frame rate stays");
      // No picture has to wait for a refresh here, so one that comes a little later is seen that little later alone.
      check(after.gap <= before.gap + 0.25 * c.screen.refresh, std::string(c.what) + ": no picture stands longer, " + std::to_string(before.gap) +
                                               " and now " + std::to_string(after.gap));
    }
  }
}

// G-Sync and FreeSync: the screen refreshes when a picture comes, so there is no beat to wait for, only the shortest time between two
// pictures. With V-Sync late the rule counts from the last picture that was seen, and where the PC is slower than the screen that
// moment is over before the game asks: then nothing may wait, whatever is to be kept in hand. Below its lowest rate the screen
// shows the last picture again by itself, and one that comes meanwhile has to wait for that.
void test_follows() {
  const struct {
    const char* what;
    Scene calm, heavy;
    int each = 0;
    double fps = 0.99, gap = 1.0;  // at least so much of the pictures, and so much more between two of the slowest hundredth
  } scenes[] = {
      {"far faster than the screen", {1.0, 2.1, 2.3, 4.2, 0.08}},
      {"the card can do 150", {1.0, 3.0, 3.0, 6.6, 0.08}},
      {"the card can do 138", {1.0, 3.0, 3.0, 7.2, 0.08}},
      {"the game can do 140", {2.0, 7.1, 3.0, 4.0, 0.08}},
      {"the card can do 100", {2.0, 5.0, 4.0, 10.0, 0.10}},
      {"the game can do 80", {4.0, 12.5, 8.0, 6.0, 0.10}},
      {"the card can do 52", {1.5, 4.0, 3.0, 19.0, 0.12}},
      {"the card can do 46, below the lowest", {1.5, 4.0, 3.0, 21.7, 0.12}},
      {"the card can do 30, far below it", {1.5, 4.0, 3.0, 33.0, 0.12}},
      // The frames that wait for a card which is slower than the screen hid that one, 33 ms of them. It is the same without V-Sync.
      {"a long frame of the game in a hundred", {1.0, 3.0, 3.0, 8.0, 0.08, 0.01}, {}, 0, 0.99, 5.0},
      {"200 and 60 by turns, every five seconds", {1.0, 2.1, 2.3, 5.0, 0.08}, {2.0, 6.0, 5.0, 16.0, 0.10}, 600},
      {"200 and 60 by turns, every half second", {1.0, 2.1, 2.3, 5.0, 0.08}, {2.0, 6.0, 5.0, 16.0, 0.10}, 60, 0.98, 1.0},
  };
  double worst_fps = 1, worst_gap = -100, worst_answer = -100;
  for (const double hertz : {120.0, 144.0, 240.0})
    for (const auto& c : scenes)
      for (const double limit : {0.0, 60.0, hertz - 3})
        for (const int kind : {0, 1, 2, 3}) {  // one refresh in hand always or not; and a PC that is full or not
          Screen screen{1000 / hertz, 4, 1.0, 0.01};
          screen.follows = true, screen.longest = 1000.0 / 48, screen.least = kind & 1 ? 1 : 0;
          if (kind & 2) screen.stalls = 0.02, screen.stall_most = 12, screen.late_word = 0.03;
          if (limit > 0) screen.limit = [&](int) { return 1000 / limit; };
          Screen late = screen;
          late.front = true;
          const auto of = [&](int k) { return c.each && k / c.each % 2 ? c.heavy : c.calm; };
          const Pace3 before = play(of, false, screen, 8000), after = play(of, true, late, 8000);
          char what[200];
          std::snprintf(what, sizeof what, "a screen of %.0f that follows, %s%s%s%s", hertz, c.what,
                        limit == 60 ? ", a limit of 60" : limit > 0 ? ", a limit 3 below" : "", kind & 1 ? ", one in hand" : "", kind & 2 ? ", a full PC" : "");
          std::printf("%-118s %6.1f fps, %5.1f ms, %5.1f, between two %5.1f  ->  %6.1f, %5.1f, %5.1f, %5.1f\n", what, before.fps, before.answer,
                      before.slowest, before.gap, after.fps, after.answer, after.slowest, after.gap);
          worst_fps = std::min(worst_fps, after.fps / before.fps), worst_gap = std::max(worst_gap, after.gap - before.gap);
          worst_answer = std::max(worst_answer, after.answer - before.answer);
          check(after.fps >= before.fps * c.fps, std::string(what) + ": as many pictures");
          check(after.answer <= before.answer + 0.2, std::string(what) + ": none answers later");
          check(after.gap <= before.gap + c.gap, std::string(what) + ": as even");
        }
  std::printf("a screen that follows, at the worst: %.1f%% of the pictures, %+.2f ms between two, %+.2f ms to the picture\n", 100 * worst_fps, worst_gap, worst_answer);
}

// Over some minutes, in which the rule forgets what was: how few refreshes in hand let next to no picture go.
void test_in_hand() {
  const Scene fast{1.0, 2.1, 2.3, 4.2, 0.15}, hitches{1.0, 2.1, 2.3, 4.2, 0.05, 0.001}, more_hitches{1.0, 2.1, 2.3, 4.2, 0.05, 0.02};
  const auto full = [](double part, double most) {
    Screen screen{1000.0 / 120, 4, 1.0, 0.03};
    screen.stalls = part, screen.stall_most = most;
    return screen;
  };
  const Screen calm{1000.0 / 120, 4, 1.0, 0.01};
  const struct {
    const char* what;
    Scene scene;
    Screen screen;
    double answer, repeated;  // the picture in ms, and so many of a hundred that stand twice
  } cases[] = {
      {"nothing beside it", fast, calm, 20, 0.0},
      {"a full PC", fast, full(0.05, 16), 30, 0.1},
      {"a very full PC", fast, full(0.10, 25), 38, 0.1},
      {"5 of 1,000 are late", fast, full(0.005, 25), 38, 0.1},
      {"a long frame of the game in 1,000", hitches, calm, 30, 0.1},
      {"a long frame of the game in 50", more_hitches, calm, 38, 0.1},
  };
  // Another program takes the card for a quarter of a minute, which is then too slow for the screen. Behind that it is as before.
  {
    Scene slow = fast;
    slow.card = 8.0, slow.unrest = 0.5;
    const Pace3 r = play([&](int n) { return n >= 5000 && n < 7000 ? slow : fast; }, true, calm, 40000);
    std::printf("V-Sync at 120 for 333 s, a card too slow now and then for 17 s of it: %.1f fps, %.1f ms, slowest 1%% %.1f, twice %.2f%%\n", r.fps, r.answer, r.slowest, r.repeated);
    check(r.answer <= 20 && r.repeated <= 0.1, "for long, a card that is too slow for a while: behind that the picture answers as soon as before");
  }
  for (const auto& c : cases) {
    const Pace3 r = play([&](int) { return c.scene; }, true, c.screen, 40000);
    std::printf("V-Sync at 120 for 333 s, %-36s %6.1f fps, %5.1f ms, slowest 1%% %5.1f, twice %5.2f%%\n", c.what, r.fps, r.answer, r.slowest, r.repeated);
    check(r.answer <= c.answer, std::string("for long, ") + c.what + ": the picture answers soon");
    check(r.repeated <= c.repeated, std::string("for long, ") + c.what + ": next to no picture stands twice");
  }
}

void test_moment_wait() {
  using Clock = std::chrono::steady_clock;
  const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
  MomentWait wait;
  check(wait.until(Clock::now() - std::chrono::milliseconds(1)), "a moment that is over ends no wait");
  bool sooner = false, came = true;
  for (const double length : {0.2, 0.5, 1.0, 2.0, 4.0, 8.0}) {
    std::vector<double> late;
    for (int i = 0; i < 40; ++i) {
      const auto at = Clock::now() + std::chrono::microseconds(int(length * 1000));
      came &= wait.until(at);
      late.push_back(ms(Clock::now() - at));
      sooner |= late.back() < -0.05;
    }
    std::sort(late.begin(), late.end());
    std::printf("a wait of %.1f ms ends %.3f ms late in the middle, %.3f at the least, %.3f at the most\n", length,
                late[late.size() / 2], late.front(), late.back());
  }
  check(came && !sooner, "a wait ends when its moment has come, and not before");
  // Woken again and again, by a thread that does not know whether anybody waits.
  std::atomic<bool> over{false};
  std::thread other([&] {
    while (!over) wait.wake(), std::this_thread::sleep_for(std::chrono::microseconds(300));
  });
  uint32_t woken = 0;
  double longest = 0;
  for (int i = 0; i < 200; ++i) {
    const auto from = Clock::now();
    woken += !wait.until(from + std::chrono::seconds(20));
    longest = std::max(longest, ms(Clock::now() - from));
  }
  over = true, other.join();
  check(woken == 200 && longest < 5000, "another thread ends a wait");
}

// The limit's clock that follows the screen (screen_clock.h), against a played screen with MAILBOX: at each refresh the
// newest picture that was ready `lead` before it.
struct Mailbox {
  double hertz = 60, told = 59.86;  // the screen's rate, and what the system says of it
  double lead = 0;                  // ms, the system's own
  double card = 3, unrest = 2.2;    // from a swap until the card is through, and how much that varies to both sides
  double other_card = 0;            // most pictures take so long instead, for seconds, then now and then one does not
  double game = 0;                  // ms, the game's own work for a frame: more than a refresh when it is slower
  double game_unrest = 0;
  bool follows = false;             // a screen that shows each picture when it is ready
  enum Words { kTrue, kNone, kUneven, kPast, kJumps, kFrozen, kNoise } words = kTrue;
  double other_hertz = 0;           // after half of the time the screen has this rate
  double hides = 0;                 // s: the window is hidden in the middle for so long
  double stop = 0;                  // ms: every 25 s three pictures in a row take so long, as at an image that never came
};
struct Counted {
  int pictures = 0, dropped = 0, twice = 0;  // behind the first ten seconds
  double old = 0;                            // ms from a swap until its picture is seen, on average
  double fps = 0, longest = 0, most_push = 0;
  ScreenClock::Known known;
};
Counted play_mailbox(const Mailbox& m, bool push, double seconds = 310, uint32_t seed = 1) {
  std::mt19937 random(seed);
  std::uniform_real_distribution<double> even(-1, 1);
  std::uniform_real_distribution<double> anywhere(0, 1);
  ScreenClock clock;
  clock.screen_rate(m.told);
  struct Picture { double swap, done; };
  std::vector<Picture> all(1);
  struct Heard { double at; uint64_t number; double word; };
  std::vector<Heard> heard;  // what the driver will say, in the order of time
  size_t said = 0;
  const double end = seconds * 1000;
  double refresh = 1000 / m.hertz, at = 3.7, period = 1000 / m.told, next = 0, now = 0, last_swap = 0;
  size_t newest = 0, shown = 0;  // the picture on the screen, and the first that no refresh has looked at yet
  Counted c;
  double old = 0;
  uint64_t frames = 0;
  int since = 0, stopped = 0;
  double next_stop = 20000, stands_until = 0;  // while the card stands nothing counts
  const auto screen_until = [&](double t) {  // the refreshes up to t
    while (at <= t) {
      const bool hidden = m.hides > 0 && at > end / 2 && at < end / 2 + m.hides * 1000;
      size_t take = 0;
      for (size_t i = newest + 1; i < all.size() && all[i].done <= at - m.lead; ++i) take = i;
      const bool counts = at > 10000 && !hidden && at > stands_until;
      if (hidden) {
        newest = std::max(newest, take);
      } else if (take) {
        for (size_t i = newest + 1; i < take; ++i) {
          heard.push_back({all[i + 1].done, i, all[i + 1].done});
          if (counts) ++c.dropped;
        }
        heard.push_back({at, take, at});
        if (counts) ++c.pictures, old += at - all[take].swap;
        newest = take;
      } else if (counts && m.game < refresh) {
        ++c.twice;
      }
      ++shown;
      if (m.other_hertz > 0 && at > end / 2 && refresh != 1000 / m.other_hertz) {
        refresh = 1000 / m.other_hertz, period = refresh * 1.0007;
        clock.screen_rate(1000 / period);
      }
      at += refresh;
    }
  };
  while (now < end) {
    double finished = std::max(now + m.game * (1 + m.game_unrest * even(random)), last_swap + 0.5);
    if (m.stop > 0 && all.size() > 2) finished = std::max(finished, all[all.size() - 2].done);  // no more than two on the way
    // What the driver has said until now. One word is kept back, as its thread hears of it a little later.
    if (!m.follows) screen_until(finished - 0.2);
    for (; said < heard.size() && heard[said].at <= finished - 0.2; ++said) {
      const Heard& h = heard[said];
      clock.done(h.number, all[h.number].done);
      double word = h.word;
      switch (m.words) {
        case Mailbox::kTrue: break;
        case Mailbox::kNone: continue;
        case Mailbox::kUneven: if (anywhere(random) < 0.05) word += 4 * anywhere(random); break;
        case Mailbox::kPast: word -= 100000; break;
        case Mailbox::kJumps: if (anywhere(random) < 0.02) word += 5000; break;
        case Mailbox::kFrozen: word = 1234; break;
        case Mailbox::kNoise: word += 40 * anywhere(random); break;
      }
      clock.shown(h.number, word);
    }
    // LimitFrame (frame_rate.cpp) with bf::reborn::frame_beat::due.
    if (next == 0 || finished > next + period) next = finished;
    if (push) {
      const double by = clock.push(all.size(), finished, next, period, finished < next);
      next += by;
      if (finished > 10000) c.most_push = std::max(c.most_push, std::abs(by));
    }
    const double swap = std::max(finished, next);
    next += period;
    c.longest = std::max(c.longest, swap - finished);
    const bool other = m.other_card > 0 && (++since > 0 ? anywhere(random) < 0.97 : false);
    if (since > 1500) since = -500;
    double works = (other ? m.other_card : m.card) + m.unrest * even(random);
    if (stopped == 3) stopped = 0, next_stop += 25000;
    if (m.stop > 0 && swap > next_stop) works = m.stop * (1 + 0.01 * even(random)), ++stopped;
    all.push_back({swap, std::max(swap + std::max(0.3, works), all.back().done + 0.1)});
    if (stopped) stands_until = all.back().done + 5 * refresh;
    if (m.follows) {
      const size_t i = all.size() - 1;
      heard.push_back({all[i].done + 0.3, i, all[i].done + 0.3});
      if (swap > 10000) ++c.pictures, old += all[i].done - swap;
    }
    if (swap > 10000) ++frames;
    now = last_swap = swap;
  }
  c.old = old / std::max(1, c.pictures);
  c.fps = double(frames) / ((end - 10000) / 1000);
  c.known = clock.known();
  return c;
}

void test_screen_clock() {
  const auto tell = [](const char* what, const Mailbox& m, const Counted& with, const Counted& without) {
    std::printf("  %-34s %5.1f Hz: dropped %3d, twice %3d, %4.1f ms old, %6.2f a second (free: %3d, %3d, %4.1f, %6.2f); a refresh "
                "%.4f, ready %.1f to %.1f before, rested %llu\n", what, m.hertz, with.dropped, with.twice, with.old, with.fps, without.dropped,
                without.twice, without.old, without.fps, with.known.refresh, with.known.least, with.known.most,
                static_cast<unsigned long long>(with.known.rested));
  };
  const auto both = [&](const char* what, const Mailbox& m) {
    const Counted with = play_mailbox(m, true), without = play_mailbox(m, false);
    tell(what, m, with, without);
    return std::pair(with, without);
  };
  // Five minutes. Good: no more than ten lost, and 3 ms older at most.
  const auto good = [&](const char* what, const Mailbox& m, int most = 10, double older = 3) {
    const auto [with, without] = both(what, m);
    check(with.dropped + with.twice <= most, std::string(what) + ": few pictures are lost");
    check(without.dropped + without.twice > 50, std::string(what) + ": and many with a clock of its own");
    check(with.old <= without.old + older, std::string(what) + ": hardly older");
  };
  good("the ROG Ally", {});
  good("the system rounds down", {.hertz = 59.94, .told = 59});
  good("told too high", {.hertz = 59.94, .told = 60});
  good("a system that wants it 3 ms sooner", {.lead = 3});
  good("one that wants it 5 ms sooner", {.lead = 5});
  good("an even card", {.unrest = 0.1});
  good("120 Hz", {.hertz = 119.88, .told = 120, .card = 2, .unrest = 1.4});
  good("120 Hz, 2 ms sooner", {.hertz = 119.88, .told = 120, .lead = 2, .card = 2, .unrest = 1.4});
  good("a handheld's card at 120 Hz", {.hertz = 120, .told = 120, .card = 0.9, .unrest = 0.2, .other_card = 4.7});
  good("120 Hz, 4 ms sooner", {.hertz = 119.88, .told = 120, .lead = 4, .card = 2, .unrest = 1.4});
  good("a handheld's card, 4 ms sooner", {.hertz = 119.9, .told = 120, .lead = 4, .card = 0.9, .unrest = 0.2, .other_card = 4.7});
  good("60 Hz, 9 ms sooner", {.lead = 9});
  good("144 Hz, 3.5 ms sooner", {.hertz = 143.86, .told = 144, .lead = 3.5, .card = 2, .unrest = 1});
  good("144 Hz", {.hertz = 143.86, .told = 144, .card = 2, .unrest = 1});
  good("some words come late", {.words = Mailbox::kUneven});
  good("hidden for 20 s", {.hides = 20});
  good("a stop of 2 s now and then", {.stop = 2000}, 60);  // the beat has to be found again behind each
  good("three slow pictures now and then", {.stop = 35}, 10, 5);  // they are reckoned with for a while
  good("the same at 120 Hz", {.hertz = 120, .told = 119.9, .card = 0.9, .unrest = 0.2, .other_card = 4.7, .stop = 35}, 60);
  good("from 60 Hz to 120", {.unrest = 1.4, .other_hertz = 119.88}, 20);  // until the new beat is known some are lost
  // Without a word, or with words that cannot be, the clock runs as it did.
  for (const auto& [what, words] : {std::pair{"no word", Mailbox::kNone}, std::pair{"words of long ago", Mailbox::kPast},
                                    std::pair{"always the same moment", Mailbox::kFrozen}}) {
    const auto [with, without] = both(what, {.words = words});
    check(with.most_push == 0 && with.dropped == without.dropped && with.twice == without.twice, std::string(what) + ": no push");
  }
  for (const auto& [what, words] : {std::pair{"words that jump", Mailbox::kJumps}, std::pair{"words without a beat", Mailbox::kNoise}}) {
    const auto [with, without] = both(what, {.words = words});
    check(with.dropped + with.twice <= (without.dropped + without.twice) * 3 / 2 + 10, std::string(what) + ": no worse");
    check(with.most_push < 0.6 && with.longest < 17.5 && std::abs(with.fps - without.fps) < 0.6, std::string(what) + ": a push is small");
  }
  {
    const Mailbox m{.follows = true};
    const auto [with, without] = both("a screen that follows the pictures", m);
    check(std::abs(with.fps - without.fps) < 0.1 && with.known.rested <= 2, "a screen without a beat: it gives up");
  }
  for (const double game : {22.2, 17.5}) {
    const Mailbox m{.game = game, .game_unrest = 0.15};
    const auto [with, without] = both("a game that is slower", m);
    check(std::abs(with.fps - without.fps) < 0.1 && with.dropped <= without.dropped + 5, "a slow game stays as it is");
  }
}

}  // namespace

int main() {
  test_numbers();
  test_old_numbers();
  test_threads();
  test_settings();
  test_refresh();
  test_pace();
  test_gamma();
  test_late_begin();
  test_follows();
  test_in_hand();
  test_moment_wait();
  test_screen_clock();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
