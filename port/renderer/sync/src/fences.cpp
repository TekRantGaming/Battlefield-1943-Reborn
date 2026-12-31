// The numbers of the points in the work of the graphics card (fences.h).
#include "fences.h"

namespace bf::sync {
namespace {

uint32_t slot_of(uint32_t fence) { return ((fence - kFirstFence) / kFenceStep) % Fences::kKept; }

// The library's own comparison: how far `next` is ahead of each.
bool has_passed(uint32_t fence, uint32_t next, uint32_t done) { return next - fence >= next - done; }

}  // namespace

Fences::Look Fences::look(uint32_t fence) const {
  std::lock_guard<std::mutex> hold(mutex_);
  if (has_passed(fence, next_, done_)) return {State::kPassed, 0};
  if (fence == next_) return {State::kNext, 0};
  const uint32_t behind = next_ - fence;  // 2 for the newest
  if (behind > kKept * kFenceStep) fence = next_ - kKept * kFenceStep;
  return {State::kMade, places_[slot_of(fence)]};
}

uint32_t Fences::make(uint64_t place) {
  std::lock_guard<std::mutex> hold(mutex_);
  const uint32_t fence = next_;
  places_[slot_of(fence)] = place;
  next_ += kFenceStep;
  return fence;
}

void Fences::reached(uint32_t fence) {
  std::lock_guard<std::mutex> hold(mutex_);
  // Not a number that nobody made, and never back.
  if (fence != next_ && !has_passed(fence, next_, done_)) done_ = fence;
}

uint32_t Fences::next() const {
  std::lock_guard<std::mutex> hold(mutex_);
  return next_;
}

uint32_t Fences::done() const {
  std::lock_guard<std::mutex> hold(mutex_);
  return done_;
}

}  // namespace bf::sync
