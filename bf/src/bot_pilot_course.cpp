// The pilot's test courses: parsing, the runner, the metrics (bot_pilot_course.h).
#include "bot_pilot_course.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace bf1943::pilot {
namespace {

constexpr double kPi = 3.14159265358979;
constexpr double kKitChange = 30.0;  // s: a life of the asked class by then, else the spot's steps are skipped
constexpr double kMaxGap = 0.5;        // s: a longer hole in the samples is not movement
constexpr double kNoSamples = 30.0;    // s past a step's own time with no live soldier: the step fails
constexpr float kAtDistance = 1.5f;    // m: at the spot
constexpr float kAtHeading = 0.1f;     // rad: facing its heading
constexpr int kMaxDeathsOnWay = 4;     // deaths before the spot is given up
constexpr double kSurveyWidth = 10.0;  // find_spots.py's rectangle
constexpr double kSurveyLength = 25.0, kSurveyMin = 20.0, kSurveySpread = 0.2, kSurveySeconds = 15.0;
constexpr double kPoseWait = 0.6;      // s between pose presses
constexpr double kPress = 0.2;         // s a press is held
constexpr double kNoProgress = 20.0;
// m below a step's spot on foot: fallen off it (the sea under Wake's carrier, 17 m down: run sweep weapons-60-30); a
// jump's landing or the strip's slope stay well within it.
constexpr double kFallen = 5.0;
constexpr double kSpawnNear = 10.0;    // m: at <spot> spawn, a life further from the spot is not one spawned there   // s without getting 2 m nearer a spot: a respawn
// Within kStraight of its spot the pilot walks straight there itself, turned toward it first (kStraightTurn), until
// kStraightStall s pass without a metre nearer; then the bots' paths (runs pilot-rate2/3-100-guadalcanal: their walk
// back from the strip's end stuck at 100 ticks a second, 20 and 27 steps skipped).
constexpr double kStraight = 35.0, kStraightTurn = 0.6, kStraightStall = 5.0;

const char* const kMetrics[] = {"speed",      "drift",     "rise",          "air_time",     "yaw_rate",   "pitch_rate",
                                "pitch_min",  "pitch_max", "time_to_speed", "time_to_stop", "sprint_time",
                                "draw_time",  "seat_time", "top_speed",   "time_to_8",    "stop_time",  "stop_distance"};

double Wrap(double a) { return std::remainder(a, 2 * kPi); }
double Dist2D(const float a[3], const float b[3]) { return std::hypot(a[0] - b[0], a[2] - b[2]); }
double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

std::string Trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
bool Number(const std::string& v, float* out) {
  char* end = nullptr;
  const double d = std::strtod(v.c_str(), &end);
  if (v.empty() || *end || !std::isfinite(d)) return false;
  *out = float(d);
  return true;
}
bool Buttons(const std::string& v, uint16_t* out, std::string* bad) {
  static const std::pair<const char*, uint16_t> kNames[] = {{"jump", kJump}, {"crouch", kCrouch}, {"sprint", kSprint},
                                                             {"reload", kReload}, {"fire", kFire}, {"ads", kAds},
                                                             {"melee", kMelee}, {"next_weapon", kNextWeapon},
                                                             {"previous_weapon", kPreviousWeapon},
                                                             {"quick_switch", kQuickSwitch}, {"view", kView},
                                                             {"throttle", kThrottle}, {"brake", kBrake},
                                                             {"alt_fire", kAltFire}};
  *out = 0;
  std::stringstream ss(v);
  for (std::string name; std::getline(ss, name, '+');) {
    bool found = false;
    for (const auto& [n, bit] : kNames)
      if (name == n) *out |= bit, found = true;
    if (!found) return *bad = name, false;
  }
  return true;
}

// Consecutive samples a usable step apart: (start time, metres across the ground, seconds).
struct Pair {
  double t, metres, dt;
  const Sample *a, *b;
};
std::vector<Pair> Pairs(const std::vector<Sample>& s) {
  std::vector<Pair> out;
  for (size_t i = 1; i < s.size(); ++i) {
    const double dt = s[i].t - s[i - 1].t;
    if (dt > 0 && dt <= kMaxGap) out.push_back({s[i - 1].t, Dist2D(s[i].pos, s[i - 1].pos), dt, &s[i - 1], &s[i]});
  }
  return out;
}
// The stretches above the lowest height (a jump each): their tops above it and their lengths.
void Humps(const std::vector<Sample>& s, std::vector<double>* tops, std::vector<double>* times) {
  if (s.empty()) return;
  float ground = s[0].pos[1];
  for (const Sample& x : s) ground = std::min(ground, x.pos[1]);
  double top = -1, from = 0, last = 0;
  for (const Sample& x : s) {
    if (x.pos[1] > ground + 0.02f) {
      if (top < 0) from = x.t, top = 0;
      top = std::max(top, double(x.pos[1] - ground)), last = x.t;
    } else if (top >= 0) {
      tops->push_back(top), times->push_back(last - from + 0.05);
      top = -1;
    }
  }
  if (top >= 0) tops->push_back(top), times->push_back(last - from + 0.05);
}

}  // namespace

