// When the game begins its next frame while the graphics card or the screen is the limit (late_begin.h).
#include "late_begin.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace bf::sync {
namespace {

// A frame comes to the card so much before the card needs it: this, and a part of the card's time for a frame, which is
// never quite the same.
constexpr double kMarginMs = 0.5, kMarginPart = 0.03;
// So many of the last frames took longer to the card than the time that is reckoned with. More would come too late, and
// with fewer a single long frame would make all after it begin early.
constexpr uint32_t kLonger = 2;
// The newest frame that is known to be through is no older than this. The game is never further ahead: with V-Sync NVIDIA's
// driver for Windows has seven pictures in line.
constexpr uint64_t kOldest = 12;
constexpr uint32_t kUnseen = 8;
constexpr double kLongestMs = 100.0;
// A picture that misses its refresh is seen: the one before it stands twice as long. So a frame is to be ready some time
// before: as long before as the system takes a picture (`ahead_`), which is learned from those that came too late for no
// other reason, and as much as the latest frame of the last seconds was later than it should be. One that was later than
// kLatestMost does not count: no time that a player would not feel would have saved its picture.
constexpr double kAheadStep = 0.5, kAheadDown = 0.0001;  // the way back takes minutes
constexpr double kInTime = 0.3;  // a frame that begins no later than this after its moment began in time
constexpr double kLatestMost = 8.0;
// One picture that came too late may be a stop of the system, or the word of it came late. When the system really takes them so
// early, the others that were ready no sooner came too late as well. So two of them have, and a quarter of all.
constexpr uint32_t kMissedTwo = 2, kMissedPart = 4;
constexpr float kAsLate = 0.25f;
// A limit of 60 and a screen of 59.94 or 60.02 are the same beat. The system's word for the screen's rate is rounded down, 59 for
// 59.94 and 23 for 23.976.
constexpr double kSameBeat = 0.005, kRounded = 0.045;
// A picture that comes by more than this part of a refresh beside one was not held by it.
constexpr double kBetween = 0.2;
// Two pictures whose time apart is further than this from whole refreshes did not both come with one. The word of a refresh that
// was one comes as much late, now and then for a second on end, so it takes many of them.
constexpr double kOffBeatMs = 0.15;
constexpr uint32_t kFollowed = 64;
// A picture that is ready so long before a refresh is surely shown by it, whatever the driver and the system do in between.
constexpr double kSurely = 3.0;
// With LateBegin::keep a picture is ready so much sooner than it has to be, but no more than a refresh.
constexpr double kKeptMs = 8.5;
// Of so many pictures so few may be lost, which is one of 2,000. It keeps as many whole refreshes in hand as that takes.
constexpr uint64_t kWatched = 6000;
constexpr uint32_t kMayLose = 3;
// What was late within so many pictures had one cause, as a frame of 50 ms, for which several pictures are lost.
constexpr uint64_t kSameStop = 16;

// When the screen refreshed that we heard of at this moment. The word of it comes late now and then, and the screen itself
// keeps its beat. After a longer pause nobody knows where the beat is. `each`: we hear of every refresh. Then a word that
// comes most of a refresh late is late and not the next one's, for it cannot come before its refresh.
double on_the_beat(double before, double at, double refresh, bool each) {
  constexpr double kPause = 16;
  if (before <= 0 || refresh <= 0 || at - before > kPause * refresh) return at;
  const double beat = before + std::floor((at - before) / refresh + (each ? 0.2 : 0.25)) * refresh;
  return at - 0.9 * std::max(0.0, at - beat);
}

}  // namespace

const LateBegin::Frame* LateBegin::find(uint64_t number) const {
  const Frame& f = frames_[number % kFrames];
  return f.number == number ? &f : nullptr;
}

void LateBegin::begun(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  Frame f{number, at};
  if (const double refresh = target_locked(number); refresh > 0) {
    f.kept = kept_locked(number);
    const double ready = refresh - early_locked(number);
    if (at <= ready - highest_cost_locked() - lead_locked() + kInTime) f.refresh = refresh, f.ready = ready;
  }
  draining_ = false;
  of(number) = f;
}

