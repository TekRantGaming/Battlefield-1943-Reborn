// A clock that keeps to the screen (screen_clock.h).
#include "screen_clock.h"

#include <algorithm>
#include <cmath>

namespace bf::sync {
namespace {

constexpr uint32_t kLeast = 40;       // words, before anything is moved
constexpr uint32_t kLook = 24;        // the newest words, whose middle says where the refreshes are
constexpr uint32_t kLeftOut = 2;      // of a hundred pictures, the quickest and the slowest ones: a stop is no rule
constexpr double kStands = 3;         // refreshes: a picture that takes longer is no picture, the card stood
constexpr double kSameRate = 0.02;    // the words' refresh beside the system's
constexpr double kSilent = 250;       // ms without a word: the window is hidden, or the driver has none
constexpr double kPull = 0.04;        // of the way that is left, in each frame
constexpr double kMostPush = 0.012;   // of a refresh in one frame
constexpr double kThere = 0.125;      // of a refresh: near enough
constexpr double kMoves = 1.6;        // refreshes that were pushed for nothing: there is no beat
constexpr double kRest = 300000;      // ms, until it is tried again then
constexpr double kEarlier = 1;        // ms of the system's own that are reckoned with until its misses say more
constexpr float kForgets = 0.9995f;   // what a picture counts for the system's time, one picture later

double within_half(double x, double whole) { return x - whole * std::round(x / whole); }

}  // namespace

void ScreenClock::forget_locked() {
  count_ = 0, refresh_ = told_, moved_ = 0, held_ = 0, held_at_ = 0, rests_until_ = 0;
  works_ = part_ = 0;
  lead_ = std::min(kEarlier, 0.25 * told_);
  std::fill_n(took_, kSteps, 0.0f), std::fill_n(missed_, kSteps, 0.0f);
}

void ScreenClock::screen_rate(double hertz) {
  const double told = std::isfinite(hertz) && hertz >= 20 && hertz <= 1000 ? 1000 / hertz : 0;
  std::lock_guard<std::mutex> hold(lock_);
  if (told == told_) return;
  told_ = told;
  forget_locked();
}

void ScreenClock::done(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  Picture& p = pictures_[number % kDone];
  if (p.number != number) return;  // no limit held it
  p.done = at;
  if (at - p.swap > kStands * told_) return;
  work_[works_++ % kWork] = float(at - p.swap);
  if (works_ % kWork == 0 || works_ == kLeast) work_locked();
}

// The quickest and the slowest picture of the last seconds. They are never more than a refresh apart, half of one to each
// side of the middle picture: no moment is right for both then, and it is to be right for most.
void ScreenClock::work_locked() {
  const uint32_t n = std::min(works_, kWork);
  float sorted[kWork];
  std::copy(work_, work_ + n, sorted);
  std::nth_element(sorted, sorted + kLeftOut, sorted + n);
  Range now{sorted[kLeftOut], 0};
  std::nth_element(sorted, sorted + n - 1 - kLeftOut, sorted + n);
  now.slow = sorted[n - 1 - kLeftOut];
  std::nth_element(sorted, sorted + n / 2, sorted + n);
  const float half = float(0.5 * refresh_);
  now = {std::max(now.quick, sorted[n / 2] - half), std::min(now.slow, sorted[n / 2] + half)};
  if (works_ >= kWork) parts_[part_++ % kParts] = now;
  range_ = now;
  for (uint32_t i = 0; i < std::min(part_, kParts); ++i)
    range_ = {std::min(range_.quick, parts_[i].quick), std::max(range_.slow, parts_[i].slow)};
}

void ScreenClock::shown(uint64_t number, double at) {
  std::lock_guard<std::mutex> hold(lock_);
  if (told_ <= 0 || !std::isfinite(at)) return;
  if (held_ && (number <= held_ || at < held_at_)) {  // a word out of its turn
    forget_locked();
    return;
  }
  // The word of a dropped picture comes with the end of the next one and says nothing of a refresh.
  if (held_ && at - held_at_ > 0.5 * refresh_) {
    take_locked(held_, held_at_);
  } else if (held_ && count_ >= kLeast) {
    // But when a refresh went by between its end and that of the next one, it was too late for that.
    const Picture &p = pictures_[held_ % kDone], &next = pictures_[number % kDone];
    if (p.number == held_ && next.number == number && next.done > p.done) {
      const double beat = beat_locked(), left = beat - p.done - refresh_ * std::floor((beat - p.done) / refresh_);
      if (p.done + left < next.done) look_locked(left, true);
    }
  }
  held_ = number, held_at_ = at;
}

// A picture was ready so long before a refresh, and the system took it for that one or missed it. The time that it needs
// lies where the fewest pictures speak against it. What is known stays until pictures do.
void ScreenClock::look_locked(double left, bool missed) {
  for (uint32_t i = 0; i < kSteps; ++i) took_[i] *= kForgets, missed_[i] *= kForgets;
  const uint32_t step = std::min(uint32_t(std::max(left, 0.0) / refresh_ * kSteps), kSteps - 1);
  (missed ? missed_ : took_)[step] += 1;
  float against = 0, least = 0;
  for (uint32_t i = 0; i < kSteps; ++i) against += missed_[i];
  least = against;
  uint32_t first = 0, last = 0;
  for (uint32_t i = 0; i < kSteps; ++i) {  // it needs i + 1 steps
    against += took_[i] - missed_[i];
    if (against < least - 0.5f) least = against, first = last = i + 1;
    else if (against < least + 0.5f && last == i) last = i + 1;
  }
  lead_ = std::clamp(lead_, first * refresh_ / kSteps, last * refresh_ / kSteps);
}

void ScreenClock::take_locked(uint64_t number, double at) {
  const Picture& p = pictures_[number % kDone];
  const double ready = at - p.done;
  if (p.number != number || ready < -1 || ready > 4 * told_) return;  // no picture is seen before it is done
  int64_t refresh = 0;
  if (count_) {
    const Word& before = words_[(count_ - 1) % kWords];
    if (at - before.at > kSilent) {  // the pictures rested: what was before says nothing any more
      count_ = 0;
    } else {
      const double steps = std::round((at - before.at) / refresh_);
      refresh = before.refresh + int64_t(std::max(1.0, steps));
    }
  }
  words_[count_++ % kWords] = {at, refresh};
  // The time of a refresh, by the words of the two ends. One late word moves it by nothing: the middle of eight on each side.
  constexpr uint32_t kEnd = 8;
  const uint32_t n = std::min(count_, kWords);
  if (n < kLeast) return;
  double steps[kEnd];
  uint32_t good = 0;
  for (uint32_t i = 0; i < kEnd; ++i) {
    const Word &a = words_[(count_ - n + i) % kWords], &b = words_[(count_ - kEnd + i) % kWords];
    if (b.refresh > a.refresh) steps[good++] = (b.at - a.at) / double(b.refresh - a.refresh);
  }
  if (!good) return;
  std::sort(steps, steps + good);
  refresh_ = steps[good / 2];
  const double beat = beat_locked(), left = beat - p.done - refresh_ * std::floor((beat - p.done) / refresh_);
  look_locked(left, ready > left + 0.5 * refresh_);
}

double ScreenClock::beat_locked() const {
  const uint32_t n = std::min(count_, kLook);
  const Word& last = words_[(count_ - 1) % kWords];
  double off[kLook];
  for (uint32_t i = 0; i < n; ++i) {
    const Word& w = words_[(count_ - 1 - i) % kWords];
    off[i] = w.at + double(last.refresh - w.refresh) * refresh_ - last.at;
  }
  std::nth_element(off, off + n / 2, off + n);
  return last.at + off[n / 2];
}

double ScreenClock::push(uint64_t number, double now, double due, double period, bool waits) {
  std::lock_guard<std::mutex> hold(lock_);
  Picture& picture = pictures_[number % kDone];
  picture = {number, waits ? due : now, 0};
  if (!waits) {
    moved_ = 0;
    return 0;
  }
  if (count_ < kLeast || works_ < kLeast || !(period > 0) || now < rests_until_) return 0;
  const double silent = now - words_[(count_ - 1) % kWords].at;
  if (silent > kSilent || silent < -kSilent) return 0;
  if (std::abs(refresh_ - told_) > kSameRate * told_ || std::abs(refresh_ - period) > kSameRate * period) return 0;
  // So long before a refresh the swap has to be: the same room for the slowest picture and for the quickest.
  const double wanted = lead_ + 0.5 * refresh_ + 0.5 * double(range_.quick + range_.slow);
  const double off = within_half(beat_locked() - due - wanted, refresh_), most = kMostPush * refresh_;
  const double push = std::clamp(kPull * off, -most, most);
  before_ = wanted + off;
  moved_ = std::abs(off) < kThere * refresh_ ? 0 : moved_ + push;
  if (std::abs(moved_) > kMoves * refresh_) {
    moved_ = 0, rests_until_ = now + kRest, ++rested_;
    return 0;
  }
  ++pushed_;
  picture.swap += push;
  return push + refresh_ - period;
}

ScreenClock::Known ScreenClock::known() const {
  std::lock_guard<std::mutex> hold(lock_);
  Known k;
  k.pushed = pushed_, k.rested = rested_;
  if (count_ < kLeast) return k;
  k.refresh = refresh_, k.least = before_ - range_.slow, k.most = before_ - range_.quick;
  return k;
}

}  // namespace bf::sync