int KitOfPrimary(const std::string& held) {
  static constexpr std::pair<const char*, int> kPrimaries[] = {{"thompson", 0}, {"nambu100", 0}, {"garand", 1},
                                                               {"type5", 1},    {"m1903", 2},    {"k98", 2}};
  std::string n = held;
  for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
  for (const auto& [name, kit] : kPrimaries)
    if (n == name) return kit;
  return -1;
}

bool ParseCourse(const std::string& text, Course* out, std::string* error) {
  Course c;
  std::string spot;
  bool spawn_at = false;  // the last at line's spawn
  int kit = -1;
  std::stringstream lines(text);
  int n = 0;
  for (std::string raw; std::getline(lines, raw);) {
    ++n;
    const std::string line = Trim(raw.substr(0, raw.find('#')));
    if (line.empty()) continue;
    std::stringstream words(line);
    std::string verb;
    words >> verb;
    const auto fail = [&](const std::string& why) {
      *error = "course line " + std::to_string(n) + ": " + why;
      return false;
    };
    Step st;
    st.line = n, st.kit = kit, st.spawn_at = spawn_at;
    if (verb == "kit") {
      std::string v;
      if (!(words >> v) || (v != "0" && v != "1" && v != "2")) return fail("kit wants 0, 1 or 2");
      kit = v[0] - '0';
      continue;
    }
    if (verb == "at") {
      if (!(words >> st.spot)) return fail("at needs a spot");
      std::string how;
      if (words >> how && how != "spawn") return fail("at <spot> takes only 'spawn' after it, not '" + how + "'");
      st.spawn_at = spawn_at = how == "spawn";
      st.kind = Step::kAt, st.name = "at " + st.spot, spot = st.spot;
    } else if (verb == "survey") {
      st.kind = Step::kSurvey, st.name = "survey", st.spot = spot;
    } else if (verb == "step") {
      if (!(words >> st.name)) return fail("step needs a name");
      st.kind = Step::kAct, st.spot = spot;
      for (std::string w; words >> w;) {
        const size_t eq = w.find('=');
        const std::string key = w.substr(0, eq), v = eq == std::string::npos ? "" : w.substr(eq + 1);
        const auto pair = [&](float* xy) {
          const size_t c2 = v.find(',');
          return c2 != std::string::npos && Number(v.substr(0, c2), &xy[0]) && Number(v.substr(c2 + 1), &xy[1]);
        };
        std::string bad;
        if (key == "move" || key == "look") {
          if (!pair(key == "move" ? st.move : st.look)) return fail("bad numbers in '" + w + "'");
        } else if (key == "tap") {
          if (!Number(v, &st.tap) || st.tap <= 0) return fail("bad number in '" + w + "'");
        } else if (key == "seconds" || key == "release_after") {
          if (!Number(v, key == "seconds" ? &st.seconds : &st.release_after)) return fail("bad number in '" + w + "'");
        } else if (key == "hold") {
          if (!Buttons(v, &st.hold, &bad)) return fail("unknown button '" + bad + "'");
        } else if (key == "press") {
          const size_t slash = v.find('/');
          if (slash == std::string::npos || !Number(v.substr(slash + 1), &st.press_every) || st.press_every <= 0)
            return fail("press wants <buttons>/<seconds>, not '" + w + "'");
          if (!Buttons(v.substr(0, slash), &st.press, &bad)) return fail("unknown button '" + bad + "'");
        } else if (key == "until") {
          if (v != "held" && v != "vehicle") return fail("until wants 'held' or 'vehicle', not '" + v + "'");
          (v == "held" ? st.until_held : st.until_vehicle) = true;
        } else if (key == "aim") {
          if (v != "mouse") return fail("aim wants 'mouse', not '" + v + "'");
          st.mouse_aim = true;
        } else if (key == "crouch") {
          st.crouch = v == "1";
        } else if (key == "death") {
          if (v != "expected") return fail("death wants 'expected', not '" + v + "'");
          st.death_expected = true;
        } else if (key == "measure") {
          std::stringstream ms(v);
          for (std::string m; std::getline(ms, m, ',');) {
            if (std::find_if(std::begin(kMetrics), std::end(kMetrics), [&](const char* k) { return m == k; }) ==
                std::end(kMetrics))
              return fail("unknown metric '" + m + "'");
            st.measure.push_back(m);
          }
        } else {
          return fail("unknown key '" + key + "'");
        }
      }
      if (st.tap > 0 && st.press_every > 0 && st.tap >= st.press_every)
        return fail("tap must be shorter than the press's period");
    } else {
      return fail("unknown line '" + verb + "'");
    }
    c.steps.push_back(st);
  }
  *out = std::move(c);
  return true;
}

