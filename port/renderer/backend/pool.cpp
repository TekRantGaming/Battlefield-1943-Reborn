#include "pool.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "backend.h"
#include "recipe.h"
#include "thread_cycles.h"

namespace bf::render::backend {

struct Pool::Entry {
  enum class State : uint8_t { kNew, kAsked, kMaking, kMade, kFailed };  // kAsked: in a queue of the workers
  std::atomic<State> state{State::kNew};                                 // changed under the pool's lock
  Turn turn = Turn::kFirst;                                              // the queue, the sooner one if it is in both
  const Words* recipe = nullptr;
  std::vector<Program> programs;  // of its stages, while a worker may have to make it
  std::string what;               // the rehearsal it is from and its last program
  std::string name;               // what the effect calls it
  VkPipeline pipeline = VK_NULL_HANDLE;
  uint64_t cycles = 0;       // of the thread that made it
  uint64_t first_frame = 0;  // that asked for it, 0: none has
};

namespace {

using Clock = std::chrono::steady_clock;
constexpr double kCompiledMs = 3.0;  // one that took the driver longer was not in its store
double ms_since(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }

struct WordsHash {
  size_t operator()(const Words& words) const { return size_t(program_hash(words.data(), words.size())); }
};
template <typename Value>
using ByWords = std::unordered_map<Words, Value, WordsHash>;

// What a create call of a rehearsal gives: a handle that is no pipeline, for the effect to keep and to give back.
char g_stand_in;
const VkPipeline kStandIn = reinterpret_cast<VkPipeline>(&g_stand_in);

thread_local Pool::Rehearsal* t_rehearsal = nullptr;

// For the log.
std::string name_of(const Pool::Entry* entry) {
  if (!entry) return "one that the pool does not keep";
  return entry->name.empty() ? entry->what : entry->name;
}

uint32_t stages_of(const VkGraphicsPipelineCreateInfo& info, const VkPipelineShaderStageCreateInfo** stages) {
  *stages = info.pStages;
  return info.stageCount;
}
uint32_t stages_of(const VkComputePipelineCreateInfo& info, const VkPipelineShaderStageCreateInfo** stages) {
  *stages = &info.stage;
  return 1;
}

}  // namespace

// The driver is called without the lock: some of its calls wait for a lock of its own while it writes its results to
// the disk, and the thread that draws must not wait with them.
struct Pool::Kept {
  Kept(Pool& owner, VkDevice of, const Functions& under) : pool(owner), device(of), fn(under) {}

  Pool& pool;
  const VkDevice device;
  const Functions fn;
  mutable std::mutex lock;  // guards what is below
  std::condition_variable made;
  KnownHandles known;
  ByWords<VkSampler> samplers;
  std::unordered_map<uint64_t, uint32_t> holders;  // of each sampler: who has it, and kNamed if a set layout names it
  static constexpr uint32_t kNamed = 1u << 31;     // the layouts stay, so such a sampler stays too
  ByWords<VkDescriptorSetLayout> sets;
  ByWords<VkPipelineLayout> layouts;
  ByWords<VkRenderPass> passes;
  ByWords<Entry> entries;
  std::unordered_map<uint64_t, Entry*> pipelines;  // by their handles
  struct Queue {
    std::deque<std::pair<std::shared_ptr<Rehearsal>, std::function<void()>>> plays;
    std::deque<Entry*> asked;  // one that is no longer kAsked is passed over
  };
  Queue queues[kTurns];
  uint32_t playing = 0;  // rehearsals in the workers' hands
  std::optional<Workers> workers;
  std::thread::id drawer;
  uint64_t frame = 1;  // of the picture that is drawn now
  // Of the thread that draws, for the log: what it made since the last line, and its waits.
  struct Here {
    const Entry* entry;  // null: not one that the pool keeps
    double ms;
  };
  std::vector<Here> line;
  uint32_t line_waited = 0;
  double line_waited_ms = 0.0;
  Stats stats;

