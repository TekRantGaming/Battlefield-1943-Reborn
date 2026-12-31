// Memory for the parts of a sparse buffer. binder.h says why the processor waits for it.
#include "binder.h"
#include "later.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <string>

#include "backend.h"
#include "watch.h"

namespace bf::render::backend {
namespace {

// A bind takes 0.2 to 1 ms, and some 20 ms beside other games. Nothing is lost by a second try. The card can stand for 2 s when
// games fill it, and then every queue does: while the queue that draws has work that is not done, more patience is no loss.
constexpr int64_t kTry = 100'000'000, kAll = 1'000'000'000, kAllStand = 3'000'000'000;
constexpr int64_t kShort = 20'000'000, kPause = 1'000'000'000;  // once no queue answered
constexpr uint64_t kNothing = 100'000'000;                      // for a bind of nothing

int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The parts in MB of their buffer, for the log: "200 to 208, 512 to 514".
std::string where(std::vector<Binder::Part> parts) {
  std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.second.resourceOffset < b.second.resourceOffset; });
  std::string text;
  for (size_t i = 0; i < parts.size() && text.size() < 200; ++i) {
    const VkDeviceSize begin = parts[i].second.resourceOffset;
    while (i + 1 < parts.size() && parts[i].second.resourceOffset + parts[i].second.size == parts[i + 1].second.resourceOffset) ++i;
    text += (text.empty() ? "" : ", ") + std::to_string(begin >> 20) + " to " +
            std::to_string((parts[i].second.resourceOffset + parts[i].second.size) >> 20);
  }
  return text;
}

VKAPI_ATTR void VKAPI_CALL keep_memory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL keep_buffer(VkDevice, VkBuffer, const VkAllocationCallbacks*) {}

}  // namespace

std::vector<Binder::Place> Binder::places(const std::vector<VkQueueFamilyProperties>& families, const std::vector<uint32_t>& used) {
  constexpr VkQueueFlags kKnown = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT | VK_QUEUE_SPARSE_BINDING_BIT |
                                  VK_QUEUE_PROTECTED_BIT;  // the others are for videos and the like
  std::vector<Place> out;
  // Two of different kinds where that can be, and one of the kind that draws only where there is no other.
  for (uint32_t more = 0; more < 2; ++more) {
    for (const VkQueueFlags kind : {VkQueueFlags(0), VkQueueFlags(VK_QUEUE_COMPUTE_BIT), VkQueueFlags(VK_QUEUE_GRAPHICS_BIT)}) {
      for (uint32_t f = 0; f < families.size() && out.size() < 2; ++f) {
        const VkQueueFlags flags = families[f].queueFlags;
        const VkQueueFlags is = flags & VK_QUEUE_GRAPHICS_BIT ? VK_QUEUE_GRAPHICS_BIT : flags & VK_QUEUE_COMPUTE_BIT;
        if (is != kind || !(flags & VK_QUEUE_SPARSE_BINDING_BIT) || (flags & ~kKnown)) continue;
        if (used[f] + more < families[f].queueCount) out.push_back({f, used[f] + more});
      }
    }
  }
  return out;
}

void Binder::start(Device& device, const std::vector<Place>& places) {
  stop();
  device_ = &device;
  if (!device.features.sparse_buffers) return;
  for (const Place& place : places) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    Way way;
    way.place = place;
    device.fn.vkGetDeviceQueue(device.handle, place.family, place.index, &way.queue);
    if (way.queue && device.fn.vkCreateSemaphore(device.handle, &info, nullptr, &way.done) == VK_SUCCESS) ways_.push_back(way);
  }
}

void Binder::stop() {
  if (!device_) return;
  if (!took_.empty()) {
    std::sort(took_.begin(), took_.end());
    log(0, "memory for the card: %llu binds of %llu parts, the processor waited %.2f ms for one in the middle, %.2f for 95%% of "
           "them, %.2f at the most; %llu made once more, %llu parts lost",
        (unsigned long long)stats_.binds, (unsigned long long)stats_.parts, double(took_[took_.size() / 2]),
        double(took_[took_.size() * 95 / 100]), stats_.longest_ms, (unsigned long long)stats_.again,
        (unsigned long long)stats_.lost);
  }
  for (const Way& way : ways_)
    if (!device_->stuck() && value_of(way) >= way.value) device_->fn.vkDestroySemaphore(device_->handle, way.done, nullptr);
  ways_.clear();
  parts_.clear();
  lost_.clear();
  took_.clear();
  way_ = given_ = 0;
  open_ = any_lost_ = false;
  dead_ = false;
  next_try_ = 0;
  stats_ = Stats();
  device_ = nullptr;
}