bool ParseSpots(const std::string& text, std::vector<Spot>* out, std::string* error) {
  std::vector<Spot> spots;
  std::stringstream lines(text);
  int n = 0;
  for (std::string raw; std::getline(lines, raw);) {
    ++n;
    const std::string line = Trim(raw.substr(0, raw.find('#')));
    if (line.empty()) continue;
    std::stringstream w(line);
    Spot s;
    std::string x, y, z, h, team;
    float t = 0;
    if (!(w >> s.map >> s.name >> x >> y >> z >> h) || !Number(x, &s.pos[0]) || !Number(y, &s.pos[1]) ||
        !Number(z, &s.pos[2]) || !Number(h, &s.heading) ||
        ((w >> team) && (!Number(team, &t) || (t != 1 && t != 2)))) {
      *error = "spots line " + std::to_string(n) + ": wants <map> <name> <x> <y> <z> <heading> [<team 1 or 2>]";
      return false;
    }
    s.team = int(t);
    spots.push_back(s);
  }
  *out = std::move(spots);
  return true;
}

const Spot* FindSpot(const std::vector<Spot>& spots, const std::string& map, const std::string& name) {
  for (const Spot& s : spots)
    if (s.map == map && s.name == name) return &s;
  return nullptr;
}

// The least-squares slope of the distance covered against the time (gaps left out): a stale sample and the catch-up
// after it move one point each off the line, where 1 s windows read a tick fast or slow (regress course-v2: 4.65 for 4.5).
double GroundSpeed(const std::vector<Sample>& s) {
  if (s.empty()) return 0;
  const double from = s.front().t + 1.0;
  double x = 0, y = 0, n = 1, sx = 0, sy = 0, sxx = 0, sxy = 0;  // the first point: (0, 0)
  for (const Pair& p : Pairs(s)) {
    if (p.t < from) continue;
    x += p.dt, y += p.metres, n += 1;
    sx += x, sy += y, sxx += x * x, sxy += x * y;
  }
  const double var = sxx - sx * sx / n;
  return var > 1e-9 ? (sxy - sx * sy / n) / var : 0;
}
double Drift(const std::vector<Sample>& s) { return s.empty() ? 0 : Dist2D(s.front().pos, s.back().pos); }
double Rise(const std::vector<Sample>& s) {
  std::vector<double> tops, times;
  Humps(s, &tops, &times);
  return Median(tops);
}
double AirTime(const std::vector<Sample>& s) {
  std::vector<double> tops, times;
  Humps(s, &tops, &times);
  return Median(times);
}
double PitchMin(const std::vector<Sample>& s) {
  double m = s.empty() ? 0 : s[0].pitch;
  for (const Sample& x : s) m = std::min(m, double(x.pitch));
  return m;
}
double PitchMax(const std::vector<Sample>& s) {
  double m = s.empty() ? 0 : s[0].pitch;
  for (const Sample& x : s) m = std::max(m, double(x.pitch));
  return m;
}
namespace {
constexpr double kHold = 0.2;  // s: a span of uneven server ticks (a tick moves 0.1 m, the next 0.3 m); updates up to 0.1 s apart
// Rates over spans of at least kHold, from each sample to the first one kHold or more later (none across a gap over
// kMaxGap), timed at the span's middle: a short tick and the long or stale one after it average out (reference runs
// pilot-ref-*: per tick, a walk's time to speed read up to 3 s for under 0.6 s, and an aim moved every other tick read
// at double its rate; pilot-rate60/100-*: most ticks repeat the last yaw, read as 0).
struct Span {
  double mid, rate;
};
template <class F>
std::vector<Span> Spans(const std::vector<Sample>& s, size_t from, size_t to, F delta) {
  std::vector<Span> out;
  for (size_t i = from; i < to; ++i) {
    size_t j = i + 1;
    bool gap = false;
    for (; j < to; ++j) {
      gap = gap || s[j].t - s[j - 1].t > kMaxGap;
      if (s[j].t - s[i].t >= kHold - 1e-6) break;
    }
    if (j >= to) break;
    if (!gap) out.push_back({(s[i].t + s[j].t) / 2, delta(s[i], s[j]) / (s[j].t - s[i].t)});
  }
  return out;
}
std::vector<Span> SpeedSpans(const std::vector<Sample>& s) {
  return Spans(s, 0, s.size(), [](const Sample& a, const Sample& b) { return Dist2D(a.pos, b.pos); });
}
double SpeedBefore(const std::vector<Span>& sp, double end) {  // the median over the second before `end`
  std::vector<double> last;
  for (const Span& x : sp)
    if (x.mid >= end - 1.0 && x.mid < end - kHold / 2) last.push_back(x.rate);
  return Median(last);
}
}  // namespace

