// The physical device, the logical device, its queues and their points (task T-0153).
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS  // getenv
#endif
#include "backend.h"
#include "calls.h"
#include "later.h"
#include "pool.h"
#include "pretend.h"
#include "rendering.h"
#include "trail.h"
#include "watch.h"
#include "../../platform/core/thread_name.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../../platform/core/own_threads.h"
#endif

namespace bf::render::backend {

// What Device::card_memory asks, and "BF Card Memory", the thread that asks it for whoever draws (Device::ask_memory). Windows can let that
// thread stand, so nobody waits for its end for more than a second, and what it needs then is in here and not in the device.
struct MemoryAsker : std::enable_shared_from_this<MemoryAsker> {
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  PFN_vkGetPhysicalDeviceMemoryProperties2 get = nullptr;  // null: the driver does not say what is used
  VkPhysicalDeviceMemoryProperties memory{};
  VkDeviceSize limit = 0;  // DeviceConfig::budget

  CardMemory question() const {
    CardMemory out;
    if (!physical) return out;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT held{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    if (get) {
      all.pNext = &held;
      get(physical, &all);
    } else {
      all.memoryProperties = memory;
    }
    for (uint32_t i = 0; i < all.memoryProperties.memoryHeapCount; ++i) {
      if (!(all.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
      out.heap += all.memoryProperties.memoryHeaps[i].size;
      out.used += held.heapUsage[i];
      out.budget += held.heapBudget[i];
    }
    if (limit && out.budget > limit) out.budget = limit;
    return out;
  }

  uint64_t ask() {
    static const bool own_thread = [] {
      const char* const text = std::getenv("BF_RENDER_MEMORY_THREAD");
      return !text || *text != '0';
    }();
    std::unique_lock<std::mutex> hold(lock);
    const uint64_t number = ++asked;
    bool thread = own_thread;
    if (thread && !runs && !ends) {
      try {
        std::thread([self = shared_from_this()] { self->run(); }).detach();
        runs = true;  // the lock is held, so it sees this
      } catch (const std::system_error&) {
        thread = false;
      }
    }
    if (!thread) {
      known = question();
      answered = number;
    }
    wake.notify_one();
    return number;
  }
  void run() {
    name_this_thread("BF Card Memory");
    std::unique_lock<std::mutex> hold(lock);
    while (!ends) {
      if (answered == asked) {
        wake.wait(hold);
        continue;
      }
      const uint64_t number = asked;
      hold.unlock();
      const auto begin = std::chrono::steady_clock::now();
      const CardMemory now = question();
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
      hold.lock();
      known = now;
      answered = number;
      if (ms >= 50.0 && !ends) log(0, "the driver took %.0f ms to say how much of the card's memory is used", ms);
    }
    runs = false;
    ended.notify_all();
  }
  // False: the driver still has the question after a second, and the thread stays in it.
  bool end() {
    std::unique_lock<std::mutex> hold(lock);
    ends = true;
    wake.notify_one();
    if (ended.wait_for(hold, std::chrono::seconds(1), [&] { return !runs; })) return true;
    log(1, "the question how much of the card's memory is used never came back: its thread stays behind");
    return false;
  }

  std::mutex lock;
  std::condition_variable wake, ended;
  uint64_t asked = 0, answered = 0;  // the questions' numbers
  CardMemory known;
  bool runs = false, ends = false;
};

namespace {

// A caller that takes the text says it itself: Device::create goes on to the next card.
bool fail(std::string* error, const std::string& text) {
  if (error) *error = text;
  else log(2, "%s", text.c_str());
  return false;
}

bool has_extension(const std::vector<VkExtensionProperties>& list, const char* name) {
  for (const VkExtensionProperties& e : list)
    if (std::strcmp(e.extensionName, name) == 0) return true;
  return false;
}

uint32_t minor_of(uint32_t api) { return VK_API_VERSION_MAJOR(api) > 1 ? 99u : VK_API_VERSION_MINOR(api); }

const char* type_name(VkPhysicalDeviceType type) {
  switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
  }
}

const char* maker_name(uint32_t vendor) {
  switch (vendor) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: return "AMD";
    case 0x8086: return "Intel";
    default: return "other";
  }
}

// The driver's version as its maker writes it: NVIDIA packs 10, 8, 8 and 6 bits, Intel's driver for Windows 18 and 14,
// the others as Vulkan does.
std::string driver_version(const VkPhysicalDeviceProperties& p) {
  const uint32_t v = p.driverVersion;
  char text[40];
  if (p.vendorID == 0x10DE)
    std::snprintf(text, sizeof(text), "%u.%02u", v >> 22, (v >> 14) & 0xFF);
#if defined(_WIN32)
  else if (p.vendorID == 0x8086)
    std::snprintf(text, sizeof(text), "%u.%u", v >> 14, v & 0x3FFF);
#endif
  else
    std::snprintf(text, sizeof(text), "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v),
                  VK_API_VERSION_PATCH(v));
  return text;
}

constexpr VkQueueFlags kGraphicsCompute = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;

int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A semaphore's value as the driver has it now.
std::string value_of(const Device& device, VkSemaphore semaphore) {
  uint64_t value = 0;
  if (!semaphore || !device.fn.vkGetSemaphoreCounterValue) return "none";
  const VkResult read = device.fn.vkGetSemaphoreCounterValue(device.handle, semaphore, &value);
  return read == VK_SUCCESS ? std::to_string(value) : result_name(read);
}

// Every thread that stands low or has not begun yet runs above the others while a device goes. NVIDIA's vkCreateDevice
// starts threads of its own (driver 621.47), one of idle and one of low priority, and on a PC whose processors are all
// busy such a thread may begin seconds later. vkDestroyDevice waits for it for a while only and then frees what the
// thread was given: a device that lived shorter than that left a thread that read freed memory when its turn came, and
// the program fell. So a thread that has not begun gets its turn here first, and then the device goes. Our own threads
// that stand low are among them for that moment, which does no harm.
#if defined(_WIN32)
class LateThreads {
 public:
  LateThreads() {
    each_own_thread(THREAD_QUERY_INFORMATION | THREAD_SET_INFORMATION, [&](HANDLE thread, DWORD id) {
      const int priority = GetThreadPriority(thread);
      const bool begun = cycles(thread) != 0;
      if (id != GetCurrentThreadId() && priority != THREAD_PRIORITY_ERROR_RETURN &&
          (priority < THREAD_PRIORITY_NORMAL || !begun) && SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST)) {
        threads_.push_back({thread, priority, begun});
      } else {
        CloseHandle(thread);
      }
    });
    const ULONGLONG until = GetTickCount64() + 5000;
    for (const Raised& one_raised : threads_) {
      if (one_raised.begun) continue;
      ULONG64 before = 0;
      while (!(before = cycles(one_raised.thread)) && GetTickCount64() < until) Sleep(1);
      // It has begun. It came to its own wait when its count stands still.
      for (int i = 0; i < 50; ++i) {
        Sleep(2);
        const ULONG64 now = cycles(one_raised.thread);
        if (now == before) break;
        before = now;
      }
    }
  }
  ~LateThreads() {
    for (const Raised& one : threads_) {
      SetThreadPriority(one.thread, one.priority);  // of another device or of ours, or none any more
      CloseHandle(one.thread);
    }
  }
  LateThreads(const LateThreads&) = delete;
  LateThreads& operator=(const LateThreads&) = delete;

 private:
  struct Raised {
    HANDLE thread;
    int priority;
    bool begun;
  };
  static ULONG64 cycles(HANDLE thread) {
    ULONG64 count = 0;
    return QueryThreadCycleTime(thread, &count) ? count : 1;
  }
  std::vector<Raised> threads_;
};
#else
struct LateThreads {
  LateThreads() {}
};
#endif

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Queue

bool Queue::init(Device& device, uint32_t family_index, uint32_t index, VkQueueFlags family_flags, uint32_t bits,
                 bool use_timeline) {
  device_ = &device;
  family = family_index;
  flags = family_flags;
  timestamp_bits = bits;
  timeline = use_timeline;
  device.fn.vkGetDeviceQueue(device.handle, family, index, &handle);
  if (!handle) return false;
  if (timeline) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    if (device.features.sparse_buffers && (flags & VK_QUEUE_SPARSE_BINDING_BIT) &&
        device.fn.vkCreateSemaphore(device.handle, &info, nullptr, &bound_) != VK_SUCCESS)
      bound_ = VK_NULL_HANDLE;
    if (device.fn.vkCreateSemaphore(device.handle, &info, nullptr, &semaphore_) != VK_SUCCESS) {
      semaphore_ = VK_NULL_HANDLE;
      handle = VK_NULL_HANDLE;
      return false;
    }
  }
  next_ = 0;
  handed_.store(0);
  done_.store(0);
  return true;
}

void Queue::shutdown(bool stays) {
  if (!device_) return;
  if (handle && !stays) wait_idle();
  const Functions& fn = device_->fn;
  std::lock_guard<std::mutex> hold(lock_);
  if (stays) {
    semaphore_ = bound_ = VK_NULL_HANDLE;
    open_binds_.clear();
    pending_.clear();
    free_fences_.clear();
    spent_fences_.clear();
  }
  if (semaphore_) fn.vkDestroySemaphore(device_->handle, semaphore_, nullptr);
  if (bound_) fn.vkDestroySemaphore(device_->handle, bound_, nullptr);
  semaphore_ = bound_ = VK_NULL_HANDLE;
  binds_.clear();
  for (VkFence f : open_binds_) fn.vkDestroyFence(device_->handle, f, nullptr);
  open_binds_.clear();
  bound_value_ = bound_for_ = 0;
  bound_new_ = false;
  for (const Pending& p : pending_) fn.vkDestroyFence(device_->handle, p.fence, nullptr);
  for (VkFence f : free_fences_) fn.vkDestroyFence(device_->handle, f, nullptr);
  for (VkFence f : spent_fences_) fn.vkDestroyFence(device_->handle, f, nullptr);
  pending_.clear();
  free_fences_.clear();
  spent_fences_.clear();
  handle = VK_NULL_HANDLE;
  device_ = nullptr;
  family = UINT32_MAX;
}

VkFence Queue::take_fence_locked() {
  const Functions& fn = device_->fn;
  if (!free_fences_.empty()) {
    VkFence fence = free_fences_.back();
    free_fences_.pop_back();
    fn.vkResetFences(device_->handle, 1, &fence);
    return fence;
  }
  VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  if (fn.vkCreateFence(device_->handle, &info, nullptr, &fence) != VK_SUCCESS) return VK_NULL_HANDLE;
  return fence;
}

void Queue::retire_locked() {
  const Functions& fn = device_->fn;
  // Submits on one queue finish in submission order for their fences, so the first one not signalled ends it.
  while (!pending_.empty()) {
    const VkResult status = device_->note(fn.vkGetFenceStatus(device_->handle, pending_.front().fence), "a fence");
    if (status != VK_SUCCESS) break;
    const Pending p = pending_.front();
    pending_.pop_front();
    if (p.point > done_.load()) done_.store(p.point);
    (waiters_ ? spent_fences_ : free_fences_).push_back(p.fence);
  }
  if (!waiters_ && !spent_fences_.empty()) {
    free_fences_.insert(free_fences_.end(), spent_fences_.begin(), spent_fences_.end());
    spent_fences_.clear();
  }
}

void Queue::bind(VkBuffer buffer, const VkSparseMemoryBind& part) {
  if (device_->binder.on() && !dry_) return device_->binder.ask(buffer, part);
  std::lock_guard<std::mutex> hold(lock_);
  binds_.push_back({buffer, part});
}

// A submit with its lists, so that another thread can make it later.
struct Queue::Given {
  std::vector<VkCommandBuffer> buffers;
  std::vector<VkSemaphore> waits, signals;
  std::vector<VkPipelineStageFlags> stages;
  std::vector<uint64_t> wait_values, signal_values;
};

// The binds since the last submit, in one call. They wait for nothing: no command given to the card before them needs
// that memory. What comes after waits for their semaphore.
void Queue::bind_locked(CallThread* calls) {
  std::stable_sort(binds_.begin(), binds_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  const VkFenceCreateInfo unsignalled{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  if (device_->fn.vkCreateFence(device_->handle, &unsignalled, nullptr, &fence) != VK_SUCCESS) fence = VK_NULL_HANDLE;
  uint64_t value = 0;
  {
    std::lock_guard<std::mutex> books(books_);
    value = bound_value_ + 1;
    look_at_binds_locked();
    if (fence) open_binds_.push_back(fence);
    binds_came_ = 0;
    binding_ = true;
  }
  const auto make = [this, value, fence](const std::vector<std::pair<VkBuffer, VkSparseMemoryBind>>& binds) {
    std::vector<VkSparseMemoryBind> parts;
    std::vector<VkSparseBufferMemoryBindInfo> buffers;
    parts.reserve(binds.size());
    for (const auto& [buffer, part] : binds) {
      if (buffers.empty() || buffers.back().buffer != buffer)
        buffers.push_back({buffer, 0, parts.data() + parts.size()});
      parts.push_back(part);
      ++buffers.back().bindCount;
    }
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.signalSemaphoreValueCount = 1;
    values.pSignalSemaphoreValues = &value;
    VkBindSparseInfo info{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO, &values};
    info.bufferBindCount = uint32_t(buffers.size());
    info.pBufferBinds = buffers.data();
    info.signalSemaphoreCount = 1;
    info.pSignalSemaphores = &bound_;
    const InDriver in(*device_, "vkQueueBindSparse");
    const VkResult made = bound_ ? device_->note(device_->fn.vkQueueBindSparse(handle, 1, &info, fence),
                                                 "vkQueueBindSparse")
                                 : VK_ERROR_FEATURE_NOT_PRESENT;
    if (made != VK_SUCCESS) {
      log(2, "vkQueueBindSparse failed for %zu parts: %s", parts.size(), result_name(made));
      if (fence) device_->fn.vkQueueSubmit(handle, 0, nullptr, fence);  // nobody looks for a bind that was refused
    }
    return made == VK_SUCCESS;
  };
  if (calls && bound_) {
    // The submit behind it waits for the value, so that has to come even when the driver refuses.
    calls->run([this, value, make, binds = std::move(binds_)] {
      if (device_->lost() || make(binds)) return;
      VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      signal.semaphore = bound_;
      signal.value = value;
      device_->fn.vkSignalSemaphore(device_->handle, &signal);
    });
    binds_.clear();
  } else {
    const bool made = make(binds_);
    binds_.clear();
    if (!made) {
      std::lock_guard<std::mutex> books(books_);
      binding_ = false;
      return;
    }
  }
  std::lock_guard<std::mutex> books(books_);
  binding_ = false;
  bound_value_ = value;
  bound_new_ = true;
}

bool Queue::make(const Given& given, VkFence fence, VkResult* result) const {
  VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  if (timeline) {
    values.waitSemaphoreValueCount = uint32_t(given.wait_values.size());
    values.pWaitSemaphoreValues = given.wait_values.data();
    values.signalSemaphoreValueCount = uint32_t(given.signal_values.size());
    values.pSignalSemaphoreValues = given.signal_values.data();
    info.pNext = &values;
  }
  info.waitSemaphoreCount = uint32_t(given.waits.size());
  info.pWaitSemaphores = given.waits.data();
  info.pWaitDstStageMask = given.stages.data();
  info.commandBufferCount = uint32_t(given.buffers.size());
  info.pCommandBuffers = given.buffers.data();
  info.signalSemaphoreCount = uint32_t(given.signals.size());
  info.pSignalSemaphores = given.signals.data();
  const InDriver in(*device_, "vkQueueSubmit");
  const VkResult made = device_->note(device_->fn.vkQueueSubmit(handle, 1, &info, fence), "vkQueueSubmit");
  if (result) *result = made;
  if (made != VK_SUCCESS) log(2, "vkQueueSubmit failed: %s", result_name(made));
  return made == VK_SUCCESS;
}

void Queue::raise_done(uint64_t point) {
  uint64_t seen = done_.load();
  while (point > seen && !done_.compare_exchange_weak(seen, point)) {
  }
  if (point <= seen) return;
  const int64_t now = now_ns(), before = moved_.exchange(now);
  uint64_t stood = stands_.load();
  if (!stood || point < stood || !stands_.compare_exchange_strong(stood, 0)) return;
  if (!told_of_.exchange(false)) return;
  ++stops_;
  char after[200] = "";
  if (const char* const nudged = nudged_.load())
    std::snprintf(after, sizeof(after), ", %.1f ms after %s", double(now - nudged_at_.load()) / 1e6, nudged);
  char than[40] = "the first one";
  if (before) std::snprintf(than, sizeof(than), "%.3f s after the one before", double(now - before) / 1e9);
  log(1, "the card stood at point %llu and goes on: %llu is done, %s%s", (unsigned long long)stood, (unsigned long long)point,
      than, after);
}

// On the watch's hands alone (watch.h), while a submit is out. It waits for no lock that a thread may hold in the driver.
void Queue::look_for_stop() {
  // An image that came is told to the card here too: whoever does it else may stand.
  if (has_word_.load()) {
    const std::unique_lock<std::mutex> word(word_lock_, std::try_to_lock);
    if (word && word_) word_();
  }
  if (passed(handed_.load())) return;
  const int64_t now = now_ns();
  const auto ns = [](std::chrono::nanoseconds t) { return int64_t(t.count()); };
  if (now - moved_.load() < ns(Device::kNudges)) return;
  const char* const name = this == &device_->graphics ? "graphics" : this == &device_->transfer ? "transfer" : "presents";
  if (!stands_.load()) {
    const uint64_t next = done_.load() + 1;
    int64_t since = moved_.load();
    {
      const std::lock_guard<std::mutex> books(books_);
      for (const Noted& n : noted_)
        if (n.point == next) since = std::max(since, n.at);
    }
    if (now - since < ns(Device::kNudges)) return;
    stood_ = ns(Device::kNudges);
    stop_looked_ = now;
    stop_step_ = 0;
    told_of_.store(false);
    nudged_.store(nullptr);
    stands_.store(next);
  }
  const uint64_t point = stands_.load();
  if (!point || passed(point)) return;
  // After the last line only the end is left, and a wait for a screen that nobody sees is none.
  if (stop_step_ < 10 || !device_->watch() || !device_->watch()->unseen())
    stood_ += std::min(now - stop_looked_, ns(Device::kStands));
  stop_looked_ = now;
  const double seconds = double(stood_) / 1e9;
  // A PC that is slow everywhere has many such waits, and the first ones say it all.
  const bool tells = stops_.load() < 5;
  // And with the numbers all of them again: a word may be lost twice.
  const auto once_more = [&](int level) {
    for (uint32_t step = 0; step < 3; ++step) {
      uint64_t told = 0;
      const char* const what = nudge(step, told);
      if (told && level >= 0) log(level, "the card stood %.2f s so far: %s, %llu", seconds, what, (unsigned long long)told);
    }
  };
  // The memory at the first look, and if that told nothing at the second one, then the images, then the copies.
  static constexpr int64_t kAt[] = {1, 2, 2, 3};
  for (uint64_t told = 0; !told && stop_step_ < 4 && stood_ >= kAt[stop_step_] * ns(Device::kNudges);) {
    const uint32_t step = stop_step_++;
    if (step == 1 && nudged_.load()) continue;
    const std::string before = tells ? numbers() : std::string();
    const char* const what = nudge(step ? step - 1 : 0, told);
    if (!told || !tells) continue;
    log(1, "the card stood %.2f s so far: %s; %s, %llu", seconds, before.c_str(), what, (unsigned long long)told);
    told_of_.store(true);
  }
  if (stop_step_ == 4 && stood_ >= ns(Device::kStands)) {
    ++stop_step_;
    if (tells) {
      device_->tell_stop(1, point, seconds, name);
      told_of_.store(true);
    }
    once_more(tells ? 1 : -1);
  }
  // What a submit waits for has come, all of it was told twice, and the card does not begin. So whatever makes a driver or
  // Windows look at its queues again, one after the other: the next real stop says which of them helped.
  static constexpr const char* kPokes[] = {"an empty submit behind it", "an empty submit on the other queues",
                                           "1 MB of the card's memory was made and given back"};
  for (; stop_step_ >= 5 && stop_step_ < 8 && stood_ >= ns(Device::kStands) * (stop_step_ - 3); ++stop_step_) {
    const uint32_t which = stop_step_ - 5;
    const char* const before = nudged_.exchange(kPokes[which]);
    const int64_t before_at = nudged_at_.exchange(now_ns());
    const bool poked = which == 0   ? empty_submit() != 0
                       : which == 1 ? device_->poke_the_others(*this)
                                    : device_->poke_memory();
    if (!poked) nudged_.store(before), nudged_at_.store(before_at);
    if (tells) log(1, "the card stood %.2f s so far: %s%s", seconds, kPokes[which], poked ? "" : " (not to be had)");
  }
  if (stop_step_ == 8 && stood_ >= ns(Device::kStandsLong)) {
    ++stop_step_;
    device_->tell_stop(2, point, seconds, name);
    told_of_.store(true);
    once_more(2);
    uint64_t told = 0;
    const char* const what = device_->may_say_bound ? nudge_bound(true, told) : "";
    if (told) log(2, "the card stood %.2f s so far: %s, %llu", seconds, what, (unsigned long long)told);
  }
  if (stop_step_ == 9 && stood_ >= ns(Device::kStandsLonger)) {
    ++stop_step_;
    device_->tell_stop(2, point, seconds, name);
    once_more(2);
  }
  if (stop_step_ == 10 && stood_ >= ns(Device::kStandsForGood)) {
    ++stop_step_;
    device_->tell_stop(2, point, seconds, name);
    device_->mark_stuck();
  }
}

// One more signal for one of the semaphores that the first submit still out waits for: what was done, and in `told` the
// value, or 0 when there is nothing to tell. That is noted before the signal: the card may go on, and another thread say
// so, before this one is back.
const char* Queue::nudge(uint32_t step, uint64_t& told) {
  if (step == 0) return nudge_bound(false, told);
  bool waits = false;
  {
    const std::lock_guard<std::mutex> books(books_);
    for (const Noted& n : noted_)
      for (uint32_t i = 0; n.point == stands_.load() && i < std::min<uint32_t>(n.waits, uint32_t(n.wait.size())); ++i) {
        const bool copies = n.wait[i].first == device_->transfer.semaphore_;
        waits = waits || (n.wait[i].second && n.wait[i].first != bound_ && copies == (step == 2) &&
                          (!copies || device_->transfer.passed(n.wait[i].second)));
      }
  }
  if (!waits) return "";
  const char* const what = step == 1 ? "the window's images were told once more" : "the copies were told once more";
  const char* const last = nudged_.exchange(what);
  nudged_at_.store(now_ns());
  if (step == 1) {
    const std::unique_lock<std::mutex> hold(device_->graphics.word_lock_, std::try_to_lock);
    if (hold && device_->graphics.word_nudge_) told = device_->graphics.word_nudge_();
  } else {
    told = this == &device_->transfer ? 0 : device_->transfer.empty_submit();
  }
  if (!told) nudged_.store(last);
  return what;
}

// The memory that is bound, when the first submit still out waits for it. Told once more when the driver has said that it is
// there, or when its fence said so a look ago and its semaphore still does not. A signal above one that is on its way is
// what Vulkan does not allow, so the fences are asked first and the semaphore after. `though_not_there`: and when neither
// does, as the last way out.
const char* Queue::nudge_bound(bool though_not_there, uint64_t& told) {
  const std::lock_guard<std::mutex> books(books_);
  if (binding_ || !bound_ || !device_->fn.vkSignalSemaphore) return "";
  uint64_t asked = 0, value = 0;
  for (const Noted& n : noted_)
    for (uint32_t i = 0; n.point == stands_.load() && i < std::min<uint32_t>(n.waits, uint32_t(n.wait.size())); ++i)
      if (n.wait[i].first == bound_) asked = n.wait[i].second;
  const bool all = asked && look_at_binds_locked();
  const bool there = all && now_ns() - binds_came_ >= std::chrono::nanoseconds(Device::kNudges).count() * 3 / 4;
  if (!asked || device_->fn.vkGetSemaphoreCounterValue(device_->handle, bound_, &value) != VK_SUCCESS) return "";
  if (value < asked ? !there && !though_not_there : though_not_there) return "";
  if (value >= asked && value < bound_value_) return "";  // a later one is still to come
  const char* const what =
      value >= asked ? "the bound memory was told once more"
      : there        ? "the memory was bound, the driver's word for it was lost, and the program told the card"
                     : "the driver never said that the memory is bound, and the program told the card that it is";
  VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  signal.semaphore = bound_;
  signal.value = bound_value_ + 1;
  const char* const last = nudged_.exchange(what);
  nudged_at_.store(now_ns());
  if (device_->note(device_->fn.vkSignalSemaphore(device_->handle, &signal), "vkSignalSemaphore") != VK_SUCCESS) {
    nudged_.store(last);
    return what;
  }
  told = ++bound_value_;
  return what;
}

// The fences of the binds. True when all have come.
bool Queue::look_at_binds_locked() {
  while (!open_binds_.empty() && device_->fn.vkGetFenceStatus(device_->handle, open_binds_.front()) == VK_SUCCESS) {
    device_->fn.vkDestroyFence(device_->handle, open_binds_.front(), nullptr);
    open_binds_.erase(open_binds_.begin());
  }
  if (!open_binds_.empty()) binds_came_ = 0;
  else if (!binds_came_) binds_came_ = now_ns();
  return binds_came_ != 0;
}

// A submit with nothing in it, which tells the queue's own timeline one value more. 0 when a thread holds the queue.
uint64_t Queue::empty_submit() {
  if (!handle || !timeline || dry_ || calls_.load() || device_->lost()) return 0;
  const std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
  if (!hold) return 0;
  Noted noted;
  noted.point = next_ + 1;
  noted.at = now_ns();
  Given given;
  given.signals.push_back(semaphore_);
  given.signal_values.push_back(noted.point);
  note_submit(noted);
  if (!make(given, VK_NULL_HANDLE, nullptr)) {
    handed_.store(next_);
    return 0;
  }
  return next_ = noted.point;
}

void Queue::note_submit(const Noted& noted) {
  std::lock_guard<std::mutex> books(books_);
  noted_[noted.point % noted_.size()] = noted;
  handed_.store(noted.point);
}

// The end of a stop for good: every semaphore that a submit still out waits for gets a value far above what any of them
// asks for. The timelines of the queues themselves are left out: they rise when the submits are done.
uint64_t Queue::let_go() {
  std::vector<std::pair<VkSemaphore, uint64_t>> last;
  const std::lock_guard<std::mutex> books(books_);
  for (const Noted& n : noted_)
    for (uint32_t i = 0; n.point > done_.load() && i < std::min<uint32_t>(n.waits, uint32_t(n.wait.size())); ++i) {
      const auto& [semaphore, value] = n.wait[i];
      if (!value || semaphore == device_->graphics.semaphore_ || semaphore == device_->transfer.semaphore_) continue;
      const auto at = std::find_if(last.begin(), last.end(), [&](const auto& l) { return l.first == semaphore; });
      if (at == last.end()) last.push_back(n.wait[i]);
      else at->second = std::max(at->second, value);
    }
  for (const auto& [semaphore, value] : last) {
    VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    signal.semaphore = semaphore;
    signal.value = value + kFarAhead;
    if (device_->fn.vkSignalSemaphore) device_->fn.vkSignalSemaphore(device_->handle, &signal);
  }
  return timeline ? handed_.load() : 0;
}

// What the queue and its last submits are at, for the lines of a stop.
std::string Queue::numbers() const {
  if (!handle) return "none";
  std::string text = "done " + std::to_string(done_.load()) + " (the semaphore " + value_of(*device_, semaphore_) + ")";
  text += ", handed over " + std::to_string(handed_.load());
  if (!std::unique_lock<std::mutex>(lock_, std::try_to_lock)) text += ", a thread holds the queue";
  const std::lock_guard<std::mutex> books(books_);
  if (bound_)
    text += ", memory bound " + std::to_string(bound_value_) + " times (the semaphore " + value_of(*device_, bound_) + ")" +
            (bound_new_ || !binds_.empty() ? ", more on its way" : "");
  if (bound_for_) {
    size_t come = 0;
    for (VkFence f : open_binds_) come += device_->fn.vkGetFenceStatus(device_->handle, f) == VK_SUCCESS;
    char last[128];
    std::snprintf(last, sizeof(last), ", last %.2f s ago for %llu, %zu of the last %zu done by their fences",
                  double(now_ns() - bound_at_) / 1e9, (unsigned long long)bound_for_, come, open_binds_.size());
    text += last;
  }
  if (calls_.load()) text += ", through the calls' thread";
  std::vector<const Noted*> open;
  for (const Noted& n : noted_)
    if (n.point > done_.load()) open.push_back(&n);
  std::sort(open.begin(), open.end(), [](const Noted* a, const Noted* b) { return a->point < b->point; });
  if (open.size() > 16) open.resize(16);  // the first of them says it
  for (const Noted* n : open) {
    char part[128];
    std::snprintf(part, sizeof(part), "; %llu%s, %.2f s ago, %u buffers, %u parts bound", (unsigned long long)n->point,
                  n->window ? " (the window's image)" : "", double(now_ns() - n->at) / 1e9, n->buffers, n->bound);
    text += part;
    for (uint32_t i = 0; i < std::min<uint32_t>(n->waits, uint32_t(n->wait.size())); ++i) {
      const auto& [semaphore, value] = n->wait[i];
      text += i ? " and " : ", waits for ";
      text += semaphore == bound_ ? "the memory " : semaphore == device_->transfer.semaphore_ ? "a copy " : "an image ";
      text += value ? std::to_string(value) + " (now " + value_of(*device_, semaphore) + ")" : "of the driver's";
    }
  }
  return text;
}

void Queue::given() const {
  if (CallThread* const calls = calls_.load()) calls->given();
}

uint64_t Queue::submit(const Submit& submit, VkResult* result) {
  if (result) *result = VK_ERROR_INITIALIZATION_FAILED;
  if (!handle) return 0;
  if (device_->lost()) {
    if (result) *result = VK_ERROR_DEVICE_LOST;
    return 0;
  }
  if (dry_) {
    std::lock_guard<std::mutex> hold(lock_);
    const uint64_t point = ++next_;
    if (submit.calls) {
      calls_ = submit.calls;
      submit.calls->run([this, point] { raise_done(point); });
      submit.calls->submitted();
    } else {
      raise_done(point);
    }
    if (result) *result = VK_SUCCESS;
    return point;
  }

  if (this == &device_->graphics) device_->binder.settle();  // before the lock: a present may go on meanwhile

  Given given;
  for (uint32_t i = 0; i < submit.wait_count; ++i) {
    const Wait& w = submit.waits[i];
    if (!w.semaphore) {
      // A point of another queue with host fences only: waited for here, before the submit.
      if (w.host && !w.host->wait(w.value)) {
        if (result) *result = VK_ERROR_DEVICE_LOST;
        return 0;
      }
      continue;
    }
    given.waits.push_back(w.semaphore);
    given.stages.push_back(w.stages);
    given.wait_values.push_back(w.value);
  }
  // What another queue's submit waits for must be with the driver, not on its way there (Submit::calls).
  if (submit.wait_count && this != &device_->graphics) device_->graphics.given();
  given.buffers.assign(submit.buffers, submit.buffers + submit.buffer_count);
  for (uint32_t i = 0; i < submit.signal_count; ++i)
    if (submit.signals[i]) {
      given.signals.push_back(submit.signals[i]);
      given.signal_values.push_back(submit.signal_values ? submit.signal_values[i] : 0);
    }

  std::lock_guard<std::mutex> hold(lock_);
  if (device_->lost()) {  // while this thread waited for the lock: the one that held it may have stood in the driver
    if (result) *result = VK_ERROR_DEVICE_LOST;
    return 0;
  }
  if (!submit.calls) this->given();  // the driver takes the points in their order, and one call at a time
  Noted noted;
  noted.bound = uint32_t(binds_.size());
  const int64_t bind_begun = now_ns();
  if (!binds_.empty()) bind_locked(submit.calls);
  if (bound_new_) {
    given.waits.push_back(bound_);
    given.stages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    given.wait_values.push_back(bound_value_);
  }
  const uint64_t point = next_ + 1;
  noted.point = point;
  if (bound_new_) {
    std::lock_guard<std::mutex> books(books_);
    bound_for_ = point;
    bound_at_ = now_ns();
  }
  noted.at = now_ns();
  noted.buffers = submit.buffer_count;
  noted.window = !given.signals.empty();
  noted.waits = uint32_t(given.waits.size());
  for (size_t i = 0; i < given.waits.size() && i < noted.wait.size(); ++i)
    noted.wait[i] = {given.waits[i], given.wait_values[i]};
  VkFence fence = VK_NULL_HANDLE;
  if (timeline) {
    given.signals.push_back(semaphore_);
    given.signal_values.push_back(point);
  } else {
    fence = take_fence_locked();
    if (!fence) {
      if (result) *result = VK_ERROR_OUT_OF_HOST_MEMORY;
      return 0;
    }
  }
  note_submit(noted);  // before the driver has it: that call may be what stands
  for (uint32_t i = 0; timeline && i < submit.wait_count; ++i)
    if (const Wait& w = submit.waits[i]; w.semaphore && w.value) device_->note_word(*this, point, w.semaphore, w.value);
  if (submit.calls) {
    calls_ = submit.calls;
    submit.calls->run([this, given = std::move(given)] {
      // The point is out already, and whoever waits for it must not wait for ever. A driver that refuses has no memory for
      // anything any more.
      if (!device_->lost() && !make(given, VK_NULL_HANDLE, nullptr)) device_->mark_lost("vkQueueSubmit");
    });
    submit.calls->submitted();
    if (result) *result = VK_SUCCESS;
  } else if (!make(given, fence, result)) {
    if (fence) free_fences_.push_back(fence);  // unsignalled; reset again when taken
    handed_.store(next_);
    return 0;
  }
  next_ = point;
  bound_new_ = false;
  if (fence) pending_.push_back({point, fence});
  // A few lines: a match on Iwo Jima had 12 binds in its first minute. When a card stands, they say if one was near.
  if (noted.bound)
    log(0, "memory: bind %llu, %u parts, in %.2f ms, in front of submit %llu%s", (unsigned long long)bound_value_,
        noted.bound, double(noted.at - bind_begun) / 1e6, (unsigned long long)point,
        noted.window ? ", which writes the window's image" : "");
  return point;
}

uint64_t Queue::mark() const {
  std::lock_guard<std::mutex> hold(lock_);
  return next_;
}

bool Queue::passed(uint64_t point) {
  if (point == 0 || point <= done_.load()) return true;
  if (!handle) return false;
  if (device_->lost() && !device_->ending()) return true;
  if (timeline) {
    uint64_t value = 0;
    const VkResult read = device_->note(
        device_->fn.vkGetSemaphoreCounterValue(device_->handle, semaphore_, &value), "a timeline semaphore");
    if (read != VK_SUCCESS) return device_->lost();
    raise_done(value);
    return value >= point;
  }
  std::lock_guard<std::mutex> hold(lock_);
  retire_locked();
  return done_.load() >= point || (device_->lost() && !device_->ending());
}

bool Queue::wait(uint64_t point, uint64_t timeout_ns) {
  if (dry_) given();  // nothing else says when such a submit is over
  if (point == 0 || point <= done_.load()) return true;
  if (!handle || device_->lost()) return false;
  if (passed(point)) return !device_->lost();
  if (point > mark()) {
    log(2, "a wait for point %llu, which was never submitted (last %llu)", (unsigned long long)point,
        (unsigned long long)mark());
    return false;
  }
  const Functions& fn = device_->fn;
  if (timeline) {
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &semaphore_;
    info.pValues = &point;
    VkResult waited = VK_TIMEOUT;
    for (uint64_t left = timeout_ns; waited == VK_TIMEOUT;) {
      // While a submit waits for a word of ours. And else so often, since nobody may stand for ever because a driver did not
      // wake them (docs/r2d/platform.md, "A stop for good").
      constexpr uint64_t kAsksAgain = 1'000'000, kLooksAgain = 100'000'000;
      const uint64_t now = std::min(left, has_word_.load() && ask_word() ? kAsksAgain : kLooksAgain);
      {
        const InDriver in(*device_, "vkWaitSemaphores", now);
        waited = device_->note(fn.vkWaitSemaphores(device_->handle, &info, now), "vkWaitSemaphores");
      }
      if (now == left || device_->lost()) break;
      if (left != UINT64_MAX) left -= now;
      if (waited == VK_TIMEOUT && now == kLooksAgain && passed(point) && !device_->lost()) {
        log(1, "the card had done point %llu, and the driver woke nobody for it within %d ms", (unsigned long long)point,
            int(kLooksAgain / 1'000'000));
        waited = VK_SUCCESS;
      }
    }
    if (waited != VK_SUCCESS) return false;
    return passed(point) && !device_->lost();
  }
  VkFence fence = VK_NULL_HANDLE;
  {
    std::lock_guard<std::mutex> hold(lock_);
    retire_locked();
    if (done_.load() >= point) return true;
    for (const Pending& p : pending_) {
      if (p.point >= point) {
        fence = p.fence;
        break;
      }
    }
    if (!fence) return false;
    ++waiters_;
  }
  VkResult waited;
  {
    const InDriver in(*device_, "vkWaitForFences", timeout_ns == UINT64_MAX ? 0 : timeout_ns);
    waited = device_->note(fn.vkWaitForFences(device_->handle, 1, &fence, VK_TRUE, timeout_ns), "vkWaitForFences");
  }
  std::lock_guard<std::mutex> hold(lock_);
  --waiters_;
  retire_locked();
  return waited == VK_SUCCESS && done_.load() >= point && !device_->lost();
}

Queue::Wait Queue::after(uint64_t point, VkPipelineStageFlags stages) {
  Wait w;
  w.value = point;
  w.stages = stages;
  if (timeline)
    w.semaphore = semaphore_;
  else
    w.host = this;
  return w;
}

VkResult Queue::present(const VkPresentInfoKHR& info, VkSemaphore handed_over, void* window, bool waits_for_screen) {
  if (!handle || !device_->fn.vkQueuePresentKHR) return VK_ERROR_INITIALIZATION_FAILED;
  // The driver must have the submit that signals what the present waits for.
  device_->graphics.given();
  if (const std::string open = device_->open_word(); !open.empty()) {
    const bool refused = device_->refuses_open_words.load();
    constexpr uint32_t kTold = 10;
    if (device_->words_told_.fetch_add(1) < kTold)
      log(2, "a picture was to be shown while %s, which can lock the driver for good: %s", open.c_str(),
          refused ? "it is not shown" : "it is shown all the same");
    if (refused) return VK_ERROR_VALIDATION_FAILED_EXT;
  }
  std::lock_guard<std::mutex> hold(lock_);
  if (device_->lost()) return VK_ERROR_DEVICE_LOST;
  given();
  VkPresentInfoKHR shown = info;
  if (handed_over) {
    const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo first{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    first.waitSemaphoreCount = 1;
    first.pWaitSemaphores = info.pWaitSemaphores;
    first.pWaitDstStageMask = &all;
    first.signalSemaphoreCount = 1;
    first.pSignalSemaphores = &handed_over;
    const InDriver in(*device_, "vkQueueSubmit");
    const VkResult made = device_->note(device_->fn.vkQueueSubmit(handle, 1, &first, VK_NULL_HANDLE), "vkQueueSubmit");
    if (made != VK_SUCCESS) return made;
    shown.pWaitSemaphores = &handed_over;
  }
  const InDriver in(*device_, "vkQueuePresentKHR", 0, window, waits_for_screen);
  return device_->note(device_->fn.vkQueuePresentKHR(handle, &shown), "vkQueuePresentKHR");
}

void Queue::set_word(std::function<bool()> word, std::function<std::string()> numbers, std::function<uint64_t()> nudge) {
  std::lock_guard<std::mutex> hold(word_lock_);
  word_ = std::move(word);
  word_numbers_ = std::move(numbers);
  word_nudge_ = std::move(nudge);
  has_word_.store(bool(word_));
}

bool Queue::ask_word() {
  std::lock_guard<std::mutex> hold(word_lock_);
  return word_ && word_();
}

std::unique_lock<std::mutex> Queue::lock_idle() {
  std::unique_lock<std::mutex> hold(lock_, std::defer_lock);
  for (;;) {
    // The driver's own wait has no end, and this one looks after a card that stands.
    const bool ours = timeline && !dry_;
    if (ours) wait(mark());
    hold.lock();
    given();
    if (!ours || !has_word_.load() || next_ <= done_.load() || device_->lost()) return hold;
    // Another thread submitted more in between. That one waits for no word, unless it is the thread that draws.
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &semaphore_;
    info.pValues = &next_;
    if (device_->note(device_->fn.vkWaitSemaphores(device_->handle, &info, 50'000'000), "vkWaitSemaphores") != VK_TIMEOUT)
      return hold;
    hold.unlock();
  }
}

void Queue::wait_idle() {
  if (!handle) return;
  const std::unique_lock<std::mutex> hold = lock_idle();
  if (device_->stuck()) return;
  const InDriver in(*device_, "vkQueueWaitIdle");
  device_->note(device_->fn.vkQueueWaitIdle(handle), "vkQueueWaitIdle");
  if (timeline) {
    raise_done(next_);
  } else {
    retire_locked();
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Device

void Device::note_word(Queue& queue, uint64_t point, VkSemaphore semaphore, uint64_t value) {
  // A point of a queue is given by a submit, and nobody can ask for one before it was made.
  for (const Queue* q : {&graphics, &transfer, &presenter})
    if (q->semaphore_ == semaphore && value <= q->handed_.load()) return;
  uint64_t now = 0;
  if (fn.vkGetSemaphoreCounterValue(handle, semaphore, &now) == VK_SUCCESS && now >= value) return;
  const std::lock_guard<std::mutex> hold(words_lock_);
  words_.push_back({&queue, point, semaphore, value});
  open_words_.store(uint32_t(words_.size()));
  if (refuses_open_words.load() && words_told_.fetch_add(1) == 0)
    log(2, "submit %llu waits for value %llu, which this program still has to give", (unsigned long long)point,
        (unsigned long long)value);
}

std::string Device::open_word() {
  if (!open_words_.load()) return {};  // always, but for the ways before
  const std::lock_guard<std::mutex> hold(words_lock_);
  std::erase_if(words_, [&](const Word& w) {
    // The semaphore of a submit that is done may be gone by now.
    if (w.queue->passed(w.point)) return true;
    uint64_t now = 0;
    return fn.vkGetSemaphoreCounterValue(handle, w.semaphore, &now) != VK_SUCCESS || now >= w.value;
  });
  open_words_.store(uint32_t(words_.size()));
  if (words_.empty()) return {};
  const Word& w = words_.front();
  return "submit " + std::to_string(w.point) + (w.queue == &graphics ? " of the drawing queue" : " of another queue") +
         " waits for value " + std::to_string(w.value) + ", which this program still has to give";
}

bool Device::create(Instance& from, const DeviceConfig& config, std::string* error) {
  destroy();
  const Functions& ifn = from.fn;

  uint32_t count = 0;
  ifn.vkEnumeratePhysicalDevices(from.handle, &count, nullptr);
  if (!count) return fail(error, "no Vulkan physical device");
  std::vector<VkPhysicalDevice> devices(count);
  ifn.vkEnumeratePhysicalDevices(from.handle, &count, devices.data());
  devices.resize(count);

  std::vector<Candidate> candidates(count);
  std::vector<std::string> names(count);
  for (uint32_t i = 0; i < count; ++i) {
    VkPhysicalDeviceProperties p{};
    ifn.vkGetPhysicalDeviceProperties(devices[i], &p);
    names[i] = p.deviceName;
    candidates[i].type = p.deviceType;
    candidates[i].layered = names[i].rfind("Microsoft Direct3D", 0) == 0;
    uint32_t families = 0;
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, nullptr);
    std::vector<VkQueueFamilyProperties> list(families);
    ifn.vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &families, list.data());
    for (uint32_t f = 0; f < families; ++f)
      if ((list[f].queueFlags & kGraphicsCompute) == kGraphicsCompute) candidates[i].graphics_and_compute = true;
    log(0, "Vulkan device %u: %s (%s, %u.%u.%u)", i, p.deviceName, type_name(p.deviceType),
        VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
  }
  const std::vector<int32_t> order = order_physical_devices(candidates, config.index);
  if (order.empty()) return fail(error, "no Vulkan device has a queue family with graphics and compute");
  if (config.index >= 0 && order[0] != config.index)
    log(1, "vulkan_device %d is not usable: device %d chosen instead", config.index, order[0]);
  std::string first;
  for (size_t i = 0; i < order.size(); ++i) {
    const size_t at = size_t(order[i]);
    const bool last = i + 1 == order.size();
    std::string why;
    instance = &from;
    fn = from.fn;
    if (create_on(devices[at], order[i], config, &why)) return true;
    destroy();
    log(last ? 2 : 1, "Vulkan device %d (%s) cannot be used: %s%s", order[i], names[at].c_str(), why.c_str(),
        last ? "" : ". The next one is tried");
    if (first.empty()) first = why;
  }
  if (error) *error = first;
  return false;
}

bool Device::create_on(VkPhysicalDevice card, int32_t index, const DeviceConfig& config, std::string* error) {
  const Functions& ifn = instance->fn;
  physical = card;
  physical_index = index;
  ifn.vkGetPhysicalDeviceProperties(physical, &properties);
  ifn.vkGetPhysicalDeviceMemoryProperties(physical, &memory);
  const uint32_t device_api = std::min(properties.apiVersion, instance->api);
  api = VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(device_api), VK_API_VERSION_MINOR(device_api), 0);
  const uint32_t minor = minor_of(api);
  if (minor < 1) return fail(error, "the Vulkan device supports only 1.0; the backend needs 1.1");

  // A player's report takes the card and its driver from this line ("identity: card ", Reborn's report.cpp). On Linux it
  // finds the driver nowhere else.
  VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
  if (minor >= 2 && ifn.vkGetPhysicalDeviceProperties2) {
    VkPhysicalDeviceProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    all.pNext = &driver;
    ifn.vkGetPhysicalDeviceProperties2(physical, &all);
  }
  driver_id = driver.driverID;
#if defined(_WIN32)
  may_say_bound = driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY;
#endif
  log(0, "identity: card %s %04X:%04X %s (%s); driver %s '%s' '%s'", maker_name(properties.vendorID),
      properties.vendorID, properties.deviceID, properties.deviceName, type_name(properties.deviceType),
      driver_version(properties).c_str(), driver.driverName, driver.driverInfo);

  // Queue families.
  uint32_t families = 0;
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
  std::vector<VkQueueFamilyProperties> family_list(families);
  ifn.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, family_list.data());
  auto presents = [&](uint32_t f) {
    if (!config.surface || !config.surface->handle) return false;
    VkBool32 ok = VK_FALSE;
    if (ifn.vkGetPhysicalDeviceSurfaceSupportKHR)
      ifn.vkGetPhysicalDeviceSurfaceSupportKHR(physical, f, config.surface->handle, &ok);
    return ok == VK_TRUE;
  };
  uint32_t graphics_family = UINT32_MAX;
  for (uint32_t f = 0; f < families; ++f) {
    if ((family_list[f].queueFlags & kGraphicsCompute) != kGraphicsCompute || !family_list[f].queueCount) continue;
    if (graphics_family == UINT32_MAX) graphics_family = f;
    if (config.surface && presents(f)) {
      graphics_family = f;  // a graphics family that also presents comes first
      break;
    }
  }
  uint32_t present_family = UINT32_MAX;
  if (config.surface && !presents(graphics_family)) {
    for (uint32_t f = 0; f < families; ++f)
      if (family_list[f].queueCount && presents(f)) {
        present_family = f;
        break;
      }
    if (present_family == UINT32_MAX) return fail(error, "no queue family presents to the window surface");
  }
  // The graphics family presents too: a second queue of it for the presents alone (DeviceConfig::own_present_queue).
  const bool own_present = config.surface && config.own_present_queue && present_family == UINT32_MAX &&
                           family_list[graphics_family].queueCount > 1;
  uint32_t transfer_family = UINT32_MAX;
  if (config.transfer_queue) {
    // A transfer only family (the copy engine) first, then a compute family without graphics.
    for (uint32_t f = 0; f < families && transfer_family == UINT32_MAX; ++f) {
      const VkQueueFlags q = family_list[f].queueFlags;
      if (f != present_family && family_list[f].queueCount && (q & VK_QUEUE_TRANSFER_BIT) && !(q & kGraphicsCompute))
        transfer_family = f;
    }
    for (uint32_t f = 0; f < families && transfer_family == UINT32_MAX; ++f) {
      const VkQueueFlags q = family_list[f].queueFlags;
      if (f != present_family && family_list[f].queueCount && (q & VK_QUEUE_COMPUTE_BIT) && !(q & VK_QUEUE_GRAPHICS_BIT))
        transfer_family = f;
    }
  }

  // Extensions.
  uint32_t count = 0;
  ifn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  if (count) ifn.vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
  extensions.resize(count);
  std::vector<const char*> enabled;
  features = Features{};
  if (config.surface) {
    if (!has_extension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
      return fail(error, "the Vulkan device has no VK_KHR_swapchain");
    enabled.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    features.swapchain = true;
  }
  const bool timeline_extension =
      minor < 2 && config.timeline && has_extension(extensions, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  if (timeline_extension) enabled.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
  const bool query_reset_extension = minor < 2 && has_extension(extensions, VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
  if (query_reset_extension) enabled.push_back(VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
  // What a full card gives up first (memory.cpp). Pageable memory builds on the priorities.
  const bool priority_extension = has_extension(extensions, VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
  const bool pageable_extension = priority_extension && config.pageable_memory &&
                                  has_extension(extensions, VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
  if (priority_extension) enabled.push_back(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
  if (pageable_extension) enabled.push_back(VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
  if (config.share_pictures) {
#if defined(BF_VK_WIN32)
    const char* const memory = VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
    const char* const semaphore = VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME;
#else
    const char* const memory = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
    const char* const semaphore = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
#endif
    features.share_pictures = has_extension(extensions, memory);
    if (features.share_pictures) enabled.push_back(memory);
    if (features.share_pictures && has_extension(extensions, semaphore)) enabled.push_back(semaphore);
  }
  // For the shaders' products (../shaders/translate/zero_sign.h). It builds on the float controls, which 1.2 has.
  const bool float_controls_extension =
      minor >= 2 && has_extension(extensions, VK_KHR_SHADER_FLOAT_CONTROLS_2_EXTENSION_NAME);
  if (float_controls_extension) enabled.push_back(VK_KHR_SHADER_FLOAT_CONTROLS_2_EXTENSION_NAME);
  const auto is_on = [&](DeviceConfig::On on) {
    return on == DeviceConfig::On::kAll || (on == DeviceConfig::On::kAmd && driver_id == VK_DRIVER_ID_AMD_PROPRIETARY);
  };
  const bool tells = is_on(config.tell_fault), careful = is_on(config.careful);
  const bool fault_extension = tells && has_extension(extensions, VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
  if (fault_extension) enabled.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
  const bool marker_extension = tells && has_extension(extensions, VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
  if (marker_extension) enabled.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
  // The steps past the card's own cache: what lies in that when a card is lost never comes to the PC (seen on the ROG Ally).
  const bool uncached_extension = marker_extension && has_extension(extensions, VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
  if (uncached_extension) enabled.push_back(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
  const bool binding_extension = tells && instance->debug_utils && has_extension(extensions, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME);
  if (binding_extension) enabled.push_back(VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME);
  const bool robustness_extension = careful && has_extension(extensions, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
  if (robustness_extension) enabled.push_back(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
  // A portability implementation (MoltenVK) must have its subset turned on.
  if (has_extension(extensions, "VK_KHR_portability_subset")) enabled.push_back("VK_KHR_portability_subset");
  std::vector<std::string> more;
  if (config.more_extensions) config.more_extensions(instance->handle, physical, more);
  std::string added;
  for (const std::string& name : more) {
    const auto same = [&](const char* on) { return name == on; };
    if (has_extension(extensions, name.c_str()) && std::none_of(enabled.begin(), enabled.end(), same)) {
      enabled.push_back(name.c_str());
      added += ' ' + name;
    }
  }
  if (config.more_extensions)
    log(0, "extensions of the device for the upscalers:%s", added.empty() ? " none" : added.c_str());
  // A question to the physical device, so the extension needs no turning on.
  features.memory_budget =
      has_extension(extensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) && ifn.vkGetPhysicalDeviceMemoryProperties2;
  budget_ = config.budget;

  // Features: what the device has, then only what is wanted of it.
  VkPhysicalDeviceVulkan11Features has11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
  VkPhysicalDeviceVulkan12Features has12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  VkPhysicalDeviceVulkan13Features has13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceTimelineSemaphoreFeatures has_timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
  VkPhysicalDeviceHostQueryResetFeatures has_reset{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES};
  VkPhysicalDeviceFeatures2 has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  void** tail = &has.pNext;
  if (minor >= 2) {
    *tail = &has12;
    has12.pNext = &has11;
    tail = &has11.pNext;
  } else {
    if (timeline_extension) {
      *tail = &has_timeline;
      tail = &has_timeline.pNext;
    }
    if (query_reset_extension) {
      *tail = &has_reset;
      tail = &has_reset.pNext;
    }
  }
  if (minor >= 3) {
    *tail = &has13;
    tail = &has13.pNext;
  }
  VkPhysicalDeviceMemoryPriorityFeaturesEXT priority{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PRIORITY_FEATURES_EXT};
  VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT pageable{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT};
  if (priority_extension) {
    *tail = &priority;
    tail = &priority.pNext;
  }
  if (pageable_extension) {
    *tail = &pageable;
    tail = &pageable.pNext;
  }
  VkPhysicalDeviceShaderFloatControls2FeaturesKHR float_controls{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT_CONTROLS_2_FEATURES_KHR};
  if (float_controls_extension) {
    *tail = &float_controls;
    tail = &float_controls.pNext;
  }
  VkPhysicalDeviceFaultFeaturesEXT fault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
  if (fault_extension) {
    *tail = &fault;
    tail = &fault.pNext;
  }
  VkPhysicalDeviceAddressBindingReportFeaturesEXT binding{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT};
  if (binding_extension) {
    *tail = &binding;
    tail = &binding.pNext;
  }
  VkPhysicalDeviceCoherentMemoryFeaturesAMD uncached{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD};
  if (uncached_extension) {
    *tail = &uncached;
    tail = &uncached.pNext;
  }
  VkPhysicalDeviceRobustness2FeaturesEXT robustness{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
  if (robustness_extension) {
    *tail = &robustness;
    tail = &robustness.pNext;
  }
  VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR has_derivatives{};
  if (config.libraries && has_extension(extensions, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) {
    has_derivatives.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR;
    *tail = &has_derivatives;
    tail = &has_derivatives.pNext;
  }
  VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT mutable_type{};  // Intel's
  for (const char* on : enabled) {
    if (std::strcmp(on, VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME) || mutable_type.sType) continue;
    mutable_type.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT;
    *tail = &mutable_type;
    tail = &mutable_type.pNext;
  }
  ifn.vkGetPhysicalDeviceFeatures2(physical, &has);
  const VkPhysicalDeviceFeatures& h = has.features;
  if (!h.independentBlend) return fail(error, "the Vulkan device has no independentBlend");

  VkPhysicalDeviceVulkan11Features want11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
  VkPhysicalDeviceVulkan12Features want12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  VkPhysicalDeviceVulkan13Features want13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceTimelineSemaphoreFeatures want_timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
  VkPhysicalDeviceHostQueryResetFeatures want_reset{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES};
  VkPhysicalDeviceFeatures2 want{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  VkPhysicalDeviceFeatures& w = want.features;
  w.independentBlend = VK_TRUE;
  // Memory for the parts of the game's memory that the card reads, and no more (../draw/src/geometry.cpp).
  const bool sparse = config.sparse_buffers && (config.sparse_any || driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY) && h.sparseBinding && h.sparseResidencyBuffer &&
                      properties.sparseProperties.residencyNonResidentStrict &&
                      (family_list[graphics_family].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT);
  w.sparseBinding = w.sparseResidencyBuffer = sparse ? VK_TRUE : VK_FALSE;
  w.depthClamp = h.depthClamp;
  w.depthBiasClamp = h.depthBiasClamp;
  w.fillModeNonSolid = h.fillModeNonSolid;
  w.textureCompressionBC = h.textureCompressionBC;
  w.occlusionQueryPrecise = h.occlusionQueryPrecise;
  w.samplerAnisotropy = h.samplerAnisotropy;
  w.geometryShader = h.geometryShader;
  w.dualSrcBlend = h.dualSrcBlend;
  w.shaderClipDistance = h.shaderClipDistance;
  w.fragmentStoresAndAtomics = h.fragmentStoresAndAtomics;
  w.vertexPipelineStoresAndAtomics = h.vertexPipelineStoresAndAtomics;
  w.fullDrawIndexUint32 = h.fullDrawIndexUint32;
  w.shaderStorageImageExtendedFormats = h.shaderStorageImageExtendedFormats;  // CMAA 2 writes R8 pictures
  // The game's shaders fetch vertices at addresses that the game made. NativeXRenderer lost the device over one that lay
  // outside until it asked for this (its D22). NVIDIA's driver makes the very same programs with it and without.
  // AMD's own for Windows goes without (DeviceConfig::robust_any): the game's memory still has its size in the descriptor
  // there, and the card gives a 0 past it.
  const bool robust = config.robust_buffers && (config.robust_any || driver_id != VK_DRIVER_ID_AMD_PROPRIETARY);
  w.robustBufferAccess = robust ? h.robustBufferAccess : VK_FALSE;
  tail = &want.pNext;
  VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR want_derivatives{};
  if (config.libraries && minor >= 2) {
    w.shaderStorageImageReadWithoutFormat = h.shaderStorageImageReadWithoutFormat;
    w.shaderStorageImageWriteWithoutFormat = h.shaderStorageImageWriteWithoutFormat;
    w.shaderInt16 = h.shaderInt16;
    w.shaderInt64 = h.shaderInt64;
    if (mutable_type.sType) {
      *tail = &mutable_type;
      mutable_type.pNext = nullptr;
      tail = &mutable_type.pNext;
    }
    if (has_derivatives.sType) {
      enabled.push_back(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
      want_derivatives = has_derivatives;
      want_derivatives.pNext = nullptr;
      *tail = &want_derivatives;
      tail = &want_derivatives.pNext;
    }
    want11.storageBuffer16BitAccess = has11.storageBuffer16BitAccess;
    want11.uniformAndStorageBuffer16BitAccess = has11.uniformAndStorageBuffer16BitAccess;
    want12.shaderInt8 = has12.shaderInt8;
    want12.storageBuffer8BitAccess = has12.storageBuffer8BitAccess;
    want12.uniformAndStorageBuffer8BitAccess = has12.uniformAndStorageBuffer8BitAccess;
    want12.scalarBlockLayout = has12.scalarBlockLayout;
    want12.shaderSubgroupExtendedTypes = has12.shaderSubgroupExtendedTypes;
    want12.vulkanMemoryModel = has12.vulkanMemoryModel;
    want12.vulkanMemoryModelDeviceScope = has12.vulkanMemoryModelDeviceScope;
    want12.bufferDeviceAddress = has12.bufferDeviceAddress;
    want12.descriptorIndexing = has12.descriptorIndexing;
    want12.runtimeDescriptorArray = has12.runtimeDescriptorArray;
    want12.descriptorBindingPartiallyBound = has12.descriptorBindingPartiallyBound;
    want12.descriptorBindingVariableDescriptorCount = has12.descriptorBindingVariableDescriptorCount;
    want12.descriptorBindingStorageBufferUpdateAfterBind = has12.descriptorBindingStorageBufferUpdateAfterBind;
    want12.descriptorBindingSampledImageUpdateAfterBind = has12.descriptorBindingSampledImageUpdateAfterBind;
    want12.descriptorBindingStorageImageUpdateAfterBind = has12.descriptorBindingStorageImageUpdateAfterBind;
    want12.shaderSampledImageArrayNonUniformIndexing = has12.shaderSampledImageArrayNonUniformIndexing;
    want12.shaderStorageImageArrayNonUniformIndexing = has12.shaderStorageImageArrayNonUniformIndexing;
    want12.shaderStorageBufferArrayNonUniformIndexing = has12.shaderStorageBufferArrayNonUniformIndexing;
    want13.subgroupSizeControl = has13.subgroupSizeControl;
    want13.computeFullSubgroups = has13.computeFullSubgroups;
    want13.shaderIntegerDotProduct = has13.shaderIntegerDotProduct;
    want13.shaderDemoteToHelperInvocation = has13.shaderDemoteToHelperInvocation;
    *tail = &want11;
    tail = &want11.pNext;
  }
  if (minor >= 2) {
    want12.timelineSemaphore = config.timeline ? has12.timelineSemaphore : VK_FALSE;
    want12.hostQueryReset = has12.hostQueryReset;
    want12.shaderFloat16 = config.half_precision || config.libraries ? has12.shaderFloat16 : VK_FALSE;
    *tail = &want12;
    tail = &want12.pNext;
    features.timeline_semaphore = want12.timelineSemaphore;
    features.host_query_reset = want12.hostQueryReset;
    features.shader_float16 = want12.shaderFloat16;
  } else {
    if (timeline_extension) {
      want_timeline.timelineSemaphore = has_timeline.timelineSemaphore;
      *tail = &want_timeline;
      tail = &want_timeline.pNext;
      features.timeline_semaphore = want_timeline.timelineSemaphore;
    }
    if (query_reset_extension) {
      want_reset.hostQueryReset = has_reset.hostQueryReset;
      *tail = &want_reset;
      tail = &want_reset.pNext;
      features.host_query_reset = want_reset.hostQueryReset;
    }
  }
  if (minor >= 3) {
    want13.dynamicRendering = has13.dynamicRendering;
    // On every device of ours, also where the pages before the game are drawn: AMD's driver counts the size of a picture in
    // another way with it, and a picture that two programs share must have one size in both (split/pictures.cpp).
    want13.maintenance4 = has13.maintenance4;
    want13.robustImageAccess = careful ? has13.robustImageAccess : VK_FALSE;
    features.careful = want13.robustImageAccess == VK_TRUE;
    want13.synchronization2 = has13.synchronization2;
    *tail = &want13;
    tail = &want13.pNext;
    features.dynamic_rendering = want13.dynamicRendering;
    features.synchronization2 = want13.synchronization2;
  }
  // Both as the device has them.
  if (priority_extension) {
    priority.pNext = nullptr;
    *tail = &priority;
    tail = &priority.pNext;
    features.memory_priority = priority.memoryPriority == VK_TRUE;
  }
  if (pageable_extension) {
    pageable.pNext = nullptr;
    *tail = &pageable;
    tail = &pageable.pNext;
    features.memory_pageable = pageable.pageableDeviceLocalMemory == VK_TRUE;
  }
  if (float_controls_extension) {
    float_controls.pNext = nullptr;
    *tail = &float_controls;
    tail = &float_controls.pNext;
    features.float_controls_2 = float_controls.shaderFloatControls2 == VK_TRUE;
  }
  if (fault_extension) {
    fault.pNext = nullptr;
    fault.deviceFaultVendorBinary = VK_FALSE;
    *tail = &fault;
    tail = &fault.pNext;
    features.device_fault = fault.deviceFault == VK_TRUE;
  }
  if (binding_extension) {
    binding.pNext = nullptr;
    *tail = &binding;
    tail = &binding.pNext;
  }
  if (uncached_extension) {
    uncached.pNext = nullptr;
    *tail = &uncached;
    tail = &uncached.pNext;
  }
  if (robustness_extension) {
    if (!w.robustBufferAccess) robustness.robustBufferAccess2 = VK_FALSE;  // it builds on the first
    robustness.pNext = nullptr;
    *tail = &robustness;
    tail = &robustness.pNext;
    features.careful = robustness.robustBufferAccess2 || robustness.robustImageAccess2;
  }
  features.independent_blend = true;
  features.depth_clamp = w.depthClamp;
  features.depth_bias_clamp = w.depthBiasClamp;
  features.fill_mode_non_solid = w.fillModeNonSolid;
  features.texture_compression_bc = w.textureCompressionBC;
  features.occlusion_query_precise = w.occlusionQueryPrecise;
  features.sampler_anisotropy = w.samplerAnisotropy;
  features.geometry_shader = w.geometryShader;
  features.dual_src_blend = w.dualSrcBlend;
  features.shader_clip_distance = w.shaderClipDistance;
  features.robust_buffers = w.robustBufferAccess == VK_TRUE;
  if (minor >= 2) {
    VkPhysicalDeviceFloatControlsProperties floats{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
    VkPhysicalDeviceProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    all.pNext = &floats;
    ifn.vkGetPhysicalDeviceProperties2(physical, &all);
    features.float_preserve_32 = floats.shaderSignedZeroInfNanPreserveFloat32 == VK_TRUE;
  }
  features.fragment_stores_and_atomics = w.fragmentStoresAndAtomics;
  features.vertex_pipeline_stores_and_atomics = w.vertexPipelineStoresAndAtomics;
  features.full_draw_index_uint32 = w.fullDrawIndexUint32;
  features.storage_formats = w.shaderStorageImageExtendedFormats;
  features.timestamps = properties.limits.timestampComputeAndGraphics == VK_TRUE;

  // Queues: one of each family used, and the second of the graphics family.
  const float priorities[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  std::vector<VkDeviceQueueCreateInfo> queues;
  std::vector<uint32_t> used(families, 0);  // of each family
  for (uint32_t f : {graphics_family, transfer_family, present_family})
    if (f != UINT32_MAX) used[f] = own_present && f == graphics_family ? 2 : 1;
  const std::vector<Binder::Place> binders = sparse && config.bind_wait ? Binder::places(family_list, used) : std::vector<Binder::Place>();
  for (const Binder::Place& p : binders) used[p.family] = std::max(used[p.family], p.index + 1);
  for (uint32_t f = 0; f < families; ++f) {
    if (!used[f]) continue;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = f;
    q.queueCount = used[f];
    q.pQueuePriorities = priorities;
    queues.push_back(q);
  }

  // When a picture is seen (DeviceConfig::seen_times).
  VkPhysicalDevicePresentWaitFeaturesKHR present_wait{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
  VkPhysicalDevicePresentIdFeaturesKHR present_id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
  if (config.seen_times == 1 && features.swapchain && has_extension(extensions, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
      has_extension(extensions, VK_KHR_PRESENT_WAIT_EXTENSION_NAME)) {
    VkPhysicalDeviceFeatures2 asked{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &present_wait};
    present_wait.pNext = &present_id;
    ifn.vkGetPhysicalDeviceFeatures2(physical, &asked);
    features.present_wait = present_id.presentId && present_wait.presentWait;
    if (features.present_wait) {
      enabled.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
      enabled.push_back(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
      *tail = &present_wait;
    }
  }
  VkPhysicalDevicePresentWait2FeaturesKHR present_wait_2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR};
  VkPhysicalDevicePresentId2FeaturesKHR present_id_2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
  if (config.seen_times && !features.present_wait && features.swapchain && instance->surface_capabilities_2 &&
      has_extension(extensions, VK_KHR_PRESENT_ID_2_EXTENSION_NAME) &&
      has_extension(extensions, VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME)) {
    VkPhysicalDeviceFeatures2 asked{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &present_wait_2};
    present_wait_2.pNext = &present_id_2;
    ifn.vkGetPhysicalDeviceFeatures2(physical, &asked);
    features.present_wait = features.present_wait_2 = present_id_2.presentId2 && present_wait_2.presentWait2;
    if (features.present_wait_2) {
      enabled.push_back(VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
      enabled.push_back(VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME);
      *tail = &present_wait_2;
    }
  }

  VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  info.pNext = &want;
  info.queueCreateInfoCount = uint32_t(queues.size());
  info.pQueueCreateInfos = queues.data();
  info.enabledExtensionCount = uint32_t(enabled.size());
  info.ppEnabledExtensionNames = enabled.data();
  const VkResult made = ifn.vkCreateDevice(physical, &info, nullptr, &handle);
  if (made != VK_SUCCESS) {
    handle = VK_NULL_HANDLE;
    return fail(error, std::string("vkCreateDevice failed: ") + result_name(made));
  }

  // Device functions.
  bool missing = false;
  std::string missing_names;
  PFN_vkGetDeviceProcAddr get = ifn.vkGetDeviceProcAddr;
#define BF_VK_GLOBAL(name)
#define BF_VK_INSTANCE(name)
#define BF_VK_INSTANCE_OPTIONAL(name)
#define BF_VK_DEVICE(name)                                         \
  fn.name = reinterpret_cast<PFN_##name>(get(handle, #name));      \
  if (!fn.name) {                                                  \
    missing = true;                                                \
    missing_names += " " #name;                                    \
  }
#define BF_VK_DEVICE_OPTIONAL(name) fn.name = reinterpret_cast<PFN_##name>(get(handle, #name));
#define BF_VK_DEVICE_ALIAS(name, alias, version) \
  fn.name = reinterpret_cast<PFN_##name>(get(handle, minor >= (version) ? #name : #alias));
#include "functions.inc"
  if (missing) {
    destroy();
    return fail(error, "the Vulkan device lacks:" + missing_names);
  }
  // What belongs to a feature that is off stays null, so that a caller cannot reach a function the device was
  // not made for.
  if (!features.timeline_semaphore) {
    fn.vkWaitSemaphores = nullptr;
    fn.vkSignalSemaphore = nullptr;
    fn.vkGetSemaphoreCounterValue = nullptr;
  }
  features.sparse_buffers = sparse && features.timeline_semaphore && fn.vkQueueBindSparse;
  if (!features.sparse_buffers) fn.vkQueueBindSparse = nullptr;
  if (!features.device_fault) fn.vkGetDeviceFaultInfoEXT = nullptr;
  if (!features.synchronization2) {
    fn.vkCmdPipelineBarrier2 = nullptr;
    fn.vkQueueSubmit2 = nullptr;
  }
  if (!features.dynamic_rendering) {
    fn.vkCmdBeginRendering = nullptr;
    fn.vkCmdEndRendering = nullptr;
  }
  features.rendering_emulated = !features.dynamic_rendering;
  if (!features.host_query_reset) fn.vkResetQueryPool = nullptr;
  if (!features.swapchain) {
    fn.vkCreateSwapchainKHR = nullptr;
    fn.vkDestroySwapchainKHR = nullptr;
    fn.vkGetSwapchainImagesKHR = nullptr;
    fn.vkAcquireNextImageKHR = nullptr;
    fn.vkQueuePresentKHR = nullptr;
  }
  features.present_wait_2 = features.present_wait_2 && fn.vkWaitForPresent2KHR && ifn.vkGetPhysicalDeviceSurfaceCapabilities2KHR;
  features.present_wait = features.present_wait_2 || (features.present_wait && fn.vkWaitForPresentKHR);
  if (!features.present_wait || features.present_wait_2) fn.vkWaitForPresentKHR = nullptr;
  if (!features.present_wait_2) fn.vkWaitForPresent2KHR = nullptr;
  if (features.timeline_semaphore && (!fn.vkWaitSemaphores || !fn.vkGetSemaphoreCounterValue)) {
    destroy();
    return fail(error, "the Vulkan device has timeline semaphores without their functions");
  }
  if (features.swapchain && (!fn.vkCreateSwapchainKHR || !fn.vkAcquireNextImageKHR || !fn.vkQueuePresentKHR)) {
    destroy();
    return fail(error, "the Vulkan device has VK_KHR_swapchain without its functions");
  }

  pretend_device(fn);
  const bool steps = marker_extension && start_trail(*this, get, uncached.deviceCoherentMemory == VK_TRUE);
  if (tells)
    log(0, "a lost card would say: where%s, what it was at%s, what lay there%s", features.device_fault ? "" : " not",
        steps ? "" : " not", binding_extension && binding.reportAddressBinding ? "" : " not");
  if (careful) log(0, "reads past the edge of a picture give zeros%s", features.careful ? "" : ": this driver cannot");
  if (features.rendering_emulated) emulate_rendering(handle, fn);
  features.dynamic_rendering = true;
  if (config.pipelines_later) destroy_pipelines_later(handle, fn);
  if (config.memory_later) free_memory_later(handle, fn);
  if (config.pool) pool = std::make_shared<Pool>(handle, fn);

  const bool use_timeline = features.timeline_semaphore;
  if (!graphics.init(*this, graphics_family, 0, family_list[graphics_family].queueFlags,
                     family_list[graphics_family].timestampValidBits, use_timeline)) {
    destroy();
    return fail(error, "no graphics queue");
  }
  if (transfer_family != UINT32_MAX &&
      !transfer.init(*this, transfer_family, 0, family_list[transfer_family].queueFlags,
                     family_list[transfer_family].timestampValidBits, use_timeline)) {
    destroy();
    return fail(error, "no transfer queue");
  }
  const uint32_t presents_on = own_present ? graphics_family : present_family;
  if (presents_on != UINT32_MAX &&
      !presenter.init(*this, presents_on, own_present ? 1 : 0, family_list[presents_on].queueFlags,
                      family_list[presents_on].timestampValidBits, use_timeline)) {
    destroy();
    return fail(error, "no present queue");
  }
  if (!binders.empty()) binder.start(*this, binders);
  log(0, "using Vulkan device %d: %s, Vulkan %u.%u, graphics family %u, transfer family %d, presents on %s, %s, %s, %s",
      physical_index, properties.deviceName, VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), graphics_family,
      transfer_family == UINT32_MAX ? -1 : int(transfer_family),
      !config.surface ? "nothing" : !presenter.valid() ? "the graphics queue"
                                  : own_present ? "a queue of its own" : "another family's queue",
      use_timeline ? "timeline semaphores" : "host fences",
      features.robust_buffers ? "robust buffers" : "buffers not checked",
      features.sparse_buffers ? "memory by the part" : "memory in one piece");
  if (const uint32_t samplers = properties.limits.maxPerStageDescriptorSamplers; samplers < kMostSamplers)
    log(1, "the card allows %u samplers for one stage and the weather's fog asks for %u: it may look wrong", samplers,
        kMostSamplers);
  if (!pretend_no_watch()) {  // last: its threads look at all of this
    watch_ = std::make_unique<Watch>(*this);
    watch_->start();
  }
  return true;
}

Device::Device() = default;
Device::~Device() { destroy(); }

const Functions& Device::direct() const { return pool ? pool->below() : fn; }

void Device::destroy() {
  std::shared_ptr<MemoryAsker> asker;
  {
    std::lock_guard<std::mutex> hold(asker_lock_);
    asker.swap(asker_);
  }
  if (asker && !asker->end()) instance->stays = true;
  if (watch_) watch_->stop();  // the rest of it goes last: the thread that makes the calls still writes down its own there
  if (handle) {
    if (CallThread* const calls = graphics.calls_.load()) calls->stop();
    if (stays()) {
      log(1, "the card stands: its device stays as it is until the program ends");
      instance->stays = true;
      binder.stop();
      for (Queue* q : {&graphics, &transfer, &presenter}) q->shutdown(true);
      if (pool) new std::shared_ptr<Pool>(std::move(pool));  // its pipelines stay too
      fallback_ = VK_NULL_HANDLE;
      fallback_uses_ = 0;
      handle = VK_NULL_HANDLE;
      (void)watch_.release();  // a thread may come back from the driver yet
      return destroy();
    }
    fn.vkDeviceWaitIdle(handle);
    binder.stop();
    if (fallback_) fn.vkDestroySampler(handle, fallback_, nullptr);
    fallback_ = VK_NULL_HANDLE;
    fallback_uses_ = 0;
    presenter.shutdown();
    transfer.shutdown();
    graphics.shutdown();
    if (pool) {
      const Functions below = pool->below();
      pool.reset();
      fn = below;
    }
    end_destroying(handle);
    end_trail(*this, false);
    if (features.rendering_emulated) end_rendering(handle);
    {
      const LateThreads late;
      fn.vkDestroyDevice(handle, nullptr);
    }
    handle = VK_NULL_HANDLE;
  }
  physical = VK_NULL_HANDLE;
  physical_index = -1;
  lost_ = stuck_ = false;
  ending_until_ = 0;
  words_.clear();
  open_words_ = words_told_ = 0;
  watch_.reset();
}

Device::Held Device::hold_queues() {
  Held held;
  held.binds = binder.hold(held.stands);
  held.graphics = graphics.lock_idle();
  held.transfer = std::unique_lock<std::mutex>(transfer.lock_);
  held.presenter = std::unique_lock<std::mutex>(presenter.lock_);
  for (const Queue* q : {&graphics, &transfer, &presenter}) q->given();
  return held;
}

void Device::wait_idle() {
  if (!handle || Pool::rehearsing()) return;
  const Held held = hold_queues();
  if (stuck()) return;
  const InDriver in(*this, "vkDeviceWaitIdle");
  // It would wait for a bind that never came.
  if (!held.stands) note(fn.vkDeviceWaitIdle(handle), "vkDeviceWaitIdle");
  for (Queue* q : {&graphics, &transfer, &presenter}) {
    if (!q->handle) continue;
    if (held.stands) note(fn.vkQueueWaitIdle(q->handle), "vkQueueWaitIdle");
    if (q->timeline) {
      q->raise_done(q->next_);
    } else {
      q->retire_locked();
    }
  }
}

VkResult Device::note(VkResult result, const char* where) {
  if (result == VK_ERROR_DEVICE_LOST) mark_lost(where);
  return result;
}

void Device::tell_stop(int level, uint64_t point, double seconds, const char* queue) {
  // This one first: the driver might not even answer.
  log(level, "the card stood: point %llu of the queue %s is not done %.1f s after it was handed over",
      (unsigned long long)point, queue, seconds);
  log(level, "the card stood: the graphics queue: %s", graphics.numbers().c_str());
  if (transfer.valid()) log(level, "the card stood: the queue for copies: %s", transfer.numbers().c_str());
  if (presenter.valid()) log(level, "the card stood: the queue for presents: %s", presenter.numbers().c_str());
  const std::unique_lock<std::mutex> hold(graphics.word_lock_, std::try_to_lock);
  if (!hold) log(level, "the card stood: a thread is asking for the window's images");
  else if (graphics.word_numbers_) log(level, "the card stood: the window: %s", graphics.word_numbers_().c_str());
}

void Device::mark_lost(const char* why) {
  if (lost_.exchange(true, std::memory_order_acq_rel)) return;
  log(2, "the Vulkan device is lost (%s): the graphics driver reset the GPU, or it failed; nothing more is drawn",
      why ? why : "no reason given");
  tell_trail();
  tell_fault();
  if (void (*const told)() = when_lost_.load()) told();
}

void Device::tell_fault() {
  if (!features.device_fault || !fn.vkGetDeviceFaultInfoEXT) return;
  VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
  if (fn.vkGetDeviceFaultInfoEXT(handle, &counts, nullptr) < VK_SUCCESS) return log(1, "the lost card: the driver says nothing about it");
  std::vector<VkDeviceFaultAddressInfoEXT> places(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> words(counts.vendorInfoCount);
  counts.vendorBinarySize = 0;
  VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
  info.pAddressInfos = places.data();
  info.pVendorInfos = words.data();
  if (fn.vkGetDeviceFaultInfoEXT(handle, &counts, &info) < VK_SUCCESS) return log(1, "the lost card: the driver says nothing about it");
  log(2, "the lost card: '%.*s', %u addresses, %u words of the driver", int(sizeof(info.description)), info.description,
      counts.addressInfoCount, counts.vendorInfoCount);
  // The type is VkDeviceFaultAddressTypeEXT: 1 a read, 2 a write, 3 a program's memory, 4 to 6 where the program stood.
  for (uint32_t i = 0; i < counts.addressInfoCount && i < 16; ++i)
    log(2, "the lost card: address type %d, %016llX, to within %llX", int(places[i].addressType),
        (unsigned long long)places[i].reportedAddress, (unsigned long long)places[i].addressPrecision),
        tell_address(places[i].reportedAddress, places[i].addressPrecision);
  for (uint32_t i = 0; i < counts.vendorInfoCount && i < 16; ++i)
    log(2, "the lost card: '%.*s', code %llX, data %llX", int(sizeof(words[i].description)), words[i].description,
        (unsigned long long)words[i].vendorFaultCode, (unsigned long long)words[i].vendorFaultData);
}

void Device::when_lost(void (*told)()) {
  when_lost_.store(told);
  if (told && lost()) told();
}

bool Device::ending() const { return ending_until_.load(std::memory_order_acquire) > now_ns(); }

bool Device::stays() {
  bool stands = false;
  if (!stuck() && binder.on()) binder.hold(stands).unlock();
  if (stands) keep_the_rest(handle);
  return stands || stuck();
}

void Device::mark_stuck(const char* why) {
  if (stuck_.exchange(true)) return;
  // Before it counts as lost. The hands may stand in the driver, so there is an end to it whatever they do.
  ending_until_ = now_ns() + std::chrono::nanoseconds(kStands).count();
  if (why) mark_lost(why);
  else lost_.store(true, std::memory_order_release);
  keep_the_rest(handle);
  if (watch_ && !watch_->on_hands()) watch_->run([this, why] { let_go(!why); }, std::chrono::milliseconds(0));
  else let_go(!why);
}

void Device::let_go(bool at_the_end) {
  const int64_t begin = now_ns();
  uint64_t open[3] = {};
  Queue* const queues[3] = {&transfer, &graphics, &presenter};
  for (int i = 0; i < 3; ++i) open[i] = queues[i]->handle ? queues[i]->let_go() : 0;
  // `passed` says yes for a lost device, so the card is asked itself.
  const auto stands = [&] {
    bool any = false;
    for (int i = 0; i < 3; ++i) {
      uint64_t value = 0;
      if (open[i] && fn.vkGetSemaphoreCounterValue(handle, queues[i]->semaphore_, &value) == VK_SUCCESS && value >= open[i])
        open[i] = 0;
      any = any || open[i];
    }
    return any;
  };
  bool still = stands();
  while (still && now_ns() - begin < std::chrono::nanoseconds(kStands).count()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    still = stands();
  }
  ending_until_ = 0;
  const double took = double(now_ns() - begin) / 1e6;
  const int level = at_the_end && !still ? 1 : 2;
  if (still) log(level, "the card stood, and it stands still, %.0f ms after all that it waits for was told far ahead", took);
  else log(level, "the card stood, and came to its end %.1f ms after all that it waits for was told far ahead", took);
}

void Device::look_for_stops() {
  if (!handle || lost()) return;
  const InDriver in(*this, "a question to the card");
  // The queue for presents waits for the one that draws, so it has nothing to tell while that one stands.
  for (Queue* q : {&transfer, &graphics, &presenter})
    if (q->handle && q->timeline && q->handed_.load() > q->done_.load() && (q != &presenter || !graphics.stands_.load()))
      q->look_for_stop();
}

bool Device::poke_the_others(const Queue& stands) {
  bool poked = false;
  for (Queue* q : {&transfer, &graphics, &presenter})
    if (q != &stands && q->empty_submit()) poked = true;
  return poked;
}

bool Device::poke_memory() {
  VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  info.allocationSize = VkDeviceSize(1) << 20;
  while (info.memoryTypeIndex < memory.memoryTypeCount &&
         !(memory.memoryTypes[info.memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
    ++info.memoryTypeIndex;
  VkDeviceMemory made = VK_NULL_HANDLE;
  if (info.memoryTypeIndex == memory.memoryTypeCount ||
      fn.vkAllocateMemory(handle, &info, nullptr, &made) != VK_SUCCESS)
    return false;
  fn.vkFreeMemory(handle, made, nullptr);
  return true;
}

bool Device::stands() const {
  const Watch* const watch = watch_.get();
  return stuck() || (watch && watch->stands());
}

void Device::end_of_program() {
  if (!handle) return;
  if (lost()) {  // whoever found it lets the card go, and the hands may stand
    while (ending()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return;
  }
  // The driver may not come back from a question, and the program must end then too.
  if (!watch_) return end_on_hands();
  if (watch_->run([this] { end_on_hands(); }, kStandsLong + 3 * kStands)) return;
  log(1, "the card stood when the program ended, and the driver did not come back from a question about it");
  mark_stuck(nullptr);
}

void Device::end_on_hands() {
  if (lost()) return;
  const int64_t begin = now_ns();
  int64_t moved = begin;
  Queue* const queues[2] = {&transfer, &graphics};
  uint64_t last[2] = {}, done[2] = {};
  bool known[2] = {};
  int stands = -1;
  for (;;) {
    stands = -1;
    for (int i = 0; i < 2; ++i) {
      if (!queues[i]->handle || !queues[i]->timeline) continue;
      if (!known[i]) last[i] = queues[i]->handed_.load(), known[i] = true;
      uint64_t value = 0;
      if (fn.vkGetSemaphoreCounterValue(handle, queues[i]->semaphore_, &value) != VK_SUCCESS) return;
      if (value > done[i]) done[i] = value, moved = now_ns();
      if (!known[i] || value < last[i]) stands = i;
    }
    if (stands < 0) return;
    const int64_t now = now_ns();
    if (now - moved >= std::chrono::nanoseconds(kStands).count()) break;
    if (now - begin >= std::chrono::nanoseconds(kStandsLong).count()) {
      log(0, "the program ended before the card was done with its last frames, %llu of %llu", (unsigned long long)done[stands],
          (unsigned long long)last[stands]);
      return mark_stuck(nullptr);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  log(1, "the card stood when the program ended");
  tell_stop(1, done[stands] + 1, double(now_ns() - moved) / 1e9, stands ? "graphics" : "transfer");
  mark_stuck(nullptr);
}

VkSampler Device::fallback_sampler(const char* who) {
  if (!handle) return VK_NULL_HANDLE;
  if (fallback_uses_.fetch_add(1, std::memory_order_relaxed) < 16) {
    log(1, "a combined image sampler with no sampler of its own (%s): the fallback sampler is used",
        who ? who : "unnamed");
  }
  std::lock_guard<std::mutex> hold(fallback_lock_);
  if (fallback_) return fallback_;
  // DiligentCore patch 0012's: linear in every filter and between levels, clamped to the edge, every level.
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = VK_FILTER_LINEAR;
  info.minFilter = VK_FILTER_LINEAR;
  info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  info.maxLod = VK_LOD_CLAMP_NONE;
  info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  if (note(fn.vkCreateSampler(handle, &info, nullptr, &fallback_), "vkCreateSampler") != VK_SUCCESS) {
    fallback_ = VK_NULL_HANDLE;
    return VK_NULL_HANDLE;
  }
  name(VK_OBJECT_TYPE_SAMPLER, uint64_t(fallback_), "fallback sampler");
  return fallback_;
}

std::shared_ptr<MemoryAsker> Device::asker() const {
  std::lock_guard<std::mutex> hold(asker_lock_);
  if (!asker_) {
    asker_ = std::make_shared<MemoryAsker>();
    asker_->physical = physical;
    asker_->get = features.memory_budget ? fn.vkGetPhysicalDeviceMemoryProperties2 : nullptr;
    asker_->memory = memory;
    asker_->limit = budget_;
  }
  return asker_;
}

CardMemory Device::card_memory() const { return physical ? asker()->question() : CardMemory(); }

uint64_t Device::ask_memory() const { return physical ? asker()->ask() : 0; }

bool Device::memory_said(uint64_t question, CardMemory& out) const {
  if (!physical) return false;
  const std::shared_ptr<MemoryAsker> a = asker();
  std::lock_guard<std::mutex> hold(a->lock);
  if (a->answered < question) return false;
  out = a->known;
  return true;
}

CardMemory Device::known_memory() const {
  CardMemory out;
  memory_said(0, out);
  return out;
}

void Device::name(VkObjectType type, uint64_t object, const char* text) const {
  if (pool && type == VK_OBJECT_TYPE_PIPELINE) pool->named(reinterpret_cast<VkPipeline>(object), text);
  if (!instance || !instance->debug_utils || !fn.vkSetDebugUtilsObjectNameEXT || !object) return;
  VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
  info.objectType = type;
  info.objectHandle = object;
  info.pObjectName = text;
  fn.vkSetDebugUtilsObjectNameEXT(handle, &info);
}

}  // namespace bf::render::backend