  // The object of this content: the one that is there, or a new one.
  template <typename Info, typename Handle, typename Create, typename Destroy>
  VkResult share(const Info& info, const VkAllocationCallbacks* callbacks, Handle* out, ByWords<Handle>& all,
                 std::unordered_set<uint64_t>& handles, Create create, Destroy destroy) {
    Words words;
    bool can = !callbacks;
    if (can) {
      std::lock_guard<std::mutex> hold(lock);
      can = write_recipe(info, known, words);
      if (const auto at = can ? all.find(words) : all.end(); at != all.end()) {
        *out = at->second;
        hold_sampler(*out);
        return VK_SUCCESS;
      }
    }
    const VkResult result = create(device, &info, callbacks, out);
    if (!can || result != VK_SUCCESS) return result;
    Handle twice = VK_NULL_HANDLE;
    {
      std::lock_guard<std::mutex> hold(lock);
      const auto [at, fresh] = all.try_emplace(std::move(words), *out);
      if (!fresh) twice = std::exchange(*out, at->second);  // another thread made the same meanwhile
      handles.insert(handle_number(*out));
      hold_sampler(*out);
    }
    if (twice) destroy(device, twice, nullptr);
    return VK_SUCCESS;
  }

  // One that is kept stays.
  template <typename Handle, typename Handles, typename Destroy>
  void give_back(Handle handle, const VkAllocationCallbacks* callbacks, const Handles& handles, Destroy destroy) {
    {
      std::lock_guard<std::mutex> hold(lock);
      if (handles.count(handle_number(handle))) {
        let_sampler_go(handle);
        return;
      }
    }
    destroy(device, handle, callbacks);
  }

  // A driver allows so many samplers at once, NVIDIA's 4,000. When it says no, those go that nobody has. False: there
  // was none.
  bool free_samplers() {
    std::vector<VkSampler> gone;
    {
      std::lock_guard<std::mutex> hold(lock);
      for (auto at = samplers.begin(); at != samplers.end();) {
        const auto held = holders.find(handle_number(at->second));
        if (held->second) {
          ++at;
          continue;
        }
        known.samplers.erase(held->first);
        holders.erase(held);
        gone.push_back(at->second);
        at = samplers.erase(at);
      }
    }
    for (const VkSampler sampler : gone) fn.vkDestroySampler(device, sampler, nullptr);
    return !gone.empty();
  }

  template <typename Info, typename Create>
  VkResult pipelines_of(VkPipelineCache cache, uint32_t count, const Info* infos, const VkAllocationCallbacks* callbacks,
                        VkPipeline* out, Create create) {
    if (t_rehearsal) {
      for (uint32_t i = 0; i < count; ++i) note(infos[i]);
      std::fill_n(out, count, kStandIn);
      return VK_SUCCESS;
    }
    if (count == 1 && !callbacks) return pipeline(*infos, cache, out, create);
    const Clock::time_point from = Clock::now();
    const VkResult result = create(device, cache, count, infos, callbacks, out);
    std::lock_guard<std::mutex> hold(lock);
    count_here(nullptr, ms_since(from));
    return result;
  }

  template <typename Info, typename Create>
  VkResult pipeline(const Info& info, VkPipelineCache cache, VkPipeline* out, Create create) {
    std::unique_lock<std::mutex> hold(lock);
    Entry* const entry = find(info);
    if (entry && entry->state == Entry::State::kMaking) wait(hold, *entry);
    if (entry && entry->state == Entry::State::kMade) {
      *out = entry->pipeline;
      if (std::this_thread::get_id() == drawer) {
        ++stats.found;
        if (!entry->first_frame) entry->first_frame = frame;
      }
      return VK_SUCCESS;
    }
    // Nobody has begun it. (Or it failed, and the caller sees what the driver says now.)
    if (entry) entry->state = Entry::State::kMaking;
    hold.unlock();
    const Clock::time_point from = Clock::now();
    const uint64_t cycles = thread_cycles();
    const VkResult result = create(device, cache, 1, &info, nullptr, out);
    const double ms = ms_since(from);
    const uint64_t spent = thread_cycles() - cycles;
    hold.lock();
    count_here(entry, ms);
    if (!entry) return result;
    entry->cycles = spent, entry->first_frame = frame;
    finish(*entry, result, *out);
    hold.unlock();
    made.notify_all();
    return result;
  }