// NaN: the soldier never got going (under 0.5 m/s), so there is nothing to time.
double TimeToSpeed(const std::vector<Sample>& s, double release) {
  if (s.empty()) return std::nan("");
  const auto sp = SpeedSpans(s);
  const double end = release > 0 ? release : s.back().t;
  const double full = SpeedBefore(sp, end);
  if (full < 0.5) return std::nan("");
  for (const Span& x : sp)
    if (x.mid < end && x.rate >= 0.9 * full) return x.mid - s.front().t;
  return end - s.front().t;
}
// A vehicle's (the spec's jeep tests): the fastest span; the time from the step's start to 8 m/s (NaN: never); and,
// from a step that starts moving (a brake), the time to under 0.3 m/s and the way taken till then (NaN: not moving).
double TopSpeed(const std::vector<Sample>& s) {
  double top = 0;
  for (const Span& x : SpeedSpans(s)) top = std::max(top, x.rate);
  return top;
}
double TimeTo8(const std::vector<Sample>& s) {
  for (const Span& x : SpeedSpans(s))
    if (x.rate >= 8.0) return x.mid - s.front().t;
  return std::nan("");
}
double StopTime(const std::vector<Sample>& s) {
  const auto sp = SpeedSpans(s);
  if (sp.empty() || sp.front().rate < 0.5) return std::nan("");
  for (const Span& x : sp)
    if (x.rate < 0.3) return x.mid - s.front().t;
  return std::nan("");
}
double StopDistance(const std::vector<Sample>& s) {
  const double t = StopTime(s);
  if (std::isnan(t)) return t;
  double way = 0;
  for (size_t i = 1; i < s.size() && s[i].t - s.front().t <= t; ++i) way += Dist2D(s[i - 1].pos, s[i].pos);
  return way;
}
double TimeToStop(const std::vector<Sample>& s, double release) {
  if (s.empty()) return std::nan("");
  const auto sp = SpeedSpans(s);
  if (SpeedBefore(sp, release) < 0.5) return std::nan("");
  for (const Span& x : sp)
    if (x.mid >= release && x.rate < 0.3) return x.mid - release;
  return s.back().t - release;
}
// The first 0.5 s (its ramp) left out.
double YawRate(const std::vector<Sample>& s) {
  std::vector<double> rates;
  for (const Span& x : Spans(s, 0, s.size(), [](const Sample& a, const Sample& b) { return std::fabs(Wrap(b.yaw - a.yaw)); }))
    if (x.mid >= s.front().t + 0.5 + kHold / 2) rates.push_back(x.rate);
  return Median(rates);
}
// Over the stretch from the last sample at the start's pitch to the first at the furthest (its limit, reached within
// 0.8 s), so the time held at the limit is left out.
double PitchRate(const std::vector<Sample>& s) {
  if (s.empty()) return 0;
  size_t far = 0;
  for (size_t i = 0; i < s.size(); ++i)
    if (std::fabs(s[i].pitch - s[0].pitch) > std::fabs(s[far].pitch - s[0].pitch)) far = i;
  size_t end = 0, begin = 0;
  while (std::fabs(s[end].pitch - s[far].pitch) > 1e-3f) ++end;
  while (begin + 1 < end && std::fabs(s[begin + 1].pitch - s[0].pitch) < 1e-4f) ++begin;
  std::vector<double> rates;
  for (const Span& x : Spans(s, begin, end + 1, [](const Sample& a, const Sample& b) { return std::fabs(b.pitch - a.pitch); }))
    rates.push_back(x.rate);
  return Median(rates);
}
// A stretch goes on through dips under 0.25 s: the server's positions come unevenly (a tick moves 0.1 m, the next
// 0.3 m), and single ticks of a 6 m/s sprint read under the threshold (run pilot-seq: 0.57 s of a 4 s sprint).
double SprintTime(const std::vector<Sample>& s) {
  double best = 0, start = 0, last_fast = -1e9;
  for (const Pair& p : Pairs(s)) {
    if (p.metres / p.dt <= 1.1 * kWalkSpeed) continue;
    if (p.t - last_fast >= 0.25) start = p.t;
    last_fast = p.t + p.dt;
    best = std::max(best, last_fast - start);
  }
  return best;
}

