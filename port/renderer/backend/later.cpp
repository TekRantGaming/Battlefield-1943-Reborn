#include "later.h"

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include "../../platform/core/thread_name.h"

namespace bf::render::backend {
namespace {

// One of the four.
struct Old {
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipelineCache cache = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
};

// A thread that gives back what was put to it, in that order.
struct Giver {
  const char* const name;
  std::mutex lock;
  std::condition_variable wake, all_given;
  std::vector<Old> old;
  bool gives = false;  // what it took out of `old` is on its way
  bool ends = false;
  std::thread thread;  // from the first one on
};

// Of one device.
struct Later {
  Functions driver;  // the four, each once it was replaced
  Giver pipelines{"BF Late destroy"}, memory{"BF Late free"};
  std::atomic<bool> keeps{false};  // keep_the_rest

  // To the driver, here and now.
  void give(VkDevice device, const Old& one, const VkAllocationCallbacks* callbacks) {
    if (keeps.load()) return;
    if (one.pipeline != VK_NULL_HANDLE) driver.vkDestroyPipeline(device, one.pipeline, callbacks);
    if (one.layout != VK_NULL_HANDLE) driver.vkDestroyPipelineLayout(device, one.layout, callbacks);
    if (one.cache != VK_NULL_HANDLE) driver.vkDestroyPipelineCache(device, one.cache, callbacks);
    if (one.memory != VK_NULL_HANDLE) driver.vkFreeMemory(device, one.memory, callbacks);
  }

  void run(VkDevice device, Giver& giver) {
    name_this_thread(giver.name);
    std::vector<Old> now;
    std::unique_lock<std::mutex> hold(giver.lock);
    for (;;) {
      giver.wake.wait(hold, [&] { return giver.ends || !giver.old.empty(); });
      if (giver.old.empty()) return;
      now.swap(giver.old);
      giver.gives = true;
      hold.unlock();
      for (const Old& one : now) give(device, one, nullptr);
      now.clear();
      hold.lock();
      giver.gives = false;
      if (giver.old.empty()) giver.all_given.notify_all();
    }
  }

  void put(VkDevice device, Giver& giver, const Old& one, const VkAllocationCallbacks* callbacks) {
    if (!callbacks) {
      std::lock_guard<std::mutex> hold(giver.lock);
      try {
        if (!giver.thread.joinable()) giver.thread = std::thread([this, device, &giver] { run(device, giver); });
        giver.old.push_back(one);
        giver.wake.notify_one();
        return;
      } catch (const std::system_error&) {
        // No thread to be had: here and now.
      }
    }
    give(device, one, callbacks);
  }

  static void end(Giver& giver) {
    {
      std::lock_guard<std::mutex> hold(giver.lock);
      giver.ends = true;
    }
    giver.wake.notify_one();
    if (giver.thread.joinable()) giver.thread.join();
  }
};

// Never destroyed: the program may end with a device that nobody gave back, and its threads still wait then.
struct All {
  std::mutex lock;
  std::map<VkDevice, Later*> devices;
};
All& all() {
  static All* const made = new All;
  return *made;
}

Later* later_of(VkDevice device) {
  std::lock_guard<std::mutex> hold(all().lock);
  const auto at = all().devices.find(device);
  return at == all().devices.end() ? nullptr : at->second;
}
Later& make_later(VkDevice device) {
  std::lock_guard<std::mutex> hold(all().lock);
  Later*& later = all().devices[device];
  if (!later) later = new Later;
  return *later;
}

void VKAPI_CALL destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* callbacks) {
  Later* const later = pipeline != VK_NULL_HANDLE ? later_of(device) : nullptr;
  if (later) later->put(device, later->pipelines, {.pipeline = pipeline}, callbacks);
}
void VKAPI_CALL destroy_layout(VkDevice device, VkPipelineLayout layout, const VkAllocationCallbacks* callbacks) {
  Later* const later = layout != VK_NULL_HANDLE ? later_of(device) : nullptr;
  if (later) later->put(device, later->pipelines, {.layout = layout}, callbacks);
}
void VKAPI_CALL destroy_cache(VkDevice device, VkPipelineCache cache, const VkAllocationCallbacks* callbacks) {
  Later* const later = cache != VK_NULL_HANDLE ? later_of(device) : nullptr;
  if (later) later->put(device, later->pipelines, {.cache = cache}, callbacks);
}
void VKAPI_CALL free_memory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
  Later* const later = memory != VK_NULL_HANDLE ? later_of(device) : nullptr;
  if (later) later->put(device, later->memory, {.memory = memory}, callbacks);
}

}  // namespace

void destroy_pipelines_later(VkDevice device, Functions& fn) {
  Later& later = make_later(device);
  later.driver.vkDestroyPipeline = fn.vkDestroyPipeline;
  later.driver.vkDestroyPipelineLayout = fn.vkDestroyPipelineLayout;
  later.driver.vkDestroyPipelineCache = fn.vkDestroyPipelineCache;
  fn.vkDestroyPipeline = destroy_pipeline;
  fn.vkDestroyPipelineLayout = destroy_layout;
  fn.vkDestroyPipelineCache = destroy_cache;
}

void free_memory_later(VkDevice device, Functions& fn) {
  make_later(device).driver.vkFreeMemory = fn.vkFreeMemory;
  fn.vkFreeMemory = free_memory;
}

bool wait_for_freed_memory(VkDevice device) {
  Later* const later = later_of(device);
  if (!later) return false;
  Giver& giver = later->memory;
  std::unique_lock<std::mutex> hold(giver.lock);
  const auto done = [&] { return giver.old.empty() && !giver.gives; };
  if (done()) return false;
  giver.all_given.wait(hold, done);
  return true;
}

void keep_the_rest(VkDevice device) {
  if (Later* const later = later_of(device)) later->keeps.store(true);
}

void end_destroying(VkDevice device) {
  Later* later = nullptr;
  {
    std::lock_guard<std::mutex> hold(all().lock);
    const auto at = all().devices.find(device);
    if (at == all().devices.end()) return;
    later = at->second;
    all().devices.erase(at);
  }
  Later::end(later->pipelines);
  Later::end(later->memory);
  delete later;
}

}  // namespace bf::render::backend