void Binder::ask(VkBuffer buffer, const VkSparseMemoryBind& part) {
  const std::lock_guard<std::mutex> hold(lock_);
  parts_.push_back({buffer, part});
  open_.store(true, std::memory_order_release);
}

void Binder::give() {
  if (!open_.load(std::memory_order_acquire)) return;
  const std::lock_guard<std::mutex> hold(lock_);
  give_locked();
}

void Binder::give_locked() {
  if (given_ == parts_.size() || (dead_ && now_ns() < next_try_)) return;
  Way& way = ways_[way_];
  if (!given_) given_at_ = now_ns();
  // The value of the last of several binds says that all of them are done.
  const bool all = !given_ || way.all;
  way.all = bind_locked(way, given_) && all ? way.value : 0;
  given_ = parts_.size();
}

// The parts from `first` on, in one call. They wait for nothing: no command given to the card so far needs that memory.
bool Binder::bind_locked(Way& way, size_t first) {
  std::vector<Part> parts(parts_.begin() + ptrdiff_t(first), parts_.end());
  std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.first < b.first; });
  std::vector<VkSparseMemoryBind> binds;
  std::vector<VkSparseBufferMemoryBindInfo> buffers;
  binds.reserve(parts.size());
  for (const auto& [buffer, part] : parts) {
    if (buffers.empty() || buffers.back().buffer != buffer) buffers.push_back({buffer, 0, binds.data() + binds.size()});
    binds.push_back(part);
    ++buffers.back().bindCount;
  }
  const uint64_t value = way.value + 1;
  VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  values.signalSemaphoreValueCount = 1;
  values.pSignalSemaphoreValues = &value;
  VkBindSparseInfo info{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO, &values};
  info.bufferBindCount = uint32_t(buffers.size());
  info.pBufferBinds = buffers.data();
  info.signalSemaphoreCount = 1;
  info.pSignalSemaphores = &way.done;
  VkResult made;
  {
    const InDriver in(*device_, "vkQueueBindSparse");
    made = device_->note(device_->fn.vkQueueBindSparse(way.queue, 1, &info, VK_NULL_HANDLE), "vkQueueBindSparse");
  }
  if (made != VK_SUCCESS) {
    log(2, "vkQueueBindSparse failed for %zu parts on queue %u of family %u: %s", binds.size(), way.place.index, way.place.family,
        result_name(made));
    return false;
  }
  way.value = value;
  return true;
}

uint64_t Binder::value_of(const Way& way) const {
  uint64_t value = 0;
  return device_->fn.vkGetSemaphoreCounterValue(device_->handle, way.done, &value) == VK_SUCCESS ? value : 0;
}

// The way that has bound every part. Null when the time is over first.
Binder::Way* Binder::there_locked(uint64_t timeout_ns) {
  std::array<VkSemaphore, 2> semaphores{};
  std::array<uint64_t, 2> values{};
  VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
  info.flags = VK_SEMAPHORE_WAIT_ANY_BIT;
  info.pSemaphores = semaphores.data();
  info.pValues = values.data();
  for (const Way& way : ways_) {
    if (!way.all) continue;
    semaphores[info.semaphoreCount] = way.done;
    values[info.semaphoreCount++] = way.all;
  }
  if (!info.semaphoreCount) return nullptr;
  {
    const InDriver in(*device_, "vkWaitSemaphores", timeout_ns);
    device_->note(device_->fn.vkWaitSemaphores(device_->handle, &info, timeout_ns), "vkWaitSemaphores");
  }
  // The value itself decides, should the driver have woken nobody.
  for (Way& way : ways_)
    if (way.all && value_of(way) >= way.all) return &way;
  return nullptr;
}

void Binder::settle() {
  if (!open_.load(std::memory_order_acquire)) return;  // nearly every submit
  const std::lock_guard<std::mutex> hold(lock_);
  settle_locked();
}