// The step's first weapon in hand (an empty name, before a life's first switch, is none) to the first sample of
// another: a switch pressed at the step's start, its draw (the server's name of the weapon in hand, bots.cpp).
double DrawTime(const std::vector<Sample>& s) {
  std::string from;
  for (const Sample& x : s) {
    if (x.held.empty()) continue;
    if (from.empty()) from = x.held;
    else if (x.held != from) return x.t - s.front().t;
  }
  return std::nan("");
}

double SeatTime(const std::vector<Sample>& s) {
  for (const Sample& x : s)
    if (x.vehicle != s.front().vehicle) return x.t - s.front().t;
  return std::nan("");
}

Runner::Runner(Course course, std::vector<Spot> spots, std::string map)
    : course_(std::move(course)), spots_(std::move(spots)), map_(std::move(map)) {}

std::vector<Result> Runner::TakeResults() {
  std::vector<Result> out;
  out.swap(results_);
  return out;
}
bool Runner::Done() const { return index_ >= course_.steps.size(); }

void Runner::Next() {
  ++index_;
  phase_ = Phase::kStart, tries_ = 0, since_ = -1, samples_.clear();
}
void Runner::Skip(const std::string& note) {
  const Step& st = course_.steps[index_];
  if (st.kind == Step::kAct) results_.push_back({st.name, "", 0, "skipped", note});
}
bool Runner::Blocked(const Step& st, std::string* note) const {
  if (!FindSpot(spots_, map_, st.spot)) return *note = "no spot " + st.spot + " on " + map_, true;
  for (const auto& [spot, why] : blocked_)
    if (spot == st.spot) return *note = why, true;
  return false;
}

// Spawned, walked to the spot and turned to its heading: kInput with nothing to do when there (the caller goes on).
Action Runner::Position(const Sample& s, const Spot& spot, double heading, int kit) {
  Action a;
  a.step = int(index_), a.spot = spot, a.kit = kit;
  // Every placing action of an at <spot> spawn step says so (a stuck walk's new life too: without it the server put the
  // spawn points back and moved them again, run pilot-tripod6-wake).
  a.spawn_at = index_ < course_.steps.size() && course_.steps[index_].spawn_at;
  kit_respawn_ = false;
  if (!s.alive) {  // a new life gets a new try at walking straight
    straight_best_ = 1e9, straight_at_ = s.t, straight_off_ = false, deploy_kit_ = kit;
    a.spawn_at = index_ < course_.steps.size() && course_.steps[index_].spawn_at;
    return a.kind = Action::kSpawnAt, a;
  }
  if (kit >= 0 && life_kit_ != kit) {  // another class's life: a new one, deployed with this class
    if (kit_asked_at_ < 0) kit_asked_at_ = s.t;
    kit_respawn_ = a.kit_change = true;
    return a.kind = Action::kRespawn, a;
  }
  // Fell off the spot mid-step (the user, 6 Dec 2026: redeploy and go on): a new life, asked until this one ends.
  if (fell_) {
    if (kit_asked_at_ < 0) kit_asked_at_ = s.t;
    kit_respawn_ = true;
    return a.kind = Action::kRespawn, a;
  }
  // Seated (a gun beside its spot): there, as it is aimed (run pilot-aa2-wake: the walk back pressed B to get out).
  if (!s.vehicle.empty()) return a.kind = Action::kInput, a;
  const double d = Dist2D(s.pos, spot.pos);
  // at <spot> spawn: a life there, never a walk (the user, 5 Dec 2026): one alive elsewhere ends for a new one.
  // Asked each tick until the life ends: timed as a class's new life is (kKitChange), not counted as stuck walks (run
  // pilot-tripod3-wake: 5 ticks' asks gave the spot up in 0.17 s); deaths on the way still end it (kMaxDeathsOnWay).
  if (index_ < course_.steps.size() && course_.steps[index_].spawn_at && d > kSpawnNear) {
    if (kit_asked_at_ < 0) kit_asked_at_ = s.t;
    kit_respawn_ = a.spawn_at = true;
    return a.kind = Action::kRespawn, a;
  }
  if (d > kAtDistance) {
    if (d < best_ - 2.0) best_ = d, improved_at_ = s.t;
    if (s.t - improved_at_ > kNoProgress) {
      improved_at_ = s.t;
      return a.kind = Action::kRespawn, a;
    }
    if (d < straight_best_ - 1.0) straight_best_ = d, straight_at_ = s.t;
    if (s.t - straight_at_ > kStraightStall) straight_off_ = true;
    if (straight_off_ || d > kStraight) return a.kind = Action::kGoto, a;
    const double to = std::atan2(-(spot.pos[0] - s.pos[0]), spot.pos[2] - s.pos[2]), off = Wrap(to - s.yaw);
    a.kind = Action::kInput;
    a.input.look[0] = float(off);
    if (std::fabs(off) < kStraightTurn) a.input.move[1] = d > 3.0 ? 1.0f : 0.5f;
    return a;
  }
  const double err = Wrap(heading - s.yaw);
  // A turn that never comes counts as no way there too (run pilot-move-wake2: at the spot, not turning, 5 minutes).
  if (std::fabs(err) > kAtHeading) {
    if (std::fabs(err) < best_err_ - 0.1) best_err_ = std::fabs(err), improved_at_ = s.t;
    if (s.t - improved_at_ > kNoProgress) {
      improved_at_ = s.t, best_err_ = 1e9;
      return a.kind = Action::kRespawn, a;
    }
  }
  a.kind = Action::kInput;
  // At least as hard as 0.3 rad off: a smaller error times the player's turn gain (2.5) stays in the right stick's
  // dead zone, and the turn never ends (run pilot-smoke-wake: 0.14 rad off for good).
  if (std::fabs(err) > kAtHeading) a.input.look[0] = float(err > 0 ? std::max(err, 0.3) : std::min(err, -0.3));
  return a;
}