  // A rehearsal's: for the workers, unless it is there already.
  template <typename Info>
  void note(const Info& info) {
    std::function<void()> wake;
    {
      std::lock_guard<std::mutex> hold(lock);
      Entry* const entry = find(info);
      if (!entry) return;
      t_rehearsal->asked_.push_back(entry);
      const Turn turn = t_rehearsal->turn_;
      const bool sooner = entry->state == Entry::State::kAsked && turn < entry->turn;
      if (!workers || (entry->state != Entry::State::kNew && !sooner)) return;
      if (!sooner) {
        const VkPipelineShaderStageCreateInfo* stages = nullptr;
        const uint32_t count = stages_of(info, &stages);
        for (uint32_t s = 0; s < count; ++s) entry->programs.push_back(known.modules.at(handle_number(stages[s].module)));
      }
      entry->state = Entry::State::kAsked;
      entry->turn = turn;
      queues[size_t(turn)].asked.push_back(entry);
      pool.work_[size_t(turn)].fetch_add(1, std::memory_order_release);
      wake = workers->wake;
    }
    wake();
  }

  // ---- under the lock
  template <typename Handle>
  void hold_sampler(Handle handle) {
    if constexpr (std::is_same_v<Handle, VkSampler>) ++holders[handle_number(handle)];
  }
  template <typename Handle>
  void let_sampler_go(Handle handle) {
    if constexpr (std::is_same_v<Handle, VkSampler>)
      if (uint32_t& held = holders[handle_number(handle)]; held & ~kNamed) --held;
  }

  // The entry of a pipeline, new when there is none. Null for a call that cannot be written down.
  template <typename Info>
  Entry* find(const Info& info) {
    Words words;
    if (!write_recipe(info, known, words)) return nullptr;
    const auto [at, fresh] = entries.try_emplace(std::move(words));
    Entry& entry = at->second;
    if (!fresh) return &entry;
    entry.recipe = &at->first;
    if (t_rehearsal) entry.what = t_rehearsal->what_ + " ";
    // Its last program says which one it is. (The one before it may be the same for all: a triangle over the picture.)
    const VkPipelineShaderStageCreateInfo* stages = nullptr;
    const uint32_t count = stages_of(info, &stages);
    char hash[24];
    std::snprintf(hash, sizeof(hash), "%016llX",
                  (unsigned long long)known.modules.at(handle_number(stages[count - 1].module)).hash);
    entry.what += hash;
    return &entry;
  }

  void finish(Entry& entry, VkResult result, VkPipeline pipeline) {
    entry.programs = {};
    if (result == VK_SUCCESS) {
      entry.pipeline = pipeline;
      pipelines[handle_number(pipeline)] = &entry;
    } else {
      ++stats.failed;
    }
    entry.state = result == VK_SUCCESS ? Entry::State::kMade : Entry::State::kFailed;
  }

  void count_here(const Entry* entry, double ms) {
    if (std::this_thread::get_id() != drawer) return;
    ++stats.here, stats.here_ms += ms;
    line.push_back({entry, ms});
  }

