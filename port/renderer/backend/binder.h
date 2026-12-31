// Memory for the parts of a sparse buffer, for which the processor waits and no submit does (DeviceConfig::bind_wait).
//
// On 25 December 2026 the picture stood for good twice, with NVIDIA's driver 621.47: a submit waited on the card for
// something that never came. A bind that never comes gives exactly that (docs/r2d/temporal.md, "Our game stood for good in a
// storm, once"). A submit that waits on the card for a bind can be helped by nobody, and every later one stands behind it.
//
// So the binds go to a queue that does nothing else, as soon as they are asked for, and the thread that hands over the next
// submit waits for them first. A bind that does not come is made once more on another such queue: the same memory for the
// same part, so it does not matter should the first one come after all. When none of them comes the submit goes without,
// which Vulkan allows: what has no memory reads as zeros. Whoever asked for the part is told (`lost`), and writes it again.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "vk.h"

namespace bf::render::backend {

class Device;

class Binder {
 public:
  using Part = std::pair<VkBuffer, VkSparseMemoryBind>;

  // A queue for binds alone. `used`: so many of each family have work of their own already. None where the card has none to
  // spare: then the binder stays off, and the submit waits on the card as without it. (On the queue that draws a bind comes
  // behind everything that the card has to draw: 18 to 37 ms with some ms of work before it.)
  struct Place {
    uint32_t family = 0, index = 0;
  };
  static std::vector<Place> places(const std::vector<VkQueueFamilyProperties>& families, const std::vector<uint32_t>& used);
  void start(Device& device, const std::vector<Place>& places);
  void stop();  // before the device's queues go
  bool on() const { return !ways_.empty(); }

  // As Queue::bind. `give` hands what was asked for to the driver, `settle` waits until it is there. From any thread.
  void ask(VkBuffer buffer, const VkSparseMemoryBind& part);
  void give();
  void settle();
  // The parts that have no memory after all, or are not known to have it. What was written there since `ask` is gone. To
  // be asked for again, with the same memory: the bind that did not come may come at any time.
  bool lost(std::vector<Part>& out);
  // Nobody binds for as long as that is held, and nothing is on its way: for vkDeviceWaitIdle, which needs every queue. `stands`:
  // but for a bind that did not come. To wait for that one could take for ever.
  std::unique_lock<std::mutex> hold(bool& stands);
  // Before the memory of the parts goes back, once nothing is drawn any more. Should a bind still stand, this device gives no
  // memory and no buffer back from then on: the bind may come at any time, and whoever got that memory would lose it to the
  // part. Until then nobody gets it: a part keeps its memory for as long as the sparse buffer lives.
  void leave();

  struct Stats {
    uint64_t binds = 0, parts = 0;  // times that somebody waited, and for so many parts
    uint64_t again = 0, lost = 0;   // binds made once more, and parts without memory
    double waited_ms = 0.0, longest_ms = 0.0;
  };
  Stats stats() const;

 private:
  struct Way {
    VkQueue queue = VK_NULL_HANDLE;
    Place place;
    VkSemaphore done = VK_NULL_HANDLE;
    uint64_t value = 0;  // of the last bind
    uint64_t all = 0;    // with this one every part of parts_ is bound; 0: this way was not asked for all of them
  };
  bool bind_locked(Way& way, size_t first);
  void give_locked();
  void settle_locked();
  Way* there_locked(uint64_t timeout_ns);
  uint64_t value_of(const Way& way) const;

  Device* device_ = nullptr;
  mutable std::mutex lock_;
  std::vector<Way> ways_;  // the best first
  size_t way_ = 0;         // the one that is asked
  std::vector<Part> parts_;  // asked for since the last `settle`
  size_t given_ = 0;         // so many of them are with the driver
  int64_t given_at_ = 0;     // the first of them
  std::atomic<bool> open_{false};
  std::vector<Part> lost_;
  std::atomic<bool> any_lost_{false};
  bool dead_ = false;         // the last bind came on no way: the next ones get little time, and one try in a second
  int64_t next_try_ = 0;
  Stats stats_;
  std::vector<float> took_;  // ms, for the line at the end
};

}  // namespace bf::render::backend