void Binder::settle_locked() {
  if (parts_.empty()) return;
  const int64_t begin = now_ns();
  give_locked();
  const bool asked = given_ == parts_.size();
  // Once no queue answered, each try goes to all of them at once.
  for (size_t i = 0; asked && dead_ && i < ways_.size(); ++i)
    if (i != way_) ways_[i].all = bind_locked(ways_[i], 0) ? ways_[i].value : 0;
  Way* there = nullptr;
  for (size_t tries = 1; asked && !device_->lost();) {
    Queue& draws = device_->graphics;
    const int64_t patience = dead_ ? kShort : draws.passed(draws.mark()) ? kAll : kAllStand;
    const int64_t left = begin + patience - now_ns();
    there = there_locked(uint64_t(std::clamp<int64_t>(left, 0, kTry)));
    if (there || now_ns() - begin >= patience) break;
    if (tries == 2) {  // where there is one queue alone, twice the same: it may be only the word that got lost
      if (std::none_of(ways_.begin(), ways_.end(), [](const Way& way) { return way.all != 0; })) break;
      continue;
    }
    ++tries;
    const Place before = ways_[way_].place;
    way_ = (way_ + 1) % ways_.size();
    log(1, "the card stood %.0f ms: queue %u of family %u has not bound memory for it. Once more, on queue %u of family %u",
        double(now_ns() - begin) / 1e6, before.index, before.family, ways_[way_].place.index, ways_[way_].place.family);
    ways_[way_].all = bind_locked(ways_[way_], 0) ? ways_[way_].value : 0;
    ++stats_.again;
  }
  const double ms = double(now_ns() - begin) / 1e6;
  if (there) {
    way_ = size_t(there - ways_.data());
    if (dead_) log(1, "the driver binds memory for the card again");
    dead_ = false;
  } else if (!device_->lost()) {
    if (!dead_) log(2, "the card stood %.0f ms: no queue has bound %zu parts of memory for it, and the picture goes on without them (MB %s)", ms, parts_.size(),
                     where(parts_).c_str());
    dead_ = true;
    if (asked) next_try_ = now_ns() + kPause;
    way_ = (way_ + 1) % ways_.size();
    stats_.lost += parts_.size();
    lost_.insert(lost_.end(), parts_.begin(), parts_.end());
    any_lost_.store(true, std::memory_order_release);
  }
  ++stats_.binds;
  // Some 12 in a match, and more while a map is loaded. They say whether one was near when something stood.
  if (there)
    log(0, "memory: bind %llu, %zu parts, asked for %.2f ms before a submit, which waited %.2f ms; MB %s", (unsigned long long)stats_.binds,
        parts_.size(), double(begin - given_at_) / 1e6, ms, where(parts_).c_str());
  stats_.parts += parts_.size();
  stats_.waited_ms += ms;
  stats_.longest_ms = std::max(stats_.longest_ms, ms);
  if (took_.size() < 65536) took_.push_back(float(ms));
  parts_.clear();
  given_ = 0;
  for (Way& way : ways_) way.all = 0;
  open_.store(false, std::memory_order_release);
}

bool Binder::lost(std::vector<Part>& out) {
  out.clear();
  if (!any_lost_.load(std::memory_order_acquire)) return false;
  const std::lock_guard<std::mutex> hold(lock_);
  out.swap(lost_);
  any_lost_.store(false, std::memory_order_release);
  return !out.empty();
}

std::unique_lock<std::mutex> Binder::hold(bool& stands) {
  std::unique_lock<std::mutex> held(lock_);
  settle_locked();
  stands = false;
  for (Way& way : ways_) {
    if (value_of(way) >= way.value) continue;
    // A bind of nothing behind it: when that one comes, only the word of the bind before it got lost.
    way.all = bind_locked(way, parts_.size()) ? way.value : 0;
    stands = !there_locked(kNothing) || stands;
    way.all = 0;
  }
  return held;
}

void Binder::leave() {
  bool stands = false;
  if (on()) hold(stands).unlock();
  if (!stands) return;
  keep_the_rest(device_->handle);
  device_->fn.vkFreeMemory = keep_memory;
  device_->fn.vkDestroyBuffer = keep_buffer;
}

Binder::Stats Binder::stats() const {
  const std::lock_guard<std::mutex> hold(lock_);
  return stats_;
}

}  // namespace bf::render::backend
