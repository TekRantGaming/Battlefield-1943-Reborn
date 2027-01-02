// What a bot can notice (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, before SightOf.
//
// All bots together had half a millisecond of sight rays a tick, first come first served. With 48 bots on Guadalcanal 118 looks a
// second found it used up, and who came last in the tick saw nothing at all, whoever stood before them. Now an enemy close by is
// always looked at, a wall between two is not looked through again for a moment, the budget follows what the tick has left, and
// the bots' thoughts do not fall together on one tick.
namespace fresh {

// How much faster than the calendar this program's clocks run: a developer's rounds at five times the speed (BF_DEV_TIME_FACTOR). A ray
// takes five times as long by such a clock, so a budget by it has to be five times as large, or the bots see less than in a real match.
double Faster() {
#if defined(BF_DEV_TOOLS)
  static const double k = [] {
    const char* v = std::getenv("BF_DEV_TIME_FACTOR");
    return v ? std::clamp(std::atof(v), 1.0, 20.0) : 1.0;
  }();
  return k;
#else
  return 1.0;
#endif
}

double SightBudget(double old_ms) {
  if (!On(kNotice)) return old_ms;
  if (Faster() > 1.0) return old_ms * 3.0 * Faster();
  // Three times as much on a tick with time to spare; what it was on a server that is hard pressed.
  static Clock::time_point last{};
  static double gap = 16.7;
  const auto now = Clock::now();
  if (last != Clock::time_point{}) gap += 0.05 * (std::min(100.0, std::chrono::duration<double, std::milli>(now - last).count()) - gap);
  last = now;
  return gap > 18.5 ? old_ms : old_ms * 3.0;
}

// The eyes and ears of a person: movement is noticed to the side as well as in front, and running feet behind it are heard.
void Sharpen(brain::Tuning& t) {
  if (!On(kNotice)) return;
  t.fov_peripheral = std::max(t.fov_peripheral, 3.3f);
  t.detect_falloff *= 1.35f;
  t.hear_sprint = std::max(t.hear_sprint, 16.0f + 3.0f * float(t.level));
  t.hear_walk = std::max(t.hear_walk, 8.0f + 1.5f * float(t.level));
}

// How fast what lies in the corner of the eye is noticed, close by (the brain gives it 0.22 of the middle's rate, at any range).
float SideRate(float rate, const brain::Tuning& t, const brain::Bearing& b, const brain::Cues& c) {
  if (!On(kNotice) || b.off_h <= t.fov_h * 0.5f || b.dist > 40.0f) return rate;
  if (rate <= 0.0f) {  // someone who stands still, a few steps off
    if (b.dist > 10.0f || b.off_h > t.fov_peripheral * 0.5f || b.off_v > t.fov_v_up || b.off_v < -t.fov_v_down) return rate;
    return 0.35f / std::max(t.detect_time, 0.05f);
  }
  return rate * (b.dist < 15.0f ? 2.2f : 1.5f);
}

// Looks it takes whatever the budget: the enemies within 30 m, three of them at most.
bool CloseBy(float dist, int musts) {
  return On(kNotice) && dist < 30.0f && musts < 3;
}
int LooksAThought() {
  return On(kNotice) ? 5 : 3;
}

// How long "there is a wall between" holds: longer for those far off. (Seen: 0.3 s, as before.)
std::chrono::milliseconds MemoTime(int sight, float dist) {
  return std::chrono::milliseconds(sight == 0 && On(kNotice) ? (dist > 60.0f ? 700 : dist > 30.0f ? 450 : 300) : 300);
}

// The next thought: a quarter of a second on from the last, not from this tick. (Counted from the tick, every bot that was late at
// a hitch thought on the same tick from then on.)
Clock::time_point NextThought(Clock::time_point last, Clock::time_point now, int index) {
  if (!On(kNotice)) return now + std::chrono::milliseconds(250);
  const auto next = last + std::chrono::milliseconds(250);
  return next > now + std::chrono::milliseconds(60) ? next : now + std::chrono::milliseconds(125 + (index * 37) % 200);
}

// Which of the things it noticed but has not made out it turns to: the most certain one, and what is close by before what is far.
// (A team mate's callout from 80 m off counted more than running feet 20 m behind it, and it was shot from behind.)
float Urges(const Bot::Contact& c, const float pos[3]) {
  if (!On(kNotice)) return c.awareness;
  const float d = Dist2D(pos, c.visible ? c.seen_pos : c.heard_pos);
  return c.awareness + 0.6f * std::max(0.0f, 1.0f - d / 40.0f);
}
// Heard a moment ago, close by: it turns to that whatever else it was watching.
bool AtItsBack(const Bot::Contact& c, const float pos[3], Clock::time_point now) {
  return On(kNotice) && !c.visible && now - c.heard_at < std::chrono::milliseconds(1500) && Dist2D(pos, c.heard_pos) < 25.0f;
}

// Where a walking bot looks: along its way, a little to both sides, and now and then over its shoulder.
float Glance(const Bot& bot, Clock::time_point now) {
  if (!On(kNotice) || bot.sprint) return 0.0f;
  const float t = std::chrono::duration<float>(now.time_since_epoch() % std::chrono::hours(1)).count() + 3.7f * float(bot.index);
  const float turn = std::fmod(t, 9.0f + float(bot.index % 5));
  if (turn < 0.9f) return bot.index % 2 ? 2.3f : -2.3f;
  return 0.5f * std::sin(0.8f * t);
}

}  // namespace fresh