  void wait(std::unique_lock<std::mutex>& hold, const Entry& entry) {
    const bool draws = std::this_thread::get_id() == drawer;
    const std::function<void(bool)> hurry = draws && workers ? workers->hurry : nullptr;
    const auto tell_workers = [&](bool on) {
      if (!hurry) return;
      hold.unlock();
      hurry(on);
      hold.lock();
    };
    const Clock::time_point from = Clock::now();
    tell_workers(true);
    made.wait(hold, [&] { return entry.state != Entry::State::kMaking; });
    const double ms = ms_since(from);
    if (draws) {
      ++stats.waited, stats.waited_ms += ms;
      ++line_waited, line_waited_ms += ms;
    }
    tell_workers(false);
  }
};

namespace {

// The pool of each device. Never destroyed: the program may end with a device that nobody gave back.
struct All {
  std::mutex lock;
  std::map<VkDevice, Pool*> devices;
};
All& all() {
  static All* const made = new All;
  return *made;
}

}  // namespace

// The functions that the pool puts into the table.
struct PoolFunctions {
  static Pool::Kept& of(VkDevice device) {
    std::lock_guard<std::mutex> hold(all().lock);
    return *all().devices.at(device)->kept_;
  }
  static VkResult VKAPI_CALL create_sampler(VkDevice device, const VkSamplerCreateInfo* info,
                                            const VkAllocationCallbacks* callbacks, VkSampler* out) {
    Pool::Kept& k = of(device);
    const auto make = [&] {
      return k.share(*info, callbacks, out, k.samplers, k.known.samplers, k.fn.vkCreateSampler, k.fn.vkDestroySampler);
    };
    const VkResult result = make();
    return result != VK_SUCCESS && k.free_samplers() ? make() : result;
  }
  static VkResult VKAPI_CALL create_set(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                                        const VkAllocationCallbacks* callbacks, VkDescriptorSetLayout* out) {
    Pool::Kept& k = of(device);
    {
      std::lock_guard<std::mutex> hold(k.lock);
      for (uint32_t b = 0; b < info->bindingCount; ++b) {
        const VkDescriptorSetLayoutBinding& binding = info->pBindings[b];
        for (uint32_t s = 0; binding.pImmutableSamplers && s < binding.descriptorCount; ++s)
          if (const uint64_t sampler = handle_number(binding.pImmutableSamplers[s]); k.known.samplers.count(sampler))
            k.holders[sampler] |= Pool::Kept::kNamed;
      }
    }
    return k.share(*info, callbacks, out, k.sets, k.known.sets, k.fn.vkCreateDescriptorSetLayout,
                   k.fn.vkDestroyDescriptorSetLayout);
  }
  static VkResult VKAPI_CALL create_layout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                           const VkAllocationCallbacks* callbacks, VkPipelineLayout* out) {
    Pool::Kept& k = of(device);
    return k.share(*info, callbacks, out, k.layouts, k.known.layouts, k.fn.vkCreatePipelineLayout,
                   k.fn.vkDestroyPipelineLayout);
  }
  static VkResult VKAPI_CALL create_pass(VkDevice device, const VkRenderPassCreateInfo* info,
                                         const VkAllocationCallbacks* callbacks, VkRenderPass* out) {
    Pool::Kept& k = of(device);
    return k.share(*info, callbacks, out, k.passes, k.known.passes, k.fn.vkCreateRenderPass, k.fn.vkDestroyRenderPass);
  }
  static void VKAPI_CALL destroy_sampler(VkDevice device, VkSampler handle, const VkAllocationCallbacks* callbacks) {
    Pool::Kept& k = of(device);
    k.give_back(handle, callbacks, k.known.samplers, k.fn.vkDestroySampler);
  }
  static void VKAPI_CALL destroy_set(VkDevice device, VkDescriptorSetLayout handle,
                                     const VkAllocationCallbacks* callbacks) {
    Pool::Kept& k = of(device);
    k.give_back(handle, callbacks, k.known.sets, k.fn.vkDestroyDescriptorSetLayout);
  }
  static void VKAPI_CALL destroy_layout(VkDevice device, VkPipelineLayout handle, const VkAllocationCallbacks* callbacks) {
    Pool::Kept& k = of(device);
    k.give_back(handle, callbacks, k.known.layouts, k.fn.vkDestroyPipelineLayout);
  }
  static void VKAPI_CALL destroy_pass(VkDevice device, VkRenderPass handle, const VkAllocationCallbacks* callbacks) {
    Pool::Kept& k = of(device);
    k.give_back(handle, callbacks, k.known.passes, k.fn.vkDestroyRenderPass);
  }
  static VkResult VKAPI_CALL create_module(VkDevice device, const VkShaderModuleCreateInfo* info,
                                           const VkAllocationCallbacks* callbacks, VkShaderModule* out) {
    Pool::Kept& k = of(device);
    const VkResult result = k.fn.vkCreateShaderModule(device, info, callbacks, out);
    if (result != VK_SUCCESS || info->pNext || info->flags) return result;
    const size_t count = info->codeSize / 4;
    Program program{program_hash(info->pCode, count), std::make_shared<const Words>(info->pCode, info->pCode + count)};
    std::lock_guard<std::mutex> hold(k.lock);
    k.known.modules[handle_number(*out)] = std::move(program);
    return result;
  }
  static void VKAPI_CALL destroy_module(VkDevice device, VkShaderModule module, const VkAllocationCallbacks* callbacks) {
    Pool::Kept& k = of(device);
    {
      // First: the driver may give the handle to another module as soon as this one is gone.
      std::lock_guard<std::mutex> hold(k.lock);
      k.known.modules.erase(handle_number(module));
    }
    k.fn.vkDestroyShaderModule(device, module, callbacks);
  }
  static VkResult VKAPI_CALL create_graphics(VkDevice device, VkPipelineCache cache, uint32_t count,
                                             const VkGraphicsPipelineCreateInfo* infos,
                                             const VkAllocationCallbacks* callbacks, VkPipeline* out) {
    Pool::Kept& k = of(device);
    return k.pipelines_of(cache, count, infos, callbacks, out, k.fn.vkCreateGraphicsPipelines);
  }
  static VkResult VKAPI_CALL create_compute(VkDevice device, VkPipelineCache cache, uint32_t count,
                                            const VkComputePipelineCreateInfo* infos,
                                            const VkAllocationCallbacks* callbacks, VkPipeline* out) {
    Pool::Kept& k = of(device);
    return k.pipelines_of(cache, count, infos, callbacks, out, k.fn.vkCreateComputePipelines);
  }
  static void VKAPI_CALL destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* callbacks) {
    if (pipeline == kStandIn) return;
    Pool::Kept& k = of(device);
    k.give_back(pipeline, callbacks, k.pipelines, k.fn.vkDestroyPipeline);
  }
  static VkResult VKAPI_CALL name_object(VkDevice device, const VkDebugUtilsObjectNameInfoEXT* info) {
    if (info->objectHandle == handle_number(kStandIn)) return VK_SUCCESS;
    return of(device).fn.vkSetDebugUtilsObjectNameEXT(device, info);
  }
};

