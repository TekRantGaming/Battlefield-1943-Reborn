// The two threads that look after a card that stands (watch.h).
#include "watch.h"

#include "backend.h"

#include "../../platform/core/thread_name.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <exception>
#include <utility>

namespace bf::render::backend {
namespace {

constexpr std::chrono::milliseconds kLook{100};
constexpr uint32_t kTold = 20;  // so many calls that took long are told: a PC that is slow everywhere has many

int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr int64_t ns(std::chrono::nanoseconds t) { return int64_t(t.count()); }

thread_local bool t_hands = false;

// NVIDIA's driver has two ways to the screen on Windows and takes one by itself. What stands on the one may go on on the
// other (docs/r2d/temporal.md), so the log says which it is, from the library that the driver loads for the longer way.
void tell_way(const Device& device) {
#if defined(_WIN32)
  static constexpr const char* kScreen[] = {"off", "on", "dimmed"};
  const int screen = screen_state();
  const char* const way = device.driver_id != VK_DRIVER_ID_NVIDIA_PROPRIETARY ? "its own way"
                          : GetModuleHandleW(L"nvwgf2umx.dll")                ? "through Direct3D 12"
                                                                              : "directly";
  log(0, "the driver shows the pictures %s; the screen: %s", way,
      screen >= 0 && screen < int(std::size(kScreen)) ? kScreen[screen] : "Windows says nothing of it");
#else
  (void)device;
#endif
}

}  // namespace

void Watch::start() {
  try {
    hands_ = std::thread([this] { hands(); });
    eyes_ = std::thread([this] { eyes(); });
  } catch (const std::exception& e) {
    log(2, "nobody looks after a card that stands: no thread to be had (%s)", e.what());
  }
}

void Watch::stop() {
  {
    std::lock_guard<std::mutex> hold(lock_);
    ends_ = true;
  }
  wake_.notify_all();
  if (hands_.joinable()) hands_.join();
  if (eyes_.joinable()) eyes_.join();
}

bool Watch::run(std::function<void()> job, std::chrono::milliseconds most) {
  if (!hands_.joinable()) {
    job();
    return true;
  }
  const auto done = std::make_shared<bool>(false);
  std::unique_lock<std::mutex> hold(lock_);
  jobs_.push_back({std::move(job), done});
  wake_.notify_all();
  return done_.wait_for(hold, most, [&] { return *done; });
}

bool Watch::on_hands() { return t_hands; }

void Watch::hands() {
  t_hands = true;
  name_this_thread("BF Card Hands");
  ask_for_screen();
  uint32_t looks = 0;
  std::unique_lock<std::mutex> hold(lock_);
  while (!ends_) {
    wake_.wait_for(hold, kLook, [&] { return ends_ || !jobs_.empty(); });
    if (++looks == 100) tell_way(device_);  // some 10 s after the device was made: pictures were shown by then
    for (std::vector<Job> now = std::exchange(jobs_, {}); Job& job : now) {
      hold.unlock();
      job.work();
      hold.lock();
      *job.done = true;
      done_.notify_all();
    }
    if (ends_) return;
    hold.unlock();
    device_.look_for_stops();
    hold.lock();
  }
}

void Watch::eyes() {
  name_this_thread("BF Card Eyes");
  struct Seen {
    uint64_t number = 0;
    const char* what = nullptr;
    int64_t stood = 0;  // the PC's sleep does not count: half a second at most for each look
    int64_t unseen = 0;  // nor does this, beside it: nobody saw the screen or the window
    uint32_t step = 0;
    bool told = false;
  };
  std::array<Seen, std::tuple_size_v<decltype(calls_)>> seen{};
  static constexpr std::chrono::milliseconds kSteps[] = {Device::kStands, Device::kStandsLong, Device::kStandsLonger,
                                                         Device::kStandsForGood};
  uint32_t told = 0;
  int64_t last = now_ns();
  bool on = true;
  std::unique_lock<std::mutex> hold(lock_);
  for (;;) {
    wake_.wait_for(hold, kLook, [&] { return ends_; });
    if (ends_) return;
    hold.unlock();
    const int64_t now = now_ns(), step = std::min(now - last, ns(Device::kStands));
    last = now;
    if ((screen_state() != 0) != on) {
      on = !on;
      log(0, on ? "the screen is on again" : "the screen is off: a call that stands does not end the game until it is on again");
    }
    bool unseen = !on;
    for (size_t i = 0; i < seen.size() && !unseen; ++i) {
      void* const window = seen[i].step ? calls_[i].window.load() : nullptr;
      unseen = window && !window_is_seen(window);
    }
    unseen_.store(unseen, std::memory_order_release);
    bool stands = false;
    for (size_t i = 0; i < seen.size(); ++i) {
      const Call& call = calls_[i];
      Seen& s = seen[i];
      const char* const what = call.what.load(std::memory_order_acquire);
      const uint64_t number = call.number.load(std::memory_order_acquire);
      if (s.what && (!what || number != s.number)) {
        if (s.told)
          log(1, "the card stood: %s came back from the driver after %.1f s, and nobody saw the window for %.1f s of them", s.what,
              double(s.stood + s.unseen) / 1e9, double(s.unseen) / 1e9);
        s = Seen();
      }
      if (!what) continue;
      if (!s.what) {
        s.what = what;
        s.number = number;
        s.stood = std::min(now - call.from.load(), step);
      } else {
        (s.step + 1 < std::size(kSteps) || !unseen ? s.stood : s.unseen) += step;
      }
      while (s.step < std::size(kSteps) && s.stood - call.allowed.load() >= ns(kSteps[s.step])) {
        const bool for_good = ++s.step == std::size(kSteps);
        if (for_good && call.only_told.load()) break;
        if (s.step == 1 && told++ >= kTold) break;
        s.told = true;
        log(s.step == 1 ? 1 : 2, "the card stood: %s has not come back from the driver for %.1f s", what, double(s.stood) / 1e9);
        if (for_good) device_.mark_stuck("a call into the driver never came back");
      }
      stands = stands || s.step;
    }
    stands_.store(stands, std::memory_order_release);
    hold.lock();
  }
}

InDriver::InDriver(const Device& device, const char* what, uint64_t allowed_ns, void* window, bool only_told) {
  Watch* const watch = device.watch();
  if (!watch) return;
  for (Watch::Call& call : watch->calls_) {
    if (call.taken.load(std::memory_order_relaxed) || call.taken.exchange(true, std::memory_order_acquire)) continue;
    call.number.store(watch->numbers_.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    call.from.store(now_ns(), std::memory_order_relaxed);
    call.allowed.store(int64_t(std::min<uint64_t>(allowed_ns, INT64_MAX / 2)), std::memory_order_relaxed);
    call.window.store(window, std::memory_order_relaxed);
    call.only_told.store(only_told, std::memory_order_relaxed);
    call.what.store(what, std::memory_order_release);
    call_ = &call;
    return;
  }
}

InDriver::~InDriver() {
  if (!call_) return;
  call_->what.store(nullptr, std::memory_order_release);
  call_->taken.store(false, std::memory_order_release);
}

}  // namespace bf::render::backend