void LateBegin::held(uint64_t number, double from, double to) {
  std::lock_guard<std::mutex> hold(lock_);
  Frame& f = of(number);
  if (f.number == number && f.begun > 0) f.held += std::max(0.0, to - std::max(from, f.begun));
}

void LateBegin::submitted(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  Frame& f = of(number);
  if (f.number != number || f.begun <= 0) return;
  f.submitted = at;
  leads_[lead_count_++ % kLeads] = float(std::max(0.0, at - f.begun - f.held));
}

void LateBegin::done(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  Frame& f = of(number);
  if (f.number != number) return;
  f.done = at;
  if (number <= newest_done_) return;
  newest_done_ = number;
  const Frame* const before = find(number - 1);
  const bool busy = before && before->done > 0 && f.submitted > 0 && f.submitted <= before->done;
  newest_cost_ = busy ? std::max(0.0, at - before->done) : 0;
  reckon_shown_locked(f);
}

void LateBegin::worked(double ms) {
  std::lock_guard<std::mutex> hold(lock_);
  costs_[cost_count_++ % kCosts] = float(ms);
}

void LateBegin::shown(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  Frame& f = of(number);
  if (f.number != number || number <= newest_shown_) return;
  f.shown = f.told = at;
  newest_shown_ = number;
  refreshed_ = refresh_heard_ = 0;  // the driver itself has a word for it
  const Frame *const before = find(number - 1), *const second = find(number - 2);
  const double refresh = refresh_locked();
  if (!before || before->shown <= 0 || refresh <= 0) return;
  f.shown = on_the_beat(before->shown, at, refresh, false);
  // Two pictures never come at one refresh. When the word of the one before came a refresh behind the word of its own
  // predecessor, this one came too early. When that took two refreshes, that word was late, and this one is right. With a frame
  // limit that lets each stand for several it is the same with so many.
  // Where each has its place one that was late is followed by one that is not.
  const double each = (place_ > 0 ? 1 : stands_for_locked(number)) * refresh, off = 0.5 * refresh;
  if (const double step = second && second->shown > 0 ? before->shown - second->shown : 0;
      std::abs(step - each) < off && at - before->shown < each - off && at >= before->shown - off)
    f.shown = before->shown + each;
  heard_locked(at, f.shown);
  watch_place_locked(number, f.shown);
  watch_followed_locked(number);
  judge_locked(number - 1);
  watch_lost_locked(number);
  watch_beat_locked();
}

double LateBegin::refresh_after(double at) const {
  std::lock_guard<std::mutex> hold(lock_);
  const Frame* const newest = find(newest_shown_);
  const double refresh = refresh_locked();
  if (!newest || newest->shown <= 0 || refresh <= 0) return at;
  const double least = stands_for_locked(newest_shown_ + 1);
  return newest->shown + std::max(least, std::ceil((at - newest->shown) / refresh)) * refresh;
}

void LateBegin::refreshed(double at) {
  std::lock_guard<std::mutex> hold(lock_);
  const double refresh = refresh_locked();
  if (at <= refresh_heard_ || refresh <= 0) return;
  refresh_heard_ = at;
  refreshed_ = on_the_beat(refreshed_, at, refresh, true);
  heard_locked(at, refreshed_);
}

// A word of the screen, and the refresh that it is of. Each comes a little late, and some come very late. So what a refresh
// takes is measured over half of the last words, from each of the newer half to one of the older, and the middle of it holds.
void LateBegin::heard_locked(double at, double refreshed) {
  const auto word = [this](uint32_t i) -> Word& { return words_[i % kWords]; };
  const uint32_t n = word_count_++;
  word(n) = {at, refreshed, 0};
  if (n) {
    const double refreshes = std::round((refreshed - word(n - 1).refreshed) / refresh_locked());
    word(n).refresh = word(n - 1).refresh + uint32_t(std::max(0.0, refreshes));
  }
  const uint32_t half = std::min(word_count_, kWords) / 2;
  if (half < kRefreshes / 2) return;
  // Pictures that come faster than the screen refreshes are not held by it: the driver leaves V-Sync out.
  measured_ = (at - word(n + 1 - 2 * half).at) / (2 * half - 1);
  if (measured_ < 0.9 * told_) return;
  float one[kWords / 2];
  for (uint32_t i = 0; i < half; ++i) {
    const Word &a = word(n - i), &b = word(n - i - half);
    one[i] = float((a.at - b.at) / std::max(1u, a.refresh - b.refresh));
  }
  std::nth_element(one, one + half / 2, one + half);
  measured_ = one[half / 2];
}