Pool::Pool(VkDevice device, Functions& fn) : kept_(std::make_unique<Kept>(*this, device, fn)) {
  {
    std::lock_guard<std::mutex> hold(all().lock);
    all().devices[device] = this;
  }
  using F = PoolFunctions;
  fn.vkCreateSampler = F::create_sampler, fn.vkDestroySampler = F::destroy_sampler;
  fn.vkCreateDescriptorSetLayout = F::create_set, fn.vkDestroyDescriptorSetLayout = F::destroy_set;
  fn.vkCreatePipelineLayout = F::create_layout, fn.vkDestroyPipelineLayout = F::destroy_layout;
  fn.vkCreateRenderPass = F::create_pass, fn.vkDestroyRenderPass = F::destroy_pass;
  fn.vkCreateShaderModule = F::create_module, fn.vkDestroyShaderModule = F::destroy_module;
  fn.vkCreateGraphicsPipelines = F::create_graphics, fn.vkCreateComputePipelines = F::create_compute;
  fn.vkDestroyPipeline = F::destroy_pipeline;
  if (fn.vkSetDebugUtilsObjectNameEXT) fn.vkSetDebugUtilsObjectNameEXT = F::name_object;
}

Pool::~Pool() {
  end_workers();
  {
    std::lock_guard<std::mutex> hold(all().lock);
    all().devices.erase(kept_->device);
  }
  const Functions& fn = kept_->fn;
  const VkDevice device = kept_->device;
  for (const auto& [words, entry] : kept_->entries) {
    if (entry.pipeline) fn.vkDestroyPipeline(device, entry.pipeline, nullptr);
  }
  for (const auto& [words, pass] : kept_->passes) fn.vkDestroyRenderPass(device, pass, nullptr);
  for (const auto& [words, layout] : kept_->layouts) fn.vkDestroyPipelineLayout(device, layout, nullptr);
  for (const auto& [words, set] : kept_->sets) fn.vkDestroyDescriptorSetLayout(device, set, nullptr);
  for (const auto& [words, sampler] : kept_->samplers) fn.vkDestroySampler(device, sampler, nullptr);
}

const Functions& Pool::below() const { return kept_->fn; }