void Runner::Finish(const Step& st, const std::vector<Sample>& samples) {
  const double release = st.release_after > 0 ? t0_ + st.release_after : 0;
  // What the step saw, in each result's note: a value of 0 from a soldier that never moved reads differently from one
  // that moved and measured 0.
  float ylo = 1e9f, yhi = -1e9f, wlo = 1e9f, whi = -1e9f;
  for (const Sample& x : samples)
    ylo = std::min(ylo, x.pos[1]), yhi = std::max(yhi, x.pos[1]), wlo = std::min(wlo, x.yaw), whi = std::max(whi, x.yaw);
  char note[400];
  std::snprintf(note, sizeof(note), "%zu samples, height %.2f to %.2f, yaw %.2f to %.2f, from %.1f %.1f %.1f",
                samples.size(), ylo, yhi, wlo, whi, samples.empty() ? 0.0f : samples[0].pos[0],
                samples.empty() ? 0.0f : samples[0].pos[1], samples.empty() ? 0.0f : samples[0].pos[2]);
  if (left_at_ >= 0)
    std::snprintf(note + std::strlen(note), sizeof(note) - std::strlen(note), ", left the strip at %.1f s", left_at_);
  std::string held;  // the weapons in hand, in turn (a switch's result: "held Thompson>M18_US")
  std::string last;
  for (const Sample& x : samples)
    if (!x.held.empty() && x.held != last) held += (held.empty() ? ", held " : ">") + x.held, last = x.held;
  std::strncat(note, held.c_str(), sizeof(note) - std::strlen(note) - 1);
  std::string seats;  // the seats it sat in, in turn ("seat aa_bofors"; on foot "-")
  bool any_seat = false;
  for (const Sample& x : samples) any_seat |= !x.vehicle.empty();
  if (any_seat)
    for (size_t i = 0; i < samples.size(); ++i)
      if (i == 0 || samples[i].vehicle != samples[i - 1].vehicle)
        seats += (seats.empty() ? ", seat " : ">") + (samples[i].vehicle.empty() ? std::string("-") : samples[i].vehicle);
  std::strncat(note, seats.c_str(), sizeof(note) - std::strlen(note) - 1);
  if (st.measure.empty()) results_.push_back({st.name, "done", st.seconds, "ok", note});
  for (const std::string& m : st.measure) {
    const double v = m == "speed"           ? GroundSpeed(samples)
                     : m == "drift"         ? Drift(samples)
                     : m == "rise"          ? Rise(samples)
                     : m == "air_time"      ? AirTime(samples)
                     : m == "yaw_rate"      ? YawRate(samples)
                     : m == "pitch_rate"    ? PitchRate(samples)
                     : m == "pitch_min"     ? PitchMin(samples)
                     : m == "pitch_max"     ? PitchMax(samples)
                     : m == "time_to_speed" ? TimeToSpeed(samples, release)
                     : m == "time_to_stop"  ? TimeToStop(samples, release)
                     : m == "draw_time"     ? DrawTime(samples)
                     : m == "seat_time"     ? SeatTime(samples)
                     : m == "top_speed"     ? TopSpeed(samples)
                     : m == "time_to_8"     ? TimeTo8(samples)
                     : m == "stop_time"     ? StopTime(samples)
                     : m == "stop_distance" ? StopDistance(samples)
                                            : SprintTime(samples);
    if (std::isnan(v))
      results_.push_back({st.name, m, 0, "failed",
                          std::string(m == "draw_time"   ? "the weapon in hand never changed; "
                                      : m == "seat_time" ? "the seat never changed; "
                                                         : "never moved; ") + note});
    else results_.push_back({st.name, m, v, "ok", note});
  }
}