void LateBegin::line(uint32_t pictures) {
  std::lock_guard<std::mutex> hold(lock_);
  line_ = std::max(line_, pictures);
}

void LateBegin::keep(bool wanted, uint32_t least, uint32_t most) {
  std::lock_guard<std::mutex> hold(lock_);
  kept_ = wanted, most_ = std::min(most, kMoreMost), least_ = std::min(least, most_);
  more_ = std::clamp(more_, least_, most_);
}

// The card is through with the frame: the refresh that shows it.
void LateBegin::reckon_shown_locked(Frame& f) {
  const double refresh = refresh_locked();
  constexpr uint32_t kFollows = 2;
  if (refreshed_ <= 0 || refresh <= 0 || word_count_ <= kRefreshes || follows_ >= kFollows) return;
  // When many words came late, or after a pause, nobody knows how many pictures are in line. When it is so again and again right
  // behind the wait for the line's end, the screen itself follows the pictures: it refreshes when one comes, and there is
  // nothing to reckon with.
  uint32_t even = 0;
  for (uint32_t i = word_count_ - kRefreshes; i < word_count_; ++i)
    even += std::abs(words_[i % kWords].at - words_[(i - 1) % kWords].at - refresh) < 0.1 * refresh;
  if (even < kRefreshes - kRefreshes / 4 || f.done - refreshed_ > kOldest * refresh) {
    if (!line_) follows_ = drained_ && word_count_ - drained_ < kWords ? follows_ + 1 : 0;
    line_ = kUnseen;
    return;
  }
  // Counted from the newest refresh, so that nothing adds up from picture to picture.
  double at = std::ceil((f.done + kSurely - refreshed_) / refresh);
  if (const Frame* const before = find(f.number - 1); before && before->shown > 0)
    at = std::max(at, std::round((before->shown - refreshed_) / refresh) + 1);
  if (lead_count_ >= kLeads && cost_count_ >= kCosts && line_)
    at += std::exchange(line_, 0u), draining_ = true, drained_ = word_count_;
  f.shown = refreshed_ + at * refresh;
  newest_shown_ = f.number;
  ahead_ = kSurely;
  watch_place_locked(f.number, f.shown);
  judge_locked(f.number - 1);
}

void LateBegin::screen_rate(double hertz) {
  std::lock_guard<std::mutex> hold(lock_);
  told_ = hertz > 0 ? 1000.0 / hertz : 0;
  off_beat_ = false, place_ = 0, between_ = followed_ = 0;
  word_count_ = 0, measured_ = 0, drained_ = 0, follows_ = 0;
  more_ = least_, stop_count_ = 0, behind_ = behind_before_ = counted_ = 0;
}