void Pool::set_workers(Workers workers) {
  std::lock_guard<std::mutex> hold(kept_->lock);
  kept_->workers = std::move(workers);
}

void Pool::end_workers() {
  std::lock_guard<std::mutex> hold(kept_->lock);
  kept_->workers.reset();
  for (Kept::Queue& queue : kept_->queues) {
    for (auto& [rehearsal, make] : queue.plays) rehearsal->played_ = true;
    for (Entry* const entry : queue.asked) {
      if (entry->state != Entry::State::kAsked) continue;
      entry->state = Entry::State::kNew;
      entry->programs = {};
    }
    queue = {};
  }
  for (auto& work : work_) work = 0;
}

bool Pool::work(Turn turn, VkPipelineCache cache) {
  Kept& k = *kept_;
  Kept::Queue& queue = k.queues[size_t(turn)];
  std::atomic<uint32_t>& left = work_[size_t(turn)];
  std::unique_lock<std::mutex> hold(k.lock);
  if (!queue.plays.empty()) {
    const auto [rehearsal, make] = std::move(queue.plays.front());
    queue.plays.pop_front();
    left.fetch_sub(1, std::memory_order_release);
    ++k.stats.rehearsals;
    ++k.playing;
    hold.unlock();
    t_rehearsal = rehearsal.get();
    make();
    t_rehearsal = nullptr;
    hold.lock();
    --k.playing;
    rehearsal->played_.store(true, std::memory_order_release);
    hold.unlock();
    k.made.notify_all();
    return true;
  }
  while (!queue.asked.empty()) {
    Entry& entry = *queue.asked.front();
    queue.asked.pop_front();
    left.fetch_sub(1, std::memory_order_release);
    if (entry.state != Entry::State::kAsked) continue;
    entry.state = Entry::State::kMaking;
    const std::vector<Program> programs = std::move(entry.programs);
    hold.unlock();
    const Clock::time_point from = Clock::now();
    const uint64_t cycles = thread_cycles();
    std::vector<VkShaderModule> modules;
    VkResult result = VK_SUCCESS;
    for (const Program& program : programs) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = program.words->size() * 4;
      info.pCode = program.words->data();
      VkShaderModule module = VK_NULL_HANDLE;
      if (result == VK_SUCCESS) result = k.fn.vkCreateShaderModule(k.device, &info, nullptr, &module);
      if (module) modules.push_back(module);
    }
    VkPipeline made = VK_NULL_HANDLE;
    if (result == VK_SUCCESS) result = make_recipe(k.device, k.fn, *entry.recipe, modules, &made, cache);
    for (const VkShaderModule module : modules) k.fn.vkDestroyShaderModule(k.device, module, nullptr);
    const double ms = ms_since(from);
    const uint64_t spent = thread_cycles() - cycles;
    hold.lock();
    entry.cycles = spent;
    const std::string called = result == VK_SUCCESS ? "" : name_of(&entry);
    k.finish(entry, result, made);
    ++k.stats.by_workers, k.stats.worker_ms += ms;
    k.stats.compiled += ms > kCompiledMs;
    hold.unlock();
    k.made.notify_all();
    if (result != VK_SUCCESS) {
      log(1, "a pipeline of the effects could not be made ahead (%s): %s", result_name(result), called.c_str());
    }
    return true;
  }
  return false;
}

bool Pool::busy() const {
  std::lock_guard<std::mutex> hold(kept_->lock);
  const auto unmade = [](const auto& entry) {
    return entry.second.state == Entry::State::kAsked || entry.second.state == Entry::State::kMaking;
  };
  const auto waits = [](const Kept::Queue& queue) { return !queue.plays.empty(); };
  return kept_->playing || std::ranges::any_of(kept_->queues, waits) || std::ranges::any_of(kept_->entries, unmade);
}

bool Pool::Rehearsal::ready() const {
  if (!played_.load(std::memory_order_acquire)) return false;
  return std::all_of(asked_.begin(), asked_.end(), [](const Entry* entry) {
    const Entry::State state = entry->state.load(std::memory_order_acquire);
    return state != Entry::State::kAsked && state != Entry::State::kMaking;  // kNew: there are no workers any more
  });
}