Action Runner::Tick(const Sample& s) {
  const bool died = last_alive_ && !s.alive;
  if (!s.alive) fell_ = false;
  if (!last_alive_ && s.alive) life_kit_ = deploy_kit_, kit_asked_at_ = -1;  // a new life, deployed as last asked
  // Its primary in hand tells the class it really has (a deploy that took another: run pilot-charges2-wake).
  if (s.alive && KitOfPrimary(s.held) >= 0) life_kit_ = KitOfPrimary(s.held);
  last_alive_ = s.alive;
  if (s.alive) alive_at_ = s.t;
  while (index_ < course_.steps.size()) {
    const Step& st = course_.steps[index_];
    std::string why;
    if (Blocked(st, &why)) {
      Skip(why);
      Next();
      continue;
    }
    const Spot& spot = *FindSpot(spots_, map_, st.spot);
    if (phase_ == Phase::kStart) {
      phase_ = Phase::kPosition;  // every step starts at its spot's start, facing the way it moves
      since_ = s.t, t0_ = s.t, deaths_on_way_ = 0, respawns_on_way_ = 0, samples_.clear();
      best_ = 1e9, best_err_ = 1e9, improved_at_ = s.t, straight_best_ = 1e9, straight_at_ = s.t, straight_off_ = false;
    }
    if (phase_ == Phase::kPosition) {
      if (died && ++deaths_on_way_ >= kMaxDeathsOnWay) {
        blocked_.push_back({st.spot, "could not reach " + st.spot + " (" + std::to_string(kMaxDeathsOnWay) + " deaths)"});
        continue;
      }
      if (!s.alive && s.t - std::max(since_, alive_at_) > st.seconds + kNoSamples) {
        if (st.kind == Step::kAct) results_.push_back({st.name, "", 0, "failed", "no samples"});
        else blocked_.push_back({st.spot, "no samples at " + st.spot});
        Next();
        continue;
      }
      const bool moves = st.kind == Step::kAct && (st.move[0] != 0 || st.move[1] != 0);
      const double face = spot.heading + (moves ? kStrafeSign * std::atan2(st.move[0], st.move[1]) : 0.0);
      Action a = Position(s, spot, face, st.kit);
      if (kit_respawn_ && s.t - kit_asked_at_ > kKitChange) {
        blocked_.push_back({st.spot, (a.spawn_at ? "no life at " + st.spot : "no life of kit " + std::to_string(st.kit)) +
                                         " in " + std::to_string(int(kKitChange)) + " s"});
        continue;
      }
      // A death asked for that never comes (the game ignoring it) must not ask forever: the 5th time, give up.
      if (a.kind == Action::kRespawn && !kit_respawn_ && ++respawns_on_way_ > kMaxDeathsOnWay) {
        blocked_.push_back({st.spot, "could not reach " + st.spot + " (stuck, " + std::to_string(kMaxDeathsOnWay) +
                                         " new lives asked)"});
        continue;
      }
      if (a.kind != Action::kInput || a.input.look[0] != 0) return a;
      needs_position_ = false;
      if (st.kind == Step::kAt) {
        Next();
        continue;
      }
      phase_ = st.kind == Step::kSurvey ? Phase::kSurvey : Phase::kAct;
      t0_ = s.t, samples_.clear();
    }
    if (phase_ == Phase::kSurvey) {
      if (!s.alive) {
        blocked_.push_back({st.spot, "the survey of " + st.spot + " died"});
        needs_position_ = true;
        Next();
        continue;
      }
      samples_.push_back(s);
      if (Drift(samples_) < kSurveyLength && s.t - t0_ < kSurveySeconds) {
        Action a;
        a.kind = Action::kInput, a.step = int(index_), a.input.move[1] = 1.0f;
        return a;
      }
      float lo = samples_[0].pos[1], hi = lo;
      for (const Sample& x : samples_) lo = std::min(lo, x.pos[1]), hi = std::max(hi, x.pos[1]);
      const bool flat = hi - lo < kSurveySpread && Drift(samples_) >= kSurveyMin;
      results_.push_back({"survey", "spread", hi - lo, flat ? "ok" : "failed",
                          flat ? "" : "covered " + std::to_string(int(Drift(samples_))) + " m"});
      if (!flat) blocked_.push_back({st.spot, "the survey of " + st.spot + " failed"});
      needs_position_ = true;
      Next();
      continue;
    }
    // kAct
    if (!s.alive) {
      if (st.death_expected && !samples_.empty()) {
        results_.push_back({st.name, "death", s.t - t0_, "death", ""});
        needs_position_ = true;
        Next();
        continue;
      }
      if (!samples_.empty()) {  // alive in the step until now: a death
        needs_position_ = true;
        if (++tries_ >= 2) {
          results_.push_back({st.name, "", 0, "failed", "died twice"});
          Next();
          continue;
        }
        results_.push_back({st.name, "", 0, "interrupted", "died at " + std::to_string(s.t - t0_) + " s"});
        phase_ = Phase::kPosition, since_ = s.t, deaths_on_way_ = 0, respawns_on_way_ = 0, samples_.clear();
        best_ = 1e9, best_err_ = 1e9, improved_at_ = s.t, straight_best_ = 1e9, straight_at_ = s.t, straight_off_ = false;
        continue;
      }
      phase_ = Phase::kPosition;
      continue;
    }
    const Spot* here = s.vehicle.empty() ? FindSpot(spots_, map_, st.spot) : nullptr;
    if (here && !samples_.empty() && s.pos[1] < here->pos[1] - kFallen) {  // off the platform: as a death
      needs_position_ = true, fell_ = true;
      if (++tries_ >= 2) {
        results_.push_back({st.name, "", 0, "failed", "fell off twice"});
        Next();
        continue;
      }
      results_.push_back({st.name, "", 0, "interrupted", "fell off at " + std::to_string(s.t - t0_) + " s"});
      phase_ = Phase::kPosition, since_ = s.t, deaths_on_way_ = 0, respawns_on_way_ = 0, samples_.clear();
      best_ = 1e9, best_err_ = 1e9, improved_at_ = s.t, straight_best_ = 1e9, straight_at_ = s.t, straight_off_ = false;
      continue;
    }
    if (samples_.empty()) t0_ = s.t, left_at_ = -1;
    samples_.push_back(s);
    const double t = s.t - t0_;
    const auto first = std::find_if(samples_.begin(), samples_.end(), [](const Sample& x) { return !x.held.empty(); });
    const bool changed = (st.until_held && first != samples_.end() && !s.held.empty() && s.held != first->held) ||
                         (st.until_vehicle && s.vehicle != samples_.front().vehicle);
    if (t >= st.seconds || changed) {
      std::vector<Sample> kept;  // up to where it left the strip: standing at its edge is not the step's movement
      for (const Sample& x : samples_)
        if (left_at_ < 0 || x.t - t0_ < left_at_) kept.push_back(x);
      Finish(st, kept);
      Next();
      continue;
    }
    Action a;
    a.kind = Action::kInput, a.step = int(index_);
    bool moving = st.release_after <= 0 || t < st.release_after;
    // Only the surveyed strip is known to be flat ground; a seated pilot drives where it goes (a vehicle leaves 25 m
    // in a second).
    if (const Spot* spot = s.vehicle.empty() ? FindSpot(spots_, map_, st.spot) : nullptr) {
      const double h = spot->heading, dx = s.pos[0] - spot->pos[0], dz = s.pos[2] - spot->pos[2];
      const double along = -std::sin(h) * dx + std::cos(h) * dz, side = std::cos(h) * dx + std::sin(h) * dz;
      if (along > kSurveyLength || std::fabs(side) > kSurveyWidth / 2) {
        moving = false;
        if (left_at_ < 0) left_at_ = t;
      }
    }
    a.input.move[0] = moving ? st.move[0] : 0, a.input.move[1] = moving ? st.move[1] : 0;
    if (st.look[0] != 0 || st.look[1] != 0) a.input.raw_look = true, a.input.look[0] = st.look[0], a.input.look[1] = st.look[1];
    a.input.buttons = moving ? st.hold : uint16_t(st.hold & ~kSprint);
    // A standing sprint from a crouch: stand up first (the crouch's press below), then sprint. The two at once, the
    // stand cancelled the sprint (run pilot-ads-crouch2: 4.48 m/s); and before 0.4.8.8 both sticks' clicks together
    // opened the graphics panel, which kept the pad.
    if (!st.crouch && s.crouched) a.input.buttons &= uint16_t(~kSprint);
    if (st.mouse_aim) a.input.buttons |= kMouseAim;
    // 1 ms over: press_every is a float, and a tick on a period (3 ticks of 1/30 s for 0.1 s) fell just short of it.
    if (st.press && std::fmod(t + 1e-3, st.press_every) < (st.tap > 0 ? st.tap : kPress) + 1e-3) a.input.buttons |= st.press;
    // The pose is a toggle: pressed while the soldier's differs from the step's, 0.6 s apart for the game to show it.
    // A sprint stands the soldier up, so a crouched sprint's press is at its start only.
    if (s.t - crouch_at_ < kPress) {
      a.input.buttons |= kCrouch;
    } else if (s.crouched != st.crouch && s.t - crouch_at_ >= kPoseWait &&
               (!(st.hold & kSprint) || !st.crouch || t < kPress)) {
      crouch_at_ = s.t;
      a.input.buttons |= kCrouch;
    }
    return a;
  }
  Action done;
  done.kind = Action::kDone;
  return done;
}

}  // namespace bf1943::pilot