double LateBegin::limited(uint64_t number, double now, double period, bool screen) {
  std::lock_guard<std::mutex> hold(lock_);
  if (period != period_) period_ = period, off_beat_ = false, place_ = 0, between_ = followed_ = 0;
  const double refresh = screen && !off_beat_ && word_count_ >= kRefreshes ? refresh_locked() : 0;
  const double count = refresh > (1 - kRounded) * told_ ? std::max(1.0, std::round(period / refresh)) : 0;
  const bool same = period <= count * refresh * (1 + kSameBeat) && (count == 1 || period >= count * refresh * (1 - kSameBeat));
  // Pictures that came faster than the limit wants while it kept to their beat: nothing holds them to a refresh.
  if (on_beat_ && refresh > 0 && !same && refresh * std::max(1.0, std::round(period / told_)) < period) off_beat_ = true;
  if (!same || target_locked(number) <= 0) {
    on_beat_ = 0, each_until_ = 0, place_ = 0;
    return 0;
  }
  ++on_beat_;
  if (each_ != uint32_t(count)) place_ = 0, between_ = followed_ = 0;
  each_ = uint32_t(count), each_until_ = number + 1;
  if (each_ == 1) return place_ = 0, 1;  // long over: the screen alone holds the game
  // Behind a frame that took longer than the limit's time for one the places begin anew, as the limit's own clock does.
  if (place_ > 0 && now > place_locked(number) - refresh + each_ * refresh) place_ = 0;
  double place = target_locked(number);
  if (place_ <= 0) place += std::max(0.0, std::ceil((now - (place - refresh)) / refresh)) * refresh;
  place_ = place, placed_ = number;
  Frame& f = of(number);
  const bool begun = f.number == number && f.begun > 0;
  const double swap = place - refresh;
  // This wait is no part of the frame's way to the card. If it were, the next frames would begin early enough for it, and find
  // it there again.
  if (begun) f.held += std::max(0.0, swap - now);
  return swap;
}

// The places keep to the refreshes, by a little for each picture, so one word that is wrong moves none. When most pictures come
// between the refreshes the screen follows them, and the places would run away with it.
void LateBegin::watch_place_locked(uint64_t number, double at) {
  if (place_ <= 0) return;
  const double refresh = refresh_locked(), ahead = (at - place_locked(number)) / refresh, off = (ahead - std::round(ahead)) * refresh;
  const double most = kSameBeat * period_;
  place_ += std::clamp(off, -most, most);
  if (std::abs(off) > kBetween * refresh) {
    if (++between_ >= kRefreshes) off_beat_ = true;
  } else if (between_) {
    --between_;
  }
}

// The places above go with the pictures by a little for each, so on a screen that follows them they can look like a beat for
// good, and the game would keep to a clock that is not there. But the time between two pictures is then what it was between the
// card's ends of them, while a screen with a beat makes whole refreshes of that.
void LateBegin::watch_followed_locked(uint64_t number) {
  const Frame *const f = find(number), *const before = find(number - 1);
  if (place_ <= 0 || !f || !before || f->done <= 0 || before->done <= 0 || before->told <= 0) return;
  const double refresh = refresh_locked(), took = f->told - before->told;
  const double off = std::abs(took - std::round(took / refresh) * refresh), with = std::abs(took - (f->done - before->done));
  if (off <= kOffBeatMs) return;  // so would both
  if (with >= off / 2)
    followed_ -= followed_ > 0;
  else if (++followed_ >= kFollowed)
    off_beat_ = true;
}

// A screen that follows the pictures has no beat of its own, and neither has V-Sync when the driver leaves it out.
void LateBegin::watch_beat_locked() {
  if (on_beat_ < kRefreshes + kOldest || word_count_ <= kRefreshes) return;
  const double took = words_[(word_count_ - 1) % kWords].at - words_[(word_count_ - 1 - kRefreshes) % kWords].at;
  if (took / kRefreshes < 0.95 * std::max(period_, each_ * refresh_locked())) off_beat_ = true;
}

// Whether the frame was in time for its refresh, and what that says. The pictures before and behind it are known: it cannot
// have come later than a refresh before the next one, whatever was told of it.
void LateBegin::judge_locked(uint64_t number) {
  const double refresh = refresh_locked();
  const Frame *const f = find(number), *const before = find(number - 1), *const next = find(number + 1);
  if (!f || !before || !next || f->refresh <= 0 || f->done <= 0 || before->shown <= 0 || refresh <= 0) return;
  const double late = f->done - f->ready;
  if (late <= kLatestMost) lates_[late_count_++ % kLates] = float(late);
  // One that would have been too late with less in hand counts as if it had been, so nothing has to be lost to learn that.
  if (const double more = f->kept - std::min(refresh, kKeptMs); more > -1 && late > f->kept - more)
    stopped_locked(number, uint32_t(std::ceil((late - (f->kept - more)) / refresh)));
  const double ready = f->refresh - f->kept - f->done, came = std::min(f->shown, next->shown - refresh);
  if (before->shown >= f->refresh - 0.5 * refresh) return;  // it had no place there
  const bool missed = came > f->refresh + 0.5 * refresh;
  judged_[judged_count_++ % kJudged] = {float(ready), missed};
  ahead_ = std::max(ahead_ - kAheadDown, kAheadLeast);
  if (!missed || ready < ahead_ - kAheadStep) return;
  uint32_t as_late = 0, too_late = 0;
  for (uint32_t i = 0; i < std::min(judged_count_, kJudged); ++i)
    if (judged_[i].ready <= float(ready) + kAsLate) ++as_late, too_late += judged_[i].missed;
  if (too_late >= kMissedTwo && too_late * kMissedPart >= as_late) ahead_ = std::min(ready + kAheadStep, 1.5 * refresh);
}