std::shared_ptr<const Pool::Rehearsal> Pool::rehearse(std::string what, std::function<void()> make, Turn turn) {
  auto rehearsal = std::make_shared<Rehearsal>();
  rehearsal->what_ = std::move(what);
  rehearsal->turn_ = turn;
  std::function<void()> wake;
  {
    std::lock_guard<std::mutex> hold(kept_->lock);
    if (!kept_->workers) {
      rehearsal->played_ = true;
      return rehearsal;
    }
    kept_->queues[size_t(turn)].plays.emplace_back(rehearsal, std::move(make));
    work_[size_t(turn)].fetch_add(1, std::memory_order_release);
    wake = kept_->workers->wake;
  }
  wake();
  return rehearsal;
}

void Pool::end(const Rehearsal& rehearsal) {
  std::unique_lock<std::mutex> hold(kept_->lock);
  if (rehearsal.played_) return;
  const size_t turn = size_t(rehearsal.turn_);
  const size_t taken =
      std::erase_if(kept_->queues[turn].plays, [&](const auto& play) { return play.first.get() == &rehearsal; });
  work_[turn].fetch_sub(uint32_t(taken), std::memory_order_release);
  if (!taken) kept_->made.wait(hold, [&] { return rehearsal.played_.load(std::memory_order_acquire); });
}

bool Pool::rehearsing() { return t_rehearsal != nullptr; }

bool Ahead::ready(const Device& device, const std::string& what, std::function<void()> make, Pool::Turn turn) {
  if (!device.pool) return true;
  if (!rehearsal_ || what != what_) {
    what_ = what;
    rehearsal_ = device.pool->rehearse(what, std::move(make), turn);
  }
  return rehearsal_->ready();
}

void Pool::named(VkPipeline pipeline, const char* name) {
  std::lock_guard<std::mutex> hold(kept_->lock);
  // A rehearsal gets the same handle for each, so its last one is meant.
  if (pipeline == kStandIn) {
    if (t_rehearsal && !t_rehearsal->asked_.empty()) t_rehearsal->asked_.back()->name = name;
    return;
  }
  const auto at = kept_->pipelines.find(handle_number(pipeline));
  if (at != kept_->pipelines.end()) at->second->name = name;
}

void Pool::list() const {
  const Kept& k = *kept_;
  std::lock_guard<std::mutex> hold(k.lock);
  constexpr const char* kTurns[] = {"first", "next", "behind"};
  for (const auto& [words, entry] : k.entries) {
    if (entry.state != Entry::State::kMade) continue;
    log(0, "pool: %7.1f million cycles, turn %s, first asked for by frame %llu: %s", double(entry.cycles) / 1e6,
        kTurns[size_t(entry.turn)], (unsigned long long)entry.first_frame, name_of(&entry).c_str());
  }
}

void Pool::tell(uint64_t frame) {
  Kept& k = *kept_;
  std::lock_guard<std::mutex> hold(k.lock);
  k.drawer = std::this_thread::get_id();
  k.frame = frame + 1;
  if (!k.line.empty()) {
    double ms = 0.0;
    std::string names;
    for (const Kept::Here& here : k.line) {
      char took[32];
      std::snprintf(took, sizeof(took), " %.1f", here.ms);
      if (names.size() < 800) names += (names.empty() ? "" : ", ") + name_of(here.entry) + took;
      ms += here.ms;
    }
    log(1, "frame %llu: the thread that draws made %zu pipelines of the effects itself, %.1f ms: %s",
        (unsigned long long)frame, k.line.size(), ms, names.c_str());
  }
  if (k.line_waited) {
    log(1, "frame %llu: the thread that draws waited %.1f ms for %u pipelines of the effects that were being made",
        (unsigned long long)frame, k.line_waited_ms, k.line_waited);
  }
  k.line.clear();
  k.line_waited = 0;
  k.line_waited_ms = 0.0;
}

Pool::Stats Pool::stats() const {
  std::lock_guard<std::mutex> hold(kept_->lock);
  Stats out = kept_->stats;
  out.kept = uint32_t(kept_->pipelines.size());
  return out;
}

}  // namespace bf::render::backend
