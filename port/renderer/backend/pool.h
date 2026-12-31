// The pipelines of the program's own effects, made before the thread that draws needs them.
//
// An effect makes its pipelines where it is first used, on the thread that draws. A driver that has not seen them
// compiles 10 to 900 ms for each, and the picture stands meanwhile (docs/r2d/platform.md, "The effects' pipelines").
// The pool lies over the device's table of functions, so an effect stays as it is, and
//
//   - rehearses: the code that makes its pipelines runs once on a worker, long before the first frame that needs them
//     (Ahead, below). Its create calls make nothing there. Each one is written down (recipe.h), and the workers make them
//     afterwards;
//   - finds them: a create call gets the pipeline that is there. One that a worker has in hand is waited for. One that
//     nobody has begun is made on the spot, as without a pool, and the log names it.
//
// A pipeline stays until the device goes. An effect that is made again, for another size or a setting that was there
// before, has its pipelines at once. The samplers, layouts and render passes stay too, one for each content: only so
// do two pipelines of the same content fit the same descriptor sets. A sampler that nobody has and no layout names goes
// when the driver has no room for another one.
//
// Any thread may call any of it.
#pragma once

#include "vk.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bf::render::backend {

class Device;

class Pool {
 public:
  // Puts its own functions over those in `fn`.
  Pool(VkDevice device, Functions& fn);
  // Gives everything back to the driver. The GPU is done with it, and no worker is in work().
  ~Pool();
  Pool(const Pool&) = delete;
  Pool& operator=(const Pool&) = delete;
  // The functions under the pool, for whoever keeps its pipelines itself (draw/src/pipelines.h).
  const Functions& below() const;

  // ---- the workers' side (draw/src/pipelines.h)
  struct Workers {
    std::function<void()> wake;       // there is work: somebody has to call work()
    std::function<void(bool)> hurry;  // the thread that draws waits for one of them, or no longer
  };
  void set_workers(Workers workers);
  void end_workers();  // from now on nobody calls work(): what is not made yet is made where it is asked for
  // When its turn is (draw/src/pipelines.h has the order of all).
  enum class Turn : uint8_t {
    kFirst,  // before the game's own: the pictures that are drawn now ask for it
    kNext,   // behind what the menu and the next map are drawn with: a match asks for it
    kBehind  // whenever there is time: a change of the weather or of a setting asks for it
  };
  static constexpr size_t kTurns = 3;
  uint32_t left(Turn turn) const { return work_[size_t(turn)].load(std::memory_order_acquire); }
  bool has_work(Turn turn) const { return left(turn) != 0; }
  // Plays one rehearsal or makes one pipeline of that turn, with the driver's results of earlier runs in `cache`. False
  // when there was nothing to do.
  bool work(Turn turn, VkPipelineCache cache = VK_NULL_HANDLE);
  // Whether a rehearsal or a pipeline of one is still to be made, or in a worker's hands. For tests.
  bool busy() const;

  // ---- the effects' side
  struct Entry;  // one pipeline, for whoever waits for it
  class Rehearsal {
   public:
    // Whether every pipeline that it asked for is there (or cannot be made: the effect finds that out itself).
    bool ready() const;

   private:
    friend class Pool;
    std::string what_;
    Turn turn_ = Turn::kFirst;
    std::atomic<bool> played_{false};
    std::vector<Entry*> asked_;
  };
  // Has a worker run `make`, which makes an effect's objects as the effect does and gives them back. It may touch
  // nothing that another thread has in use. `what` names the pipelines in the log. Without workers: nothing, and ready.
  std::shared_ptr<const Rehearsal> rehearse(std::string what, std::function<void()> make, Turn turn = Turn::kFirst);
  // Takes back a rehearsal that no worker has begun, or waits for its end: from then on `make` is not called any more.
  // What it asked for is made all the same.
  void end(const Rehearsal& rehearsal);
  // Whether this thread plays a rehearsal. What it makes meanwhile never comes to the GPU, so it need not wait for that.
  static bool rehearsing();

  // What a pipeline is called in the log (Device::name).
  void named(VkPipeline pipeline, const char* name);

  // ---- the thread that draws
  // Once a frame, on that thread. What it makes itself from the first call on is counted, and the log gets a line when
  // it made a pipeline or waited for one since the last call.
  void tell(uint64_t frame);

  struct Stats {
    uint32_t kept = 0, rehearsals = 0, by_workers = 0, failed = 0;
    uint32_t compiled = 0;  // of those of the workers: the driver had not made them before, to judge by the time
    uint32_t found = 0, here = 0, waited = 0;  // by the thread that draws: ready, made there, waited for
    double worker_ms = 0.0, here_ms = 0.0, waited_ms = 0.0;
  };
  Stats stats() const;
  // A line in the log for each pipeline: what it cost, and the first frame that asked for it.
  void list() const;

 private:
  friend struct PoolFunctions;
  struct Kept;
  const std::unique_ptr<Kept> kept_;
  std::atomic<uint32_t> work_[kTurns] = {};  // for each turn: the rehearsals and pipelines in its queues
};

// The pipelines of one effect with the settings that it has now. An effect asks in every frame until they are there, and
// goes on without them meanwhile, or as it was before a change of its settings.
class Ahead {
 public:
  // Whether the pipelines of `what` are there. `what` names the effect and the settings that choose its pipelines. The
  // first call with another one begins its rehearsal (Pool::rehearse). Always true on a device without a pool.
  bool ready(const Device& device, const std::string& what, std::function<void()> make,
             Pool::Turn turn = Pool::Turn::kFirst);

 private:
  std::string what_;
  std::shared_ptr<const Pool::Rehearsal> rehearsal_;
};

}  // namespace bf::render::backend