// Counts the refreshes that showed a picture once more although the next was to be there. A word that comes late looks the
// same until the next picture is there: so only what the picture before this one was behind as well is lost. On a full PC the
// system wakes a thread or takes a picture many milliseconds late, again and again, and no part of a refresh is enough then.
// Without the late begin the whole line of pictures stands in front of that. With it so much of a line as it takes: each stop is
// kept for some thousand pictures, with the refreshes in hand that it would have taken, and what is lost by it with fewer is known.
void LateBegin::watch_lost_locked(uint64_t number) {
  const Frame *const f = find(number), *const before = find(number - 1), *const second = find(number - 2);
  if (!f || !before || before->shown <= 0) return;
  behind_ += int(std::lround((f->shown - before->shown) / refresh_locked())) - int(stands_for_locked(number));
  const int now = std::min(behind_, std::exchange(behind_before_, behind_)), most = std::max(behind_, behind_before_);
  if (now > counted_) {
    counted_ = now;
    // Where the game or the card is slower than the screen no frame begins in time, and a line would help nobody.
    if (before->refresh > 0 || (second && second->refresh > 0)) ++lost_, stopped_locked(number, 0);
  } else {
    counted_ = std::min(counted_, most);
  }
  // As few as let no more than kMayLose go. A stop that is longer than all that may be in hand does not count: that is a card
  // that is too slow for the screen for a while, or a stop that everybody sees, and no reserve helps against either.
  for (more_ = least_; more_ < most_; ++more_) {
    uint32_t lost = 0;
    for (uint32_t i = 0; i < std::min(stop_count_, kStops); ++i)
      if (stops_[i].needs <= most_ && number - stops_[i].last <= kWatched) lost += stops_[i].needs - std::min(stops_[i].needs, more_);
    if (lost <= kMayLose) break;
  }
}

// A stop at the picture of this number, for which so many refreshes in hand are enough. 0: with those that are in hand now one
// more picture was lost.
void LateBegin::stopped_locked(uint64_t number, uint32_t needs) {
  Stop* stop = stop_count_ ? &stops_[(stop_count_ - 1) % kStops] : nullptr;
  if (!stop || number > stop->last + kSameStop) {
    stop = &stops_[stop_count_++ % kStops];
    *stop = {number, more_, 0, 0};
  }
  stop->last = std::max(stop->last, number);
  if (needs)
    stop->needs = std::max(stop->needs, needs);
  else
    stop->needs = std::max(stop->needs, stop->had + ++stop->lost);
}

double LateBegin::kept_locked(uint64_t number) const {
  if (!kept_ || draining_) return 0;
  const double refresh = refresh_locked();
  // Where a picture stands for several refreshes the screen would show the next one too soon. And where nobody tells when a
  // picture came, the rule would go on to believe in a line that is not there. So it is ready in the middle between two then.
  const bool alone = refreshed_ > 0 || stands_for_locked(number) > 1;
  return alone ? std::max(0.0, refresh - ahead_) / 2 : std::min(refresh, kKeptMs) + more_ * refresh;
}

double LateBegin::early_locked(uint64_t number) const {
  const double kept = kept_locked(number), early = kept + spare_locked(kept);
  // One that is to come behind a refresh that shows the picture before it once more is not ready sooner than that one.
  return stands_for_locked(number) > 1 ? std::min(early, refresh_locked()) : early;
}

