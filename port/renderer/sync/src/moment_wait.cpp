// A wait until a moment that another thread can end (moment_wait.h).
#include "moment_wait.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace bf::sync {

using Clock = std::chrono::steady_clock;

#if defined(_WIN32)

// The timer of the exact kind is there since Windows 10, version 1803. Before that the plain one, which the program's own
// timeBeginPeriod makes good to a millisecond.
MomentWait::MomentWait()
    : timer_(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)),
      news_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
  if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
}

MomentWait::~MomentWait() {
  if (timer_) CloseHandle(timer_);
  if (news_) CloseHandle(news_);
}

bool MomentWait::until(Clock::time_point moment) {
  const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(moment - Clock::now()).count();
  if (left <= 0) return true;
  LARGE_INTEGER due;
  due.QuadPart = -(left / 100);
  if (!timer_ || !news_ || !SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
    Sleep(DWORD(left / 1000000));
    return true;
  }
  const HANDLE both[] = {news_, timer_};
  return WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0;
}

void MomentWait::wake() {
  if (news_) SetEvent(news_);
}

#else

MomentWait::MomentWait() = default;
MomentWait::~MomentWait() = default;

bool MomentWait::until(Clock::time_point moment) {
  std::unique_lock<std::mutex> hold(lock_);
  const bool woken = news_.wait_until(hold, moment, [this] { return woken_; });
  woken_ = false;
  return !woken;
}

void MomentWait::wake() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    woken_ = true;
  }
  news_.notify_one();
}

#endif

}  // namespace bf::sync