double LateBegin::spare_locked(double kept) const {
  constexpr double kFirst = 1.0;  // while hardly any is known
  const double latest = late_count_ < kLates / 8 ? kFirst : *std::max_element(lates_, lates_ + std::min(late_count_, kLates));
  return ahead_ + std::max(0.0, latest - kept);
}

double LateBegin::target_locked(uint64_t number) const {
  const double refresh = refresh_locked();
  if (refresh <= 0 || lead_count_ < kLeads || cost_count_ < kCosts) return 0;
  if (newest_shown_ >= number || number - newest_shown_ > kOldest) return 0;
  const Frame* const newest = find(newest_shown_);
  // Each picture before it takes one refresh, or as many as the frame limit wants.
  if (!newest) return 0;
  if (place_ > 0 && number <= each_until_) return std::max(place_locked(number), newest->shown + refresh);
  return newest->shown + double(number - newest_shown_) * stands_for_locked(number) * refresh;
}

double LateBegin::place_locked(uint64_t number) const {
  return place_ + (double(number) - double(placed_)) * each_ * refresh_locked();
}

double LateBegin::lead_locked() const {
  if (lead_count_ < kLeads) return 0;
  float sorted[kLonger + 1];
  std::partial_sort_copy(leads_, leads_ + kLeads, sorted, sorted + kLonger + 1, std::greater<float>());
  return sorted[kLonger];
}

double LateBegin::cost_locked() const {
  if (cost_count_ < kCosts) return 0;
  // A quarter of the last frames took the card no longer. It must not run dry when some are lighter, as where a shadow is
  // drawn in every second frame alone, or when the scene became lighter. When one became heavier the frames begin a little
  // too early until this follows, as they all do without it.
  float sorted[kCosts / 4];
  std::partial_sort_copy(costs_, costs_ + kCosts, sorted, sorted + kCosts / 4);
  double cost = sorted[kCosts / 4 - 1];
  // The newest ones count at once when they are lower. The card's own word for a frame comes a frame or two after its end.
  cost = std::min(cost, double(costs_[(cost_count_ - 1) % kCosts]));
  return newest_cost_ > 0 ? std::min(cost, newest_cost_) : cost;
}

double LateBegin::highest_cost_locked() const {
  float sorted[2];  // the second longest
  std::partial_sort_copy(costs_, costs_ + kCosts, sorted, sorted + 2, std::greater<float>());
  return sorted[1];
}

double LateBegin::refresh_locked() const {
  // More than what is told: the screen waits for the pictures.
  return measured_ > 0 && measured_ < (1 + kSameBeat) * told_ ? measured_ : told_;
}

LateBegin::Known LateBegin::known() const {
  std::lock_guard<std::mutex> hold(lock_);
  const double refresh = refresh_locked();
  return {lead_locked(), cost_locked(), refresh, refresh > 0 ? early_locked(newest_shown_ + 1) : 0, refresh > 0 ? ahead_ : 0, more_, lost_};
}

double LateBegin::begins(uint64_t number, double now, bool screen) const {
  std::lock_guard<std::mutex> hold(lock_);
  const double lead = lead_locked(), cost = cost_locked();
  if (lead <= 0 || cost <= 0) return now;
  const auto recent = [&](uint64_t newest) { return newest < number && number - newest <= kOldest ? find(newest) : nullptr; };
  double at = now;
  if (const Frame* const newest = recent(newest_done_)) {
    // The frames between are done one after the other, each no sooner than the card has it.
    double through = newest->done;
    for (uint64_t k = newest_done_ + 1; k < number; ++k) {
      const Frame* const f = find(k);
      if (!f) return now;
      through = std::max(through + cost, f->submitted > 0 ? f->submitted : f->begun + lead);
    }
    at = through - lead - kMarginMs - kMarginPart * cost;
  }
  if (const double refresh = screen ? target_locked(number) : 0; refresh > 0)
    at = std::max(at, refresh - early_locked(number) - highest_cost_locked() - lead);
  return std::clamp(at, now, now + kLongestMs);
}

}  // namespace bf::sync
